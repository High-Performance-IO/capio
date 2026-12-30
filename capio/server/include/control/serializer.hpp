/**
 * @file serializer.hpp
 * @brief JSON envelope and payload formatter for the server control protocol.
 */
#ifndef CAPIO_SERVER_CONTROL_SERIALIZER_HPP
#define CAPIO_SERVER_CONTROL_SERIALIZER_HPP

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <sys/types.h>
#include <utility>
#include <vector>

#include <jsoncons/json.hpp>

#include "utils/runtime_configuration.hpp"

/**
 * @brief Formats the JSON envelopes and payloads of the control protocol.
 *
 * The serializer receives immutable snapshot DTOs supplied by ControlQueries or ControlCommands.
 * It does not read any server manager or perform I/O, so formatting can be tested without a
 * running server. It builds the `{"ok":true,"node":...,"data":...}` and
 * `{"ok":false,"node":...,"error":...}` envelopes, replaces invalid UTF-8 bytes with `?`, and
 * delegates configuration secret masking to RuntimeConfigurationValidator::maskSecrets() so this
 * class does not own the secret policy. DTO ownership stays with the caller; the serializer only
 * reads the snapshots passed to it.
 */
class ControlSerializer {
  public:
    /// @brief The server information reported by INFO
    struct Info {
        std::string version;   ///< CAPIO version
        int protocol;          ///< control protocol version
        pid_t pid;             ///< server process identifier
        std::string workflow;  ///< CAPIO-CL workflow name
        std::string backend;   ///< configured backend name
        std::string discovery; ///< configured discovery name
        std::string root;      ///< real root of the file system variant, if known
        double uptime_s;       ///< server uptime in seconds
        std::size_t clients;   ///< number of connected clients
        std::size_t threads;   ///< number of running threads
        std::size_t files;     ///< number of paths in memory storage
    };

    /// @brief The backend and network information reported by PEERS
    struct Peers {
        std::string backend;                           ///< configured backend name
        jsoncons::json status = jsoncons::null_type(); ///< backend status, or null
        std::optional<std::string> status_error;       ///< status parsing or reading error
        std::vector<std::string> nodes;                ///< sorted unique node names
    };

    /// @brief A connected client reported by CLIENTS
    struct Client {
        pid_t tid;                         ///< client thread identifier
        pid_t pid;                         ///< client process identifier
        std::string app;                   ///< application name
        char variant = 0;                  ///< CAPIO variant, or zero if unknown
        std::vector<std::string> produced; ///< files produced by the client
    };

    /// @brief A client and its connection times reported by HISTORY
    struct History {
        Client client;                                                     ///< client identity
        std::chrono::system_clock::time_point connected;                   ///< connection time
        std::optional<std::chrono::system_clock::time_point> disconnected; ///< disconnection time
    };

    /// @brief One descriptor in the open list of a file
    struct FileDescriptor {
        int tid; ///< thread that has the descriptor open
        int fd;  ///< descriptor number
    };

    /// @brief A file held in memory, reported by FILES
    struct File {
        std::string path;                 ///< virtual path in CAPIO_DIR
        bool directory      = false;      ///< whether the path is a directory
        bool committed      = false;      ///< whether the file is committed
        std::int64_t size   = 0;          ///< logical size
        std::int64_t stored = 0;          ///< bytes held by this server
        std::string home;                 ///< home node name
        std::vector<FileDescriptor> open; ///< descriptors that have the file open
    };

    /// @brief A file on the file system, reported by FILES
    struct DiskFile {
        std::string path;          ///< virtual path in CAPIO_DIR
        bool directory    = false; ///< whether the path is a directory
        bool committed    = false; ///< whether the file is committed
        std::int64_t size = 0;     ///< size reported by the file system
    };

    /// @brief The memory and file-system lists reported by FILES
    struct Files {
        std::vector<File> memory;   ///< files held in memory
        std::vector<DiskFile> disk; ///< files on the file system
        bool truncated = false;     ///< whether either list reached its limit
    };

    /// @brief The result of READ
    struct Read {
        std::string path;            ///< requested virtual path
        bool memory         = false; ///< whether the bytes are in memory
        std::int64_t size   = 0;     ///< logical file size
        std::int64_t offset = 0;     ///< requested offset
        std::int64_t count  = 0;     ///< requested count, after the limit
        std::vector<std::pair<std::int64_t, std::string>> pieces; ///< byte ranges
    };

    /// @brief One running thread reported by WAITERS
    struct Waiter {
        std::uint64_t id = 0;           ///< thread identifier
        bool waiter      = false;       ///< whether this is a waiter rather than a task
        std::string name;               ///< thread label
        double seconds = 0;             ///< age in seconds
        pid_t client   = -1;            ///< client that the thread answers
        std::optional<std::string> app; ///< client application, if known
        bool releasable = false;        ///< whether RELEASE can answer the client
        bool released   = false;        ///< whether RELEASE answered the client
    };

    /// @brief The result of PING
    struct Ping {
        bool pong = false;               ///< whether this server answered itself
        std::string to;                  ///< target node for a remote ping
        std::vector<double> round_trips; ///< measured round trips in microseconds
    };

    /// @brief The result of PROBE
    struct Probe {
        bool received       = false; ///< whether this is a payload receipt
        long received_bytes = 0;     ///< received payload size
        std::string to;              ///< target node for a remote probe
        long bytes     = 0;          ///< probe payload size
        double seconds = 0;          ///< elapsed seconds
        double rtt_us  = 0;          ///< measured round trip in microseconds
        double mbit_s  = 0;          ///< calculated throughput in megabits per second
    };

    /**
     * @brief Create a serializer for one server
     * @param node node name written in reply envelopes
     */
    explicit ControlSerializer(std::string node) : _node(std::move(node)) {}

    /**
     * @brief Get the server node name written in reply envelopes.
     * @return The local node name.
     */
    [[nodiscard]] const std::string &node() const { return _node; }

    /**
     * @brief Format the HELLO reply without owning a serializer
     * @param node node name written in the reply envelope
     * @return the JSON reply
     */
    [[nodiscard]] static std::string hello(const std::string &node);

    /**
     * @brief Format HELLO for this server
     * @return the JSON reply
     */
    [[nodiscard]] std::string hello() const;

    /**
     * @brief Format an error without owning a serializer
     * @param node node name written in the reply envelope
     * @param message error message
     * @return the JSON reply
     */
    [[nodiscard]] static std::string error(const std::string &node, const std::string &message);

    /**
     * @brief Format an error for this server
     * @param message error message
     * @return the JSON reply
     */
    [[nodiscard]] std::string error(const std::string &message) const;

    /**
     * @brief Format INFO
     * @param info server information snapshot
     * @return the JSON reply
     */
    [[nodiscard]] std::string info(const Info &info) const;

    /**
     * @brief Format PEERS
     * @param peers backend and node information snapshot
     * @return the JSON reply
     */
    [[nodiscard]] std::string peers(const Peers &peers) const;

    /**
     * @brief Format CLIENTS
     * @param clients connected client snapshots
     * @return the JSON reply
     */
    [[nodiscard]] std::string clients(const std::vector<Client> &clients) const;

    /**
     * @brief Format HISTORY
     * @param history client history snapshots
     * @return the JSON reply
     */
    [[nodiscard]] std::string history(const std::vector<History> &history) const;

    /**
     * @brief Format FILES
     * @param files memory and file-system snapshots
     * @return the JSON reply
     */
    [[nodiscard]] std::string files(const Files &files) const;

    /**
     * @brief Format READ
     * @param read file bytes and their location
     * @return the JSON reply
     */
    [[nodiscard]] std::string read(const Read &read) const;

    /**
     * @brief Format WAITERS
     * @param waiters running thread snapshots
     * @return the JSON reply
     */
    [[nodiscard]] std::string waiters(const std::vector<Waiter> &waiters) const;

    /**
     * @brief Format PING
     * @param ping local pong or remote round-trip samples
     * @return the JSON reply
     */
    [[nodiscard]] std::string ping(const Ping &ping) const;

    /**
     * @brief Format PROBE
     * @param probe payload receipt or link measurement
     * @return the JSON reply
     */
    [[nodiscard]] std::string probe(const Probe &probe) const;

    /**
     * @brief Format `CONFIG`, delegating secret masking to RuntimeConfigurationValidator.
     * @param values Resolved configuration values.
     * @return The JSON reply with non-empty secret values replaced by `<hidden>`.
     */
    [[nodiscard]] std::string
    config(const std::map<std::string, RuntimeConfiguration::Value> &values) const;

    /**
     * @brief Format the COMMIT result
     * @param path committed virtual path
     * @return the JSON reply
     */
    [[nodiscard]] std::string commit(const std::string &path) const;

    /**
     * @brief Format the RELEASE result
     * @param id released waiter identifier
     * @return the JSON reply
     */
    [[nodiscard]] std::string release(std::uint64_t id) const;

  private:
    /// @brief The node whose name is written in each reply envelope
    const std::string _node;

    /**
     * @brief Replace invalid UTF-8 bytes with question marks
     * @param json JSON value to render
     * @return UTF-8 JSON text
     */
    [[nodiscard]] static std::string _textOf(const jsoncons::json &json);

    /**
     * @brief Format a successful envelope
     * @param node node name written in the envelope
     * @param data payload of the reply
     * @return the JSON reply
     */
    [[nodiscard]] static std::string _reply(const std::string &node, jsoncons::json data);

    /**
     * @brief Format the common fields of a client
     * @param client client snapshot
     * @return the JSON object
     */
    [[nodiscard]] static jsoncons::json _description(const Client &client);

    /**
     * @brief Encode bytes as lowercase hexadecimal
     * @param bytes bytes to encode
     * @return hexadecimal text
     */
    [[nodiscard]] static std::string _hex(const std::string &bytes);

    /**
     * @brief Convert a time point to milliseconds since the epoch
     * @param time time to convert
     * @return milliseconds since the epoch
     */
    [[nodiscard]] static std::int64_t _milliseconds(std::chrono::system_clock::time_point time);
};

#endif // CAPIO_SERVER_CONTROL_SERIALIZER_HPP

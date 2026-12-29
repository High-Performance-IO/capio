#ifndef CAPIO_SERVER_CONTROL_QUERIES_HPP
#define CAPIO_SERVER_CONTROL_QUERIES_HPP

#include <chrono>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "control/serializer.hpp"
#include "storage/DTO/file_bytes.hpp"
#include "storage/manager.hpp"

namespace capiocl::engine {
class Engine;
} // namespace capiocl::engine

class Backend;
class ClientManager;
class ControlRelay;
class FsRoot;
class HomeNodeService;
class RuntimeConfiguration;
class ThreadManager;

/**
 * @brief Serves the read-only control requests from explicit server dependencies.
 *
 * Each query copies manager snapshots under the managers' locks before formatting them. Disk access
 * is confined to capio.root, and READ never waits for a producer. PING and PROBE use ControlRelay
 * for remote measurements. No query changes client, storage, thread, or backend state.
 *
 * The managers and relay are borrowed for the query object's lifetime. They must outlive it, and
 * they are initialized before ControlDispatcher is attached to ControlService.
 */
class ControlQueries {
    Backend &_backend;                              ///< backend used for node and network queries
    ClientManager &_clients;                        ///< connected clients and their history
    StorageManager &_storage;                       ///< files held in memory
    HomeNodeService &_homes;                        ///< home node lookup for file listings
    ThreadManager &_threads;                        ///< running waiters and tasks
    ControlRelay &_relay;                           ///< requests to other servers
    const RuntimeConfiguration &_configuration;     ///< resolved server settings
    const capiocl::engine::Engine &_engine;         ///< CAPIO-CL workflow and commit state
    FsRoot &_root;                                  ///< real root of the file system variant
    ControlSerializer &_serializer;                 ///< JSON reply formatter
    std::chrono::steady_clock::time_point _started; ///< time used for uptime

    /**
     * @brief Resolve a virtual path without leaving the file-system root
     * @param path virtual path in CAPIO_DIR
     * @return the canonical real path, or nothing if it is not available
     * @throws std::runtime_error If the path is outside the root
     */
    [[nodiscard]] std::optional<std::filesystem::path> _onDisk(const std::string &path) const;

    /**
     * @brief Read bytes from a regular file on disk
     * @param real canonical real path
     * @param offset first byte to read
     * @param count maximum number of bytes
     * @return file size and the bytes read
     * @throws std::runtime_error If the file cannot be read
     */
    [[nodiscard]] DTO::FileBytes _readDisk(const std::filesystem::path &real, off64_t offset,
                                           off64_t count) const;

    /**
     * @brief List files below the file-system root
     * @param prefix only paths starting with this prefix
     * @return file snapshots and whether the listing was cut short
     */
    [[nodiscard]] std::pair<std::vector<ControlSerializer::DiskFile>, bool>
    _listDisk(const std::string &prefix) const;

    /**
     * @brief Measure one request to another server
     * @param node target node name
     * @return round trip in microseconds
     * @throws std::runtime_error If the request fails
     */
    [[nodiscard]] double _roundTrip(const std::string &node) const;

    /**
     * @brief Extract the data payload of a remote reply
     * @param text JSON reply from another server
     * @return data payload
     * @throws std::runtime_error If the remote request failed
     */
    [[nodiscard]] static jsoncons::json _dataOf(const std::string &text);

    /**
     * @brief Parse "[<node> [<number>]]"
     * @param args request arguments
     * @param otherwise number used when no number is present
     * @return node name and number
     * @throws std::runtime_error If the number is invalid
     */
    [[nodiscard]] static std::pair<std::string, long> _nodeAndNumber(const std::string &args,
                                                                     long otherwise);

  public:
    /**
     * @brief Create read-only control queries
     * @param backend backend used by PEERS, PING, and PROBE
     * @param clients client manager used by CLIENTS and HISTORY
     * @param storage storage manager used by INFO, FILES, and READ
     * @param homes home node service used by FILES
     * @param threads thread manager used by INFO and WAITERS
     * @param relay relay used by PING and PROBE
     * @param configuration resolved server configuration
     * @param engine CAPIO-CL engine used for workflow and commit state
     * @param root file-system root used by INFO, FILES, and READ
     * @param serializer JSON formatter
     * @param started time used as the start of uptime
     */
    ControlQueries(Backend &backend, ClientManager &clients, StorageManager &storage,
                   HomeNodeService &homes, ThreadManager &threads, ControlRelay &relay,
                   const RuntimeConfiguration &configuration, const capiocl::engine::Engine &engine,
                   FsRoot &root, ControlSerializer &serializer,
                   std::chrono::steady_clock::time_point started);

    /**
     * @brief Answer INFO
     * @return the JSON reply
     */
    [[nodiscard]] std::string info() const;

    /**
     * @brief Answer PEERS
     * @return the JSON reply
     */
    [[nodiscard]] std::string peers() const;

    /**
     * @brief Answer CLIENTS
     * @return the JSON reply
     */
    [[nodiscard]] std::string clients() const;

    /**
     * @brief Answer HISTORY
     * @return the JSON reply
     */
    [[nodiscard]] std::string history() const;

    /**
     * @brief Answer FILES
     * @param prefix only files whose path starts with it
     * @return the JSON reply
     */
    [[nodiscard]] std::string files(const std::string &prefix) const;

    /**
     * @brief Answer READ
     * @param args "<offset> <count> <path>"
     * @return the JSON reply
     */
    [[nodiscard]] std::string read(const std::string &args) const;

    /**
     * @brief Answer WAITERS
     * @return the JSON reply
     */
    [[nodiscard]] std::string waiters() const;

    /**
     * @brief Answer PING
     * @param args "[<node> [<rounds>]]"
     * @return the JSON reply
     */
    [[nodiscard]] std::string ping(const std::string &args) const;

    /**
     * @brief Answer PROBE
     * @param args "[<node> [<bytes>]]"
     * @param payload_bytes number of bytes received with a relayed probe
     * @return the JSON reply
     */
    [[nodiscard]] std::string probe(const std::string &args, long payload_bytes) const;

    /**
     * @brief Answer CONFIG
     * @return the JSON reply with secrets hidden
     */
    [[nodiscard]] std::string config() const;
};

#endif // CAPIO_SERVER_CONTROL_QUERIES_HPP

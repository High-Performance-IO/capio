#ifndef MTCL_BACKEND_HPP
#define MTCL_BACKEND_HPP

#include <atomic>
#include <memory>
#include <optional>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace MTCL {
class HandleUser;
}

#include "common/constants.hpp"
#include "remote/backend.hpp"

class MTCLConnection;
class MTCLMonitor;
class RuntimeConfiguration;

/**
 * CAPIO remote backend using MTCL for dynamic point-to-point communication.
 *
 * Incoming connections and messages are multiplexed through MTCL::Manager::getNext(). Each peer
 * retains a yielded handle for asynchronous sends, avoiding a CAPIO worker thread per connection.
 */
class MTCLBackend : public Backend {

    /// Timeout used while waiting for the next MTCL event.
    int thread_sleep_times = 0;
    /// Controls the receive-dispatch loop during shutdown.
    std::atomic_bool continue_execution{true};

    /// MTCL listener, discovery advertisement, port, and protocol identifiers.
    const std::string listen_token, advertisement_token, own_port, used_protocol;

    /// Connected peers indexed by hostname and protected against discovery/send races.
    std::shared_mutex open_connections_lock;
    std::unordered_map<std::string, std::unique_ptr<MTCLConnection>> open_connections;
    /// Peers whose connection was removed, and whose blocked clients were not yet sent an error.
    std::vector<std::string> lost;

    /// Connected monitors, by the name of their connection: they are no servers, so they are kept
    /// apart from open_connections. Only the listening thread uses them.
    std::unordered_map<std::string, std::unique_ptr<MTCLMonitor>> monitors;

    /** File payload retained between decoding a compound READ_REPLY and handling that request. */
    struct PendingFile {
        /// Hostname from which the frame was received.
        const std::string source;
        /// Complete message frame owning the file bytes.
        std::vector<unsigned char> frame;
        /// Offset of the file payload within @ref frame.
        size_t offset;
    };
    std::optional<PendingFile> pending_file;

    /** Complete the CAPIO hostname handshake and register a newly accepted handle. */
    void accept_connection(MTCL::HandleUser handle);

    /** Queue one request/file frame for asynchronous transmission. */
    void send_frame(const char *message, size_t message_len, const char *file, size_t file_len,
                    const std::string &target);

    /** Release completed sends and remove connections whose sends failed. */
    void cleanup_completed_sends();

    /** Send an error to the clients that are blocked on a peer whose connection was removed. */
    void report_lost();

    /** Advance pending sends to every peer; failures are left to cleanup_completed_sends(). */
    void progress_sends();

    /**
     * @brief Receives one whole frame without stalling this server's own sends.
     * @return true only when all expected bytes were received.
     *
     * A blocking receive deadlocks two servers that send each other frames larger than the TCP
     * buffers at the same time. MTCL (built with SINGLE_IO_THREAD) advances a send only from
     * test()/wait() on the calling thread, or from its IO thread for yielded handles, and this
     * handle is not yielded while it is being read. So each listener would wait for the rest of a
     * frame that the other listener can no longer send. Polling the receive and the pending sends
     * of every peer keeps both directions moving (the cycle can span several nodes).
     */
    bool receive_frame(MTCL::HandleUser &handle, void *data, size_t size);

    /**
     * @brief Register a monitor that connected, if the control service lets it in.
     * @param handle Its connection
     * @param name The name it gave, which starts with CAPIO_CONTROL_MTCL_PREFIX
     */
    void accept_monitor(MTCL::HandleUser handle, const std::string &name);

    /**
     * @brief Hand the request that a monitor sent to the control service.
     * @return false if the connection is to be closed.
     */
    bool receive_from_monitor(MTCL::HandleUser &handle, MTCLMonitor &monitor);

    /**
     * @brief Send the monitors the replies that are ready, and remove those that are gone.
     * @return whether one of them still waits for a reply.
     */
    bool serve_monitors();

    /** Remove a peer so discovery can establish a replacement connection. */
    void remove_connection(const std::string &hostname);

  public:
    /**
     * @brief Create the server backend from the server configuration.
     * @param configuration Resolved server settings.
     */
    static void make(const RuntimeConfiguration &configuration);

    explicit MTCLBackend(const std::string &proto, const std::string &port, int sleep_time);

    ~MTCLBackend() override;

    RemoteRequest read_next_request() override;

    void handshake_servers() override;

    const std::set<std::string> get_nodes() override;

    bool isConnected(const std::string &server) override;

    bool acceptsMonitors() const override { return true; }

    bool interrupt() override;

    void send_request(const char *message, int message_len, const std::string &target) override;

    void send_file(const char *message, int message_len, char *shm, long int nbytes,
                   const std::string &target) override;

    void recv_file(char *shm, long int bytes_expected, const std::string &source) override;

    long int max_file_transfer_size() const override;

    void connect_to(const std::string &target_token) override;
};

/**
 * @brief Builds the endpoint token this server advertises to its peers.
 *
 * Peers connect to the host in the token, and by default that is this node's hostname, which
 * also identifies the node everywhere else (connection map, file homes). On clusters
 * where the hostname resolves to a slow management network, CAPIO_MTCL_ADVERTISE_HOST names
 * the address to connect to instead (e.g. the InfiniBand interface); the hostname then
 * follows a '|' so that peers still know which node the endpoint belongs to.
 */
std::string make_advertisement_token(const std::string &proto, const std::string &port,
                                     const std::string &hostname);

#endif // MTCL_BACKEND_HPP

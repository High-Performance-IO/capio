/**
 * @file mtcl.hpp
 * @brief Dynamic point-to-point server backend (`MTCLBackend`) built on MTCL.
 *
 * `MTCLBackend` multiplexes incoming connections, server-to-server frames, and `capio-tools`
 * monitor connections on the `RemoteListener` thread via `MTCL::Manager::getNext()`. `WireFrame`
 * owns the 17-byte big-endian header and request/file payload layout (up to 4 GiB per file
 * payload), while this class owns peer and monitor routing so request/payload ordering is preserved
 * without a second receive.
 */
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
#include "remote/wire_frame.hpp"

class MTCLConnection;
class MTCLMonitor;
class RuntimeConfiguration;

/**
 * @brief CAPIO remote backend using MTCL for dynamic point-to-point communication.
 *
 * Incoming connections and messages are multiplexed through `MTCL::Manager::getNext()`. Each peer
 * retains a yielded handle for asynchronous sends (`MTCLConnection`), avoiding a CAPIO worker
 * thread per connection. Peer endpoints are discovered externally by `DiscoveryService` and passed
 * to `connect_to()`, where only the lexicographically smaller node initiates the connection to
 * prevent duplicate links.
 *
 * When a peer connection fails, `remove_connection()` queues its name in `lost`; the listener
 * thread then notifies `RemoteReplies::serverLost()` outside the connection lock so blocked
 * clients fail promptly with `EIO` (`CAPIO_REPLY_SERVER_LOST`). Note that on macOS, MTCL does not
 * report peer departure so waiting clients may stay blocked.
 *
 * Monitors connecting with a name prefixed by `CAPIO_CONTROL_MTCL_PREFIX` are accepted into
 * `monitors` and bridged to `ControlService::connect()` without appearing in `get_nodes()`.
 */
class MTCLBackend : public Backend {

    /// @brief Timeout in microseconds passed to `MTCL::Manager::getNext()`.
    int thread_sleep_times = 0;
    /// @brief Controls the receive-dispatch loop; cleared by `interrupt()` during shutdown.
    std::atomic_bool continue_execution{true};

    /// @brief MTCL bind token, advertised endpoint token, listen port, and transport protocol.
    const std::string listen_token, advertisement_token, own_port, used_protocol;

    /// @brief Reader-writer lock protecting `open_connections` and `lost`.
    std::shared_mutex open_connections_lock;
    /// @brief Connected peer servers indexed by node hostname.
    std::unordered_map<std::string, std::unique_ptr<MTCLConnection>> open_connections;
    /// @brief Removed peer hostnames awaiting `RemoteReplies::serverLost()` notification on the
    /// listener thread.
    std::vector<std::string> lost;

    /// @brief Connected monitors indexed by connection name, kept separate from server peers and
    /// accessed only by the listener thread.
    std::unordered_map<std::string, std::unique_ptr<MTCLMonitor>> monitors;

    /**
     * @brief File payload retained between decoding a compound request-with-file frame in
     * `read_next_request()` and copying it out in `recv_file()`.
     */
    struct PendingFile {
        const std::string source; ///< Hostname from which the frame was received.
        WireFrame frame;          ///< Complete frame owning the file bytes and their offset.
    };
    /// @brief Attached file payload for the request currently being handled, if any.
    std::optional<PendingFile> pending_file;

    /**
     * @brief Complete the CAPIO hostname handshake and register a newly accepted MTCL handle.
     *
     * Handles whose announced name starts with `CAPIO_CONTROL_MTCL_PREFIX` are routed to
     * `accept_monitor()`; duplicate peer connections are rejected and closed.
     *
     * @param handle Newly accepted MTCL handle returned by `MTCL::Manager::getNext()`.
     */
    void accept_connection(MTCL::HandleUser handle);

    /**
     * @brief Validate an outgoing request and return its size.
     * @param message Serialized request bytes.
     * @param message_len Number of bytes in @p message.
     * @param error_message Exception message used for an invalid request.
     * @return Validated request size in bytes.
     * @throws std::invalid_argument If the request buffer or size is invalid.
     */
    size_t _validateRequest(const char *message, int message_len, const char *error_message) const;

    /**
     * @brief Validate an outgoing request and optional file payload.
     * @param message Serialized request bytes.
     * @param message_len Number of bytes in @p message.
     * @param shm File payload buffer, which may be `nullptr` only for an empty payload.
     * @param nbytes Number of payload bytes to send.
     * @return Validated request size in bytes.
     * @throws std::invalid_argument If any argument or the file transfer limit is invalid.
     */
    size_t _validateFile(const char *message, int message_len, const char *shm,
                         long int nbytes) const;

    /**
     * @brief Queue an encoded frame for asynchronous transmission to @p target.
     * @param frame Complete serialized frame to send, discarded with a warning if @p target is
     * unavailable.
     * @param target Destination peer hostname.
     */
    void send_frame(std::vector<unsigned char> frame, const std::string &target);

    /**
     * @brief Check whether the pending payload matches a receive request.
     * @param source Expected sender node name.
     * @param file_size Expected payload size in bytes.
     * @return `true` when a pending payload has the expected source and size.
     */
    bool _pendingFileMatches(const std::string &source, size_t file_size) const;

    /**
     * @brief Copy the matching pending payload to @p shm and release it.
     * @param shm Writable destination buffer.
     * @pre A pending payload matching the requested source and size exists.
     */
    void _copyPendingFile(char *shm);

    /**
     * @brief Release completed asynchronous send buffers and remove connections whose sends failed.
     */
    void cleanup_completed_sends();

    /**
     * @brief Notify `RemoteReplies::serverLost()` for peers removed since the previous iteration.
     *
     * Called only on the listener thread, outside `open_connections_lock`, so answering blocked
     * clients cannot deadlock with locks held by sending threads.
     */
    void report_lost();

    /**
     * @brief Advance pending asynchronous sends for all peers and monitors without removing failed
     * connections (deferred to `cleanup_completed_sends()`).
     */
    void progress_sends();

    /**
     * @brief Receive one complete frame without stalling this server's outgoing sends.
     *
     * A blocking receive deadlocks two servers that simultaneously send each other frames larger
     * than the TCP buffers because MTCL (`SINGLE_IO_THREAD`) advances sends on non-yielded handles
     * only when polled. Polling `ireceive()` together with `progress_sends()` keeps both
     * directions moving even across multi-node cycles.
     *
     * @param handle Active MTCL handle to read from.
     * @param data Writable buffer of at least @p size bytes.
     * @param size Exact number of bytes expected in the frame.
     * @return `true` only when all @p size bytes were received before shutdown.
     */
    bool receive_frame(MTCL::HandleUser &handle, void *data, size_t size);

    /**
     * @brief Register an incoming monitor connection if `ControlService` accepts it.
     * @param handle Accepted MTCL handle for the monitor.
     * @param name Monitor connection identifier starting with `CAPIO_CONTROL_MTCL_PREFIX`.
     */
    void accept_monitor(MTCL::HandleUser handle, const std::string &name);

    /**
     * @brief Read one control request from a monitor and forward it to `ControlService`.
     * @param handle Readable MTCL handle belonging to @p monitor.
     * @param monitor Monitor state bridging the MTCL handle to the local control socket.
     * @return `true` to keep the monitor open, or `false` if the connection should be closed.
     */
    bool receive_from_monitor(MTCL::HandleUser &handle, MTCLMonitor &monitor);

    /**
     * @brief Forward ready control-service replies to connected monitors and prune closed ones.
     * @return `true` if at least one monitor still has an in-flight reply or pending send.
     */
    bool serve_monitors();

    /**
     * @brief Remove a failed peer from `open_connections` and record it in `lost`.
     * @param hostname Node name of the peer to remove.
     */
    void remove_connection(const std::string &hostname);

  public:
    /**
     * @brief Create the global `MTCLBackend` from server configuration and assign it to `backend`.
     * @param configuration Resolved server settings providing MTCL protocol, port, and poll
     * interval.
     */
    static void make(const RuntimeConfiguration &configuration);

    /**
     * @brief Initialize MTCL and bind a listener on `proto:0.0.0.0:port`.
     * @param proto MTCL transport protocol (e.g., `TCP`, `UCX`).
     * @param port Listening port string.
     * @param sleep_time Poll timeout in microseconds for `MTCL::Manager::getNext()`.
     * @throws std::runtime_error If MTCL fails to listen on the requested endpoint.
     */
    explicit MTCLBackend(const std::string &proto, const std::string &port, int sleep_time);

    /**
     * @brief Stop request processing, close all peer and monitor connections, and finalize MTCL.
     */
    ~MTCLBackend() override;

    /**
     * @brief Wait for, validate, and decode the next incoming server request.
     *
     * Also accepts new peer/monitor connections, cleans up completed sends, reports lost peers,
     * forwards monitor traffic, and stashes any attached file payload for `recv_file()`.
     *
     * @return Decoded `RemoteRequest`, or an empty request once `interrupt()` stops execution.
     */
    RemoteRequest read_next_request() override;

    /**
     * @brief Start `DiscoveryService` to advertise `advertisement_token` and discover peers.
     */
    void handshake_servers() override;

    /**
     * @brief Return a snapshot of this node name and all currently connected peer hostnames.
     * @return Set of connected server node names.
     */
    const std::set<std::string> get_nodes() override;

    /**
     * @brief Check whether @p server is this node or has an active entry in `open_connections`.
     * @param server Peer node name to check.
     * @return `true` if @p server is connected.
     */
    bool isConnected(const std::string &server) override;

    /**
     * @brief Report that `MTCLBackend` accepts monitor connections directly.
     * @return Always `true`.
     */
    bool acceptsMonitors() const override { return true; }

    /**
     * @brief Stop the `read_next_request()` loop during shutdown.
     * @return Always `true`.
     */
    bool interrupt() override;

    /**
     * @brief Validate and send a request-only frame to @p target.
     * @param message Non-null serialized request buffer.
     * @param message_len Byte length in `[1, CAPIO_SERVER_REQUEST_MAX_SIZE]`.
     * @param target Destination peer hostname.
     * @throws std::invalid_argument If @p message is null or @p message_len is out of range.
     */
    void send_request(const char *message, int message_len, const std::string &target) override;

    /**
     * @brief Validate and send a request together with its file payload in a single MTCL frame.
     * @param message Non-null serialized request buffer.
     * @param message_len Byte length in `[1, CAPIO_SERVER_REQUEST_MAX_SIZE]`.
     * @param shm Payload buffer (must be non-null when @p nbytes is positive).
     * @param nbytes Payload byte count in `[0, max_file_transfer_size()]`.
     * @param target Destination peer hostname.
     * @throws std::invalid_argument If arguments are null or exceed transfer limits.
     */
    void send_file(const char *message, int message_len, char *shm, long int nbytes,
                   const std::string &target) override;

    /**
     * @brief Copy the file payload retained by `read_next_request()` into @p shm.
     * @param shm Writable destination buffer of at least @p bytes_expected bytes.
     * @param bytes_expected Exact byte count expected for the pending payload.
     * @param source Expected sender node name matching the pending frame.
     * @throws std::invalid_argument If @p shm is null or @p bytes_expected is negative.
     * @throws std::runtime_error If no matching pending file payload exists.
     */
    void recv_file(char *shm, long int bytes_expected, const std::string &source) override;

    /**
     * @brief Return the maximum file payload accepted in a single MTCL frame (4 GiB).
     * @return Maximum payload size in bytes.
     */
    long int max_file_transfer_size() const override;

    /**
     * @brief Connect to a discovered MTCL peer endpoint and perform the hostname handshake.
     *
     * Only the node with the lexicographically smaller hostname initiates the connection so two
     * servers never establish duplicate links. Silently ignores malformed tokens, self tokens, and
     * already-connected peers.
     *
     * @param target_token Advertised token formatted as `"PROTO:host:port"` or
     * `"PROTO:address:port|hostname"` (see `make_advertisement_token()`).
     */
    void connect_to(const std::string &target_token) override;
};

/**
 * @brief Build the endpoint token this server advertises to peers through `DiscoveryService`.
 *
 * Peers connect to the host in the token, which defaults to @p hostname (the node identifier used
 * throughout CAPIO). When `CAPIO_MTCL_ADVERTISE_HOST` is set (for example to an InfiniBand address
 * on a cluster whose hostname resolves to a management network), the token encodes that address
 * followed by `|<hostname>` so peers connect over the fast interface while still keying the
 * connection by @p hostname.
 *
 * @param proto MTCL transport protocol (e.g., `TCP`, `UCX`).
 * @param port Listening port string.
 * @param hostname Logical CAPIO node name of this server.
 * @return `"<proto>:<hostname>:<port>"` or `"<proto>:<advertise_host>:<port>|<hostname>"`.
 */
std::string make_advertisement_token(const std::string &proto, const std::string &port,
                                     const std::string &hostname);

#endif // MTCL_BACKEND_HPP

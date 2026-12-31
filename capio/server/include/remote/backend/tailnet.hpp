/**
 * @file tailnet.hpp
 * @brief Private virtual-network server backend (`TailnetBackend`) over Headscale and userspace
 * WireGuard (`libtailscale`).
 *
 * Built only when `CAPIO_ENABLE_TAILNET` is enabled (`CAPIO_HAS_TAILNET`). The underlying
 * transport (`TailnetNode`, `TailnetIdentity`, and `tailnet_status`) is isolated from server
 * globals so `capio-tools` can compile and join the same tailnet, while unit tests inject a fake
 * `TailnetBackend::Transport` without needing a network or `libtailscale`.
 */
#ifndef CAPIO_SERVER_REMOTE_BACKEND_TAILNET_HPP
#define CAPIO_SERVER_REMOTE_BACKEND_TAILNET_HPP

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "common/constants.hpp"
#include "remote/backend.hpp"
#include "remote/backend/tailnet/identity.hpp"
#include "utils/runtime_configuration.hpp"

/**
 * @brief CAPIO remote backend over a private virtual network (Headscale + userspace WireGuard).
 *
 * One thread—the `RemoteListener` thread calling `read_next_request()`—polls the listener,
 * wake-up `eventfd`, and every peer connection descriptor with `poll(2)`. Sends never block: each
 * peer owns an outgoing queue of framed messages (`17-byte header + request + optional file`, up
 * to 4 GiB per file payload), so two servers sending each other large files simultaneously cannot
 * deadlock.
 *
 * Connection establishment follows a deterministic tie-break rule: of any two tailnet servers,
 * only the one with the lexicographically smaller `tailnet_hostname` keeps an outgoing connection.
 * The larger-named server waits for the peer to connect, and makes at most one short throwaway
 * dial (`must_knock()`) once the peer stays online past `Liveness::knock` so WireGuard opens the
 * tunnel in both directions without waiting for its 5-second retry timer.
 *
 * Each side exchanges a hello frame carrying `<node_name>\0<workflow_name>`; peers from a
 * different workflow are rejected. A dedicated heartbeat thread sends periodic heartbeat frames,
 * and silent peers exceeding `Liveness::timeout` are removed and reported via
 * `RemoteReplies::serverLost()`. The backend also exposes `hasNetwork()` / `listenService()` /
 * `acceptService()` so `ControlService` listens exclusively inside the tailnet.
 */
class TailnetBackend : public Backend {
  protected:
    /**
     * @brief Abstract stream transport providing listener, accept, dial, and status operations.
     *
     * Separated from `TailnetBackend` so only `LibtailscaleTransport` (in
     * `tailnet_libtailscale.cpp`) depends on `TailnetNode` / `libtailscale`, allowing unit tests
     * to inject an in-process transport without network access.
     *
     * Every returned connection is a file descriptor supporting `read(2)`, `write(2)`, and
     * `poll(2)`, owned and closed by `TailnetBackend`. `listen()` is called once; `accept()`,
     * `status()`, and concurrent `dial()` calls may run simultaneously. The backend does not wait
     * for in-flight `dial()` calls, which may finish after `leave()`.
     */
    class Transport {
      public:
        /// @brief Destroy the transport.
        virtual ~Transport() = default;

        /**
         * @brief Open a listening descriptor on @p port inside the virtual network.
         * @param port Port that every server of the tailnet listens on.
         * @return Listener descriptor readable when a connection can be accepted, or `-1`.
         */
        virtual int listen(unsigned int port) = 0;

        /**
         * @brief Accept an incoming connection on @p listener.
         * @param listener Listener descriptor returned by `listen()`.
         * @return Accepted connection descriptor, or `-1` on error.
         */
        virtual int accept(int listener) = 0;

        /**
         * @brief Dial a peer node inside the virtual network.
         * @param host Name of the peer in the tailnet.
         * @param port Port that @p host listens on.
         * @return Connected descriptor to @p host on @p port, or `-1` on failure.
         */
        virtual int dial(const std::string &host, unsigned int port) = 0;

        /// @brief Leave the virtual network when the backend stops.
        virtual void leave() {}

        /**
         * @brief Read the virtual-network status JSON (see `Backend::status()`).
         * @return Status JSON payload for peer discovery.
         * @throws std::runtime_error If status cannot be read or the transport has none.
         */
        virtual std::string status() { throw std::runtime_error("this transport has no status"); }
    };

    /// @brief Timing thresholds used to detect silently vanished peers and open tunnels.
    struct Liveness {
        /// @brief Idle send interval after which a heartbeat frame is queued for a peer.
        std::chrono::milliseconds heartbeat{3000};
        /// @brief Idle receive duration after which a silent peer is dropped as dead.
        std::chrono::milliseconds timeout{15000};
        /// @brief Delay before `must_knock()` authorizes one short dial to open a WireGuard
        /// tunnel.
        std::chrono::milliseconds knock{1500};
    };

    /// @brief Workflow name of this server; peers advertising a different workflow are refused.
    std::string workflow_name;

  private:
    /// @brief Production `Transport` backed by `TailnetNode` (defined in
    /// `tailnet_libtailscale.cpp`).
    class LibtailscaleTransport;

    /**
     * @brief State of a single non-blocking peer connection, including partial frame buffers and
     * liveness timestamps.
     */
    struct Connection {
        int fd = -1; ///< Non-blocking connection file descriptor.
        /// @brief Tailnet host dialed when this server initiated the connection (empty if
        /// incoming).
        std::string dialed_host;
        /// @brief CAPIO node name learned from the peer's hello frame (empty until verified).
        std::string peer;
        std::vector<unsigned char> rx; ///< Receive buffer sized for the current header or frame.
        size_t rx_have = 0;            ///< Number of valid bytes currently buffered in `rx`.
        std::deque<std::vector<unsigned char>> tx; ///< Outgoing queue of complete wire frames.
        /// @brief Bytes already written from `tx.front()`.
        size_t tx_offset                            = 0;
        /// @brief Monotonic timestamp of the most recent successful read from the peer.
        std::chrono::steady_clock::time_point heard = std::chrono::steady_clock::now();
        /// @brief Monotonic timestamp of the most recent successful write to the peer.
        std::chrono::steady_clock::time_point told  = std::chrono::steady_clock::now();
    };

    /// @brief Decoded request frame (with optional attached file payload) awaiting dispatch.
    struct ReadyFrame {
        std::string source;              ///< CAPIO node name of the peer that sent the frame.
        std::string request;             ///< Textual request string (`<code> <content>`).
        std::vector<unsigned char> file; ///< Attached file payload (empty for request-only).
    };

    /// @brief Shared lifetime handle allowing detached dial threads to report results safely after
    /// backend destruction.
    struct Dials {
        std::mutex lock;       ///< Protects `owner` against destruction races.
        TailnetBackend *owner; ///< Owning backend, reset to `nullptr` in `~TailnetBackend()`.
    };

    std::shared_ptr<Transport> transport;  ///< Underlying virtual-network transport shared with
                                           ///< detached dial threads.
    std::shared_ptr<Dials> dials;          ///< Lifetime coordination block for dial threads.
    const unsigned int port;               ///< Tailnet port on which every CAPIO server listens.
    const std::string tailnet_hostname;    ///< This server's DNS name inside the tailnet.
    const std::string advertisement_token; ///< Discovery token (`"tailnet:<host>:<port>"`).
    const Liveness liveness;               ///< Heartbeat, timeout, and knock timing configuration.

    std::atomic_bool continue_execution{true}; ///< Cleared on `shutdown()`/`interrupt()`.
    int listener = -1;                         ///< Tailnet listener descriptor.
    int wake_fd  = -1;                         ///< Non-blocking `eventfd` waking `poll(2)`.

    std::mutex lock;                                      ///< Protects all mutable state below.
    std::vector<std::unique_ptr<Connection>> connections; ///< Active peer connections.
    std::set<std::string> dialing;                        ///< Tailnet hosts currently being dialed.

    /// @brief Tracking record for a smaller-named peer expected to initiate a connection to us.
    struct Awaited {
        std::chrono::steady_clock::time_point first; ///< When the peer was first seen online.
        std::chrono::steady_clock::time_point last;  ///< When the peer was most recently seen.
        bool knocked;                                ///< Whether `must_knock()` already fired.
    };
    /// @brief Smaller-named peers awaited to connect to this server, keyed by tailnet host.
    std::map<std::string, Awaited> awaited;
    /// @brief Unresponsive hosts and foreign-workflow peers already logged once to avoid spam.
    std::set<std::string> reported;
    /// @brief FIFO queue of decoded frames ready for `read_next_request()`.
    std::deque<ReadyFrame> ready;
    /// @brief Removed peer names awaiting `RemoteReplies::serverLost()` on the listener thread.
    std::vector<std::string> lost;
    /// @brief Frame currently being handled on the listener thread (owns any file payload for
    /// `recv_file()`).
    std::optional<ReadyFrame> pending_file;

    /// @brief Background thread sending periodic heartbeats while the listener may be busy.
    std::thread heartbeat_thread;
    /// @brief Condition variable waking `heartbeat_thread` immediately on `shutdown()`.
    std::condition_variable stopping;

    /// @brief Periodically enqueue heartbeat frames on idle connections until `shutdown()`.
    void send_heartbeats();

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
     * @brief Enqueue an encoded frame on @p target's transmit queue.
     * @param frame Complete serialized frame to send, discarded with a warning if @p target is
     * unavailable.
     * @param target Destination CAPIO node name.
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
     * @brief Locate a verified peer connection by CAPIO node name (caller holds `lock`).
     * @param peer CAPIO node name to find.
     * @return Pointer to the matching `Connection`, or `nullptr` if not connected.
     */
    Connection *find_peer(const std::string &peer);

    /**
     * @brief Complete an asynchronous dial attempt initiated by `connect_to()`.
     * @param host Tailnet name of the peer that was dialed.
     * @param fd Connected file descriptor, or `-1` if dialing failed or was a knock-only dial.
     * @param connects `true` for a real outgoing connection, `false` for a tunnel-opening knock
     * (see `must_knock()`).
     */
    void dialed(const std::string &host, int fd, bool connects);

    /**
     * @brief Decide whether to perform one short throwaway dial to open a WireGuard tunnel to a
     * peer that is supposed to connect to this server.
     *
     * Initial UDP packets between two newly joined nodes can be dropped, causing WireGuard to wait
     * 5 seconds before retrying. A single outbound knock after `Liveness::knock` opens the tunnel
     * in both directions.
     *
     * @param host Tailnet hostname just reported as online by discovery.
     * @return `true` once per online episode once @p host has remained unconnected for
     * `Liveness::knock`.
     */
    bool must_knock(const std::string &host);

    /**
     * @brief Wrap a newly accepted or dialed descriptor in a `Connection`, queue our hello frame,
     * and wake the listener loop (caller holds `lock`).
     * @param fd Connected descriptor.
     * @param dialed_host Tailnet hostname if dialed by this server, or empty if accepted.
     */
    void add_connection(int fd, std::string dialed_host);

    /**
     * @brief Close and destroy a peer connection and record its node name in `lost`.
     *
     * Must be called only on the listener thread while holding `lock`.
     *
     * @param connection Connection to remove and destroy.
     * @param reason Human-readable reason logged for the user.
     */
    void remove_connection(Connection *connection, const std::string &reason);

    /// @brief Signal `wake_fd` so `poll(2)` in `read_next_request()` returns immediately.
    void wake();

    /**
     * @brief Drain available bytes from @p connection and decode any complete frames (caller holds
     * `lock`).
     * @param connection Connection to read from.
     * @return `true` if the connection stays healthy, or `false` if closed or invalid.
     */
    bool read_from(Connection &connection);

    /**
     * @brief Flush queued transmit frames on @p connection without blocking (caller holds `lock`).
     * @param connection Connection to write to.
     * @return `true` if the connection stays healthy, or `false` on a fatal write error.
     */
    bool write_to(Connection &connection);

    /**
     * @brief Validate and process all complete wire frames currently buffered in @p connection's
     * receive buffer (caller holds `lock`).
     * @param connection Connection whose `rx` buffer was updated.
     * @return `true` on success, or `false` on protocol/workflow mismatch or duplicate peer.
     */
    bool decode_frames(Connection &connection);

    /**
     * @brief Join a Headscale tailnet via `libtailscale` without root or a TUN device.
     * @param control_url URL of the Headscale coordination server.
     * @param auth_key Pre-auth key, or empty string for interactive login URL authentication.
     * @param hostname Name of this server node in the tailnet.
     * @param state_dir Base directory for persistent per-server identity state.
     * @return `Transport` owning the `TailnetNode`, which leaves the tailnet on destruction.
     * @throws std::runtime_error If joining fails or `CAPIO_TAILNET_LIBTAILSCALE` is not compiled
     * in.
     */
    static std::unique_ptr<Transport> joinTailnet(const std::string &control_url,
                                                  const std::string &auth_key,
                                                  const std::string &hostname,
                                                  const std::string &state_dir);

  protected:
    /**
     * @brief Construct a backend over an injected @p transport (used by unit tests and delegating
     * production constructor).
     * @param transport Source of virtual-network connections and status.
     * @param tailnet_hostname Name of this server in the tailnet, which peers dial.
     * @param port Port on which every server listens.
     * @param liveness Heartbeat, timeout, and knock timing parameters.
     * @throws std::runtime_error If the listener or wake-up `eventfd` cannot be created.
     */
    TailnetBackend(std::unique_ptr<Transport> transport, std::string tailnet_hostname,
                   unsigned int port, Liveness liveness);

  public:
    /**
     * @brief Create the global `TailnetBackend` from server configuration and assign it to
     * `backend`, exiting on configuration or join failure.
     * @param configuration Resolved server settings.
     */
    static void make(const RuntimeConfiguration &configuration);

    /**
     * @brief Join a Headscale tailnet with `libtailscale` and start listening for CAPIO peers.
     * @param control_url URL of the Headscale coordination server.
     * @param auth_key Pre-auth key (ephemeral node), or empty string to authenticate via a
     * printed login URL and keep the identity across restarts.
     * @param tailnet_hostname Name of this server in the tailnet, which peers dial.
     * @param state_dir Base directory where the node keeps its identity (see `TailnetIdentity`).
     * @param port Port on which every server listens.
     * @throws std::runtime_error If the node cannot join or `libtailscale` is not compiled in.
     */
    TailnetBackend(const std::string &control_url, const std::string &auth_key,
                   const std::string &tailnet_hostname, const std::string &state_dir,
                   unsigned int port);

    /// @brief Stop heartbeats and polling, detach pending dials, close sockets, and leave the
    /// tailnet.
    ~TailnetBackend() override;

    /// @brief Stop the listener loop and wake `read_next_request()` from any thread.
    void shutdown();

    /**
     * @brief Interrupt `read_next_request()` by calling `shutdown()`.
     * @return Always `true`.
     */
    bool interrupt() override;

    /**
     * @brief Poll the listener and peer sockets until a request frame is ready or shutdown occurs.
     *
     * Also drains `lost` via `RemoteReplies::serverLost()` outside `lock`, accepts incoming
     * connections, expires silent peers beyond `Liveness::timeout`, and flushes queued writes.
     *
     * @return Decoded `RemoteRequest`, or an empty request once stopped.
     */
    RemoteRequest read_next_request() override;

    /// @brief Start `DiscoveryService` to discover tailnet peers and feed them to `connect_to()`.
    void handshake_servers() override;

    /**
     * @brief Return a snapshot of this server's node name and all verified peer node names.
     * @return Set of connected CAPIO server node names.
     */
    const std::set<std::string> get_nodes() override;

    /**
     * @brief Check whether @p server is this node or has a verified active connection.
     * @param server CAPIO node name to check.
     * @return `true` if @p server is connected.
     */
    bool isConnected(const std::string &server) override;

    /**
     * @brief Return the tailnet node status JSON from the underlying transport.
     * @return JSON string from Tailscale's local status API.
     * @throws std::runtime_error If the transport cannot provide status.
     */
    std::string status() override { return transport->status(); }

    /**
     * @brief Report that `TailnetBackend` runs on its own virtual network.
     * @return Always `true`.
     */
    [[nodiscard]] bool hasNetwork() const override { return true; }

    /**
     * @brief Listen on @p port inside the tailnet using the backend's transport.
     * @param port Service port inside the tailnet.
     * @return Listener descriptor, or `-1` on error.
     */
    int listenService(unsigned int port) override { return transport->listen(port); }

    /**
     * @brief Accept a connection on a listener returned by `listenService()`.
     * @param listener Listener descriptor returned by `listenService()`.
     * @return Accepted connection descriptor, or `-1` on error.
     */
    int acceptService(int listener) override { return transport->accept(listener); }

    /**
     * @brief Validate and enqueue a request-only frame for @p target.
     * @param message Non-null serialized request buffer.
     * @param message_len Byte length in `[1, CAPIO_SERVER_REQUEST_MAX_SIZE]`.
     * @param target Destination CAPIO node name.
     * @throws std::invalid_argument If @p message is null or @p message_len is out of range.
     */
    void send_request(const char *message, int message_len, const std::string &target) override;

    /**
     * @brief Validate and enqueue a combined request-and-file frame for @p target.
     * @param message Non-null serialized request buffer.
     * @param message_len Byte length in `[1, CAPIO_SERVER_REQUEST_MAX_SIZE]`.
     * @param shm Payload buffer (must be non-null when @p nbytes is positive).
     * @param nbytes Payload size in `[0, max_file_transfer_size()]`.
     * @param target Destination CAPIO node name.
     * @throws std::invalid_argument If arguments are null or exceed transfer limits.
     */
    void send_file(const char *message, int message_len, char *shm, long int nbytes,
                   const std::string &target) override;

    /**
     * @brief Copy the file payload associated with the current `read_next_request()` frame into
     * @p shm.
     * @param shm Writable destination buffer of at least @p bytes_expected bytes.
     * @param bytes_expected Exact expected payload byte count.
     * @param source Expected CAPIO node name of the sender.
     * @throws std::invalid_argument If @p shm is null or @p bytes_expected is negative.
     * @throws std::runtime_error If no matching pending file payload is available.
     */
    void recv_file(char *shm, long int bytes_expected, const std::string &source) override;

    /**
     * @brief Return the maximum file payload accepted in a single tailnet frame (4 GiB).
     * @return Maximum payload size in bytes.
     */
    long int max_file_transfer_size() const override;

    /**
     * @brief Initiate a non-blocking background dial (or tunnel-opening knock) to a discovered
     * peer.
     *
     * Only the peer with the smaller `tailnet_hostname` establishes a persistent connection; the
     * larger-named peer waits and performs at most one throwaway knock via `must_knock()`.
     *
     * @param target_token Peer token formatted as `"tailnet:<tailnet host>:<port>"`.
     */
    void connect_to(const std::string &target_token) override;
};

#endif // CAPIO_SERVER_REMOTE_BACKEND_TAILNET_HPP

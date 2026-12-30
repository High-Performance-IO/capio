/**
 * @file backend.hpp
 * @brief Base server-to-server communication interface (`Backend`) and decoded remote request
 * container (`RemoteRequest`).
 *
 * CAPIO servers exchange textual, NUL-terminated requests prefixed by a 4-digit code over an
 * active `Backend` implementation (`NoneBackend`, `MTCLBackend`, optional `MPIBackend` /
 * `MPISYNCBackend`, and optional `TailnetBackend`). Backends that support dynamic membership
 * implement `isConnected()` and `interrupt()`, and report peer losses to
 * `RemoteReplies::serverLost()` so clients waiting on a vanished peer receive
 * `CAPIO_REPLY_SERVER_LOST` instead of hanging indefinitely.
 */
#ifndef CAPIO_SERVER_REMOTE_BACKEND_HPP
#define CAPIO_SERVER_REMOTE_BACKEND_HPP
#include <charconv>
#include <limits>
#include <set>
#include <string>

/**
 * @brief Parsed server-to-server request delivered by `Backend::read_next_request()`.
 *
 * Remote wire messages follow the format `<code> <content>`, where `<code>` is a 4-digit decimal
 * `CAPIO_SERVER_REQUEST_*` code followed by a single space and the payload arguments (with any
 * path placed last so spaces are preserved). If the raw buffer is malformed or empty (for example
 * on backend shutdown), `get_code()` returns `-1`.
 */
class RemoteRequest {
    const std::string _source; ///< Node name of the peer server that sent this request.
    std::string _content;      ///< Request payload after the 4-digit code and separating space.
    int _code = -1;            ///< Parsed `CAPIO_SERVER_REQUEST_*` code, or `-1` if invalid.

  public:
    /**
     * @brief Parse a raw remote request received from @p source.
     * @param buf_recv Raw wire buffer containing `<code> <content>`.
     * @param source Node name of the peer server that sent the request.
     */
    RemoteRequest(std::string buf_recv, std::string source);

    /**
     * @brief Parse a raw remote request from a heap-allocated C string and take ownership of it.
     * @param buf_recv Heap-allocated (`new char[]`) NUL-terminated request buffer, freed via
     * `delete[]` by this constructor (may be `nullptr`).
     * @param source Node name of the peer server that sent the request.
     */
    RemoteRequest(char *buf_recv, const std::string &source);

    /**
     * @brief Return the source node name of the request.
     * @return Reference to the sending server's node name (empty on shutdown).
     */
    [[nodiscard]] const std::string &get_source() const;

    /**
     * @brief Return the NUL-terminated request arguments following the 4-digit request code.
     * @return Pointer to the parsed request content string.
     */
    [[nodiscard]] const char *get_content() const;

    /**
     * @brief Return the parsed `CAPIO_SERVER_REQUEST_*` code.
     * @return Non-negative request code, or `-1` if the message was empty or malformed.
     */
    [[nodiscard]] int get_code() const;
};

/**
 * @brief Abstract interface for CAPIO server-to-server communication backends.
 *
 * Concrete backends (`NoneBackend`, `MTCLBackend`, optional `MPIBackend` / `MPISYNCBackend`, and
 * optional `TailnetBackend`) implement peer discovery/handshaking, framing and payload
 * association for `send_file()`/`recv_file()`, liveness reporting (`isConnected()` and
 * `RemoteReplies::serverLost()`), and shutdown interruption (`interrupt()`).
 *
 * `send_file()` and `recv_file()` require non-interleavable framing between the textual request
 * and its binary file payload so that the payload received by `recv_file()` is strictly
 * associated with the request just returned by `read_next_request()`.
 */
class Backend {
  protected:
    int n_servers;         ///< Number of servers known at backend initialization (default `1`).
    std::string node_name; ///< Identifier of this server node (defaults to `gethostname()`).

  public:
    /**
     * @brief Initialize the base backend state and query the local hostname.
     * @param node_name_max_length Maximum hostname buffer length to allocate.
     */
    explicit Backend(unsigned int node_name_max_length);

    /// @brief Destroy the backend and release transport resources.
    virtual ~Backend() = default;

    /**
     * @brief Return this server's node name as configured by the backend.
     * @return Reference to the local server node name.
     */
    [[nodiscard]] const std::string &get_node_name() const;

    /**
     * @brief Return the set of all CAPIO server node names currently known to this backend.
     * @return Set of connected server node names, always including this server's own node name.
     */
    virtual const std::set<std::string> get_nodes();

    /**
     * @brief Check whether another server is currently connected.
     * @param server Name of the peer server to check.
     * @return `true` if @p server is connected (or is this server). The default implementation
     * checks membership in `get_nodes()`.
     */
    [[nodiscard]] virtual bool isConnected(const std::string &server);

    /**
     * @brief Return the state of the virtual network that this backend runs on.
     *
     * Used by `HeadscaleDiscoveryInterface` to inspect peers in the tailnet. Only `TailnetBackend`
     * provides a status (the JSON returned by Tailscale's `GET /localapi/v0/status`).
     *
     * @return Virtual-network status payload, or an empty string if the backend has none.
     * @throws std::runtime_error If the backend has a status source and cannot read it.
     */
    virtual std::string status();

    /**
     * @brief Report whether the backend provides its own virtual network for `listenService()`.
     * @return `true` for backends with an overlay network (`TailnetBackend`), `false` by default.
     */
    [[nodiscard]] virtual bool hasNetwork() const { return false; }

    /**
     * @brief Listen for an auxiliary server service (such as `ControlService`) on the backend's
     * virtual network so only members of that network can reach it.
     * @param port Service port number on the backend's virtual network.
     * @return Listener descriptor readable when a connection can be accepted, or `-1` if the
     * backend has no virtual network or cannot listen (the default).
     */
    virtual int listenService(unsigned int port);

    /**
     * @brief Accept a connection on a listener created by `listenService()`.
     * @param listener Listener descriptor returned by `listenService()`.
     * @return Connected descriptor usable with `read(2)` and `write(2)`, or `-1` on error or if
     * unsupported.
     */
    virtual int acceptService(int listener);

    /**
     * @brief Report whether monitoring clients connect directly through this backend.
     *
     * When `true` (as in `MTCLBackend`), the backend accepts monitor connections alongside server
     * peers and bridges them to `ControlService::connect()`.
     *
     * @return `true` if the backend accepts monitor connections directly, `false` by default.
     */
    [[nodiscard]] virtual bool acceptsMonitors() const { return false; }

    /**
     * @brief Establish initial connectivity or start peer discovery across CAPIO servers.
     */
    virtual void handshake_servers() = 0;

    /**
     * @brief Unblock the active `read_next_request()` call and cause subsequent calls to return
     * immediately during server shutdown.
     *
     * Backends that support interruption return `true` so `RemoteListener::stop()` can wait for
     * the listener thread to exit cleanly before tearing down managers and the backend.
     *
     * @return `true` if interruption is supported, or `false` by default (for example MPI).
     */
    virtual bool interrupt();

    /**
     * @brief Block until the next incoming remote request arrives from any peer server.
     *
     * Called exclusively by the `RemoteListener` thread. Returns an empty `RemoteRequest` (with
     * `get_code() == -1`) once interrupted for shutdown.
     *
     * @return Decoded `RemoteRequest` containing the source node name, request code, and payload.
     */
    virtual RemoteRequest read_next_request() = 0;

    /**
     * @brief Send a request followed by its file payload as one non-interleavable transfer.
     *
     * The request identifies and describes the payload. Backends may encode both parts in one
     * transport message or serialize multiple transport messages, but no other request may be
     * inserted between them.
     *
     * @param message Serialized request associated with the file payload.
     * @param message_len Number of valid bytes in @p message.
     * @param shm Buffer containing the file payload.
     * @param nbytes Number of payload bytes to send from @p shm (must not exceed
     * `max_file_transfer_size()`).
     * @param target Destination server node name.
     */
    virtual void send_file(const char *message, int message_len, char *shm, long int nbytes,
                           const std::string &target) = 0;

    /**
     * @brief Receive the file payload associated with the current request.
     *
     * Blocks until the expected payload is available or the backend reports an error. Must be
     * called on the `RemoteListener` thread while handling the request returned by
     * `read_next_request()`.
     *
     * @param shm Writable destination buffer of at least @p bytes_expected bytes.
     * @param bytes_expected Exact number of payload bytes expected.
     * @param source Node name of the server that sent the current request.
     */
    virtual void recv_file(char *shm, long int bytes_expected, const std::string &source) = 0;

    /**
     * @brief Return the largest file payload that `send_file()` accepts in a single transfer.
     *
     * Replies to remote reads are capped at this limit; readers request any remaining bytes in
     * subsequent operations.
     *
     * @return Maximum payload size in bytes (`std::numeric_limits<long int>::max()` by default).
     */
    virtual long int max_file_transfer_size() const { return std::numeric_limits<long int>::max(); }

    /**
     * @brief Send a textual server-to-server request without an attached file payload.
     * @param message NUL-terminated serialized request buffer (typically built by
     * `server_request()`).
     * @param message_len Number of valid bytes in @p message.
     * @param target Destination server node name.
     */
    virtual void send_request(const char *message, int message_len, const std::string &target) = 0;

    /**
     * @brief Connect this server instance to a peer server discovered via `DiscoveryService`.
     * @param target Backend-specific connection token identifying the remote server.
     */
    virtual void connect_to(const std::string &target) = 0;
};

#endif // CAPIO_SERVER_REMOTE_BACKEND_HPP

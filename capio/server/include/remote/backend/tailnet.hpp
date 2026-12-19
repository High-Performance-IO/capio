#ifndef CAPIO_SERVER_REMOTE_BACKEND_TAILNET_HPP
#define CAPIO_SERVER_REMOTE_BACKEND_TAILNET_HPP

#include <atomic>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include "common/constants.hpp"
#include "remote/backend.hpp"
#include "remote/tailnet_status.hpp"

/**
 * @brief Source of the stream connections of the tailnet backend.
 *
 * Every connection is a file descriptor on which read(2), write(2) and poll(2) work, as the ones
 * of libtailscale are. The backend sets them non-blocking. Implementations are the one of
 * libtailscale (a userspace WireGuard node that enrolls in Headscale) and the fake ones of the
 * tests.
 */
class TailnetTransport {
  public:
    virtual ~TailnetTransport() = default;

    /// @return A listener that is readable when a connection can be accepted
    virtual int listen(unsigned int port) = 0;

    /// @return The connection accepted on @p listener, or -1
    virtual int accept(int listener) = 0;

    /// @param host Name of the peer in the tailnet
    /// @return A connection to @p host on @p port, or -1
    virtual int dial(const std::string &host, unsigned int port) = 0;

    /// @return The status of the node, see TailnetStatusSource
    virtual std::string status() { throw std::runtime_error("this transport has no status"); }
};

/**
 * @brief CAPIO remote backend over a private virtual network (Headscale + userspace WireGuard).
 *
 * One thread, the one calling read_next_request(), polls the listener and every peer. Sends never
 * block: a frame is appended to the queue of its peer, which is written as the peer accepts data.
 * As receives are never blocked behind sends either, two servers that send each other frames
 * larger than the socket buffers at the same time cannot deadlock.
 *
 * Frames have the layout of the MTCL backend (see tailnet_backend.cpp), plus a hello frame that
 * each side sends first to tell the CAPIO node name of its end.
 */
class TailnetBackend : public Backend, public TailnetStatusSource {
    /// @brief A connection to a peer, with the state of the frame being read and the frames to
    /// write
    struct Connection {
        int fd = -1;
        /// Name of the peer in the tailnet, when this side dialed it
        std::string dialed_host;
        /// CAPIO node name of the peer, known after its hello frame
        std::string peer;
        std::vector<unsigned char> rx;
        size_t rx_have = 0;
        std::deque<std::vector<unsigned char>> tx;
        size_t tx_offset = 0;
    };

    /// @brief A frame that was received and not yet returned by read_next_request()
    struct ReadyFrame {
        std::string source;
        std::string request;
        std::vector<unsigned char> file;
    };

    std::unique_ptr<TailnetTransport> transport;
    const unsigned int port;
    const std::string tailnet_hostname;
    const std::string advertisement_token;

    std::atomic_bool continue_execution{true};
    int listener = -1;
    int wake_fd  = -1;

    /// Protects the connections and everything below
    std::mutex lock;
    std::vector<std::unique_ptr<Connection>> connections;
    std::deque<ReadyFrame> ready;
    std::optional<ReadyFrame> pending_file;

    void send_frame(unsigned char type, const char *message, size_t message_len, const char *file,
                    size_t file_len, const std::string &target);
    Connection *find_peer(const std::string &peer);
    void add_connection(int fd, std::string dialed_host);
    void remove_connection(Connection *connection);
    void wake();
    /// @return false if the connection must be removed
    bool read_from(Connection &connection);
    bool write_to(Connection &connection);
    bool decode_frames(Connection &connection);

  public:
    /**
     * @param transport Source of the connections
     * @param tailnet_hostname Name of this server in the tailnet, which peers dial
     * @param port Port on which every server listens
     * @throws std::runtime_error If the listener cannot be created.
     */
    TailnetBackend(std::unique_ptr<TailnetTransport> transport, std::string tailnet_hostname,
                   unsigned int port);

    ~TailnetBackend() override;

    /// Make read_next_request() return an empty request; it can be called from any thread
    void shutdown();

    RemoteRequest read_next_request() override;

    /// Peers are found by the discovery service, which calls connect_to()
    void handshake_servers() override;

    const std::set<std::string> get_nodes() override;

    std::string tailnet_status() override { return transport->status(); }

    void send_request(const char *message, int message_len, const std::string &target) override;

    void send_file(const char *message, int message_len, char *shm, long int nbytes,
                   const std::string &target) override;

    void recv_file(char *shm, long int bytes_expected, const std::string &source) override;

    long int max_file_transfer_size() const override;

    /// @param target_token "tailnet:<tailnet host>:<port>"
    void connect_to(const std::string &target_token) override;
};

/**
 * @brief The name that a machine takes in the tailnet when none is configured.
 *
 * A tailnet name is a DNS label: the first label of @p host_name (up to the first dot), in lower
 * case, with every character that is not a letter, a digit or '-' replaced by '-', at most 63
 * characters, not starting or ending with '-'. A host name that gives nothing is "capio".
 */
std::string tailnet_hostname_from(const std::string &host_name);

#ifdef CAPIO_HAS_LIBTAILSCALE
/**
 * @brief Join a Headscale tailnet with libtailscale, without root and without a TUN device.
 * @param auth_key Pre-auth key (never logged). Empty: the node logs in by a URL, which is printed.
 * @param tag Tag that the node asks Headscale for once it has joined (empty: none). Headscale gives
 * it only if the policy lets the user of the node have it (`tagOwners`).
 * @throws std::runtime_error If the node cannot join the tailnet.
 */
std::unique_ptr<TailnetTransport> make_libtailscale_transport(const std::string &control_url,
                                                              const std::string &auth_key,
                                                              const std::string &hostname,
                                                              const std::string &state_dir,
                                                              const std::string &tag);
#endif

#endif // CAPIO_SERVER_REMOTE_BACKEND_TAILNET_HPP

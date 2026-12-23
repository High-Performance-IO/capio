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
#include "utils/runtime_configuration.hpp"

/**
 * @brief CAPIO remote backend over a private virtual network (Headscale + userspace WireGuard).
 *
 * One thread, the one calling read_next_request(), polls the listener and every peer. Sends never
 * block: a frame is appended to the queue of its peer, which is written as the peer accepts data.
 * As receives are never blocked behind sends either, two servers that send each other frames
 * larger than the socket buffers at the same time cannot deadlock.
 *
 * Frames have the layout of the MTCL backend (see tailnet_backend.cpp), plus a hello frame that
 * each side sends first to tell the CAPIO node name of its end and its workflow, and a heartbeat
 * frame. A server of another workflow is not a peer: its connection is closed.
 *
 * A peer that crashes, or loses its network, does not close its connection. So each side sends a
 * heartbeat when it has nothing else to send, and removes a peer that it hears nothing from for too
 * long. The peer connects again, if it comes back, at the next discovery.
 */
class TailnetBackend : public Backend {
  protected:
    /**
     * @brief The part of the backend that touches the network: where its connections come from.
     *
     * @section what What it does
     * It opens the stream connections that the backend sends its frames on: it listens for the
     * peers that dial this server, accepts them, and dials the peers that this server finds in the
     * tailnet. It knows nothing of CAPIO. Frames, the hello that tells the node names, the polling
     * thread, the queue of each peer and the rules that keep large simultaneous transfers from
     * deadlocking are all in TailnetBackend, which only needs connections that it can read(2),
     * write(2) and poll(2).
     *
     * @section why Why it is a class of its own
     * - **The network is only reached here.** The implementation of the server, made with
     *   libtailscale (tailnet_libtailscale.cpp), starts a userspace WireGuard node, enrolls it in
     *   Headscale (by pre-auth key, or by a URL that the user opens), and returns the sockets of
     *   that node. Nothing else in the backend depends on libtailscale, which is why the backend,
     *   and its tests, build without it (CAPIO_TAILNET_LIBTAILSCALE=OFF).
     * - **The backend can be tested alone.** The unit tests give it, through a subclass of the
     *   backend (the class is protected: it is only for the backend and its subclasses), a
     *   transport whose connections are socket pairs inside the process, so that frames,
     *   malformed input, peers that leave and come back, and two servers that send each other
     *   large files at once run without Headscale, a network or Go.
     *
     * @section contract Contract
     * - Every connection is a file descriptor on which read(2), write(2), poll(2) and close(2)
     *   work. The backend makes it non-blocking and closes it, and the listener, when it stops: the
     *   transport does not keep a descriptor that it handed out.
     * - listen() is called once, by the constructor of the backend. accept() is called by the
     *   thread that polls, status() by the discovery service, and each dial() by a thread of its
     *   own: an implementation must allow them at the same time.
     * - dial() may take as long as it likes: the backend does not wait for it when it stops. It may
     *   still be running after leave().
     * - A failure of listen(), accept() or dial() is a negative return value, not an exception: the
     *   backend retries a failed dial at the next discovery. status() throws
     *   std::runtime_error.
     */
    class Transport {
      public:
        virtual ~Transport() = default;

        /// @param port Port that every server of the tailnet listens on
        /// @return A listener that is readable when a connection can be accepted, or -1
        virtual int listen(unsigned int port) = 0;

        /// @return The connection accepted on @p listener, or -1
        virtual int accept(int listener) = 0;

        /// @param host Name of the peer in the tailnet
        /// @param port Port that @p host listens on
        /// @return A connection to @p host on @p port, or -1
        virtual int dial(const std::string &host, unsigned int port) = 0;

        /// Leave the network, when the backend stops. Nothing but a dial() still running uses the
        /// transport after that
        virtual void leave() {}

        /**
         * @return The status of the node of this server, as `GET /localapi/v0/status` of
         * Tailscale answers it, see Backend::status()
         * @throws std::runtime_error If it cannot be read, or the transport has no status (the
         * default: only a transport that joins a real tailnet has one).
         */
        virtual std::string status() { throw std::runtime_error("this transport has no status"); }
    };

    /// @brief How a peer that is gone without closing its connection is found out
    struct Liveness {
        /// A peer that got nothing for this long is sent a heartbeat
        std::chrono::milliseconds heartbeat{3000};
        /// A peer that sent nothing, not even heartbeats, for this long is removed
        std::chrono::milliseconds timeout{15000};
        /// How long to wait for a peer to connect before must_knock() returns true
        std::chrono::milliseconds knock{1500};
    };

    /// Workflow of this server: only the servers of the same one are peers
    std::string workflow_name;

  private:
    /// The Transport of the server, made with libtailscale (defined in tailnet_libtailscale.cpp)
    class LibtailscaleTransport;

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
        size_t tx_offset                            = 0;
        /// When something was last received from the peer, and last written to it
        std::chrono::steady_clock::time_point heard = std::chrono::steady_clock::now();
        std::chrono::steady_clock::time_point told  = std::chrono::steady_clock::now();
    };

    /// @brief A frame that was received and not yet returned by read_next_request()
    struct ReadyFrame {
        std::string source;
        std::string request;
        std::vector<unsigned char> file;
    };

    /**
     * @brief What a thread that dials shares with the backend, which may be gone when the dial
     * ends: a machine that has just crashed takes minutes to be found unreachable.
     */
    struct Dials {
        std::mutex lock;
        TailnetBackend *owner; ///< the backend, nullptr once it is gone
    };

    /// Shared with the threads that dial
    std::shared_ptr<Transport> transport;
    std::shared_ptr<Dials> dials;
    const unsigned int port;
    const std::string tailnet_hostname;
    const std::string advertisement_token;
    const Liveness liveness;

    std::atomic_bool continue_execution{true};
    int listener = -1;
    int wake_fd  = -1;

    /// Protects the connections and everything below
    std::mutex lock;
    std::vector<std::unique_ptr<Connection>> connections;
    /// Hosts that a thread is dialing
    std::set<std::string> dialing;
    /// @brief A host that should connect to this server, and has not done so yet
    struct Awaited {
        std::chrono::steady_clock::time_point first; ///< When it was first seen online
        std::chrono::steady_clock::time_point last;  ///< When it was last seen online
        bool knocked;                                ///< Whether must_knock() returned true
    };
    /// The hosts that should connect to this server, by name
    std::map<std::string, Awaited> awaited;
    /// Hosts that do not answer, and servers of other workflows, that the user was told of
    std::set<std::string> reported;
    std::deque<ReadyFrame> ready;
    /// Peers whose connection was removed, until read_next_request() tells the server
    std::vector<std::string> lost;
    std::optional<ReadyFrame> pending_file;

    /// Sends the heartbeats: the listening thread may be busy with a request for a while
    std::thread heartbeat_thread;
    std::condition_variable stopping;

    void send_heartbeats();
    void send_frame(unsigned char type, const char *message, size_t message_len, const char *file,
                    size_t file_len, const std::string &target);
    Connection *find_peer(const std::string &peer);
    /// A dial of @p host ended, with the connection @p fd, or -1
    /// @param host Name of the host
    /// @param fd The connection
    /// @param connects false if the dial was only made to open the tunnel, see must_knock()
    void dialed(const std::string &host, int fd, bool connects);
    /**
     * @brief Decide whether to open a short connection to a host that should connect to this
     * server.
     *
     * When two nodes have just joined the tailnet, the first packets between them are often lost,
     * because neither knows yet where to reach the other. WireGuard then waits 5 seconds before it
     * tries again. Each side has its own timer, so a connection attempt from this side, made a
     * little later, opens the tunnel for both. The attempt of the host, which is still waiting,
     * then succeeds immediately.
     *
     * @param host Name of the host, which the discovery has just reported as online
     * @return true once each time the host comes online, if it has not connected within
     * Liveness::knock
     */
    bool must_knock(const std::string &host);
    void add_connection(int fd, std::string dialed_host);
    /// Only the listening thread removes connections, so that it knows of a loss before it reads
    /// the next connection of the same peer
    /// @param connection The connection, which is destroyed
    /// @param reason Why, for the user: it is only shown for a peer that told its name
    void remove_connection(Connection *connection, const std::string &reason);
    void wake();
    /// @return false if the connection must be removed
    bool read_from(Connection &connection);
    bool write_to(Connection &connection);
    bool decode_frames(Connection &connection);

    /**
     * @brief Join a Headscale tailnet with libtailscale, without root and without a TUN device.
     * @return The transport of the node, which leaves the tailnet when it is destroyed
     * @throws std::runtime_error If the node cannot join, or libtailscale is not compiled in.
     * @see the constructor for the parameters
     */
    static std::unique_ptr<Transport> joinTailnet(const std::string &control_url,
                                                  const std::string &auth_key,
                                                  const std::string &hostname,
                                                  const std::string &state_dir);

  protected:
    /**
     * @brief A backend over the connections of @p transport: for the tests, which give it one
     * that does not need a network.
     * @param transport Source of the connections
     * @param tailnet_hostname Name of this server in the tailnet, which peers dial
     * @param port Port on which every server listens
     * @param liveness When a silent peer is removed
     * @throws std::runtime_error If the listener cannot be created.
     */
    TailnetBackend(std::unique_ptr<Transport> transport, std::string tailnet_hostname,
                   unsigned int port, Liveness liveness);

  public:
    /**
     * @brief Create the server backend from the server configuration. The server exits, after it
     * says why, if the configuration has no control URL, or the node cannot join the tailnet.
     * @param configuration Resolved server settings.
     */
    static void make(const RuntimeConfiguration &configuration);

    /**
     * @brief A backend over a node that joins a Headscale tailnet with libtailscale.
     * @param control_url URL of Headscale
     * @param auth_key Pre-auth key (never logged). Empty: the node logs in by a URL, which is
     * printed, and it is not ephemeral: it keeps its identity in @p state_dir, so that the next
     * start does not enroll again.
     * @param tailnet_hostname Name of this server in the tailnet, which peers dial
     * @param state_dir Directory where the node keeps its identity, in a subdirectory of its own:
     * see TailnetIdentity
     * @param port Port on which every server listens
     * @throws std::runtime_error If the node cannot join the tailnet, or libtailscale is not
     * compiled in (CAPIO_TAILNET_LIBTAILSCALE).
     */
    TailnetBackend(const std::string &control_url, const std::string &auth_key,
                   const std::string &tailnet_hostname, const std::string &state_dir,
                   unsigned int port);

    ~TailnetBackend() override;

    /// Make read_next_request() return an empty request; it can be called from any thread
    void shutdown();

    bool interrupt() override;

    RemoteRequest read_next_request() override;

    /// Peers are found by the discovery service, which calls connect_to()
    void handshake_servers() override;

    const std::set<std::string> get_nodes() override;

    bool isConnected(const std::string &server) override;

    std::string status() override { return transport->status(); }

    void send_request(const char *message, int message_len, const std::string &target) override;

    void send_file(const char *message, int message_len, char *shm, long int nbytes,
                   const std::string &target) override;

    void recv_file(char *shm, long int bytes_expected, const std::string &source) override;

    long int max_file_transfer_size() const override;

    /// Starts the connection, and does not wait for it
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

/**
 * @brief The private directory where the node of one server keeps its identity.
 *
 * Servers often start in the same directory, on machines that share a file system. With the same
 * identity they are one node for Headscale: they cannot see each other, and each one that starts
 * takes the place of the one before. So each server has a subdirectory with its name in the
 * tailnet, and holds a lock on it: another server with the same name does not start, instead of
 * using the same identity.
 */
class TailnetIdentity {
    std::string directory;
    int lock_fd = -1;

  public:
    /**
     * @brief Create the directory, if it is not there, and lock it.
     * @param base Directory that the servers may share, as it is configured
     * @param tailnet_hostname Name of the server in the tailnet, which is unique there
     * @throws std::runtime_error If the directory cannot be created, or another server uses it.
     */
    TailnetIdentity(const std::string &base, const std::string &tailnet_hostname);

    /// Leave the directory to the next server with this name
    ~TailnetIdentity();

    TailnetIdentity(const TailnetIdentity &)            = delete;
    TailnetIdentity &operator=(const TailnetIdentity &) = delete;

    /// @return The directory of this server, a subdirectory of the configured one
    [[nodiscard]] const std::string &path() const { return directory; }
};

#endif // CAPIO_SERVER_REMOTE_BACKEND_TAILNET_HPP

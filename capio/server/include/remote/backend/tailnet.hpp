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
 * One thread, the one that calls read_next_request(), polls the listener and every peer. Sends
 * never block: each peer has a queue of frames, so two servers that send each other large files at
 * once cannot deadlock.
 *
 * Each side first sends a hello with its node name and its workflow: a server of another workflow
 * is refused. A peer that stays silent for too long is removed, as a machine that crashes does not
 * close its connections. The frames are described in tailnet_backend.cpp.
 */
class TailnetBackend : public Backend {
  protected:
    /**
     * @brief Opens the connections that the backend sends its frames on.
     *
     * It is a class of its own so that only its implementation depends on libtailscale, and the
     * tests can use one that needs no network.
     *
     * Every connection is a file descriptor for read(2), write(2) and poll(2), which the backend
     * closes. listen() is called once; accept(), status() and any number of dial() may run at the
     * same time. The backend never waits for a dial(), which may still run after leave().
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

        /// Leave the network, when the backend stops
        virtual void leave() {}

        /**
         * @return The status of the node of this server, see Backend::status()
         * @throws std::runtime_error If it cannot be read, or the transport has none (the default).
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

    /// @brief What a thread that dials shares with the backend, which may be gone when the dial
    /// ends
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
     * @brief Whether to open a short connection to a host that should connect to this server.
     *
     * The first packets between two new nodes are often lost, and WireGuard then waits 5 seconds
     * before it tries again. An attempt from this side opens the tunnel for both.
     *
     * @param host Name of the host, which the discovery has just reported as online
     * @return true once each time the host comes online, if it has not connected within
     * Liveness::knock
     */
    bool must_knock(const std::string &host);
    void add_connection(int fd, std::string dialed_host);
    /// Only the listening thread may call it
    /// @param connection The connection, which is destroyed
    /// @param reason Why, for the user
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
     * @brief A backend over the connections of @p transport, for the tests.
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
     * @brief Create the backend of the server, which exits if the node cannot join the tailnet.
     * @param configuration Resolved server settings.
     */
    static void make(const RuntimeConfiguration &configuration);

    /**
     * @brief A backend over a node that joins a Headscale tailnet with libtailscale.
     * @param control_url URL of Headscale
     * @param auth_key Pre-auth key. Empty: the node logs in by a URL, which is printed, and keeps
     * its identity for the next start.
     * @param tailnet_hostname Name of this server in the tailnet, which peers dial
     * @param state_dir Directory where the node keeps its identity, see TailnetIdentity
     * @param port Port on which every server listens
     * @throws std::runtime_error If the node cannot join, or libtailscale is not compiled in.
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

    /// @brief Listen on @p port of the tailnet, with the transport of the backend
    int listenService(unsigned int port) override { return transport->listen(port); }

    /// @brief Accept a connection on a listener of listenService()
    int acceptService(int listener) override { return transport->accept(listener); }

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
 * It is the first label of @p host_name as a valid DNS label: lower case letters, digits and '-',
 * at most 63 characters. A host name that gives nothing is "capio".
 */
std::string tailnet_hostname_from(const std::string &host_name);

/**
 * @brief The private directory where the node of one server keeps its identity.
 *
 * Servers may share the configured directory, on a shared file system, but two servers with one
 * identity are a single node for Headscale. So each has a subdirectory with its name, and locks it.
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

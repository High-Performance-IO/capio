#ifndef CAPIO_SERVER_CONTROL_CONTROL_SERVICE_HPP
#define CAPIO_SERVER_CONTROL_CONTROL_SERVICE_HPP

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <set>
#include <string>
#include <thread>

#include "control/control_relay.hpp"
#include "control/control_requests.hpp"

/**
 * @brief The control service of a server: where a monitor (capio-tools) connects to watch and
 * steer it. It is optional (capio.control.enabled): when it is off the server never makes one,
 * so it opens no socket, starts no thread, and adds nothing to the path of a request.
 *
 * It listens on a Unix socket, and optionally over TCP (capio.control.address) and inside the
 * tailnet (capio.control.tailnet_port, with the transport of the tailnet backend). A connection
 * sends frames of requests, and gets a frame with the reply of each (see common/control.hpp).
 * Over TCP and the tailnet, and on the socket when a token is set, the first request is HELLO with
 * the token (capio.control.token); a connection that does not send it is closed.
 *
 * One thread accepts the connections, and each connection has a thread of its own, since a
 * request relayed to another server waits for its reply. The requests are run by ControlRequests,
 * and carried to the other servers by ControlRelay.
 */
class ControlService {
    const std::string _token;         ///< what HELLO must carry, empty if nothing
    const std::string _socket_path;   ///< the Unix socket
    const std::string _address;       ///< the host:port of TCP, empty if none
    const unsigned int _tailnet_port; ///< the port in the tailnet, 0 if none

    ControlRelay _relay;       ///< carries requests to the other servers
    ControlRequests _requests; ///< runs the requests

    int _unix_fd    = -1;       ///< the listener of the Unix socket
    int _tcp_fd     = -1;       ///< the TCP listener, -1 if none
    int _tailnet_fd = -1;       ///< the listener in the tailnet, -1 if none
    int _tcp_port   = 0;        ///< the port that TCP listens on
    int _wake[2]    = {-1, -1}; ///< a pipe that wakes the thread that accepts

    std::thread _acceptor;             ///< the thread that accepts the connections
    std::atomic_bool _stopping{false}; ///< set by stop()
    bool _started = false;             ///< whether start() opened the listeners

    std::mutex _mutex;              ///< protects _connections
    std::condition_variable _ended; ///< notified when a connection ends
    std::set<int> _connections;     ///< the connections being served

    /// @brief The most connections served at once
    static constexpr size_t _MAX_CONNECTIONS = 32;

    /// @brief The largest request a connection sends: requests are short, only replies are large
    static constexpr std::uint32_t _MAX_REQUEST_SIZE = 64 * 1024;

    /// @brief Open the Unix socket @return its listener @throws std::runtime_error If it fails.
    int _listenUnix();

    /// @brief Open the TCP listener of _address @return the listener
    /// @throws std::runtime_error If it fails.
    int _listenTcp();

    /// @brief Accept the connections until stop()
    void _acceptLoop();

    /**
     * @brief Accept a connection on @p listener, and serve it on a thread of its own
     * @param listener the listener that is readable
     * @param tailnet whether it is the listener of the tailnet
     * @param needs_token whether the connection must send HELLO with the token first
     */
    void _accept(int listener, bool tailnet, bool needs_token);

    /**
     * @brief Serve the requests of a connection until it closes
     * @param fd the connection
     * @param needs_token whether it must send HELLO with the token first
     */
    void _serve(int fd, bool needs_token);

  protected:
    /**
     * @brief Read a frame
     * @param fd the connection
     * @param frame where the bytes of the frame go
     * @param max_size the largest frame accepted
     * @return false if the connection closed, failed, or sent a frame larger than @p max_size
     */
    static bool readFrame(int fd, std::string &frame, std::uint32_t max_size);

    /**
     * @brief Write a frame
     * @param fd the connection
     * @param frame the bytes of the frame
     * @return false if the connection closed or failed
     */
    static bool writeFrame(int fd, const std::string &frame);

  public:
    /// @brief Create the control service of the server; start() opens it
    static void make();

    /// @brief A service with the settings of the configuration (capio.control.*); start() opens it
    ControlService();

    /// @brief stop()
    ~ControlService();

    ControlService(const ControlService &)            = delete;
    ControlService &operator=(const ControlService &) = delete;

    /**
     * @brief Open the listeners, and start accepting connections
     * @throws std::runtime_error If a listener cannot be opened, or TCP or the tailnet is asked
     * for without a token.
     */
    void start();

    /// @brief Close the listeners and the connections; it can be called from any thread, and more
    /// than once
    void stop();

    /// @return the requests of the service, which the relay runs for the other servers
    ControlRequests &requests() { return _requests; }

    /// @return the relay of the service, which hands it the replies of the other servers
    ControlRelay &relay() { return _relay; }

    /// @return the path of the Unix socket
    [[nodiscard]] const std::string &socketPath() const { return _socket_path; }

    /// @return the port that TCP listens on, 0 if it does not
    [[nodiscard]] int tcpPort() const { return _tcp_port; }
};

#endif // CAPIO_SERVER_CONTROL_CONTROL_SERVICE_HPP

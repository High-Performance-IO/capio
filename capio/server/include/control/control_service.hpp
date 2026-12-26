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
 * @brief The control service of a server: where a monitor (capio-tools) connects to watch it. It is
 * optional (capio.control.enabled): when it is off the server never makes one, so it opens no
 * socket, starts no thread, and adds nothing to the path of a request.
 *
 * A monitor reaches it over the backend. With the tailnet backend the service listens inside the
 * tailnet (capio.control.tailnet_port), where a monitor is one more node. The MTCL backend accepts
 * the monitors itself, and hands each one over with connect(). With the other backends no monitor
 * can connect. A connection sends frames of requests, and gets a frame with the reply of each (see
 * common/control.hpp). The first request is HELLO with the token (capio.control.token); a
 * connection that does not send it is closed.
 *
 * One thread accepts the connections, and each connection has a thread of its own, so that a slow
 * monitor delays no other. The requests are run by ControlRequests,
 * and carried to the other servers by ControlRelay.
 */
class ControlService {
    const std::string _token;         ///< what HELLO must carry
    const unsigned int _tailnet_port; ///< the port in the tailnet
    const bool _over_backend;         ///< whether the backend accepts the monitors itself
    const bool _in_network;           ///< whether it listens in the network of the backend

    ControlRelay _relay;       ///< carries the requests for the other servers
    ControlRequests _requests; ///< runs the requests

    int _tailnet_fd = -1;       ///< the listener in the tailnet, -1 if none
    int _wake[2]    = {-1, -1}; ///< a pipe that wakes the thread that accepts

    std::thread _acceptor;             ///< the thread that accepts the connections
    std::atomic_bool _stopping{false}; ///< set by stop()
    std::atomic_bool _started{false};  ///< whether start() let the monitors in

    std::mutex _mutex;              ///< protects _connections
    std::condition_variable _ended; ///< notified when a connection ends
    std::set<int> _connections;     ///< the connections being served

    /// @brief The most connections served at once
    static constexpr size_t _MAX_CONNECTIONS = 32;

    /// @brief Accept the connections of the tailnet until stop()
    void _acceptLoop();

    /**
     * @brief Serve a connection on a thread of its own
     * @param fd the connection, which the service closes
     * @return false if there are too many, or the service stops: @p fd is closed
     */
    bool _adopt(int fd);

    /**
     * @brief Serve the requests of a connection until it closes
     * @param fd the connection
     */
    void _serve(int fd);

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

    /**
     * @brief A service with the settings of the configuration (capio.control.*); start() opens it
     * @throws std::runtime_error If monitors can reach the server and there is no token.
     */
    ControlService();

    /// @brief stop()
    ~ControlService();

    ControlService(const ControlService &)            = delete;
    ControlService &operator=(const ControlService &) = delete;

    /// @brief Let the monitors in: listen in the tailnet, and make connect() work
    void start();

    /**
     * @brief A new connection to the service, for a backend that carries the frames of a monitor
     * @return a socket, which the caller closes, or -1 if the service lets no monitor in. The other
     * side closes when the service ends the connection.
     */
    int connect();

    /// @return the requests of the service, which also the other servers relay here
    ControlRequests &requests() { return _requests; }

    /// @return the relay of the service, which takes the replies of the other servers
    ControlRelay &relay() { return _relay; }

    /// @brief Close the listener and the connections; it can be called from any thread, and more
    /// than once
    void stop();
};

#endif // CAPIO_SERVER_CONTROL_CONTROL_SERVICE_HPP

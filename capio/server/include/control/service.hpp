/**
 * @file service.hpp
 * @brief Connection lifecycle and token authentication for the optional control service.
 */
#ifndef CAPIO_SERVER_CONTROL_SERVICE_HPP
#define CAPIO_SERVER_CONTROL_SERVICE_HPP

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>

class Backend;
class ControlDispatcher;
class RuntimeConfiguration;

/**
 * @brief Owns monitor connections and token authentication for the optional control service.
 *
 * make() assigns the global `control_service` pointer only when `capio.control.enabled` is true;
 * when disabled, no service, dispatcher, or thread is allocated and the server incurs no control
 * overhead. When enabled, the constructor validates that a non-empty `capio.control.token` is set
 * whenever monitors can reach the server, borrows the backend and configuration, and records the
 * uptime start timestamp. Once the server managers exist, setDispatcher() attaches the
 * ControlDispatcher and start() begins accepting monitors.
 *
 * Monitors connect only over the backend: either via connect() for backends that tunnel monitor
 * frames (MTCL) or via a tailnet listener port (`capio.control.tailnet_port`). The first frame on
 * each connection must be `HELLO` carrying `capio.control.token`, verified with constant-time-style
 * comparison in _sameToken(). Authenticated requests are forwarded to ControlDispatcher::execute().
 *
 * One acceptor thread handles incoming tailnet connections, and each monitor connection runs in its
 * own detached thread (up to `_MAX_CONNECTIONS`) so a slow monitor never delays another. stop() is
 * idempotent: it stops the relay, listener, and active connections, and the destructor invokes it.
 */
class ControlService {
    const std::string _token;         ///< what HELLO must carry
    const unsigned int _tailnet_port; ///< the port in the tailnet
    const bool _over_backend;         ///< whether the backend accepts the monitors itself
    const bool _in_network;           ///< whether it listens in the network of the backend
    Backend &_backend;                ///< backend used for listeners and node names
    const std::chrono::steady_clock::time_point _start_time; ///< start of control uptime
    std::unique_ptr<ControlDispatcher> _dispatcher; ///< request dispatcher, when initialized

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

    /**
     * @brief Compare two tokens without revealing how much of the given token is right
     * @param given token supplied by the monitor
     * @param token expected server token
     * @return whether the tokens are equal
     */
    static bool _sameToken(const std::string &given, const std::string &token);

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
    /// @brief Create the control service when enabled; start() opens it, otherwise do nothing
    static void make();

    /**
     * @brief A service with explicit backend and configuration dependencies
     * @param backend backend used for monitor connections
     * @param configuration resolved control settings
     * @throws std::runtime_error If monitors can reach the server and there is no token.
     */
    ControlService(Backend &backend, const RuntimeConfiguration &configuration);

    /// @brief stop()
    ~ControlService();

    ControlService(const ControlService &)            = delete;
    ControlService &operator=(const ControlService &) = delete;

    /**
     * @brief Attach the request dispatcher before start()
     *
     * The dispatcher is owned by this service and must remain attached until stop() has finished
     * with it. Attaching it after the server managers exist keeps their lifetimes valid.
     *
     * @param dispatcher dispatcher owned by this service
     */
    void setDispatcher(std::unique_ptr<ControlDispatcher> dispatcher);

    /**
     * @brief Get the attached request dispatcher.
     * @return The request dispatcher, or `nullptr` before setDispatcher() is called.
     */
    ControlDispatcher *dispatcher() { return _dispatcher.get(); }

    /**
     * @brief Get the steady-clock timestamp from which control uptime is measured.
     * @return The service construction timestamp.
     */
    std::chrono::steady_clock::time_point startTime() const { return _start_time; }

    /**
     * @brief Let the monitors in: listen in the tailnet, and make connect() work
     *
     * Startup is idempotent. The dispatcher must already be attached, and no control thread is
     * started while capio.control.enabled is false.
     */
    void start();

    /**
     * @brief A new connection to the service, for a backend that carries the frames of a monitor
     * @return a socket, which the caller closes, or -1 if the service lets no monitor in. The other
     * side closes when the service ends the connection.
     */
    int connect();

    /**
     * @brief Close the listener and the connections; it can be called from any thread, and more
     * than once
     *
     * The relay is stopped first so no request waits for another server. Subsequent calls are
     * no-ops, and the destructor calls this method during teardown.
     */
    void stop();
};

#endif // CAPIO_SERVER_CONTROL_SERVICE_HPP

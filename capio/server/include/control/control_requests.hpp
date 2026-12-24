#ifndef CAPIO_SERVER_CONTROL_CONTROL_REQUESTS_HPP
#define CAPIO_SERVER_CONTROL_CONTROL_REQUESTS_HPP

#include <chrono>
#include <string>

#include "control/control_relay.hpp"

/**
 * @brief The control requests of a server: what a monitor asks it, and what it answers.
 *
 * A request is "<code> <target> <arguments>" (see common/control.hpp). There is one public member
 * for each, named after it, which returns the JSON of the reply. They read the state of the server
 * with the getters of its managers, which copy it under their locks. Only COMMIT and
 * RELEASE change it.
 */
class ControlRequests {
    /// When the server started, for its uptime
    const std::chrono::steady_clock::time_point _started = std::chrono::steady_clock::now();
    ControlRelay &_relay; ///< carries the requests for the other servers

    /**
     * @brief The time of a request to another server and back
     * @param node the node name of the server @return the microseconds
     * @throws std::runtime_error If it does not answer.
     */
    [[nodiscard]] double _roundTrip(const std::string &node) const;

  public:
    /// @param relay carries the requests for the other servers
    explicit ControlRequests(ControlRelay &relay) : _relay(relay) {}

    /**
     * @brief Run a request here, or on the server that it is for
     * @param request "<code> <target> <arguments>"
     * @param payload_bytes how many bytes came with it, from another server
     * @return the JSON of the reply; an invalid request gets an error
     */
    [[nodiscard]] std::string execute(const std::string &request, long payload_bytes = 0) const;

    /// @brief HELLO: the protocol and the version of the server @return the reply
    static std::string hello();
    /// @brief INFO: what the server is @return the reply
    [[nodiscard]] std::string info() const;
    /// @brief PEERS: the servers it knows @return the reply
    static std::string peers();
    /// @brief CLIENTS: the clients that are connected here @return the reply
    static std::string clients();
    /// @brief HISTORY: the clients that connected here, also the ones that left @return the reply
    static std::string history();
    /**
     * @brief FILES: the files that this server holds, and the ones on its file system
     * @param prefix only the files whose path starts with it
     * @return the reply
     */
    static std::string files(const std::string &prefix);
    /**
     * @brief READ: the bytes of a file that are here now. It never waits for the others.
     * @param args "<offset> <count> <path>"
     * @return the reply
     */
    static std::string read(const std::string &args);
    /**
     * @brief COMMIT: commit a file, which wakes the clients that wait for it
     * @param path the path of the file
     * @return the reply
     */
    static std::string commit(const std::string &path);
    /// @brief WAITERS: the threads that wait or work here, with their client @return the reply
    static std::string waiters();
    /**
     * @brief RELEASE: answer the client of a waiter now
     * @param args the number of the waiter
     * @return the reply
     */
    static std::string release(const std::string &args);
    /**
     * @brief PING: how long requests to another server take
     * @param args "[<node> [<rounds>]]"; without a node, this server only answers
     * @return the reply
     */
    [[nodiscard]] std::string ping(const std::string &args) const;
    /**
     * @brief PROBE: how fast bytes go to another server
     * @param args "[<node> [<bytes>]]"; without a node, it is the probe of another server
     * @param payload_bytes how many bytes came with the probe of another server
     * @return the reply
     */
    [[nodiscard]] std::string probe(const std::string &args, long payload_bytes) const;
    /// @brief CONFIG: the resolved configuration, its secrets hidden @return the reply
    static std::string config();

    /**
     * @brief A reply that failed: {"ok":false,"node":...,"error":...}
     * @param message what went wrong
     * @return the JSON of the reply
     */
    static std::string error(const std::string &message);
};

#endif // CAPIO_SERVER_CONTROL_CONTROL_REQUESTS_HPP

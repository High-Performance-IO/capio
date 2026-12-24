#ifndef CAPIO_SERVER_CONTROL_CONTROL_REQUESTS_HPP
#define CAPIO_SERVER_CONTROL_CONTROL_REQUESTS_HPP

#include <chrono>
#include <string>

/**
 * @brief The control requests of a server: what a monitor asks it, and what it answers.
 *
 * A request is "<code> <target> <arguments>" (see common/control.hpp). There is one public member
 * for each, named after it, which returns the JSON of the reply. They read the state of the server
 * with the getters of its managers, which copy it under their locks, and never change it.
 */
class ControlRequests {
    /// When the server started, for its uptime
    const std::chrono::steady_clock::time_point _started = std::chrono::steady_clock::now();

  public:
    /**
     * @brief Run a request
     * @param request "<code> <target> <arguments>"
     * @return the JSON of the reply; an invalid request, or one for another server, gets an error
     */
    [[nodiscard]] std::string execute(const std::string &request) const;

    /// @brief HELLO: the protocol and the version of the server @return the reply
    static std::string hello();
    /// @brief INFO: what the server is @return the reply
    [[nodiscard]] std::string info() const;
    /// @brief PEERS: the servers it knows @return the reply
    static std::string peers();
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

#ifndef CAPIO_SERVER_CONTROL_CONTROL_RELAY_HPP
#define CAPIO_SERVER_CONTROL_CONTROL_RELAY_HPP

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>

/**
 * @brief Carries control requests to the other servers over the backend, whichever it is, and
 * their replies back: a monitor that reaches one server reaches them all.
 *
 * A request goes as CAPIO_SERVER_REQUEST_CONTROL "<id> <payload bytes> <request>", followed by
 * the payload when there is one (a probe of the link). The other server runs it with its own
 * control service and answers with CAPIO_SERVER_REQUEST_CONTROL_REPLY "<id> <bytes>", followed by
 * the JSON of the reply. ask() waits for the reply on the thread that calls it, never on the
 * remote listener, which only hands the reply over with answer().
 */
class ControlRelay {
    /// @brief How long ask() waits for a reply
    const std::chrono::milliseconds _timeout;

    std::mutex _mutex;           ///< protects what follows
    std::condition_variable _cv; ///< notified when a reply arrives
    long _next_id = 1;           ///< the id of the next request
    /// The requests sent and not yet answered, by id; the reply once it arrives
    std::unordered_map<long, std::optional<std::string>> _pending;

  public:
    /// @param timeout how long ask() waits for a reply
    explicit ControlRelay(std::chrono::milliseconds timeout);

    ControlRelay(const ControlRelay &)            = delete;
    ControlRelay &operator=(const ControlRelay &) = delete;

    /**
     * @brief Run a control request on another server, and wait for its reply.
     * @param node the node name of the server
     * @param request the request, "<code> . <arguments>"
     * @param payload_bytes bytes of payload sent with the request, which the other server only
     * counts (a probe of the link)
     * @return the JSON of the reply of @p node
     * @throws std::runtime_error If @p node does not answer within the timeout.
     */
    std::string ask(const std::string &node, const std::string &request, long payload_bytes = 0);

    /**
     * @brief Hand over the reply to a request that ask() sent
     * @param id the id of the request
     * @param reply the JSON of the reply
     * @return false if no request waits for it (it timed out)
     */
    bool answer(long id, std::string reply);

    /**
     * @brief Run a request that another server relayed here, on a thread of its own, and send it
     * the reply. Called by the remote listener, which must not wait.
     * @param source the node name of the server that sent it
     * @param id the id of the request on @p source
     * @param request the request
     * @param payload_bytes bytes of payload that came with it
     */
    static void serve(const std::string &source, long id, const std::string &request,
                      long payload_bytes);

    /**
     * @brief Send @p reply to @p target, as the reply to its request @p id
     * @param target the node name of the server that relayed the request
     * @param id the id of the request on @p target
     * @param reply the JSON of the reply
     */
    static void reply(const std::string &target, long id, const std::string &reply);
};

#endif // CAPIO_SERVER_CONTROL_CONTROL_RELAY_HPP

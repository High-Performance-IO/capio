#ifndef CAPIO_SERVER_CONTROL_RELAY_HPP
#define CAPIO_SERVER_CONTROL_RELAY_HPP

#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <optional>
#include <string>

class Backend;
class ControlDispatcher;
class ThreadManager;

/**
 * @brief Carries control requests to other servers over the backend, and their replies back.
 *
 * A request goes as CAPIO_SERVER_REQUEST_CONTROL "<id> <payload bytes> <request>", followed by the
 * payload if there is one. The other server runs it and answers with
 * CAPIO_SERVER_REQUEST_CONTROL_REPLY "<id> <bytes>", followed by the JSON reply. Request ids are
 * allocated under _mutex. ask() waits on _changed with the configured timeout; answer() completes
 * exactly one waiter, and stop() wakes every waiter with an error. The backend is borrowed and must
 * outlive the relay. The remote listener only calls answer(); it never waits for a reply itself.
 */
class ControlRelay {
    Backend &_backend;                        ///< backend used to send requests and payloads
    const std::chrono::milliseconds _timeout; ///< how long ask() waits for a reply

    std::mutex _mutex;                ///< protects what follows
    std::condition_variable _changed; ///< notified when a reply arrives, and by stop()
    bool _stopping = false;           ///< set by stop()
    long _next_id  = 1;               ///< the id of the next request
    /// The requests that wait, by id, and the reply of each once it arrives
    std::map<long, std::optional<std::string>> _waiting;

  public:
    /**
     * @brief Create a control relay
     * @param backend backend used to contact other servers
     * @param timeout how long ask() waits for a reply
     */
    ControlRelay(Backend &backend, std::chrono::milliseconds timeout);

    ControlRelay(const ControlRelay &)            = delete;
    ControlRelay &operator=(const ControlRelay &) = delete;

    /**
     * @brief Run a request on another server, and wait for its reply
     * @param node the node name of the server
     * @param request the request, "<code> . <arguments>"
     * @param payload_bytes how many bytes to send with it, which the other server only counts. The
     * reply may then take 1 ms more for each KiB, so that a slow link can be measured.
     * @return the JSON of the reply
     * @throws std::runtime_error If @p node is not connected or does not answer in time, if the
     * request is too long, or if the service stops.
     */
    std::string ask(const std::string &node, const std::string &request, long payload_bytes = 0);

    /**
     * @brief Hand over the reply to a request of ask()
     * @param id the id of the request
     * @param reply the JSON of the reply
     * @return false if the request does not wait any more
     */
    bool answer(long id, std::string reply);

    /// @brief Make every ask() fail, also the ones that wait
    void stop();

    /**
     * @brief Run a request that another server relayed here and send it the reply
     *
     * The request runs on a task of @p threads because it may itself wait for other servers. A null
     * @p dispatcher denotes a server whose control service is off; it answers that it is disabled.
     *
     * @param dispatcher dispatcher of this server, or null when the control service is disabled
     * @param backend backend used to send the reply
     * @param threads thread manager used to run the request
     * @param source the node name of the server that sent it
     * @param id the id of the request on @p source
     * @param request the request
     * @param payload_bytes how many bytes came with it
     */
    static void serve(ControlDispatcher *dispatcher, Backend &backend, ThreadManager &threads,
                      const std::string &source, long id, const std::string &request,
                      long payload_bytes);
};

#endif // CAPIO_SERVER_CONTROL_RELAY_HPP

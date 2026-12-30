/**
 * @file relay.hpp
 * @brief Server-to-server relay for control requests and replies over the backend.
 */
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
 * @brief Carries control requests to peer servers over the backend and correlates replies back.
 *
 * Outbound requests are sent as `CAPIO_SERVER_REQUEST_CONTROL` with format
 * `<id> <payload bytes> <request>`, optionally followed by a zeroed payload of `payload_bytes`
 * bytes (used by `PROBE`). The receiving server executes the request on a ThreadManager task via
 * serve() without re-checking the monitor token (servers trust one another) and replies with
 * `CAPIO_SERVER_REQUEST_CONTROL_REPLY` formatted as `<id> <bytes>` followed by the JSON reply.
 *
 * Request identifiers are allocated under `_mutex`. ask() blocks on `_changed` until answer()
 * delivers the matching reply, the timeout elapses, or stop() wakes every waiting caller with an
 * error. The backend is borrowed and must outlive the relay. The remote listener thread only calls
 * answer() or spawns a task through serve(); it never blocks waiting for a reply itself.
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
     * @brief Run a request on another server and wait for its reply.
     * @param node Node name of the target server.
     * @param request Relayed request formatted as `<code> . <arguments>`.
     * @param payload_bytes Number of probe payload bytes to send with the request, which the
     * target server only counts. The effective timeout increases by 1 ms per KiB so slow links can
     * still be measured.
     * @return The JSON reply returned by @p node.
     * @throws std::runtime_error If @p node is not connected or does not answer in time, if the
     * serialized request exceeds `CAPIO_SERVER_REQUEST_MAX_SIZE`, or if the relay is stopping.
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

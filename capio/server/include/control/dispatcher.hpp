#ifndef CAPIO_SERVER_CONTROL_DISPATCHER_HPP
#define CAPIO_SERVER_CONTROL_DISPATCHER_HPP

#include <chrono>
#include <string>

#include "control/commands.hpp"
#include "control/queries.hpp"
#include "control/relay.hpp"
#include "control/serializer.hpp"

namespace capiocl::engine {
class Engine;
} // namespace capiocl::engine

class Backend;
class ClientManager;
class FsRoot;
class HomeNodeService;
class RuntimeConfiguration;
class StorageManager;
class ThreadManager;

/**
 * @brief Parses control envelopes and routes them to queries, commands, or another server.
 *
 * The envelope is "<code> <target> <arguments>". A target other than this server is relayed before
 * local dispatch. Local requests are parsed once and then routed to ControlQueries or
 * ControlCommands; exceptions become error replies with the same protocol and node fields.
 *
 * The dispatcher owns the relay and the three request components. It is the only control component
 * that interprets a request code and target; ControlService only authenticates monitor frames. The
 * managers are borrowed for the dispatcher's lifetime and are initialized before it is attached.
 * When the control service is disabled, no dispatcher is constructed.
 */
class ControlDispatcher {
    ControlRelay _relay;           ///< requests and replies of other servers
    ControlSerializer _serializer; ///< JSON envelopes and payloads
    ControlQueries _queries;       ///< read-only requests
    ControlCommands _commands;     ///< COMMIT and RELEASE mutations

  public:
    /**
     * @brief Create the control request dispatcher
     * @param backend backend used for node names and network operations
     * @param clients client manager used by read-only queries
     * @param storage storage manager used by file queries and COMMIT
     * @param homes home node service used by file listings
     * @param threads thread manager used by WAITERS and RELEASE
     * @param configuration resolved server configuration
     * @param engine CAPIO-CL engine used by queries and COMMIT
     * @param root file-system root used by disk queries and COMMIT
     * @param relay_timeout how long a relayed request waits for an answer
     * @param started time used as the start of uptime
     */
    ControlDispatcher(Backend &backend, ClientManager &clients, StorageManager &storage,
                      HomeNodeService &homes, ThreadManager &threads,
                      const RuntimeConfiguration &configuration,
                      const capiocl::engine::Engine &engine, FsRoot &root,
                      std::chrono::milliseconds relay_timeout,
                      std::chrono::steady_clock::time_point started);

    /**
     * @brief Parse and run one control request
     *
     * A target other than this server is relayed before local dispatch. Local request codes are
     * mapped to ControlQueries or ControlCommands, and exceptions are converted to error replies.
     * payload_bytes is used by PROBE and by relay framing.
     *
     * @param request "<code> <target> <arguments>"
     * @param payload_bytes bytes received with the request from another server
     * @return the JSON reply; invalid requests and exceptions become error replies
     */
    [[nodiscard]] std::string execute(const std::string &request, long payload_bytes = 0);

    /// @return the relay, used to deliver replies to other servers
    ControlRelay &relay() { return _relay; }

    /// @return the read-only request component
    ControlQueries &queries() { return _queries; }

    /// @return the mutating request component
    ControlCommands &commands() { return _commands; }
};

#endif // CAPIO_SERVER_CONTROL_DISPATCHER_HPP

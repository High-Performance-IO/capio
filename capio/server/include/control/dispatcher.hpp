/**
 * @file dispatcher.hpp
 * @brief Control-protocol request envelope parser and local/remote router.
 */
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
 * The request envelope has the form `<code> <target> <arguments>`. A target other than `.`
 * (`CAPIO_CONTROL_TARGET_SELF`) or this server's node name is relayed through ControlRelay before
 * local dispatch. Local requests are parsed once and routed to ControlSerializer::hello()
 * (`HELLO`), ControlQueries (`INFO`, `PEERS`, `CLIENTS`, `HISTORY`, `FILES`, `READ`, `WAITERS`,
 * `PING`, `PROBE`, `CONFIG`), or ControlCommands (`COMMIT`, `RELEASE`); thrown exceptions become
 * JSON error replies carrying the same protocol envelope fields.
 *
 * The dispatcher owns ControlRelay, ControlSerializer, ControlQueries, and ControlCommands. It is
 * the only control component that interprets a request code and target; ControlService only
 * manages monitor connections and `HELLO` token authentication. All server managers are borrowed
 * for the dispatcher's lifetime and must be initialized before the dispatcher is attached. When
 * `capio.control.enabled` is false, no dispatcher is constructed.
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
     * @brief Parse and execute one control request.
     *
     * A target other than this server (or `.`) is relayed via ControlRelay before local dispatch.
     * Local request codes are dispatched to ControlSerializer, ControlQueries, or ControlCommands,
     * and any `std::exception` is converted into a JSON error reply. @p payload_bytes is forwarded
     * to `PROBE` when handling a relayed payload.
     *
     * @param request Request envelope formatted as `<code> <target> <arguments>`.
     * @param payload_bytes Number of payload bytes received with a relayed request.
     * @return The JSON reply; unknown codes and exceptions become error replies.
     */
    [[nodiscard]] std::string execute(const std::string &request, long payload_bytes = 0);

    /**
     * @brief Access the server-to-server control relay.
     * @return The relay used to forward requests and deliver remote replies.
     */
    ControlRelay &relay() { return _relay; }

    /**
     * @brief Access the read-only control query component.
     * @return The read-only query handler.
     */
    ControlQueries &queries() { return _queries; }

    /**
     * @brief Access the mutating control command component.
     * @return The mutating command handler.
     */
    ControlCommands &commands() { return _commands; }
};

#endif // CAPIO_SERVER_CONTROL_DISPATCHER_HPP

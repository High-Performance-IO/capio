/**
 * @file home_node_service.hpp
 * @brief Distributed file-location registry (`HomeNodeService`) mapping virtual paths to their
 * home CAPIO server.
 */
#ifndef CAPIO_SERVER_REMOTE_HOME_NODE_SERVICE_HPP
#define CAPIO_SERVER_REMOTE_HOME_NODE_SERVICE_HPP

#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>

#include "calf/StlLogger.h"
#include "remote/backend.hpp"
#include "utils/server_state.hpp"
#include "utils/types.hpp"

class CapioFile;
class RuntimeConfiguration;

/**
 * @brief Distributed registry tracking which CAPIO server is the authoritative home node for each
 * virtual path.
 *
 * Each server maintains a local table (`_homes`) synchronized across peers via the active
 * `Backend` and the location remote handlers (`remote/handlers/location.hpp`):
 * - `claimHome()` / `setHome()` record a newly created file's home and broadcast
 *   `CAPIO_SERVER_REQUEST_LOCATION_ANNOUNCE` to all peers;
 * - `remove()` drops a deleted path and broadcasts `CAPIO_SERVER_REQUEST_LOCATION_FORGET` when
 *   this server was its home;
 * - `lookup()` and `waitForHome()` broadcast `CAPIO_SERVER_REQUEST_LOCATION_QUERY` and wait for
 *   `CAPIO_SERVER_REQUEST_LOCATION_ANSWER` replies (or an intervening announcement);
 * - `settleConflict()` resolves concurrent creation on two servers deterministically.
 *
 * Home selection follows CAPIO-CL's `storage.home_node` policy: `create` (default) assigns the
 * server of the first producer, while a manual node name designates that specific server. Data
 * movement, unlinking, and renaming remain the responsibility of storage and request handlers.
 *
 * @warning Blocking operations (`lookup()`, `waitForHome()`, and `claimHome()` when waiting for a
 * designated server) must **never** run on the `RemoteListener` thread: that thread is the sole
 * thread delivering `LOCATION_ANSWER` and `LOCATION_ANNOUNCE` messages from peers, so blocking it
 * would deadlock the lookup.
 */
class HomeNodeService {
    /// @brief Protects `_homes`, `_queries`, and `_next_query_id`.
    mutable std::mutex _mutex;
    /// @brief Condition variable notified whenever a home is learned or a query receives an answer.
    std::condition_variable _changed;
    /// @brief Known virtual path -> home server node name mappings.
    std::unordered_map<std::string, std::string> _homes;

    /// @brief In-flight peer lookup waiting for `CAPIO_SERVER_REQUEST_LOCATION_ANSWER` replies.
    struct Query {
        std::size_t awaited;             ///< Number of peer servers that have not answered yet.
        std::optional<std::string> home; ///< Populated once a peer reports holding the file.
    };
    /// @brief Active lookups indexed by monotonically increasing query identifier.
    std::unordered_map<long, Query> _queries;
    /// @brief Next query identifier to assign in `lookup()`.
    long _next_query_id = 0;

    /// @brief Maximum time `lookup()` waits for peer answers and `_waitForServer()` waits for a
    /// designated server.
    std::chrono::milliseconds _query_timeout;
    /// @brief Interval at which `waitForHome()` re-issues `lookup()` in case an announcement was
    /// missed.
    std::chrono::milliseconds _requery_interval;

    /**
     * @brief Broadcast a serialized server request (built by `server_request()`) to every other
     * connected server.
     * @param message Serialized NUL-terminated server request.
     * @return Number of peer servers the message was sent to.
     */
    static std::size_t _broadcast(const std::string &message);

    /**
     * @brief Query CAPIO-CL for a manually designated home node for @p path.
     * @param path Virtual path of the file.
     * @return Designated server node name, or `std::nullopt` when the policy is empty or `create`.
     */
    static std::optional<std::string> _designatedHome(const std::filesystem::path &path);

    /**
     * @brief Wait up to `_query_timeout` for @p node to appear in `Backend::get_nodes()`.
     * @param node Node name of the designated server.
     * @return `true` once @p node is known to the backend, or `false` on timeout.
     */
    bool _waitForServer(const std::string &node) const;

  public:
    /**
     * @brief Create the global `HomeNodeService` from server configuration and assign it to
     * `home_node_service`.
     * @param configuration Resolved server settings providing location query and requery timeouts.
     */
    static void make(const RuntimeConfiguration &configuration);

    /**
     * @brief Construct an empty home-node registry with the configured query timeouts.
     * @param query_timeout Maximum duration to wait for peer answers (`--location-query-timeout`).
     * @param requery_interval Delay between retries in `waitForHome()`
     * (`--location-requery-interval`).
     */
    HomeNodeService(std::chrono::milliseconds query_timeout,
                    std::chrono::milliseconds requery_interval);

    /// @brief Non-copyable because it owns a mutex and condition variable.
    HomeNodeService(const HomeNodeService &)            = delete;
    /// @brief Non-assignable because it owns a mutex and condition variable.
    HomeNodeService &operator=(const HomeNodeService &) = delete;

    /**
     * @brief Look up the cached home node for @p path without contacting peers.
     * @param path Virtual path to look up.
     * @return Home node name if known locally, or `std::nullopt` otherwise.
     */
    [[nodiscard]] std::optional<std::string> getHome(const std::filesystem::path &path) const;

    /**
     * @brief Resolve the home node for @p path, querying peer servers if not cached locally.
     *
     * Broadcasts `CAPIO_SERVER_REQUEST_LOCATION_QUERY` and blocks until a peer claims the file,
     * an announcement arrives, all queried peers answer negatively, or `_query_timeout` expires.
     * Never call on the `RemoteListener` thread.
     *
     * @param path Virtual path to resolve.
     * @return Home server node name if found, or `std::nullopt` if no peer reports holding it.
     */
    std::optional<std::string> lookup(const std::filesystem::path &path);

    /**
     * @brief Block until some server becomes the home node of @p path.
     *
     * Alternates between `lookup()` and waiting on `_changed` for `_requery_interval` so both
     * prompt announcements and newly connected peers are handled. Never call on the
     * `RemoteListener` thread.
     *
     * @param path Virtual path to wait for.
     * @return Node name of the server holding @p path.
     */
    std::string waitForHome(const std::filesystem::path &path);

    /**
     * @brief Record this server as the home node of @p path and broadcast
     * `CAPIO_SERVER_REQUEST_LOCATION_ANNOUNCE` to all peers.
     * @param path Virtual path created or moved onto this server.
     */
    void setHome(const std::filesystem::path &path);

    /**
     * @brief Assign a home node to a newly produced file if it does not yet have one.
     *
     * Under the default `create` policy this server becomes the home and broadcasts an
     * announcement; under a manual `storage.home_node` policy, waits up to `_query_timeout` for
     * the designated peer to connect (falling back locally with a warning if unreachable). If
     * another server is chosen as home, the caller forwards writes to it via `CapioFile`.
     *
     * @param path Virtual path of the newly produced file.
     * @return `true` if this server is the home node of @p path, `false` if another server is.
     */
    [[nodiscard]] bool claimHome(const std::filesystem::path &path);

    /**
     * @brief Deterministically resolve a concurrent creation conflict between this server and
     * @p other.
     *
     * The manually designated home wins if it is either server; otherwise the lexicographically
     * smaller node name keeps the file. If this server wins, it re-broadcasts
     * `CAPIO_SERVER_REQUEST_LOCATION_ANNOUNCE`.
     *
     * @param path Virtual path created concurrently on both servers.
     * @param other Node name of the peer that also announced @p path.
     * @return `true` if this server yielded ownership to @p other (and must forward its data),
     * `false` if this server retains ownership or was not the home.
     */
    [[nodiscard]] bool settleConflict(const std::filesystem::path &path, const std::string &other);

    /**
     * @brief Remove @p path from `_homes` and broadcast `CAPIO_SERVER_REQUEST_LOCATION_FORGET` if
     * this server was its home.
     * @param path Virtual path being removed.
     * @return `1` if @p path was known locally, or `2` if unknown (matching `rmdir` reply codes).
     */
    int remove(const std::filesystem::path &path);

    /**
     * @brief Update home-node mappings after a local rename from @p oldpath to @p newpath.
     * @param oldpath Previous virtual path.
     * @param newpath New virtual path (claimed locally via `setHome()` if not already known).
     */
    void rename(const std::filesystem::path &oldpath, const std::filesystem::path &newpath);

    /**
     * @brief Record that @p home holds @p path without broadcasting.
     *
     * Preserves an existing local-home entry so shared directories created on multiple servers are
     * not overwritten by peer announcements.
     *
     * @param path Virtual path announced by a peer.
     * @param home Node name of the peer claiming ownership.
     */
    void learn(const std::filesystem::path &path, const std::string &home);

    /**
     * @brief Remove the mapping for @p path if and only if it is currently attributed to @p home.
     * @param path Virtual path reported as deleted.
     * @param home Node name of the peer that sent the forget broadcast.
     * @return `true` if the entry matched @p home and was erased, `false` otherwise.
     */
    bool forget(const std::filesystem::path &path, const std::string &home);

    /**
     * @brief Check whether this server is currently recorded as the home node of @p path.
     * @param path Virtual path to check.
     * @return `true` if @p path is mapped to this server's node name, `false` if mapped to another
     * server or unknown.
     */
    [[nodiscard]] bool isHomeNode(const std::filesystem::path &path) const;

    /**
     * @brief Reply to a peer's `CAPIO_SERVER_REQUEST_LOCATION_QUERY` with
     * `CAPIO_SERVER_REQUEST_LOCATION_ANSWER`.
     * @param query_id Query identifier supplied by @p source.
     * @param path Virtual path being queried.
     * @param source Node name of the querying peer server.
     */
    void answerQuery(long query_id, const std::filesystem::path &path,
                     const std::string &source) const;

    /**
     * @brief Record a peer's `CAPIO_SERVER_REQUEST_LOCATION_ANSWER` and wake any waiting
     * `lookup()`.
     *
     * Answers for queries that already completed or timed out are ignored.
     *
     * @param query_id Query identifier originally assigned by `lookup()`.
     * @param holds `true` if @p source reported being the home node of the queried path.
     * @param source Node name of the answering peer server.
     */
    void receiveAnswer(long query_id, bool holds, const std::string &source);
};

#endif // CAPIO_SERVER_REMOTE_HOME_NODE_SERVICE_HPP

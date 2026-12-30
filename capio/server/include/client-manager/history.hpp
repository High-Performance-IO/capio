/**
 * @file history.hpp
 * @brief Client identity metadata and optional bounded connection history for the control service.
 */
#ifndef CAPIO_SERVER_CLIENT_MANAGER_HISTORY_HPP
#define CAPIO_SERVER_CLIENT_MANAGER_HISTORY_HPP

#include <chrono>
#include <cstddef>
#include <deque>
#include <new>
#include <optional>
#include <shared_mutex>
#include <string>
#include <sys/types.h>
#include <vector>

/// @brief Identity metadata for a connected POSIX client thread.
struct ClientInfo {
    pid_t tid;            ///< client thread ID (`gettid()`)
    pid_t pid;            ///< client process ID (`getpid()`)
    std::string app_name; ///< application name (`CAPIO_APP_NAME` or `CAPIO_DEFAULT_APP_NAME`)
    char variant = 0;     ///< `CAPIO_VARIANT_MEMORY`, `CAPIO_VARIANT_FS`, or `0` if unknown
};

/// @brief Historical record of a client connection and optional disconnection time.
struct PastClient : ClientInfo {
    std::chrono::system_clock::time_point connected; ///< timestamp of the client's handshake
    /// @brief Timestamp when the client left, if disconnected.
    std::optional<std::chrono::system_clock::time_point> disconnected;
};

/**
 * @brief Bounded connection history of POSIX clients, enabled only when the control service is on.
 *
 * Keeps at most `_HISTORY_SIZE` (4096) entries in oldest-first connection order, evicting the
 * oldest entry when full. When `_keep_history` is `false` (`capio.control.enabled` is off), every
 * recording and snapshot call returns immediately without locking `_mutex`, allocating a deque, or
 * reading the system clock.
 */
class ClientHistory {
    /// @brief Protects `_history` for concurrent control-service snapshots.
    mutable std::shared_mutex _mutex;
    const bool _keep_history; ///< whether connection history recording is enabled
    std::optional<std::deque<PastClient>>
        _history; ///< bounded deque of client records, engaged only when `_keep_history` is true
    /// @brief Maximum number of retained client records.
    static constexpr std::size_t _HISTORY_SIZE = 4096;

    /**
     * @brief Mark the most recent connected record for @p tid as disconnected.
     * @param tid thread ID that disconnected (or re-registered across `exec`)
     * @pre `_mutex` is held exclusively by the caller and `_history` is engaged.
     */
    void _recordDisconnected(pid_t tid);

  public:
    /**
     * @brief Construct a client history store.
     * @param keep_history `true` to allocate and maintain the bounded history; `false` for
     * zero-cost no-op mode
     * @throws std::bad_alloc If the enabled history deque cannot be allocated
     */
    explicit ClientHistory(bool keep_history);

    /**
     * @brief Record a client connection, closing any prior active record for the same thread.
     *
     * Closing a previous open entry for `client.tid` handles re-registration after `exec`. Evicts
     * the oldest record if the deque exceeds `_HISTORY_SIZE`. No-op when history is disabled.
     *
     * @param client identity of the client that completed its handshake
     * @throws std::bad_alloc If the history entry cannot be allocated
     */
    void recordConnected(const ClientInfo &client);

    /**
     * @brief Record the disconnection timestamp of the latest active record for @p tid.
     *
     * No-op when history is disabled or no active record matches @p tid.
     *
     * @param tid thread ID of the client that disconnected
     */
    void recordDisconnected(pid_t tid);

    /**
     * @brief Return a copy of all retained client records in oldest-first connection order.
     * @return vector of `PastClient` records, or an empty vector when history is disabled
     * @throws std::bad_alloc If the snapshot vector cannot be allocated
     */
    [[nodiscard]] std::vector<PastClient> snapshot() const;
};

#endif // CAPIO_SERVER_CLIENT_MANAGER_HISTORY_HPP

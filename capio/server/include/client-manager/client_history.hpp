#ifndef CAPIO_SERVER_CLIENT_MANAGER_CLIENT_HISTORY_HPP
#define CAPIO_SERVER_CLIENT_MANAGER_CLIENT_HISTORY_HPP

#include <chrono>
#include <cstddef>
#include <deque>
#include <new>
#include <optional>
#include <shared_mutex>
#include <string>
#include <sys/types.h>
#include <vector>

/// @brief What a client is
struct ClientInfo {
    pid_t tid;            ///< the thread
    pid_t pid;            ///< its process
    std::string app_name; ///< the name of its app
    char variant = 0;     ///< CAPIO_VARIANT_MEMORY or CAPIO_VARIANT_FS, 0 if not known
};

/// @brief A client that connected, and may have left
struct PastClient : ClientInfo {
    std::chrono::system_clock::time_point connected;                   ///< its handshake
    std::optional<std::chrono::system_clock::time_point> disconnected; ///< when it left
};

/**
 * @brief The bounded history of clients that connected to the server.
 *
 * The history is optional. When it is disabled, recording and snapshot operations return before
 * taking the history lock, constructing or allocating a deque, or reading a timestamp.
 */
class ClientHistory {
    mutable std::shared_mutex _mutex; ///< protects _history
    const bool _keep_history;         ///< whether the control service is on
    std::optional<std::deque<PastClient>>
        _history; ///< the bounded deque, engaged only when enabled
    static constexpr std::size_t _HISTORY_SIZE = 4096; ///< the maximum number of remembered clients

    /**
     * @brief Mark the latest connected entry for @p tid as disconnected
     * @param tid the thread that left
     * @pre _mutex is held by the caller
     */
    void _recordDisconnected(pid_t tid);

  public:
    /**
     * @brief Create a client history
     * @param keep_history whether connections and disconnections are recorded
     * @throws std::bad_alloc If the enabled history deque cannot be allocated
     */
    explicit ClientHistory(bool keep_history);

    /**
     * @brief Record a client connection, closing the previous entry for the same thread
     * @param client the client that connected
     * @throws std::bad_alloc If the history entry cannot be allocated
     */
    void recordConnected(const ClientInfo &client);

    /**
     * @brief Record a client disconnection
     * @param tid the thread that left
     */
    void recordDisconnected(pid_t tid);

    /**
     * @brief Copy the clients in connection order
     * @return the history snapshot, oldest first, or an empty vector when history is disabled
     * @throws std::bad_alloc If the snapshot cannot be allocated
     */
    [[nodiscard]] std::vector<PastClient> snapshot() const;
};

#endif // CAPIO_SERVER_CLIENT_MANAGER_CLIENT_HISTORY_HPP

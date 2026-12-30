/**
 * @file manager.hpp
 * @brief Live POSIX client registry, IPC channel facade, clone synchronization, and producer
 * tracking for the CAPIO server.
 */
#ifndef CAPIO_SERVER_CLIENT_MANAGER_MANAGER_HPP
#define CAPIO_SERVER_CLIENT_MANAGER_MANAGER_HPP

#include <filesystem>
#include <shared_mutex>
#include <string>
#include <sys/stat.h>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "calf/StlLogger.h"

#include "client-manager/channel.hpp"
#include "client-manager/clone.hpp"
#include "client-manager/history.hpp"

/// @brief Snapshot of a currently connected POSIX client and the files it produces.
struct ConnectedClient : ClientInfo {
    /// @brief Sorted virtual paths registered as produced by this client.
    std::vector<std::string> produced;
};

/**
 * @brief Manages connected POSIX client threads, their shared-memory IPC channels, and producer
 * tracking.
 *
 * Coordinates four collaborating concerns:
 * - **IPC channels (`ClientChannels`)**: owns the shared `request_buffer` and opens/closes each
 *   client's `response_buffer_<tid>`, `capio_write_tid_<tid>`, and `capio_read_tid_<tid>` queues.
 * - **Producer tracking**: records produced virtual paths both per thread
 *   (`files_created_by_producer`) for `ON_TERMINATION` commit evaluation on exit, and per
 *   application name (`files_created_by_app_name`) so sibling threads of the same application can
 *   read files they produce without self-blocking.
 * - **Clone synchronization (`CloneGate`)**: holds cloned/forked child handshakes until the parent
 *   completes `CAPIO_REQUEST_CLONE`.
 * - **Control snapshots & history (`ClientHistory`)**: exposes thread-safe snapshots of connected
 *   clients and bounded connection history when `capio.control.enabled` is true.
 */
class ClientManager {
    ClientChannels _channels; ///< shared request queue and per-client SPSC data and reply queues

    /// @brief Fallback application name returned by getAppName() for unregistered threads.
    const std::string default_app_name = CAPIO_DEFAULT_APP_NAME;

    /// @brief Application name indexed by client thread ID.
    std::unordered_map<int, const std::string> app_names;
    std::unordered_map<pid_t, ClientInfo> _clients; ///< active clients indexed by thread ID

    /// @brief Bounded connection history (oldest first); stays empty and zero-cost when control is
    /// off.
    ClientHistory _history;

    /// @brief Protects `_clients` and `files_created_by_producer` against concurrent reads by the
    /// control service (shared lock) while the request thread mutates them (unique lock). The
    /// request thread reads them without locking.
    mutable std::shared_mutex _clients_mutex;

    /// @brief Continuation gate synchronizing cloned children with `CAPIO_REQUEST_CLONE`.
    CloneGate _clone_gate;

    /**
     * @brief Virtual paths registered as produced by each client thread ID.
     *
     * Used on client exit (`handle_exit_group`) to evaluate `ON_TERMINATION` (and directory
     * `ON_CLOSE`) commit rules and to populate control-service snapshots.
     */
    mutable std::unordered_map<pid_t, std::unordered_set<std::string>> files_created_by_producer;

    /**
     * @brief Virtual paths registered as produced by each application name group.
     *
     * Shared across threads with the same `app_name` so multithreaded producers do not block on
     * their own uncommitted outputs, and retained until the last thread of that application exits.
     */
    mutable std::unordered_map<std::string, std::unordered_set<std::string>>
        files_created_by_app_name;

  public:
    /// @brief Create the global server `ClientManager` instance and assign `client_manager`.
    static void make();

    /// @brief Construct the manager using the active CAPIO-CL workflow and control configuration.
    ClientManager();

    /// @brief Destroy the manager and release its owned shared-memory channels.
    ~ClientManager();

    /**
     * @brief Register a POSIX client thread and open its shared-memory data and reply queues.
     *
     * Opens `capio_write_tid_<tid>`, `capio_read_tid_<tid>`, and `response_buffer_<tid>`, records
     * the thread in `app_names`, `_clients`, producer maps, and `_history` (closing any prior
     * entry for the same @p tid across `exec`). When @p wait is `true`, spawns a releasable waiter
     * on `ThreadManager` blocked on `CloneGate::wait(tid)` that replies `1` once
     * unlockClonedChild() is invoked (or when released).
     *
     * @param tid client thread ID (`gettid()`)
     * @param app_name client application name (`CAPIO_APP_NAME` or `CAPIO_DEFAULT_APP_NAME`)
     * @param wait `true` when the handshake follows `clone()`/`fork()` and must wait for the
     *             parent's `CAPIO_REQUEST_CLONE` before receiving its reply
     * @param pid client process ID (`getpid()`), or `-1` if unknown (defaults to @p tid)
     * @param variant `CAPIO_VARIANT_MEMORY`, `CAPIO_VARIANT_FS`, or `0` if unknown
     */
    void registerClient(pid_t tid, const std::string &app_name = CAPIO_DEFAULT_APP_NAME,
                        bool wait = false, pid_t pid = -1, char variant = 0);

    /**
     * @brief Unlock a cloned child thread after its parent's descriptor state has been cloned.
     * @param tid child thread ID to release from `CloneGate`
     */
    void unlockClonedChild(pid_t tid);

    /**
     * @brief Unregister client thread @p tid and tear down its IPC channels and tracking state.
     *
     * Closes the thread's SPSC data buffers and reply queue, discards any stale `CloneGate`
     * allowance, drops pending `RemoteReplies` for @p tid, removes it from `_clients` and
     * `files_created_by_producer`, records its disconnection in `_history`, and removes its
     * `files_created_by_app_name` entry once no live threads remain for that application name.
     *
     * @param tid client thread ID to remove
     */
    void removeClient(pid_t tid);

    /**
     * @brief Send an `off64_t` value (offset, byte count, status, or reply sentinel) to @p tid.
     * @param tid client thread ID
     * @param offset 64-bit value written to `response_buffer_<tid>`
     * @return `true` if the reply was sent; `false` if the client is gone and the reply was dropped
     */
    bool replyToClient(pid_t tid, off64_t offset) {
        return _channels.replyToClient(tid, &offset, sizeof(offset));
    }

    /**
     * @brief Send a `struct stat` reply to client @p tid.
     *
     * Only `st_size`, `st_mode`, `st_uid`, `st_gid`, and timestamps are populated; when `st_size`
     * is `-1` (missing file) or `CAPIO_REPLY_EXCLUDED`, the remaining fields are not meaningful.
     *
     * @param tid client thread ID
     * @param statbuf stat structure written to `response_buffer_<tid>`
     * @return `true` if the reply was sent; `false` if the client is gone
     */
    bool replyToClient(pid_t tid, const struct stat &statbuf) {
        return _channels.replyToClient(tid, &statbuf, sizeof(statbuf));
    }

    /**
     * @brief Reply with @p end_offset to @p tid, then stream @p size bytes of @p data on its SPSC
     * read queue.
     *
     * Used to answer `read` and `getdents`/`getdents64` requests. Dropped silently if @p tid is
     * already gone.
     *
     * @param tid client thread ID
     * @param end_offset updated file or directory offset sent on `response_buffer_<tid>`
     * @param data pointer to payload bytes to write to `capio_read_tid_<tid>`
     * @param size number of bytes in @p data to stream
     */
    void replyToClientWithData(pid_t tid, off64_t end_offset, const char *data, off64_t size);

    /**
     * @brief Record @p path as produced by client thread @p tid and its application name group.
     *
     * Updates both `files_created_by_producer` (for exit-time commit tracking and control
     * snapshots) and `files_created_by_app_name` (for sibling-thread producer recognition).
     *
     * @param tid producer client thread ID
     * @param path virtual path of the produced file or directory
     */
    void registerProducedFile(pid_t tid, std::string path);

    /**
     * @brief Remove @p path from the produced-file sets of @p tid and its application name group.
     * @param tid client thread ID
     * @param path virtual path to remove
     */
    void removeProducedFile(pid_t tid, const std::filesystem::path &path);

    /**
     * @brief Check whether @p tid (or another thread with the same app name) produces @p path.
     * @param tid client thread ID
     * @param path virtual path to test
     * @return `true` if @p path is in `files_created_by_producer[tid]` or
     *         `files_created_by_app_name[getAppName(tid)]`, `false` otherwise
     */
    [[nodiscard]] bool isProducer(pid_t tid, const std::filesystem::path &path) const;

    /**
     * @brief Check whether any currently active client application is registered as producer of @p
     * path.
     * @param path virtual path to test
     * @return `true` if at least one entry in `files_created_by_app_name` contains @p path
     */
    [[nodiscard]] bool hasProducer(const std::filesystem::path &path) const;

    /**
     * @brief Update all tracked produced paths at or beneath @p from to reside at or beneath @p to.
     *
     * Called after a file or directory rename so exit-time commits and producer checks follow the
     * new virtual path.
     *
     * @param from previous virtual path prefix
     * @param to new virtual path prefix
     */
    void renameProducedFiles(const std::string &from, const std::string &to);

    /**
     * @brief Stop tracking producers for @p path and every path beneath it.
     * @param path virtual path prefix to erase from all producer sets
     */
    void forgetProducedFiles(const std::string &path);

    /**
     * @brief Return the set of virtual paths registered as produced by client thread @p tid.
     *
     * Used during `handle_exit_group()` to commit `ON_TERMINATION` files (and `ON_CLOSE`
     * directories) produced by @p tid.
     *
     * @param tid client thread ID
     * @return const reference to the set of produced virtual paths, or an empty set if @p tid is
     *         not registered
     */
    [[nodiscard]] const std::unordered_set<std::string> &getProducedFiles(pid_t tid) const;

    /**
     * @brief Return the application name registered for client thread @p tid.
     * @param tid client thread ID
     * @return const reference to the registered application name, or `default_app_name` if unknown
     */
    [[nodiscard]] const std::string &getAppName(pid_t tid) const;

    /**
     * @brief Return the process ID (`pid`) associated with client thread @p tid.
     * @param tid client thread ID
     * @return recorded process ID, or @p tid itself if @p tid is not a registered client
     */
    [[nodiscard]] pid_t getPid(pid_t tid) const;

    /**
     * @brief Return the client-to-server SPSC data queue (`capio_write_tid_<tid>`) for @p tid.
     * @param tid client thread ID
     * @return reference to the SPSCQueue carrying bytes written by @p tid
     * @throws std::out_of_range If @p tid has no open data queues
     */
    [[nodiscard]] SPSCQueue &getClientToServerDataBuffers(pid_t tid);

    /**
     * @brief Return the number of currently connected POSIX client threads.
     *
     * Thread-safe; acquires `_clients_mutex` shared.
     *
     * @return count of active entries in `_clients`
     */
    [[nodiscard]] size_t getConnectedPosixClients() const;

    /**
     * @brief Return a sorted snapshot of all currently connected POSIX clients.
     *
     * Thread-safe; acquires `_clients_mutex` shared. Results are sorted by `tid`, and each
     * client's `produced` list is sorted lexicographically.
     *
     * @return vector of ConnectedClient snapshots
     */
    [[nodiscard]] std::vector<ConnectedClient> clients() const;

    /**
     * @brief Return a snapshot of client connection history in oldest-first order.
     *
     * Thread-safe; returns an empty vector when the control service is disabled.
     *
     * @return vector of PastClient records
     */
    [[nodiscard]] std::vector<PastClient> history() const;

    /**
     * @brief Fetch the next client request from `request_buffer` and parse its request code.
     * @param str caller-allocated buffer of at least `CAPIO_REQ_MAX_SIZE` bytes receiving the
     * request text
     * @return parsed `CAPIO_REQUEST_*` code, or `-1` on parse failure
     */
    int readNextRequest(char *str);
};

#endif // CAPIO_SERVER_CLIENT_MANAGER_MANAGER_HPP

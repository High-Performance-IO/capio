/**
 * @file clone.hpp
 * @brief Continuation gate synchronizing cloned/forked client children with their parent's
 * `CAPIO_REQUEST_CLONE` request.
 */
#ifndef CAPIO_SERVER_CLIENT_MANAGER_CLONE_HPP
#define CAPIO_SERVER_CLIENT_MANAGER_CLONE_HPP

#include <condition_variable>
#include <mutex>
#include <sys/types.h>
#include <vector>

/**
 * @brief Synchronizes cloned/forked child handshakes with their parent's `CAPIO_REQUEST_CLONE`.
 *
 * After `clone()` or `fork()`, the child thread may send `CAPIO_REQUEST_HANDSHAKE_NAMED` (with
 * `wait = 1`) before the parent's `CAPIO_REQUEST_CLONE` request has cloned the parent's open
 * file-descriptor mappings on the server. `ClientManager::registerClient()` spawns a releasable
 * waiter blocked in wait(), and `clone_handler()` calls allow() (via
 * `ClientManager::unlockClonedChild()`) once `StorageManager::clone()` finishes so the child
 * receives its handshake reply and proceeds with valid server-side descriptor state.
 */
class CloneGate {
    std::mutex _mutex;           ///< protects `_allowed`
    std::vector<int> _allowed;   ///< child thread IDs already allowed by their parent to continue
    std::condition_variable _cv; ///< wakes waiters blocked in wait() when an allowance is added

  public:
    /**
     * @brief Record that cloned child @p tid may continue and wake any waiting handshake thread.
     *
     * May be called before or after wait() for @p tid.
     *
     * @param tid child thread ID
     * @throws std::bad_alloc If the allowance entry cannot be appended
     */
    void allow(pid_t tid);

    /**
     * @brief Block until the parent calls allow() for @p tid, then consume one allowance.
     * @param tid child thread ID
     */
    void wait(pid_t tid);

    /**
     * @brief Discard all pending allowances for @p tid.
     *
     * Called when a client disconnects so that a stale allowance (for instance for a child that
     * `exec`ed without waiting) cannot accidentally unblock a future thread reusing @p tid.
     *
     * @param tid thread ID whose pending allowances should be erased
     */
    void forget(pid_t tid);
};

#endif // CAPIO_SERVER_CLIENT_MANAGER_CLONE_HPP

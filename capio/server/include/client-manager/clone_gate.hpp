#ifndef CAPIO_SERVER_CLIENT_MANAGER_CLONE_GATE_HPP
#define CAPIO_SERVER_CLIENT_MANAGER_CLONE_GATE_HPP

#include <condition_variable>
#include <mutex>
#include <sys/types.h>
#include <vector>

/// @brief Synchronizes cloned children with the parent that lets them continue
class CloneGate {
    std::mutex _mutex;           ///< protects _allowed
    std::vector<int> _allowed;   ///< children that the parent allowed to continue
    std::condition_variable _cv; ///< wakes children waiting for an allowance

  public:
    /**
     * @brief Let a cloned child continue
     * @param tid the child thread
     * @throws std::bad_alloc If the allowance cannot be recorded
     */
    void allow(pid_t tid);

    /**
     * @brief Wait until the parent allows @p tid to continue, then consume its allowance
     * @param tid the child thread
     */
    void wait(pid_t tid);

    /**
     * @brief Forget every allowance for @p tid
     * @param tid the child thread
     */
    void forget(pid_t tid);
};

#endif // CAPIO_SERVER_CLIENT_MANAGER_CLONE_GATE_HPP

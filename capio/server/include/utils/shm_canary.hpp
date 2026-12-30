/**
 * @file shm_canary.hpp
 * @brief Shared-memory canary guarding against duplicate server instances on the same host.
 */
#ifndef CAPIO_SHM_CANARY_HPP
#define CAPIO_SHM_CANARY_HPP
#include <string>

/**
 * @brief RAII POSIX shared-memory canary ensuring one CAPIO server per workflow on a host.
 *
 * Opens an exclusive shared-memory object (`O_CREAT | O_EXCL`) named after the resolved workflow
 * name so a second server starting on the same host for the same workflow detects the conflict and
 * terminates immediately via `ERR_EXIT`. The destructor closes the descriptor and unlinks the
 * shared-memory object during teardown.
 */
class CapioShmCanary {
    int _shm_id;              ///< File descriptor of the created POSIX shared-memory object.
    std::string _canary_name; ///< Shared-memory object name derived from the workflow name.

  public:
    /**
     * @brief Create the exclusive shared-memory canary for a workflow.
     *
     * Exits the process via `ERR_EXIT` if @p capio_workflow_name is empty or if the canary already
     * exists on this host.
     *
     * @param capio_workflow_name Resolved CAPIO-CL workflow name used as the canary identifier.
     */
    explicit CapioShmCanary(const std::string &capio_workflow_name);

    /// @brief Close and unlink the shared-memory canary object.
    ~CapioShmCanary();
};
#endif // CAPIO_SHM_CANARY_HPP

/**
 * @file guard.hpp
 * @brief RAII file-lifetime guard pinning a CapioFile during asynchronous waits.
 */

#ifndef CAPIO_SERVER_STORAGE_FILE_GUARD_HPP
#define CAPIO_SERVER_STORAGE_FILE_GUARD_HPP

#include "common/constants.hpp"
#include "common/platform.hpp"

class CapioFile;

/**
 * @class CapioFileGuard
 * @brief RAII guard that pins a CapioFile and its synchronization state during an async wait.
 *
 * Construction increments the file's waiter counter under `CapioFile::_mutex` so `~CapioFile()`
 * marks the file removed, wakes all condition variables, and blocks until every active guard has
 * been released. Production callers must obtain guards via `StorageManager::createFileGuard()`
 * while `StorageManager::_mutex_storage` is held shared, preventing races with concurrent removal.
 *
 * `CapioFileGuard` is move-only so it can be moved into a non-releasable waiter without extra heap
 * allocation. Callers must invoke `reset()` immediately after a wait finishes—before performing
 * another storage lookup or replying to a client/server—and must re-resolve the path instead of
 * dereferencing a raw `CapioFile &` afterward.
 */
class CapioFileGuard {
    const CapioFile *_file; ///< Guarded file whose synchronization state is kept alive.
    bool _active = true;    ///< True while this guard owns an active waiter registration.

  public:
    /**
     * @brief Construct a guard and register an active wait on @p file.
     *
     * Prefer `StorageManager::createFileGuard()` so registration is atomic with path lookup.
     *
     * @param file File whose synchronization state is kept alive.
     */
    explicit CapioFileGuard(const CapioFile &file);

    /**
     * @brief Transfer waiter ownership from @p other to this guard.
     * @param other Source guard, left inactive after the move.
     */
    CapioFileGuard(CapioFileGuard &&other) noexcept;

    /** @brief Release the waiter registration if this guard is still active. */
    ~CapioFileGuard();

    /** @brief Copy construction is disabled; guards represent unique waiter registrations. */
    CapioFileGuard(const CapioFileGuard &) = delete;

    /** @brief Copy assignment is disabled; guards represent unique waiter registrations. */
    CapioFileGuard &operator=(const CapioFileGuard &) = delete;

    /** @brief Move assignment is disabled; guards are constructed in place or move-constructed. */
    CapioFileGuard &operator=(CapioFileGuard &&) = delete;

    /**
     * @brief Release the waiter registration immediately and notify teardown waiters.
     *
     * Safe to call multiple times; a reset guard becomes inert and cannot be inspected or waited
     * on again.
     */
    void reset();

    /**
     * @brief Access the guarded file for mutation.
     * @return Mutable reference to the guarded CapioFile.
     * @throws std::logic_error If this guard has been moved from or reset.
     */
    CapioFile &file();

    /**
     * @brief Access the guarded file for read-only inspection.
     * @return Const reference to the guarded CapioFile.
     * @throws std::logic_error If this guard has been moved from or reset.
     */
    const CapioFile &file() const;

    /**
     * @brief Block until the guarded file is committed or marked removed.
     * @throws std::logic_error If this guard has been moved from or reset.
     */
    void waitForCommit() const;

    /**
     * @brief Block until stored data reaches @p offset, or the file is committed or removed.
     * @param offset Minimum stored size in bytes required to wake the wait.
     * @throws std::logic_error If this guard has been moved from or reset.
     */
    void waitForData(off64_t offset) const;
};

#endif // CAPIO_SERVER_STORAGE_FILE_GUARD_HPP

/**
 * @file semaphore.hpp
 * @brief Lock and POSIX semaphore wrappers (`NoLock`, `NamedSemaphore`, `Semaphore`) used to
 * synchronize shared-memory queues and intra-process operations.
 */
#ifndef CAPIO_SEMS_HPP
#define CAPIO_SEMS_HPP

#include <cerrno>
#include <semaphore.h>

#include <utility>

#include "common/syscall.hpp"

#ifdef __CAPIO_POSIX
#include "calf/SyscallLogger.h"
#else
#include "calf/StlLogger.h"
#endif

/**
 * @brief No-op BasicLockable policy for single-producer/single-consumer `Queue` instantiations.
 */
class NoLock {
  public:
    /**
     * Construct a no-op lock matching NamedSemaphore's constructor signature.
     *
     * @param name Semaphore name (unused).
     * @param init_value Initial semaphore value (unused).
     * @param unlink_on_destroy Whether destruction would unlink the name (unused).
     */
    NoLock(const std::string &name, unsigned int init_value,
           [[maybe_unused]] bool unlink_on_destroy = true) {
        START_LOG(capio_syscall(SYS_gettid), "call(name=%s, initial_value=%d)", name.c_str(),
                  init_value);
    }

    NoLock(const NoLock &)            = delete;
    NoLock &operator=(const NoLock &) = delete;
    ~NoLock()                         = default;

    /// @brief No-op lock operation.
    static inline void lock() { START_LOG(capio_syscall(SYS_gettid), "call()"); };

    /// @brief No-op unlock operation.
    static inline void unlock() { START_LOG(capio_syscall(SYS_gettid), "call()"); };
};

/**
 * @brief RAII wrapper around a POSIX named semaphore (`sem_open`) shared across processes.
 *
 * Implements `lock()` / `unlock()` so it can be used with `std::lock_guard` or as a counting
 * semaphore inside `Queue`. Only the thread that created the wrapper unlinks `_name` on
 * destruction, preventing forked children from deleting parent IPC objects.
 */
class NamedSemaphore {
  private:
    const std::string _name;       ///< POSIX semaphore name in `/dev/shm`.
    sem_t *_sem;                   ///< Handle returned by `sem_open`.
    const bool _unlink_on_destroy; ///< Whether this object may unlink _name on destruction.
    const long _owner_tid;         ///< Thread that created this object; fork children skip unlink.

  public:
    /**
     * Open or create a named POSIX semaphore.
     *
     * @param name POSIX semaphore name.
     * @param init_value Initial value when creating the semaphore.
     * @param unlink_on_destroy If true, unlink @p name on destruction from the owning thread.
     */
    NamedSemaphore(std::string name, unsigned int init_value, bool unlink_on_destroy = true)
        : _name(std::move(name)), _unlink_on_destroy(unlink_on_destroy),
          _owner_tid(capio_syscall(SYS_gettid)) {
        START_LOG(capio_syscall(SYS_gettid), " call(name=%s, init_value=%d)", _name.c_str(),
                  init_value);

        _sem = sem_open(_name.c_str(), O_CREAT | O_RDWR, S_IRUSR | S_IWUSR, init_value);
        if (_sem == SEM_FAILED) {
            ERR_EXIT(" sem_open %s failed", _name.c_str());
        }
    }

    NamedSemaphore(const NamedSemaphore &)            = delete;
    NamedSemaphore &operator=(const NamedSemaphore &) = delete;

    /**
     * @brief Close the semaphore handle and unlink `_name` when owned by this thread.
     */
    ~NamedSemaphore() {
        START_LOG(capio_syscall(SYS_gettid), "call()");
        // A named semaphore is closed, not destroyed: sem_destroy is for unnamed ones
        if (sem_close(_sem) != 0) {
            ERR_EXIT_EXCEPT_CHOICE(false, " closing of semaphore %s failed", _name.c_str());
        }
        LOG(" Closed shared semaphore %s", _name.c_str());
        if (_unlink_on_destroy && capio_syscall(SYS_gettid) == _owner_tid) {
            // Another object of the same name, e.g. a queue attached to the one of the server, may
            // have unlinked it already: the name is gone either way
            if (sem_unlink(_name.c_str()) != 0 && errno != ENOENT) {
                ERR_EXIT_EXCEPT_CHOICE(false, " destruction of semaphore %s failed", _name.c_str());
            }
            LOG(" Unlinked shared semaphore %s", _name.c_str());
        }
    }

    /**
     * @brief Decrement (wait on) the named semaphore, retrying automatically on `EINTR`.
     */
    inline void lock() {
        START_LOG(capio_syscall(SYS_gettid), "call(name=%s)", _name.c_str());

        // A signal handler interrupts sem_wait, SA_RESTART or not: wait again
        while (sem_wait(_sem) == -1) {
            if (errno != EINTR) {
                ERR_EXIT(" unable to acquire %s", _name.c_str());
            }
        }
    }

    /**
     * @brief Increment (post) the named semaphore, waking a waiting process or thread.
     */
    inline void unlock() {
        START_LOG(capio_syscall(SYS_gettid), "call(name=%s)", _name.c_str());

        if (sem_post(_sem) == -1) {
            ERR_EXIT(" unable to release %s", _name.c_str());
        }
    }
};

/**
 * @brief RAII wrapper around an intra-process unnamed POSIX semaphore (`sem_init`).
 *
 * Used on Linux only (macOS does not support POSIX unnamed semaphores, so the server avoids it).
 */
class Semaphore {
  private:
    sem_t _sem{}; ///< Underlying unnamed POSIX semaphore object.

  public:
    /**
     * @brief Initialize an unnamed intra-process semaphore with @p init_value.
     * @param init_value Initial semaphore count.
     */
    explicit Semaphore(unsigned int init_value) {
        START_LOG(capio_syscall(SYS_gettid), "call(init_value=%d)", init_value);

        if (sem_init(&_sem, 0, init_value) != 0) {
            ERR_EXIT("initialization of unnamed semaphore failed");
        }
    }

    Semaphore(const Semaphore &)            = delete;
    Semaphore &operator=(const Semaphore &) = delete;

    /**
     * @brief Destroy the unnamed POSIX semaphore.
     */
    ~Semaphore() {
        START_LOG(capio_syscall(SYS_gettid), "call()");
        if (sem_destroy(&_sem) != 0) {
            ERR_EXIT_EXCEPT_CHOICE(false, "destruction of unnamed semaphore failed");
        }
    }

    /**
     * @brief Decrement (wait on) the semaphore, retrying automatically on `EINTR`.
     */
    inline void lock() {
        START_LOG(capio_syscall(SYS_gettid), "call()");
        // A signal handler interrupts sem_wait, SA_RESTART or not: wait again
        while (sem_wait(&_sem) == -1) {
            if (errno != EINTR) {
                ERR_EXIT("unable to acquire unnamed semaphore");
            }
        }
    }

    /**
     * @brief Increment (post) the semaphore.
     */
    inline void unlock() {
        START_LOG(capio_syscall(SYS_gettid), "call()");
        if (sem_post(&_sem) == -1) {
            ERR_EXIT("unable to release unnamed semaphore");
        }
    }
};

#endif // CAPIO_SEMS_HPP
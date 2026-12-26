#ifndef CAPIO_SEMS_HPP
#define CAPIO_SEMS_HPP

#include <cerrno>
#include <climits>
#include <condition_variable>
#include <mutex>
#include <string>
#include <utility>

#include <fcntl.h>
#include <semaphore.h>
#include <sys/stat.h>

#include "common/platform.hpp"
#include "common/syscall.hpp"

#ifndef SEM_VALUE_MAX
#define SEM_VALUE_MAX INT_MAX
#endif

#ifdef __CAPIO_POSIX
#include "calf/SyscallLogger.h"
#else
#include "calf/StlLogger.h"
#endif

/**
 * @brief No-op lock policy matching NamedSemaphore's interface for single-producer/single-consumer
 * queues.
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
        START_LOG(capio_tid(), "call(name=%s, initial_value=%d)", name.c_str(), init_value);
    }

    NoLock(const NoLock &)            = delete;
    NoLock &operator=(const NoLock &) = delete;
    ~NoLock()                         = default;

    /** @brief No-op acquire. */
    static inline void lock() { START_LOG(capio_tid(), "call()"); }

    /**
     * @brief Non-blocking no-op acquire.
     * @return Always true.
     */
    [[nodiscard]] static inline bool tryLock() {
        START_LOG(capio_tid(), "call()");
        return true;
    }

    /** @brief No-op release. */
    static inline void unlock() { START_LOG(capio_tid(), "call()"); }
};

/**
 * @brief Cross-process named POSIX semaphore wrapper.
 */
class NamedSemaphore {
  private:
    const std::string _name;       ///< Logical semaphore name for diagnostics.
    const std::string _ipc_name;   ///< Kernel-accepted POSIX semaphore name.
    sem_t *_sem;                   ///< Underlying POSIX semaphore handle.
    const bool _unlink_on_destroy; ///< Whether this object may unlink _ipc_name on destruction.
    const pid_t _owner_tid;        ///< Thread that created this object; fork children skip unlink.

  public:
    /**
     * Open or create a named POSIX semaphore.
     *
     * @param name Logical POSIX semaphore name.
     * @param init_value Initial value when creating the semaphore.
     * @param unlink_on_destroy If true, unlink @p name on destruction from the owning thread.
     */
    NamedSemaphore(std::string name, unsigned int init_value, bool unlink_on_destroy = true)
        : _name(std::move(name)), _ipc_name(PosixIpc::name(_name)),
          _unlink_on_destroy(unlink_on_destroy), _owner_tid(capio_tid()) {
        START_LOG(capio_tid(), " call(name=%s, init_value=%d)", _name.c_str(), init_value);

        if (init_value > static_cast<unsigned int>(SEM_VALUE_MAX)) {
            ERR_EXIT(" sem_open %s failed", _name.c_str());
        }
        _sem = sem_open(_ipc_name.c_str(), O_CREAT | O_RDWR, S_IRUSR | S_IWUSR, init_value);
        if (_sem == SEM_FAILED) {
            ERR_EXIT(" sem_open %s failed", _name.c_str());
        }
    }

    NamedSemaphore(const NamedSemaphore &)            = delete;
    NamedSemaphore &operator=(const NamedSemaphore &) = delete;

    ~NamedSemaphore() {
        START_LOG(capio_tid(), "call()");
        // A named semaphore is closed, not destroyed: sem_destroy is for unnamed ones.
#ifndef __APPLE__
        if (sem_close(_sem) != 0) {
            ERR_EXIT_EXCEPT_CHOICE(false, " closing of semaphore %s failed", _name.c_str());
        }
        LOG(" Closed shared semaphore %s", _name.c_str());
#endif
        // macOS can block in sem_close() while another thread waits on the semaphore.
        if (_unlink_on_destroy && capio_tid() == _owner_tid) {
            // Another object of the same name, e.g. a queue attached to the one of the server, may
            // have unlinked it already: the name is gone either way.
            if (sem_unlink(_ipc_name.c_str()) != 0 && errno != ENOENT) {
                ERR_EXIT_EXCEPT_CHOICE(false, " destruction of semaphore %s failed", _name.c_str());
            }
            LOG(" Unlinked shared semaphore %s", _name.c_str());
        }
    }

    /**
     * Decrement the semaphore, blocking until its count is positive and retrying on `EINTR`.
     */
    inline void lock() {
        START_LOG(capio_tid(), "call(name=%s)", _name.c_str());

        // A signal handler interrupts sem_wait, SA_RESTART or not: wait again.
        while (sem_wait(_sem) == -1) {
            if (errno != EINTR) {
                ERR_EXIT(" unable to acquire %s", _name.c_str());
            }
        }
    }

    /**
     * Attempt to decrement the semaphore without blocking.
     *
     * @return True if a token was acquired; false if the count was zero (`EAGAIN`).
     */
    [[nodiscard]] inline bool tryLock() {
        START_LOG(capio_tid(), "call(name=%s)", _name.c_str());

        while (sem_trywait(_sem) == -1) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN) {
                return false;
            }
            ERR_EXIT(" unable to try-acquire %s", _name.c_str());
        }
        return true;
    }

    /**
     * Increment the semaphore, waking one waiting thread or process.
     */
    inline void unlock() {
        START_LOG(capio_tid(), "call(name=%s)", _name.c_str());

        if (sem_post(_sem) == -1) {
            ERR_EXIT(" unable to release %s", _name.c_str());
        }
    }
};

/**
 * @brief In-process counting semaphore implemented with standard C++17 synchronization primitives.
 */
class Semaphore {
  private:
    std::mutex _mutex;           ///< Protects _value.
    std::condition_variable _cv; ///< Notifies threads waiting for a positive count.
    unsigned int _value;         ///< Current token count, bounded by SEM_VALUE_MAX.

  public:
    /**
     * Construct an in-process counting semaphore with initial count @p init_value.
     *
     * @param init_value Initial token count, at most `SEM_VALUE_MAX`.
     */
    explicit Semaphore(const unsigned int init_value) : _value(init_value) {
        START_LOG(capio_tid(), "call(init_value=%d)", init_value);

        if (init_value > static_cast<unsigned int>(SEM_VALUE_MAX)) {
            ERR_EXIT("initialization of unnamed semaphore failed");
        }
    }

    Semaphore(const Semaphore &)            = delete;
    Semaphore &operator=(const Semaphore &) = delete;

    ~Semaphore() { START_LOG(capio_tid(), "call()"); }

    /**
     * Decrement the semaphore, waiting until at least one token is available.
     */
    inline void lock() {
        START_LOG(capio_tid(), "call()");
        std::unique_lock<std::mutex> lg(_mutex);
        _cv.wait(lg, [this] { return _value > 0; });
        --_value;
    }

    /**
     * Increment the semaphore and wake one waiting thread.
     */
    inline void unlock() {
        START_LOG(capio_tid(), "call()");
        {
            std::lock_guard<std::mutex> lg(_mutex);
            if (_value >= static_cast<unsigned int>(SEM_VALUE_MAX)) {
                ERR_EXIT("unable to release unnamed semaphore");
            }
            ++_value;
        }
        _cv.notify_one();
    }
};

#endif // CAPIO_SEMS_HPP

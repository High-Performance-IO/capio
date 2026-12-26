#ifndef CAPIO_SEMS_HPP
#define CAPIO_SEMS_HPP

#include <atomic>
#include <cerrno>
#include <semaphore.h>

#include <utility>

#include "common/syscall.hpp"

#ifdef __CAPIO_POSIX
#include "calf/SyscallLogger.h"
#else
#include "calf/StlLogger.h"
#endif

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

    static inline void lock() { START_LOG(capio_syscall(SYS_gettid), "call()"); };

    static inline void unlock() { START_LOG(capio_syscall(SYS_gettid), "call()"); };
};

class NamedSemaphore {
  private:
    const std::string _name;
    sem_t *_sem;
    const bool _unlink_on_destroy; ///< Whether this object may unlink _name on destruction.
    const long _owner_tid;         ///< Thread that created this object; fork children skip unlink.
#ifdef __APPLE__
    std::atomic<int> _waiting{0}; ///< Threads of this process inside lock().
#endif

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

        _sem = sem_open(PosixIpc::name(_name).c_str(), O_CREAT | O_RDWR, S_IRUSR | S_IWUSR,
                        init_value);
        if (_sem == SEM_FAILED) {
            ERR_EXIT(" sem_open %s failed", _name.c_str());
        }
    }

    NamedSemaphore(const NamedSemaphore &)            = delete;
    NamedSemaphore &operator=(const NamedSemaphore &) = delete;
    ~NamedSemaphore() {
        START_LOG(capio_syscall(SYS_gettid), "call()");
        // A named semaphore is closed, not destroyed: sem_destroy is for unnamed ones
#ifdef __APPLE__
        // sem_close blocks while a thread of this process waits, as the reader of the requests does
        // when the server ends: the semaphore is then left to the end of the process
        if (_waiting == 0 && sem_close(_sem) != 0) {
#else
        if (sem_close(_sem) != 0) {
#endif
            ERR_EXIT_EXCEPT_CHOICE(false, " closing of semaphore %s failed", _name.c_str());
        }
        LOG(" Closed shared semaphore %s", _name.c_str());
        if (_unlink_on_destroy && capio_syscall(SYS_gettid) == _owner_tid) {
            // Another object of the same name, e.g. a queue attached to the one of the server, may
            // have unlinked it already: the name is gone either way
            if (sem_unlink(PosixIpc::name(_name).c_str()) != 0 && errno != ENOENT) {
                ERR_EXIT_EXCEPT_CHOICE(false, " destruction of semaphore %s failed", _name.c_str());
            }
            LOG(" Unlinked shared semaphore %s", _name.c_str());
        }
    }

    inline void lock() {
        START_LOG(capio_syscall(SYS_gettid), "call(name=%s)", _name.c_str());

        // A signal handler interrupts sem_wait, SA_RESTART or not: wait again
#ifdef __APPLE__
        ++_waiting;
#endif
        while (sem_wait(_sem) == -1) {
            if (errno != EINTR) {
                ERR_EXIT(" unable to acquire %s", _name.c_str());
            }
        }
#ifdef __APPLE__
        --_waiting;
#endif
    }

    inline void unlock() {
        START_LOG(capio_syscall(SYS_gettid), "call(name=%s)", _name.c_str());

        if (sem_post(_sem) == -1) {
            ERR_EXIT(" unable to release %s", _name.c_str());
        }
    }
};

#ifndef __APPLE__ // it has no unnamed semaphores
class Semaphore {
  private:
    sem_t _sem{};

  public:
    explicit Semaphore(unsigned int init_value) {
        START_LOG(capio_syscall(SYS_gettid), "call(init_value=%d)", init_value);

        if (sem_init(&_sem, 0, init_value) != 0) {
            ERR_EXIT("initialization of unnamed semaphore failed");
        }
    }

    Semaphore(const Semaphore &)            = delete;
    Semaphore &operator=(const Semaphore &) = delete;
    ~Semaphore() {
        START_LOG(capio_syscall(SYS_gettid), "call()");
        if (sem_destroy(&_sem) != 0) {
            ERR_EXIT_EXCEPT_CHOICE(false, "destruction of unnamed semaphore failed");
        }
    }

    inline void lock() {
        START_LOG(capio_syscall(SYS_gettid), "call()");
        // A signal handler interrupts sem_wait, SA_RESTART or not: wait again
        while (sem_wait(&_sem) == -1) {
            if (errno != EINTR) {
                ERR_EXIT("unable to acquire unnamed semaphore");
            }
        }
    }

    inline void unlock() {
        START_LOG(capio_syscall(SYS_gettid), "call()");
        if (sem_post(&_sem) == -1) {
            ERR_EXIT("unable to release unnamed semaphore");
        }
    }
};
#endif

#endif // CAPIO_SEMS_HPP
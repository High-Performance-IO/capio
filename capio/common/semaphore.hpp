#ifndef CAPIO_SEMS_HPP
#define CAPIO_SEMS_HPP

#include <cerrno>
#include <semaphore.h>

#include <utility>

#ifdef __APPLE__
#include <condition_variable>
#include <mutex>
#endif

#ifdef __CAPIO_POSIX
#include "calf/SyscallLogger.h"
#else
#include "calf/StlLogger.h"
#endif

class NoLock {
  public:
    NoLock(const std::string &name, unsigned int init_value) {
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

  public:
    NamedSemaphore(std::string name, unsigned int init_value) : _name(std::move(name)) {
        START_LOG(capio_syscall(SYS_gettid), " call(name=%s, init_value=%d)", _name.c_str(),
                  init_value);

        _sem = sem_open(_name.c_str(), O_CREAT | O_RDWR, S_IRUSR | S_IWUSR, init_value);
        if (_sem == SEM_FAILED) {
            ERR_EXIT(" sem_open %s failed", _name.c_str());
        }
    }

    NamedSemaphore(const NamedSemaphore &)            = delete;
    NamedSemaphore &operator=(const NamedSemaphore &) = delete;
    ~NamedSemaphore() {
        START_LOG(capio_syscall(SYS_gettid), "call()");
        // A named semaphore is closed, not destroyed: sem_destroy is for unnamed ones
#ifndef __APPLE__
        if (sem_close(_sem) != 0) {
            ERR_EXIT_EXCEPT_CHOICE(false, " closing of semaphore %s failed", _name.c_str());
        }
        LOG(" Closed shared semaphore %s", _name.c_str());
#endif
        // shortcut: not closed on macOS, where sem_close blocks while a thread waits on the
        // semaphore, as the request thread of the server does at shutdown. The exit closes it; a
        // server that outlives many clients keeps their handles until then
        // Another object of the same name, e.g. a queue attached to the one of the server, may
        // have unlinked it already: the name is gone either way
        if (sem_unlink(_name.c_str()) != 0 && errno != ENOENT) {
            ERR_EXIT_EXCEPT_CHOICE(false, " destruction of semaphore %s failed", _name.c_str());
        }
        LOG(" Unlinked shared semaphore %s", _name.c_str());
    }

    inline void lock() {
        START_LOG(capio_syscall(SYS_gettid), "call(name=%s)", _name.c_str());

        // A signal handler interrupts sem_wait, SA_RESTART or not: wait again
        while (sem_wait(_sem) == -1) {
            if (errno != EINTR) {
                ERR_EXIT(" unable to acquire %s", _name.c_str());
            }
        }
    }

    inline void unlock() {
        START_LOG(capio_syscall(SYS_gettid), "call(name=%s)", _name.c_str());

        if (sem_post(_sem) == -1) {
            ERR_EXIT(" unable to release %s", _name.c_str());
        }
    }
};

#ifdef __APPLE__
// macOS has no unnamed semaphores
class Semaphore {
    std::mutex _mutex;
    std::condition_variable _cv;
    unsigned int _value;

  public:
    explicit Semaphore(unsigned int init_value) : _value(init_value) {}

    Semaphore(const Semaphore &)            = delete;
    Semaphore &operator=(const Semaphore &) = delete;
    ~Semaphore()                            = default;

    inline void lock() {
        std::unique_lock<std::mutex> lg(_mutex);
        _cv.wait(lg, [this] { return _value > 0; });
        --_value;
    }

    inline void unlock() {
        std::lock_guard<std::mutex> lg(_mutex);
        ++_value;
        _cv.notify_one();
    }
};
#else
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

#endif // __APPLE__

#endif // CAPIO_SEMS_HPP
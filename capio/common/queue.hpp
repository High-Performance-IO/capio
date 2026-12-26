#ifndef CAPIO_QUEUE_HPP
#define CAPIO_QUEUE_HPP

#include <atomic>
#include <cstring>
#include <iostream>
#include <mutex>

#include <semaphore.h>

#ifdef __CAPIO_POSIX
#include "calf/SyscallLogger.h"
#else
#include "calf/StlLogger.h"
#endif
#include "common/constants.hpp"
#include "common/syscall.hpp"

#include "common/semaphore.hpp"
#include "common/shm.hpp"

template <class T, class Mutex> class Queue {
  private:
    void *_shm;
    const long int _max_num_elems, _elem_size; // elements size in bytes
    long int _buff_size;                       // buffer size in bytes
    long int *_first_elem = nullptr, *_last_elem = nullptr;
    const std::string _shm_name, _first_elem_name, _last_elem_name;
    const bool _unlink_on_destroy; ///< Whether this object may unlink its shared memory names.
    const pid_t _owner_tid;        ///< Thread that created this object; fork children skip unlink.
    std::atomic_bool _stopped{
        false}; ///< Set by stop() to unblock an in-process reader at teardown.
    Mutex _mutex;
    mutable NamedSemaphore _sem_num_elems;
    NamedSemaphore _sem_num_empty;

    inline bool _read(T *buff_recv, int num_bytes) {
        _sem_num_elems.lock();
        if (_stopped.load(std::memory_order_acquire)) {
            return false;
        }

        std::lock_guard<Mutex> lg(_mutex);
        std::memcpy(reinterpret_cast<char *>(buff_recv),
                    reinterpret_cast<char *>(_shm) + *_first_elem, num_bytes);
        *_first_elem = (*_first_elem + _elem_size) % _buff_size;

        _sem_num_empty.unlock();
        return true;
    }

    inline void _write(const T *data, int num_bytes) {
        _sem_num_empty.lock();

        std::lock_guard<Mutex> lg(_mutex);
        std::memcpy(reinterpret_cast<char *>(_shm) + *_last_elem,
                    reinterpret_cast<const char *>(data), num_bytes);
        *_last_elem = (*_last_elem + _elem_size) % _buff_size;

        _sem_num_elems.unlock();
    }

  public:
    /**
     * Open or create a shared-memory circular queue.
     *
     * @param shm_name Queue base name.
     * @param max_num_elems Maximum number of elements in the queue.
     * @param elem_size Size of each element in bytes.
     * @param workflow_name Workflow prefix used to build shared memory names.
     * @param unlink_on_destroy If true, unlink shared memory and semaphore names on destruction
     * from the owning thread.
     */
    Queue(const std::string &shm_name, const long int max_num_elems, const long int elem_size,
          const std::string &workflow_name, bool unlink_on_destroy = true)
        : _max_num_elems(max_num_elems), _elem_size(elem_size),
          _buff_size(_max_num_elems * _elem_size), _shm_name(workflow_name + "_" + shm_name),
          _first_elem_name(workflow_name + SHM_FIRST_ELEM + shm_name),
          _last_elem_name(workflow_name + SHM_LAST_ELEM + shm_name),
          _unlink_on_destroy(unlink_on_destroy), _owner_tid(capio_tid()),
          _mutex(workflow_name + SHM_MUTEX_PREFIX + shm_name, 1, unlink_on_destroy),
          _sem_num_elems(workflow_name + SHM_SEM_ELEMS + shm_name, 0, unlink_on_destroy),
          _sem_num_empty(workflow_name + SHM_SEM_EMPTY + shm_name, max_num_elems,
                         unlink_on_destroy) {
        START_LOG(capio_tid(),
                  "call(shm_name=%s, _max_num_elems=%ld, elem_size=%ld, "
                  "workflow_name=%s)",
                  shm_name.data(), max_num_elems, elem_size, workflow_name.data());

        _first_elem = (long int *) create_shm(_first_elem_name, sizeof(long int));
        _last_elem  = (long int *) create_shm(_last_elem_name, sizeof(long int));
        _shm        = get_shm_if_exist(_shm_name);
        if (_shm == nullptr) {
            *_first_elem = 0;
            *_last_elem  = 0;
            _shm         = create_shm(_shm_name, _buff_size);
        }
    }

    Queue(const Queue &)            = delete;
    Queue &operator=(const Queue &) = delete;
    ~Queue() {
        START_LOG(capio_tid(), "call(_shm_name=%s, _first_elem_name=%s, _last_elem_name=%s)",
                  _shm_name.c_str(), _first_elem_name.c_str(), _last_elem_name.c_str());
        if (_shm != nullptr) {
            munmap(_shm, _buff_size);
            _shm = nullptr;
        }
        if (_first_elem != nullptr) {
            munmap(_first_elem, sizeof(long int));
            _first_elem = nullptr;
        }
        if (_last_elem != nullptr) {
            munmap(_last_elem, sizeof(long int));
            _last_elem = nullptr;
        }
        if (_unlink_on_destroy && capio_tid() == _owner_tid) {
            SHM_DESTROY_CHECK(_shm_name.c_str());
            SHM_DESTROY_CHECK(_first_elem_name.c_str());
            SHM_DESTROY_CHECK(_last_elem_name.c_str());
        }
    }

    /**
     * Unblock an in-process thread waiting in read() or fetch() so the queue can be destroyed
     * cleanly without any thread still blocked in `sem_wait`.
     */
    inline void stop() {
        if (!_stopped.exchange(true, std::memory_order_acq_rel)) {
            _sem_num_elems.unlock();
        }
    }

    /**
     * Check whether the queue currently holds at least one readable element.
     *
     * @return True if at least one element is available.
     */
    [[nodiscard]] inline bool hasData() const {
        if (!_sem_num_elems.tryLock()) {
            return false;
        }
        _sem_num_elems.unlock();
        return true;
    }

    /**
     * Attempt to read a single element without blocking.
     *
     * @param buf_rcv Destination buffer of at least `_elem_size` bytes.
     * @return True if an element was read; false if the queue was empty or stopped.
     */
    [[nodiscard]] inline bool tryRead(T *buf_rcv) {
        START_LOG(capio_tid(), "call(buff_rcv=0x%08x)", buf_rcv);
        if (_stopped.load(std::memory_order_acquire) || !_sem_num_elems.tryLock()) {
            return false;
        }
        {
            std::lock_guard<Mutex> lg(_mutex);
            std::memcpy(reinterpret_cast<char *>(buf_rcv),
                        reinterpret_cast<char *>(_shm) + *_first_elem, _elem_size);
            *_first_elem = (*_first_elem + _elem_size) % _buff_size;
        }
        _sem_num_empty.unlock();
        return true;
    }

    inline T *fetch() {
        START_LOG(capio_tid(), "call()");

        _sem_num_elems.lock();
        if (_stopped.load(std::memory_order_acquire)) {
            return nullptr;
        }

        std::lock_guard<Mutex> lg(_mutex);
        T *segment   = reinterpret_cast<char *>(_shm) + *_first_elem;
        *_first_elem = (*_first_elem + _elem_size) % _buff_size;

        _sem_num_empty.unlock();

        return segment;
    }

    inline auto get_name() { return this->_shm_name; }

    inline void read(T *buff_rcv, long int num_bytes) {
        START_LOG(capio_tid(), "call(buff_rcv=0x%08x, num_bytes=%ld)", buff_rcv, num_bytes);

        off64_t n_reads = num_bytes / _elem_size;
        size_t r        = num_bytes % _elem_size;

        for (int i = 0; i < n_reads; i++) {
            if (!_read(reinterpret_cast<T *>(reinterpret_cast<char *>(buff_rcv) + i * _elem_size),
                       _elem_size)) {
                return;
            }
        }
        if (r) {
            _read(reinterpret_cast<T *>(reinterpret_cast<char *>(buff_rcv) + n_reads * _elem_size),
                  r);
        }
    }

    inline void read(T *buf_rcv) {
        START_LOG(capio_tid(), "call(buff_rcv=0x%08x)", buf_rcv);
        this->read(buf_rcv, _elem_size);
    }

    inline T *reserve() {
        START_LOG(capio_tid(), "call()");

        _sem_num_empty.lock();

        std::lock_guard<Mutex> lg(_mutex);
        T *segment  = reinterpret_cast<char *>(_shm) + *_last_elem;
        *_last_elem = (*_last_elem + _elem_size) % _buff_size;

        _sem_num_elems.unlock();

        return segment;
    }

    inline void write(const T *data, long int num_bytes) {
        START_LOG(capio_tid(), "call(data=0x%08x, num_bytes=%ld)", data, num_bytes);

        off64_t n_writes = num_bytes / _elem_size;
        size_t r         = num_bytes % _elem_size;

        for (int i = 0; i < n_writes; i++) {
            _write(
                reinterpret_cast<const T *>(reinterpret_cast<const char *>(data) + i * _elem_size),
                _elem_size);
        }
        if (r) {
            _write(reinterpret_cast<const T *>(reinterpret_cast<const char *>(data) +
                                               n_writes * _elem_size),
                   r);
        }
    }

    inline void write(const T *data) {
        START_LOG(capio_tid(), "call()");
        this->write(data, _elem_size);
    }
};

// Circular Buffer queue for requests
template <class T> using CircularBuffer = Queue<T, NamedSemaphore>;

// Single Producer Single Consumer queue
using SPSCQueue = Queue<char, NoLock>;
#endif // CAPIO_QUEUE_HPP

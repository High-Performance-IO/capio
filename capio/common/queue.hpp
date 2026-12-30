/**
 * @file queue.hpp
 * @brief Shared-memory ring buffer (`Queue`) and its multi-producer (`CircularBuffer`) and
 * single-producer/single-consumer (`SPSCQueue`) aliases used for client-server IPC.
 */
#ifndef CAPIO_QUEUE_HPP
#define CAPIO_QUEUE_HPP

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

/**
 * @brief Fixed-slot circular queue backed by POSIX shared memory and named semaphores.
 *
 * A `Queue` maps three shared-memory objects (data buffer, head byte offset, and tail byte offset)
 * and uses two counting `NamedSemaphore` instances (`_sem_num_elems`, `_sem_num_empty`) plus a
 * template-parameter lock @p Mutex to coordinate producers and consumers across processes.
 *
 * - Use `CircularBuffer<T>` (`Mutex = NamedSemaphore`) for multi-producer request channels.
 * - Use `SPSCQueue` (`T = char`, `Mutex = NoLock`) for per-thread data streaming channels.
 *
 * @tparam T Element type stored in each slot (typically `char` for raw byte frames).
 * @tparam Mutex Lock type protecting head/tail index updates (`NamedSemaphore` or `NoLock`).
 */
template <class T, class Mutex> class Queue {
  private:
    void *_shm;                                ///< Mapped shared-memory ring buffer payload.
    const long int _max_num_elems, _elem_size; ///< Slot capacity and slot size in bytes.
    long int _buff_size; ///< Total buffer size (`_max_num_elems * _elem_size`).
    long int *_first_elem = nullptr, *_last_elem = nullptr; ///< Mapped head and tail byte offsets.
    const std::string _shm_name, _first_elem_name, _last_elem_name; ///< Shared-memory object names.
    const bool _unlink_on_destroy; ///< Whether this object may unlink its shared memory names.
    const long _owner_tid;         ///< Thread that created this object; fork children skip unlink.
    Mutex _mutex; ///< Protects ring-index updates when multiple writers share a queue.
    /// @brief Occupied-slot and free-slot counting semaphores.
    NamedSemaphore _sem_num_elems, _sem_num_empty;

    /**
     * @brief Pop one slot from the queue and copy @p num_bytes into @p buff_recv.
     * @param buff_recv Destination buffer receiving the popped bytes.
     * @param num_bytes Number of bytes to copy (at most `_elem_size`).
     */
    inline void _read(T *buff_recv, int num_bytes) {
        _sem_num_elems.lock();

        std::lock_guard<Mutex> lg(_mutex);
        memcpy(reinterpret_cast<char *>(buff_recv), reinterpret_cast<char *>(_shm) + *_first_elem,
               num_bytes);
        *_first_elem = (*_first_elem + _elem_size) % _buff_size;

        _sem_num_empty.unlock();
    }

    /**
     * @brief Push one slot into the queue by copying @p num_bytes from @p data.
     * @param data Source buffer containing bytes to enqueue.
     * @param num_bytes Number of bytes to copy (at most `_elem_size`).
     */
    inline void _write(const T *data, int num_bytes) {
        _sem_num_empty.lock();

        std::lock_guard<Mutex> lg(_mutex);
        memcpy(reinterpret_cast<char *>(_shm) + *_last_elem, reinterpret_cast<const char *>(data),
               num_bytes);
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
          _unlink_on_destroy(unlink_on_destroy), _owner_tid(capio_syscall(SYS_gettid)),
          _mutex(workflow_name + SHM_MUTEX_PREFIX + shm_name, 1, unlink_on_destroy),
          _sem_num_elems(workflow_name + SHM_SEM_ELEMS + shm_name, 0, unlink_on_destroy),
          _sem_num_empty(workflow_name + SHM_SEM_EMPTY + shm_name, max_num_elems,
                         unlink_on_destroy) {
        START_LOG(capio_syscall(SYS_gettid),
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

    /**
     * @brief Unmap the ring buffer and index segments, unlinking IPC names when owned.
     */
    ~Queue() {
        START_LOG(capio_syscall(SYS_gettid),
                  "call(_shm_name=%s, _first_elem_name=%s, _last_elem_name=%s)", _shm_name.c_str(),
                  _first_elem_name.c_str(), _last_elem_name.c_str());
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
        if (_unlink_on_destroy && capio_syscall(SYS_gettid) == _owner_tid) {
            SHM_DESTROY_CHECK(_shm_name.c_str());
            SHM_DESTROY_CHECK(_first_elem_name.c_str());
            SHM_DESTROY_CHECK(_last_elem_name.c_str());
        }
    }

    /**
     * @brief Wait for an occupied slot and return a direct pointer to it in shared memory.
     *
     * Advances the head index and signals a free slot immediately; intended for single-consumer
     * zero-copy reads where the caller finishes consuming before wrap-around.
     *
     * @return Pointer to the fetched slot inside `_shm`.
     */
    inline T *fetch() {
        START_LOG(capio_syscall(SYS_gettid), "call()");

        _sem_num_elems.lock();

        std::lock_guard<Mutex> lg(_mutex);
        T *segment   = reinterpret_cast<char *>(_shm) + *_first_elem;
        *_first_elem = (*_first_elem + _elem_size) % _buff_size;

        _sem_num_empty.unlock();

        return segment;
    }

    /**
     * @brief Return the full workflow-prefixed shared-memory name of the ring buffer.
     * @return Shared-memory name string.
     */
    inline auto get_name() { return this->_shm_name; }

    /**
     * @brief Read @p num_bytes from the queue across one or more slots into @p buff_rcv.
     *
     * Blocks until all required slots are available.
     *
     * @param buff_rcv Destination buffer receiving the data.
     * @param num_bytes Total number of bytes to read.
     */
    inline void read(T *buff_rcv, long int num_bytes) {
        START_LOG(capio_syscall(SYS_gettid), "call(buff_rcv=0x%08x, num_bytes=%ld)", buff_rcv,
                  num_bytes);

        off64_t n_reads = num_bytes / _elem_size;
        size_t r        = num_bytes % _elem_size;

        for (int i = 0; i < n_reads; i++) {
            _read(reinterpret_cast<T *>(reinterpret_cast<char *>(buff_rcv) + i * _elem_size),
                  _elem_size);
        }
        if (r) {
            _read(reinterpret_cast<T *>(reinterpret_cast<char *>(buff_rcv) + n_reads * _elem_size),
                  r);
        }
    }

    /**
     * @brief Read a single full slot (`_elem_size` bytes) into @p buf_rcv.
     * @param buf_rcv Destination buffer of at least `_elem_size` bytes.
     */
    inline void read(T *buf_rcv) {
        START_LOG(capio_syscall(SYS_gettid), "call(buff_rcv=0x%08x)", buf_rcv);
        this->read(buf_rcv, _elem_size);
    }

    /**
     * @brief Wait for a free slot and return a direct pointer to it in shared memory.
     *
     * Advances the tail index and signals an occupied slot immediately.
     *
     * @return Pointer to the reserved slot inside `_shm`.
     */
    inline T *reserve() {
        START_LOG(capio_syscall(SYS_gettid), "call()");

        _sem_num_empty.lock();

        std::lock_guard<Mutex> lg(_mutex);
        T *segment  = reinterpret_cast<char *>(_shm) + *_last_elem;
        *_last_elem = (*_last_elem + _elem_size) % _buff_size;

        _sem_num_elems.unlock();

        return segment;
    }

    /**
     * @brief Write @p num_bytes from @p data into the queue across one or more slots.
     *
     * Blocks whenever the ring buffer is full until slots become available.
     *
     * @param data Source buffer containing bytes to send.
     * @param num_bytes Total number of bytes to write.
     */
    inline void write(const T *data, long int num_bytes) {
        START_LOG(capio_syscall(SYS_gettid), "call(data=0x%08x, num_bytes=%ld)", data, num_bytes);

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

    /**
     * @brief Write a single full slot (`_elem_size` bytes) from @p data.
     * @param data Source buffer of at least `_elem_size` bytes.
     */
    inline void write(const T *data) {
        START_LOG(capio_syscall(SYS_gettid), "call()");
        this->write(data, _elem_size);
    }
};

/// @brief Multi-producer circular buffer synchronized with a `NamedSemaphore`.
template <class T> using CircularBuffer = Queue<T, NamedSemaphore>;

/// @brief Lock-free single-producer, single-consumer byte-stream queue.
using SPSCQueue = Queue<char, NoLock>;
#endif // CAPIO_QUEUE_HPP

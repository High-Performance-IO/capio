#ifndef CAPIO_POSIX_UTILS_URING_KERNEL_HPP
#define CAPIO_POSIX_UTILS_URING_KERNEL_HPP

#if defined(SYS_io_uring_setup)

#include <mutex>

#include "utils/uring.hpp"

/*
 * The hidden kernel ring of a CAPIO ring at run time: the SQEs that are not for CAPIO go in, their
 * CQEs go out to the CQ of the application, and every wait of the CAPIO ring is a wait in it.
 */

/// @brief The user_data of the NOPs with which CAPIO wakes the waiters: their CQEs never reach the
/// application
constexpr uint64_t CAPIO_URING_WAKE_USER_DATA = 0xCA910C0FFEE00002ULL;

/// @brief Set IORING_SQ_CQ_OVERFLOW while the kernel ring has work in flight: liburing then calls
/// io_uring_enter when its CQ looks empty, and io_uring_enter collects the CQEs of the kernel.
inline void uring_update_enter_hint(CapioRing &ring) {
    const KernelRing &k = ring.kernel;
    if (k.inflight > 0 || !ring.overflow.empty() ||
        *k.cq_head != __atomic_load_n(k.cq_tail, __ATOMIC_ACQUIRE)) {
        __atomic_fetch_or(ring.sq_flags, IORING_SQ_CQ_OVERFLOW, __ATOMIC_RELEASE);
    } else {
        __atomic_fetch_and(ring.sq_flags, ~IORING_SQ_CQ_OVERFLOW, __ATOMIC_RELEASE);
    }
}

/// @brief Move the CQEs that wait in the overflow list, then the ones of the kernel ring, to the CQ
/// of @p ring
inline void uring_collect(CapioRing &ring) {
    while (!ring.overflow.empty() && uring_cq_has_space(ring)) {
        const io_uring_cqe cqe = ring.overflow.front();
        ring.overflow.pop_front();
        uring_write_cqe(ring, cqe.user_data, cqe.res, cqe.flags);
    }
    KernelRing &k       = ring.kernel;
    uint32_t head       = *k.cq_head;
    const uint32_t tail = __atomic_load_n(k.cq_tail, __ATOMIC_ACQUIRE);
    while (head != tail) {
        const io_uring_cqe &cqe = k.cqes[head & *k.cq_mask];
        if (cqe.user_data != CAPIO_URING_WAKE_USER_DATA) {
            uring_post_cqe(ring, cqe.user_data, cqe.res, cqe.flags);
        }
        if (!(cqe.flags & IORING_CQE_F_MORE) && k.inflight > 0) {
            --k.inflight;
        }
        ++head;
    }
    __atomic_store_n(k.cq_head, head, __ATOMIC_RELEASE);
    uring_update_enter_hint(ring);
}

/// @brief Complete with @p err the SQEs that wait in the SQ of the kernel ring, and drop them. The
/// CQEs of the wake-up NOPs never reach the application.
inline void uring_kernel_fail_pending(CapioRing &ring, const int32_t err) {
    KernelRing &k       = ring.kernel;
    const uint32_t head = __atomic_load_n(k.sq_head, __ATOMIC_ACQUIRE);
    for (uint32_t h = head; h != *k.sq_tail; ++h) {
        const io_uring_sqe &sqe = k.sqes[k.sq_array[h & *k.sq_mask]];
        if (!(sqe.flags & IOSQE_CQE_SKIP_SUCCESS) && k.inflight > 0) {
            --k.inflight;
        }
        if (sqe.user_data != CAPIO_URING_WAKE_USER_DATA) {
            uring_post_cqe(ring, sqe.user_data, err);
        }
    }
    __atomic_store_n(k.sq_tail, head, __ATOMIC_RELEASE);
    k.pending = 0;
}

/// @brief Submit the SQEs queued in the kernel ring. The ones the kernel refuses complete with its
/// error, and so do the ones it still has not taken after many tries: none is left in the SQ.
inline void uring_kernel_flush(CapioRing &ring) {
    KernelRing &k = ring.kernel;
    int32_t err   = -EAGAIN;
    for (int tries = 0; k.pending > 0 && tries < 1000; ++tries) {
        const long r = syscall_no_intercept(SYS_io_uring_enter, k.fd, k.pending, 0, 0, nullptr, 0);
        if (r > 0) {
            k.pending -= static_cast<uint32_t>(r);
        } else if (r == -EINTR) {
            continue;
        } else if (r == -EAGAIN || r == -EBUSY) {
            uring_collect(ring);
            syscall_no_intercept(SYS_io_uring_enter, k.fd, 0, 1, IORING_ENTER_GETEVENTS, nullptr,
                                 0);
        } else {
            err = r == 0 ? -EAGAIN : static_cast<int32_t>(r);
            break;
        }
    }
    if (k.pending > 0) {
        uring_kernel_fail_pending(ring, err);
    }
}

/// @brief Queue @p sqe in the kernel ring. An SQE with IOSQE_CQE_SKIP_SUCCESS may post no CQE, so
/// it does not count as in flight.
inline void uring_kernel_queue(CapioRing &ring, const io_uring_sqe &sqe) {
    KernelRing &k = ring.kernel;
    if (*k.sq_tail - __atomic_load_n(k.sq_head, __ATOMIC_ACQUIRE) == k.sq_entries) {
        uring_kernel_flush(ring);
    }
    const uint32_t tail = *k.sq_tail;
    const uint32_t slot = tail & *k.sq_mask;
    k.sqes[slot]        = sqe;
    k.sq_array[slot]    = slot;
    __atomic_store_n(k.sq_tail, tail + 1, __ATOMIC_RELEASE);
    ++k.pending;
    if (!(sqe.flags & IOSQE_CQE_SKIP_SUCCESS)) {
        ++k.inflight;
    }
}

/// @brief Wake the threads waiting in the kernel ring of @p ring, with a NOP: every wait is there,
/// and a thread that posts CQEs of CAPIO ends them so.
inline void uring_wake_waiters(CapioRing &ring) {
    if (ring.waiters > 0) {
        io_uring_sqe nop{};
        nop.opcode    = IORING_OP_NOP;
        nop.user_data = CAPIO_URING_WAKE_USER_DATA;
        uring_kernel_queue(ring, nop);
        uring_kernel_flush(ring);
    }
}

/// @brief The wait of an io_uring_enter: IORING_ENTER_EXT_ARG and its argument
struct UringWaitArg {
    unsigned flags  = 0;
    const void *arg = nullptr;
    size_t size     = 0;
};

/// @brief Wait in the kernel ring of @p ring for a CQE, without @p lock. @return what the kernel
/// returns
inline long uring_kernel_wait(CapioRing &ring, std::unique_lock<std::mutex> &lock,
                              const UringWaitArg &wait = {}) {
    ++ring.waiters;
    lock.unlock();
    const long r = syscall_no_intercept(SYS_io_uring_enter, ring.kernel.fd, 0, 1,
                                        IORING_ENTER_GETEVENTS | wait.flags, wait.arg, wait.size);
    lock.lock();
    --ring.waiters;
    return r;
}

/// @brief IOSQE_IO_DRAIN: wait for the SQEs in flight in the kernel ring. The SQEs of CAPIO are
/// already complete.
inline void uring_drain(CapioRing &ring, std::unique_lock<std::mutex> &lock) {
    uring_kernel_flush(ring);
    for (uring_collect(ring); ring.kernel.inflight > 0; uring_collect(ring)) {
        uring_kernel_wait(ring, lock);
    }
}

/// @brief Wait until the CQ of @p ring has @p min_complete CQEs, or is full. @return 0, or -EINTR
/// or -ETIME if the wait ended before
inline long uring_wait(CapioRing &ring, unsigned min_complete, const UringWaitArg &wait,
                       std::unique_lock<std::mutex> &lock) {
    KernelRing &k = ring.kernel;
    if (k.inflight > 0) {
        syscall_no_intercept(SYS_io_uring_enter, k.fd, 0, 0, IORING_ENTER_GETEVENTS, nullptr, 0);
    }
    uring_collect(ring);
    while (uring_cq_ready(ring) < min_complete && uring_cq_has_space(ring)) {
        const long r = uring_kernel_wait(ring, lock, wait);
        uring_collect(ring);
        if ((r == -EINTR || r == -ETIME) && uring_cq_ready(ring) < min_complete) {
            return r;
        }
    }
    return 0;
}

#endif // SYS_io_uring_setup
#endif // CAPIO_POSIX_UTILS_URING_KERNEL_HPP

#include "utils/capio_ring.hpp"

#ifdef CAPIO_HAS_IO_URING
#include <algorithm>
#include <cerrno>

#include <sys/mman.h>
#include <sys/syscall.h>

#include "calf/SyscallLogger.h"
#include "common/syscall.hpp"
#include "utils/thread_context.hpp"

CapioRing::~CapioRing() {
    unmap();
    kernel.destroy();
}

size_t CapioRing::alignUp(const size_t n, const size_t alignment) {
    return (n + alignment - 1) & ~(alignment - 1);
}

void CapioRing::unmap() {
    if (sqRing != nullptr) {
        syscall_no_intercept(SYS_munmap, sqRing, sqRingSize);
        sqRing = nullptr;
    }
    if (cqRing != nullptr) {
        syscall_no_intercept(SYS_munmap, cqRing, cqRingSize);
        cqRing = nullptr;
    }
    if (sqes != nullptr) {
        syscall_no_intercept(SYS_munmap, sqes, sqesSize);
        sqes = nullptr;
    }
}

bool CapioRing::layout(io_uring_params *params, const int memfd) {
    START_LOG(ThreadContext::currentTid(), "call(sq_entries=%u, cq_entries=%u, memfd=%d)",
              sqEntries, cqEntries, memfd);

    io_sqring_offsets &sq = params->sq_off;
    io_cqring_offsets &cq = params->cq_off;
    sq                    = {};
    cq                    = {};
    uint32_t off          = 0;
    auto next             = [&off](const size_t bytes) {
        const uint32_t at = off;
        off += static_cast<uint32_t>(bytes);
        return at;
    };

    // Offsets are relative to the start of their own region.
    sq.head         = next(sizeof(uint32_t));
    sq.tail         = next(sizeof(uint32_t));
    sq.ring_mask    = next(sizeof(uint32_t));
    sq.ring_entries = next(sizeof(uint32_t));
    sq.flags        = next(sizeof(uint32_t));
    sq.dropped      = next(sizeof(uint32_t));
    sq.array        = next(sizeof(uint32_t) * sqEntries);
    sqRingSize      = alignUp(off, 4096);

    off             = 0;
    cq.head         = next(sizeof(uint32_t));
    cq.tail         = next(sizeof(uint32_t));
    cq.ring_mask    = next(sizeof(uint32_t));
    cq.ring_entries = next(sizeof(uint32_t));
    cq.overflow     = next(sizeof(uint32_t));
    cq.flags        = next(sizeof(uint32_t));
    off             = static_cast<uint32_t>(alignUp(off, alignof(io_uring_cqe)));
    cq.cqes         = next(sizeof(io_uring_cqe) * cqEntries);
    cqRingSize      = alignUp(off, 4096);

    sqesSize = alignUp(sizeof(io_uring_sqe) * sqEntries, 4096);

    // Raw syscalls: CAPIO's own memory must not go through its hooks.
    if (syscall_no_intercept(SYS_ftruncate, memfd, IORING_OFF_SQES + sqesSize) < 0) {
        LOG("ftruncate of ring memfd failed");
        return false;
    }
    auto map = [memfd](const size_t size, const unsigned long long offset) {
        const long memory = syscall_no_intercept(SYS_mmap, nullptr, size, PROT_READ | PROT_WRITE,
                                                 MAP_SHARED, memfd, offset);
        return memory < 0 ? nullptr : reinterpret_cast<void *>(memory);
    };
    sqRing = map(sqRingSize, IORING_OFF_SQ_RING);
    cqRing = map(cqRingSize, IORING_OFF_CQ_RING);
    sqes   = static_cast<io_uring_sqe *>(map(sqesSize, IORING_OFF_SQES));
    if (sqRing == nullptr || cqRing == nullptr || sqes == nullptr) {
        LOG("mmap of ring memfd failed");
        unmap();
        return false;
    }

    auto sqField = [this](const uint32_t offset) {
        return reinterpret_cast<uint32_t *>(static_cast<char *>(sqRing) + offset);
    };
    auto cqField = [this](const uint32_t offset) {
        return reinterpret_cast<uint32_t *>(static_cast<char *>(cqRing) + offset);
    };
    sqHead        = sqField(sq.head);
    sqTail        = sqField(sq.tail);
    sqMask        = sqField(sq.ring_mask);
    sqDropped     = sqField(sq.dropped);
    sqFlags       = sqField(sq.flags);
    sqArray       = sqField(sq.array);
    cqHead        = cqField(cq.head);
    cqTail        = cqField(cq.tail);
    cqMask        = cqField(cq.ring_mask);
    cqRingEntries = cqField(cq.ring_entries);
    cqOverflow    = cqField(cq.overflow);
    cqes          = reinterpret_cast<io_uring_cqe *>(static_cast<char *>(cqRing) + cq.cqes);

    *sqMask                   = sqEntries - 1;
    *sqField(sq.ring_entries) = sqEntries;
    *cqMask                   = cqEntries - 1;
    *cqRingEntries            = cqEntries;

    LOG("layout: sq_ring_size=%zu cq_ring_size=%zu sqes_size=%zu", sqRingSize, cqRingSize,
        sqesSize);
    return true;
}

long CapioRing::setupKernel(const unsigned entries, const io_uring_params &app) {
    START_LOG(ThreadContext::currentTid(), "call(entries=%u, flags=0x%x)", entries, app.flags);
    io_uring_params params{};
    params.flags      = app.flags & (IORING_SETUP_CQSIZE | IORING_SETUP_CLAMP);
    params.cq_entries = app.cq_entries;
    const long fd     = syscall_no_intercept(SYS_io_uring_setup, entries, &params);
    if (fd < 0) {
        LOG("kernel io_uring_setup failed: %ld", fd);
        return fd;
    }
    sqEntries      = params.sq_entries;
    cqEntries      = params.cq_entries;
    const long res = kernel.map(static_cast<int>(fd), params);
    if (res < 0) {
        LOG("mmap of the kernel ring failed");
    }
    return res;
}

uint32_t CapioRing::cqReady() const {
    const uint32_t head = __atomic_load_n(cqHead, __ATOMIC_ACQUIRE);
    const uint32_t tail = __atomic_load_n(cqTail, __ATOMIC_ACQUIRE);
    return tail - head;
}

bool CapioRing::cqHasSpace() const { return cqReady() < *cqRingEntries; }

void CapioRing::writeCqe(const uint64_t userData, const int32_t res, const uint32_t flags) {
    const uint32_t tail = *cqTail;
    io_uring_cqe &cqe   = cqes[tail & *cqMask];
    cqe.user_data       = userData;
    cqe.res             = res;
    cqe.flags           = flags;
    // Release so the app sees the CQE fields before the advanced tail.
    __atomic_store_n(cqTail, tail + 1, __ATOMIC_RELEASE);
}

void CapioRing::postCqe(const uint64_t userData, const int32_t res, const uint32_t flags) {
    if (!cqHasSpace()) {
        ++*cqOverflow;
        return;
    }
    writeCqe(userData, res, flags);
}

const io_uring_sqe *CapioRing::sqeAt(const uint32_t pos) const {
    const uint32_t slot  = pos & *sqMask;
    const uint32_t index = noSqArray ? slot : sqArray[slot];
    return index < sqEntries ? &sqes[index] : nullptr;
}

void CapioRing::signalEventfd() const {
    if (eventfd >= 0 && !eventfdAsync) {
        const uint64_t one = 1;
        syscall_no_intercept(SYS_write, eventfd, &one, sizeof(one));
    }
}

void CapioRing::updateEnterHint() {
    if (kernel.inflight > 0 || *kernel.cqHead != __atomic_load_n(kernel.cqTail, __ATOMIC_ACQUIRE)) {
        __atomic_fetch_or(sqFlags, IORING_SQ_CQ_OVERFLOW, __ATOMIC_RELEASE);
    } else {
        __atomic_fetch_and(sqFlags, ~IORING_SQ_CQ_OVERFLOW, __ATOMIC_RELEASE);
    }
}

void CapioRing::collect() {
    uint32_t head       = *kernel.cqHead;
    const uint32_t tail = __atomic_load_n(kernel.cqTail, __ATOMIC_ACQUIRE);
    while (head != tail) {
        const io_uring_cqe &cqe = kernel.cqes[head & *kernel.cqMask];
        const bool wake         = cqe.user_data == wakeUserData;
        if (!wake && !cqHasSpace()) {
            break;
        }
        if (!wake) {
            writeCqe(cqe.user_data, cqe.res, cqe.flags);
        }
        if (!(cqe.flags & IORING_CQE_F_MORE) && kernel.inflight > 0) {
            --kernel.inflight;
        }
        ++head;
    }
    __atomic_store_n(kernel.cqHead, head, __ATOMIC_RELEASE);
    updateEnterHint();
}

void CapioRing::kernelFailPending(const int32_t err) {
    const uint32_t head = __atomic_load_n(kernel.sqHead, __ATOMIC_ACQUIRE);
    for (uint32_t h = head; h != *kernel.sqTail; ++h) {
        const io_uring_sqe &sqe = kernel.sqes[kernel.sqArray[h & *kernel.sqMask]];
        if (!(sqe.flags & IOSQE_CQE_SKIP_SUCCESS) && kernel.inflight > 0) {
            --kernel.inflight;
        }
        if (sqe.user_data != wakeUserData) {
            postCqe(sqe.user_data, err);
        }
    }
    __atomic_store_n(kernel.sqTail, head, __ATOMIC_RELEASE);
    kernel.pending = 0;
}

void CapioRing::kernelFlush() {
    int32_t err = -EAGAIN;
    for (int tries = 0; kernel.pending > 0 && tries < 1000; ++tries) {
        const long r =
            syscall_no_intercept(SYS_io_uring_enter, kernel.fd, kernel.pending, 0, 0, nullptr, 0);
        if (r > 0) {
            kernel.pending -= static_cast<uint32_t>(r);
        } else if (r == -EINTR) {
            continue;
        } else if (r == -EAGAIN || r == -EBUSY) {
            collect();
            syscall_no_intercept(SYS_io_uring_enter, kernel.fd, 0, 1, IORING_ENTER_GETEVENTS,
                                 nullptr, 0);
        } else {
            err = r == 0 ? -EAGAIN : static_cast<int32_t>(r);
            break;
        }
    }
    if (kernel.pending > 0) {
        kernelFailPending(err);
    }
}

void CapioRing::kernelQueue(const io_uring_sqe &sqe) {
    if (*kernel.sqTail - __atomic_load_n(kernel.sqHead, __ATOMIC_ACQUIRE) == kernel.sqEntries) {
        kernelFlush();
    }
    const uint32_t tail  = *kernel.sqTail;
    const uint32_t slot  = tail & *kernel.sqMask;
    kernel.sqes[slot]    = sqe;
    kernel.sqArray[slot] = slot;
    __atomic_store_n(kernel.sqTail, tail + 1, __ATOMIC_RELEASE);
    ++kernel.pending;
    if (!(sqe.flags & IOSQE_CQE_SKIP_SUCCESS)) {
        ++kernel.inflight;
    }
}

void CapioRing::wakeWaiters() {
    if (waiters > 0) {
        io_uring_sqe nop{};
        nop.opcode    = IORING_OP_NOP;
        nop.user_data = wakeUserData;
        kernelQueue(nop);
        kernelFlush();
    }
}

long CapioRing::kernelWait(std::unique_lock<std::mutex> &ringLock, const UringWaitArg &waitArg) {
    ++waiters;
    ringLock.unlock();
    const long r =
        syscall_no_intercept(SYS_io_uring_enter, kernel.fd, 0, 1,
                             IORING_ENTER_GETEVENTS | waitArg.flags, waitArg.arg, waitArg.size);
    ringLock.lock();
    --waiters;
    return r;
}

long CapioRing::wait(const unsigned minComplete, const UringWaitArg &waitArg,
                     std::unique_lock<std::mutex> &ringLock) {
    if (kernel.inflight > 0) {
        syscall_no_intercept(SYS_io_uring_enter, kernel.fd, 0, 0, IORING_ENTER_GETEVENTS, nullptr,
                             0);
    }
    collect();
    while (cqReady() < minComplete && cqHasSpace()) {
        const long r = kernelWait(ringLock, waitArg);
        collect();
        if ((r == -EINTR || r == -ETIME) && cqReady() < minComplete) {
            return r;
        }
    }
    return 0;
}

#endif // CAPIO_HAS_IO_URING

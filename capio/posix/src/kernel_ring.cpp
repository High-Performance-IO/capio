#include "utils/kernel_ring.hpp"

#ifdef CAPIO_HAS_IO_URING
#include <algorithm>
#include <cerrno>

#include <sys/mman.h>
#include <sys/syscall.h>

#include "common/syscall.hpp"

long KernelRing::map(const int ringFd, const io_uring_params &params) {
    fd                = ringFd;
    features          = params.features;
    sqEntries         = params.sq_entries;
    sqSize            = params.sq_off.array + params.sq_entries * sizeof(uint32_t);
    cqSize            = params.cq_off.cqes + params.cq_entries * sizeof(io_uring_cqe);
    sqesSize          = params.sq_entries * sizeof(io_uring_sqe);
    const bool single = params.features & IORING_FEAT_SINGLE_MMAP;
    if (single) {
        sqSize = cqSize = std::max(sqSize, cqSize);
    }
    auto mapRegion = [this](const size_t size, const unsigned long long offset) {
        const long memory = syscall_no_intercept(SYS_mmap, nullptr, size, PROT_READ | PROT_WRITE,
                                                 MAP_SHARED | MAP_POPULATE, fd, offset);
        return memory < 0 ? nullptr : reinterpret_cast<void *>(memory);
    };
    sqRing = mapRegion(sqSize, IORING_OFF_SQ_RING);
    cqRing = single ? sqRing : mapRegion(cqSize, IORING_OFF_CQ_RING);
    sqes   = static_cast<io_uring_sqe *>(mapRegion(sqesSize, IORING_OFF_SQES));
    if (sqRing == nullptr || cqRing == nullptr || sqes == nullptr) {
        return -ENOMEM;
    }
    auto *sq = static_cast<char *>(sqRing);
    auto *cq = static_cast<char *>(cqRing);
    sqHead   = reinterpret_cast<uint32_t *>(sq + params.sq_off.head);
    sqTail   = reinterpret_cast<uint32_t *>(sq + params.sq_off.tail);
    sqMask   = reinterpret_cast<uint32_t *>(sq + params.sq_off.ring_mask);
    sqArray  = reinterpret_cast<uint32_t *>(sq + params.sq_off.array);
    cqHead   = reinterpret_cast<uint32_t *>(cq + params.cq_off.head);
    cqTail   = reinterpret_cast<uint32_t *>(cq + params.cq_off.tail);
    cqMask   = reinterpret_cast<uint32_t *>(cq + params.cq_off.ring_mask);
    cqes     = reinterpret_cast<io_uring_cqe *>(cq + params.cq_off.cqes);
    return 0;
}

void KernelRing::destroy() {
    if (cqRing != nullptr && cqRing != sqRing) {
        syscall_no_intercept(SYS_munmap, cqRing, cqSize);
    }
    if (sqRing != nullptr) {
        syscall_no_intercept(SYS_munmap, sqRing, sqSize);
    }
    if (sqes != nullptr) {
        syscall_no_intercept(SYS_munmap, sqes, sqesSize);
    }
    if (fd >= 0 && ownsFd) {
        syscall_no_intercept(SYS_close, fd);
    }
    *this = KernelRing{};
}

#endif // CAPIO_HAS_IO_URING

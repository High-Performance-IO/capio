/**
 * @file capio_ring.cpp
 * @brief Implementation of CapioRing for tracking and inspecting io_uring submission queues.
 */

#include "utils/capio_ring.hpp"

#ifdef CAPIO_HAS_IO_URING
#include <algorithm>
#include <new>

#include <fcntl.h>
#include <sys/mman.h>

#include "common/syscall.hpp"
#include "utils/kernel.hpp"

// IORING_SETUP_NO_SQARRAY is not in older kernel headers
#ifndef IORING_SETUP_NO_SQARRAY
#define IORING_SETUP_NO_SQARRAY (1U << 16)
#endif

CapioRing::Mapping::~Mapping() {
    if (sqRing != nullptr) {
        Kernel::munmap(sqRing, sqSize);
    }
    if (sqes != nullptr) {
        Kernel::munmap(sqes, sqesSize);
    }
}

CapioRing::CapioRing(std::shared_ptr<Mapping> mapping, const int flags, const bool cloexec)
    : DescriptorObject(flags, cloexec), _mapping(std::move(mapping)) {}

std::shared_ptr<CapioRing> CapioRing::create(const int ringFd, const io_uring_params &params,
                                             const bool msgRing) {
    return create(params, msgRing, [ringFd](const size_t size, const unsigned long long offset) {
        const long memory = Kernel::mmap(nullptr, size, PROT_READ | PROT_WRITE,
                                         MAP_SHARED | MAP_POPULATE, ringFd, offset);
        return memory < 0 ? nullptr : reinterpret_cast<void *>(memory);
    });
}

std::shared_ptr<CapioRing> CapioRing::create(const io_uring_params &params, const bool msgRing,
                                             const Mapper &mapper) {
    auto mapping       = std::make_shared<Mapping>();
    mapping->sqSize    = params.sq_off.array + params.sq_entries * sizeof(uint32_t);
    mapping->sqesSize  = params.sq_entries * sizeof(io_uring_sqe);
    mapping->sqEntries = params.sq_entries;
    mapping->noSqArray = (params.flags & IORING_SETUP_NO_SQARRAY) != 0;
    mapping->polled    = (params.flags & IORING_SETUP_IOPOLL) != 0;
    mapping->msgRing   = msgRing;
    if (params.features & IORING_FEAT_SINGLE_MMAP) {
        // The SQ and the CQ are one region, as large as the larger of them
        mapping->sqSize = std::max(mapping->sqSize,
                                   params.cq_off.cqes + params.cq_entries * sizeof(io_uring_cqe));
    }
    mapping->sqRing = mapper(mapping->sqSize, IORING_OFF_SQ_RING);
    mapping->sqes   = static_cast<io_uring_sqe *>(mapper(mapping->sqesSize, IORING_OFF_SQES));
    if (mapping->sqRing == nullptr || mapping->sqes == nullptr) {
        return nullptr; // the destructor of the mapping unmaps what was mapped
    }
    auto *sq         = static_cast<char *>(mapping->sqRing);
    mapping->sqHead  = reinterpret_cast<uint32_t *>(sq + params.sq_off.head);
    mapping->sqTail  = reinterpret_cast<uint32_t *>(sq + params.sq_off.tail);
    mapping->sqMask  = reinterpret_cast<uint32_t *>(sq + params.sq_off.ring_mask);
    mapping->sqArray = reinterpret_cast<uint32_t *>(sq + params.sq_off.array);
    // The kernel makes the descriptor of a ring close-on-exec
    return std::shared_ptr<CapioRing>(new CapioRing(std::move(mapping), O_RDWR, true));
}

std::shared_ptr<DescriptorObject> CapioRing::duplicate() {
    return std::shared_ptr<CapioRing>(new CapioRing(_mapping, flags(), cloexec()));
}

void CapioRing::afterFork() { new (&_mapping->lock) std::mutex(); }

void CapioRing::forEachQueued(const unsigned toSubmit,
                              const std::function<void(io_uring_sqe &)> &visit) const {
    const Mapping &ring   = *_mapping;
    const uint32_t head   = __atomic_load_n(ring.sqHead, __ATOMIC_ACQUIRE);
    const uint32_t queued = __atomic_load_n(ring.sqTail, __ATOMIC_ACQUIRE) - head;
    for (uint32_t i = 0; i < std::min<uint32_t>(toSubmit, queued); ++i) {
        const uint32_t slot  = (head + i) & *ring.sqMask;
        const uint32_t index = ring.noSqArray ? slot : ring.sqArray[slot];
        if (index < ring.sqEntries) { // the kernel skips an index out of the SQ: so does CAPIO
            visit(ring.sqes[index]);
        }
    }
}

#endif // CAPIO_HAS_IO_URING

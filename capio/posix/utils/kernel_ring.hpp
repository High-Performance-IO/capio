#ifndef CAPIO_POSIX_UTILS_KERNEL_RING_HPP
#define CAPIO_POSIX_UTILS_KERNEL_RING_HPP

#include "common/constants.hpp"

#ifdef CAPIO_HAS_IO_URING
#include <cstddef>
#include <cstdint>

#include <linux/io_uring.h>

// The only flag that Debian 12 headers (Linux 6.1) lack, with its value of the kernel ABI
#ifndef IORING_SETUP_NO_SQARRAY
#define IORING_SETUP_NO_SQARRAY (1U << 16)
#endif

/**
 * The hidden kernel ring of a CapioRing: the ring of the kernel that serves every SQE that is not
 * for CAPIO. The class holds the descriptor of the ring and where its SQ, its CQ and its SQEs are
 * mapped; CapioRing queues the SQEs in it and collects its CQEs.
 *
 * A ring that CAPIO only watches (CapioRing::passthrough) is the ring of the application itself:
 * its descriptor is not owned, as the application closes it.
 */
class KernelRing {
  public:
    int fd             = -1;
    bool ownsFd        = true; ///< false for the ring of the application itself
    uint32_t features  = 0;    ///< the IORING_FEAT_* of the kernel
    void *sqRing       = nullptr;
    size_t sqSize      = 0;
    void *cqRing       = nullptr; ///< the same as sqRing with IORING_FEAT_SINGLE_MMAP
    size_t cqSize      = 0;
    io_uring_sqe *sqes = nullptr;
    size_t sqesSize    = 0;
    uint32_t sqEntries = 0;
    uint32_t *sqHead   = nullptr;
    uint32_t *sqTail   = nullptr;
    uint32_t *sqMask   = nullptr;
    uint32_t *sqArray  = nullptr;
    uint32_t *cqHead   = nullptr;
    uint32_t *cqTail   = nullptr;
    uint32_t *cqMask   = nullptr;
    io_uring_cqe *cqes = nullptr;
    uint32_t pending   = 0; ///< SQEs copied into the SQ, not yet submitted
    uint32_t inflight  = 0; ///< SQEs submitted, whose final CQE has not reached the application

    /**
     * Map the ring that io_uring_setup created.
     *
     * @param ringFd the descriptor of the ring, which this object takes (it closes it, if it owns
     * it)
     * @param params what io_uring_setup returned for it
     * @return 0, or -ENOMEM if a region cannot be mapped
     */
    long map(int ringFd, const io_uring_params &params);

    /**
     * Unmap the ring and close its descriptor, if this object owns it. The object is then empty,
     * and it may be mapped again.
     */
    void destroy();
};

#endif // CAPIO_HAS_IO_URING

#endif // CAPIO_POSIX_UTILS_KERNEL_RING_HPP

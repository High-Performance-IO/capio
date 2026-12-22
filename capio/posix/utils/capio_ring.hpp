#ifndef CAPIO_POSIX_UTILS_CAPIO_RING_HPP
#define CAPIO_POSIX_UTILS_CAPIO_RING_HPP

#include "common/constants.hpp"

#ifdef CAPIO_HAS_IO_URING
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>

#include <linux/io_uring.h>

#include "utils/file_descriptor_table.hpp"

/**
 * An io_uring ring of the application, as an object of the FileDescriptorTable. The ring is the
 * kernel's own: CAPIO does not emulate it, it only maps its SQ to look at the SQEs before the
 * kernel takes them (see CapioUring).
 *
 * The descriptors of a ring made by dup are objects of their own, that share the mapping and the
 * lock of the ring: what CAPIO knows of the ring is one, as the ring is.
 */
class CapioRing final : public DescriptorObject {
  private:
    /// What the descriptors of one ring share
    struct Mapping {
        std::mutex lock; ///< held while the SQEs are looked at and submitted
        void *sqRing       = nullptr;
        size_t sqSize      = 0;
        io_uring_sqe *sqes = nullptr;
        size_t sqesSize    = 0;
        uint32_t *sqHead   = nullptr;
        uint32_t *sqTail   = nullptr;
        uint32_t *sqMask   = nullptr;
        uint32_t *sqArray  = nullptr;
        uint32_t sqEntries = 0;
        bool noSqArray = false; ///< the SQEs are in the order of the SQ, with no array of indices
        bool polled    = false; ///< IORING_SETUP_IOPOLL
        bool msgRing   = false; ///< the kernel has IORING_OP_MSG_RING (Linux 5.18)

        Mapping()                           = default;
        Mapping(const Mapping &)            = delete;
        Mapping &operator=(const Mapping &) = delete;

        /// Unmap the SQ and the SQEs: the last descriptor of the ring is gone
        ~Mapping();
    };

    std::shared_ptr<Mapping> _mapping;

    /**
     * @param mapping what the descriptors of the ring share
     * @param flags the status flags of the descriptor
     * @param cloexec whether the descriptor closes on exec
     */
    CapioRing(std::shared_ptr<Mapping> mapping, int flags, bool cloexec);

  public:
    /// Gives the memory of the ring at an offset of its descriptor, or nullptr if it cannot
    using Mapper = std::function<void *(size_t size, unsigned long long offset)>;

    /**
     * Map the SQ of a ring the kernel has just made.
     *
     * @param ringFd the descriptor of the ring
     * @param params what io_uring_setup returned
     * @param msgRing whether the kernel has IORING_OP_MSG_RING
     * @return the ring, or nullptr if its memory cannot be mapped
     */
    static std::shared_ptr<CapioRing> create(int ringFd, const io_uring_params &params,
                                             bool msgRing);

    /**
     * Make a ring over memory that @p mapper gives, which is unmapped with the ring. The ring of
     * the kernel is made by the other create: this one lets a ring be laid out without a kernel.
     *
     * @param params the layout of the ring, as io_uring_setup gives it
     * @param msgRing whether the kernel has IORING_OP_MSG_RING
     * @param mapper where the SQ (IORING_OFF_SQ_RING) and the SQEs (IORING_OFF_SQES) are
     * @return the ring, or nullptr if its memory cannot be mapped
     */
    static std::shared_ptr<CapioRing> create(const io_uring_params &params, bool msgRing,
                                             const Mapper &mapper);

    /// @return a ring for the copy of the descriptor, with the mapping and the lock of this one
    std::shared_ptr<DescriptorObject> duplicate() override;

    /// Make the lock new: in the child of a fork, the thread that held it may be gone
    void afterFork() override;

    /// @return the lock to hold while the SQEs are looked at and submitted
    [[nodiscard]] std::mutex &lock() const { return _mapping->lock; }

    /// @return whether the kernel can deliver the result of an SQE that CAPIO served (Linux 5.18)
    [[nodiscard]] bool msgRing() const { return _mapping->msgRing; }

    /// @return whether the ring is polled (IORING_SETUP_IOPOLL), which cannot receive that result
    [[nodiscard]] bool polled() const { return _mapping->polled; }

    /**
     * Call @p visit for each SQE that an io_uring_enter of @p toSubmit entries would submit, in
     * order, with the SQE as it is in the queue: it may be overwritten. The caller holds lock().
     *
     * @param toSubmit how many SQEs the call submits
     * @param visit what to do with an SQE
     */
    void forEachQueued(unsigned toSubmit, const std::function<void(io_uring_sqe &)> &visit) const;
};

#endif // CAPIO_HAS_IO_URING

#endif // CAPIO_POSIX_UTILS_CAPIO_RING_HPP

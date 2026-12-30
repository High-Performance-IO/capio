/**
 * @file capio_ring.hpp
 * @brief `DescriptorObject` subclass tracking an application `io_uring` instance in
 * `FileDescriptorTable`.
 */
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

#include "utils/descriptor_object.hpp"

/**
 * @brief `FileDescriptorTable` entry representing a kernel `io_uring` ring.
 *
 * CAPIO does not emulate the ring itself; instead it maps the ring's submission queue (SQ) and
 * submission queue entries (SQEs) so `CapioUring` can inspect and rewrite SQEs targeting CAPIO
 * files before the kernel consumes them on `io_uring_enter(2)`.
 *
 * Duplicated descriptors created with `dup` receive distinct `CapioRing` objects that share the
 * same underlying `Mapping` (memory mappings and synchronization lock).
 */
class CapioRing final : public DescriptorObject {
  private:
    /// @brief Shared ring memory mappings, metadata, and lock shared across duplicated ring fds.
    struct Mapping {
        std::mutex lock;              ///< Held while inspecting and submitting SQEs.
        void *sqRing       = nullptr; ///< Mapped `IORING_OFF_SQ_RING` (and CQ if single-mmap).
        size_t sqSize      = 0;       ///< Byte size of the `sqRing` mapping.
        io_uring_sqe *sqes = nullptr; ///< Mapped `IORING_OFF_SQES` submission queue entries.
        size_t sqesSize    = 0;       ///< Byte size of the `sqes` mapping.
        uint32_t *sqHead   = nullptr; ///< Pointer to the SQ head index inside `sqRing`.
        uint32_t *sqTail   = nullptr; ///< Pointer to the SQ tail index inside `sqRing`.
        uint32_t *sqMask   = nullptr; ///< Pointer to the SQ ring wraparound mask inside `sqRing`.
        uint32_t *sqArray  = nullptr; ///< SQ indirection array (unused when `noSqArray` is set).
        uint32_t sqEntries = 0;       ///< Total number of entries in the submission queue.
        bool noSqArray = false; ///< True if `IORING_SETUP_NO_SQARRAY` is set (direct SQE indexing).
        bool polled    = false; ///< True if `IORING_SETUP_IOPOLL` is set on the ring.
        bool msgRing   = false; ///< True if the kernel supports `IORING_OP_MSG_RING` (Linux 5.18+).

        /// @brief Default-construct an unmapped ring state.
        Mapping()                           = default;
        /// @brief Non-copyable because `Mapping` owns kernel `mmap` regions.
        Mapping(const Mapping &)            = delete;
        /// @brief Non-assignable because `Mapping` owns kernel `mmap` regions.
        Mapping &operator=(const Mapping &) = delete;

        /// @brief Unmap `sqRing` and `sqes` once the last `CapioRing` descriptor is destroyed.
        ~Mapping();
    };

    std::shared_ptr<Mapping> _mapping; ///< Shared ring mappings and lock owned by this ring.

    /**
     * @brief Construct a `CapioRing` wrapping an initialized shared `Mapping`.
     *
     * @param mapping Shared state for the underlying `io_uring` instance.
     * @param flags Descriptor status flags and access mode.
     * @param cloexec Whether the descriptor is marked close-on-exec.
     */
    CapioRing(std::shared_ptr<Mapping> mapping, int flags, bool cloexec);

  public:
    /**
     * @brief Callback mapping a ring region (`IORING_OFF_SQ_RING` or `IORING_OFF_SQES`).
     *
     * Returns the mapped address for the given byte size and ring offset, or `nullptr` on failure.
     */
    using Mapper = std::function<void *(size_t size, unsigned long long offset)>;

    /**
     * @brief Map the submission queue of a kernel-created `io_uring` descriptor.
     *
     * Creates a `CapioRing` with flags `O_RDWR` and `cloexec = true`, matching the kernel's
     * `io_uring_setup(2)` descriptor attributes.
     *
     * @param ringFd File descriptor returned by `io_uring_setup(2)`.
     * @param params Ring layout parameters populated by `io_uring_setup(2)`.
     * @param msgRing Whether the running kernel supports `IORING_OP_MSG_RING`.
     * @return Shared `CapioRing` instance, or `nullptr` if mapping either ring region fails.
     */
    static std::shared_ptr<CapioRing> create(int ringFd, const io_uring_params &params,
                                             bool msgRing);

    /**
     * @brief Construct a `CapioRing` over memory supplied by a custom @p mapper.
     *
     * The returned regions are released via `Kernel::munmap()` when the last `CapioRing` copy is
     * destroyed. Used by tests to lay out an `io_uring` without invoking `io_uring_setup(2)`.
     *
     * @param params Ring layout parameters as populated by `io_uring_setup(2)`.
     * @param msgRing Whether `IORING_OP_MSG_RING` completion delivery is supported.
     * @param mapper Callback providing the `IORING_OFF_SQ_RING` and `IORING_OFF_SQES` regions.
     * @return Shared `CapioRing` instance, or `nullptr` if @p mapper fails for either region.
     */
    static std::shared_ptr<CapioRing> create(const io_uring_params &params, bool msgRing,
                                             const Mapper &mapper);

    /**
     * @brief Duplicate this ring descriptor, sharing its `Mapping` and lock.
     *
     * @return New `CapioRing` sharing the same underlying ring mapping.
     */
    std::shared_ptr<DescriptorObject> duplicate() override;

    /**
     * @brief Placement-reconstruct the shared mutex in a forked child process.
     *
     * Ensures the child does not inherit a lock permanently held by a thread that existed only in
     * the parent.
     */
    void afterFork() override;

    /**
     * @brief Return the mutex serializing SQ inspection and submission on this ring.
     *
     * @return Reference to the ring's shared `std::mutex`.
     */
    [[nodiscard]] std::mutex &lock() const { return _mapping->lock; }

    /**
     * @brief Check whether the kernel supports `IORING_OP_MSG_RING` for CQE delivery.
     *
     * @return `true` if CAPIO can inject completions via `IORING_OP_MSG_RING` (Linux 5.18+).
     */
    [[nodiscard]] bool msgRing() const { return _mapping->msgRing; }

    /**
     * @brief Check whether the ring was created with `IORING_SETUP_IOPOLL`.
     *
     * Polled rings cannot receive synthetic completions delivered via `IORING_OP_MSG_RING`.
     *
     * @return `true` if `IORING_SETUP_IOPOLL` is set on the ring, `false` otherwise.
     */
    [[nodiscard]] bool polled() const { return _mapping->polled; }

    /**
     * @brief Visit each pending SQE that an `io_uring_enter(2)` call would submit, in FIFO order.
     *
     * Loads the SQ head and tail with acquire semantics, skips out-of-range SQE indices as the
     * kernel does, and passes mutable references to the mapped SQEs so @p visit may rewrite them
     * in place. The caller must hold `lock()`.
     *
     * @param toSubmit Maximum number of queued SQEs that `io_uring_enter(2)` will submit.
     * @param visit Callback invoked with each queued `io_uring_sqe`.
     */
    void forEachQueued(unsigned toSubmit, const std::function<void(io_uring_sqe &)> &visit) const;
};

#endif // CAPIO_HAS_IO_URING

#endif // CAPIO_POSIX_UTILS_CAPIO_RING_HPP

#ifndef CAPIO_POSIX_UTILS_CAPIO_RING_HPP
#define CAPIO_POSIX_UTILS_CAPIO_RING_HPP

#include "common/constants.hpp"

#ifdef CAPIO_HAS_IO_URING
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <new>

#include <linux/io_uring.h>

#include "utils/descriptor_object.hpp"
#include "utils/kernel_ring.hpp"

/// The wait of an io_uring_enter: IORING_ENTER_EXT_ARG and its argument
struct UringWaitArg {
    unsigned flags  = 0;
    const void *arg = nullptr;
    size_t size     = 0;
};

/**
 * A ring that CAPIO serves in place of the kernel (see CapioUring). Its memory is a memfd, the
 * descriptor of the ring: the application maps it with the mmap of the kernel, at the io_uring
 * offsets of the SQ, the CQ and the SQEs, and CAPIO maps it once, MAP_SHARED (a child of fork
 * shares it). The file is sparse.
 *
 * The SQEs that are not for CAPIO go to a hidden KernelRing, whose CQEs are copied to the CQ of the
 * application. Every wait of the ring is a wait in the kernel ring: a thread that posts CQEs of
 * CAPIO ends the waits with a NOP.
 *
 * lock serializes the io_uring_enter and io_uring_register of the ring. The ring is freed, with
 * its kernel ring, by the last std::shared_ptr to it: the table of descriptors holds one for the
 * descriptor of the ring (see FileDescriptorTable::addObject), and an io_uring_enter another.
 * The members that read or write the queues expect the caller to hold lock.
 */
class CapioRing : public DescriptorObject {
  private:
    /**
     * @param n a size
     * @param alignment a power of two
     * @return @p n rounded up to a multiple of @p alignment
     */
    static size_t alignUp(size_t n, size_t alignment);

  protected:
    /// Set IORING_SQ_CQ_OVERFLOW while the kernel ring has work in flight: liburing then calls
    /// io_uring_enter when its CQ looks empty, and io_uring_enter collects the CQEs of the kernel
    void updateEnterHint();

    /**
     * Complete with @p err the SQEs that wait in the SQ of the kernel ring, and drop them. The
     * CQEs of the wake-up NOPs never reach the application.
     *
     * @param err the negated error
     */
    void kernelFailPending(int32_t err);

    /**
     * Wait in the kernel ring for a CQE, without @p lock.
     *
     * @param ringLock the lock of the ring, released while waiting
     * @param waitArg the extra argument of the wait, if any
     * @return what the kernel returns
     */
    long kernelWait(std::unique_lock<std::mutex> &ringLock, const UringWaitArg &waitArg);

  public:
    /// The user_data of the NOPs with which CAPIO wakes the waiters: their CQEs never reach the
    /// application
    static constexpr uint64_t wakeUserData = 0xCA910C0FFEE00002ULL;

    uint32_t sqEntries = 0;
    uint32_t cqEntries = 0;
    bool noSqArray     = false;
    /// The ring is the kernel ring of the application, which CAPIO only watches: io_uring_enter
    /// waits for the data of the SQEs that read CAPIO files, then goes to the kernel (FS variant)
    bool passthrough   = false;

    void *sqRing       = nullptr;
    size_t sqRingSize  = 0;
    void *cqRing       = nullptr;
    size_t cqRingSize  = 0;
    io_uring_sqe *sqes = nullptr;
    size_t sqesSize    = 0;

    uint32_t *sqHead        = nullptr;
    uint32_t *sqTail        = nullptr;
    uint32_t *sqMask        = nullptr;
    uint32_t *sqDropped     = nullptr;
    uint32_t *sqFlags       = nullptr; ///< has the IORING_SQ_CQ_OVERFLOW hint (see updateEnterHint)
    uint32_t *sqArray       = nullptr;
    uint32_t *cqHead        = nullptr;
    uint32_t *cqTail        = nullptr;
    uint32_t *cqMask        = nullptr;
    uint32_t *cqRingEntries = nullptr;
    uint32_t *cqOverflow    = nullptr; ///< the CQEs dropped for lack of room
    io_uring_cqe *cqes      = nullptr;

    KernelRing kernel;
    int eventfd       = -1;    ///< registered with IORING_REGISTER_EVENTFD, or -1
    bool eventfdAsync = false; ///< registered with IORING_REGISTER_EVENTFD_ASYNC
    uint32_t waiters  = 0;     ///< threads waiting in the kernel ring
    std::mutex lock;

    ~CapioRing() override;

    /// In the child of a fork: the thread that held the lock may be gone
    void afterFork() override { new (&lock) std::mutex(); }

    /**
     * Set up the kernel ring for io_uring_setup(@p entries, @p app). The kernel validates
     * @p entries and the sizes of @p app, and this ring gets the ones it gives (rounded to a power
     * of two, clamped, the CQ twice the SQ if not asked), so it is as large.
     *
     * @param entries the entries of the SQ that the application asks for
     * @param app the parameters of the application: only the sizes of its CQ are used
     * @return 0, or the negated error of the kernel (e.g. if it does not support io_uring)
     */
    long setupKernel(unsigned entries, const io_uring_params &app);

    /**
     * Lay the ring out in @p memfd, its memory, and write its offsets to @p params, as
     * io_uring_setup does.
     *
     * @param params the parameters io_uring_setup returns to the application
     * @param memfd the file that holds the memory: it is sized and mapped
     * @return false if the memfd cannot be sized or mapped
     */
    bool layout(io_uring_params *params, int memfd);

    /// Unmap the SQ, the CQ and the SQEs
    void unmap();

    /// @return the number of CQEs in the CQ that the application has not consumed
    [[nodiscard]] uint32_t cqReady() const;

    /// @return whether the CQ has room for a CQE
    [[nodiscard]] bool cqHasSpace() const;

    /**
     * Write a CQE to the CQ, which has room for it.
     *
     * @param userData the user_data of the CQE
     * @param res its res
     * @param flags its flags
     */
    void writeCqe(uint64_t userData, int32_t res, uint32_t flags);

    /**
     * Post a CQE to the CQ. While the CQ is full the CQE is dropped, and counted in the overflow
     * field of the CQ, as in the kernel without IORING_FEAT_NODROP.
     *
     * @param userData the user_data of the CQE
     * @param res its res
     * @param flags its flags
     */
    void postCqe(uint64_t userData, int32_t res, uint32_t flags = 0);

    /**
     * @param pos a position in the SQ
     * @return the SQE at @p pos, or nullptr if its index is out of the ring
     */
    [[nodiscard]] const io_uring_sqe *sqeAt(uint32_t pos) const;

    /// Signal the eventfd registered on the ring for the CQEs that CAPIO posted: the kernel ring
    /// signals it for its own
    void signalEventfd() const;

    /**
     * Queue @p sqe in the kernel ring. An SQE with IOSQE_CQE_SKIP_SUCCESS may post no CQE, so it
     * does not count as in flight.
     *
     * @param sqe the SQE
     */
    void kernelQueue(const io_uring_sqe &sqe);

    /**
     * Submit the SQEs queued in the kernel ring. The ones the kernel refuses complete with its
     * error, and so do the ones it still has not taken after many tries: none is left in the SQ.
     */
    void kernelFlush();

    /**
     * Move the CQEs of the kernel ring to the CQ, as many as fit: the others wait in the CQ of
     * the kernel ring, which has the size of this one.
     */
    void collect();

    /**
     * Wake the threads waiting in the kernel ring with a NOP, if there are any: a thread that
     * posts CQEs of CAPIO ends the waits so.
     */
    void wakeWaiters();

    /**
     * Wait until the CQ has @p minComplete CQEs, or is full.
     *
     * @param minComplete the CQEs to wait for
     * @param waitArg the extra argument of the wait, if any
     * @param ringLock the lock of the ring, released while waiting
     * @return 0, or -EINTR or -ETIME if the wait ended before
     */
    long wait(unsigned minComplete, const UringWaitArg &waitArg,
              std::unique_lock<std::mutex> &ringLock);
};

#endif // CAPIO_HAS_IO_URING

#endif // CAPIO_POSIX_UTILS_CAPIO_RING_HPP

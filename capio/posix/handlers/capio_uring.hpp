/**
 * @file capio_uring.hpp
 * @brief Handler declarations for io_uring system calls (setup, enter, register).
 */

#ifndef CAPIO_POSIX_HANDLERS_CAPIO_URING_HPP
#define CAPIO_POSIX_HANDLERS_CAPIO_URING_HPP

#include "common/constants.hpp"

#ifdef CAPIO_HAS_IO_URING
#include <cstdint>
#include <memory>

#include <linux/io_uring.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/uio.h>

#include "utils/capio_ring.hpp"
#include "utils/types.hpp"

// Missing from older kernel headers (SQE128: before Linux 5.19; the others: before 6.5)
#ifndef IORING_SETUP_SQE128
#define IORING_SETUP_SQE128 (1U << 10)
#endif
#ifndef IORING_SETUP_NO_MMAP
#define IORING_SETUP_NO_MMAP (1U << 14)
#endif
#ifndef IORING_SETUP_REGISTERED_FD_ONLY
#define IORING_SETUP_REGISTERED_FD_ONLY (1U << 15)
#endif

// The numbers of the system calls are the same on every architecture, but older C libraries lack
// them
#ifndef SYS_io_uring_setup
#define SYS_io_uring_setup 425
#endif
#ifndef SYS_io_uring_enter
#define SYS_io_uring_enter 426
#endif
#ifndef SYS_io_uring_register
#define SYS_io_uring_register 427
#endif

/**
 * @brief Handler for io_uring system calls: io_uring_setup, io_uring_enter, and io_uring_register.
 *
 * Invoked by CapioSyscallAdapter after extracting raw syscall arguments (only compiled when
 * CAPIO_HAS_IO_URING is defined). In the FS variant, CAPIO files are real host files and all
 * io_uring syscalls return CAPIO_TO_KERNEL.
 *
 * In the memory variant, the ring itself belongs to the kernel and handles non-CAPIO SQEs
 * normally. CAPIO tracks the ring in FileDescriptorTable via CapioRing (which maps the submission
 * queue), intercepts SQEs targeting CAPIO files during io_uring_enter before the kernel consumes
 * them, executes supported operations through CapioRead, CapioWrite, CapioSeek, CapioClose, and
 * the write cache, and overwrites each handled SQE with an IORING_OP_MSG_RING message targeting
 * the same ring so the kernel posts the resulting CQE with the original `user_data`.
 *
 * Setup flags and registration opcodes that would let SQEs bypass io_uring_enter or prevent SQ
 * mapping are refused with -EINVAL or -EOPNOTSUPP. Unsupported opcodes, SQE flags (links, drain,
 * skipped CQEs), mixed CAPIO/kernel chains, polled rings, and kernels lacking IORING_OP_MSG_RING
 * throw CapioUnimplementedException.
 */
class CapioUring {
  private:
    /**
     * @brief Bitmask of io_uring_setup flags refused by CAPIO in the memory variant.
     *
     * Refuses IORING_SETUP_SQPOLL (kernel thread consumes SQEs without io_uring_enter),
     * IORING_SETUP_SQE128 (double-sized SQEs), and IORING_SETUP_NO_MMAP /
     * IORING_SETUP_REGISTERED_FD_ONLY (ring memory cannot be mapped from the ring descriptor).
     */
    static constexpr unsigned refusedSetupFlags = IORING_SETUP_SQPOLL | IORING_SETUP_SQE128 |
                                                  IORING_SETUP_NO_MMAP |
                                                  IORING_SETUP_REGISTERED_FD_ONLY;

    /**
     * @brief Flag bit corresponding to Linux 6.3's IORING_REGISTER_USE_REGISTERED_RING.
     *
     * Indicates that the first argument of io_uring_register is a registered-ring index rather
     * than a file descriptor. Defined explicitly because kernel enum values cannot be tested with
     * `#ifdef`.
     */
    static constexpr unsigned registerRegisteredRing = 1U << 31;

    /**
     * @brief io_uring_register opcodes refused on tracked rings with -EOPNOTSUPP.
     *
     * Rejects fixed-file registration (which would expose /dev/null placeholder descriptors to the
     * kernel) and ring-fd registration (which would bypass fd-based io_uring_enter interception).
     */
    static constexpr unsigned refusedRegisterOpcodes[] = {
        IORING_REGISTER_FILES,         IORING_REGISTER_FILES_UPDATE, IORING_REGISTER_FILES2,
        IORING_REGISTER_FILES_UPDATE2, IORING_REGISTER_RING_FDS,     IORING_UNREGISTER_RING_FDS};

  protected:
    /**
     * @brief Look up the CapioRing associated with descriptor @p fd in FileDescriptorTable.
     *
     * @param fd A file descriptor number.
     * @return Shared pointer to the CapioRing, or nullptr if @p fd does not refer to one.
     */
    static std::shared_ptr<CapioRing> findRing(int fd);

    /**
     * @brief Convert a CPResult_t returned by a CAPIO handler into a CQE `res` value.
     *
     * Maps CAPIO_TO_KERNEL (which occurs if another thread closed the descriptor after routing)
     * to -EBADF.
     *
     * @param res The CPResult_t returned by a handler.
     * @return The signed 32-bit CQE result value or negated errno.
     */
    static int32_t result(const CPResult_t &res);

    /**
     * @brief Determine whether @p sqe targets a CAPIO file and must be executed by CAPIO.
     *
     * Returns false for IORING_OP_NOP, fixed files (IOSQE_FIXED_FILE), negative descriptors,
     * operations targeting @p ring itself, direct-descriptor IORING_OP_CLOSE (`file_index != 0`),
     * and non-CAPIO descriptors.
     *
     * @param ring The CapioRing containing @p sqe.
     * @param sqe The submission queue entry to inspect.
     * @return True if CAPIO should execute @p sqe, false if the kernel should run it.
     */
    static bool isForCapio(const CapioRing &ring, const io_uring_sqe &sqe);

    /**
     * @brief Execute a read or write SQE on a CAPIO file via CapioRead::readv() or
     * CapioWrite::writev().
     *
     * When `sqe.off` is `static_cast<uint64_t>(-1)`, transfers at the current descriptor offset.
     * Otherwise saves the descriptor offset, seeks to `sqe.off` via CapioSeek::lseek(), performs
     * the transfer, and restores the saved offset.
     *
     * @param sqe The submission queue entry specifying descriptor and offset.
     * @param iov Array of scatter/gather buffers.
     * @param iovcnt Number of entries in @p iov.
     * @param isWrite True for write/writev operations, false for read/readv operations.
     * @return The CQE result (bytes transferred or negated errno).
     */
    static int32_t transfer(const io_uring_sqe &sqe, const iovec *iov, int iovcnt, bool isWrite);

    /**
     * @brief Execute a single CAPIO submission queue entry synchronously.
     *
     * Supports IORING_OP_READ, IORING_OP_READ_FIXED, IORING_OP_WRITE, IORING_OP_WRITE_FIXED,
     * IORING_OP_READV, IORING_OP_WRITEV, IORING_OP_FSYNC (flushes the write cache and returns 0),
     * and IORING_OP_CLOSE. Only IOSQE_ASYNC is accepted among SQE flags.
     *
     * @param sqe The submission queue entry targeting a CAPIO file.
     * @return The CQE result (operation return value or negated errno).
     * @throws CapioUnimplementedException If @p sqe sets unsupported SQE flags or uses an
     * unsupported opcode on a CAPIO file.
     */
    static int32_t execute(const io_uring_sqe &sqe);

    /**
     * @brief Construct an IORING_OP_MSG_RING SQE that delivers a CAPIO result as a CQE.
     *
     * Sets IOSQE_CQE_SKIP_SUCCESS so the delivery message itself does not emit an extra CQE, and
     * forwards @p res and `sqe.user_data` to the completion queue of @p ringFd.
     *
     * @param ringFd The file descriptor of the target io_uring instance.
     * @param sqe The original SQE already executed by CAPIO.
     * @param res The CQE result produced by execute().
     * @return A replacement `io_uring_sqe` that posts the completion to @p ringFd.
     */
    static io_uring_sqe delivery(int ringFd, const io_uring_sqe &sqe, int32_t res);

    /**
     * @brief Inspect up to @p toSubmit queued SQEs, execute CAPIO ones, and rewrite them as
     * delivery messages.
     *
     * Must be called with `ring.lock()` held so no concurrent submitter mutates the SQ window.
     *
     * @param ring The CapioRing whose submission queue is inspected.
     * @param toSubmit Maximum number of queued SQEs to process.
     * @throws CapioUnimplementedException If a CAPIO SQE appears in a linked chain, if the ring
     * is polled (IORING_SETUP_IOPOLL), if the kernel lacks IORING_OP_MSG_RING, or if execute()
     * rejects the SQE.
     */
    static void gate(const CapioRing &ring, unsigned toSubmit);

    /**
     * @brief Probe whether the running kernel supports IORING_OP_MSG_RING.
     *
     * Issues IORING_REGISTER_PROBE on @p ringFd via Kernel::ioUringRegister().
     *
     * @param ringFd Descriptor of a newly created io_uring instance.
     * @return True if IORING_OP_MSG_RING is supported, false otherwise.
     */
    static bool hasMsgRing(int ringFd);

  public:
    /**
     * @brief Handle io_uring_setup(2).
     *
     * In the FS variant, always returns CAPIO_TO_KERNEL. In the memory variant, rejects refused
     * setup flags with -EINVAL, creates the kernel ring via Kernel::ioUringSetup(), maps its SQ
     * in a CapioRing (returning -ENOMEM on mapping failure), and registers it in
     * FileDescriptorTable.
     *
     * @param entries Requested number of submission queue entries.
     * @param params Pointer to `io_uring_params` filled by the kernel (null is left to the kernel
     * for -EFAULT).
     * @return The ring descriptor on success, a negated errno (-EINVAL, -ENOMEM, or kernel error),
     * or CAPIO_TO_KERNEL in the FS variant or when @p params is null.
     */
    static CPResult_t ioUringSetup(unsigned entries, io_uring_params *params);

    /**
     * @brief Handle io_uring_enter(2) on a CAPIO-tracked ring.
     *
     * In the memory variant, locks `ring->lock()`, runs gate() over @p toSubmit entries, and
     * submits them via Kernel::ioUringEnter(). When IORING_ENTER_GETEVENTS is set, submits without
     * waiting while holding the lock, releases the lock, and then waits for @p minComplete
     * completions so concurrent threads are not blocked from submitting.
     *
     * @param ringFd The file descriptor of the io_uring instance.
     * @param toSubmit Number of SQEs to submit.
     * @param minComplete Minimum number of CQEs to wait for when IORING_ENTER_GETEVENTS is set.
     * @param flags IORING_ENTER_* flags.
     * @param arg Pointer to `io_uring_getevents_arg` (with IORING_ENTER_EXT_ARG) or signal mask.
     * @param argSize Size of @p arg in bytes.
     * @return The number of submitted entries (or kernel error) on handled calls, or
     * CAPIO_TO_KERNEL in the FS variant, when @p toSubmit is 0, when IORING_ENTER_REGISTERED_RING
     * is set, or when @p ringFd is not a tracked CapioRing.
     * @throws CapioUnimplementedException Propagated from gate() for unsupported CAPIO SQEs.
     */
    static CPResult_t ioUringEnter(int ringFd, unsigned toSubmit, unsigned minComplete,
                                   unsigned flags, long arg, long argSize);

    /**
     * @brief Handle io_uring_register(2) on a CAPIO-tracked ring.
     *
     * In the memory variant, refuses fixed-file and ring-fd registration opcodes in
     * refusedRegisterOpcodes with -EOPNOTSUPP and leaves all other opcodes to the kernel.
     *
     * @param ringFd The file descriptor of the io_uring instance.
     * @param opcode The IORING_REGISTER_* or IORING_UNREGISTER_* opcode (optionally combined with
     * registerRegisteredRing).
     * @return -EOPNOTSUPP for refused registration opcodes on a tracked ring in the memory
     * variant, or CAPIO_TO_KERNEL otherwise.
     */
    static CPResult_t ioUringRegister(int ringFd, unsigned opcode);
};

#endif // CAPIO_HAS_IO_URING

#endif // CAPIO_POSIX_HANDLERS_CAPIO_URING_HPP

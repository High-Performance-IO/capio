#ifndef CAPIO_POSIX_HANDLERS_CAPIO_URING_HPP
#define CAPIO_POSIX_HANDLERS_CAPIO_URING_HPP

#include "common/constants.hpp"

#ifdef CAPIO_HAS_IO_URING
#include <cstdint>
#include <memory>

#include <linux/io_uring.h>
#include <sys/types.h>
#include <sys/uio.h>

#include "utils/capio_ring.hpp"
#include "utils/types.hpp"

/**
 * What CAPIO does for io_uring: io_uring_setup, io_uring_enter and io_uring_register. CAPIO serves
 * the SQEs of CAPIO files, one at a time and in place, as the system calls they stand for, and
 * forwards every other SQE to a hidden kernel ring, whose CQEs it copies to the CQ of the
 * application (see CapioRing). The kernel validates the setup, and serves what is not CAPIO's.
 *
 * What CAPIO does not implement on a CAPIO file throws CapioUnimplementedException, as the system
 * calls do: an opcode, or an SQE flag (links, drain, skipped CQEs), that it does not serve; a chain
 * that reaches a CAPIO file; the registration of a CAPIO file; and in the FS variant the SQEs that
 * open, close or rename CAPIO files (see fsPlan: there the ring is the kernel's, and CAPIO only
 * waits). A ring that never touches a CAPIO file works as without CAPIO, and what the kernel
 * itself may refuse (an SQPOLL ring, the registration of the ring) is refused as the kernel does.
 * The CQ never grows past its size: a CQE that does not fit is dropped and counted in the overflow
 * field of the CQ, as the kernel does without IORING_FEAT_NODROP.
 *
 * The members do not read the arguments of a system call: CapioSyscallAdapter does that.
 */
class CapioUring {
  protected:
    /// The setup flags that a synchronous execution satisfies: the others give EINVAL
    static constexpr unsigned setupFlags = IORING_SETUP_NO_SQARRAY | IORING_SETUP_CQSIZE |
                                           IORING_SETUP_CLAMP | IORING_SETUP_SUBMIT_ALL |
                                           IORING_SETUP_COOP_TASKRUN | IORING_SETUP_TASKRUN_FLAG |
                                           IORING_SETUP_SINGLE_ISSUER | IORING_SETUP_DEFER_TASKRUN;

    /// The SQE flags that CAPIO honours on the SQEs it serves: they run in place, so only
    /// IOSQE_ASYNC, which changes nothing. Links, drain and skipped CQEs throw (see execute)
    static constexpr uint8_t sqeFlags = IOSQE_ASYNC;

    /// The features of the kernel ring that a CAPIO ring has too
    static constexpr uint32_t kernelFeatures = IORING_FEAT_CUR_PERSONALITY | IORING_FEAT_FAST_POLL |
                                               IORING_FEAT_POLL_32BITS | IORING_FEAT_EXT_ARG |
                                               IORING_FEAT_NATIVE_WORKERS | IORING_FEAT_RSRC_TAGS |
                                               IORING_FEAT_LINKED_FILE;

    /// IORING_REGISTER_USE_REGISTERED_RING, which older kernel headers do not define
    static constexpr unsigned registerUseRegisteredRing = 1U << 31;

    /// What the FS variant does with an SQE before the kernel takes it
    enum class FsAction {
        PASS,          ///< the kernel serves it as it is
        WAIT,          ///< the kernel serves it after the data it reads are committed
        UNIMPLEMENTED, ///< a CAPIO file the server must hear of, or an opcode CAPIO does not know
    };

    /// An action of the FS variant, and for WAIT the bytes of descriptor fd to wait for: from
    /// offset (the offset of the descriptor if -1) to offset + count
    struct FsPlan {
        FsAction action = FsAction::PASS;
        int fd          = -1;
        off64_t offset  = -1;
        off64_t count   = 0;
    };

    /**
     * @param fd a descriptor
     * @return the ring of @p fd, or nullptr if @p fd is not the descriptor of a ring
     */
    static std::shared_ptr<CapioRing> findRing(int fd);

    /**
     * The res of a CQE from what a CAPIO function returns: the value, or the negated error. A
     * descriptor that another thread closed after the routing is no longer CAPIO's: EBADF.
     *
     * @param res what the function returned
     * @return the res of the CQE
     */
    static int32_t result(const CPResult_t &res);

    /**
     * Whether what a CAPIO function returns is an error. An offset past 2 GiB is not, though it
     * does not fit in the res of a CQE: the whole value is compared, not the result.
     *
     * @param res what the function returned
     * @return whether it is an error
     */
    static bool failed(const CPResult_t &res);

    /**
     * io_uring_setup of @p entries entries.
     *
     * @param entries the entries of the SQ
     * @param params the parameters, which the call fills
     * @param passthrough whether CAPIO watches the kernel ring of the application (see
     * setupPassthrough) instead of emulating it: the FS variant does, the memory one does not
     * @return the descriptor of the ring, -EINVAL for flags CAPIO does not support, or the negated
     * error of the kernel: for sizes it refuses, or if it does not support io_uring
     */
    static CPResult_t setup(unsigned entries, io_uring_params *params, bool passthrough);

    /**
     * io_uring_setup in the FS variant: the kernel ring of the application, which CAPIO maps to
     * read its SQ at io_uring_enter (see fsGate). SQPOLL, whose thread takes the SQEs without
     * io_uring_enter, and SQE128, whose SQEs are twice as large, are refused (-EINVAL).
     *
     * @param entries the entries of the SQ
     * @param params the parameters, which the kernel fills
     * @return the descriptor of the ring, or the negated error of the kernel
     */
    static CPResult_t setupPassthrough(unsigned entries, io_uring_params *params);

    /**
     * A read or a write of a CAPIO file. readv and writev use the offset of the descriptor: an SQE
     * with an offset seeks there (which flushes the caches and tells the server), then back. An
     * offset of -1 is the offset of the descriptor, as in the kernel.
     *
     * @param sqe the SQE
     * @param iov the buffers
     * @param iovcnt how many buffers there are
     * @param isWrite whether it writes
     * @return the res of the CQE
     */
    static int32_t transfer(const io_uring_sqe *sqe, const iovec *iov, int iovcnt, bool isWrite);

    /**
     * IORING_OP_READ, _WRITE, _READV and _WRITEV of a CAPIO file.
     *
     * @param sqe the SQE
     * @param vectored whether the SQE has a vector of buffers
     * @param isWrite whether it writes
     * @return the res of the CQE
     */
    static int32_t readWrite(const io_uring_sqe *sqe, bool vectored, bool isWrite);

    /**
     * Whether the path at @p pathname, relative to @p dirfd, is in CAPIO_DIR. Only a guess of
     * where the SQE goes: the function that serves it decides, and the SQEs it skips go to the
     * kernel.
     *
     * @param dirfd the directory a relative path starts from
     * @param pathname the address of the path in the SQE
     * @return whether it is in CAPIO_DIR
     */
    static bool isCapioAt(int dirfd, uint64_t pathname);

    /**
     * Whether CAPIO serves @p sqe: an SQE on a CAPIO file, or one of the operations on paths that
     * CAPIO handles as system calls. Every other SQE, of any opcode, goes to the kernel ring.
     *
     * @param sqe the SQE
     * @return whether it is for CAPIO
     */
    static bool forCapio(const io_uring_sqe *sqe);

    /**
     * Serve @p sqe, an SQE for CAPIO, as the system call it stands for. An opcode or a flag that
     * CAPIO does not serve throws CapioUnimplementedException.
     *
     * @param sqe the SQE
     * @param res the res of its CQE
     * @return false if CAPIO leaves it to the kernel ring: the function that serves it skipped it
     */
    static bool execute(const io_uring_sqe *sqe, int32_t &res);

    /**
     * Submit up to @p toSubmit SQEs of the SQ, in order. An SQE for CAPIO is served in place, after
     * the SQEs of the kernel before it are submitted; the others go to the kernel ring, which keeps
     * their chains. A chain that reaches an SQE for CAPIO is not implemented
     * (CapioUnimplementedException), nor is a CAPIO SQE with a flag of a chain.
     *
     * @param ring the ring
     * @param toSubmit the most SQEs to submit
     * @param posted set if CAPIO posted a CQE
     * @return the number of SQEs submitted
     */
    static uint32_t submit(CapioRing &ring, unsigned toSubmit, bool &posted);

    /**
     * What the FS variant does with @p sqe. The data are on the file system, so the kernel reads
     * and writes them: CAPIO only makes a read wait, as read and pread do, and a write needs
     * nothing. What the server must be told of (open, close, rename, unlink, mkdir on a CAPIO file)
     * is not implemented: the kernel would do it behind the server.
     *
     * @param sqe the SQE
     * @return the plan
     */
    static FsPlan fsPlan(const io_uring_sqe &sqe);

    /**
     * The FS variant, before the kernel takes the SQEs of an io_uring_enter: wait for the data of
     * the SQEs that read CAPIO files. A thread that submits blocks until all of them can be read,
     * even the SQEs that do not depend on them.
     *
     * @param ring the ring
     * @param toSubmit how many SQEs the call submits
     */
    static void fsGate(CapioRing &ring, unsigned toSubmit);

    /**
     * @param fds the address of an array of descriptors
     * @param count how many there are
     * @return whether one of them is a CAPIO file: the kernel ring would use the placeholder
     * descriptor behind it
     */
    static bool hasCapioFd(uint64_t fds, uint32_t count);

  public:
    /**
     * io_uring_setup: a CAPIO ring, with its hidden kernel ring. In the FS variant the ring is the
     * kernel's own, which CAPIO only watches.
     *
     * @param entries the entries of the SQ
     * @param params the parameters, which the call fills
     * @return the descriptor of the ring, -EINVAL for flags CAPIO does not support, or the negated
     * error of the kernel
     */
    static CPResult_t ioUringSetup(unsigned entries, io_uring_params *params);

    /**
     * io_uring_enter of a CAPIO ring: submit, then wait for @p minComplete CQEs with
     * IORING_ENTER_GETEVENTS.
     *
     * @param ringFd the descriptor of the ring
     * @param toSubmit how many SQEs to submit
     * @param minComplete how many CQEs to wait for
     * @param flags the IORING_ENTER_* flags
     * @param wait the argument of IORING_ENTER_EXT_ARG
     * @return the number of SQEs submitted, the negated error, or CAPIO_TO_KERNEL if @p ringFd is
     * not a CAPIO ring
     */
    static CPResult_t ioUringEnter(int ringFd, unsigned toSubmit, unsigned minComplete,
                                   unsigned flags, const UringWaitArg &wait);

    /**
     * io_uring_register of a CAPIO ring: forwarded to the kernel ring. CAPIO files cannot be
     * registered (CapioUnimplementedException), and neither can the ring itself (EOPNOTSUPP).
     *
     * @param ringFd the descriptor of the ring
     * @param opcode the IORING_REGISTER_* or IORING_UNREGISTER_* operation
     * @param arg its argument
     * @param count its number of arguments
     * @return what the kernel returns, -EOPNOTSUPP for the registration of the ring, or
     * CAPIO_TO_KERNEL if @p ringFd is not a CAPIO ring
     */
    static CPResult_t ioUringRegister(int ringFd, unsigned opcode, void *arg, unsigned count);
};

#endif // CAPIO_HAS_IO_URING

#endif // CAPIO_POSIX_HANDLERS_CAPIO_URING_HPP

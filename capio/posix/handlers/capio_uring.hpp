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
 * What CAPIO does for io_uring in the memory variant: io_uring_setup, io_uring_enter and
 * io_uring_register. The ring is the kernel's own, and the kernel runs the SQEs of the files it
 * knows. A CAPIO file is only a placeholder descriptor to the kernel, so the SQE of a CAPIO file is
 * run by CAPIO instead, at io_uring_enter and before the kernel takes it, with the functions of the
 * system calls (CapioRead::readv, CapioWrite::writev, ...). Then CAPIO overwrites the SQE in the
 * queue with an IORING_OP_MSG_RING to the same ring, that carries the result and the user_data of
 * the original: the kernel only posts the CQE, and the data are where CAPIO put them. A read that
 * must wait for a producer waits in CapioRead, so the streaming of the memory variant is kept.
 *
 * What CAPIO does not implement on a CAPIO file throws CapioUnimplementedException, as the system
 * calls do: an opcode, or an SQE flag (links, drain, skipped CQEs), that it does not serve, and a
 * chain that mixes CAPIO files with other files. What would let an SQE reach the kernel without
 * going through io_uring_enter is refused: SQPOLL, and the registration of the ring or of files
 * (EINVAL, EOPNOTSUPP). The FS variant leaves the ring to the kernel, where CAPIO files are real
 * files.
 *
 * The members do not read the arguments of a system call: CapioSyscallAdapter does that.
 */
class CapioUring {
  private:
    /// The flags of io_uring_setup that CAPIO cannot serve: SQPOLL (a kernel thread takes the SQEs
    /// without io_uring_enter), SQE128 (the SQEs are twice as large), NO_MMAP and
    /// REGISTERED_FD_ONLY (the memory of the ring is not mapped from its descriptor)
    static constexpr unsigned refusedSetupFlags = IORING_SETUP_SQPOLL | IORING_SETUP_SQE128 |
                                                  IORING_SETUP_NO_MMAP |
                                                  IORING_SETUP_REGISTERED_FD_ONLY;

    /// IORING_REGISTER_USE_REGISTERED_RING: the first argument of io_uring_register is an index of
    /// registered rings. An enumerator of Linux 6.3, which cannot be tested for: the value is the
    /// same in every kernel, and an older one never sets it
    static constexpr unsigned registerRegisteredRing = 1U << 31;

    /// What the kernel would use a CAPIO descriptor for (the registration of files), or what would
    /// take the ring out of io_uring_enter (the registration of the ring)
    static constexpr unsigned refusedRegisterOpcodes[] = {
        IORING_REGISTER_FILES,         IORING_REGISTER_FILES_UPDATE, IORING_REGISTER_FILES2,
        IORING_REGISTER_FILES_UPDATE2, IORING_REGISTER_RING_FDS,     IORING_UNREGISTER_RING_FDS};

  protected:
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
     * @param ring the ring the SQE is in
     * @param sqe an SQE
     * @return whether CAPIO runs it: it is on a CAPIO file
     */
    static bool isForCapio(const CapioRing &ring, const io_uring_sqe &sqe);

    /**
     * A read or a write of a CAPIO file. An SQE with an offset seeks there (which flushes the
     * caches and tells the server), transfers, and seeks back; an offset of -1 is the offset of the
     * descriptor, as in the kernel.
     *
     * @param sqe the SQE
     * @param iov the buffers
     * @param iovcnt how many buffers there are
     * @param isWrite whether it writes
     * @return the res of the CQE
     */
    static int32_t transfer(const io_uring_sqe &sqe, const iovec *iov, int iovcnt, bool isWrite);

    /**
     * Run @p sqe, an SQE of a CAPIO file, as the system call it stands for: read, readv, write,
     * writev, fsync and close. An opcode or a flag that CAPIO does not serve throws
     * CapioUnimplementedException.
     *
     * @param sqe the SQE
     * @return the res of its CQE
     */
    static int32_t execute(const io_uring_sqe &sqe);

    /**
     * @param ringFd the descriptor of the ring
     * @param sqe the SQE that CAPIO has run
     * @param res what it returned
     * @return the SQE that takes its place in the queue: it posts @p res, with the user_data of
     * @p sqe, to the CQ of the ring, and nothing else
     */
    static io_uring_sqe delivery(int ringFd, const io_uring_sqe &sqe, int32_t res);

    /**
     * Run the SQEs for CAPIO among the first @p toSubmit of the SQ, and put a delivery in their
     * place. The caller holds the lock of the ring, so that no other thread submits meanwhile.
     *
     * @param ring the ring
     * @param toSubmit how many SQEs the call submits
     */
    static void gate(const CapioRing &ring, unsigned toSubmit);

    /**
     * @param ringFd the descriptor of a ring just made by the kernel
     * @return whether the kernel has IORING_OP_MSG_RING
     */
    static bool hasMsgRing(int ringFd);

  public:
    /**
     * io_uring_setup: the ring of the kernel, which CAPIO keeps in the table of descriptors.
     *
     * @param entries the entries of the SQ
     * @param params the parameters, which the kernel fills
     * @return the descriptor of the ring, -EINVAL for a flag CAPIO cannot serve, the negated error
     * of the kernel, or CAPIO_TO_KERNEL in the FS variant
     */
    static CPResult_t ioUringSetup(unsigned entries, io_uring_params *params);

    /**
     * io_uring_enter of a ring of CAPIO: run the SQEs for CAPIO, then make the kernel call. The
     * thread holds the lock of the ring only until the kernel has taken the SQEs, not while it
     * waits for completions: a read that waits for data does not stop another thread from
     * submitting.
     *
     * @param ringFd the descriptor of the ring
     * @param toSubmit how many SQEs to submit
     * @param minComplete how many CQEs to wait for
     * @param flags the IORING_ENTER_* flags
     * @param arg the argument of IORING_ENTER_EXT_ARG, or the set of signals
     * @param argSize its size
     * @return what the kernel returns, or CAPIO_TO_KERNEL if @p ringFd is not a ring of CAPIO or
     * there is nothing to submit
     */
    static CPResult_t ioUringEnter(int ringFd, unsigned toSubmit, unsigned minComplete,
                                   unsigned flags, long arg, long argSize);

    /**
     * io_uring_register of a ring of CAPIO: the kernel does it, except what lets an SQE reach the
     * kernel without going through io_uring_enter.
     *
     * @param ringFd the descriptor of the ring
     * @param opcode the IORING_REGISTER_* or IORING_UNREGISTER_* operation
     * @return -EOPNOTSUPP for the registration of files or of the ring, else CAPIO_TO_KERNEL
     */
    static CPResult_t ioUringRegister(int ringFd, unsigned opcode);
};

#endif // CAPIO_HAS_IO_URING

#endif // CAPIO_POSIX_HANDLERS_CAPIO_URING_HPP

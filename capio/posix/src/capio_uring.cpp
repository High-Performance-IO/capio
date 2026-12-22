#include "handlers/capio_uring.hpp"

#ifdef CAPIO_HAS_IO_URING
#include <algorithm>
#include <mutex>
#include <string>

#include "calf/SyscallLogger.h"
#include "common/syscall.hpp"
#include "handlers/capio_close.hpp"
#include "handlers/capio_read.hpp"
#include "handlers/capio_seek.hpp"
#include "handlers/capio_write.hpp"
#include "utils/cache.hpp"
#include "utils/common.hpp"
#include "utils/file_descriptor_table.hpp"
#include "utils/thread_context.hpp"

std::shared_ptr<CapioRing> CapioUring::findRing(const int fd) {
    return std::dynamic_pointer_cast<CapioRing>(fd_table->object(fd));
}

int32_t CapioUring::result(const CPResult_t &res) {
    return static_cast<int32_t>(res.value_or(-EBADF));
}

bool CapioUring::isForCapio(const CapioRing &ring, const io_uring_sqe &sqe) {
    // A fixed file is an index of the table of the ring, which CAPIO refuses to fill. Without a
    // file, or with the ring itself, there is nothing of CAPIO's. A close of a direct descriptor
    // names it by file_index, not by fd
    if (sqe.opcode == IORING_OP_NOP || (sqe.flags & IOSQE_FIXED_FILE) || sqe.fd < 0 ||
        sqe.fd == ring.fd() || (sqe.opcode == IORING_OP_CLOSE && sqe.file_index != 0)) {
        return false;
    }
    return fd_table->isFile(sqe.fd);
}

int32_t CapioUring::transfer(const io_uring_sqe &sqe, const iovec *iov, const int iovcnt,
                             const bool isWrite) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%d, off=%lld, iovcnt=%d, is_write=%d)", sqe.fd,
              static_cast<long long>(sqe.off), iovcnt, isWrite);

    auto run = [&]() {
        return result(isWrite ? CapioWrite::writev(sqe.fd, iov, iovcnt)
                              : CapioRead::readv(sqe.fd, iov, iovcnt));
    };
    if (sqe.off == static_cast<uint64_t>(-1)) {
        return run();
    }
    const off64_t saved = fd_table->offset(sqe.fd);
    if (const CPResult_t moved = CapioSeek::lseek(sqe.fd, static_cast<off64_t>(sqe.off), SEEK_SET);
        result(moved) < 0) {
        return result(moved);
    }
    const int32_t res = run();
    if (result(CapioSeek::lseek(sqe.fd, saved, SEEK_SET)) < 0) {
        LOG("could not restore offset %ld on fd %d", saved, sqe.fd);
    }
    return res;
}

int32_t CapioUring::execute(const io_uring_sqe &sqe) {
    START_LOG(ThreadContext::currentTid(), "call(opcode=%u, fd=%d, user_data=%llu)", sqe.opcode,
              sqe.fd, static_cast<unsigned long long>(sqe.user_data));

    // The SQE runs here and now, so only IOSQE_ASYNC, which changes nothing, can be honoured
    if (sqe.flags & ~IOSQE_ASYNC) {
        throw CapioUnimplementedException("io_uring with SQE flags " + std::to_string(sqe.flags) +
                                          " on a CAPIO file");
    }
    iovec single{reinterpret_cast<void *>(sqe.addr), sqe.len};
    switch (sqe.opcode) {
    case IORING_OP_READ:
    case IORING_OP_READ_FIXED:
        return transfer(sqe, &single, 1, false);
    case IORING_OP_WRITE:
    case IORING_OP_WRITE_FIXED:
        return transfer(sqe, &single, 1, true);
    case IORING_OP_READV:
        return transfer(sqe, reinterpret_cast<const iovec *>(sqe.addr), static_cast<int>(sqe.len),
                        false);
    case IORING_OP_WRITEV:
        return transfer(sqe, reinterpret_cast<const iovec *>(sqe.addr), static_cast<int>(sqe.len),
                        true);
    case IORING_OP_FSYNC:
        cache->flushWrites(); // fsync has no handler: what CAPIO commits is what it was given
        return 0;
    case IORING_OP_CLOSE:
        return result(CapioClose::close(sqe.fd));
    default:
        throw CapioUnimplementedException("io_uring opcode " + std::to_string(sqe.opcode) +
                                          " on a CAPIO file");
    }
}

io_uring_sqe CapioUring::delivery(const int ringFd, const io_uring_sqe &sqe, const int32_t res) {
    io_uring_sqe message{};
    message.opcode    = IORING_OP_MSG_RING;
    message.fd        = ringFd;                     // the ring posts to itself
    message.off       = sqe.user_data;              // the user_data of the CQE it posts
    message.len       = static_cast<uint32_t>(res); // the res of the CQE
    message.addr      = IORING_MSG_DATA;            // a CQE, not a file
    message.user_data = sqe.user_data;
    message.flags     = IOSQE_CQE_SKIP_SUCCESS; // else the message has a CQE of its own
    return message;
}

void CapioUring::gate(const CapioRing &ring, const unsigned toSubmit) {
    START_LOG(ThreadContext::currentTid(), "call(ring_fd=%d, to_submit=%u)", ring.fd(), toSubmit);

    bool linked = false;
    ring.forEachQueued(toSubmit, [&](io_uring_sqe &slot) {
        const io_uring_sqe sqe = slot; // execute may be long: the SQE is not read in the queue
        const bool chained     = linked;
        linked                 = (sqe.flags & (IOSQE_IO_LINK | IOSQE_IO_HARDLINK)) != 0;
        if (!isForCapio(ring, sqe)) {
            return;
        }
        if (chained) {
            throw CapioUnimplementedException("an io_uring chain of CAPIO files and other files");
        }
        if (!ring.msgRing() || ring.polled()) {
            throw CapioUnimplementedException(
                "io_uring on a CAPIO file in a polled ring or with a kernel before Linux 5.18");
        }
        slot = delivery(ring.fd(), sqe, execute(sqe));
    });
}

bool CapioUring::hasMsgRing(const int ringFd) {
    constexpr unsigned OPS = 64;
    alignas(io_uring_probe) char buffer[sizeof(io_uring_probe) + OPS * sizeof(io_uring_probe_op)]{};
    auto *probe = reinterpret_cast<io_uring_probe *>(buffer);
    if (syscall_no_intercept(SYS_io_uring_register, ringFd, IORING_REGISTER_PROBE, probe, OPS) <
        0) {
        return false;
    }
    return probe->last_op >= IORING_OP_MSG_RING &&
           (probe->ops[IORING_OP_MSG_RING].flags & IO_URING_OP_SUPPORTED);
}

CPResult_t CapioUring::ioUringSetup(const unsigned entries, io_uring_params *params) {
    FS_MODE({ return CAPIO_TO_KERNEL; })
    START_LOG(ThreadContext::currentTid(), "call(entries=%u, params=%p)", entries,
              static_cast<void *>(params));

    if (params == nullptr) {
        return CAPIO_TO_KERNEL; // the kernel gives EFAULT
    }
    if (params->flags & refusedSetupFlags) {
        LOG("rejecting setup: flags=0x%x", params->flags);
        return -EINVAL;
    }
    const long fd = syscall_no_intercept(SYS_io_uring_setup, entries, params);
    if (fd < 0) {
        return fd;
    }
    const auto ring =
        CapioRing::create(static_cast<int>(fd), *params, hasMsgRing(static_cast<int>(fd)));
    if (ring == nullptr) {
        syscall_no_intercept(SYS_close, fd);
        return -ENOMEM;
    }
    fd_table->addObject(static_cast<int>(fd), ring, true);
    return fd;
}

CPResult_t CapioUring::ioUringEnter(const int ringFd, const unsigned toSubmit,
                                    const unsigned minComplete, const unsigned flags,
                                    const long arg, const long argSize) {
    FS_MODE({ return CAPIO_TO_KERNEL; })
    START_LOG(ThreadContext::currentTid(),
              "call(ring_fd=%d, to_submit=%u, min_complete=%u, flags=0x%x)", ringFd, toSubmit,
              minComplete, flags);

    // With nothing to submit there is no SQE to run. A registered ring is an index, not a number of
    // the table: CAPIO refuses to register one
    if (toSubmit == 0 || (flags & IORING_ENTER_REGISTERED_RING)) {
        return CAPIO_TO_KERNEL;
    }
    const std::shared_ptr<CapioRing> ring = findRing(ringFd);
    if (ring == nullptr) {
        return CAPIO_TO_KERNEL;
    }

    std::unique_lock lock(ring->lock());
    gate(*ring, toSubmit);
    if (!(flags & IORING_ENTER_GETEVENTS)) {
        return syscall_no_intercept(SYS_io_uring_enter, ringFd, toSubmit, minComplete, flags, arg,
                                    argSize);
    }
    // The kernel takes the SQEs with the lock held, and waits without it: the SQEs of another
    // thread are then not taken, nor are CAPIO's own run, in between
    const long submitted =
        syscall_no_intercept(SYS_io_uring_enter, ringFd, toSubmit, 0,
                             flags & ~(IORING_ENTER_GETEVENTS | IORING_ENTER_EXT_ARG), 0, 0);
    lock.unlock();
    if (submitted != static_cast<long>(toSubmit)) {
        return submitted; // an error, or SQEs the kernel did not take: it does not wait either
    }
    // The SQEs are taken: if the wait is cut short, what the call gives is still their number
    syscall_no_intercept(SYS_io_uring_enter, ringFd, 0, minComplete, flags, arg, argSize);
    return submitted;
}

CPResult_t CapioUring::ioUringRegister(const int ringFd, const unsigned opcode) {
    FS_MODE({ return CAPIO_TO_KERNEL; })
    START_LOG(ThreadContext::currentTid(), "call(ring_fd=%d, opcode=%u)", ringFd, opcode);

    if ((opcode & registerRegisteredRing) || findRing(ringFd) == nullptr) {
        return CAPIO_TO_KERNEL;
    }
    if (std::find(std::begin(refusedRegisterOpcodes), std::end(refusedRegisterOpcodes), opcode) !=
        std::end(refusedRegisterOpcodes)) {
        LOG("register opcode %u refused", opcode);
        return -EOPNOTSUPP;
    }
    return CAPIO_TO_KERNEL;
}

#endif // CAPIO_HAS_IO_URING

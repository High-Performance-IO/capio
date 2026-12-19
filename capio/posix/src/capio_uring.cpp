#include "handlers/capio_uring.hpp"

#ifdef CAPIO_HAS_IO_URING
#include <algorithm>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>

#include <fcntl.h>
#include <linux/openat2.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>

#include "calf/SyscallLogger.h"
#include "common/syscall.hpp"
#include "handlers/capio_close.hpp"
#include "handlers/capio_directory.hpp"
#include "handlers/capio_open.hpp"
#include "handlers/capio_read.hpp"
#include "handlers/capio_seek.hpp"
#include "handlers/capio_stat.hpp"
#include "handlers/capio_write.hpp"
#include "utils/common.hpp"
#include "utils/file_descriptor_table.hpp"
#include "utils/path_resolver.hpp"
#include "utils/thread_context.hpp"

std::shared_ptr<CapioRing> CapioUring::findRing(const int fd) {
    return std::dynamic_pointer_cast<CapioRing>(fd_table->object(fd));
}

int32_t CapioUring::result(const CPResult_t &res) {
    return static_cast<int32_t>(res.value_or(-EBADF));
}

bool CapioUring::failed(const CPResult_t &res) { return res.value_or(-EBADF) < 0; }

CPResult_t CapioUring::setupPassthrough(const unsigned entries, io_uring_params *params) {
    START_LOG(ThreadContext::currentTid(), "call(entries=%u, params=%p)", entries,
              static_cast<void *>(params));
    if (params == nullptr) {
        return CAPIO_TO_KERNEL; // the kernel gives EFAULT
    }
    if (params->flags & (IORING_SETUP_SQPOLL | IORING_SETUP_SQE128)) {
        LOG("rejecting setup: flags=0x%x", params->flags);
        return -EINVAL;
    }
    const long fd = syscall_no_intercept(SYS_io_uring_setup, entries, params);
    if (fd < 0) {
        return fd;
    }
    auto ring           = std::make_shared<CapioRing>();
    ring->passthrough   = true;
    ring->noSqArray     = params->flags & IORING_SETUP_NO_SQARRAY;
    ring->sqEntries     = params->sq_entries;
    ring->cqEntries     = params->cq_entries;
    ring->kernel.ownsFd = false; // the application closes it
    if (const long res = ring->kernel.map(static_cast<int>(fd), *params); res < 0) {
        syscall_no_intercept(SYS_close, fd);
        return res;
    }
    fd_table->addObject(static_cast<int>(fd), std::move(ring));
    return fd;
}

CPResult_t CapioUring::setup(const unsigned entries, io_uring_params *params,
                             const bool passthrough) {
    if (passthrough) {
        return setupPassthrough(entries, params);
    }
    START_LOG(ThreadContext::currentTid(), "call(entries=%u, params=%p)", entries,
              static_cast<void *>(params));

    if (params == nullptr || (params->flags & ~setupFlags)) {
        LOG("rejecting setup: entries=%u flags=0x%x", entries,
            params == nullptr ? 0 : params->flags);
        return -EINVAL;
    }

    // The hidden kernel ring first: the kernel validates the sizes, and the CAPIO ring has them
    auto ring       = std::make_shared<CapioRing>();
    ring->noSqArray = params->flags & IORING_SETUP_NO_SQARRAY;
    if (const long res = ring->setupKernel(entries, *params); res < 0) {
        return res;
    }
    params->sq_entries = ring->sqEntries;
    params->cq_entries = ring->cqEntries;

    // The ring memory lives in a memfd (see CapioRing).
    const long memfd = syscall_no_intercept(SYS_memfd_create, "capio_uring", MFD_CLOEXEC);
    if (memfd < 0) {
        return memfd;
    }
    const int ringFd = static_cast<int>(memfd);
    if (!ring->layout(params, ringFd)) {
        syscall_no_intercept(SYS_close, ringFd);
        return -ENOMEM;
    }

    // No SINGLE_MMAP: the SQ and CQ are separate memfd regions.
    params->features = IORING_FEAT_SUBMIT_STABLE | IORING_FEAT_RW_CUR_POS | IORING_FEAT_CQE_SKIP |
                       (ring->kernel.features & kernelFeatures);

    LOG("io_uring_setup emulated: ring_fd=%d sq_entries=%u cq_entries=%u", ringFd, ring->sqEntries,
        ring->cqEntries);
    fd_table->addObject(ringFd, std::move(ring));
    return ringFd;
}

int32_t CapioUring::transfer(const io_uring_sqe *sqe, const iovec *iov, const int iovcnt,
                             const bool isWrite) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%d, off=%lld, iovcnt=%d, is_write=%d)", sqe->fd,
              static_cast<long long>(sqe->off), iovcnt, isWrite);
    auto run = [&]() {
        return result(isWrite ? CapioWrite::writev(sqe->fd, iov, iovcnt)
                              : CapioRead::readv(sqe->fd, iov, iovcnt));
    };
    if (sqe->off == static_cast<uint64_t>(-1)) {
        return run();
    }

    const off64_t saved = fd_table->offset(sqe->fd);
    if (const CPResult_t moved =
            CapioSeek::lseek(sqe->fd, static_cast<off64_t>(sqe->off), SEEK_SET);
        failed(moved)) {
        return result(moved);
    }
    const int32_t res = run();
    if (failed(CapioSeek::lseek(sqe->fd, saved, SEEK_SET))) {
        LOG("could not restore offset %ld on fd %d", saved, sqe->fd);
    }
    return res;
}

int32_t CapioUring::readWrite(const io_uring_sqe *sqe, const bool vectored, const bool isWrite) {
    iovec single{reinterpret_cast<void *>(sqe->addr), sqe->len};
    const auto *iov  = vectored ? reinterpret_cast<const iovec *>(sqe->addr) : &single;
    const int iovcnt = vectored ? static_cast<int>(sqe->len) : 1;
    return transfer(sqe, iov, iovcnt, isWrite);
}

bool CapioUring::isCapioAt(const int dirfd, const uint64_t pathname) {
    if (pathname == 0) {
        return false;
    }
    std::filesystem::path path(reinterpret_cast<const char *>(pathname));
    if (path.is_relative()) {
        if (dirfd == AT_FDCWD) {
            path = PathResolver::posixRealpath(path);
        } else {
            const std::filesystem::path dir = PathResolver::dirPath(dirfd);
            path = dir.empty() ? std::filesystem::path() : (dir / path).lexically_normal();
        }
    }
    return !path.empty() && PathResolver::isCapioPath(path);
}

bool CapioUring::forCapio(const io_uring_sqe *sqe) {
    if ((sqe->flags & IOSQE_FIXED_FILE) || sqe->opcode == IORING_OP_NOP) {
        return false;
    }
    switch (sqe->opcode) {
    case IORING_OP_OPENAT:
    case IORING_OP_OPENAT2:
    case IORING_OP_STATX:
    case IORING_OP_UNLINKAT:
    case IORING_OP_MKDIRAT:
        return fd_table->contains(sqe->fd) || isCapioAt(sqe->fd, sqe->addr);
    case IORING_OP_RENAMEAT:
        return isCapioAt(sqe->fd, sqe->addr) || isCapioAt(static_cast<int>(sqe->len), sqe->addr2);
    case IORING_OP_SPLICE:
    case IORING_OP_TEE:
        return fd_table->contains(sqe->fd) || fd_table->contains(sqe->splice_fd_in);
    default:
        return sqe->fd >= 0 && fd_table->contains(sqe->fd);
    }
}

bool CapioUring::execute(const io_uring_sqe *sqe, int32_t &res) {
    START_LOG(ThreadContext::currentTid(), "call(opcode=%u, fd=%d, user_data=%llu)", sqe->opcode,
              sqe->fd, static_cast<unsigned long long>(sqe->user_data));

    if (sqe->flags & ~sqeFlags) {
        throw CapioUnimplementedException("io_uring with SQE flags " + std::to_string(sqe->flags) +
                                          " on a CAPIO file");
    }
    const char *path = sqe->addr != 0 ? reinterpret_cast<const char *>(sqe->addr) : "";
    CPResult_t r     = CAPIO_TO_KERNEL;
    switch (sqe->opcode) {
    case IORING_OP_FSYNC:
        res = 0; // CAPIO commit rules give durability
        return true;
    case IORING_OP_READ:
    case IORING_OP_READ_FIXED:
        res = readWrite(sqe, false, false);
        return true;
    case IORING_OP_WRITE:
    case IORING_OP_WRITE_FIXED:
        res = readWrite(sqe, false, true);
        return true;
    case IORING_OP_READV:
        res = readWrite(sqe, true, false);
        return true;
    case IORING_OP_WRITEV:
        res = readWrite(sqe, true, true);
        return true;
    case IORING_OP_OPENAT:
        r = CapioOpen::openAt(sqe->fd, path, static_cast<int>(sqe->open_flags),
                              static_cast<mode_t>(sqe->len));
        break;
    case IORING_OP_OPENAT2: {
        const auto *how = reinterpret_cast<const open_how *>(sqe->addr2);
        r               = CapioOpen::openAt(sqe->fd, path, static_cast<int>(how->flags),
                                            static_cast<mode_t>(how->mode));
        break;
    }
    case IORING_OP_STATX:
        r = CapioStat::statx(sqe->fd, path, static_cast<int>(sqe->statx_flags),
                             static_cast<int>(sqe->len),
                             reinterpret_cast<struct statx *>(sqe->addr2));
        break;
    case IORING_OP_UNLINKAT:
        r = CapioDirectory::unlinkAt(sqe->fd, path, static_cast<int>(sqe->unlink_flags));
        break;
    case IORING_OP_MKDIRAT:
        r = CapioDirectory::mkdirAt(sqe->fd, path, static_cast<mode_t>(sqe->len));
        break;
    case IORING_OP_CLOSE:
        r = CapioClose::close(sqe->fd);
        break;
    case IORING_OP_RENAMEAT:
        r = CapioDirectory::renameAt2(
            sqe->fd, reinterpret_cast<const char *>(sqe->addr), static_cast<int>(sqe->len),
            reinterpret_cast<const char *>(sqe->addr2), sqe->rename_flags);
        break;
    default:
        throw CapioUnimplementedException("io_uring opcode " + std::to_string(sqe->opcode) +
                                          " on a CAPIO file");
    }
    if (r == CAPIO_TO_KERNEL) {
        return false;
    }
    res = result(r);
    return true;
}

uint32_t CapioUring::submit(CapioRing &ring, const unsigned toSubmit, bool &posted) {
    uint32_t head         = *ring.sqHead;
    const uint32_t tail   = __atomic_load_n(ring.sqTail, __ATOMIC_ACQUIRE);
    const uint32_t wanted = std::min<uint32_t>(toSubmit, tail - head);
    uint32_t submitted    = 0;
    bool linked           = false; // the SQE before this one links to it
    while (submitted < wanted) {
        const io_uring_sqe *slot = ring.sqeAt(head);
        if (slot == nullptr) {
            ++*ring.sqDropped;
            ++head;
            break;
        }
        const io_uring_sqe sqe = *slot; // the app may reuse the slot
        if (forCapio(&sqe)) {
            if (linked) {
                throw CapioUnimplementedException(
                    "an io_uring chain of CAPIO files and other files");
            }
            if (!ring.cqHasSpace()) {
                break;
            }
            ring.kernelFlush();
            int32_t res = 0;
            if (execute(&sqe, res)) {
                ring.postCqe(sqe.user_data, res);
                posted = true;
            } else {
                ring.kernelQueue(sqe); // the function that serves it skipped it
            }
        } else {
            ring.kernelQueue(sqe);
        }
        linked = sqe.flags & (IOSQE_IO_LINK | IOSQE_IO_HARDLINK);
        ++head;
        ++submitted;
    }
    __atomic_store_n(ring.sqHead, head, __ATOMIC_RELEASE);
    ring.kernelFlush();
    return submitted;
}

CapioUring::FsPlan CapioUring::fsPlan(const io_uring_sqe &sqe) {
    // Registered files are not CAPIO files: io_uring_register refuses them
    if ((sqe.flags & IOSQE_FIXED_FILE) || !forCapio(&sqe)) {
        return {};
    }
    switch (sqe.opcode) {
    case IORING_OP_READ:
    case IORING_OP_READ_FIXED:
        return {FsAction::WAIT, sqe.fd, static_cast<off64_t>(sqe.off), sqe.len};
    case IORING_OP_READV:
        return {FsAction::WAIT, sqe.fd, static_cast<off64_t>(sqe.off),
                CapioRead::iovLength(reinterpret_cast<const iovec *>(sqe.addr),
                                     static_cast<int>(sqe.len))};
    case IORING_OP_SPLICE:
    case IORING_OP_TEE:
        if (fd_table->contains(sqe.splice_fd_in)) {
            return {FsAction::WAIT, sqe.splice_fd_in,
                    sqe.opcode == IORING_OP_TEE ? -1 : static_cast<off64_t>(sqe.splice_off_in),
                    sqe.len};
        }
        return {};
    case IORING_OP_NOP:
    case IORING_OP_WRITE:
    case IORING_OP_WRITE_FIXED:
    case IORING_OP_WRITEV:
    case IORING_OP_FSYNC:
    case IORING_OP_STATX:
        return {};
    default:
        return {FsAction::UNIMPLEMENTED};
    }
}

void CapioUring::fsGate(CapioRing &ring, const unsigned toSubmit) {
    START_LOG(ThreadContext::currentTid(), "call(to_submit=%u)", toSubmit);
    const KernelRing &k   = ring.kernel;
    const uint32_t head   = __atomic_load_n(k.sqHead, __ATOMIC_ACQUIRE);
    const uint32_t queued = __atomic_load_n(k.sqTail, __ATOMIC_ACQUIRE) - head;
    for (uint32_t i = 0; i < std::min<uint32_t>(toSubmit, queued); ++i) {
        const uint32_t slot  = (head + i) & *k.sqMask;
        const uint32_t index = ring.noSqArray ? slot : k.sqArray[slot];
        if (index >= k.sqEntries) {
            continue; // the kernel drops it
        }
        const io_uring_sqe sqe = k.sqes[index];
        const FsPlan plan      = fsPlan(sqe);
        if (plan.action == FsAction::UNIMPLEMENTED) {
            throw CapioUnimplementedException("io_uring opcode " + std::to_string(sqe.opcode) +
                                              " on a CAPIO file in the FS variant");
        }
        if (plan.action == FsAction::WAIT) {
            CapioRead::waitForDataFs(plan.fd, plan.offset, plan.count);
        }
    }
}

bool CapioUring::hasCapioFd(const uint64_t fds, const uint32_t count) {
    const auto *fd = reinterpret_cast<const int *>(fds);
    for (uint32_t i = 0; fd != nullptr && i < count; ++i) {
        if (fd[i] >= 0 && fd_table->contains(fd[i])) {
            return true;
        }
    }
    return false;
}

// clang-format off
CPResult_t CapioUring::ioUringSetup(const unsigned entries, io_uring_params *params) {
    MEMORY_MODE({ return setup(entries, params, false); })
    FS_MODE({ return setup(entries, params, true); })
} // clang-format on

CPResult_t CapioUring::ioUringEnter(const int ringFd, const unsigned toSubmit,
                                    const unsigned minComplete, const unsigned flags,
                                    const UringWaitArg &wait) {
    START_LOG(ThreadContext::currentTid(),
              "call(ring_fd=%d, to_submit=%u, min_complete=%u, flags=0x%x)", ringFd, toSubmit,
              minComplete, flags);

    const std::shared_ptr<CapioRing> ring = findRing(ringFd);
    if (ring == nullptr) {
        return CAPIO_TO_KERNEL;
    }
    if (ring->passthrough) {
        fsGate(*ring, toSubmit);
        return CAPIO_TO_KERNEL;
    }
    if (flags & ~(IORING_ENTER_GETEVENTS | IORING_ENTER_SQ_WAKEUP | IORING_ENTER_SQ_WAIT |
                  IORING_ENTER_EXT_ARG)) {
        return -EINVAL;
    }
    std::unique_lock<std::mutex> lock(ring->lock);

    const uint32_t queued    = __atomic_load_n(ring->sqTail, __ATOMIC_ACQUIRE) - *ring->sqHead;
    bool posted              = false;
    const uint32_t submitted = submit(*ring, toSubmit, posted);
    if (posted) {
        ring->signalEventfd();
        ring->wakeWaiters();
    }
    if (toSubmit > 0 && queued > 0 && submitted == 0 && !ring->cqHasSpace()) {
        return -EBUSY;
    }

    long waited = 0;
    if (flags & IORING_ENTER_GETEVENTS) {
        waited = ring->wait(minComplete, wait, lock);
    } else {
        ring->collect();
    }
    LOG("io_uring_enter: %u SQEs submitted, wait result %ld", submitted, waited);
    if (waited < 0 && submitted == 0) {
        return waited;
    }
    return submitted;
}

CPResult_t CapioUring::ioUringRegister(const int ringFd, const unsigned opcode, void *arg,
                                       const unsigned count) {
    START_LOG(ThreadContext::currentTid(), "call(ring_fd=%d, opcode=%u, nr_args=%u)", ringFd,
              opcode, count);

    const std::shared_ptr<CapioRing> ring = findRing(ringFd);
    if (ring == nullptr) {
        return CAPIO_TO_KERNEL;
    }
    const std::lock_guard<std::mutex> lock(ring->lock);

    bool refused    = opcode & registerUseRegisteredRing;
    bool capioFiles = false;
    switch (opcode) {
    case IORING_REGISTER_FILES:
        capioFiles = hasCapioFd(reinterpret_cast<uint64_t>(arg), count);
        break;
    case IORING_REGISTER_FILES2: {
        const auto *reg = static_cast<const io_uring_rsrc_register *>(arg);
        capioFiles      = reg != nullptr && hasCapioFd(reg->data, reg->nr);
        break;
    }
    case IORING_REGISTER_FILES_UPDATE: {
        const auto *update = static_cast<const io_uring_files_update *>(arg);
        capioFiles         = update != nullptr && hasCapioFd(update->fds, count);
        break;
    }
    case IORING_REGISTER_FILES_UPDATE2: {
        const auto *update = static_cast<const io_uring_rsrc_update2 *>(arg);
        capioFiles         = update != nullptr && hasCapioFd(update->data, update->nr);
        break;
    }
    case IORING_REGISTER_RING_FDS: // enter must receive CAPIO's ring fd
    case IORING_UNREGISTER_RING_FDS:
        refused = true;
        break;
    default:
        break;
    }
    if (capioFiles) {
        throw CapioUnimplementedException("io_uring_register of a CAPIO file");
    }
    if (refused) {
        LOG("register opcode %u refused", opcode);
        return -EOPNOTSUPP;
    }

    const long r = syscall_no_intercept(SYS_io_uring_register, ring->kernel.fd, opcode, arg, count);
    if (r < 0) {
        return r;
    }
    if (opcode == IORING_REGISTER_EVENTFD || opcode == IORING_REGISTER_EVENTFD_ASYNC) {
        ring->eventfd      = *static_cast<const int *>(arg);
        ring->eventfdAsync = opcode == IORING_REGISTER_EVENTFD_ASYNC;
    } else if (opcode == IORING_UNREGISTER_EVENTFD) {
        ring->eventfd = -1;
    }
    return r;
}

#endif // CAPIO_HAS_IO_URING

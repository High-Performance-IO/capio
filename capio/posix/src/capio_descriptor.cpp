/**
 * @file capio_descriptor.cpp
 * @brief Implementation of CapioDescriptor for dup, dup2, dup3, and fcntl system calls.
 */

#include "handlers/capio_descriptor.hpp"

#include "common/constants.hpp"
#include "utils/cache.hpp"
#include "utils/client_requests.hpp"
#include "utils/common.hpp"
#include "utils/process_state.hpp"
#include "utils/thread_context.hpp"

#include "common/syscall.hpp"
#include "utils/kernel.hpp"
#include "utils/types.hpp"
#include <fcntl.h>
#include <string>
#include <unordered_map>

CPResult_t CapioDescriptor::dupOnto(const int fd, const int fd2, const int flags,
                                    const bool is_dup3) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%d, fd2=%d, flags=%X)", fd, fd2, flags);
    const bool fd_is_capio  = fd_table->contains(fd);
    const bool fd2_is_capio = fd_table->contains(fd2);
    // The server knows the files only: not a ring, which the descriptors of the table also hold
    const bool fd_is_file   = fd_table->isFile(fd);
    const bool fd2_is_file  = fd_table->isFile(fd2);
    if (fd == fd2 || (!fd_is_capio && !fd2_is_capio)) {
        return CAPIO_TO_KERNEL; // fd == fd2: the kernel neither copies nor closes
    }
    bool replaced = false;
    long error    = 0;
    if (fd2_is_capio && Kernel::fcntl(fd, F_GETFD) >= 0) { // else nothing closes
        replaced = true;
        MEMORY_MODE({
            cache->flushWrites();
            cache->flushReads();
        })
        FS_MODE({ error = process_state->flushFd(fd2); })
    }
    // Kernel::dup2 is dup3 with no flags where the architecture has no dup2
    const long res = is_dup3 ? Kernel::dup3(fd, fd2, flags) : Kernel::dup2(fd, fd2);
    if (res < 0) {
        return res;
    }
    if (fd2_is_capio) {
        fd_table->remove(fd2);
        if (replaced && fd2_is_file) {
            client_requests->close(fd2, error);
        }
    }
    if (fd_is_capio) {
        fd_table->dup(fd, fd2, (flags & O_CLOEXEC) == O_CLOEXEC);
        if (fd_is_file) {
            client_requests->dup(fd, fd2);
        }
    }
    return res;
}

std::unordered_map<std::string, uint64_t> &CapioDescriptor::rwHints() {
    static std::unordered_map<std::string, uint64_t> hints;
    return hints;
}

long CapioDescriptor::fcntlDupFd(int fd, int min_fd, bool is_cloexec) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%d, min_fd=%d, is_cloexec=%d)", fd, min_fd,
              is_cloexec);
    const long res = Kernel::fcntl(fd, is_cloexec ? F_DUPFD_CLOEXEC : F_DUPFD, min_fd);
    if (res < 0) {
        return res;
    }
    fd_table->dup(fd, static_cast<int>(res), is_cloexec);
    if (fd_table->isFile(fd)) {
        client_requests->dup(fd, static_cast<int>(res));
    }
    return res;
}

long CapioDescriptor::fcntlLock(int fd, int cmd, struct flock *lock) {
    if (lock == nullptr) {
        return -EFAULT;
    }
    if (lock->l_whence != SEEK_SET && lock->l_whence != SEEK_CUR && lock->l_whence != SEEK_END) {
        return -EINVAL;
    }
    bool get = cmd == F_GETLK;
#ifdef F_OFD_GETLK
    get            = get || cmd == F_OFD_GETLK;
    const bool ofd = cmd == F_OFD_GETLK || cmd == F_OFD_SETLK || cmd == F_OFD_SETLKW;
    if (ofd && lock->l_pid != 0) {
        return -EINVAL;
    }
#endif
    const int access = fd_table->flags(fd) & O_ACCMODE;
    switch (lock->l_type) {
    case F_RDLCK:
        if (!get && access == O_WRONLY) {
            return -EBADF;
        }
        break;
    case F_WRLCK:
        if (!get && access == O_RDONLY) {
            return -EBADF;
        }
        break;
    case F_UNLCK:
        if (get) {
            return -EINVAL;
        }
        break;
    default:
        return -EINVAL;
    }
    if (get) {
        lock->l_type = F_UNLCK;
    }
    return 0;
}

CPResult_t CapioDescriptor::dup(const int fd) {

    START_LOG(ThreadContext::currentTid(), "call(fd=%d)", fd);

    if (fd_table->contains(fd)) {
        // A file has no descriptor of its own in the memory variant: the copy is a placeholder.
        // Another object (a ring) is a real descriptor, which the kernel copies
        const bool is_file = fd_table->isFile(fd);
        bool kernel_copy   = !is_file;
        FS_MODE({ kernel_copy = true; })
        long res;
        if (kernel_copy) {
            res = Kernel::dup(fd);
        } else {
            res = open("/dev/null", O_WRONLY);
            if (res == -1) {
                return -errno;
            }
        }
        if (res < 0) {
            return res;
        }
        fd_table->dup(fd, static_cast<int>(res), false);
        if (is_file) {
            client_requests->dup(fd, static_cast<int>(res));
        }
        return res;
    }
    return CAPIO_TO_KERNEL;
}

CPResult_t CapioDescriptor::fcntl(const int fd, const int cmd, const long arg) {

    START_LOG(ThreadContext::currentTid(), "call(fd=%d, cmd=%d, arg=%ld)", fd, cmd, arg);

    if (!fd_table->contains(fd)) {
        return CAPIO_TO_KERNEL;
    }

    FS_MODE({
        // A real descriptor: the kernel runs it, and CAPIO tracks the copies and close-on-exec
        if (cmd == F_DUPFD || cmd == F_DUPFD_CLOEXEC) {
            return CapioDescriptor::fcntlDupFd(fd, static_cast<int>(arg), cmd == F_DUPFD_CLOEXEC);
        }
        if (cmd == F_SETFD) {
            const long res = Kernel::fcntl(fd, cmd, arg);
            if (res == 0) {
                fd_table->setCloexec(fd, (arg & FD_CLOEXEC) == FD_CLOEXEC);
            }
            return res;
        }
        return CAPIO_TO_KERNEL;
    })

    switch (cmd) {
    case F_DUPFD:
        return CapioDescriptor::fcntlDupFd(fd, static_cast<int>(arg), false);

    case F_DUPFD_CLOEXEC:
        return CapioDescriptor::fcntlDupFd(fd, static_cast<int>(arg), true);

    case F_GETFD:
        return fd_table->cloexec(fd) ? FD_CLOEXEC : 0;

    case F_SETFD: {
        // The kernel too, which then closes the descriptor at an exec
        const long res = Kernel::fcntl(fd, cmd, arg);
        if (res == 0) {
            fd_table->setCloexec(fd, (arg & FD_CLOEXEC) == FD_CLOEXEC);
        }
        return res;
    }

    case F_GETFL:
        return fd_table->flags(fd);

    case F_SETFL:
        fd_table->setFlags(fd, (fd_table->flags(fd) & ~setflMask) |
                                   (static_cast<int>(arg) & setflMask));
        return 0;

    case F_GETLK:
    case F_SETLK:
    case F_SETLKW:
#ifdef F_OFD_GETLK
    case F_OFD_GETLK:
    case F_OFD_SETLK:
    case F_OFD_SETLKW:
#endif
        return CapioDescriptor::fcntlLock(fd, cmd, reinterpret_cast<struct flock *>(arg));

    // Signal-driven I/O: the owner and the signal are kept on the descriptor of /dev/null, which
    // stores them as for any file. No signal is ever sent for a CAPIO file.
    case F_GETOWN:
    case F_SETOWN:
#ifdef F_GETSIG
    case F_GETSIG:
    case F_SETSIG:
#endif
#ifdef F_GETOWN_EX
    case F_GETOWN_EX:
    case F_SETOWN_EX:
#endif
        return Kernel::fcntl(fd, cmd, arg);

#ifdef F_GETLEASE
    // A lease needs the kernel to tell its holder when another process opens the file, which
    // CAPIO cannot do: no lease is held, and asking for one fails as if the file were open
    // elsewhere.
    case F_GETLEASE:
        return F_UNLCK;

    case F_SETLEASE:
        if (arg == F_UNLCK) {
            return 0;
        }
        return arg == F_RDLCK || arg == F_WRLCK ? -EAGAIN : -EINVAL;
#endif

#ifdef F_NOTIFY
    // Directory notifications: CAPIO sends none, so only removing them succeeds.
    case F_NOTIFY:
        if ((fd_table->flags(fd) & O_DIRECTORY) != O_DIRECTORY) {
            return -ENOTDIR;
        }
        return arg == 0 ? 0 : -EINVAL;
#endif

#ifdef F_DUPFD_QUERY
    // Whether arg refers to the same open file description: dup'd CAPIO descriptors share their
    // offset.
    case F_DUPFD_QUERY: {
        const auto other = static_cast<int>(arg);
        if (fd_table->contains(other)) {
            // Only files have an offset to share
            return fd_table->isFile(fd) && fd_table->isFile(other) &&
                           fd_table->sharesOffset(fd, other)
                       ? 1
                       : 0;
        }
        return Kernel::fcntl(other, F_GETFD) < 0 ? -EBADF : 0;
    }
#endif

#ifdef F_GETPIPE_SZ
    // A CAPIO file is not a pipe: the kernel answers EBADF for a regular file.
    case F_GETPIPE_SZ:
    case F_SETPIPE_SZ:
        return -EBADF;
#endif

#ifdef F_ADD_SEALS
    // Seals exist only on memfd and shmem files.
    case F_ADD_SEALS:
    case F_GET_SEALS:
        return -EINVAL;
#endif

#ifdef F_GET_RW_HINT
    case F_GET_RW_HINT:
    case F_SET_RW_HINT: {
        auto *hint = reinterpret_cast<uint64_t *>(arg);
        if (hint == nullptr) {
            return -EFAULT;
        }
        const auto found = fd_table->findPath(fd);
        if (!found) {
            return CAPIO_TO_KERNEL; // not a file: the hint is the kernel's
        }
        const std::string &path = *found;
        if (cmd == F_GET_RW_HINT) {
            const auto it = CapioDescriptor::rwHints().find(path);
            *hint = it == CapioDescriptor::rwHints().end() ? RWH_WRITE_LIFE_NOT_SET : it->second;
        } else if (*hint > RWH_WRITE_LIFE_EXTREME) {
            return -EINVAL;
        } else {
            CapioDescriptor::rwHints()[path] = *hint;
        }
        return 0;
    }
#endif

    // Anything else, F_CREATED_QUERY among them, is answered as a kernel that does not know it.
    default:
        LOG("fcntl with cmd %d is not supported on CAPIO files", cmd);
        return -EINVAL;
    }
}

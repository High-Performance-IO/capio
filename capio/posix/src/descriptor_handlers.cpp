#include "handlers/descriptor_handlers.hpp"

#include "utils/cache.hpp"
#include "utils/common.hpp"
#include "utils/data.hpp"
#include "utils/filesystem.hpp"
#include "utils/requests.hpp"
#include "utils/tid.hpp"
#include "utils/umask.hpp"

#include "common/syscall.hpp"
#include "utils/types.hpp"
#include <fcntl.h>
#include <string>
#include <unordered_map>

CPResult_t DescriptorHandlers::capio_dup_onto(const long tid, const int fd, const int fd2,
                                              const int flags, const bool is_dup3) {
    START_LOG(tid, "call(fd=%d, fd2=%d, flags=%X)", fd, fd2, flags);
    const bool fd_is_capio  = fd_table->contains(fd);
    const bool fd2_is_capio = fd_table->contains(fd2);
    if (fd == fd2 || (!fd_is_capio && !fd2_is_capio)) {
        return CAPIO_TO_KERNEL; // fd == fd2: the kernel neither copies nor closes
    }
    bool replaced = false;
    long error    = 0;
    if (fd2_is_capio && syscall_no_intercept(SYS_fcntl, fd, F_GETFD) >= 0) { // else nothing closes
        replaced = true;
        MEMORY_MODE({
            write_cache->flush();
            read_cache->flush();
        })
        FS_MODE({ error = flush_capio_fd(fd2); })
    }
#ifdef SYS_dup2
    const long res = is_dup3 ? syscall_no_intercept(SYS_dup3, fd, fd2, flags)
                             : syscall_no_intercept(SYS_dup2, fd, fd2);
#else
    const long res = syscall_no_intercept(SYS_dup3, fd, fd2, flags);
#endif
    if (res < 0) {
        return res;
    }
    if (fd2_is_capio) {
        fd_table->remove(fd2);
        if (replaced) {
            close_request(fd2, tid, error);
        }
    }
    if (fd_is_capio) {
        fd_table->dup(fd, fd2, (flags & O_CLOEXEC) == O_CLOEXEC);
        dup_request(fd, fd2, tid);
    }
    return res;
}

std::unordered_map<std::string, uint64_t> &DescriptorHandlers::capio_rw_hints() {
    static std::unordered_map<std::string, uint64_t> hints;
    return hints;
}

long DescriptorHandlers::capio_fcntl_dupfd(long tid, int fd, int min_fd, bool is_cloexec) {
    START_LOG(tid, "call(fd=%d, min_fd=%d, is_cloexec=%d)", fd, min_fd, is_cloexec);
    const long res =
        syscall_no_intercept(SYS_fcntl, fd, is_cloexec ? F_DUPFD_CLOEXEC : F_DUPFD, min_fd);
    if (res < 0) {
        return res;
    }
    fd_table->dup(fd, static_cast<int>(res), is_cloexec);
    dup_request(fd, static_cast<int>(res), tid);
    return res;
}

long DescriptorHandlers::capio_fcntl_lock(int fd, int cmd, struct flock *lock) {
    if (lock == nullptr) {
        return -EFAULT;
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

CPResult_t DescriptorHandlers::capio_dup(const int fd) {

    START_LOG(capio_tid(), "call(fd=%d)", fd);

    if (fd_table->contains(fd)) {
        int res;
        MEMORY_MODE({
            res = open("/dev/null", O_WRONLY);
            if (res == -1) {
                return -errno;
            }
        })
        FS_MODE({
            res = static_cast<int>(syscall_no_intercept(SYS_dup, fd));
            if (res < 0) {
                return res;
            }
        })
        fd_table->dup(fd, res, false);
        dup_request(fd, res, capio_tid());

        return res;
    }
    return CAPIO_TO_KERNEL;
}

CPResult_t DescriptorHandlers::capio_fcntl(const int fd, const int cmd, const long arg) {

    START_LOG(capio_tid(), "call(fd=%d, cmd=%d, arg=%ld)", fd, cmd, arg);

    if (!fd_table->contains(fd)) {
        return CAPIO_TO_KERNEL;
    }

    FS_MODE({
        // A real descriptor: the kernel runs it, and CAPIO tracks the copies and close-on-exec
        if (cmd == F_DUPFD || cmd == F_DUPFD_CLOEXEC) {
            return DescriptorHandlers::capio_fcntl_dupfd(capio_tid(), fd, static_cast<int>(arg),
                                                         cmd == F_DUPFD_CLOEXEC);
        }
        if (cmd == F_SETFD) {
            const long res = syscall_no_intercept(SYS_fcntl, fd, cmd, arg);
            if (res == 0) {
                fd_table->setCloexec(fd, (arg & FD_CLOEXEC) == FD_CLOEXEC);
            }
            return res;
        }
        return CAPIO_TO_KERNEL;
    })

    switch (cmd) {
    case F_DUPFD:
        return DescriptorHandlers::capio_fcntl_dupfd(capio_tid(), fd, static_cast<int>(arg), false);

    case F_DUPFD_CLOEXEC:
        return DescriptorHandlers::capio_fcntl_dupfd(capio_tid(), fd, static_cast<int>(arg), true);

    case F_GETFD:
        return fd_table->cloexec(fd) ? FD_CLOEXEC : 0;

    case F_SETFD: {
        // The kernel too, which then closes the descriptor at an exec
        const long res = syscall_no_intercept(SYS_fcntl, fd, cmd, arg);
        if (res == 0) {
            fd_table->setCloexec(fd, (arg & FD_CLOEXEC) == FD_CLOEXEC);
        }
        return res;
    }

    case F_GETFL:
        return fd_table->flags(fd);

    case F_SETFL:
        fd_table->setFlags(fd, (fd_table->flags(fd) & ~SETFL_MASK) |
                                   (static_cast<int>(arg) & SETFL_MASK));
        return 0;

    case F_GETLK:
    case F_SETLK:
    case F_SETLKW:
#ifdef F_OFD_GETLK
    case F_OFD_GETLK:
    case F_OFD_SETLK:
    case F_OFD_SETLKW:
#endif
        return DescriptorHandlers::capio_fcntl_lock(fd, cmd, reinterpret_cast<struct flock *>(arg));

    // Signal-driven I/O: the owner and the signal are kept on the descriptor of /dev/null, which
    // stores them as for any file. No signal is ever sent for a CAPIO file.
    case F_GETOWN:
    case F_SETOWN:
    case F_GETSIG:
    case F_SETSIG:
#ifdef F_GETOWN_EX
    case F_GETOWN_EX:
    case F_SETOWN_EX:
#endif
        return syscall_no_intercept(SYS_fcntl, fd, cmd, arg);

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

    // Directory notifications: CAPIO sends none, so only removing them succeeds.
    case F_NOTIFY:
        if ((fd_table->flags(fd) & O_DIRECTORY) != O_DIRECTORY) {
            return -ENOTDIR;
        }
        return arg == 0 ? 0 : -EINVAL;

#ifdef F_DUPFD_QUERY
    // Whether @arg refers to the same open file description: dup'd CAPIO descriptors share their
    // offset.
    case F_DUPFD_QUERY: {
        const auto other = static_cast<int>(arg);
        if (fd_table->contains(other)) {
            return fd_table->sharesOffset(fd, other) ? 1 : 0;
        }
        return syscall_no_intercept(SYS_fcntl, other, F_GETFD) < 0 ? -EBADF : 0;
    }
#endif

    // A CAPIO file is not a pipe: the kernel answers EBADF for a regular file.
    case F_GETPIPE_SZ:
    case F_SETPIPE_SZ:
        return -EBADF;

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
        const std::string &path = fd_table->path(fd);
        if (cmd == F_GET_RW_HINT) {
            const auto it = DescriptorHandlers::capio_rw_hints().find(path);
            *hint = it == DescriptorHandlers::capio_rw_hints().end() ? RWH_WRITE_LIFE_NOT_SET
                                                                     : it->second;
        } else if (*hint > RWH_WRITE_LIFE_EXTREME) {
            return -EINVAL;
        } else {
            DescriptorHandlers::capio_rw_hints()[path] = *hint;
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

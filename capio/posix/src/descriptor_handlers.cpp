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
#include <linux/close_range.h>
#include <string>
#include <unordered_map>
#include <vector>

#if defined(SYS_dup) || defined(SYS_dup2) || defined(SYS_dup3)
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
#endif

#if defined(SYS_fcntl)
std::unordered_map<std::string, uint64_t> &DescriptorHandlers::capio_rw_hints() {
    static std::unordered_map<std::string, uint64_t> hints;
    return hints;
}
#endif

#if defined(SYS_fcntl)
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
#endif

#if defined(SYS_fcntl)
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
#endif

#if defined(SYS_close)
#if defined(SYS_close)
CPResult_t DescriptorHandlers::capio_close(const int fd) {
    START_LOG(capio_tid(), "call(fd=%ld)", fd);

    if (!fd_table->contains(fd)) {
        return CAPIO_TO_KERNEL;
    }
    MEMORY_MODE({
        write_cache->flush();
        read_cache->flush(fd); // the number may be reused for another file
    })
    // The kernel closes first, then the server is told. FS variant: on NFS, close(2) is when the
    // data reaches the file server and when a full disk is reported, so the file must not be
    // committed before. The server does not count a close that failed. EINTR: Linux has closed it
    // anyway.
    return fd_table->close(fd, [fd](const long res) {
        close_request(fd, capio_tid(), res < 0 && res != -EINTR ? -res : 0);
    });
}
#endif
#endif

#if defined(SYS_close_range)
#if defined(SYS_close_range)
CPResult_t DescriptorHandlers::capio_close_range(const unsigned first, const unsigned last,
                                                 const unsigned flags) {
    START_LOG(capio_tid(), "call(first=%u, last=%u, flags=%u)", first, last, flags);

    std::vector<int> affected;
    for (const int fd : fd_table->fds()) {
        if (static_cast<unsigned>(fd) >= first && static_cast<unsigned>(fd) <= last) {
            affected.push_back(fd);
        }
    }
    if (affected.empty()) { // e.g. before an exec, on descriptors of the program: not CAPIO files
        return CAPIO_TO_KERNEL;
    }
    MEMORY_MODE({ throw CapioUnimplementedException("close_range"); })
    FS_MODE({
        // The kernel drops the errors of these closes: flushed first to get them
        const bool only_cloexec = (flags & CLOSE_RANGE_CLOEXEC) != 0;
        std::unordered_map<int, long> errors;
        if (!only_cloexec) {
            for (const int fd : affected) {
                errors.emplace(fd, flush_capio_fd(fd));
            }
        }
        return fd_table->closeRange(first, last, flags, [&errors](const int fd) {
            const auto error = errors.find(fd);
            close_request(fd, capio_tid(), error == errors.end() ? 0 : error->second);
        });
    })
}
#endif
#endif

#if defined(SYS_dup) || defined(SYS_dup2) || defined(SYS_dup3)
#if defined(SYS_dup) || defined(SYS_dup2) || defined(SYS_dup3)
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
#endif
#endif

#if defined(SYS_fcntl)
#if defined(SYS_fcntl)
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
        fd_table->setFlags(fd, (fd_table->flags(fd) & ~CAPIO_FCNTL_SETFL_MASK) |
                                   (static_cast<int>(arg) & CAPIO_FCNTL_SETFL_MASK));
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
#endif
#endif

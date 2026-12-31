/**
 * @file kernel_libc.cpp
 * @brief Non-interception implementation of `Kernel` backed by libc and direct `syscall(2)` calls.
 *
 * Compiled into `libcapio` and `libcapio_fs` in place of `capio/posix/src/kernel.cpp` so the
 * non-interception client libraries need nothing from `libsyscall_intercept`. Every method returns
 * the raw kernel result on success or a negated `errno` value on failure.
 */

#include "utils/kernel.hpp"

#include <cerrno>
#include <cstring>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "common/platform.hpp"

namespace {

/**
 * @brief Helper that translates libc `-1`/`errno` returns into raw `-errno` syscall results.
 */
class LibcResult {
  public:
    /**
     * @brief Translate a libc return value (`-1` with `errno`) into a raw syscall result
     * (`-errno`).
     * @param result Return value from a libc or `syscall(2)` call.
     * @return @p result on success, or `-errno` when @p result is `-1`.
     */
    static long translate(const long result) { return result == -1 ? -errno : result; }
};

} // namespace

long Kernel::openAt(const int dirfd, const char *path, const int flags, const mode_t mode) {
    return LibcResult::translate(::openat(dirfd, path, flags, mode));
}

long Kernel::close(const int fd) { return LibcResult::translate(::close(fd)); }

long Kernel::closeRange(const unsigned first, const unsigned last, const unsigned flags) {
#ifdef SYS_close_range
    return LibcResult::translate(::syscall(SYS_close_range, first, last, flags));
#else
    static_cast<void>(first);
    static_cast<void>(last);
    static_cast<void>(flags);
    return -ENOSYS;
#endif
}

long Kernel::dup(const int fd) { return LibcResult::translate(::dup(fd)); }

long Kernel::dup2(const int fd, const int fd2) { return LibcResult::translate(::dup2(fd, fd2)); }

long Kernel::dup3(const int fd, const int fd2, const int flags) {
#ifdef SYS_dup3
    return LibcResult::translate(::syscall(SYS_dup3, fd, fd2, flags));
#else
    if (fd == fd2) {
        return -EINVAL;
    }
    const long duplicated = LibcResult::translate(::dup2(fd, fd2));
    if (duplicated >= 0 && (flags & O_CLOEXEC) != 0) {
        if (::fcntl(fd2, F_SETFD, FD_CLOEXEC) == -1) {
            const int error = errno;
            ::close(fd2);
            return -error;
        }
    }
    return duplicated;
#endif
}

long Kernel::fcntl(const int fd, const int cmd, const long arg) {
    return LibcResult::translate(::fcntl(fd, cmd, arg));
}

long Kernel::lseek(const int fd, const off64_t offset, const int whence) {
    return LibcResult::translate(::lseek(fd, offset, whence));
}

long Kernel::read(const int fd, void *buffer, const size_t count) {
    return LibcResult::translate(::read(fd, buffer, count));
}

long Kernel::write(const int fd, const void *buffer, const size_t count) {
    return LibcResult::translate(::write(fd, buffer, count));
}

long Kernel::pread(const int fd, void *buffer, const size_t count, const off64_t offset) {
    return LibcResult::translate(::pread(fd, buffer, count, offset));
}

long Kernel::pwrite(const int fd, const void *buffer, const size_t count, const off64_t offset) {
    return LibcResult::translate(::pwrite(fd, buffer, count, offset));
}

long Kernel::ftruncate(const int fd, const off64_t length) {
    return LibcResult::translate(::ftruncate(fd, length));
}

long Kernel::fdatasync(const int fd) { return LibcResult::translate(::fdatasync(fd)); }

long Kernel::fstat(const int fd, struct stat *info) {
    return LibcResult::translate(::fstat(fd, info));
}

long Kernel::fstatAt(const int dirfd, const char *path, struct stat *info, const int flags) {
    return LibcResult::translate(::fstatat(dirfd, path, info, flags));
}

long Kernel::statx(const int dirfd, const char *path, const int flags, const unsigned mask,
                   struct statx *info) {
#ifdef SYS_statx
    return LibcResult::translate(::syscall(SYS_statx, dirfd, path, flags, mask, info));
#else
    static_cast<void>(dirfd);
    static_cast<void>(path);
    static_cast<void>(flags);
    static_cast<void>(mask);
    static_cast<void>(info);
    return -ENOSYS;
#endif
}

long Kernel::statfs(const char *path, struct statfs *info) {
    return LibcResult::translate(::statfs(path, info));
}

long Kernel::faccessAt(const int dirfd, const char *path, const int mode) {
    return LibcResult::translate(::faccessat(dirfd, path, mode, 0));
}

long Kernel::mkdirAt(const int dirfd, const char *path, const mode_t mode) {
    return LibcResult::translate(::mkdirat(dirfd, path, mode));
}

long Kernel::unlinkAt(const int dirfd, const char *path, const int flags) {
    return LibcResult::translate(::unlinkat(dirfd, path, flags));
}

long Kernel::renameAt2(const int olddirfd, const char *oldpath, const int newdirfd,
                       const char *newpath, const unsigned flags) {
#ifdef SYS_renameat2
    return LibcResult::translate(
        ::syscall(SYS_renameat2, olddirfd, oldpath, newdirfd, newpath, flags));
#else
    if (flags != 0) {
        return -ENOSYS;
    }
    return LibcResult::translate(::renameat(olddirfd, oldpath, newdirfd, newpath));
#endif
}

long Kernel::readlinkAt(const int dirfd, const char *path, char *buffer, const size_t size) {
    return LibcResult::translate(::readlinkat(dirfd, path, buffer, size));
}

long Kernel::chdir(const char *path) { return LibcResult::translate(::chdir(path)); }

long Kernel::fchdir(const int fd) { return LibcResult::translate(::fchdir(fd)); }

long Kernel::getcwd(char *buffer, const size_t size) {
    if (::getcwd(buffer, size) == nullptr) {
        return -errno;
    }
    return static_cast<long>(std::strlen(buffer) + 1);
}

long Kernel::mmap(void *address, const size_t length, const int protection, const int flags,
                  const int fd, const off64_t offset) {
    void *mapped = ::mmap(address, length, protection, flags, fd, offset);
    if (mapped == MAP_FAILED) {
        return -errno;
    }
    return reinterpret_cast<long>(mapped);
}

long Kernel::munmap(void *address, const size_t length) {
    return LibcResult::translate(::munmap(address, length));
}

long Kernel::getpid() { return static_cast<long>(::getpid()); }

long Kernel::getppid() { return static_cast<long>(::getppid()); }

// libcapio shares a single ClientRequests/ThreadContext per process, so its server-side client ID
// is the process ID. This keeps forkParent(child_pid) / CloneGate and exec snapshots aligned on
// platforms (such as macOS) where thread IDs differ from PIDs.
long Kernel::gettid() { return static_cast<long>(::getpid()); }

long Kernel::fork() { return LibcResult::translate(::fork()); }

long Kernel::umask(const mode_t mask) { return static_cast<long>(::umask(mask)); }

long Kernel::exitGroup(const int status) { ::_exit(status); }

long Kernel::fdPath(const int fd, char *buffer, const size_t size) {
    return Platform::fdPath(fd, buffer, size);
}

bool Kernel::isLastThread() { return Platform::isLastThread(); }

#ifdef CAPIO_HAS_IO_URING
long Kernel::ioUringSetup(const unsigned entries, io_uring_params *params) {
    return LibcResult::translate(::syscall(SYS_io_uring_setup, entries, params));
}

long Kernel::ioUringEnter(const int fd, const unsigned toSubmit, const unsigned minComplete,
                          const unsigned flags, const long arg, const long argSize) {
    return LibcResult::translate(
        ::syscall(SYS_io_uring_enter, fd, toSubmit, minComplete, flags, arg, argSize));
}

long Kernel::ioUringRegister(const int fd, const unsigned opcode, void *arg, const unsigned count) {
    return LibcResult::translate(::syscall(SYS_io_uring_register, fd, opcode, arg, count));
}
#endif

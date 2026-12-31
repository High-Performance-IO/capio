/**
 * @file kernel.cpp
 * @brief Linux implementation of `Kernel` invoking raw system calls via `syscall_no_intercept`.
 */
#include "utils/kernel.hpp"

#include <cerrno>
#include <cstdio>

#include <fcntl.h>
#include <libsyscall_intercept_hook_point.h>
#include <sys/stat.h>
#include <sys/syscall.h>

long Kernel::openAt(const int dirfd, const char *path, const int flags, const mode_t mode) {
    return syscall_no_intercept(SYS_openat, dirfd, path, flags, mode);
}

long Kernel::close(const int fd) { return syscall_no_intercept(SYS_close, fd); }

long Kernel::closeRange(const unsigned first, const unsigned last, const unsigned flags) {
#ifdef SYS_close_range
    return syscall_no_intercept(SYS_close_range, first, last, flags);
#else
    return -ENOSYS;
#endif
}

long Kernel::dup(const int fd) { return syscall_no_intercept(SYS_dup, fd); }

long Kernel::dup2(const int fd, const int fd2) {
#ifdef SYS_dup2
    return syscall_no_intercept(SYS_dup2, fd, fd2);
#else
    return syscall_no_intercept(SYS_dup3, fd, fd2, 0);
#endif
}

long Kernel::dup3(const int fd, const int fd2, const int flags) {
    return syscall_no_intercept(SYS_dup3, fd, fd2, flags);
}

long Kernel::fcntl(const int fd, const int cmd, const long arg) {
    return syscall_no_intercept(SYS_fcntl, fd, cmd, arg);
}

long Kernel::lseek(const int fd, const off64_t offset, const int whence) {
    return syscall_no_intercept(SYS_lseek, fd, offset, whence);
}

long Kernel::read(const int fd, void *buffer, const size_t count) {
    return syscall_no_intercept(SYS_read, fd, buffer, count);
}

long Kernel::write(const int fd, const void *buffer, const size_t count) {
    return syscall_no_intercept(SYS_write, fd, buffer, count);
}

long Kernel::pread(const int fd, void *buffer, const size_t count, const off64_t offset) {
    return syscall_no_intercept(SYS_pread64, fd, buffer, count, offset);
}

long Kernel::pwrite(const int fd, const void *buffer, const size_t count, const off64_t offset) {
    return syscall_no_intercept(SYS_pwrite64, fd, buffer, count, offset);
}

long Kernel::ftruncate(const int fd, const off64_t length) {
    return syscall_no_intercept(SYS_ftruncate, fd, length);
}

long Kernel::fdatasync(const int fd) { return syscall_no_intercept(SYS_fdatasync, fd); }

long Kernel::fstat(const int fd, struct stat *info) {
    return syscall_no_intercept(SYS_fstat, fd, info);
}

long Kernel::fstatAt(const int dirfd, const char *path, struct stat *info, const int flags) {
    return syscall_no_intercept(SYS_newfstatat, dirfd, path, info, flags);
}

long Kernel::statx(const int dirfd, const char *path, const int flags, const unsigned mask,
                   struct statx *info) {
#ifdef SYS_statx
    return syscall_no_intercept(SYS_statx, dirfd, path, flags, mask, info);
#else
    return -ENOSYS;
#endif
}

long Kernel::statfs(const char *path, struct statfs *info) {
    return syscall_no_intercept(SYS_statfs, path, info);
}

long Kernel::faccessAt(const int dirfd, const char *path, const int mode) {
    return syscall_no_intercept(SYS_faccessat, dirfd, path, mode);
}

long Kernel::mkdirAt(const int dirfd, const char *path, const mode_t mode) {
    return syscall_no_intercept(SYS_mkdirat, dirfd, path, mode);
}

long Kernel::unlinkAt(const int dirfd, const char *path, const int flags) {
    return syscall_no_intercept(SYS_unlinkat, dirfd, path, flags);
}

long Kernel::renameAt2(const int olddirfd, const char *oldpath, const int newdirfd,
                       const char *newpath, const unsigned flags) {
    return syscall_no_intercept(SYS_renameat2, olddirfd, oldpath, newdirfd, newpath, flags);
}

long Kernel::readlinkAt(const int dirfd, const char *path, char *buffer, const size_t size) {
    return syscall_no_intercept(SYS_readlinkat, dirfd, path, buffer, size);
}

long Kernel::chdir(const char *path) { return syscall_no_intercept(SYS_chdir, path); }

long Kernel::fchdir(const int fd) { return syscall_no_intercept(SYS_fchdir, fd); }

long Kernel::getcwd(char *buffer, const size_t size) {
    return syscall_no_intercept(SYS_getcwd, buffer, size);
}

long Kernel::mmap(void *address, const size_t length, const int protection, const int flags,
                  const int fd, const off64_t offset) {
    return syscall_no_intercept(SYS_mmap, address, length, protection, flags, fd, offset);
}

long Kernel::munmap(void *address, const size_t length) {
    return syscall_no_intercept(SYS_munmap, address, length);
}

long Kernel::getpid() { return syscall_no_intercept(SYS_getpid); }

long Kernel::getppid() { return syscall_no_intercept(SYS_getppid); }

long Kernel::gettid() { return syscall_no_intercept(SYS_gettid); }

long Kernel::fork() {
#ifdef SYS_fork
    return syscall_no_intercept(SYS_fork);
#else
    return -ENOSYS;
#endif
}

long Kernel::umask(const mode_t mask) { return syscall_no_intercept(SYS_umask, mask); }

long Kernel::exitGroup(const int status) { return syscall_no_intercept(SYS_exit_group, status); }

long Kernel::fdPath(const int fd, char *buffer, const size_t size) {
    if (buffer == nullptr || size == 0) {
        return -EINVAL;
    }
    char proclnk[64];
    std::snprintf(proclnk, sizeof(proclnk), "/proc/self/fd/%d", fd);
    const long len = Kernel::readlinkAt(AT_FDCWD, proclnk, buffer, size - 1);
    if (len < 0) {
        return len;
    }
    buffer[len] = '\0';
    return len;
}

bool Kernel::isLastThread() {
    struct stat tasks{};
    // a directory has a link for each subdirectory, plus two
    return Kernel::fstatAt(AT_FDCWD, "/proc/self/task", &tasks, 0) == 0 && tasks.st_nlink <= 3;
}

#ifdef CAPIO_HAS_IO_URING
long Kernel::ioUringSetup(const unsigned entries, io_uring_params *params) {
    return syscall_no_intercept(SYS_io_uring_setup, entries, params);
}

long Kernel::ioUringEnter(const int fd, const unsigned toSubmit, const unsigned minComplete,
                          const unsigned flags, const long arg, const long argSize) {
    return syscall_no_intercept(SYS_io_uring_enter, fd, toSubmit, minComplete, flags, arg, argSize);
}

long Kernel::ioUringRegister(const int fd, const unsigned opcode, void *arg, const unsigned count) {
    return syscall_no_intercept(SYS_io_uring_register, fd, opcode, arg, count);
}
#endif

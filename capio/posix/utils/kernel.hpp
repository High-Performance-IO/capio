/**
 * @file kernel.hpp
 * @brief Non-intercepted direct kernel system call wrappers (`Kernel`) used internally by
 * `capio/posix`.
 */
#ifndef CAPIO_POSIX_UTILS_KERNEL_HPP
#define CAPIO_POSIX_UTILS_KERNEL_HPP

#include <cstddef>

#include <sys/stat.h>
#include <sys/types.h>

#include "common/constants.hpp"

struct statfs;
struct statx;
#ifdef CAPIO_HAS_IO_URING
struct io_uring_params;
#endif

/**
 * @brief Direct, non-intercepted kernel system call interface for `capio/posix`.
 *
 * Used by POSIX handlers when delegating operations to the kernel (for example in the FS variant
 * or when managing `/dev/null` backing descriptors) and by internal state management
 * (`ProcessState`, `FileDescriptorTable`, `ThreadContext`, `PathResolver`). Calling these members
 * instead of libc wrappers prevents re-entering `libsyscall_intercept`'s hook.
 *
 * Each static member invokes the corresponding Linux system call via `syscall_no_intercept()` in
 * `src/kernel.cpp` and returns its raw kernel result (non-negative value on success, or negated
 * errno on failure). Environments that run handlers without syscall interception (such as PyCAPIO
 * on macOS) substitute their own implementation file for this class.
 */
class Kernel {
  public:
    /**
     * @brief Invoke `openat(2)` without interception.
     *
     * @param dirfd Directory file descriptor for relative @p path, or `AT_FDCWD`.
     * @param path Path of the file to open.
     * @param flags `O_*` open flags.
     * @param mode Permission bits used when creating a new file.
     * @return New file descriptor on success, or negated errno on failure.
     */
    static long openAt(int dirfd, const char *path, int flags, mode_t mode = 0);

    /**
     * @brief Invoke `close(2)` without interception.
     *
     * @param fd Descriptor to close.
     * @return `0` on success, or negated errno on failure.
     */
    static long close(int fd);

    /**
     * @brief Invoke `close_range(2)` without interception.
     *
     * Returns `-ENOSYS` when `SYS_close_range` is not defined by the kernel headers.
     *
     * @param first First descriptor number in the range (inclusive).
     * @param last Last descriptor number in the range (inclusive).
     * @param flags `CLOSE_RANGE_*` flags.
     * @return `0` on success, or negated errno on failure (`-ENOSYS` if unavailable).
     */
    static long closeRange(unsigned first, unsigned last, unsigned flags);

    /**
     * @brief Invoke `dup(2)` without interception.
     *
     * @param fd Descriptor to duplicate.
     * @return New descriptor number on success, or negated errno on failure.
     */
    static long dup(int fd);

    /**
     * @brief Invoke `dup2(2)` without interception, falling back to `dup3(fd, fd2, 0)` on
     * architectures without `SYS_dup2` (such as aarch64).
     *
     * @param fd Descriptor to duplicate.
     * @param fd2 Target descriptor number.
     * @return @p fd2 on success, or negated errno on failure.
     */
    static long dup2(int fd, int fd2);

    /**
     * @brief Invoke `dup3(2)` without interception.
     *
     * @param fd Descriptor to duplicate.
     * @param fd2 Target descriptor number.
     * @param flags `O_CLOEXEC` or `0`.
     * @return @p fd2 on success, or negated errno on failure.
     */
    static long dup3(int fd, int fd2, int flags);

    /**
     * @brief Invoke `fcntl(2)` without interception.
     *
     * @param fd Descriptor to operate on.
     * @param cmd `F_*` control command.
     * @param arg Optional command argument.
     * @return Command-dependent value on success, or negated errno on failure.
     */
    static long fcntl(int fd, int cmd, long arg = 0);

    /**
     * @brief Invoke `lseek(2)` without interception.
     *
     * @param fd Descriptor whose offset is repositioned.
     * @param offset Offset relative to @p whence.
     * @param whence `SEEK_*` origin.
     * @return Resulting byte offset on success, or negated errno on failure.
     */
    static long lseek(int fd, off64_t offset, int whence);

    /**
     * @brief Invoke `read(2)` without interception.
     *
     * @param fd Descriptor to read from.
     * @param buffer Destination buffer.
     * @param count Maximum number of bytes to read.
     * @return Number of bytes read on success, or negated errno on failure.
     */
    static long read(int fd, void *buffer, size_t count);

    /**
     * @brief Invoke `write(2)` without interception.
     *
     * @param fd Descriptor to write to.
     * @param buffer Source buffer.
     * @param count Number of bytes to write.
     * @return Number of bytes written on success, or negated errno on failure.
     */
    static long write(int fd, const void *buffer, size_t count);

    /**
     * @brief Invoke `pread64(2)` without interception.
     *
     * @param fd Descriptor to read from.
     * @param buffer Destination buffer.
     * @param count Maximum number of bytes to read.
     * @param offset File offset to read from without modifying the descriptor offset.
     * @return Number of bytes read on success, or negated errno on failure.
     */
    static long pread(int fd, void *buffer, size_t count, off64_t offset);

    /**
     * @brief Invoke `pwrite64(2)` without interception.
     *
     * @param fd Descriptor to write to.
     * @param buffer Source buffer.
     * @param count Number of bytes to write.
     * @param offset File offset to write at without modifying the descriptor offset.
     * @return Number of bytes written on success, or negated errno on failure.
     */
    static long pwrite(int fd, const void *buffer, size_t count, off64_t offset);

    /**
     * @brief Invoke `ftruncate(2)` without interception.
     *
     * @param fd Descriptor of the file to resize.
     * @param length New size of the file in bytes.
     * @return `0` on success, or negated errno on failure.
     */
    static long ftruncate(int fd, off64_t length);

    /**
     * @brief Invoke `fdatasync(2)` without interception.
     *
     * @param fd Descriptor of the file to flush.
     * @return `0` on success, or negated errno on failure.
     */
    static long fdatasync(int fd);

    /**
     * @brief Invoke `fstat(2)` without interception.
     *
     * @param fd Descriptor of the file to inspect.
     * @param info Output buffer receiving `struct stat` metadata.
     * @return `0` on success, or negated errno on failure.
     */
    static long fstat(int fd, struct stat *info);

    /**
     * @brief Invoke `newfstatat(2)` without interception.
     *
     * @param dirfd Directory file descriptor for relative @p path, or `AT_FDCWD`.
     * @param path Path of the file to inspect.
     * @param info Output buffer receiving `struct stat` metadata.
     * @param flags `AT_*` lookup flags.
     * @return `0` on success, or negated errno on failure.
     */
    static long fstatAt(int dirfd, const char *path, struct stat *info, int flags);

    /**
     * @brief Invoke `statx(2)` without interception.
     *
     * Returns `-ENOSYS` when `SYS_statx` is not defined by the kernel headers.
     *
     * @param dirfd Directory file descriptor for relative @p path, or `AT_FDCWD`.
     * @param path Path of the file to inspect.
     * @param flags `AT_*` lookup and synchronization flags.
     * @param mask `STATX_*` mask of requested fields.
     * @param info Output buffer receiving `struct statx` metadata.
     * @return `0` on success, or negated errno on failure (`-ENOSYS` if unavailable).
     */
    static long statx(int dirfd, const char *path, int flags, unsigned mask, struct statx *info);

    /**
     * @brief Invoke `statfs(2)` without interception.
     *
     * @param path Path to a file on the target file system.
     * @param info Output buffer receiving file-system statistics.
     * @return `0` on success, or negated errno on failure.
     */
    static long statfs(const char *path, struct statfs *info);

    /**
     * @brief Invoke `faccessat(2)` without interception.
     *
     * @param dirfd Directory file descriptor for relative @p path, or `AT_FDCWD`.
     * @param path Path of the file to check.
     * @param mode `F_OK`, or bitwise OR of `R_OK`, `W_OK`, and `X_OK`.
     * @return `0` on success, or negated errno on failure.
     */
    static long faccessAt(int dirfd, const char *path, int mode);

    /**
     * @brief Invoke `mkdirat(2)` without interception.
     *
     * @param dirfd Directory file descriptor for relative @p path, or `AT_FDCWD`.
     * @param path Path of the directory to create.
     * @param mode Permission bits for the new directory.
     * @return `0` on success, or negated errno on failure.
     */
    static long mkdirAt(int dirfd, const char *path, mode_t mode);

    /**
     * @brief Invoke `unlinkat(2)` without interception.
     *
     * @param dirfd Directory file descriptor for relative @p path, or `AT_FDCWD`.
     * @param path Path of the file or directory to remove.
     * @param flags `AT_REMOVEDIR` or `0`.
     * @return `0` on success, or negated errno on failure.
     */
    static long unlinkAt(int dirfd, const char *path, int flags);

    /**
     * @brief Invoke `renameat2(2)` without interception.
     *
     * @param olddirfd Directory file descriptor for relative @p oldpath, or `AT_FDCWD`.
     * @param oldpath Existing path to rename.
     * @param newdirfd Directory file descriptor for relative @p newpath, or `AT_FDCWD`.
     * @param newpath New target path.
     * @param flags `RENAME_*` flags.
     * @return `0` on success, or negated errno on failure.
     */
    static long renameAt2(int olddirfd, const char *oldpath, int newdirfd, const char *newpath,
                          unsigned flags);

    /**
     * @brief Invoke `readlinkat(2)` without interception.
     *
     * @param dirfd Directory file descriptor for relative @p path, or `AT_FDCWD`.
     * @param path Path of the symbolic link to read.
     * @param buffer Output buffer receiving the target path (not NUL-terminated).
     * @param size Capacity of @p buffer in bytes.
     * @return Number of bytes written to @p buffer on success, or negated errno on failure.
     */
    static long readlinkAt(int dirfd, const char *path, char *buffer, size_t size);

    /**
     * @brief Invoke `chdir(2)` without interception.
     *
     * @param path Path of the new current working directory.
     * @return `0` on success, or negated errno on failure.
     */
    static long chdir(const char *path);

    /**
     * @brief Invoke `fchdir(2)` without interception.
     *
     * @param fd Directory descriptor for the new current working directory.
     * @return `0` on success, or negated errno on failure.
     */
    static long fchdir(int fd);

    /**
     * @brief Invoke `getcwd(2)` without interception.
     *
     * @param buffer Output buffer receiving the NUL-terminated working directory path.
     * @param size Capacity of @p buffer in bytes.
     * @return Length of the path including the NUL terminator on success, or negated errno.
     */
    static long getcwd(char *buffer, size_t size);

    /**
     * @brief Invoke `mmap(2)` without interception.
     *
     * @param address Requested mapping address, or `nullptr`.
     * @param length Mapping length in bytes.
     * @param protection `PROT_*` memory protection flags.
     * @param flags `MAP_*` mapping flags.
     * @param fd Backing file descriptor, or `-1` for anonymous mappings.
     * @param offset Starting byte offset in @p fd.
     * @return Mapped address as `long` on success, or negated errno on failure.
     */
    static long mmap(void *address, size_t length, int protection, int flags, int fd,
                     off64_t offset);

    /**
     * @brief Invoke `munmap(2)` without interception.
     *
     * @param address Start address of the mapping to release.
     * @param length Length of the mapping in bytes.
     * @return `0` on success, or negated errno on failure.
     */
    static long munmap(void *address, size_t length);

    /**
     * @brief Invoke `getpid(2)` without interception.
     *
     * @return Process ID (TGID) of the calling process.
     */
    static long getpid();

    /**
     * @brief Invoke `getppid(2)` without interception.
     *
     * @return Process ID of the parent process.
     */
    static long getppid();

    /**
     * @brief Invoke `gettid(2)` without interception.
     *
     * Shared `capio/common` code also calls `Kernel::gettid()` via `common/syscall.hpp`, which
     * provides a matching server-side `Kernel::gettid()` backed by `syscall(SYS_gettid)` when
     * `__CAPIO_POSIX` is not defined.
     *
     * @return Kernel thread ID of the calling thread.
     */
    static long gettid();

    /**
     * @brief Invoke `fork(2)` without interception.
     *
     * Returns `-ENOSYS` on architectures without `SYS_fork` (such as aarch64).
     *
     * @return Child PID in the parent, `0` in the child, or negated errno on failure.
     */
    static long fork();

    /**
     * @brief Invoke `umask(2)` without interception.
     *
     * @param mask New file creation mode mask.
     * @return Previous umask value.
     */
    static long umask(mode_t mask);

    /**
     * @brief Invoke `exit_group(2)` without interception, terminating all threads in the process.
     *
     * @param status Process exit status code.
     * @return Does not return.
     */
    static long exitGroup(int status);

    /**
     * @brief Resolve an open file descriptor to its filesystem path without interception.
     *
     * Uses `/proc/self/fd/<fd>` via `Kernel::readlinkAt()` on Linux and `fcntl(F_GETPATH)` on
     * macOS.
     *
     * @param fd Open file descriptor.
     * @param buffer Output buffer receiving the NUL-terminated path.
     * @param size Size of @p buffer in bytes.
     * @return Path length on success, or negated errno on failure.
     */
    static long fdPath(int fd, char *buffer, size_t size);

    /**
     * @brief Report whether the calling thread is the last remaining thread in this process.
     *
     * @return `true` if the process has at most one live thread.
     */
    static bool isLastThread();

#ifdef CAPIO_HAS_IO_URING
    /**
     * @brief Invoke `io_uring_setup(2)` without interception.
     *
     * @param entries Requested submission queue size.
     * @param params Ring parameters structure updated by the kernel.
     * @return Ring file descriptor on success, or negated errno on failure.
     */
    static long ioUringSetup(unsigned entries, io_uring_params *params);

    /**
     * @brief Invoke `io_uring_enter(2)` without interception.
     *
     * @param fd Ring file descriptor.
     * @param toSubmit Number of SQEs to submit.
     * @param minComplete Minimum number of completions to wait for.
     * @param flags `IORING_ENTER_*` flags.
     * @param arg Pointer to signal mask or `io_uring_getevents_arg` (passed as raw register value).
     * @param argSize Size of @p arg in bytes.
     * @return Number of SQEs submitted/consumed on success, or negated errno on failure.
     */
    static long ioUringEnter(int fd, unsigned toSubmit, unsigned minComplete, unsigned flags,
                             long arg, long argSize);

    /**
     * @brief Invoke `io_uring_register(2)` without interception.
     *
     * @param fd Ring file descriptor.
     * @param opcode `IORING_REGISTER_*` operation code.
     * @param arg Operation-specific argument pointer.
     * @param count Number of elements referenced by @p arg.
     * @return Operation-specific result on success, or negated errno on failure.
     */
    static long ioUringRegister(int fd, unsigned opcode, void *arg, unsigned count);
#endif
};

#endif // CAPIO_POSIX_UTILS_KERNEL_HPP

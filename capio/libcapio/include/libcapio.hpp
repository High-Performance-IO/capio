/**
 * @file libcapio.hpp
 * @brief Public C++ API of `libcapio` / `libcapio_fs` for using CAPIO without syscall interception.
 *
 * Applications link against `libcapio` (memory streaming) or `libcapio_fs` (file-system streaming)
 * and call members of `CapioClient` directly instead of preloading `libcapio_posix*.so`. All
 * system-call methods accept standard POSIX/libc arguments and return the syscall result on success
 * or a negated `errno` value on failure.
 */

#ifndef CAPIO_LIBCAPIO_HPP
#define CAPIO_LIBCAPIO_HPP

#include <cstddef>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/uio.h>

struct statfs;
struct statx;

/**
 * @brief Exception thrown when a `CapioClient` call targets a CAPIO file with an operation that
 * the active streaming variant does not support.
 */
class CapioUnsupportedError final : public std::runtime_error {
  public:
    using std::runtime_error::runtime_error;
};

/**
 * @brief Non-interception CAPIO client facade for embedding CAPIO directly in a program.
 *
 * All threads of a process share one underlying CAPIO client connection serialized by an internal
 * mutex (safely replaced in forked children via `forkChild()`). Every POSIX method runs the
 * corresponding CAPIO handler when connected and falls back to the host OS via libc when
 * disconnected or when CAPIO returns `CAPIO_TO_KERNEL`.
 *
 * Because the host process does not intercept syscalls, `CapioClient` also enforces the rules
 * needed outside interception: resolving relative CAPIO paths before invoking handlers, positioning
 * `O_APPEND` descriptors at EOF after `open`/`openAt`, returning `-EXDEV` on cross-boundary
 * renames in memory mode, refusing to remove `CAPIO_DIR` itself (`-EBUSY` / `-EISDIR`), and
 * flushing memory files on `fsync`/`fdatasync`.
 */
class CapioClient {
  private:
    class State;

  public:
    // -------------------------------------------------------------------------
    // Lifecycle and introspection
    // -------------------------------------------------------------------------

    /**
     * @brief Report whether this library binary is the memory-streaming variant (`libcapio`).
     * @return `true` for `libcapio` (memory streaming), `false` for `libcapio_fs` (FS streaming).
     */
    static bool isMemoryVariant();

    /**
     * @brief Connect this process to the local `capio_server` using `CAPIO_DIR`, `CAPIO_APP_NAME`,
     * and `CAPIO_WORKFLOW_NAME` from the environment.
     *
     * Initializes `ProcessState`, `FileDescriptorTable` (restoring any post-`exec` descriptor
     * snapshot), and `ThreadContext`. Calling `connect()` when already connected is a no-op.
     */
    static void connect();

    /**
     * @brief Disconnect this process from `capio_server`, flushing caches and notifying exit.
     * @return The thread ID the server knew this process by, or `-1` if it was not connected or
     * was an unsettled forked child.
     */
    static long disconnect();

    /**
     * @brief Report whether this process currently has an active CAPIO client connection.
     * @return `true` between `connect()` and `disconnect()`, `false` otherwise.
     */
    static bool isConnected();

    /**
     * @brief Flush pending buffered writes in the client write cache to `capio_server`.
     */
    static void flush();

    /**
     * @brief Prepare the client immediately before calling `fork(2)`.
     *
     * Flushes pending writes and records clone state so the parent can announce the child via
     * `forkParent()`.
     */
    static void forkPrepare();

    /**
     * @brief Complete fork handling in the parent process after `fork(2)` returns.
     * @param child Child PID returned by `fork(2)` (negative values are ignored).
     */
    static void forkParent(pid_t child);

    /**
     * @brief Reset process-local mutex and defer client reconnection in the child after `fork(2)`.
     */
    static void forkChild();

    /**
     * @brief Return the canonicalized `CAPIO_DIR` root directory.
     * @return Reference to the resolved `CAPIO_DIR` path.
     */
    static const std::filesystem::path &capioDir();

    /**
     * @brief Resolve @p path against @p dirfd or the working directory if CAPIO handles it.
     *
     * Maps paths reached through a symlinked `CAPIO_DIR` to the canonical `capioDir()` and filters
     * out forbidden paths (`/proc/`, `/sys/`, CAPIO-CL token files).
     *
     * @param path Input path (absolute or relative).
     * @param dirfd Base directory descriptor for relative paths, or `AT_FDCWD`.
     * @return Canonical absolute path string if handled by CAPIO, or `std::nullopt` otherwise.
     */
    static std::optional<std::string> capioPath(const std::filesystem::path &path,
                                                int dirfd = AT_FDCWD);

    /**
     * @brief Check whether @p path (relative to @p dirfd) falls under CAPIO management.
     * @param path Input path.
     * @param dirfd Base directory descriptor for relative paths, or `AT_FDCWD`.
     * @return `true` if connected and `capioPath(path, dirfd)` has a value.
     */
    static bool isCapioPath(const std::filesystem::path &path, int dirfd = AT_FDCWD);

    /**
     * @brief Check whether @p fd refers to an open CAPIO file or directory.
     * @param fd File descriptor number.
     * @return `true` if connected and @p fd is tracked as a CAPIO file.
     */
    static bool isCapioFd(int fd);

    /**
     * @brief Return the path associated with a tracked CAPIO file descriptor.
     * @param fd File descriptor number.
     * @return Canonical path string if @p fd is a CAPIO file, or `std::nullopt` otherwise.
     */
    static std::optional<std::string> fdPath(int fd);

    // -------------------------------------------------------------------------
    // Open, close, and descriptor control
    // -------------------------------------------------------------------------

    /**
     * @brief Open or create a file relative to the current working directory.
     * @param pathname Path to open.
     * @param flags POSIX `O_*` open flags.
     * @param mode Permission bits when creating a file.
     * @return New file descriptor on success, or negated `errno` on failure.
     */
    static long open(const char *pathname, int flags, mode_t mode = 0);

    /**
     * @brief Open or create a file relative to @p dirfd.
     *
     * Resolves CAPIO paths before invoking `CapioOpen::openAt()` and seeks to EOF when `O_APPEND`
     * is set on an opened CAPIO descriptor.
     *
     * @param dirfd Directory descriptor or `AT_FDCWD`.
     * @param pathname Path to open.
     * @param flags POSIX `O_*` open flags.
     * @param mode Permission bits when creating a file.
     * @return New file descriptor on success, or negated `errno` on failure.
     */
    static long openAt(int dirfd, const char *pathname, int flags, mode_t mode = 0);

    /**
     * @brief Create and truncate a file (`O_CREAT | O_WRONLY | O_TRUNC`).
     * @param pathname Path to create.
     * @param mode Permission bits.
     * @return New file descriptor on success, or negated `errno` on failure.
     */
    static long creat(const char *pathname, mode_t mode);

    /**
     * @brief Close a file descriptor.
     * @param fd Descriptor to close.
     * @return `0` on success, or negated `errno` on failure.
     */
    static long close(int fd);

    /**
     * @brief Close or mark `O_CLOEXEC` a range of descriptors (`[first, last]`).
     * @param first First descriptor in range (inclusive).
     * @param last Last descriptor in range (inclusive).
     * @param flags `CLOSE_RANGE_*` flags.
     * @return `0` on success, or negated `errno` on failure.
     */
    static long closeRange(unsigned first, unsigned last, unsigned flags = 0);

    /**
     * @brief Duplicate @p fd to the lowest unused descriptor number.
     * @param fd Source descriptor.
     * @return New descriptor on success, or negated `errno` on failure.
     */
    static long dup(int fd);

    /**
     * @brief Duplicate @p oldfd onto @p newfd.
     * @param oldfd Source descriptor.
     * @param newfd Target descriptor number.
     * @return @p newfd on success, or negated `errno` on failure.
     */
    static long dup2(int oldfd, int newfd);

    /**
     * @brief Duplicate @p oldfd onto @p newfd with @p flags (`O_CLOEXEC`).
     * @param oldfd Source descriptor.
     * @param newfd Target descriptor number.
     * @param flags `O_CLOEXEC` or `0`.
     * @return @p newfd on success, or negated `errno` on failure.
     */
    static long dup3(int oldfd, int newfd, int flags);

    /**
     * @brief Perform a descriptor control command (`fcntl(2)`).
     * @param fd Target descriptor.
     * @param cmd `F_*` command.
     * @param arg Optional command argument.
     * @return Command result on success, or negated `errno` on failure.
     */
    static long fcntl(int fd, int cmd, long arg = 0);

    /**
     * @brief Perform a device/file control operation (`ioctl(2)`).
     * @param fd Target descriptor.
     * @param request `ioctl` request code.
     * @param arg Optional third argument.
     * @return Command result on success, or negated `errno` on failure.
     */
    static long ioctl(int fd, unsigned long request, long arg = 0);

    // -------------------------------------------------------------------------
    // Read, write, seek, sync, and in-kernel copy
    // -------------------------------------------------------------------------

    /**
     * @brief Read up to @p count bytes from @p fd into @p buf.
     * @param fd Descriptor to read from.
     * @param buf Destination buffer.
     * @param count Maximum bytes to read.
     * @return Bytes read (`0` at EOF), or negated `errno` on failure.
     */
    static long read(int fd, void *buf, size_t count);

    /**
     * @brief Read up to @p count bytes from @p fd at @p offset without changing the file offset.
     * @param fd Descriptor to read from.
     * @param buf Destination buffer.
     * @param count Maximum bytes to read.
     * @param offset File byte offset.
     * @return Bytes read (`0` at EOF), or negated `errno` on failure.
     * @throws CapioUnsupportedError If called on a CAPIO file in the memory variant.
     */
    static long pread(int fd, void *buf, size_t count, off_t offset);

    /**
     * @brief Scatter-read from @p fd into @p iov.
     * @param fd Descriptor to read from.
     * @param iov Array of `iovec` buffers.
     * @param iovcnt Number of entries in @p iov.
     * @return Total bytes read, or negated `errno` on failure.
     */
    static long readv(int fd, const struct iovec *iov, int iovcnt);

    /**
     * @brief Scatter-read from @p fd at @p offset into @p iov.
     * @param fd Descriptor to read from.
     * @param iov Array of `iovec` buffers.
     * @param iovcnt Number of entries in @p iov.
     * @param offset File byte offset.
     * @return Total bytes read, or negated `errno` on failure.
     * @throws CapioUnsupportedError If called on a CAPIO file in the memory variant.
     */
    static long preadv(int fd, const struct iovec *iov, int iovcnt, off_t offset);

    /**
     * @brief Write up to @p count bytes from @p buf to @p fd.
     * @param fd Descriptor to write to.
     * @param buf Source buffer.
     * @param count Number of bytes to write.
     * @return Bytes written, or negated `errno` on failure.
     */
    static long write(int fd, const void *buf, size_t count);

    /**
     * @brief Gather-write from @p iov to @p fd.
     * @param fd Descriptor to write to.
     * @param iov Array of `iovec` buffers.
     * @param iovcnt Number of entries in @p iov.
     * @return Total bytes written, or negated `errno` on failure.
     */
    static long writev(int fd, const struct iovec *iov, int iovcnt);

    /**
     * @brief Reposition the read/write offset of @p fd.
     * @param fd Target descriptor.
     * @param offset Byte offset relative to @p whence.
     * @param whence `SEEK_SET`, `SEEK_CUR`, `SEEK_END`, `SEEK_DATA`, or `SEEK_HOLE`.
     * @return New file offset, or negated `errno` on failure.
     */
    static long lseek(int fd, off_t offset, int whence);

    /**
     * @brief Flush buffered writes for @p fd (flushes cache in memory mode, calls `fsync(2)` else).
     * @param fd Target descriptor.
     * @return `0` on success, or negated `errno` on failure.
     */
    static long fsync(int fd);

    /**
     * @brief Flush data for @p fd (flushes cache in memory mode, calls `fdatasync(2)` otherwise).
     * @param fd Target descriptor.
     * @return `0` on success, or negated `errno` on failure.
     */
    static long fdatasync(int fd);

    /**
     * @brief Synchronize a byte range of @p fd (`sync_file_range(2)`).
     * @param fd Target descriptor.
     * @param offset Start offset.
     * @param nbytes Length in bytes.
     * @param flags `SYNC_FILE_RANGE_*` flags.
     * @return `0` on success, or negated `errno` on failure.
     * @throws CapioUnsupportedError In the memory variant when @p fd is a CAPIO file.
     */
    static long syncFileRange(int fd, off_t offset, off_t nbytes, unsigned flags);

    /**
     * @brief Copy @p len bytes between @p fd_in and @p fd_out (`copy_file_range(2)`).
     * @param fd_in Source descriptor.
     * @param off_in Optional pointer to source offset (updated on return).
     * @param fd_out Destination descriptor.
     * @param off_out Optional pointer to destination offset (updated on return).
     * @param len Maximum number of bytes to copy.
     * @param flags Copy flags (must be `0`).
     * @return Bytes copied, or negated `errno` on failure.
     */
    static long copyFileRange(int fd_in, off_t *off_in, int fd_out, off_t *off_out, size_t len,
                              unsigned flags = 0);

    /**
     * @brief Copy @p count bytes from @p in_fd to @p out_fd (`sendfile(2)`).
     * @param out_fd Destination descriptor.
     * @param in_fd Source descriptor.
     * @param offset Optional pointer to source offset.
     * @param count Maximum bytes to copy.
     * @return Bytes copied, or negated `errno` on failure.
     */
    static long sendfile(int out_fd, int in_fd, off_t *offset, size_t count);

    /**
     * @brief Splice @p len bytes between @p fd_in and @p fd_out (`splice(2)`).
     * @param fd_in Source descriptor.
     * @param off_in Optional pointer to source offset.
     * @param fd_out Destination descriptor.
     * @param off_out Optional pointer to destination offset.
     * @param len Maximum bytes to move.
     * @param flags `SPLICE_F_*` flags.
     * @return Bytes moved, or negated `errno` on failure.
     */
    static long splice(int fd_in, off_t *off_in, int fd_out, off_t *off_out, size_t len,
                       unsigned flags = 0);

    // -------------------------------------------------------------------------
    // Metadata, stat, and extended attributes
    // -------------------------------------------------------------------------

    /**
     * @brief Retrieve `struct stat` metadata for @p pathname, following symlinks.
     * @param pathname File path.
     * @param statbuf Output metadata structure.
     * @return `0` on success, or negated `errno` on failure.
     */
    static long stat(const char *pathname, struct stat *statbuf);

    /**
     * @brief Retrieve `struct stat` metadata for @p pathname without following final symlinks.
     * @param pathname File path.
     * @param statbuf Output metadata structure.
     * @return `0` on success, or negated `errno` on failure.
     */
    static long lstat(const char *pathname, struct stat *statbuf);

    /**
     * @brief Retrieve `struct stat` metadata for an open descriptor @p fd.
     * @param fd Open descriptor.
     * @param statbuf Output metadata structure.
     * @return `0` on success, or negated `errno` on failure.
     */
    static long fstat(int fd, struct stat *statbuf);

    /**
     * @brief Retrieve `struct stat` metadata for @p pathname relative to @p dirfd.
     * @param dirfd Base directory descriptor or `AT_FDCWD`.
     * @param pathname File path.
     * @param statbuf Output metadata structure.
     * @param flags `AT_*` lookup flags (e.g. `AT_SYMLINK_NOFOLLOW`, `AT_EMPTY_PATH`).
     * @return `0` on success, or negated `errno` on failure.
     */
    static long fstatAt(int dirfd, const char *pathname, struct stat *statbuf, int flags = 0);

    /**
     * @brief Retrieve extended `struct statx` metadata for @p pathname relative to @p dirfd.
     * @param dirfd Base directory descriptor or `AT_FDCWD`.
     * @param pathname File path.
     * @param flags `AT_*` flags.
     * @param mask `STATX_*` requested fields bitmask.
     * @param statxbuf Output `struct statx` buffer.
     * @return `0` on success, or negated `errno` on failure (`-ENOSYS` if unavailable).
     */
    static long statx(int dirfd, const char *pathname, int flags, unsigned mask,
                      struct statx *statxbuf);

    /**
     * @brief Retrieve filesystem statistics for an open descriptor @p fd.
     * @param fd Open descriptor.
     * @param buf Output `struct statfs` buffer.
     * @return `0` on success, or negated `errno` on failure.
     */
    static long fstatfs(int fd, struct statfs *buf);

    /**
     * @brief Check accessibility of @p pathname (`access(2)`).
     * @param pathname File path.
     * @param mode `F_OK`, `R_OK`, `W_OK`, `X_OK` mask.
     * @return `0` if accessible, or negated `errno` on failure.
     */
    static long access(const char *pathname, int mode);

    /**
     * @brief Check accessibility of @p pathname relative to @p dirfd (`faccessat(2)`).
     * @param dirfd Base directory descriptor or `AT_FDCWD`.
     * @param pathname File path.
     * @param mode `F_OK`, `R_OK`, `W_OK`, `X_OK` mask.
     * @param flags `AT_*` flags.
     * @return `0` if accessible, or negated `errno` on failure.
     */
    static long faccessAt(int dirfd, const char *pathname, int mode, int flags = 0);

    /**
     * @brief Change permission bits of @p pathname (`chmod(2)`).
     * @param pathname File path.
     * @param mode New permission bits.
     * @return `0` on success, or negated `errno` on failure.
     */
    static long chmod(const char *pathname, mode_t mode);

    /**
     * @brief Change permission bits of open descriptor @p fd (`fchmod(2)`).
     * @param fd Open descriptor.
     * @param mode New permission bits.
     * @return `0` on success, or negated `errno` on failure.
     */
    static long fchmod(int fd, mode_t mode);

    /**
     * @brief Change permission bits of @p pathname relative to @p dirfd (`fchmodat(2)`).
     * @param dirfd Base directory descriptor or `AT_FDCWD`.
     * @param pathname File path.
     * @param mode New permission bits.
     * @param flags `AT_*` flags.
     * @return `0` on success, or negated `errno` on failure.
     */
    static long fchmodAt(int dirfd, const char *pathname, mode_t mode, int flags = 0);

    /**
     * @brief Change owner and group of @p pathname (`chown(2)`).
     * @param pathname File path.
     * @param owner New user ID (or `-1` to leave unchanged).
     * @param group New group ID (or `-1` to leave unchanged).
     * @return `0` on success, or negated `errno` on failure.
     */
    static long chown(const char *pathname, uid_t owner, gid_t group);

    /**
     * @brief Change owner and group of open descriptor @p fd (`fchown(2)`).
     * @param fd Open descriptor.
     * @param owner New user ID (or `-1` to leave unchanged).
     * @param group New group ID (or `-1` to leave unchanged).
     * @return `0` on success, or negated `errno` on failure.
     */
    static long fchown(int fd, uid_t owner, gid_t group);

    /**
     * @brief Change owner and group of @p pathname relative to @p dirfd (`fchownat(2)`).
     * @param dirfd Base directory descriptor or `AT_FDCWD`.
     * @param pathname File path.
     * @param owner New user ID (or `-1` to leave unchanged).
     * @param group New group ID (or `-1` to leave unchanged).
     * @param flags `AT_*` flags.
     * @return `0` on success, or negated `errno` on failure.
     */
    static long fchownAt(int dirfd, const char *pathname, uid_t owner, gid_t group, int flags = 0);

    /**
     * @brief Retrieve extended attribute @p name of @p pathname (`getxattr(2)`).
     * @param pathname File path.
     * @param name Extended attribute name.
     * @param value Destination buffer.
     * @param size Size of @p value in bytes.
     * @return Attribute length on success, or negated `errno` on failure.
     */
    static long getxattr(const char *pathname, const char *name, void *value, size_t size);

    /**
     * @brief Retrieve extended attribute @p name of @p pathname without following symlinks.
     * @param pathname File path.
     * @param name Extended attribute name.
     * @param value Destination buffer.
     * @param size Size of @p value in bytes.
     * @return Attribute length on success, or negated `errno` on failure.
     */
    static long lgetxattr(const char *pathname, const char *name, void *value, size_t size);

    /**
     * @brief Retrieve extended attribute @p name of open descriptor @p fd (`fgetxattr(2)`).
     * @param fd Open descriptor.
     * @param name Extended attribute name.
     * @param value Destination buffer.
     * @param size Size of @p value in bytes.
     * @return Attribute length on success, or negated `errno` on failure.
     * @throws CapioUnsupportedError In the memory variant for unsupported attributes on CAPIO fds.
     */
    static long fgetxattr(int fd, const char *name, void *value, size_t size);

    /**
     * @brief List extended attribute names of open descriptor @p fd (`flistxattr(2)`).
     * @param fd Open descriptor.
     * @param list Destination buffer.
     * @param size Size of @p list in bytes.
     * @return Bytes written on success, or negated `errno` on failure.
     */
    static long flistxattr(int fd, char *list, size_t size);

    // -------------------------------------------------------------------------
    // Directories and working directory
    // -------------------------------------------------------------------------

    /**
     * @brief Create a directory (`mkdir(2)`).
     * @param pathname Directory path.
     * @param mode Permission bits.
     * @return `0` on success, or negated `errno` on failure.
     */
    static long mkdir(const char *pathname, mode_t mode);

    /**
     * @brief Create a directory relative to @p dirfd (`mkdirat(2)`).
     * @param dirfd Base directory descriptor or `AT_FDCWD`.
     * @param pathname Directory path.
     * @param mode Permission bits.
     * @return `0` on success, or negated `errno` on failure.
     */
    static long mkdirAt(int dirfd, const char *pathname, mode_t mode);

    /**
     * @brief Remove an empty directory (`rmdir(2)`).
     *
     * Returns `-EBUSY` if @p pathname resolves to `CAPIO_DIR` itself.
     *
     * @param pathname Directory path.
     * @return `0` on success, or negated `errno` on failure.
     */
    static long rmdir(const char *pathname);

    /**
     * @brief Remove a file (`unlink(2)`).
     *
     * Returns `-EISDIR` if @p pathname resolves to `CAPIO_DIR` itself.
     *
     * @param pathname File path.
     * @return `0` on success, or negated `errno` on failure.
     */
    static long unlink(const char *pathname);

    /**
     * @brief Remove a file or directory relative to @p dirfd (`unlinkat(2)`).
     *
     * Returns `-EBUSY` (when `AT_REMOVEDIR` is set) or `-EISDIR` if the target resolves to
     * `CAPIO_DIR` itself.
     *
     * @param dirfd Base directory descriptor or `AT_FDCWD`.
     * @param pathname Target path.
     * @param flags `0` or `AT_REMOVEDIR`.
     * @return `0` on success, or negated `errno` on failure.
     */
    static long unlinkAt(int dirfd, const char *pathname, int flags = 0);

    /**
     * @brief Rename @p oldpath to @p newpath (`rename(2)`).
     * @param oldpath Current path.
     * @param newpath Destination path.
     * @return `0` on success, or negated `errno` on failure (`-EXDEV` across `CAPIO_DIR` in memory
     * mode).
     */
    static long rename(const char *oldpath, const char *newpath);

    /**
     * @brief Rename @p oldpath relative to @p olddirfd to @p newpath relative to @p newdirfd.
     * @param olddirfd Base directory descriptor for @p oldpath, or `AT_FDCWD`.
     * @param oldpath Current path.
     * @param newdirfd Base directory descriptor for @p newpath, or `AT_FDCWD`.
     * @param newpath Destination path.
     * @return `0` on success, or negated `errno` on failure.
     */
    static long renameAt(int olddirfd, const char *oldpath, int newdirfd, const char *newpath);

    /**
     * @brief Rename with flags (`renameat2(2)`).
     *
     * Returns `-EXDEV` in the memory variant when one endpoint is inside `CAPIO_DIR` and the other
     * is outside.
     *
     * @param olddirfd Base directory descriptor for @p oldpath, or `AT_FDCWD`.
     * @param oldpath Current path.
     * @param newdirfd Base directory descriptor for @p newpath, or `AT_FDCWD`.
     * @param newpath Destination path.
     * @param flags `RENAME_*` flags.
     * @return `0` on success, or negated `errno` on failure.
     */
    static long renameAt2(int olddirfd, const char *oldpath, int newdirfd, const char *newpath,
                          unsigned flags);

    /**
     * @brief Read directory entries into @p dirp (`getdents(2)`).
     * @param fd Open directory descriptor.
     * @param dirp Destination buffer.
     * @param count Buffer size in bytes.
     * @return Bytes written (`0` at end of directory), or negated `errno` on failure.
     */
    static long getdents(int fd, void *dirp, unsigned count);

    /**
     * @brief Read 64-bit directory entries into @p dirp (`getdents64(2)`).
     * @param fd Open directory descriptor.
     * @param dirp Destination buffer for `linux_dirent64` records.
     * @param count Buffer size in bytes.
     * @return Bytes written (`0` at end of directory), or negated `errno` on failure.
     */
    static long getdents64(int fd, void *dirp, unsigned count);

    /**
     * @brief Change the current working directory (`chdir(2)`).
     * @param pathname Directory path.
     * @return `0` on success, or negated `errno` on failure.
     */
    static long chdir(const char *pathname);

    /**
     * @brief Change the current working directory to the directory of @p fd (`fchdir(2)`).
     * @param fd Open directory descriptor.
     * @return `0` on success, or negated `errno` on failure.
     */
    static long fchdir(int fd);

    /**
     * @brief Retrieve the current working directory into @p buf (`getcwd(2)`).
     * @param buf Destination buffer.
     * @param size Size of @p buf in bytes.
     * @return Length including NUL terminator on success, or negated `errno` on failure.
     */
    static long getcwd(char *buf, size_t size);

    // -------------------------------------------------------------------------
    // Process
    // -------------------------------------------------------------------------

    /**
     * @brief Update the process file creation mask (`umask(2)`).
     * @param mask New umask bits.
     * @return Previous umask value.
     */
    static long umask(mode_t mask);

    /**
     * @brief Persist the descriptor snapshot and execute @p pathname (`execve(2)`).
     * @param pathname Executable path.
     * @param argv Argument vector.
     * @param envp Environment vector.
     * @return Does not return on success; negated `errno` on failure.
     */
    static long execve(const char *pathname, char *const argv[], char *const envp[]);
};

/**
 * @brief Optional `capio_server` startup, readiness wait, and multi-process teardown manager.
 *
 * Applications that do not start `capio_server` externally can call `CapioServer::start()` and
 * `CapioServer::stop()`. Startup is serialized across processes of the same workflow via a shared
 * startup lock so only one process spawns `capio_server`. Every joined process holds a shared lock
 * on a per-workflow coordination file so that, when `stop(true)` is requested, the server is shut
 * down only after the last workflow process disconnects.
 */
class CapioServer {
  private:
    class State;
    class StartupLock;
    class WorkflowClients;

  public:
    /**
     * @brief Configuration for `CapioServer::start()`.
     *
     * Existing `CAPIO_DIR`, `CAPIO_APP_NAME`, and `CAPIO_WORKFLOW_NAME` environment variables take
     * precedence over the corresponding fields in this struct.
     */
    struct Options {
        std::filesystem::path capio_dir = ".";   ///< Root CAPIO directory (`CAPIO_DIR`).
        std::string app_name;                    ///< Logical app name (`CAPIO_APP_NAME`).
        std::string workflow_name;               ///< Logical workflow name (`CAPIO_WORKFLOW_NAME`).
        std::string executable = "capio_server"; ///< Server binary name or path.
        std::string config_path;                 ///< Optional CAPIO-CL config path.
        std::string server_config_path;          ///< Optional `capio_server` YAML config path.
        std::vector<std::string> overrides;      ///< Extra `-o KEY=VALUE` overrides for the server.
        int timeout_seconds = 10;                ///< Maximum seconds to wait for server readiness.
    };

    /**
     * @brief Start or attach to a workflow's `capio_server` with default options and connect
     * `CapioClient`.
     *
     * Equivalent to `start(Options{})`.
     *
     * @return PID of the spawned `capio_server` if this process started it, or `-1` if an existing
     * server was attached to.
     * @throws std::runtime_error If startup or connection fails.
     */
    static pid_t start();

    /**
     * @brief Start or attach to a workflow's `capio_server` and connect `CapioClient`.
     *
     * Acquires the per-workflow client lock, spawns `capio_server` if no server is already running
     * for the workflow, waits until the server's shared-memory queues are ready, and calls
     * `CapioClient::connect()`. Calling `start()` while already connected returns `serverPid()`.
     *
     * @param options Server and client startup options.
     * @return PID of the spawned `capio_server` if this process started it, or `-1` if an existing
     * server was attached to.
     * @throws std::runtime_error If `CAPIO_DIR` is invalid for the FS variant, the server
     * executable cannot be found or spawned, or the server fails to become ready in time.
     */
    static pid_t start(const Options &options);

    /**
     * @brief Disconnect `CapioClient` and optionally stop the workflow's `capio_server`.
     *
     * Waits briefly for the server to finish processing this client's exit (removing its reply
     * queue), then releases the per-workflow client lock. When @p stop_server is `true` and this
     * process started the server, the server is terminated once no `libcapio` process still holds
     * the workflow lock.
     *
     * @param stop_server When `true`, stop the spawned server once the last workflow client leaves.
     */
    static void stop(bool stop_server = false);

    /**
     * @brief Return the PID of the `capio_server` started by this process.
     * @return Spawned server PID, or `-1` if this process did not start a server.
     */
    static pid_t serverPid();

    /**
     * @brief Reset process-local server ownership and re-acquire the workflow lock in a forked
     * child.
     *
     * Invoked automatically by `CapioClient::forkChild()`.
     */
    static void onForkChild();
};

#endif // CAPIO_LIBCAPIO_HPP

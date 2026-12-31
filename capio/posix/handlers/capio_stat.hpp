/**
 * @file capio_stat.hpp
 * @brief Handler declarations for file-status and accessibility system calls.
 */

#ifndef CAPIO_POSIX_HANDLERS_CAPIO_STAT_HPP
#define CAPIO_POSIX_HANDLERS_CAPIO_STAT_HPP

#include <string_view>

#include <sys/stat.h>
#include <sys/types.h>

#include "common/platform.hpp"
#include "utils/types.hpp"

/**
 * @brief Handler for file-status and accessibility system calls: stat, lstat, fstat, newfstatat,
 * statx, fstatfs, access, faccessat, and faccessat2.
 *
 * Invoked by CapioSyscallAdapter after extracting raw syscall arguments. In the memory variant,
 * CAPIO flushes buffered writes and queries the server through ClientRequests to populate struct
 * stat or struct statx, queries CAPIO_DIR via Kernel::statfs() for fstatfs, and checks existence
 * via ClientRequests::access(). In the FS variant, CAPIO waits for file consent via
 * cache->requestConsent() and returns CAPIO_TO_KERNEL so the kernel queries the host filesystem.
 *
 * Each public member returns a CPResult_t: 0 on success, a negated errno on failure, or
 * CAPIO_TO_KERNEL when the kernel executes the call.
 */
class CapioStat {
  private:
    /**
     * @brief Compute the number of 512-byte blocks allocated for a file of @p file_size bytes,
     * rounded up to 4096-byte (8-block) increments.
     *
     * @param file_size File size in bytes.
     * @return The 512-byte block count for `st_blocks` / `stx_blocks`.
     */
    static blkcnt_t nblocks(off64_t file_size);

    /**
     * @brief Populate a POSIX `struct stat` from server-reported metadata.
     *
     * Copies size, mode, ownership, and timestamps from @p file, reports 4096 bytes for
     * directories, and synthesizes device, inode, link count, block size, and block count fields.
     *
     * @param statbuf Destination `struct stat` buffer.
     * @param file Metadata returned by ClientRequests::stat() or ClientRequests::fstat().
     * @param inode Synthetic inode number derived from the CAPIO file path.
     */
    static void fillStatbuf(struct stat *statbuf, const struct stat &file, ino_t inode);

    /**
     * @brief Populate a Linux `struct statx` from server-reported metadata.
     *
     * Sets STATX_BASIC_STATS | STATX_BTIME fields (using `st_atim` as birth time), reports 4096
     * bytes for directories, and populates block size, link count, inode, size, blocks, and
     * timestamps.
     *
     * @param statxbuf Destination `struct statx` buffer.
     * @param file Metadata returned by ClientRequests::stat().
     * @param inode Synthetic inode number derived from the CAPIO file path.
     * @param mask Requested STATX_* field mask (logged; basic stats and btime are always filled).
     */
    static void fillStatxbuf(struct statx *statxbuf, const struct stat &file, ino_t inode,
                             int mask);

    /**
     * @brief Stat a resolved absolute path.
     *
     * In the memory variant, flushes writes, queries ClientRequests::stat(), and populates
     * @p statbuf (returning -EFAULT if @p statbuf is null after finding the file). In the FS
     * variant, waits for consent via cache->requestConsent() and returns CAPIO_TO_KERNEL.
     *
     * @param pathname Resolved absolute path to inspect.
     * @param statbuf Destination `struct stat` buffer.
     * @return 0 on success, a negated errno (-ENOENT, -EIO, -EFAULT), or CAPIO_TO_KERNEL for a
     * forbidden, non-CAPIO, or server-excluded path (or in the FS variant).
     */
    static CPResult_t statResolved(const std::string_view &pathname, struct stat *statbuf);

    /**
     * @brief Resolve @p pathname against the working directory and stat it via statResolved().
     *
     * @param pathname Relative or absolute path to inspect.
     * @param statbuf Destination `struct stat` buffer.
     * @return 0 on success, -ENOENT if path resolution fails, another negated errno, or
     * CAPIO_TO_KERNEL if the kernel runs the call.
     */
    static CPResult_t statPath(const std::string_view &pathname, struct stat *statbuf);

    /**
     * @brief Shared implementation of newfstatat(2) after null-path validation.
     *
     * Handles AT_EMPTY_PATH (targeting the working directory for AT_FDCWD or delegating to
     * fstat() for a file descriptor) and relative/absolute path resolution.
     *
     * @param dirfd Base directory descriptor for relative paths, target descriptor with
     * AT_EMPTY_PATH, or AT_FDCWD.
     * @param pathname File path (may be empty when AT_EMPTY_PATH is set).
     * @param statbuf Destination `struct stat` buffer.
     * @param flags Call flags (e.g., AT_EMPTY_PATH, AT_SYMLINK_NOFOLLOW).
     * @return 0 on success, a negated errno on failure, or CAPIO_TO_KERNEL if the kernel runs the
     * call.
     */
    static CPResult_t statAt(int dirfd, const std::string_view &pathname, struct stat *statbuf,
                             int flags);

    /**
     * @brief Shared implementation of statx(2) after null-pointer validation.
     *
     * Resolves AT_EMPTY_PATH and relative/absolute paths. In the memory variant, flushes writes,
     * queries ClientRequests::stat(), and populates @p statxbuf; in the FS variant, waits for
     * consent and returns CAPIO_TO_KERNEL.
     *
     * @param dirfd Base directory descriptor for relative paths, target descriptor with
     * AT_EMPTY_PATH, or AT_FDCWD.
     * @param pathname File path (may be empty when AT_EMPTY_PATH is set).
     * @param flags Call flags (e.g., AT_EMPTY_PATH).
     * @param mask Requested STATX_* field mask.
     * @param statxbuf Destination `struct statx` buffer.
     * @return 0 on success, a negated errno (-ENOENT, -EIO), or CAPIO_TO_KERNEL if the kernel runs
     * the call.
     */
    static CPResult_t statxAt(int dirfd, const std::string_view &pathname, int flags, int mask,
                              struct statx *statxbuf);

  public:
    /**
     * @brief Handle stat(2).
     *
     * Delegates a null @p path to the kernel (which fails with -EFAULT); otherwise calls
     * statPath().
     *
     * @param path Target file path, NUL-terminated.
     * @param statbuf Destination `struct stat` buffer.
     * @return 0 on success, a negated errno on failure, or CAPIO_TO_KERNEL if the kernel runs the
     * call.
     */
    static CPResult_t stat(const char *path, struct stat *statbuf);

    /**
     * @brief Handle lstat(2); identical to stat() because CAPIO paths have no symlinks.
     *
     * @param path Target file path, NUL-terminated.
     * @param statbuf Destination `struct stat` buffer.
     * @return 0 on success, a negated errno on failure, or CAPIO_TO_KERNEL if the kernel runs the
     * call.
     */
    static CPResult_t lstat(const char *path, struct stat *statbuf);

    /**
     * @brief Handle fstat(2).
     *
     * In the memory variant, flushes buffered writes, queries ClientRequests::fstat(), and
     * populates @p statbuf. In the FS variant, waits for consent on the descriptor's path and
     * returns CAPIO_TO_KERNEL.
     *
     * @param fd The file descriptor.
     * @param statbuf Destination `struct stat` buffer.
     * @return 0 on success, a negated errno (-ENOENT, -EIO, -EFAULT), or CAPIO_TO_KERNEL if @p fd
     * is not a CAPIO file or the FS variant delegates to the kernel.
     */
    static CPResult_t fstat(int fd, struct stat *statbuf);

    /**
     * @brief Handle newfstatat(2).
     *
     * Delegates a null @p path without AT_EMPTY_PATH to the kernel (for -EFAULT); with
     * AT_EMPTY_PATH, treats a null @p path as empty (Linux 6.11 semantics) and calls statAt().
     *
     * @param dirfd Base directory descriptor for relative paths, target descriptor with
     * AT_EMPTY_PATH, or AT_FDCWD.
     * @param path Target file path, NUL-terminated (or nullptr with AT_EMPTY_PATH).
     * @param statbuf Destination `struct stat` buffer.
     * @param flags Call flags (e.g., AT_EMPTY_PATH, AT_SYMLINK_NOFOLLOW).
     * @return 0 on success, a negated errno on failure, or CAPIO_TO_KERNEL if the kernel runs the
     * call.
     */
    static CPResult_t fstatat(int dirfd, const char *path, struct stat *statbuf, int flags);

    /**
     * @brief Handle statx(2).
     *
     * Delegates a null @p buf, or a null @p path without AT_EMPTY_PATH, to the kernel (for
     * -EFAULT); otherwise calls statxAt().
     *
     * @param dirfd Base directory descriptor for relative paths, target descriptor with
     * AT_EMPTY_PATH, or AT_FDCWD.
     * @param path Target file path, NUL-terminated (or nullptr with AT_EMPTY_PATH).
     * @param flags Call flags (e.g., AT_EMPTY_PATH).
     * @param mask Requested STATX_* field mask.
     * @param buf Destination `struct statx` buffer.
     * @return 0 on success, a negated errno on failure, or CAPIO_TO_KERNEL if the kernel runs the
     * call.
     */
    static CPResult_t statx(int dirfd, const char *path, int flags, int mask, struct statx *buf);

    /**
     * @brief Handle fstatfs(2).
     *
     * In the memory variant, reports the filesystem statistics of CAPIO_DIR via Kernel::statfs()
     * for CAPIO files. In the FS variant, waits for consent on the descriptor's path and returns
     * CAPIO_TO_KERNEL.
     *
     * @param fd The file descriptor.
     * @param buf Destination `struct statfs` buffer.
     * @return 0 on success, a negated errno on failure, or CAPIO_TO_KERNEL if @p fd is not a
     * CAPIO file or the FS variant delegates to the kernel.
     */
    static CPResult_t fstatfs(int fd, struct statfs *buf);

    /**
     * @brief Handle access(2), delegating to faccessat() with AT_FDCWD and flags = 0.
     *
     * @param path Target file path, NUL-terminated.
     * @param mode Accessibility flags (F_OK, R_OK, W_OK, X_OK).
     * @return 0 on success, a negated errno on failure, or CAPIO_TO_KERNEL if the kernel runs the
     * call.
     */
    static CPResult_t access(const char *path, mode_t mode);

    /**
     * @brief Handle faccessat(2) and faccessat2(2).
     *
     * In the memory variant, queries ClientRequests::access() for CAPIO paths (checking existence
     * only; permission bits in @p mode are not enforced). In the FS variant, waits for consent on
     * a CAPIO path and delegates to the kernel.
     *
     * @param dirfd Base directory descriptor for a relative @p pathname, or AT_FDCWD.
     * @param pathname Target file path.
     * @param mode Accessibility flags (F_OK, R_OK, W_OK, X_OK).
     * @param flags Call flags (e.g., AT_EACCESS, AT_SYMLINK_NOFOLLOW).
     * @return 0 if the file exists, -ENOENT if missing or unresolvable, or CAPIO_TO_KERNEL for a
     * forbidden, non-CAPIO, or server-excluded path (or in the FS variant).
     */
    static CPResult_t faccessat(int dirfd, const std::string_view &pathname, mode_t mode,
                                int flags);
};

#endif // CAPIO_POSIX_HANDLERS_CAPIO_STAT_HPP

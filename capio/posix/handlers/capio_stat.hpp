#ifndef CAPIO_POSIX_HANDLERS_CAPIO_STAT_HPP
#define CAPIO_POSIX_HANDLERS_CAPIO_STAT_HPP

#include <string_view>

#include <sys/stat.h>
#include <sys/types.h>
#include <sys/vfs.h>

#include "utils/types.hpp"

/**
 * What CAPIO does for the system calls that ask about a file: stat, lstat, fstat, fstatat, statx,
 * fstatfs, access and faccessat.
 *
 * In the memory variant the server answers for a CAPIO file. In the FS variant the file is on the
 * file system: CAPIO waits until it is there, then the kernel runs the call.
 *
 * The members do not read the arguments of a system call: an entry point extracts and casts them.
 */
class CapioStat {
  private:
    /**
     * The blocks of 512 bytes a file takes.
     *
     * @param file_size its size in bytes
     * @return the number of blocks
     */
    static blkcnt_t nblocks(off64_t file_size);

    /**
     * Fill the answer of stat with what the server knows of a file.
     *
     * @param statbuf where the answer goes
     * @param file what the server answered
     * @param inode the inode number to report
     */
    static void fillStatbuf(struct stat *statbuf, const struct stat &file, ino_t inode);

    /**
     * Fill the answer of statx with what the server knows of a file.
     *
     * @param statxbuf where the answer goes
     * @param file what the server answered
     * @param inode the inode number to report
     * @param mask the fields the call asks for
     */
    static void fillStatxbuf(struct statx *statxbuf, const struct stat &file, ino_t inode,
                             int mask);

    /**
     * stat of an absolute path.
     *
     * @param pathname the file
     * @param statbuf where the answer goes
     * @param tid the thread that made the call
     * @return 0, a negated errno, or CAPIO_TO_KERNEL if the kernel runs the call
     */
    static CPResult_t statResolved(const std::string_view &pathname, struct stat *statbuf,
                                   long tid);

    /**
     * stat of a path, which is resolved against the working directory.
     *
     * @param pathname the file
     * @param statbuf where the answer goes
     * @param tid the thread that made the call
     * @return 0, a negated errno, or CAPIO_TO_KERNEL if the kernel runs the call
     */
    static CPResult_t statPath(const std::string_view &pathname, struct stat *statbuf, long tid);

    /**
     * fstatat once its path is known not to be null.
     *
     * @param dirfd the directory a relative path starts from, or AT_FDCWD
     * @param pathname the file
     * @param statbuf where the answer goes
     * @param flags AT_EMPTY_PATH, AT_SYMLINK_NOFOLLOW, ...
     * @param tid the thread that made the call
     * @return 0, a negated errno, or CAPIO_TO_KERNEL if the kernel runs the call
     */
    static CPResult_t statAt(int dirfd, const std::string_view &pathname, struct stat *statbuf,
                             int flags, long tid);

    /**
     * statx once its path is known not to be null.
     *
     * @param dirfd the directory a relative path starts from, or AT_FDCWD
     * @param pathname the file
     * @param flags AT_EMPTY_PATH, ...
     * @param mask the fields the call asks for
     * @param statxbuf where the answer goes
     * @param tid the thread that made the call
     * @return 0, a negated errno, or CAPIO_TO_KERNEL if the kernel runs the call
     */
    static CPResult_t statxAt(int dirfd, const std::string_view &pathname, int flags, int mask,
                              struct statx *statxbuf, long tid);

  public:
    /**
     * stat. A null path is left to the kernel, which fails it with EFAULT.
     *
     * @param path the file, NUL terminated
     * @param statbuf where the answer goes
     * @param tid the thread that made the call
     * @return 0, a negated errno, or CAPIO_TO_KERNEL if the kernel runs the call
     */
    static CPResult_t stat(const char *path, struct stat *statbuf, long tid);

    /**
     * lstat, which is stat: CAPIO paths have no symlinks.
     *
     * @param path the file, NUL terminated
     * @param statbuf where the answer goes
     * @param tid the thread that made the call
     * @return 0, a negated errno, or CAPIO_TO_KERNEL if the kernel runs the call
     */
    static CPResult_t lstat(const char *path, struct stat *statbuf, long tid);

    /**
     * fstat.
     *
     * @param fd the descriptor
     * @param statbuf where the answer goes
     * @param tid the thread that made the call
     * @return 0, a negated errno, or CAPIO_TO_KERNEL if the kernel runs the call
     */
    static CPResult_t fstat(int fd, struct stat *statbuf, long tid);

    /**
     * fstatat. With AT_EMPTY_PATH a null path is the empty one: the file of @p dirfd.
     *
     * @param dirfd the directory a relative path starts from, or AT_FDCWD
     * @param path the file, NUL terminated
     * @param statbuf where the answer goes
     * @param flags the flags of the call
     * @param tid the thread that made the call
     * @return 0, a negated errno, or CAPIO_TO_KERNEL if the kernel runs the call
     */
    static CPResult_t fstatat(int dirfd, const char *path, struct stat *statbuf, int flags,
                              long tid);

    /**
     * statx. A null path or buffer is left to the kernel, as in fstatat.
     *
     * @param dirfd the directory a relative path starts from, or AT_FDCWD
     * @param path the file, NUL terminated
     * @param flags the flags of the call
     * @param mask the fields the call asks for
     * @param buf where the answer goes
     * @param tid the thread that made the call
     * @return 0, a negated errno, or CAPIO_TO_KERNEL if the kernel runs the call
     */
    static CPResult_t statx(int dirfd, const char *path, int flags, int mask, struct statx *buf,
                            long tid);

    /**
     * fstatfs: in the memory variant, the file system of CAPIO_DIR.
     *
     * @param fd the descriptor
     * @param buf where the answer goes
     * @param tid the thread that made the call
     * @return 0, a negated errno, or CAPIO_TO_KERNEL if the kernel runs the call
     */
    static CPResult_t fstatfs(int fd, struct statfs *buf, long tid);

    /**
     * access.
     *
     * @param path the file, NUL terminated
     * @param mode the accesses to check
     * @param tid the thread that made the call
     * @return 0, a negated errno, or CAPIO_TO_KERNEL if the kernel runs the call
     */
    static CPResult_t access(const char *path, mode_t mode, long tid);

    /**
     * faccessat. CAPIO only checks that the file exists.
     *
     * @param dirfd the directory a relative path starts from, or AT_FDCWD
     * @param pathname the file
     * @param mode the accesses to check
     * @param flags the flags of the call
     * @param tid the thread that made the call
     * @return 0, a negated errno, or CAPIO_TO_KERNEL if the kernel runs the call
     */
    static CPResult_t faccessat(int dirfd, const std::string_view &pathname, mode_t mode, int flags,
                                long tid);
};

#endif // CAPIO_POSIX_HANDLERS_CAPIO_STAT_HPP

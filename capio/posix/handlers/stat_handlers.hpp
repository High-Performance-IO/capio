#ifndef CAPIO_POSIX_HANDLERS_STAT_HANDLERS_HPP
#define CAPIO_POSIX_HANDLERS_STAT_HANDLERS_HPP

#include <string_view>

#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/uio.h>

#include "utils/types.hpp"

#include <sys/vfs.h>

class StatHandlers {
  public:
#if defined(SYS_fstat) || defined(SYS_lstat) || defined(SYS_newfstatat) || defined(SYS_stat)

    static blkcnt_t get_nblocks(off64_t file_size);

    static void fill_statbuf(struct stat *statbuf, const struct stat &file, ino_t inode);

    static CPResult_t capio_fstat(int fd, struct stat *statbuf, long tid);

    static CPResult_t capio_lstat(const std::string_view &pathname, struct stat *statbuf, long tid);

    static CPResult_t capio_lstat_wrapper(const std::string_view &pathname, struct stat *statbuf,
                                          long tid);

    static CPResult_t capio_fstatat(int dirfd, const std::string_view &pathname,
                                    struct stat *statbuf, int flags, long tid);

#endif // SYS_fstat || SYS_lstat || SYS_newfstatat || SYS_stat

#if defined(SYS_statx)

    static void fill_statxbuf(struct statx *statxbuf, const struct stat &file, ino_t inode,
                              int mask);

    static CPResult_t capio_statx(int dirfd, const std::string_view &pathname, int flags, int mask,
                                  struct statx *statxbuf, long tid);

#endif // SYS_statx

#if defined(SYS_access) || defined(SYS_faccessat) || defined(SYS_faccessat2)

    static CPResult_t capio_faccessat(int dirfd, const std::string_view &pathname, mode_t mode,
                                      int flags, long tid);

#endif // SYS_access || SYS_faccessat || SYS_faccessat2

#if defined(SYS_fstatfs)
    static CPResult_t capio_fstatfs(const int fd, struct statfs *buf);
#endif
};

#endif

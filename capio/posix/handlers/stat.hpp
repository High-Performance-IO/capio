#ifndef CAPIO_POSIX_HANDLERS_STAT_HPP
#define CAPIO_POSIX_HANDLERS_STAT_HPP

#if defined(SYS_fstat) || defined(SYS_lstat) || defined(SYS_newfstatat) || defined(SYS_stat)

#include "handlers/capio_stat.hpp"
#include "utils/tid.hpp"

inline CPResult_t fstat_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    return CapioStat::fstat(static_cast<int>(arg0), reinterpret_cast<struct stat *>(arg1),
                            capio_tid());
}

inline CPResult_t fstatat_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                  long arg5) {
    // fstatat(dirfd, pathname, statbuf, flags)
    return CapioStat::fstatat(static_cast<int>(arg0), reinterpret_cast<const char *>(arg1),
                              reinterpret_cast<struct stat *>(arg2), static_cast<int>(arg3),
                              capio_tid());
}

inline CPResult_t lstat_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    return CapioStat::lstat(reinterpret_cast<const char *>(arg0),
                            reinterpret_cast<struct stat *>(arg1), capio_tid());
}

inline CPResult_t stat_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    return CapioStat::stat(reinterpret_cast<const char *>(arg0),
                           reinterpret_cast<struct stat *>(arg1), capio_tid());
}

#endif // SYS_fstat || SYS_lstat || SYS_newfstatat || SYS_stat
#endif // CAPIO_POSIX_HANDLERS_STAT_HPP

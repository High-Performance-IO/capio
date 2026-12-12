#ifndef CAPIO_POSIX_HANDLERS_STATFS_HPP
#define CAPIO_POSIX_HANDLERS_STATFS_HPP

#if defined(SYS_fstatfs)

#include "handlers/capio_stat.hpp"
#include "utils/tid.hpp"

inline CPResult_t fstatfs_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                  long arg5) {
    return CapioStat::fstatfs(static_cast<int>(arg0), reinterpret_cast<struct statfs *>(arg1),
                              capio_tid());
}

#endif // SYS_fstatfs
#endif // CAPIO_POSIX_HANDLERS_STATFS_HPP

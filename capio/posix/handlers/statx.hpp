#ifndef CAPIO_POSIX_HANDLERS_STATX_HPP
#define CAPIO_POSIX_HANDLERS_STATX_HPP

#if defined(SYS_statx)

#include "handlers/capio_stat.hpp"
#include "utils/tid.hpp"

inline CPResult_t statx_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    // statx(dirfd, pathname, flags, mask, statxbuf)
    return CapioStat::statx(static_cast<int>(arg0), reinterpret_cast<const char *>(arg1),
                            static_cast<int>(arg2), static_cast<int>(arg3),
                            reinterpret_cast<struct statx *>(arg4), capio_tid());
}

#endif // SYS_statx
#endif // CAPIO_POSIX_HANDLERS_STATX_HPP

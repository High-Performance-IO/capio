#ifndef CAPIO_POSIX_HANDLERS_ACCESS_HPP
#define CAPIO_POSIX_HANDLERS_ACCESS_HPP

#if defined(SYS_access) || defined(SYS_faccessat) || defined(SYS_faccessat2)

#include "handlers/capio_stat.hpp"
#include "utils/tid.hpp"

inline CPResult_t access_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    return CapioStat::access(reinterpret_cast<const char *>(arg0), static_cast<mode_t>(arg1),
                             capio_tid());
}

inline CPResult_t faccessat_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                    long arg5) {
    return CapioStat::faccessat(static_cast<int>(arg0), reinterpret_cast<const char *>(arg1),
                                static_cast<mode_t>(arg2), static_cast<int>(arg3), capio_tid());
}

#endif // SYS_access || SYS_faccessat || SYS_faccessat2
#endif // CAPIO_POSIX_HANDLERS_ACCESS_HPP

#ifndef CAPIO_POSIX_HANDLERS_WRITE_HPP
#define CAPIO_POSIX_HANDLERS_WRITE_HPP

#if defined(SYS_write) || defined(SYS_writev)

#include "handlers/capio_write.hpp"
#include "utils/tid.hpp"

inline CPResult_t write_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    return CapioWrite::write(static_cast<int>(arg0), reinterpret_cast<const void *>(arg1),
                             static_cast<off64_t>(arg2), capio_tid());
}

inline CPResult_t writev_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    return CapioWrite::writev(static_cast<int>(arg0), reinterpret_cast<const struct iovec *>(arg1),
                              static_cast<int>(arg2), capio_tid());
}

#endif // SYS_write || SYS_writev
#endif // CAPIO_POSIX_HANDLERS_WRITE_HPP

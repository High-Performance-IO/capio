#ifndef CAPIO_POSIX_HANDLERS_LSEEK_HPP
#define CAPIO_POSIX_HANDLERS_LSEEK_HPP

#if defined(SYS_lseek)

#include "handlers/capio_seek.hpp"
#include "utils/tid.hpp"

inline CPResult_t lseek_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    return CapioSeek::lseek(static_cast<int>(arg0), static_cast<off64_t>(arg1),
                            static_cast<int>(arg2), capio_tid());
}

#endif // SYS_lseek
#endif // CAPIO_POSIX_HANDLERS_LSEEK_HPP

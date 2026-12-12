#ifndef CAPIO_POSIX_HANDLERS_CLOSE_RANGE_HPP
#define CAPIO_POSIX_HANDLERS_CLOSE_RANGE_HPP

#if defined(SYS_close_range)

#include "handlers/capio_close.hpp"
#include "utils/tid.hpp"

inline CPResult_t close_range_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                      long arg5) {
    return CapioClose::closeRange(static_cast<unsigned>(arg0), static_cast<unsigned>(arg1),
                                  static_cast<unsigned>(arg2));
}

#endif // SYS_close_range
#endif // CAPIO_POSIX_HANDLERS_CLOSE_RANGE_HPP

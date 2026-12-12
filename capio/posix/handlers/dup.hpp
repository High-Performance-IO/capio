#ifndef CAPIO_POSIX_HANDLERS_DUP_HPP
#define CAPIO_POSIX_HANDLERS_DUP_HPP

#if defined(SYS_dup) || defined(SYS_dup2) || defined(SYS_dup3)

#include "handlers/descriptor_handlers.hpp"
#include "utils/tid.hpp"

inline CPResult_t dup_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    return DescriptorHandlers::capio_dup(static_cast<int>(arg0));
}

#ifdef SYS_dup2
inline CPResult_t dup2_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    return DescriptorHandlers::capio_dup_onto(capio_tid(), static_cast<int>(arg0),
                                              static_cast<int>(arg1), 0, false);
}
#endif

inline CPResult_t dup3_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    return DescriptorHandlers::capio_dup_onto(capio_tid(), static_cast<int>(arg0),
                                              static_cast<int>(arg1), static_cast<int>(arg2), true);
}

#endif // SYS_dup || SYS_dup2 || SYS_dup3
#endif // CAPIO_POSIX_HANDLERS_DUP_HPP

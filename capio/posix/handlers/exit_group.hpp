#ifndef CAPIO_POSIX_HANDLERS_EXIT_GROUP_HPP
#define CAPIO_POSIX_HANDLERS_EXIT_GROUP_HPP

#if defined(SYS_exit) || defined(SYS_exit_group)

#include "handlers/capio_process.hpp"
#include "utils/tid.hpp"

inline CPResult_t exit_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    return CapioProcess::exit(capio_tid());
}

inline CPResult_t exit_group_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                     long arg5) {
    return CapioProcess::exitGroup(capio_tid());
}

#endif // SYS_exit || SYS_exit_group
#endif // CAPIO_POSIX_HANDLERS_EXIT_GROUP_HPP

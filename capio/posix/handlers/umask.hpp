#ifndef CAPIO_POSIX_HANDLERS_UMASK_HPP
#define CAPIO_POSIX_HANDLERS_UMASK_HPP

#if defined(SYS_umask)

#include "utils/types.hpp"
#include "utils/umask.hpp"

CPResult_t umask_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    const long previous = syscall_no_intercept(SYS_umask, arg0);
    capio_umask         = static_cast<mode_t>(arg0) & 0777;
    return previous;
}

#endif // SYS_umask
#endif // CAPIO_POSIX_HANDLERS_UMASK_HPP

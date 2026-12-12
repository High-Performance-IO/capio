#ifndef CAPIO_POSIX_HANDLERS_UMASK_HPP
#define CAPIO_POSIX_HANDLERS_UMASK_HPP

#if defined(SYS_umask)

#include "handlers/capio_process.hpp"

inline CPResult_t umask_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    return CapioProcess::umask(static_cast<mode_t>(arg0));
}

#endif // SYS_umask
#endif // CAPIO_POSIX_HANDLERS_UMASK_HPP

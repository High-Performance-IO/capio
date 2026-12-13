#ifndef CAPIO_POSIX_HANDLERS_FORK_HPP
#define CAPIO_POSIX_HANDLERS_FORK_HPP

#if defined(SYS_fork)

#include "handlers/capio_process.hpp"

inline CPResult_t fork_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    return CapioProcess::fork();
}

#endif // SYS_fork
#endif // CAPIO_POSIX_HANDLERS_FORK_HPP

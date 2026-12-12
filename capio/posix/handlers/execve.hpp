#ifndef CAPIO_POSIX_HANDLERS_EXECVE_HPP
#define CAPIO_POSIX_HANDLERS_EXECVE_HPP

#if defined(SYS_execve)

#include "handlers/capio_process.hpp"

inline CPResult_t execve_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    return CapioProcess::execve();
}

#endif // SYS_execve
#endif // CAPIO_POSIX_HANDLERS_EXECVE_HPP

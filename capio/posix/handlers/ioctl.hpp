#ifndef CAPIO_POSIX_HANDLERS_IOCTL_HPP
#define CAPIO_POSIX_HANDLERS_IOCTL_HPP

#if defined(SYS_ioctl)

#include "handlers/capio_process.hpp"

inline CPResult_t ioctl_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    return CapioProcess::ioctl(static_cast<int>(arg0), static_cast<unsigned long>(arg1), arg2);
}

#endif // SYS_ioctl
#endif // CAPIO_POSIX_HANDLERS_IOCTL_HPP

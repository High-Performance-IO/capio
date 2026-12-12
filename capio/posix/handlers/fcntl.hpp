#ifndef CAPIO_POSIX_HANDLERS_FCNTL_HPP
#define CAPIO_POSIX_HANDLERS_FCNTL_HPP

#if defined(SYS_fcntl)

#include "handlers/descriptor_handlers.hpp"
#include "utils/tid.hpp"

inline CPResult_t fcntl_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    return DescriptorHandlers::capio_fcntl(static_cast<int>(arg0), static_cast<int>(arg1), arg2);
}

#endif // SYS_fcntl
#endif // CAPIO_POSIX_HANDLERS_FCNTL_HPP

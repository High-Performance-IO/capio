#ifndef CAPIO_POSIX_HANDLERS_CLOSE_HPP
#define CAPIO_POSIX_HANDLERS_CLOSE_HPP

#if defined(SYS_close)

#include "handlers/descriptor_handlers.hpp"
#include "utils/tid.hpp"

inline CPResult_t close_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    return DescriptorHandlers::capio_close(static_cast<int>(arg0));
}

#endif // SYS_close
#endif // CAPIO_POSIX_HANDLERS_CLOSE_HPP

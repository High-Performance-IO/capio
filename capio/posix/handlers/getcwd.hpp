#ifndef CAPIO_POSIX_HANDLERS_GETCWD_HPP
#define CAPIO_POSIX_HANDLERS_GETCWD_HPP

#if defined(SYS_getcwd)

#include "handlers/capio_directory.hpp"
#include "utils/tid.hpp"

inline CPResult_t getcwd_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    return CapioDirectory::getcwd(reinterpret_cast<char *>(arg0), static_cast<size_t>(arg1));
}

#endif // SYS_getcwd
#endif // CAPIO_POSIX_HANDLERS_GETCWD_HPP

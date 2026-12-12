#ifndef CAPIO_POSIX_HANDLERS_OPENAT_HPP
#define CAPIO_POSIX_HANDLERS_OPENAT_HPP

#if defined(SYS_creat) || defined(SYS_open) || defined(SYS_openat)

#include "handlers/capio_open.hpp"
#include "utils/tid.hpp"

inline CPResult_t creat_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    const std::string_view pathname(reinterpret_cast<const char *>(arg0));

    return CapioOpen::openat(AT_FDCWD, pathname, O_CREAT | O_WRONLY | O_TRUNC,
                             static_cast<mode_t>(arg1), capio_tid());
}

inline CPResult_t open_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    const std::string_view pathname(reinterpret_cast<const char *>(arg0));
    int flags = static_cast<int>(arg1);
    auto mode = static_cast<mode_t>(arg2);

    return CapioOpen::openat(AT_FDCWD, pathname, flags, mode, capio_tid());
}

inline CPResult_t openat_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    int dirfd = static_cast<int>(arg0);
    const std::string_view pathname(reinterpret_cast<const char *>(arg1));
    int flags = static_cast<int>(arg2);
    auto mode = static_cast<mode_t>(arg3);

    return CapioOpen::openat(dirfd, pathname, flags, mode, capio_tid());
}

#endif // SYS_creat || SYS_open || SYS_openat
#endif // CAPIO_POSIX_HANDLERS_OPENAT_HPP

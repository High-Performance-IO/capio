#ifndef CAPIO_POSIX_HANDLERS_UNLINK_HPP
#define CAPIO_POSIX_HANDLERS_UNLINK_HPP

#if defined(SYS_unlink) || defined(SYS_unlinkat)

#include "handlers/capio_directory.hpp"
#include "utils/tid.hpp"

inline CPResult_t unlink_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    const std::string_view pathname(reinterpret_cast<const char *>(arg0));

    return CapioDirectory::unlink(pathname, capio_tid());
}

inline CPResult_t unlinkat_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                   long arg5) {
    const std::string_view pathname(reinterpret_cast<const char *>(arg1));

    return CapioDirectory::unlinkAt(static_cast<int>(arg0), pathname, static_cast<int>(arg2),
                                    capio_tid());
}

#endif // SYS_unlink || SYS_unlinkat
#endif // CAPIO_POSIX_HANDLERS_UNLINK_HPP

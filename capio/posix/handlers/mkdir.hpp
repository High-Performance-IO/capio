#ifndef CAPIO_POSIX_HANDLERS_MKDIR_HPP
#define CAPIO_POSIX_HANDLERS_MKDIR_HPP

#if defined(SYS_mkdir) || defined(SYS_mkdirat) || defined(SYS_rmdir)

#include "handlers/capio_directory.hpp"
#include "utils/tid.hpp"

inline CPResult_t mkdir_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    const std::string_view pathname(reinterpret_cast<const char *>(arg0));

    return CapioDirectory::mkdir(pathname, static_cast<mode_t>(arg1), capio_tid());
}

inline CPResult_t mkdirat_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                  long arg5) {
    const std::string_view pathname(reinterpret_cast<const char *>(arg1));

    return CapioDirectory::mkdirAt(static_cast<int>(arg0), pathname, static_cast<mode_t>(arg2),
                                   capio_tid());
}

inline CPResult_t rmdir_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    const std::string_view pathname(reinterpret_cast<const char *>(arg0));

    return CapioDirectory::rmdir(pathname, capio_tid());
}

#endif // SYS_mkdir || SYS_mkdirat || SYS_rmdir
#endif // CAPIO_POSIX_HANDLERS_MKDIR_HPP

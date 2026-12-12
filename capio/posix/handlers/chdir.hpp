#ifndef CAPIO_POSIX_HANDLERS_CHDIR_HPP
#define CAPIO_POSIX_HANDLERS_CHDIR_HPP

#if defined(SYS_chdir) || defined(SYS_fchdir)

#include "handlers/capio_directory.hpp"
#include "utils/tid.hpp"

inline CPResult_t chdir_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    const std::string_view pathname(reinterpret_cast<const char *>(arg0));

    return CapioDirectory::chdir(pathname);
}

inline CPResult_t fchdir_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    return CapioDirectory::fchdir(static_cast<int>(arg0));
}

#endif // SYS_chdir || SYS_fchdir
#endif // CAPIO_POSIX_HANDLERS_CHDIR_HPP

#ifndef CAPIO_POSIX_HANDLERS_RENAME_HPP
#define CAPIO_POSIX_HANDLERS_RENAME_HPP

#if defined(SYS_rename) || defined(SYS_renameat) || defined(SYS_renameat2)

#include "handlers/capio_directory.hpp"
#include "utils/tid.hpp"

inline CPResult_t rename_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    return CapioDirectory::rename(reinterpret_cast<const char *>(arg0),
                                  reinterpret_cast<const char *>(arg1));
}

inline CPResult_t renameat_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                   long arg5) {
    return CapioDirectory::renameAt(static_cast<int>(arg0), reinterpret_cast<const char *>(arg1),
                                    static_cast<int>(arg2), reinterpret_cast<const char *>(arg3));
}

inline CPResult_t renameat2_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                    long arg5) {
    return CapioDirectory::renameAt2(static_cast<int>(arg0), reinterpret_cast<const char *>(arg1),
                                     static_cast<int>(arg2), reinterpret_cast<const char *>(arg3),
                                     static_cast<unsigned int>(arg4));
}

#endif // SYS_rename || SYS_renameat || SYS_renameat2
#endif // CAPIO_POSIX_HANDLERS_RENAME_HPP

#ifndef CAPIO_POSIX_HANDLERS_GETDENTS_HPP
#define CAPIO_POSIX_HANDLERS_GETDENTS_HPP

#if defined(SYS_getdents) || defined(SYS_getdents64)

#include "handlers/capio_directory.hpp"
#include "utils/tid.hpp"

inline CPResult_t getdents_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                   long arg5) {
    return CapioDirectory::getdents(static_cast<int>(arg0),
                                    reinterpret_cast<linux_dirent64 *>(arg1),
                                    static_cast<off64_t>(arg2));
}

inline CPResult_t getdents64_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                     long arg5) {
    return CapioDirectory::getdents64(static_cast<int>(arg0),
                                      reinterpret_cast<linux_dirent64 *>(arg1),
                                      static_cast<off64_t>(arg2));
}

#endif // SYS_getdents || SYS_getdents64
#endif // CAPIO_POSIX_HANDLERS_GETDENTS_HPP

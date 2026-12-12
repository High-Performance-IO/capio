#ifndef CAPIO_POSIX_HANDLERS_FCHOWN_HPP
#define CAPIO_POSIX_HANDLERS_FCHOWN_HPP

#include "handlers/capio_attribute.hpp"
#include "utils/tid.hpp"

inline CPResult_t fchown_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    return CapioAttribute::fchown(static_cast<int>(arg0), static_cast<uid_t>(arg1),
                                  static_cast<gid_t>(arg2), capio_tid());
}

inline CPResult_t chown_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    return CapioAttribute::chown(reinterpret_cast<const char *>(arg0), static_cast<uid_t>(arg1),
                                 static_cast<gid_t>(arg2), capio_tid());
}

inline CPResult_t fchownat_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                   long arg5) {
    return CapioAttribute::fchownat(static_cast<int>(arg0), reinterpret_cast<const char *>(arg1),
                                    static_cast<uid_t>(arg2), static_cast<gid_t>(arg3),
                                    static_cast<int>(arg4), capio_tid());
}

#endif // CAPIO_POSIX_HANDLERS_FCHOWN_HPP

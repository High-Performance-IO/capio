#ifndef CAPIO_POSIX_HANDLERS_FGETXATTR_HPP
#define CAPIO_POSIX_HANDLERS_FGETXATTR_HPP

#include "handlers/capio_attribute.hpp"
#include "utils/tid.hpp"

#if defined(SYS_getxattr)
inline CPResult_t getxattr_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                   long arg5) {
    return CapioAttribute::getxattr(reinterpret_cast<const char *>(arg0), capio_tid());
}
#endif

#if defined(SYS_lgetxattr)
inline CPResult_t lgetxattr_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                    long arg5) {
    return CapioAttribute::lgetxattr(reinterpret_cast<const char *>(arg0), capio_tid());
}
#endif

#if defined(SYS_flistxattr)
inline CPResult_t flistxattr_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                     long arg5) {
    return CapioAttribute::flistxattr(static_cast<int>(arg0), capio_tid());
}
#endif

#if defined(SYS_fgetxattr)
inline CPResult_t fgetxattr_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                    long arg5) {
    return CapioAttribute::fgetxattr(static_cast<int>(arg0), reinterpret_cast<const char *>(arg1),
                                     capio_tid());
}
#endif

#endif // CAPIO_POSIX_HANDLERS_FGETXATTR_HPP

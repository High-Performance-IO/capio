#ifndef CAPIO_POSIX_HANDLERS_FCHMOD_HPP
#define CAPIO_POSIX_HANDLERS_FCHMOD_HPP

#include "handlers/capio_metadata.hpp"
#include "utils/tid.hpp"

inline CPResult_t fchmod_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    return CapioMetadata::fchmod(static_cast<int>(arg0), static_cast<mode_t>(arg1), capio_tid());
}

inline CPResult_t chmod_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    return CapioMetadata::chmod(reinterpret_cast<const char *>(arg0), static_cast<mode_t>(arg1),
                                capio_tid());
}

inline CPResult_t fchmodat_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                   long arg5) {
    return CapioMetadata::fchmodat(static_cast<int>(arg0), reinterpret_cast<const char *>(arg1),
                                   static_cast<mode_t>(arg2), capio_tid());
}

#endif // CAPIO_POSIX_HANDLERS_FCHMOD_HPP

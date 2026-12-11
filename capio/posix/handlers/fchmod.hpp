#ifndef CAPIO_POSIX_HANDLERS_FCHMOD_HPP
#define CAPIO_POSIX_HANDLERS_FCHMOD_HPP

#include "utils/cache.hpp"
#include "utils/common.hpp"
#include "utils/filesystem.hpp"
#include "utils/metadata.hpp"
#include "utils/tid.hpp"

CPResult_t fchmod_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    int fd = static_cast<int>(arg0);
    START_LOG(capio_tid(), "call(fd=%d)", fd);

    if (!fd_table->contains(fd)) {
        LOG("Syscall refers to file not handled by capio. Skipping it!");
        return CAPIO_TO_KERNEL;
    }

    MEMORY_MODE({
        const auto mode = static_cast<mode_t>(arg1) & 07777;
        return setattr_request(fd, {}, mode, CAPIO_ATTRIBUTE_UNCHANGED, CAPIO_ATTRIBUTE_UNCHANGED,
                               capio_tid()) < 0
                   ? -ENOENT
                   : 0;
    })
    FS_MODE({
        // The kernel runs it, once the file is there
        consent_request_cache->consent_request(fd_table->path(fd), capio_tid(), __FUNCTION__);
        return CAPIO_TO_KERNEL;
    })
}

CPResult_t chmod_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    return capio_change_metadata(AT_FDCWD, reinterpret_cast<const char *>(arg0), 0, capio_tid(),
                                 static_cast<mode_t>(arg1) & 07777, CAPIO_ATTRIBUTE_UNCHANGED,
                                 CAPIO_ATTRIBUTE_UNCHANGED);
}

CPResult_t fchmodat_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    // The kernel's fchmodat has no flags argument: fchmodat2 added it.
    return capio_change_metadata(static_cast<int>(arg0), reinterpret_cast<const char *>(arg1), 0,
                                 capio_tid(), static_cast<mode_t>(arg2) & 07777,
                                 CAPIO_ATTRIBUTE_UNCHANGED, CAPIO_ATTRIBUTE_UNCHANGED);
}

#endif // CAPIO_POSIX_HANDLERS_FCHMOD_HPP

#ifndef CAPIO_POSIX_HANDLERS_FCHOWN_HPP
#define CAPIO_POSIX_HANDLERS_FCHOWN_HPP

#include "utils/cache.hpp"
#include "utils/common.hpp"
#include "utils/filesystem.hpp"
#include "utils/metadata.hpp"
#include "utils/tid.hpp"

CPResult_t fchown_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    int fd = static_cast<int>(arg0);
    START_LOG(capio_tid(), "call(fd=%d)", fd);

    if (!fd_table->contains(fd)) {
        LOG("Syscall refers to file not handled by capio. Skipping it!");
        return CAPIO_TO_KERNEL;
    }

    MEMORY_MODE({
        return setattr_request(fd, {}, CAPIO_ATTRIBUTE_UNCHANGED, static_cast<uid_t>(arg1),
                               static_cast<gid_t>(arg2), capio_tid()) < 0
                   ? -ENOENT
                   : 0;
    })
    FS_MODE({
        // The kernel runs it, once the file is there
        consent_request_cache->consent_request(fd_table->path(fd), capio_tid(), __FUNCTION__);
        return CAPIO_TO_KERNEL;
    })
}

CPResult_t chown_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    return capio_change_metadata(AT_FDCWD, reinterpret_cast<const char *>(arg0), 0, capio_tid(),
                                 CAPIO_ATTRIBUTE_UNCHANGED, static_cast<uid_t>(arg1),
                                 static_cast<gid_t>(arg2));
}

CPResult_t fchownat_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    return capio_change_metadata(static_cast<int>(arg0), reinterpret_cast<const char *>(arg1),
                                 static_cast<int>(arg4), capio_tid(), CAPIO_ATTRIBUTE_UNCHANGED,
                                 static_cast<uid_t>(arg2), static_cast<gid_t>(arg3));
}

#endif // CAPIO_POSIX_HANDLERS_FCHOWN_HPP

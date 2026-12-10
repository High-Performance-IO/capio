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
        // Upon success fchown shall return 0
        // Since capio does not handle permission, we will be
        // Upon the assumption that all the operations occurs with success
        LOG("File is present in capio. Ignoring fchown operation");
        return 0;
    })
    FS_MODE({
        // The kernel runs it, once the file is there
        consent_request_cache->consent_request(fd_table->path(fd), capio_tid(), __FUNCTION__);
        return CAPIO_TO_KERNEL;
    })
}

CPResult_t chown_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    return capio_metadata_access("chown", AT_FDCWD, reinterpret_cast<const char *>(arg0), 0,
                                 capio_tid());
}

CPResult_t fchownat_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    return capio_metadata_access("fchownat", static_cast<int>(arg0),
                                 reinterpret_cast<const char *>(arg1), static_cast<int>(arg4),
                                 capio_tid());
}

#endif // CAPIO_POSIX_HANDLERS_FCHOWN_HPP

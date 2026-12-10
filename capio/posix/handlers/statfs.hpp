#ifndef CAPIO_POSIX_HANDLERS_STATFS_HPP
#define CAPIO_POSIX_HANDLERS_STATFS_HPP

#if defined(SYS_fstatfs)

#include "utils/cache.hpp"
#include "utils/tid.hpp"
#include "utils/types.hpp"

CPResult_t fstatfs_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    auto fd = static_cast<int>(arg0);
    START_LOG(capio_tid(), "call(fd=%d, buf=0x%08x)", fd, arg1);

    if (!fd_table->contains(fd)) {
        return CAPIO_TO_KERNEL;
    }
    MEMORY_MODE({
        auto *buf = reinterpret_cast<struct statfs *>(arg1);
        return syscall_no_intercept(SYS_statfs, get_capio_dir().c_str(), buf);
    })
    FS_MODE({
        // The kernel runs it, once the file is there
        consent_request_cache->consent_request(fd_table->path(fd), capio_tid(), __FUNCTION__);
        return CAPIO_TO_KERNEL;
    })
}

#endif // SYS_fstatfs
#endif // CAPIO_POSIX_HANDLERS_STATFS_HPP

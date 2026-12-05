#ifndef CAPIO_POSIX_HANDLERS_ACCESS_HPP
#define CAPIO_POSIX_HANDLERS_ACCESS_HPP

#if defined(SYS_access) || defined(SYS_faccessat) || defined(SYS_faccessat2)

#include "utils/common.hpp"
#include "utils/filesystem.hpp"
#include "utils/tid.hpp"

inline CPResult_t capio_faccessat(int dirfd, const std::string_view &pathname, mode_t mode,
                                  int flags, long tid) {
    START_LOG(tid, "call(dirfd=%d, pathname=%s, mode=%o, flags=%X)", dirfd, pathname.data(), mode,
              flags);

    if (is_forbidden_path(pathname)) {
        LOG("Path %s is forbidden: skip", pathname.data());
        return CAPIO_TO_KERNEL;
    }

    std::filesystem::path path(pathname);
    if (path.is_relative()) {
        if (dirfd == AT_FDCWD) {
            path = capio_posix_realpath(pathname);
            if (path.empty()) {
                return -ENOENT;
            }
        } else {
            if (!is_directory(dirfd)) {
                LOG("dirfd does not point to a directory");
                return CAPIO_TO_KERNEL;
            }
            const std::filesystem::path dir_path = get_dir_path(dirfd);
            if (dir_path.empty()) {
                return CAPIO_TO_KERNEL;
            }
            path = (dir_path / path).lexically_normal();
        }
    }

    if (!is_capio_path(path)) {
        return CAPIO_TO_KERNEL;
    }
    MEMORY_MODE({
        const off64_t res = access_request(path, tid);
        if (res == CAPIO_REPLY_EXCLUDED) {
            return CAPIO_TO_KERNEL;
        }
        // The server answers -1 for a CAPIO path it has no location for
        return res < 0 ? -ENOENT : res;
    })
    FS_MODE({
        // The kernel runs it, once the file is there
        consent_request_cache->consent_request(path, tid, __FUNCTION__);
        return CAPIO_TO_KERNEL;
    })
}

CPResult_t access_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    const std::string_view pathname(reinterpret_cast<const char *>(arg0));
    auto mode = static_cast<mode_t>(arg1);

    return capio_faccessat(AT_FDCWD, pathname, mode, 0, capio_tid());
}

CPResult_t faccessat_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    auto dirfd = static_cast<int>(arg0);
    const std::string_view pathname(reinterpret_cast<const char *>(arg1));
    auto mode  = static_cast<mode_t>(arg2);
    auto flags = static_cast<int>(arg3);

    return capio_faccessat(dirfd, pathname, mode, flags, capio_tid());
}

#endif // SYS_access || SYS_faccessat || SYS_faccessat2
#endif // CAPIO_POSIX_HANDLERS_ACCESS_HPP

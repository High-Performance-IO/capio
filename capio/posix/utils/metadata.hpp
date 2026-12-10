#ifndef CAPIO_POSIX_UTILS_METADATA_HPP
#define CAPIO_POSIX_UTILS_METADATA_HPP

#include <cerrno>
#include <fcntl.h>
#include <filesystem>

#include "cache.hpp"
#include "common.hpp"
#include "filesystem.hpp"
#include "requests.hpp"

/*
 * chmod, fchmodat, chown and fchownat. With AT_EMPTY_PATH and an empty path, the target is dirfd
 * itself. A path that is not a CAPIO one goes to the kernel.
 *
 * In the FS variant the file is on the file system, so the kernel runs the call, once the file is
 * there.
 *
 * The memory variant keeps no permissions or owners, so these calls change nothing: the result is
 * 0 for a CAPIO path the server has a location for, and -ENOENT for one it has none for.
 *
 * TODO: keep the mode and owner of CAPIO files in the memory variant, so that these calls change
 * them and stat reports them.
 */
inline CPResult_t capio_metadata_access(int dirfd, const char *pathname, int flags, long tid) {
    START_LOG(tid, "call(dirfd=%d, pathname=%s, flags=%X)", dirfd, pathname, flags);

    if (pathname[0] == '\0' && (flags & AT_EMPTY_PATH)) {
        if (!fd_table->contains(dirfd)) {
            return CAPIO_TO_KERNEL;
        }
        FS_MODE({
            consent_request_cache->consent_request(fd_table->path(dirfd), tid, __FUNCTION__);
            return CAPIO_TO_KERNEL;
        })
        return 0;
    }
    if (is_forbidden_path(pathname)) {
        LOG("Path %s is forbidden: skip", pathname);
        return CAPIO_TO_KERNEL;
    }

    std::filesystem::path path(pathname);
    if (path.is_relative()) {
        if (dirfd == AT_FDCWD) {
            path = capio_posix_realpath(path);
        } else if (is_directory(dirfd)) {
            const std::filesystem::path dir_path = get_dir_path(dirfd);
            if (dir_path.empty()) {
                return CAPIO_TO_KERNEL;
            }
            path = (dir_path / path).lexically_normal();
        } else {
            return CAPIO_TO_KERNEL;
        }
    }
    if (path.empty() || !is_capio_path(path)) {
        return CAPIO_TO_KERNEL;
    }
    FS_MODE({
        consent_request_cache->consent_request(path, tid, __FUNCTION__);
        return CAPIO_TO_KERNEL;
    })

    const off64_t res = access_request(path, tid);
    if (res == CAPIO_REPLY_EXCLUDED) {
        return CAPIO_TO_KERNEL;
    }
    if (res < 0) {
        LOG("The server has no location for CAPIO path %s", path.c_str());
        return -ENOENT;
    }
    LOG("Path %s is a CAPIO file. Ignoring the operation", path.c_str());
    return 0;
}

#endif // CAPIO_POSIX_UTILS_METADATA_HPP

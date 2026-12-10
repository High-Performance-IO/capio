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
 * chmod, fchmodat, chown and fchownat: they set @p mode, @p uid and @p gid, of which those equal to
 * CAPIO_ATTRIBUTE_UNCHANGED are left as they are. With AT_EMPTY_PATH and an empty path, the target
 * is dirfd itself. A path that is not a CAPIO one goes to the kernel.
 *
 * In the FS variant the file is on the file system, so the kernel runs the call, once the file is
 * there. The memory variant tells the server, which keeps them and reports them to stat. It does
 * not check them: every call on a CAPIO file is allowed.
 */
inline CPResult_t capio_change_metadata(int dirfd, const char *pathname, int flags, long tid,
                                        const mode_t mode, const uid_t uid, const gid_t gid) {
    START_LOG(tid, "call(dirfd=%d, pathname=%s, flags=%X)", dirfd, pathname, flags);

    if (pathname[0] == '\0' && (flags & AT_EMPTY_PATH)) {
        if (!fd_table->contains(dirfd)) {
            return CAPIO_TO_KERNEL;
        }
        FS_MODE({
            consent_request_cache->consent_request(fd_table->path(dirfd), tid, __FUNCTION__);
            return CAPIO_TO_KERNEL;
        })
        return setattr_request(dirfd, {}, mode, uid, gid, tid) < 0 ? -ENOENT : 0;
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

    const off64_t res = setattr_request(-1, path, mode, uid, gid, tid);
    if (res == CAPIO_REPLY_EXCLUDED) {
        return CAPIO_TO_KERNEL;
    }
    if (res < 0) {
        LOG("The server has no location for CAPIO path %s", path.c_str());
        return -ENOENT;
    }
    return 0;
}

#endif // CAPIO_POSIX_UTILS_METADATA_HPP

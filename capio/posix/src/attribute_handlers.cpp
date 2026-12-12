#include "handlers/attribute_handlers.hpp"

#include "utils/cache.hpp"
#include "utils/common.hpp"
#include "utils/data.hpp"
#include "utils/filesystem.hpp"
#include "utils/requests.hpp"
#include "utils/tid.hpp"
#include "utils/umask.hpp"

#include <cerrno>
#include <fcntl.h>
#include <filesystem>

CPResult_t AttributeHandlers::capio_change_metadata(int dirfd, const char *pathname, int flags,
                                                    long tid, const mode_t mode, const uid_t uid,
                                                    const gid_t gid) {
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

CPResult_t AttributeHandlers::capio_fchmod(const int fd, const mode_t mode) {
    START_LOG(capio_tid(), "call(fd=%d)", fd);

    if (!fd_table->contains(fd)) {
        LOG("Syscall refers to file not handled by capio. Skipping it!");
        return CAPIO_TO_KERNEL;
    }

    MEMORY_MODE({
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

CPResult_t AttributeHandlers::capio_fchown(const int fd, const uid_t uid, const gid_t gid) {
    START_LOG(capio_tid(), "call(fd=%d)", fd);

    if (!fd_table->contains(fd)) {
        LOG("Syscall refers to file not handled by capio. Skipping it!");
        return CAPIO_TO_KERNEL;
    }

    MEMORY_MODE({
        return setattr_request(fd, {}, CAPIO_ATTRIBUTE_UNCHANGED, uid, gid, capio_tid()) < 0
                   ? -ENOENT
                   : 0;
    })
    FS_MODE({
        // The kernel runs it, once the file is there
        consent_request_cache->consent_request(fd_table->path(fd), capio_tid(), __FUNCTION__);
        return CAPIO_TO_KERNEL;
    })
}

#if defined(SYS_getxattr)
CPResult_t AttributeHandlers::capio_getxattr([[maybe_unused]] const char *path) {
    START_LOG(capio_tid(), "call(path=%s)", path);

    MEMORY_MODE({
        if (is_capio_path(capio_posix_realpath(path))) {
            return -ENOTSUP;
        }
    })
    return CAPIO_TO_KERNEL;
}
#endif

#if defined(SYS_lgetxattr)
CPResult_t AttributeHandlers::capio_lgetxattr([[maybe_unused]] const char *path) {
    START_LOG(capio_tid(), "call(path=%s)", path);

    MEMORY_MODE({
        if (is_capio_path(capio_posix_realpath(path))) {
            return -ENOTSUP;
        }
    })
    return CAPIO_TO_KERNEL;
}
#endif

#if defined(SYS_flistxattr)
CPResult_t AttributeHandlers::capio_flistxattr([[maybe_unused]] const int fd) {
    START_LOG(capio_tid(), "call(fd=%d)", fd);

    MEMORY_MODE({
        if (fd_table->contains(fd)) {
            return -ENOTSUP;
        }
    })
    return CAPIO_TO_KERNEL;
}
#endif

#if defined(SYS_fgetxattr)
CPResult_t AttributeHandlers::capio_fgetxattr([[maybe_unused]] const int fd,
                                              [[maybe_unused]] const std::string_view name) {
    START_LOG(capio_tid(), "call(fd=%d, name=%s)", fd, name.data());

    MEMORY_MODE({
        if (fd_table->contains(fd)) {
            // Asked by tools such as ls and cp: a CAPIO file has no access control list
            if (name == "system.posix_acl_access") {
                return -ENODATA;
            }
            throw CapioUnimplementedException("fgetxattr of " + std::string(name));
        }
    })
    return CAPIO_TO_KERNEL;
}
#endif

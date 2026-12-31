/**
 * @file capio_metadata.cpp
 * @brief Implementation of CapioMetadata for file-attribute and extended-attribute syscalls.
 */

#include "handlers/capio_metadata.hpp"

#include <cerrno>
#include <filesystem>
#include <string>

#include <fcntl.h>

#include "common/path.hpp"
#include "utils/cache.hpp"
#include "utils/client_requests.hpp"
#include "utils/common.hpp"
#include "utils/path_resolver.hpp"
#include "utils/process_state.hpp"
#include "utils/thread_context.hpp"

CPResult_t CapioMetadata::changeMetadata(int dirfd, const char *pathname, int flags,
                                         const mode_t mode, const uid_t uid, const gid_t gid) {
    START_LOG(ThreadContext::currentTid(), "call(dirfd=%d, pathname=%s, flags=%X)", dirfd,
              pathname == nullptr ? "(null)" : pathname, flags);

    if (pathname == nullptr) {
        return -EFAULT;
    }
    if (pathname[0] == '\0' && (flags & AT_EMPTY_PATH)) {
        if (!fd_table->isFile(dirfd)) {
            return CAPIO_TO_KERNEL;
        }
        FS_MODE({
            cache->requestConsent(fd_table->path(dirfd), __FUNCTION__);
            return CAPIO_TO_KERNEL;
        })
        return client_requests->setattr(dirfd, {}, mode, uid, gid) < 0 ? -ENOENT : 0;
    }
    if (is_forbidden_path(pathname)) {
        LOG("Path %s is forbidden: skip", pathname);
        return CAPIO_TO_KERNEL;
    }

    std::filesystem::path path(pathname);
    if (path.is_relative()) {
        if (dirfd == AT_FDCWD) {
            path = PathResolver::posixRealpath(path);
        } else {
            const std::filesystem::path dir_path = PathResolver::dirPath(dirfd);
            if (dir_path.empty()) {
                return CAPIO_TO_KERNEL;
            }
            path = (dir_path / path).lexically_normal();
        }
    }
    if (path.empty() || !PathResolver::isCapioPath(path)) {
        return CAPIO_TO_KERNEL;
    }
    FS_MODE({
        cache->requestConsent(path, __FUNCTION__);
        return CAPIO_TO_KERNEL;
    })

    const off64_t res = client_requests->setattr(-1, path, mode, uid, gid);
    if (res == CAPIO_REPLY_EXCLUDED) {
        return CAPIO_TO_KERNEL;
    }
    if (res < 0) {
        LOG("The server has no location for CAPIO path %s", path.c_str());
        return -ENOENT;
    }
    return 0;
}

CPResult_t CapioMetadata::chmod(const char *pathname, const mode_t mode) {
    return changeMetadata(AT_FDCWD, pathname, 0, mode & 07777, CAPIO_ATTRIBUTE_UNCHANGED,
                          CAPIO_ATTRIBUTE_UNCHANGED);
}

CPResult_t CapioMetadata::fchmodat(const int dirfd, const char *pathname, const mode_t mode) {
    // The kernel's fchmodat has no flags argument: fchmodat2 added it.
    return changeMetadata(dirfd, pathname, 0, mode & 07777, CAPIO_ATTRIBUTE_UNCHANGED,
                          CAPIO_ATTRIBUTE_UNCHANGED);
}

CPResult_t CapioMetadata::fchmod(const int fd, [[maybe_unused]] const mode_t mode) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%d)", fd);

    if (!fd_table->isFile(fd)) {
        LOG("Syscall refers to file not handled by capio. Skipping it!");
        return CAPIO_TO_KERNEL;
    }

    MEMORY_MODE({
        const auto permissions = mode & 07777;
        return client_requests->setattr(fd, {}, permissions, CAPIO_ATTRIBUTE_UNCHANGED,
                                        CAPIO_ATTRIBUTE_UNCHANGED) < 0
                   ? -ENOENT
                   : 0;
    })
    FS_MODE({
        // The kernel runs it, once the file is there
        cache->requestConsent(fd_table->path(fd), __FUNCTION__);
        return CAPIO_TO_KERNEL;
    })
}

CPResult_t CapioMetadata::chown(const char *pathname, const uid_t uid, const gid_t gid) {
    return changeMetadata(AT_FDCWD, pathname, 0, static_cast<mode_t>(CAPIO_ATTRIBUTE_UNCHANGED),
                          uid, gid);
}

CPResult_t CapioMetadata::fchownat(const int dirfd, const char *pathname, const uid_t uid,
                                   const gid_t gid, const int flags) {
    return changeMetadata(dirfd, pathname, flags, static_cast<mode_t>(CAPIO_ATTRIBUTE_UNCHANGED),
                          uid, gid);
}

CPResult_t CapioMetadata::fchown(const int fd, [[maybe_unused]] const uid_t uid,
                                 [[maybe_unused]] const gid_t gid) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%d)", fd);

    if (!fd_table->isFile(fd)) {
        LOG("Syscall refers to file not handled by capio. Skipping it!");
        return CAPIO_TO_KERNEL;
    }

    MEMORY_MODE({
        return client_requests->setattr(fd, {}, static_cast<mode_t>(CAPIO_ATTRIBUTE_UNCHANGED), uid,
                                        gid) < 0
                   ? -ENOENT
                   : 0;
    })
    FS_MODE({
        // The kernel runs it, once the file is there
        cache->requestConsent(fd_table->path(fd), __FUNCTION__);
        return CAPIO_TO_KERNEL;
    })
}

CPResult_t CapioMetadata::getxattr([[maybe_unused]] const char *path) {
    START_LOG(ThreadContext::currentTid(), "call(path=%s)", path);

    MEMORY_MODE({
        if (PathResolver::isCapioPath(PathResolver::posixRealpath(path))) {
            return -ENOTSUP;
        }
    })
    return CAPIO_TO_KERNEL;
}

CPResult_t CapioMetadata::lgetxattr(const char *path) {
    // CAPIO paths have no symlinks
    return getxattr(path);
}

CPResult_t CapioMetadata::flistxattr([[maybe_unused]] const int fd) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%d)", fd);

    MEMORY_MODE({
        if (fd_table->isFile(fd)) {
            return -ENOTSUP;
        }
    })
    return CAPIO_TO_KERNEL;
}

CPResult_t CapioMetadata::fgetxattr([[maybe_unused]] const int fd,
                                    [[maybe_unused]] const std::string_view name) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%d, name=%s)", fd, name.data());

    MEMORY_MODE({
        if (fd_table->isFile(fd)) {
            // Asked by tools such as ls and cp: a CAPIO file has no access control list
            if (name == "system.posix_acl_access") {
                return -ENODATA;
            }
            throw CapioUnimplementedException("fgetxattr of " + std::string(name));
        }
    })
    return CAPIO_TO_KERNEL;
}

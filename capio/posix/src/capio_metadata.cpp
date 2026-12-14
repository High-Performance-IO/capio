#include "handlers/capio_metadata.hpp"

#include <cerrno>
#include <filesystem>
#include <string>

#include <fcntl.h>

#include "common/path.hpp"
#include "utils/cache.hpp"
#include "utils/capio_process_state.hpp"
#include "utils/client_requests.hpp"
#include "utils/common.hpp"
#include "utils/thread_context.hpp"

CPResult_t CapioMetadata::changeMetadata(int dirfd, const char *pathname, int flags,
                                         const mode_t mode, const uid_t uid, const gid_t gid,
                                         long tid) {
    START_LOG(tid, "call(dirfd=%d, pathname=%s, flags=%X)", dirfd, pathname, flags);

    if (pathname[0] == '\0' && (flags & AT_EMPTY_PATH)) {
        if (!fd_table->contains(dirfd)) {
            return CAPIO_TO_KERNEL;
        }
        FS_MODE({
            cache->requestConsent(fd_table->path(dirfd), tid, __FUNCTION__);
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
            path = process_state->posixRealpath(path);
        } else if (CapioProcessState::isDirectory(dirfd)) {
            const std::filesystem::path dir_path = process_state->dirPath(dirfd);
            if (dir_path.empty()) {
                return CAPIO_TO_KERNEL;
            }
            path = (dir_path / path).lexically_normal();
        } else {
            return CAPIO_TO_KERNEL;
        }
    }
    if (path.empty() || !CapioProcessState::isCapioPath(path)) {
        return CAPIO_TO_KERNEL;
    }
    FS_MODE({
        cache->requestConsent(path, tid, __FUNCTION__);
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

CPResult_t CapioMetadata::chmod(const char *pathname, const mode_t mode, const long tid) {
    return changeMetadata(AT_FDCWD, pathname, 0, mode & 07777, CAPIO_ATTRIBUTE_UNCHANGED,
                          CAPIO_ATTRIBUTE_UNCHANGED, tid);
}

CPResult_t CapioMetadata::fchmodat(const int dirfd, const char *pathname, const mode_t mode,
                                   const long tid) {
    // The kernel's fchmodat has no flags argument: fchmodat2 added it.
    return changeMetadata(dirfd, pathname, 0, mode & 07777, CAPIO_ATTRIBUTE_UNCHANGED,
                          CAPIO_ATTRIBUTE_UNCHANGED, tid);
}

CPResult_t CapioMetadata::fchmod(const int fd, [[maybe_unused]] const mode_t mode, const long tid) {
    START_LOG(tid, "call(fd=%d)", fd);

    if (!fd_table->contains(fd)) {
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
        cache->requestConsent(fd_table->path(fd), tid, __FUNCTION__);
        return CAPIO_TO_KERNEL;
    })
}

CPResult_t CapioMetadata::chown(const char *pathname, const uid_t uid, const gid_t gid,
                                const long tid) {
    return changeMetadata(AT_FDCWD, pathname, 0, CAPIO_ATTRIBUTE_UNCHANGED, uid, gid, tid);
}

CPResult_t CapioMetadata::fchownat(const int dirfd, const char *pathname, const uid_t uid,
                                   const gid_t gid, const int flags, const long tid) {
    return changeMetadata(dirfd, pathname, flags, CAPIO_ATTRIBUTE_UNCHANGED, uid, gid, tid);
}

CPResult_t CapioMetadata::fchown(const int fd, [[maybe_unused]] const uid_t uid,
                                 [[maybe_unused]] const gid_t gid, const long tid) {
    START_LOG(tid, "call(fd=%d)", fd);

    if (!fd_table->contains(fd)) {
        LOG("Syscall refers to file not handled by capio. Skipping it!");
        return CAPIO_TO_KERNEL;
    }

    MEMORY_MODE({
        return client_requests->setattr(fd, {}, CAPIO_ATTRIBUTE_UNCHANGED, uid, gid) < 0 ? -ENOENT
                                                                                         : 0;
    })
    FS_MODE({
        // The kernel runs it, once the file is there
        cache->requestConsent(fd_table->path(fd), tid, __FUNCTION__);
        return CAPIO_TO_KERNEL;
    })
}

CPResult_t CapioMetadata::getxattr([[maybe_unused]] const char *path, const long tid) {
    START_LOG(tid, "call(path=%s)", path);

    MEMORY_MODE({
        if (CapioProcessState::isCapioPath(process_state->posixRealpath(path))) {
            return -ENOTSUP;
        }
    })
    return CAPIO_TO_KERNEL;
}

CPResult_t CapioMetadata::lgetxattr(const char *path, const long tid) {
    // CAPIO paths have no symlinks
    return getxattr(path, tid);
}

CPResult_t CapioMetadata::flistxattr([[maybe_unused]] const int fd, const long tid) {
    START_LOG(tid, "call(fd=%d)", fd);

    MEMORY_MODE({
        if (fd_table->contains(fd)) {
            return -ENOTSUP;
        }
    })
    return CAPIO_TO_KERNEL;
}

CPResult_t CapioMetadata::fgetxattr([[maybe_unused]] const int fd,
                                    [[maybe_unused]] const std::string_view name, const long tid) {
    START_LOG(tid, "call(fd=%d, name=%s)", fd, name.data());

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

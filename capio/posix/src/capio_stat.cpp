#include "handlers/capio_stat.hpp"

#include <filesystem>
#include <string>

#include <fcntl.h>
#include <sys/syscall.h>
#include <sys/vfs.h>

#include "common/env.hpp"

#include "utils/cache.hpp"
#include "utils/capio_process_state.hpp"
#include "utils/client_requests.hpp"
#include "utils/common.hpp"
#include "utils/thread_context.hpp"

blkcnt_t CapioStat::nblocks(off64_t file_size) {
    return (file_size % 4096 == 0) ? (file_size / 512) : (file_size / 512 + 8);
}

void CapioStat::fillStatbuf(struct stat *statbuf, const struct stat &file, ino_t inode) {
    START_LOG(ThreadContext::currentTid(),
              "call(statbuf=0x%08x, file_size=%ld, mode=%o, inode=%ul)", statbuf, file.st_size,
              file.st_mode, inode);

    *statbuf = file; // size, kind, permissions, owner and times
    if (S_ISDIR(file.st_mode)) {
        statbuf->st_size = 4096;
    }
    statbuf->st_dev     = 100;
    statbuf->st_ino     = inode;
    statbuf->st_nlink   = 1;
    statbuf->st_rdev    = 0;
    statbuf->st_blksize = 4096;
    statbuf->st_blocks  = (statbuf->st_size < 4096) ? 8 : nblocks(statbuf->st_size);
}

void CapioStat::fillStatxbuf(struct statx *statxbuf, const struct stat &file, ino_t inode,
                             int mask) {
    const off64_t file_size = S_ISDIR(file.st_mode) ? 4096 : file.st_size;
    START_LOG(ThreadContext::currentTid(), "call(filesize=%ld, mode=%o, inode=%d, mask=%d)",
              file_size, file.st_mode, inode, mask);

    const auto time = [](const timespec &from) {
        return statx_timestamp{from.tv_sec, static_cast<__u32>(from.tv_nsec), 0};
    };
    statxbuf->stx_mode            = file.st_mode;
    statxbuf->stx_mask            = STATX_BASIC_STATS | STATX_BTIME;
    statxbuf->stx_attributes_mask = 0;
    statxbuf->stx_blksize         = 4096;
    statxbuf->stx_nlink           = 1;
    statxbuf->stx_uid             = file.st_uid;
    statxbuf->stx_gid             = file.st_gid;
    statxbuf->stx_ino             = inode;
    statxbuf->stx_size            = file_size;
    statxbuf->stx_blocks          = (file_size < 4096) ? 8 : nblocks(file_size);
    statxbuf->stx_atime           = time(file.st_atim);
    statxbuf->stx_btime           = time(file.st_atim); // the server never updates the access time
    statxbuf->stx_ctime           = time(file.st_ctim);
    statxbuf->stx_mtime           = time(file.st_mtim);
}

CPResult_t CapioStat::statResolved(const std::string_view &pathname, struct stat *statbuf,
                                   long tid) {
    START_LOG(tid, "call(absolute_path=%s, statbuf=0x%08x)", pathname.data(), statbuf);

    if (is_forbidden_path(pathname)) {
        LOG("Path %s is forbidden: skip", pathname.data());
        return CAPIO_TO_KERNEL;
    }

    const std::filesystem::path absolute_path(pathname);
    if (CapioProcessState::isCapioPath(absolute_path)) {
        MEMORY_MODE({
            cache->flushWrites();
            const auto file = client_requests->stat(absolute_path);
            if (file.st_size == -1) {
                return -ENOENT;
            }

            if (file.st_size == CAPIO_REPLY_EXCLUDED) {
                return CAPIO_TO_KERNEL;
            }

            if (statbuf == nullptr) { // the file is not on disk: the kernel cannot tell
                return -EFAULT;
            }
            fillStatbuf(statbuf, file, std::hash<std::string>{}(absolute_path));
            return 0;
        })
        FS_MODE({
            // The kernel runs it, once the file is there
            cache->requestConsent(absolute_path, tid, __FUNCTION__);
            return CAPIO_TO_KERNEL;
        })
    }
    return CAPIO_TO_KERNEL;
}

CPResult_t CapioStat::statPath(const std::string_view &pathname, struct stat *statbuf, long tid) {
    START_LOG(tid, "call(path=%s, buf=0x%08x)", pathname.data(), statbuf);

    if (is_forbidden_path(pathname)) {
        LOG("Path %s is forbidden: skip", pathname.data());
        return CAPIO_TO_KERNEL;
    }

    const std::filesystem::path absolute_path = process_state->posixRealpath(pathname);
    if (absolute_path.empty()) {
        return -ENOENT;
    }
    return statResolved(absolute_path.native(), statbuf, tid);
}

CPResult_t CapioStat::statAt(int dirfd, const std::string_view &pathname, struct stat *statbuf,
                             int flags, long tid) {
    START_LOG(tid, "call(dirfd=%ld, pathname=%s, statbuf=0x%08x, flags=%X)", dirfd, pathname.data(),
              statbuf, flags);

    if (is_forbidden_path(pathname)) {
        LOG("Path %s is forbidden: skip", pathname.data());
        return CAPIO_TO_KERNEL;
    }

    std::filesystem::path path(pathname);
    if (path.empty() && (flags & AT_EMPTY_PATH) == AT_EMPTY_PATH) {
        if (dirfd == AT_FDCWD) { // operate on currdir
            return statResolved(process_state->currentDir().native(), statbuf, tid);
        } else { // operate on dirfd. in this case dirfd can refer to any type of file
            return fstat(dirfd, statbuf, tid);
        }
    } else if (path.is_relative()) {
        if (dirfd == AT_FDCWD) {
            // pathname is interpreted relative to currdir
            return statPath(path.native(), statbuf, tid);
        } else {
            if (!CapioProcessState::isDirectory(dirfd)) {
                return CAPIO_TO_KERNEL; // ENOTDIR or EBADF, as the kernel tells
            }
            const std::filesystem::path dir_path = process_state->dirPath(dirfd);
            if (dir_path.empty()) {
                return CAPIO_TO_KERNEL;
            }
            path = (dir_path / path).lexically_normal();
            return statResolved(path.native(), statbuf, tid);
        }
    } else {
        return statResolved(path.native(), statbuf, tid);
    }
}

CPResult_t CapioStat::statxAt(int dirfd, const std::string_view &pathname, int flags, int mask,
                              struct statx *statxbuf, long tid) {
    START_LOG(tid, "call(dirfd=%d, pathname=%s, flags=%d, mask=%d, statxbuf=0x%08x)", dirfd,
              pathname.data(), flags, mask, statxbuf);

    if (is_forbidden_path(pathname)) {
        LOG("Path %s is forbidden: skip", pathname.data());
        return CAPIO_TO_KERNEL;
    }

    std::filesystem::path path(pathname);
    if (path.empty() && (flags & AT_EMPTY_PATH) == AT_EMPTY_PATH) {
        LOG("pathname is empty and AT_EMPTY_PATH is set");
        if (dirfd == AT_FDCWD) { // operate on currdir
            LOG("dirfd is AT_FDCWD");
            path = process_state->currentDir();
        } else { // operate on dirfd. in this case dirfd can refer to any type of file
            if (fd_table->contains(dirfd)) {
                path = fd_table->path(dirfd);
            } else {
                LOG("dirfd is not a CAPIO descriptor");
                return CAPIO_TO_KERNEL;
            }
        }
    } else {
        if (path.is_relative()) {
            if (dirfd == AT_FDCWD) {
                LOG("dirfd is AT_FDCWD");
                path = process_state->posixRealpath(path);
                if (path.empty()) {
                    LOG("pathname does not resolve");
                    return -ENOENT;
                }
            } else {
                if (!CapioProcessState::isDirectory(dirfd)) {
                    LOG("dirfd is not a directory");
                    return CAPIO_TO_KERNEL; // ENOTDIR or EBADF, as the kernel tells
                }
                const std::filesystem::path dir_path = process_state->dirPath(dirfd);
                if (dir_path.empty()) {
                    LOG("the path of dirfd is not known");
                    return CAPIO_TO_KERNEL;
                }
                path = (dir_path / path).lexically_normal();
            }
        }
        if (!CapioProcessState::isCapioPath(path)) {
            LOG("not a CAPIO path");
            return CAPIO_TO_KERNEL;
        }
    }

    MEMORY_MODE({
        cache->flushWrites();
        const auto file = client_requests->stat(path);
        if (file.st_size == -1) {
            return -ENOENT;
        }
        if (file.st_size == CAPIO_REPLY_EXCLUDED) {
            return CAPIO_TO_KERNEL;
        }
        fillStatxbuf(statxbuf, file, std::hash<std::string>{}(path), mask);
        return 0;
    })
    FS_MODE({
        // The kernel runs it, once the file is there
        cache->requestConsent(path, tid, __FUNCTION__);
        return CAPIO_TO_KERNEL;
    })
}

CPResult_t CapioStat::fstat(int fd, struct stat *statbuf, long tid) {
    START_LOG(tid, "call(fd=%d, statbuf=0x%08x)", fd, statbuf);

    if (fd_table->contains(fd)) {
        MEMORY_MODE({
            cache->flushWrites();
            const auto file = client_requests->fstat(fd);
            if (file.st_size == -1) {
                return -ENOENT;
            }
            if (statbuf == nullptr) { // the file is not on disk: the kernel cannot tell
                return -EFAULT;
            }
            fillStatbuf(statbuf, file, std::hash<std::string>{}(fd_table->path(fd)));
            return 0;
        })
        FS_MODE({
            // The kernel runs it, once the file is there
            cache->requestConsent(fd_table->path(fd), tid, __FUNCTION__);
            return CAPIO_TO_KERNEL;
        })
    } else {
        return CAPIO_TO_KERNEL;
    }
}

CPResult_t CapioStat::faccessat(int dirfd, const std::string_view &pathname, mode_t mode, int flags,
                                long tid) {
    START_LOG(tid, "call(dirfd=%d, pathname=%s, mode=%o, flags=%X)", dirfd, pathname.data(), mode,
              flags);

    if (is_forbidden_path(pathname)) {
        LOG("Path %s is forbidden: skip", pathname.data());
        return CAPIO_TO_KERNEL;
    }

    std::filesystem::path path(pathname);
    if (path.is_relative()) {
        if (dirfd == AT_FDCWD) {
            path = process_state->posixRealpath(pathname);
            if (path.empty()) {
                return -ENOENT;
            }
        } else {
            if (!CapioProcessState::isDirectory(dirfd)) {
                LOG("dirfd does not point to a directory");
                return CAPIO_TO_KERNEL;
            }
            const std::filesystem::path dir_path = process_state->dirPath(dirfd);
            if (dir_path.empty()) {
                return CAPIO_TO_KERNEL;
            }
            path = (dir_path / path).lexically_normal();
        }
    }

    if (!CapioProcessState::isCapioPath(path)) {
        return CAPIO_TO_KERNEL;
    }
    MEMORY_MODE({
        const off64_t res = client_requests->access(path);
        if (res == CAPIO_REPLY_EXCLUDED) {
            return CAPIO_TO_KERNEL;
        }
        // The server answers -1 for a CAPIO path it has no location for
        return res < 0 ? -ENOENT : res;
    })
    FS_MODE({
        // The kernel runs it, once the file is there
        cache->requestConsent(path, tid, __FUNCTION__);
        return CAPIO_TO_KERNEL;
    })
}

CPResult_t CapioStat::stat(const char *path, struct stat *statbuf, long tid) {
    START_LOG(tid, "call(path=%s)", path != nullptr ? path : "(null)");

    // A null path fails with EFAULT, from the kernel, and a null buffer once the file is found
    if (path == nullptr) {
        return CAPIO_TO_KERNEL;
    }
    return statPath(path, statbuf, tid);
}

CPResult_t CapioStat::lstat(const char *path, struct stat *statbuf, long tid) {
    START_LOG(tid, "call(path=%s)", path != nullptr ? path : "(null)");

    // A null path fails with EFAULT, from the kernel, and a null buffer once the file is found
    if (path == nullptr) {
        return CAPIO_TO_KERNEL;
    }
    return statPath(path, statbuf, tid);
}

CPResult_t CapioStat::fstatat(int dirfd, const char *path, struct stat *statbuf, int flags,
                              long tid) {
    START_LOG(tid, "call(dirfd=%d, path=%s, flags=%d)", dirfd, path != nullptr ? path : "(null)",
              flags);

    // A null path fails with EFAULT, from the kernel. With AT_EMPTY_PATH a null path is the empty
    // one (Linux 6.11): the file of dirfd. A null buffer fails with EFAULT once the file is found.
    if (path == nullptr && (flags & AT_EMPTY_PATH) == 0) {
        return CAPIO_TO_KERNEL;
    }
    return statAt(dirfd, path != nullptr ? path : "", statbuf, flags, tid);
}

CPResult_t CapioStat::statx(int dirfd, const char *path, int flags, int mask, struct statx *buf,
                            long tid) {
    START_LOG(tid, "call(dirfd=%d, path=%s, flags=%d, mask=%d)", dirfd,
              path != nullptr ? path : "(null)", flags, mask);

    // A null path or buffer fails with EFAULT, from the kernel. With AT_EMPTY_PATH a null path is
    // the empty one (Linux 6.11): the file of dirfd.
    if ((path == nullptr && (flags & AT_EMPTY_PATH) == 0) || buf == nullptr) {
        return CAPIO_TO_KERNEL;
    }
    return statxAt(dirfd, path != nullptr ? path : "", flags, mask, buf, tid);
}

CPResult_t CapioStat::fstatfs(int fd, [[maybe_unused]] struct statfs *buf, long tid) {
    START_LOG(tid, "call(fd=%d, buf=0x%08x)", fd, buf);

    if (!fd_table->contains(fd)) {
        return CAPIO_TO_KERNEL;
    }
    MEMORY_MODE(
        { return syscall_no_intercept(SYS_statfs, CapioProcessState::capioDir().c_str(), buf); })
    FS_MODE({
        // The kernel runs it, once the file is there
        cache->requestConsent(fd_table->path(fd), tid, __FUNCTION__);
        return CAPIO_TO_KERNEL;
    })
}

CPResult_t CapioStat::access(const char *path, mode_t mode, long tid) {
    return faccessat(AT_FDCWD, path, mode, 0, tid);
}

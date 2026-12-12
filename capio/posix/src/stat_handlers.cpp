#include "handlers/stat_handlers.hpp"

#include "utils/cache.hpp"
#include "utils/common.hpp"
#include "utils/data.hpp"
#include "utils/filesystem.hpp"
#include "utils/requests.hpp"
#include "utils/tid.hpp"
#include "utils/umask.hpp"

#include "common/env.hpp"
#include "utils/types.hpp"
#include <sys/vfs.h>

#if defined(SYS_fstat) || defined(SYS_lstat) || defined(SYS_newfstatat) || defined(SYS_stat)
blkcnt_t StatHandlers::get_nblocks(off64_t file_size) {
    return (file_size % 4096 == 0) ? (file_size / 512) : (file_size / 512 + 8);
}
#endif

#if defined(SYS_fstat) || defined(SYS_lstat) || defined(SYS_newfstatat) || defined(SYS_stat)
void StatHandlers::fill_statbuf(struct stat *statbuf, const struct stat &file, ino_t inode) {
    START_LOG(capio_tid(), "call(statbuf=0x%08x, file_size=%ld, mode=%o, inode=%ul)", statbuf,
              file.st_size, file.st_mode, inode);

    *statbuf = file; // size, kind, permissions, owner and times
    if (S_ISDIR(file.st_mode)) {
        statbuf->st_size = 4096;
    }
    statbuf->st_dev     = 100;
    statbuf->st_ino     = inode;
    statbuf->st_nlink   = 1;
    statbuf->st_rdev    = 0;
    statbuf->st_blksize = 4096;
    statbuf->st_blocks =
        (statbuf->st_size < 4096) ? 8 : StatHandlers::get_nblocks(statbuf->st_size);
}
#endif

#if defined(SYS_fstat) || defined(SYS_lstat) || defined(SYS_newfstatat) || defined(SYS_stat)
CPResult_t StatHandlers::capio_fstat(int fd, struct stat *statbuf, long tid) {
    START_LOG(tid, "call(fd=%d, statbuf=0x%08x)", fd, statbuf);

    if (fd_table->contains(fd)) {
        MEMORY_MODE({
            write_cache->flush();
            const auto file = fstat_request(fd, tid);
            if (file.st_size == -1) {
                return -ENOENT;
            }
            if (statbuf == nullptr) { // the file is not on disk: the kernel cannot tell
                return -EFAULT;
            }
            StatHandlers::fill_statbuf(statbuf, file, std::hash<std::string>{}(fd_table->path(fd)));
            return 0;
        })
        FS_MODE({
            // The kernel runs it, once the file is there
            consent_request_cache->consent_request(fd_table->path(fd), tid, __FUNCTION__);
            return CAPIO_TO_KERNEL;
        })
    } else {
        return CAPIO_TO_KERNEL;
    }
}
#endif

#if defined(SYS_fstat) || defined(SYS_lstat) || defined(SYS_newfstatat) || defined(SYS_stat)
CPResult_t StatHandlers::capio_lstat(const std::string_view &pathname, struct stat *statbuf,
                                     long tid) {
    START_LOG(tid, "call(absolute_path=%s, statbuf=0x%08x)", pathname.data(), statbuf);

    if (is_forbidden_path(pathname)) {
        LOG("Path %s is forbidden: skip", pathname.data());
        return CAPIO_TO_KERNEL;
    }

    const std::filesystem::path absolute_path(pathname);
    if (is_capio_path(absolute_path)) {
        MEMORY_MODE({
            write_cache->flush();
            const auto file = stat_request(absolute_path, tid);
            if (file.st_size == -1) {
                return -ENOENT;
            }

            if (file.st_size == CAPIO_REPLY_EXCLUDED) {
                return CAPIO_TO_KERNEL;
            }

            if (statbuf == nullptr) { // the file is not on disk: the kernel cannot tell
                return -EFAULT;
            }
            StatHandlers::fill_statbuf(statbuf, file, std::hash<std::string>{}(absolute_path));
            return 0;
        })
        FS_MODE({
            // The kernel runs it, once the file is there
            consent_request_cache->consent_request(absolute_path, tid, __FUNCTION__);
            return CAPIO_TO_KERNEL;
        })
    }
    return CAPIO_TO_KERNEL;
}
#endif

#if defined(SYS_fstat) || defined(SYS_lstat) || defined(SYS_newfstatat) || defined(SYS_stat)
CPResult_t StatHandlers::capio_lstat_wrapper(const std::string_view &pathname, struct stat *statbuf,
                                             long tid) {
    START_LOG(tid, "call(path=%s, buf=0x%08x)", pathname.data(), statbuf);

    if (is_forbidden_path(pathname)) {
        LOG("Path %s is forbidden: skip", pathname.data());
        return CAPIO_TO_KERNEL;
    }

    const std::filesystem::path absolute_path = capio_posix_realpath(pathname);
    if (absolute_path.empty()) {
        return -ENOENT;
    }
    return StatHandlers::capio_lstat(absolute_path.native(), statbuf, tid);
}
#endif

#if defined(SYS_fstat) || defined(SYS_lstat) || defined(SYS_newfstatat) || defined(SYS_stat)
CPResult_t StatHandlers::capio_fstatat(int dirfd, const std::string_view &pathname,
                                       struct stat *statbuf, int flags, long tid) {
    START_LOG(tid, "call(dirfd=%ld, pathname=%s, statbuf=0x%08x, flags=%X)", dirfd, pathname.data(),
              statbuf, flags);

    if (is_forbidden_path(pathname)) {
        LOG("Path %s is forbidden: skip", pathname.data());
        return CAPIO_TO_KERNEL;
    }

    std::filesystem::path path(pathname);
    if (path.empty() && (flags & AT_EMPTY_PATH) == AT_EMPTY_PATH) {
        if (dirfd == AT_FDCWD) { // operate on currdir
            return StatHandlers::capio_lstat(get_current_dir().native(), statbuf, tid);
        } else { // operate on dirfd. in this case dirfd can refer to any type of file
            return StatHandlers::capio_fstat(dirfd, statbuf, tid);
        }
    } else if (path.is_relative()) {
        if (dirfd == AT_FDCWD) {
            // pathname is interpreted relative to currdir
            return StatHandlers::capio_lstat_wrapper(path.native(), statbuf, tid);
        } else {
            if (!is_directory(dirfd)) {
                return -ENOTDIR;
            }
            const std::filesystem::path dir_path = get_dir_path(dirfd);
            if (dir_path.empty()) {
                return CAPIO_TO_KERNEL;
            }
            path = (dir_path / path).lexically_normal();
            return StatHandlers::capio_lstat(path.native(), statbuf, tid);
        }
    } else {
        return StatHandlers::capio_lstat(path.native(), statbuf, tid);
    }
}
#endif

#if defined(SYS_statx)
void StatHandlers::fill_statxbuf(struct statx *statxbuf, const struct stat &file, ino_t inode,
                                 int mask) {
    const off64_t file_size = S_ISDIR(file.st_mode) ? 4096 : file.st_size;
    START_LOG(capio_tid(), "call(filesize=%ld, mode=%o, inode=%d, mask=%d)", file_size,
              file.st_mode, inode, mask);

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
    statxbuf->stx_blocks          = (file_size < 4096) ? 8 : StatHandlers::get_nblocks(file_size);
    statxbuf->stx_atime           = time(file.st_atim);
    statxbuf->stx_btime           = time(file.st_atim); // the server never updates the access time
    statxbuf->stx_ctime           = time(file.st_ctim);
    statxbuf->stx_mtime           = time(file.st_mtim);
}
#endif

#if defined(SYS_statx)
CPResult_t StatHandlers::capio_statx(int dirfd, const std::string_view &pathname, int flags,
                                     int mask, struct statx *statxbuf, long tid) {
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
            path = get_current_dir();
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
                path = capio_posix_realpath(path);
                if (path.empty()) {
                    LOG("pathname does not resolve");
                    return -ENOENT;
                }
            } else {
                if (!is_directory(dirfd)) {
                    LOG("dirfd is not a directory");
                    return -ENOTDIR;
                }
                const std::filesystem::path dir_path = get_dir_path(dirfd);
                if (dir_path.empty()) {
                    LOG("the path of dirfd is not known");
                    return CAPIO_TO_KERNEL;
                }
                path = (dir_path / path).lexically_normal();
            }
        }
        if (!is_capio_path(path)) {
            LOG("not a CAPIO path");
            return CAPIO_TO_KERNEL;
        }
    }

    MEMORY_MODE({
        write_cache->flush();
        const auto file = stat_request(path, tid);
        if (file.st_size == -1) {
            return -ENOENT;
        }
        if (file.st_size == CAPIO_REPLY_EXCLUDED) {
            return CAPIO_TO_KERNEL;
        }
        StatHandlers::fill_statxbuf(statxbuf, file, std::hash<std::string>{}(path), mask);
        return 0;
    })
    FS_MODE({
        // The kernel runs it, once the file is there
        consent_request_cache->consent_request(path, tid, __FUNCTION__);
        return CAPIO_TO_KERNEL;
    })
}
#endif

#if defined(SYS_access) || defined(SYS_faccessat) || defined(SYS_faccessat2)
CPResult_t StatHandlers::capio_faccessat(int dirfd, const std::string_view &pathname, mode_t mode,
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
#endif

#if defined(SYS_fstatfs)
CPResult_t StatHandlers::capio_fstatfs(const int fd, struct statfs *buf) {
    START_LOG(capio_tid(), "call(fd=%d, buf=0x%08x)", fd, buf);

    if (!fd_table->contains(fd)) {
        return CAPIO_TO_KERNEL;
    }
    MEMORY_MODE({ return syscall_no_intercept(SYS_statfs, get_capio_dir().c_str(), buf); })
    FS_MODE({
        // The kernel runs it, once the file is there
        consent_request_cache->consent_request(fd_table->path(fd), capio_tid(), __FUNCTION__);
        return CAPIO_TO_KERNEL;
    })
}
#endif

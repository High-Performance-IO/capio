#ifndef CAPIO_POSIX_HANDLERS_STAT_HPP
#define CAPIO_POSIX_HANDLERS_STAT_HPP

#if defined(SYS_fstat) || defined(SYS_lstat) || defined(SYS_newfstatat) || defined(SYS_stat)

#include <sys/vfs.h>

#include "common/env.hpp"

#include "utils/common.hpp"
#include "utils/filesystem.hpp"
#include "utils/requests.hpp"
#include "utils/tid.hpp"

inline blkcnt_t get_nblocks(off64_t file_size) {
    return (file_size % 4096 == 0) ? (file_size / 512) : (file_size / 512 + 8);
}

inline void fill_statbuf(struct stat *statbuf, const CPStatResponse_t &file, ino_t inode) {
    off64_t file_size = file.size;
    START_LOG(capio_tid(), "call(statbuf=0x%08x, file_size=%ld, is_dir=%ld, inode=%ul)", statbuf,
              file_size, file.is_dir, inode);

    timespec time{1, 1};
    if (file.is_dir == 1) {
        statbuf->st_mode = S_IFDIR | file.mode;
        file_size        = 4096;
    } else {
        statbuf->st_mode = S_IFREG | file.mode;
    }
    statbuf->st_dev   = 100;
    statbuf->st_ino   = inode;
    statbuf->st_nlink = 1;
    statbuf->st_uid =
        file.uid == CAPIO_ATTRIBUTE_UNCHANGED ? syscall_no_intercept(SYS_getuid) : file.uid;
    statbuf->st_gid =
        file.gid == CAPIO_ATTRIBUTE_UNCHANGED ? syscall_no_intercept(SYS_getgid) : file.gid;
    statbuf->st_rdev    = 0;
    statbuf->st_size    = file_size;
    statbuf->st_blksize = 4096;
    statbuf->st_blocks  = (file_size < 4096) ? 8 : get_nblocks(file_size);
    statbuf->st_atim    = time;
    statbuf->st_mtim    = time;
    statbuf->st_ctim    = time;
}

inline CPResult_t capio_fstat(int fd, struct stat *statbuf, long tid) {
    START_LOG(tid, "call(fd=%d, statbuf=0x%08x)", fd, statbuf);

    if (fd_table->contains(fd)) {
        MEMORY_MODE({
            write_cache->flush();
            const auto file = fstat_request(fd, tid);
            if (file.size == -1) {
                return -ENOENT;
            }
            if (statbuf == nullptr) { // the file is not on disk: the kernel cannot tell
                return -EFAULT;
            }
            fill_statbuf(statbuf, file, std::hash<std::string>{}(fd_table->path(fd)));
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

inline CPResult_t capio_lstat(const std::string_view &pathname, struct stat *statbuf, long tid) {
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
            if (file.size == -1) {
                return -ENOENT;
            }

            if (file.size == CAPIO_REPLY_EXCLUDED) {
                return CAPIO_TO_KERNEL;
            }

            if (statbuf == nullptr) { // the file is not on disk: the kernel cannot tell
                return -EFAULT;
            }
            fill_statbuf(statbuf, file, std::hash<std::string>{}(absolute_path));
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

inline CPResult_t capio_lstat_wrapper(const std::string_view &pathname, struct stat *statbuf,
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
    return capio_lstat(absolute_path.native(), statbuf, tid);
}

inline CPResult_t capio_fstatat(int dirfd, const std::string_view &pathname, struct stat *statbuf,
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
            return capio_lstat(get_current_dir().native(), statbuf, tid);
        } else { // operate on dirfd. in this case dirfd can refer to any type of file
            return capio_fstat(dirfd, statbuf, tid);
        }
    } else if (path.is_relative()) {
        if (dirfd == AT_FDCWD) {
            // pathname is interpreted relative to currdir
            return capio_lstat_wrapper(path.native(), statbuf, tid);
        } else {
            if (!is_directory(dirfd)) {
                return -ENOTDIR;
            }
            const std::filesystem::path dir_path = get_dir_path(dirfd);
            if (dir_path.empty()) {
                return CAPIO_TO_KERNEL;
            }
            path = (dir_path / path).lexically_normal();
            return capio_lstat(path.native(), statbuf, tid);
        }
    } else {
        return capio_lstat(path.native(), statbuf, tid);
    }
}

CPResult_t fstat_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    auto fd   = static_cast<int>(arg0);
    auto *buf = reinterpret_cast<struct stat *>(arg1);

    return capio_fstat(fd, buf, capio_tid());
}

CPResult_t fstatat_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    // fstatat(dirfd, pathname, statbuf, flags)
    const auto dirfd = static_cast<int>(arg0);
    const auto *path = reinterpret_cast<const char *>(arg1);
    auto *statbuf    = reinterpret_cast<struct stat *>(arg2);
    const auto flags = static_cast<int>(arg3);
    START_LOG(capio_tid(), "call(dirfd=%d, path=%s, flags=%d)", dirfd,
              path != nullptr ? path : "(null)", flags);

    // A null path fails with EFAULT, from the kernel. With AT_EMPTY_PATH a null path is the empty
    // one (Linux 6.11): the file of dirfd. A null buffer fails with EFAULT once the file is found.
    if (path == nullptr && (flags & AT_EMPTY_PATH) == 0) {
        return CAPIO_TO_KERNEL;
    }
    return capio_fstatat(dirfd, path != nullptr ? path : "", statbuf, flags, capio_tid());
}

CPResult_t lstat_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    // lstat(pathname, statbuf)
    const auto *path = reinterpret_cast<const char *>(arg0);
    auto *buf        = reinterpret_cast<struct stat *>(arg1);
    START_LOG(capio_tid(), "call(path=%s)", path != nullptr ? path : "(null)");

    // A null path fails with EFAULT, from the kernel, and a null buffer once the file is found
    if (path == nullptr) {
        return CAPIO_TO_KERNEL;
    }
    return capio_lstat_wrapper(path, buf, capio_tid());
}

CPResult_t stat_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    // stat(pathname, statbuf)
    const auto *path = reinterpret_cast<const char *>(arg0);
    auto *buf        = reinterpret_cast<struct stat *>(arg1);
    START_LOG(capio_tid(), "call(path=%s)", path != nullptr ? path : "(null)");

    // A null path fails with EFAULT, from the kernel, and a null buffer once the file is found
    if (path == nullptr) {
        return CAPIO_TO_KERNEL;
    }
    return capio_lstat_wrapper(path, buf, capio_tid());
}

#endif // SYS_fstat || SYS_lstat || SYS_newfstatat || SYS_stat
#endif // CAPIO_POSIX_HANDLERS_STAT_HPP

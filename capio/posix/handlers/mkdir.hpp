#ifndef CAPIO_POSIX_HANDLERS_MKDIR_HPP
#define CAPIO_POSIX_HANDLERS_MKDIR_HPP

#if defined(SYS_mkdir) || defined(SYS_mkdirat) || defined(SYS_rmdir)

#include "utils/common.hpp"
#include "utils/filesystem.hpp"
#include "utils/tid.hpp"
#include "utils/umask.hpp"

inline CPResult_t capio_mkdirat(int dirfd, const std::string_view &pathname, mode_t mode,
                                long tid) {
    START_LOG(tid, "call(dirfd=%d, pathname=%s, mode=%o)", dirfd, pathname.data(), mode);

    if (is_forbidden_path(pathname)) {
        LOG("Path %s is forbidden: skip", pathname.data());
        return CAPIO_TO_KERNEL;
    }

    std::filesystem::path path(pathname);
    if (path.is_relative()) {
        if (dirfd == AT_FDCWD) {
            path = capio_posix_realpath(path);
            if (path.empty()) {
                return CAPIO_TO_KERNEL;
            }
        } else {
            if (!is_directory(dirfd)) {
                return CAPIO_TO_KERNEL;
            }
            const std::filesystem::path dir_path = get_dir_path(dirfd);
            if (dir_path.empty()) {
                return CAPIO_TO_KERNEL;
            }
            path = (dir_path / path).lexically_normal();
        }
    }

    if (is_capio_path(path)) {
        MEMORY_MODE({
            if (fd_table->containsPath(path)) {
                return -EEXIST;
            }
            const off64_t res = mkdir_request(path, tid, capio_creation_mode(mode));
            if (res == 1) { // the server has the directory already
                return -EEXIST;
            }
            LOG("Adding %s to capio_files_path", path.c_str());
            fd_table->addPath(path);
            return res;
        })
        FS_MODE({
            // Announced once it worked: a failed mkdir must not make a producer
            const long res = syscall_no_intercept(SYS_mkdirat, dirfd, pathname.data(), mode);
            if (res == 0) {
                create_request_fs(path, -1, CAPIO_FS_PRODUCED, tid);
            }
            return res;
        })
    } else {
        return CAPIO_TO_KERNEL;
    }
}

inline CPResult_t capio_rmdir(const std::string_view &pathname, long tid) {
    START_LOG(tid, "call(pathname=%s)", pathname.data());

    if (is_forbidden_path(pathname)) {
        LOG("Path %s is forbidden: skip", pathname.data());
        return CAPIO_TO_KERNEL;
    }

    std::filesystem::path path(pathname);
    if (path.is_relative()) {
        path = capio_posix_realpath(path);
        if (path.empty()) {
            LOG("path_to_check.len = 0!");
            return CAPIO_TO_KERNEL;
        }
    }

    if (is_capio_path(path)) {
        FS_MODE({
            const long res =
                syscall_no_intercept(SYS_unlinkat, AT_FDCWD, path.c_str(), AT_REMOVEDIR);
            if (res == 0 && fd_table->containsPath(path)) {
                fd_table->removePath(path);
            }
            return res;
        })
        if (!fd_table->containsPath(path)) {
            LOG("capio_files_path.find == end: ENOENT");
            return -ENOENT;
        }
        // The server replies 1 when it removed the directory and 2 when it had no such directory,
        // or asks to skip an excluded path. 1 is not rmdir's result: success is 0.
        off64_t res = rmdir_request(path, tid);
        if (res == CAPIO_REPLY_EXCLUDED) {
            return CAPIO_TO_KERNEL;
        }
        if (res == 2) {
            LOG("res == 2: ENOENT");
            return -ENOENT;
        }
        fd_table->removePath(path);
        return 0;
    } else {
        return CAPIO_TO_KERNEL;
    }
}

CPResult_t mkdir_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    const std::string_view pathname(reinterpret_cast<const char *>(arg0));
    auto mode = static_cast<mode_t>(arg1);

    return capio_mkdirat(AT_FDCWD, pathname, mode, capio_tid());
}

CPResult_t mkdirat_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    int dirfd = static_cast<int>(arg0);
    const std::string_view pathname(reinterpret_cast<const char *>(arg1));
    auto mode = static_cast<mode_t>(arg2);

    return capio_mkdirat(dirfd, pathname, mode, capio_tid());
}

CPResult_t rmdir_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    const std::string_view pathname(reinterpret_cast<const char *>(arg0));

    return capio_rmdir(pathname, capio_tid());
}

#endif // SYS_mkdir || SYS_mkdirat || SYS_rmdir
#endif // CAPIO_POSIX_HANDLERS_MKDIR_HPP

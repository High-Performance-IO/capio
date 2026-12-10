#ifndef CAPIO_POSIX_HANDLERS_CHDIR_HPP
#define CAPIO_POSIX_HANDLERS_CHDIR_HPP

#if defined(SYS_chdir) || defined(SYS_fchdir)

#include "utils/filesystem.hpp"
#include "utils/tid.hpp"
#include "utils/types.hpp"

/* CAPIO's working directory, after the kernel changed its own. */
inline void follow_kernel_current_dir() {
    char buf[PATH_MAX];
    if (syscall_no_intercept(SYS_getcwd, buf, PATH_MAX) > 0) {
        set_current_dir(buf);
    }
}
#endif

#if defined(SYS_chdir)

/*
 * chdir could be done to a CAPIO dir that is not present in the filesystem.
 * For this reason if chdir is done to a CAPIO directory we don't give control
 * to the kernel.
 */

CPResult_t chdir_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    const std::string_view pathname(reinterpret_cast<const char *>(arg0));
    START_LOG(capio_tid(), "call(path=%s)", pathname.data());

    if (is_forbidden_path(pathname)) {
        LOG("Path %s is forbidden: skip", pathname.data());
        return CAPIO_TO_KERNEL;
    }

    std::filesystem::path path(pathname);
    if (path.is_relative()) {
        path = capio_posix_realpath(path);
        if (path.empty()) {
            return -errno;
        }
    }

    if (is_capio_path(path)) {
        MEMORY_MODE({
            const off64_t res = access_request(path, capio_tid());
            if (res == CAPIO_REPLY_EXCLUDED) {
                // Excluded from CAPIO: the kernel's. By the resolved path, as the kernel stays in
                // the directory before a chdir into CAPIO_DIR
                const long ret = syscall_no_intercept(SYS_chdir, path.c_str());
                if (ret == 0) {
                    follow_kernel_current_dir();
                }
                return ret;
            }
            if (res < 0) {
                return -ENOENT;
            }
            if (!S_ISDIR(stat_request(path, capio_tid()).st_mode)) {
                return -ENOTDIR;
            }
            set_current_dir(path);
            return 0;
        })
        FS_MODE({
            // A real directory: wait for it, then the kernel changes directory as for any other
            // path
            consent_request_cache->consent_request(path, capio_tid(), __FUNCTION__);
            const long ret = syscall_no_intercept(SYS_chdir, arg0);
            if (ret == 0) {
                set_current_dir(path);
            }
            return ret;
        })
    }

    // Not a CAPIO path: the kernel changes directory, and CAPIO follows it, since it resolves
    // relative paths against its own working directory.
    const long ret = syscall_no_intercept(SYS_chdir, arg0);
    if (ret == 0) {
        follow_kernel_current_dir();
    }
    return ret;
}

#endif // SYS_chdir

#if defined(SYS_fchdir)

CPResult_t fchdir_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    const int fd = static_cast<int>(arg0);
    START_LOG(capio_tid(), "call(fd=%d)", fd);

    MEMORY_MODE({
        if (fd_table->contains(fd)) {
            set_current_dir(fd_table->path(fd));
            return 0;
        }
    })
    // FS variant: a CAPIO directory is a real one too
    const long ret = syscall_no_intercept(SYS_fchdir, fd);
    if (ret == 0) {
        follow_kernel_current_dir();
    }
    return ret;
}

#endif // SYS_fchdir
#endif // CAPIO_POSIX_HANDLERS_CHDIR_HPP

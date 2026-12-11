#ifndef CAPIO_POSIX_HANDLERS_OPENAT_HPP
#define CAPIO_POSIX_HANDLERS_OPENAT_HPP

#if defined(SYS_creat) || defined(SYS_open) || defined(SYS_openat)

#include "utils/common.hpp"
#include "utils/filesystem.hpp"
#include "utils/tid.hpp"
#include "utils/umask.hpp"

inline CPResult_t capio_openat(int dirfd, const std::string_view &pathname, int flags, mode_t mode,
                               long tid) {
    START_LOG(tid, "call(dirfd=%d, pathname=%s, flags=%X)", dirfd, pathname.data(), flags);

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
                LOG("dirfd does not point to a directory");
                return CAPIO_TO_KERNEL;
            }
            const std::filesystem::path dir_path = get_dir_path(dirfd);
            if (dir_path.empty()) {
                return CAPIO_TO_KERNEL;
            }

            path = dir_path / path;
        }
    }
    path = capio_normal_path(path);

    if (is_capio_path(path)) {
        MEMORY_MODE({
            // Close-on-exec in the kernel too, which then closes it at an exec
            int fd = static_cast<int>(syscall_no_intercept(SYS_openat, AT_FDCWD, "/dev/null",
                                                           O_RDONLY | (flags & O_CLOEXEC)));
            if (fd < 0) {
                ERR_EXIT("capio_open, /dev/null opening");
            }
            bool create = (flags & O_CREAT) == O_CREAT;
            bool excl   = (flags & O_EXCL) == O_EXCL;
            if (excl) {
                LOG("excl");
                off64_t return_code =
                    create_exclusive_request(fd, path, tid, capio_creation_mode(mode));
                if (return_code == CAPIO_REPLY_EXCLUDED) {
                    // excluded from CAPIO: the file is opened on the file system
                    syscall_no_intercept(SYS_close, fd);
                    return CAPIO_TO_KERNEL;
                }
                if (return_code == 1) {
                    return -EEXIST;
                }
            } else if (create) {
                LOG("create");
                off64_t return_code = create_request(fd, path, tid, capio_creation_mode(mode));
                if (return_code == CAPIO_REPLY_EXCLUDED) {
                    // excluded from CAPIO: the file is opened on the file system
                    syscall_no_intercept(SYS_close, fd);
                    return CAPIO_TO_KERNEL;
                }
                if (return_code == 1) {
                    return -ENOENT;
                }
            } else {
                LOG("!excl && !create");
                off64_t return_code = open_request(fd, path, tid);
                if (return_code == CAPIO_REPLY_EXCLUDED) {
                    // excluded from CAPIO: the file is opened on the file system
                    syscall_no_intercept(SYS_close, fd);
                    return CAPIO_TO_KERNEL;
                }
                if (return_code == 1) {
                    syscall_no_intercept(SYS_close, fd);
                    return -ENOENT;
                }
            }
            int actual_flags = flags & ~O_CLOEXEC;
            if ((flags & O_DIRECTORY) == O_DIRECTORY) {
                actual_flags = actual_flags | O_LARGEFILE;
            }
            fd_table->add(fd, path, 0, CAPIO_DEFAULT_FILE_INITIAL_SIZE, actual_flags,
                          (flags & O_CLOEXEC) == O_CLOEXEC);
            if ((flags & O_APPEND) == O_APPEND) {
                lseek(fd, 0, SEEK_END);
            }
            return fd;
        })
        FS_MODE({
            const bool create = (flags & O_CREAT) == O_CREAT;
            if (!create && !open_request_fs(path, tid)) {
                return CAPIO_TO_KERNEL;
            }
            const int new_fd = static_cast<int>(
                syscall_no_intercept(SYS_openat, dirfd, pathname.data(), flags, mode));
            if (new_fd < 0) {
                return new_fd;
            }
            // Added before the server is told, in place of what had the number if a call CAPIO
            // does not handle yet closed it: if another thread has just closed what had the number,
            // its close reaches the server first (see FileDescriptorTable)
            fd_table->add(new_fd, path, 0, CAPIO_DEFAULT_FILE_INITIAL_SIZE, flags & ~O_CLOEXEC,
                          (flags & O_CLOEXEC) == O_CLOEXEC);
            // Who writes it produces it, also without O_CREAT. Announced once it worked: a failed
            // O_EXCL must not make a producer.
            const bool writes = create || (flags & O_ACCMODE) != O_RDONLY;
            create_request_fs(path, new_fd, writes ? CAPIO_FS_PRODUCED : CAPIO_FS_NOT_PRODUCED,
                              tid);
            return new_fd;
        })
    } else {
        return CAPIO_TO_KERNEL;
    }
}

CPResult_t creat_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    const std::string_view pathname(reinterpret_cast<const char *>(arg0));

    return capio_openat(AT_FDCWD, pathname, O_CREAT | O_WRONLY | O_TRUNC, static_cast<mode_t>(arg1),
                        capio_tid());
}

CPResult_t open_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    const std::string_view pathname(reinterpret_cast<const char *>(arg0));
    int flags = static_cast<int>(arg1);
    auto mode = static_cast<mode_t>(arg2);

    return capio_openat(AT_FDCWD, pathname, flags, mode, capio_tid());
}

CPResult_t openat_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    int dirfd = static_cast<int>(arg0);
    const std::string_view pathname(reinterpret_cast<const char *>(arg1));
    int flags = static_cast<int>(arg2);
    auto mode = static_cast<mode_t>(arg3);

    return capio_openat(dirfd, pathname, flags, mode, capio_tid());
}

#endif // SYS_creat || SYS_open || SYS_openat
#endif // CAPIO_POSIX_HANDLERS_OPENAT_HPP

#include "handlers/capio_open.hpp"

#include <filesystem>

#include <fcntl.h>
#include <sys/syscall.h>

#include "common/path.hpp"
#include "utils/capio_process_state.hpp"
#include "utils/client_requests.hpp"
#include "utils/common.hpp"
#include "utils/thread_context.hpp"

CPResult_t CapioOpen::_open(int dirfd, const std::string_view &pathname, int flags, mode_t mode,
                            long tid) {
    START_LOG(tid, "call(dirfd=%d, pathname=%s, flags=%X)", dirfd, pathname.data(), flags);

    if (is_forbidden_path(pathname)) {
        LOG("Path %s is forbidden: skip", pathname.data());
        return CAPIO_TO_KERNEL;
    }

    std::filesystem::path path(pathname);
    if (path.is_relative()) {
        if (dirfd == AT_FDCWD) {
            path = process_state->posixRealpath(path);
            if (path.empty()) {
                return CAPIO_TO_KERNEL;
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

            path = dir_path / path;
        }
    }
    path = CapioProcessState::normalPath(path);

    if (CapioProcessState::isCapioPath(path)) {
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
                    client_requests->createExclusive(fd, path, process_state->creationMode(mode));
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
                off64_t return_code =
                    client_requests->create(fd, path, process_state->creationMode(mode));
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
                off64_t return_code = client_requests->open(fd, path);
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
            if (!create && !client_requests->openFs(path)) {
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
            client_requests->createFs(path, new_fd,
                                      writes ? CAPIO_FS_PRODUCED : CAPIO_FS_NOT_PRODUCED);
            return new_fd;
        })
    } else {
        return CAPIO_TO_KERNEL;
    }
}

CPResult_t CapioOpen::creat(const std::string_view &pathname, const mode_t mode, const long tid) {
    return _open(AT_FDCWD, pathname, O_CREAT | O_WRONLY | O_TRUNC, mode, tid);
}

CPResult_t CapioOpen::open(const std::string_view &pathname, const int flags, const mode_t mode,
                           const long tid) {
    return _open(AT_FDCWD, pathname, flags, mode, tid);
}

CPResult_t CapioOpen::openAt(const int dirfd, const std::string_view &pathname, const int flags,
                             const mode_t mode, const long tid) {
    return _open(dirfd, pathname, flags, mode, tid);
}

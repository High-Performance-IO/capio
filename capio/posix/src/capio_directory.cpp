#include "handlers/capio_directory.hpp"

#include <cstdio> // RENAME_EXCHANGE
#include <cstring>
#include <system_error>

#include <fcntl.h>
#include <sys/syscall.h>

#include "common/constants.hpp"

#include "common/path.hpp"
#include "utils/cache.hpp"
#include "utils/client_requests.hpp"
#include "utils/common.hpp"
#include "utils/path_resolver.hpp"
#include "utils/process_state.hpp"
#include "utils/thread_context.hpp"

CPResult_t CapioDirectory::mkdirAt(int dirfd, const std::string_view &pathname, mode_t mode) {
    START_LOG(ThreadContext::currentTid(), "call(dirfd=%d, pathname=%s, mode=%o)", dirfd,
              pathname.data(), mode);

    if (is_forbidden_path(pathname)) {
        LOG("Path %s is forbidden: skip", pathname.data());
        return CAPIO_TO_KERNEL;
    }

    std::filesystem::path path(pathname);
    if (path.is_relative()) {
        if (dirfd == AT_FDCWD) {
            path = PathResolver::posixRealpath(path);
            if (path.empty()) {
                return CAPIO_TO_KERNEL;
            }
        } else {
            const std::filesystem::path dir_path = PathResolver::dirPath(dirfd);
            if (dir_path.empty()) {
                return CAPIO_TO_KERNEL;
            }
            path = (dir_path / path).lexically_normal();
        }
    }

    if (PathResolver::isCapioPath(path)) {
        MEMORY_MODE({
            if (fd_table->containsPath(path)) {
                return -EEXIST;
            }
            const off64_t res = client_requests->mkdir(path, process_state->applyUmask(mode));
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
                client_requests->createFs(path, -1, CAPIO_FS_PRODUCED);
            }
            return res;
        })
    } else {
        return CAPIO_TO_KERNEL;
    }
}

CPResult_t CapioDirectory::mkdir(const std::string_view &pathname, const mode_t mode) {
    return mkdirAt(AT_FDCWD, pathname, mode);
}

CPResult_t CapioDirectory::rmdir(const std::string_view &pathname) {
    START_LOG(ThreadContext::currentTid(), "call(pathname=%s)", pathname.data());

    if (is_forbidden_path(pathname)) {
        LOG("Path %s is forbidden: skip", pathname.data());
        return CAPIO_TO_KERNEL;
    }

    std::filesystem::path path(pathname);
    if (path.is_relative()) {
        path = PathResolver::posixRealpath(path);
        if (path.empty()) {
            LOG("path_to_check.len = 0!");
            return CAPIO_TO_KERNEL;
        }
    }

    if (PathResolver::isCapioPath(path)) {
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
        off64_t res = client_requests->rmdir(path);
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

CPResult_t CapioDirectory::unlinkAbs(const std::filesystem::path &abs_path, bool is_dir) {
    START_LOG(ThreadContext::currentTid(), "call(abs_path=%s, is_dir=%s)", abs_path.c_str(),
              is_dir ? "true" : "false");

    if (!PathResolver::isCapioPath(abs_path)) {
        return CAPIO_TO_KERNEL;
    }
    if (PathResolver::isCapioDir(abs_path)) {
        ERR_EXIT("ERROR: unlink to the capio_dir %s", abs_path.c_str());
    }

    // unlinkat(AT_REMOVEDIR) is rmdir: this is how glibc issues rmdir() on architectures without
    // SYS_rmdir (e.g. aarch64), so handle it exactly as SYS_rmdir is handled.
    if (is_dir) {
        return rmdir(abs_path.native());
    }

    MEMORY_MODE({
        const off64_t res = client_requests->unlink(abs_path);
        if (res == CAPIO_REPLY_EXCLUDED) {
            return CAPIO_TO_KERNEL;
        }
        if (res == CAPIO_REPLY_SERVER_LOST) {
            return -EIO;
        }
        if (res < 0) {
            return -ENOENT;
        }
        if (fd_table->containsPath(abs_path)) {
            LOG("Removing %s from capio_files_path", abs_path.c_str());
            fd_table->removePath(abs_path);
        }
        return res;
    })
    FS_MODE({
        const long res = syscall_no_intercept(SYS_unlinkat, AT_FDCWD, abs_path.c_str(), 0);
        if (res == 0 && fd_table->containsPath(abs_path)) {
            fd_table->removePath(abs_path);
        }
        return res;
    })
}

CPResult_t CapioDirectory::unlinkAt(int dirfd, const std::string_view &pathname, int flags) {
    START_LOG(ThreadContext::currentTid(), "call(dirfd=%d, pathname=%s, flags=%X)", dirfd,
              pathname.data(), flags);

    if (is_forbidden_path(pathname)) {
        LOG("Path %s is forbidden: skip", pathname.data());
        return CAPIO_TO_KERNEL;
    }

    CPResult_t res;
    bool is_dir = flags & AT_REMOVEDIR;
    std::filesystem::path path(pathname);
    if (path.is_relative()) {
        if (dirfd == AT_FDCWD) {
            path = PathResolver::posixRealpath(path);
            if (path.empty()) {
                return CAPIO_TO_KERNEL;
            }
            res = unlinkAbs(path, is_dir);
        } else {
            const std::filesystem::path dir_path = PathResolver::dirPath(dirfd);
            if (dir_path.empty()) {
                return CAPIO_TO_KERNEL;
            }
            path = (dir_path / path).lexically_normal();
            res  = unlinkAbs(path, is_dir);
        }
    } else {
        res = unlinkAbs(path, is_dir);
    }

    return res;
}

CPResult_t CapioDirectory::unlink(const std::string_view &pathname) {
    return unlinkAt(AT_FDCWD, pathname, 0);
}

CPResult_t CapioDirectory::renameAt2(const int olddirfd, const char *oldpath, const int newdirfd,
                                     const char *newpath, const unsigned int flags) {
    const std::filesystem::path old_path(oldpath);
    const std::filesystem::path new_path(newpath);
    // The directory of a dirfd counts only for a relative path
    const auto old_dir_fd_path =
        old_path.is_relative() ? PathResolver::dirPath(olddirfd) : std::filesystem::path{};
    const auto new_dir_fd_path =
        new_path.is_relative() ? PathResolver::dirPath(newdirfd) : std::filesystem::path{};

    START_LOG(ThreadContext::currentTid(),
              "call(old_dir_fd_path=%s, old_path=%s, new_dir_fd_path=%s, newpath=%s, flags=%d)",
              old_dir_fd_path.c_str(), old_path.c_str(), new_dir_fd_path.c_str(), new_path.c_str(),
              flags);

    // An empty name, or a relative one with no directory to start from: the kernel tells why
    if (old_path.empty() || new_path.empty() ||
        (old_path.is_relative() && old_dir_fd_path.empty()) ||
        (new_path.is_relative() && new_dir_fd_path.empty())) {
        return CAPIO_TO_KERNEL;
    }

    // Resolve paths relative to path of dir_fd ONLY if input path is not absolute
    const auto old_path_abs =
        old_path.is_absolute() ? old_path : PathResolver::absolute(old_dir_fd_path / old_path);
    const auto new_path_abs =
        new_path.is_absolute() ? new_path : PathResolver::absolute(new_dir_fd_path / new_path);

    const bool old_is_capio = PathResolver::isCapioPath(old_path_abs);
    const bool new_is_capio = PathResolver::isCapioPath(new_path_abs);
    if (!old_is_capio && !new_is_capio) {
        return CAPIO_TO_KERNEL;
    }

    FS_MODE({
        // Let the kernel do the rename and its error checks. If it worked, update our descriptors
        // and tell the server, which moves what it knows about the file to the new name.
        // RENAME_EXCHANGE swaps two files without giving either a new name, so the server is not
        // told.
        const long res =
            syscall_no_intercept(SYS_renameat2, olddirfd, oldpath, newdirfd, newpath, flags);
        if (res < 0 || old_path_abs == new_path_abs || (flags & RENAME_EXCHANGE) != 0) {
            return res;
        }
        if (old_is_capio) {
            // Descriptors follow the file. A file moved out of CAPIO_DIR is no longer ours
            new_is_capio ? fd_table->renamePath(old_path_abs, new_path_abs)
                         : fd_table->removePath(old_path_abs);
        }
        client_requests->renameFs(old_path_abs, old_is_capio, new_path_abs, new_is_capio);
        return res;
    })

    MEMORY_MODE({
        // Only RENAME_NOREPLACE: Linux fails the other flags with EINVAL on the file systems that
        // lack them
        if ((flags & ~RENAME_NOREPLACE) != 0) {
            return -EINVAL;
        }
        const off64_t old_access = old_is_capio ? client_requests->access(old_path_abs) : 0;
        if (old_access == CAPIO_REPLY_EXCLUDED) { // excluded from CAPIO
            return CAPIO_TO_KERNEL;
        }
        if (old_access != 0) {
            return -ENOENT;
        }
        if (old_path_abs == new_path_abs) { // a rename of a file to itself does nothing
            return 0;
        }
        if (PathResolver::isPrefix(old_path_abs, new_path_abs)) {
            // Into a directory's own subtree, or under a file, which is not a directory
            bool old_is_dir = true;
            if (old_is_capio) {
                const auto file = client_requests->stat(old_path_abs);
                if (file.st_size == CAPIO_REPLY_SERVER_LOST) {
                    return -EIO;
                }
                old_is_dir = S_ISDIR(file.st_mode);
            }
            return old_is_dir ? -EINVAL : -ENOTDIR;
        }
        if ((flags & RENAME_NOREPLACE) != 0 &&
            (new_is_capio ? client_requests->access(new_path_abs) == 0
                          : syscall_no_intercept(SYS_faccessat, AT_FDCWD, new_path_abs.c_str(),
                                                 F_OK) == 0)) {
            return -EEXIST;
        }

        if (old_is_capio) {
            // The descriptors stay CAPIO's: the memory server keeps the file for them, even when it
            // leaves CAPIO_DIR
            fd_table->renamePath(old_path_abs, new_path_abs);
            // The server answers 1 if it does not have the file
            const off64_t res = client_requests->rename(old_path_abs, new_path_abs, new_is_capio);
            if (res == CAPIO_REPLY_SERVER_LOST) {
                return -EIO;
            }
            return res == 0 ? 0 : -ENOENT;
        }
        std::error_code error; // moved into CAPIO_DIR from outside
        std::filesystem::copy(old_path_abs, new_path_abs, error);
        return -error.value();
    })
}

CPResult_t CapioDirectory::rename(const char *oldpath, const char *newpath) {
    return renameAt2(AT_FDCWD, oldpath, AT_FDCWD, newpath, 0);
}

CPResult_t CapioDirectory::renameAt(const int olddirfd, const char *oldpath, const int newdirfd,
                                    const char *newpath) {
    return renameAt2(olddirfd, oldpath, newdirfd, newpath, 0);
}

CPResult_t CapioDirectory::readEntries(int fd, linux_dirent64 *buffer, off64_t count,
                                       bool is64bit) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%d, dirp=0x%08x, count=%ld, is64bit=%s)", fd,
              buffer, count, is64bit ? "true" : "false");

    if (fd_table->isFile(fd)) {
        LOG("fd=%d, is a capio file descriptor", fd);
        // The FS server lets the kernel list the directory, once it may be listed, unless it
        // returns the entries itself: for a consumer of an on_n_files directory in no_update mode
        FS_MODE({
            if (cache->isListedByKernel(fd)) {
                return CAPIO_TO_KERNEL;
            }
        })

        const off64_t bytes = cache->read(fd, buffer, count, true, is64bit);
        FS_MODE({
            if (bytes == sizeof(linux_dirent64) &&
                memcmp(buffer, KERNEL_LISTS_MARKER.data(), KERNEL_LISTS_MARKER.size()) == 0) {
                fd_table->setOffset(fd, fd_table->offset(fd) - bytes);
                cache->setListedByKernel(fd);
                return CAPIO_TO_KERNEL;
            }
        })

        DBG(ThreadContext::currentTid(), [](char *buf, off64_t count) {
            START_LOG(ThreadContext::currentTid(), "call (count=%ld)", count);
            struct linux_dirent64 *d;
            LOG("%25s %12s %13s %15s   %s", "INODE", "TYPE", "RECORD_LENGTH", "OFFSET", "NAME");
            for (off64_t bpos = 0, i = 0; bpos < count && i < 10; i++) {
                d = (struct linux_dirent64 *) (buf + bpos);
                LOG("%25lu %12s %13ld %15ld   %s\n", d->d_ino,
                    (d->d_type == 8)    ? "regular"
                    : (d->d_type == 4)  ? "directory"
                    : (d->d_type == 1)  ? "FIFO"
                    : (d->d_type == 12) ? "socket"
                    : (d->d_type == 10) ? "symlink"
                    : (d->d_type == 6)  ? "block dev"
                    : (d->d_type == 2)  ? "char dev"
                                        : "???",
                    d->d_reclen, d->d_off, d->d_name);
                bpos += d->d_reclen;
            }
        }(reinterpret_cast<char *>(buffer), bytes));

        return bytes;
    } else {
        LOG("fd=%d, is not a capio file descriptor", fd);
    }
    return CAPIO_TO_KERNEL;
}

CPResult_t CapioDirectory::getdents(const int fd, linux_dirent64 *buffer, const off64_t count) {
    return readEntries(fd, buffer, count, false);
}

CPResult_t CapioDirectory::getdents64(const int fd, linux_dirent64 *buffer, const off64_t count) {
    return readEntries(fd, buffer, count, true);
}

void CapioDirectory::followKernelCurrentDir() {
    char buf[PATH_MAX];
    if (syscall_no_intercept(SYS_getcwd, buf, PATH_MAX) > 0) {
        process_state->setCurrentDir(buf);
    }
}

CPResult_t CapioDirectory::chdir(const std::string_view &pathname) {
    START_LOG(ThreadContext::currentTid(), "call(path=%s)", pathname.data());

    if (is_forbidden_path(pathname)) {
        LOG("Path %s is forbidden: skip", pathname.data());
        return CAPIO_TO_KERNEL;
    }

    std::filesystem::path path(pathname);
    if (path.is_relative()) {
        path = PathResolver::posixRealpath(path);
        if (path.empty()) {
            return -errno;
        }
    }

    if (PathResolver::isCapioPath(path)) {
        MEMORY_MODE({
            const off64_t res = client_requests->access(path);
            if (res == CAPIO_REPLY_EXCLUDED) {
                // Excluded from CAPIO: the kernel's. By the resolved path, as the kernel stays in
                // the directory before a chdir into CAPIO_DIR
                const long ret = syscall_no_intercept(SYS_chdir, path.c_str());
                if (ret == 0) {
                    followKernelCurrentDir();
                }
                return ret;
            }
            if (res < 0) {
                return -ENOENT;
            }
            const auto file = client_requests->stat(path);
            if (file.st_size == CAPIO_REPLY_SERVER_LOST) {
                return -EIO;
            }
            if (!S_ISDIR(file.st_mode)) {
                return -ENOTDIR;
            }
            process_state->setCurrentDir(path);
            return 0;
        })
        FS_MODE({
            // A real directory: wait for it, then the kernel changes directory as for any other
            // path
            cache->requestConsent(path, __FUNCTION__);
            const long ret = syscall_no_intercept(SYS_chdir, pathname.data());
            if (ret == 0) {
                process_state->setCurrentDir(path);
            }
            return ret;
        })
    }

    // Not a CAPIO path: the kernel changes directory, and CAPIO follows it, since it resolves
    // relative paths against its own working directory.
    const long ret = syscall_no_intercept(SYS_chdir, pathname.data());
    if (ret == 0) {
        followKernelCurrentDir();
    }
    return ret;
}

CPResult_t CapioDirectory::fchdir(const int fd) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%d)", fd);

    MEMORY_MODE({
        if (fd_table->isFile(fd)) {
            process_state->setCurrentDir(fd_table->path(fd));
            return 0;
        }
    })
    // FS variant: a CAPIO directory is a real one too
    const long ret = syscall_no_intercept(SYS_fchdir, fd);
    if (ret == 0) {
        followKernelCurrentDir();
    }
    return ret;
}

CPResult_t CapioDirectory::getcwd(char *buf, const size_t size) {
    FS_MODE({ return CAPIO_TO_KERNEL; })
    START_LOG(ThreadContext::currentTid(), "call(buf=0x%08x, size=%ld)", buf, size);

    const std::filesystem::path &cwd = process_state->currentDir();

    /*
     * Returning control to the kernel when current directory is
     * not a CAPIO path helps to solve timing issues with network
     * file systems such as NFS.
     */
    if (!PathResolver::isCapioPath(cwd)) {
        return CAPIO_TO_KERNEL;
    }

    const size_t length = cwd.native().length();
    if ((length + 1) * sizeof(char) > size) {
        return -ERANGE;
    }
    LOG("CWD: %s", cwd.c_str());
    cwd.native().copy(buf, size);
    buf[length] = '\0';
    return static_cast<long>(length) + 1;
}

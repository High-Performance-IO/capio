/**
 * @file capio_client.cpp
 * @brief Implementation of `CapioClient` for non-interception CAPIO usage (`libcapio` /
 * `libcapio_fs`).
 *
 * Bridges callers directly to the `capio/posix` handler classes without `libsyscall_intercept`,
 * maintaining a process-shared `ThreadContext` and applying the path-resolution, `O_APPEND`,
 * root-removal, `EXDEV`, and `fsync` rules needed outside syscall interception.
 */

#include "libcapio.hpp"

#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string_view>

#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <unistd.h>

#include "common/dirent.hpp"
#include "common/path.hpp"
#include "common/platform.hpp"
#include "common/syscall.hpp"

#include "handlers/capio_close.hpp"
#include "handlers/capio_copy.hpp"
#include "handlers/capio_descriptor.hpp"
#include "handlers/capio_directory.hpp"
#include "handlers/capio_metadata.hpp"
#include "handlers/capio_open.hpp"
#include "handlers/capio_process.hpp"
#include "handlers/capio_read.hpp"
#include "handlers/capio_seek.hpp"
#include "handlers/capio_stat.hpp"
#include "handlers/capio_write.hpp"
#include "utils/cache.hpp"
#include "utils/client_requests.hpp"
#include "utils/common.hpp"
#include "utils/file_descriptor_table.hpp"
#include "utils/kernel.hpp"
#include "utils/path_resolver.hpp"
#include "utils/process_state.hpp"
#include "utils/thread_context.hpp"

/**
 * @brief Process-shared internal state and dispatch helpers of `CapioClient`.
 */
class CapioClient::State {
  public:
    /// @brief Whether `CapioClient::connect()` is currently active in this process.
    static inline bool connected = false;

    /// @brief Single `ThreadContext` shared by all threads of the host process.
    static inline ThreadContext *client = nullptr;

    /// @brief Serializes access to the process-shared client; replaced in `forkChild()`.
    static inline std::unique_ptr<std::mutex> client_mutex = std::make_unique<std::mutex>();

    /// @brief Whether the next forked child will be announced by `forkParent()`.
    static inline bool announces_child = false;

    /// @brief `CAPIO_DIR` as originally provided (may reach `PathResolver::capioDir()` via
    /// symlink).
    static inline std::filesystem::path given_capio_dir;

    /**
     * @brief Translate a libc return value (`-1` with `errno`) into a raw syscall result
     * (`-errno`).
     * @param result Return value from a libc or `syscall(2)` call.
     * @return @p result on success, or `-errno` when @p result is `-1`.
     */
    static long fromLibc(const long result) { return result == -1 ? -errno : result; }

    /**
     * @brief Bind CAPIO's thread-local context pointers to the process-shared client.
     */
    static void useClient() {
        thread_context  = client;
        cache           = client != nullptr ? &client->getCache() : nullptr;
        client_requests = client != nullptr ? &client->getRequests() : nullptr;
    }

    /**
     * @brief Check whether @p path lies inside @p directory (or equals it).
     * @param directory Prefix directory path.
     * @param path Candidate path.
     * @return `true` if @p directory is non-empty and prefixes @p path.
     */
    static bool isUnder(const std::filesystem::path &directory, const std::filesystem::path &path) {
        return !directory.empty() && PathResolver::isPrefix(directory, path);
    }

    /**
     * @brief Resolve @p path relative to @p dirfd when connected, assuming `*client_mutex` is held.
     * @param path Input path.
     * @param dirfd Base directory descriptor or `AT_FDCWD`.
     * @return Canonical absolute CAPIO path if handled by CAPIO, or `std::nullopt` otherwise.
     */
    static std::optional<std::string> capioPathLocked(const std::filesystem::path &path,
                                                      const int dirfd) {
        if (!connected || path.empty()) {
            return {};
        }
        std::filesystem::path absolute = path;
        if (path.is_relative()) {
            if (dirfd != AT_FDCWD) {
                char link[PATH_MAX + 1]{};
                const auto known = fd_table->findPath(dirfd);
                if (!known && Kernel::fdPath(dirfd, link, sizeof(link)) < 0) {
                    return {};
                }
                absolute = std::filesystem::path(known ? *known : link) / path;
            } else if (PathResolver::isCapioPath(process_state->currentDir())) {
                absolute = process_state->currentDir() / path;
            } else {
                std::error_code error;
                absolute = std::filesystem::current_path(error) / path;
                if (error) {
                    return {};
                }
            }
        }
        absolute = PathResolver::normalPath(absolute);
        if (!PathResolver::isCapioPath(absolute) && isUnder(given_capio_dir, absolute)) {
            absolute = PathResolver::normalPath(PathResolver::capioDir() /
                                                absolute.lexically_relative(given_capio_dir));
        }
        if (!PathResolver::isCapioPath(absolute)) {
            absolute = PathResolver::posixRealpath(absolute);
        }
        if (!PathResolver::isCapioPath(absolute) || is_forbidden_path(absolute.native())) {
            return {};
        }
        return absolute.native();
    }

    /**
     * @brief Return the canonical CAPIO path for @p pathname, or @p pathname unchanged if not
     * CAPIO.
     * @param pathname C-string path (must not be null).
     * @param dirfd Base directory descriptor or `AT_FDCWD`.
     * @return Resolved path string to pass to CAPIO handlers and OS fallbacks.
     */
    static std::string resolveForCallLocked(const char *pathname, const int dirfd) {
        if (const auto resolved = capioPathLocked(pathname, dirfd)) {
            return *resolved;
        }
        return pathname;
    }

    /**
     * @brief Run a CAPIO handler while holding `*client_mutex`, falling back to @p fallback on
     * `CAPIO_TO_KERNEL` or when disconnected.
     *
     * @tparam Handler Callable returning `CPResult_t`.
     * @tparam Fallback Callable returning `long` (host OS result or negated `errno`).
     * @param handler CAPIO syscall handler invocation.
     * @param fallback Direct OS fallback invoked when disconnected or on `CAPIO_TO_KERNEL`.
     * @return Syscall result or negated `errno`.
     * @throws CapioUnsupportedError If @p handler throws `CapioUnimplementedException`.
     */
    template <typename Handler, typename Fallback>
    static long dispatch(Handler &&handler, Fallback &&fallback) {
        {
            const std::lock_guard lock(*client_mutex);
            if (connected) {
                useClient();
                if (ThreadContext::isCreatingProcess()) {
                    ThreadContext::settle(true, false);
                    client = thread_context;
                }
                try {
                    if (const CPResult_t result = handler()) {
                        return *result;
                    }
                } catch (const CapioUnimplementedException &error) {
                    throw CapioUnsupportedError(error.what());
                }
            }
        }
        return fallback();
    }
};

// -----------------------------------------------------------------------------
// Lifecycle and introspection
// -----------------------------------------------------------------------------

bool CapioClient::isMemoryVariant() { return MEMORY_MODE(true) FS_MODE(false); }

void CapioClient::connect() {
    const std::lock_guard lock(*State::client_mutex);
    if (State::connected) {
        return;
    }
    const char *env_dir = std::getenv("CAPIO_DIR");
    if (env_dir == nullptr || env_dir[0] == '\0') {
        throw std::runtime_error("CAPIO_DIR is not set");
    }
    State::given_capio_dir = PathResolver::normalPath(std::filesystem::absolute(env_dir));

    if (process_state == nullptr) {
        FileDescriptorTable::protectAcrossFork();
        process_state = new ProcessState(ThreadContext::currentTid());
    } else {
        process_state = new ProcessState();
    }
    fd_table = &process_state->getFdTable();
    ThreadContext::initialize();
    State::client = thread_context;
    FS_MODE({
        for (const int fd : fd_table->fds()) {
            struct stat info{};
            const bool writes = (fd_table->flags(fd) & O_ACCMODE) != O_RDONLY &&
                                Kernel::fstat(fd, &info) == 0 && !S_ISDIR(info.st_mode);
            client_requests->createFs(fd_table->path(fd), fd,
                                      writes ? CAPIO_FS_PRODUCED_IF_NO_PRODUCER
                                             : CAPIO_FS_NOT_PRODUCED);
        }
    })
    for (const int fd : fd_table->closedByExec()) {
        client_requests->close(fd);
    }
    State::connected = true;
}

long CapioClient::disconnect() {
    const std::lock_guard lock(*State::client_mutex);
    if (!State::connected) {
        return -1;
    }
    State::useClient();
    long tid = -1;
    if (!ThreadContext::isCreatingProcess()) {
        tid = ThreadContext::currentTid();
        CapioProcess::exitGroup();
        ThreadContext::destroy();
    }
    State::client = nullptr;
    State::useClient();
    State::connected = false;
    return tid;
}

bool CapioClient::isConnected() {
    const std::lock_guard lock(*State::client_mutex);
    return State::connected;
}

void CapioClient::flush() {
    const std::lock_guard lock(*State::client_mutex);
    if (State::connected && !ThreadContext::isCreatingProcess()) {
        State::useClient();
        cache->flushWrites();
    }
}

void CapioClient::forkPrepare() {
    const std::lock_guard lock(*State::client_mutex);
    if (State::connected) {
        State::useClient();
        cache->flushWrites();
        ThreadContext::noteClone(0);
        State::announces_child = true;
    }
}

void CapioClient::forkParent(const pid_t child) {
    const std::lock_guard lock(*State::client_mutex);
    if (State::announces_child) {
        State::useClient();
        State::announces_child = false;
        ThreadContext::cloneParent(child);
    }
}

void CapioClient::forkChild() {
    static_cast<void>(State::client_mutex.release());
    State::client_mutex = std::make_unique<std::mutex>();
    CapioServer::onForkChild();
    if (State::connected) {
        State::useClient();
        ThreadContext::deferSetup(State::announces_child);
    }
    State::announces_child = false;
}

const std::filesystem::path &CapioClient::capioDir() { return PathResolver::capioDir(); }

std::optional<std::string> CapioClient::capioPath(const std::filesystem::path &path,
                                                  const int dirfd) {
    const std::lock_guard lock(*State::client_mutex);
    return State::capioPathLocked(path, dirfd);
}

bool CapioClient::isCapioPath(const std::filesystem::path &path, const int dirfd) {
    return capioPath(path, dirfd).has_value();
}

bool CapioClient::isCapioFd(const int fd) { return fdPath(fd).has_value(); }

std::optional<std::string> CapioClient::fdPath(const int fd) {
    const std::lock_guard lock(*State::client_mutex);
    if (!State::connected || fd_table == nullptr || !fd_table->isFile(fd)) {
        return {};
    }
    return fd_table->findPath(fd);
}

// -----------------------------------------------------------------------------
// Open, close, and descriptor control
// -----------------------------------------------------------------------------

long CapioClient::open(const char *pathname, const int flags, const mode_t mode) {
    return openAt(AT_FDCWD, pathname, flags, mode);
}

long CapioClient::openAt(const int dirfd, const char *pathname, const int flags,
                         const mode_t mode) {
    if (pathname == nullptr) {
        return -EFAULT;
    }
    std::string resolved;
    const long fd = State::dispatch(
        [&] {
            resolved = State::resolveForCallLocked(pathname, dirfd);
            return CapioOpen::openAt(dirfd, resolved, flags, mode);
        },
        [&] {
            const char *target = resolved.empty() ? pathname : resolved.c_str();
            return Kernel::openAt(dirfd, target, flags, mode);
        });
    if (fd >= 0 && (flags & O_APPEND) != 0 && isCapioFd(static_cast<int>(fd))) {
        lseek(static_cast<int>(fd), 0, SEEK_END);
    }
    return fd;
}

long CapioClient::creat(const char *pathname, const mode_t mode) {
    return openAt(AT_FDCWD, pathname, O_CREAT | O_WRONLY | O_TRUNC, mode);
}

long CapioClient::close(const int fd) {
    return State::dispatch([&] { return CapioClose::close(fd); },
                           [&] { return Kernel::close(fd); });
}

long CapioClient::closeRange(const unsigned first, const unsigned last, const unsigned flags) {
    return State::dispatch([&] { return CapioClose::closeRange(first, last, flags); },
                           [&] { return Kernel::closeRange(first, last, flags); });
}

long CapioClient::dup(const int fd) {
    return State::dispatch([&] { return CapioDescriptor::dup(fd); },
                           [&] { return Kernel::dup(fd); });
}

long CapioClient::dup2(const int oldfd, const int newfd) {
    return State::dispatch([&] { return CapioDescriptor::dupOnto(oldfd, newfd, 0, false); },
                           [&] { return Kernel::dup2(oldfd, newfd); });
}

long CapioClient::dup3(const int oldfd, const int newfd, const int flags) {
    return State::dispatch([&] { return CapioDescriptor::dupOnto(oldfd, newfd, flags, true); },
                           [&] { return Kernel::dup3(oldfd, newfd, flags); });
}

long CapioClient::fcntl(const int fd, const int cmd, const long arg) {
    return State::dispatch([&] { return CapioDescriptor::fcntl(fd, cmd, arg); },
                           [&] { return Kernel::fcntl(fd, cmd, arg); });
}

long CapioClient::ioctl(const int fd, const unsigned long request, const long arg) {
    return State::dispatch([&] { return CapioProcess::ioctl(fd, request, arg); },
                           [&] { return State::fromLibc(::ioctl(fd, request, arg)); });
}

// -----------------------------------------------------------------------------
// Read, write, seek, sync, and in-kernel copy
// -----------------------------------------------------------------------------

long CapioClient::read(const int fd, void *buf, const size_t count) {
    return State::dispatch([&] { return CapioRead::read(fd, buf, static_cast<off64_t>(count)); },
                           [&] { return Kernel::read(fd, buf, count); });
}

long CapioClient::pread(const int fd, void *buf, const size_t count, const off_t offset) {
    return State::dispatch(
        [&] { return CapioRead::pread(fd, static_cast<off64_t>(count), offset); },
        [&] { return Kernel::pread(fd, buf, count, offset); });
}

long CapioClient::readv(const int fd, const struct iovec *iov, const int iovcnt) {
    return State::dispatch([&] { return CapioRead::readv(fd, iov, iovcnt); },
                           [&] { return State::fromLibc(::readv(fd, iov, iovcnt)); });
}

long CapioClient::preadv(const int fd, const struct iovec *iov, const int iovcnt,
                         const off_t offset) {
    return State::dispatch([&] { return CapioRead::preadv(fd, iov, iovcnt, offset); },
                           [&] { return State::fromLibc(::preadv(fd, iov, iovcnt, offset)); });
}

long CapioClient::write(const int fd, const void *buf, const size_t count) {
    return State::dispatch([&] { return CapioWrite::write(fd, buf, static_cast<off64_t>(count)); },
                           [&] { return Kernel::write(fd, buf, count); });
}

long CapioClient::writev(const int fd, const struct iovec *iov, const int iovcnt) {
    return State::dispatch([&] { return CapioWrite::writev(fd, iov, iovcnt); },
                           [&] { return State::fromLibc(::writev(fd, iov, iovcnt)); });
}

long CapioClient::lseek(const int fd, const off_t offset, const int whence) {
    return State::dispatch([&] { return CapioSeek::lseek(fd, offset, whence); },
                           [&] { return Kernel::lseek(fd, offset, whence); });
}

long CapioClient::fsync(const int fd) {
    if (isMemoryVariant() && isCapioFd(fd)) {
        flush();
        return 0;
    }
    return State::fromLibc(::fsync(fd));
}

long CapioClient::fdatasync(const int fd) {
    if (isMemoryVariant() && isCapioFd(fd)) {
        flush();
        return 0;
    }
    return Kernel::fdatasync(fd);
}

long CapioClient::syncFileRange(const int fd, const off_t offset, const off_t nbytes,
                                const unsigned flags) {
    return State::dispatch([&] { return CapioProcess::syncFileRange(fd); },
                           [&] {
#ifdef SYS_sync_file_range
                               return State::fromLibc(
                                   ::syscall(SYS_sync_file_range, fd, offset, nbytes, flags));
#else
                               static_cast<void>(fd);
                               static_cast<void>(offset);
                               static_cast<void>(nbytes);
                               static_cast<void>(flags);
                               return -ENOSYS;
#endif
                           });
}

long CapioClient::copyFileRange(const int fd_in, off_t *off_in, const int fd_out, off_t *off_out,
                                const size_t len, const unsigned flags) {
    return State::dispatch(
        [&] {
            return CapioCopy::copyFileRange(fd_in, reinterpret_cast<loff_t *>(off_in), fd_out,
                                            reinterpret_cast<loff_t *>(off_out), len, flags);
        },
        [&] {
#ifdef SYS_copy_file_range
            return State::fromLibc(
                ::syscall(SYS_copy_file_range, fd_in, off_in, fd_out, off_out, len, flags));
#else
            return -ENOSYS;
#endif
        });
}

long CapioClient::sendfile(const int out_fd, const int in_fd, off_t *offset, const size_t count) {
    return State::dispatch(
        [&] {
            return CapioCopy::sendfile(out_fd, in_fd, reinterpret_cast<const loff_t *>(offset),
                                       count);
        },
        [&] { return State::fromLibc(::sendfile(out_fd, in_fd, offset, count)); });
}

long CapioClient::splice(const int fd_in, off_t *off_in, const int fd_out, off_t *off_out,
                         const size_t len, const unsigned flags) {
    return State::dispatch(
        [&] {
            return CapioCopy::splice(fd_in, reinterpret_cast<const loff_t *>(off_in), fd_out, len);
        },
        [&] {
#ifdef SYS_splice
            return State::fromLibc(
                ::syscall(SYS_splice, fd_in, off_in, fd_out, off_out, len, flags));
#else
            static_cast<void>(off_out);
            static_cast<void>(flags);
            return -ENOSYS;
#endif
        });
}

// -----------------------------------------------------------------------------
// Metadata, stat, and extended attributes
// -----------------------------------------------------------------------------

long CapioClient::stat(const char *pathname, struct stat *statbuf) {
    return fstatAt(AT_FDCWD, pathname, statbuf, 0);
}

long CapioClient::lstat(const char *pathname, struct stat *statbuf) {
    return fstatAt(AT_FDCWD, pathname, statbuf, AT_SYMLINK_NOFOLLOW);
}

long CapioClient::fstat(const int fd, struct stat *statbuf) {
    return State::dispatch([&] { return CapioStat::fstat(fd, statbuf); },
                           [&] { return Kernel::fstat(fd, statbuf); });
}

long CapioClient::fstatAt(const int dirfd, const char *pathname, struct stat *statbuf,
                          const int flags) {
    if (pathname == nullptr) {
        return -EFAULT;
    }
    std::string resolved;
    return State::dispatch(
        [&] {
            resolved =
                pathname[0] == '\0' ? std::string{} : State::resolveForCallLocked(pathname, dirfd);
            return CapioStat::fstatat(dirfd, resolved.c_str(), statbuf, flags);
        },
        [&] {
            const char *target =
                (pathname[0] == '\0' || resolved.empty()) ? pathname : resolved.c_str();
            return Kernel::fstatAt(dirfd, target, statbuf, flags);
        });
}

long CapioClient::statx(const int dirfd, const char *pathname, const int flags, const unsigned mask,
                        struct statx *statxbuf) {
    if (pathname == nullptr) {
        return -EFAULT;
    }
    std::string resolved;
    return State::dispatch(
        [&] {
            resolved =
                pathname[0] == '\0' ? std::string{} : State::resolveForCallLocked(pathname, dirfd);
            return CapioStat::statx(dirfd, resolved.c_str(), flags, static_cast<int>(mask),
                                    statxbuf);
        },
        [&] {
            const char *target =
                (pathname[0] == '\0' || resolved.empty()) ? pathname : resolved.c_str();
            return Kernel::statx(dirfd, target, flags, mask, statxbuf);
        });
}

long CapioClient::fstatfs(const int fd, struct statfs *buf) {
    return State::dispatch([&] { return CapioStat::fstatfs(fd, buf); },
                           [&] { return State::fromLibc(::fstatfs(fd, buf)); });
}

long CapioClient::access(const char *pathname, const int mode) {
    return faccessAt(AT_FDCWD, pathname, mode, 0);
}

long CapioClient::faccessAt(const int dirfd, const char *pathname, const int mode,
                            const int flags) {
    if (pathname == nullptr) {
        return -EFAULT;
    }
    std::string resolved;
    return State::dispatch(
        [&] {
            resolved = State::resolveForCallLocked(pathname, dirfd);
            return CapioStat::faccessat(dirfd, resolved, static_cast<mode_t>(mode), flags);
        },
        [&] {
            const char *target = resolved.empty() ? pathname : resolved.c_str();
            return State::fromLibc(::faccessat(dirfd, target, mode, flags));
        });
}

long CapioClient::chmod(const char *pathname, const mode_t mode) {
    return fchmodAt(AT_FDCWD, pathname, mode, 0);
}

long CapioClient::fchmod(const int fd, const mode_t mode) {
    return State::dispatch([&] { return CapioMetadata::fchmod(fd, mode); },
                           [&] { return State::fromLibc(::fchmod(fd, mode)); });
}

long CapioClient::fchmodAt(const int dirfd, const char *pathname, const mode_t mode,
                           const int flags) {
    if (pathname == nullptr) {
        return -EFAULT;
    }
    std::string resolved;
    return State::dispatch(
        [&] {
            resolved =
                pathname[0] == '\0' ? std::string{} : State::resolveForCallLocked(pathname, dirfd);
            return CapioMetadata::fchmodat(dirfd, resolved.c_str(), mode);
        },
        [&] {
            const char *target =
                (pathname[0] == '\0' || resolved.empty()) ? pathname : resolved.c_str();
            return State::fromLibc(::fchmodat(dirfd, target, mode, flags));
        });
}

long CapioClient::chown(const char *pathname, const uid_t owner, const gid_t group) {
    return fchownAt(AT_FDCWD, pathname, owner, group, 0);
}

long CapioClient::fchown(const int fd, const uid_t owner, const gid_t group) {
    return State::dispatch([&] { return CapioMetadata::fchown(fd, owner, group); },
                           [&] { return State::fromLibc(::fchown(fd, owner, group)); });
}

long CapioClient::fchownAt(const int dirfd, const char *pathname, const uid_t owner,
                           const gid_t group, const int flags) {
    if (pathname == nullptr) {
        return -EFAULT;
    }
    std::string resolved;
    return State::dispatch(
        [&] {
            resolved =
                pathname[0] == '\0' ? std::string{} : State::resolveForCallLocked(pathname, dirfd);
            return CapioMetadata::fchownat(dirfd, resolved.c_str(), owner, group, flags);
        },
        [&] {
            const char *target =
                (pathname[0] == '\0' || resolved.empty()) ? pathname : resolved.c_str();
            return State::fromLibc(::fchownat(dirfd, target, owner, group, flags));
        });
}

long CapioClient::getxattr(const char *pathname, const char *name, void *value, const size_t size) {
    if (pathname == nullptr) {
        return -EFAULT;
    }
    std::string resolved;
    return State::dispatch(
        [&] {
            resolved = State::resolveForCallLocked(pathname, AT_FDCWD);
            return CapioMetadata::getxattr(resolved.c_str());
        },
        [&] {
            const char *target = resolved.empty() ? pathname : resolved.c_str();
            return State::fromLibc(::getxattr(target, name, value, size));
        });
}

long CapioClient::lgetxattr(const char *pathname, const char *name, void *value,
                            const size_t size) {
    if (pathname == nullptr) {
        return -EFAULT;
    }
    std::string resolved;
    return State::dispatch(
        [&] {
            resolved = State::resolveForCallLocked(pathname, AT_FDCWD);
            return CapioMetadata::lgetxattr(resolved.c_str());
        },
        [&] {
            const char *target = resolved.empty() ? pathname : resolved.c_str();
            return State::fromLibc(::lgetxattr(target, name, value, size));
        });
}

long CapioClient::fgetxattr(const int fd, const char *name, void *value, const size_t size) {
    if (name == nullptr) {
        return -EFAULT;
    }
    return State::dispatch([&] { return CapioMetadata::fgetxattr(fd, name); },
                           [&] { return State::fromLibc(::fgetxattr(fd, name, value, size)); });
}

long CapioClient::flistxattr(const int fd, char *list, const size_t size) {
    return State::dispatch([&] { return CapioMetadata::flistxattr(fd); },
                           [&] { return State::fromLibc(::flistxattr(fd, list, size)); });
}

// -----------------------------------------------------------------------------
// Directories and working directory
// -----------------------------------------------------------------------------

long CapioClient::mkdir(const char *pathname, const mode_t mode) {
    return mkdirAt(AT_FDCWD, pathname, mode);
}

long CapioClient::mkdirAt(const int dirfd, const char *pathname, const mode_t mode) {
    if (pathname == nullptr) {
        return -EFAULT;
    }
    std::string resolved;
    return State::dispatch(
        [&] {
            resolved = State::resolveForCallLocked(pathname, dirfd);
            return CapioDirectory::mkdirAt(dirfd, resolved, mode);
        },
        [&] {
            const char *target = resolved.empty() ? pathname : resolved.c_str();
            return Kernel::mkdirAt(dirfd, target, mode);
        });
}

long CapioClient::rmdir(const char *pathname) { return unlinkAt(AT_FDCWD, pathname, AT_REMOVEDIR); }

long CapioClient::unlink(const char *pathname) { return unlinkAt(AT_FDCWD, pathname, 0); }

long CapioClient::unlinkAt(const int dirfd, const char *pathname, const int flags) {
    if (pathname == nullptr) {
        return -EFAULT;
    }
    std::string resolved;
    return State::dispatch(
        [&]() -> CPResult_t {
            const auto target = State::capioPathLocked(pathname, dirfd);
            if (target && *target == PathResolver::capioDir()) {
                return (flags & AT_REMOVEDIR) != 0 ? -EBUSY : -EISDIR;
            }
            resolved = target ? *target : std::string(pathname);
            return CapioDirectory::unlinkAt(dirfd, resolved, flags);
        },
        [&] {
            const char *target = resolved.empty() ? pathname : resolved.c_str();
            return Kernel::unlinkAt(dirfd, target, flags);
        });
}

long CapioClient::rename(const char *oldpath, const char *newpath) {
    return renameAt2(AT_FDCWD, oldpath, AT_FDCWD, newpath, 0);
}

long CapioClient::renameAt(const int olddirfd, const char *oldpath, const int newdirfd,
                           const char *newpath) {
    return renameAt2(olddirfd, oldpath, newdirfd, newpath, 0);
}

long CapioClient::renameAt2(const int olddirfd, const char *oldpath, const int newdirfd,
                            const char *newpath, const unsigned flags) {
    if (oldpath == nullptr || newpath == nullptr) {
        return -EFAULT;
    }
    std::string resolved_old;
    std::string resolved_new;
    return State::dispatch(
        [&]() -> CPResult_t {
            const auto from = State::capioPathLocked(oldpath, olddirfd);
            const auto to   = State::capioPathLocked(newpath, newdirfd);
            if (isMemoryVariant() && from.has_value() != to.has_value()) {
                return -EXDEV;
            }
            resolved_old = from ? *from : std::string(oldpath);
            resolved_new = to ? *to : std::string(newpath);
            return CapioDirectory::renameAt2(olddirfd, resolved_old.c_str(), newdirfd,
                                             resolved_new.c_str(), flags);
        },
        [&] {
            const char *from = resolved_old.empty() ? oldpath : resolved_old.c_str();
            const char *to   = resolved_new.empty() ? newpath : resolved_new.c_str();
            return Kernel::renameAt2(olddirfd, from, newdirfd, to, flags);
        });
}

long CapioClient::getdents(const int fd, void *dirp, const unsigned count) {
    return State::dispatch(
        [&] {
            return CapioDirectory::getdents(fd, static_cast<linux_dirent64 *>(dirp),
                                            static_cast<off64_t>(count));
        },
        [&] {
#ifdef SYS_getdents
            return State::fromLibc(::syscall(SYS_getdents, fd, dirp, count));
#else
            return -ENOSYS;
#endif
        });
}

long CapioClient::getdents64(const int fd, void *dirp, const unsigned count) {
    return State::dispatch(
        [&] {
            return CapioDirectory::getdents64(fd, static_cast<linux_dirent64 *>(dirp),
                                              static_cast<off64_t>(count));
        },
        [&] {
#ifdef SYS_getdents64
            return State::fromLibc(::syscall(SYS_getdents64, fd, dirp, count));
#else
            return -ENOSYS;
#endif
        });
}

long CapioClient::chdir(const char *pathname) {
    if (pathname == nullptr) {
        return -EFAULT;
    }
    std::string resolved;
    return State::dispatch(
        [&] {
            resolved = State::resolveForCallLocked(pathname, AT_FDCWD);
            return CapioDirectory::chdir(resolved);
        },
        [&] {
            const char *target = resolved.empty() ? pathname : resolved.c_str();
            return Kernel::chdir(target);
        });
}

long CapioClient::fchdir(const int fd) {
    return State::dispatch([&] { return CapioDirectory::fchdir(fd); },
                           [&] { return Kernel::fchdir(fd); });
}

long CapioClient::getcwd(char *buf, const size_t size) {
    return State::dispatch([&] { return CapioDirectory::getcwd(buf, size); },
                           [&] { return Kernel::getcwd(buf, size); });
}

// -----------------------------------------------------------------------------
// Process
// -----------------------------------------------------------------------------

long CapioClient::umask(const mode_t mask) {
    return State::dispatch([&] { return CapioProcess::umask(mask); },
                           [&] { return Kernel::umask(mask); });
}

long CapioClient::execve(const char *pathname, char *const argv[], char *const envp[]) {
    if (pathname == nullptr) {
        return -EFAULT;
    }
    return State::dispatch([&] { return CapioProcess::execve(); },
                           [&] { return State::fromLibc(::execve(pathname, argv, envp)); });
}

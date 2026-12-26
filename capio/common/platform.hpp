#ifndef CAPIO_COMMON_PLATFORM_HPP
#define CAPIO_COMMON_PLATFORM_HPP

#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <string>
#include <string_view>

#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#ifdef __APPLE__
/// 64-bit signed file offset matching "%ld" on LP64 systems.
using off64_t = long;
/// 64-bit inode number.
using ino64_t = std::uint64_t;
static_assert(sizeof(off64_t) == sizeof(off_t));
#endif

#ifndef HOST_NAME_MAX
#ifdef _POSIX_HOST_NAME_MAX
#define HOST_NAME_MAX _POSIX_HOST_NAME_MAX
#else
#define HOST_NAME_MAX 255
#endif
#endif

#ifndef PATH_MAX
#define PATH_MAX 1024
#endif

#ifndef NAME_MAX
#define NAME_MAX 255
#endif

/**
 * @brief Translates logical CAPIO IPC names to kernel-accepted POSIX shared-memory and named
 * semaphore names.
 *
 * Linux preserves logical workflow names in `/dev/shm`. macOS limits POSIX shared-memory and named
 * semaphore names to 30 characters plus the terminating NUL (`PSEMNAMLEN = 31`), so longer names
 * are mapped deterministically to a fixed-length FNV-1a hash shared across processes.
 */
class PosixIpc {
  private:
    static constexpr std::size_t _MAX_DARWIN_NAME_LEN = 30; ///< Maximum XNU POSIX IPC name length.

  public:
    /**
     * Return the kernel IPC object name corresponding to @p logical_name.
     *
     * @param logical_name Logical CAPIO shared-memory or semaphore name.
     * @return Kernel-compatible POSIX IPC name.
     */
    [[nodiscard]] static std::string name(const std::string_view logical_name) {
#ifdef __APPLE__
        std::string result(logical_name);
        if (result.empty() || result.front() != '/') {
            result.insert(result.begin(), '/');
        }
        const bool embedded_slash = result.find('/', 1) != std::string_view::npos;
        if (result.size() > _MAX_DARWIN_NAME_LEN || embedded_slash) {
            std::uint64_t hash = 14695981039346656037ULL;
            for (const char ch : logical_name) {
                hash = (hash ^ static_cast<unsigned char>(ch)) * 1099511628211ULL;
            }
            char hashed[32];
            std::snprintf(hashed, sizeof(hashed), "/capio_%016llx",
                          static_cast<unsigned long long>(hash));
            return hashed;
        }
        return result;
#else
        return std::string(logical_name);
#endif
    }
};

/**
 * @brief Portable accessors for nanosecond file timestamps in `struct stat`.
 */
class StatTimes {
  public:
    /**
     * Access the last-access timestamp of @p statbuf.
     *
     * @param statbuf File status structure.
     * @return Mutable reference to the access `timespec`.
     */
    [[nodiscard]] static timespec &access(struct stat &statbuf) noexcept {
#ifdef __APPLE__
        return statbuf.st_atimespec;
#else
        return statbuf.st_atim;
#endif
    }

    /**
     * Read the last-access timestamp of @p statbuf.
     *
     * @param statbuf File status structure.
     * @return Const reference to the access `timespec`.
     */
    [[nodiscard]] static const timespec &access(const struct stat &statbuf) noexcept {
#ifdef __APPLE__
        return statbuf.st_atimespec;
#else
        return statbuf.st_atim;
#endif
    }

    /**
     * Access the last-modification timestamp of @p statbuf.
     *
     * @param statbuf File status structure.
     * @return Mutable reference to the modification `timespec`.
     */
    [[nodiscard]] static timespec &modify(struct stat &statbuf) noexcept {
#ifdef __APPLE__
        return statbuf.st_mtimespec;
#else
        return statbuf.st_mtim;
#endif
    }

    /**
     * Read the last-modification timestamp of @p statbuf.
     *
     * @param statbuf File status structure.
     * @return Const reference to the modification `timespec`.
     */
    [[nodiscard]] static const timespec &modify(const struct stat &statbuf) noexcept {
#ifdef __APPLE__
        return statbuf.st_mtimespec;
#else
        return statbuf.st_mtim;
#endif
    }

    /**
     * Access the status-change timestamp of @p statbuf.
     *
     * @param statbuf File status structure.
     * @return Mutable reference to the status-change `timespec`.
     */
    [[nodiscard]] static timespec &change(struct stat &statbuf) noexcept {
#ifdef __APPLE__
        return statbuf.st_ctimespec;
#else
        return statbuf.st_ctim;
#endif
    }

    /**
     * Read the status-change timestamp of @p statbuf.
     *
     * @param statbuf File status structure.
     * @return Const reference to the status-change `timespec`.
     */
    [[nodiscard]] static const timespec &change(const struct stat &statbuf) noexcept {
#ifdef __APPLE__
        return statbuf.st_ctimespec;
#else
        return statbuf.st_ctim;
#endif
    }
};

/**
 * @brief Portable POSIX descriptor and socket helpers for server subsystems.
 */
class PosixIo {
  private:
    /**
     * Configure close-on-exec (and optional non-blocking I/O) on @p fd.
     *
     * @param fd Open file descriptor.
     * @param non_blocking If true, set `O_NONBLOCK` as well.
     * @return True on success.
     */
    [[nodiscard]] static bool _configureDescriptor(const int fd,
                                                   const bool non_blocking = false) noexcept {
        const int fd_flags = fcntl(fd, F_GETFD);
        if (fd_flags < 0 || fcntl(fd, F_SETFD, fd_flags | FD_CLOEXEC) != 0) {
            return false;
        }
        if (non_blocking) {
            const int status_flags = fcntl(fd, F_GETFL, 0);
            if (status_flags < 0 || fcntl(fd, F_SETFL, status_flags | O_NONBLOCK) != 0) {
                return false;
            }
        }
        return true;
    }

    /**
     * Disable `SIGPIPE` delivery on @p fd where the kernel exposes a socket option for it.
     *
     * @param fd Open socket descriptor.
     */
    static void _disableSigpipe([[maybe_unused]] const int fd) noexcept {
#ifdef SO_NOSIGPIPE
        const int enabled = 1;
        setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof(enabled));
#endif
    }

  public:
    /**
     * Create a close-on-exec pipe, optionally non-blocking on both ends.
     *
     * @param fds Two-element array receiving `{read_fd, write_fd}`, or `{-1, -1}` on failure.
     * @param non_blocking If true, configure both ends with `O_NONBLOCK`.
     * @return True on success.
     */
    [[nodiscard]] static bool makePipe(int fds[2], const bool non_blocking = false) noexcept {
        if (pipe(fds) != 0) {
            fds[0] = -1;
            fds[1] = -1;
            return false;
        }
        if (!_configureDescriptor(fds[0], non_blocking) ||
            !_configureDescriptor(fds[1], non_blocking)) {
            close(fds[0]);
            close(fds[1]);
            fds[0] = -1;
            fds[1] = -1;
            return false;
        }
        return true;
    }

    /**
     * Create a close-on-exec socket with `SIGPIPE` suppressed where supported.
     *
     * @param domain Communication domain (e.g. `AF_INET`).
     * @param type Socket type (e.g. `SOCK_STREAM`).
     * @param protocol Protocol number.
     * @return Non-negative socket descriptor, or `-1` on error.
     */
    [[nodiscard]] static int makeSocket(const int domain, const int type,
                                        const int protocol = 0) noexcept {
        const int fd = socket(domain, type, protocol);
        if (fd < 0) {
            return -1;
        }
        if (!_configureDescriptor(fd)) {
            close(fd);
            return -1;
        }
        _disableSigpipe(fd);
        return fd;
    }

    /**
     * Create a close-on-exec connected socket pair with `SIGPIPE` suppressed where supported.
     *
     * @param domain Communication domain (e.g. `AF_UNIX`).
     * @param type Socket type (e.g. `SOCK_STREAM`).
     * @param protocol Protocol number.
     * @param fds Two-element array receiving the connected socket descriptors.
     * @return True on success.
     */
    [[nodiscard]] static bool makeSocketPair(const int domain, const int type, const int protocol,
                                             int fds[2]) noexcept {
        if (socketpair(domain, type, protocol, fds) != 0) {
            return false;
        }
        if (!_configureDescriptor(fds[0]) || !_configureDescriptor(fds[1])) {
            close(fds[0]);
            close(fds[1]);
            return false;
        }
        _disableSigpipe(fds[0]);
        _disableSigpipe(fds[1]);
        return true;
    }

    /**
     * Send bytes on a socket without raising `SIGPIPE`.
     *
     * @param fd Socket (or non-socket) descriptor.
     * @param data Buffer to send.
     * @param size Number of bytes to send.
     * @param flags Additional `send()` flags such as `MSG_DONTWAIT`.
     * @return Number of bytes sent, or `-1` on error.
     */
    static ssize_t sendNoSignal(const int fd, const void *data, const std::size_t size,
                                const int flags = 0) noexcept {
#ifdef __APPLE__
        _disableSigpipe(fd);
#endif
#ifdef MSG_NOSIGNAL
        return ::send(fd, data, size, flags | MSG_NOSIGNAL);
#else
        return ::send(fd, data, size, flags);
#endif
    }
};

#endif // CAPIO_COMMON_PLATFORM_HPP

#ifndef CAPIO_COMMON_PLATFORM_HPP
#define CAPIO_COMMON_PLATFORM_HPP

#include <cstdint>
#include <cstdio>
#include <string>

#include <climits>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#ifdef __APPLE__
#include <pthread.h>

// The Linux names that the shared and server code uses, and that macOS lacks

using off64_t = long;          ///< 64-bit file offset, printed with "%ld" as on Linux.
using ino64_t = std::uint64_t; ///< 64-bit inode number.
static_assert(sizeof(off64_t) == sizeof(off_t));

#define st_atim st_atimespec
#define st_mtim st_mtimespec
#define st_ctim st_ctimespec

#ifndef HOST_NAME_MAX
#define HOST_NAME_MAX _POSIX_HOST_NAME_MAX
#endif

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0 // the server ignores SIGPIPE
#endif

#ifndef SOCK_CLOEXEC
#define SOCK_CLOEXEC 0 // the server never calls exec
#endif

/**
 * Return the identifier of the calling thread, unique in the whole system.
 *
 * @return Thread identifier of the calling thread.
 */
inline pid_t gettid() noexcept {
    std::uint64_t tid = 0;
    pthread_threadid_np(nullptr, &tid);
    return static_cast<pid_t>(tid);
}
#endif

/**
 * @brief Names of the POSIX shared memory objects and semaphores, as the kernel accepts them.
 */
class PosixIpc {
  public:
    /**
     * Return the kernel name of a shared memory object or semaphore. It is @p name itself, except
     * on macOS, which takes at most 30 characters: a longer name is replaced by its FNV-1a hash,
     * which is the same in every process.
     *
     * @param name CAPIO name of the object.
     * @return Name to give to the kernel.
     */
    [[nodiscard]] static std::string name(const std::string &name) {
#ifdef __APPLE__
        const std::string result = name.rfind('/', 0) == 0 ? name : "/" + name;
        if (result.size() > 30 || result.find('/', 1) != std::string::npos) {
            std::uint64_t hash = 14695981039346656037ULL;
            for (const char ch : name) {
                hash = (hash ^ static_cast<unsigned char>(ch)) * 1099511628211ULL;
            }
            char hashed[32];
            std::snprintf(hashed, sizeof(hashed), "/capio_%016llx",
                          static_cast<unsigned long long>(hash));
            return hashed;
        }
        return result;
#else
        return name;
#endif
    }
};

/**
 * @brief Descriptors made with calls that every platform has.
 */
class PosixIo {
  public:
    /**
     * Create a close-on-exec pipe.
     *
     * @param fds Receives the read end and the write end.
     * @param non_blocking Whether both ends are non-blocking.
     * @return True on success.
     */
    [[nodiscard]] static bool makePipe(int fds[2], const bool non_blocking = false) {
#ifdef __APPLE__
        if (pipe(fds) != 0) {
            return false;
        }
        for (const int fd : {fds[0], fds[1]}) {
            fcntl(fd, F_SETFD, FD_CLOEXEC);
            if (non_blocking) {
                fcntl(fd, F_SETFL, O_NONBLOCK);
            }
        }
        return true;
#else
        return pipe2(fds, O_CLOEXEC | (non_blocking ? O_NONBLOCK : 0)) == 0;
#endif
    }
};

#endif // CAPIO_COMMON_PLATFORM_HPP

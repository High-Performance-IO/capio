#ifndef CAPIO_COMMON_PLATFORM_HPP
#define CAPIO_COMMON_PLATFORM_HPP

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>

#include <climits>
#include <fcntl.h>
#include <semaphore.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#ifdef __APPLE__
#include <arpa/inet.h>
#include <mach/mach.h>
#include <pthread.h>

// The Linux names that the shared and server code uses, and that macOS lacks

using off64_t = long;          ///< 64-bit file offset, printed with "%ld" as on Linux.
using ino64_t = std::uint64_t; ///< 64-bit inode number.
static_assert(sizeof(off64_t) == sizeof(off_t));

#define st_atim st_atimespec
#define st_mtim st_mtimespec
#define st_ctim st_ctimespec

#ifndef htobe64
#define htobe64 htonll
#define be64toh ntohll
#endif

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

/**
 * Stand-in for SYS_gettid, the only system call of the shared and server code: macOS gives that
 * number another meaning.
 *
 * @return Thread identifier of the calling thread.
 */
inline long platform_syscall(long) noexcept { return gettid(); }
#else
#include <endian.h>

#define platform_syscall syscall
#endif

/**
 * @brief What the code asks about the system it is built for, where a wrapper is not enough.
 */
class HostPlatform {
  public:
#ifdef __APPLE__
    static constexpr bool isMacOS = true; ///< Whether this is macOS, and not Linux.
#else
    static constexpr bool isMacOS = false; ///< Whether this is macOS, and not Linux.
#endif
};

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

/**
 * @brief The calls on a named semaphore that differ between the platforms.
 */
class PosixSemaphore {
#ifdef __APPLE__
    std::atomic<int> _waiting{0}; ///< Threads of this process inside wait().
#endif

  public:
    /**
     * Wait on a semaphore, again if a signal handler interrupts it: with SA_RESTART too, sem_wait
     * then fails.
     *
     * @param sem Semaphore to acquire.
     * @return True on success, false with errno set otherwise.
     */
    [[nodiscard]] bool wait(sem_t *sem) {
#ifdef __APPLE__
        ++_waiting;
#endif
        int result;
        do {
            result = sem_wait(sem);
        } while (result == -1 && errno == EINTR);
#ifdef __APPLE__
        --_waiting;
#endif
        return result == 0;
    }

    /**
     * Close a semaphore. On macOS sem_close blocks while a thread of this process waits, as the
     * reader of the requests does when the server ends: the semaphore is then left to the end of
     * the process.
     *
     * @param sem Semaphore to close.
     * @return True on success, false with errno set otherwise.
     */
    [[nodiscard]] bool close(sem_t *sem) const {
#ifdef __APPLE__
        if (_waiting != 0) {
            return true;
        }
#endif
        return sem_close(sem) == 0;
    }
};

/**
 * @brief Memory of the host, and files mapped in memory.
 */
class PosixMemory {
  public:
    /**
     * Change the size of a shared mapping of a whole file, which may move.
     *
     * @param fd Descriptor of the file, which already has the new size.
     * @param data Current mapping. It is still valid if the call fails.
     * @param size Size of the current mapping.
     * @param new_size Size of the new mapping.
     * @return New mapping, or MAP_FAILED.
     */
    [[nodiscard]] static void *remap([[maybe_unused]] const int fd, void *data, const size_t size,
                                     const size_t new_size) {
#ifdef __APPLE__
        void *const mapped = mmap(nullptr, new_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (mapped != MAP_FAILED) {
            munmap(data, size);
        }
        return mapped;
#else
        return mremap(data, size, new_size, MREMAP_MAYMOVE);
#endif
    }

    /**
     * Return the memory that the host has available.
     *
     * @param with_cache Whether to count the cache that the kernel can drop. On macOS it always is.
     * @return Bytes available, or nothing if the system does not tell.
     */
    [[nodiscard]] static std::optional<std::uint64_t>
    available([[maybe_unused]] const bool with_cache) {
#ifdef __APPLE__
        static const mach_port_t host = mach_host_self(); // each call would take one more reference
        vm_statistics64_data_t vm{};
        mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
        if (host_statistics64(host, HOST_VM_INFO64, reinterpret_cast<host_info64_t>(&vm), &count) !=
            KERN_SUCCESS) {
            return std::nullopt;
        }
        // free_count includes the speculative pages
        return (static_cast<std::uint64_t>(vm.free_count) + vm.inactive_count) *
               static_cast<std::uint64_t>(getpagesize());
#else
        if (!with_cache) {
            const long pages     = sysconf(_SC_AVPHYS_PAGES);
            const long page_size = sysconf(_SC_PAGE_SIZE);
            if (pages < 0 || page_size < 0) {
                return std::nullopt;
            }
            return static_cast<std::uint64_t>(pages) * static_cast<std::uint64_t>(page_size);
        }
        static const int meminfo = open("/proc/meminfo", O_RDONLY | O_CLOEXEC);

        char text[257]; // MemAvailable is the third line: 256 bytes is enough
        const ssize_t length          = pread(meminfo, text, sizeof(text) - 1, 0);
        text[length > 0 ? length : 0] = '\0';

        constexpr char key[]    = "MemAvailable:";
        const char *const value = std::strstr(text, key);
        if (value == nullptr) {
            return std::nullopt;
        }
        return std::strtoull(value + sizeof(key) - 1, nullptr, 10) * 1024;
#endif
    }
};

#endif // CAPIO_COMMON_PLATFORM_HPP

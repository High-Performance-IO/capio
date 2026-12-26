/**
 * @file platform.hpp
 * @brief Translation of the calls of Linux to macOS.
 *
 * CAPIO is written with the calls of Linux. On Linux this file adds nothing: they are those of the
 * system. On macOS each call that is missing, or that behaves in another way, is replaced here by a
 * function that takes the same arguments and does what Linux does. The code that calls it does not
 * change, and includes this file before it uses the call.
 */
#ifndef CAPIO_COMMON_PLATFORM_HPP
#define CAPIO_COMMON_PLATFORM_HPP

#ifndef __APPLE__

#include <endian.h>
#include <sys/eventfd.h>

#else

#include <array>
#include <atomic>
#include <cerrno>
#include <climits>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>

#include <arpa/inet.h>
#include <fcntl.h>
#include <mach/mach.h>
#include <pthread.h>
#include <semaphore.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

// The functions below are free functions, and not members of a class, because each one takes the
// place of a call of the system, by its name.

/* ------------------------------------------------------------- types and constants */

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

/* ------------------------------------------------------------- threads */

/// gettid: the identifier of the calling thread, unique in the whole system.
inline pid_t gettid() noexcept {
    std::uint64_t tid = 0;
    pthread_threadid_np(nullptr, &tid);
    return static_cast<pid_t>(tid);
}

/// syscall: SYS_gettid is the only one that the shared and server code uses. Its number has another
/// meaning on macOS.
inline long macos_syscall(long) noexcept { return gettid(); }

/* ------------------------------------------------------------- shared memory */

/// The name that macOS takes for a shared memory object or a semaphore. It has at most 30
/// characters: a longer one is replaced by its FNV-1a hash, the same in every process.
inline std::string macos_ipc_name(const std::string &name) {
    const std::string result = name.rfind('/', 0) == 0 ? name : "/" + name;
    if (result.find('/', 1) != std::string::npos) {
        return ""; // Linux refuses it, and macOS refuses this
    }
    if (result.size() <= 30) {
        return result;
    }
    std::uint64_t hash = 14695981039346656037ULL;
    for (const char ch : name) {
        hash = (hash ^ static_cast<unsigned char>(ch)) * 1099511628211ULL;
    }
    char hashed[32];
    std::snprintf(hashed, sizeof(hashed), "/capio_%016llx", static_cast<unsigned long long>(hash));
    return hashed;
}

/// Whether the process that made a shared memory object with O_EXCL has ended. @p name is the one
/// that macOS takes.
inline bool macos_shm_is_stale(const std::string &name) {
    const int fd = shm_open(name.c_str(), O_RDONLY);
    if (fd == -1) {
        return false;
    }
    bool stale        = false;
    void *const owner = mmap(nullptr, sizeof(pid_t), PROT_READ, MAP_SHARED, fd, 0);
    if (owner != MAP_FAILED) {
        const pid_t pid = *static_cast<const pid_t *>(owner);
        stale           = pid > 0 && kill(pid, 0) == -1 && errno == ESRCH;
        munmap(owner, sizeof(pid_t));
    }
    close(fd);
    return stale;
}

/// shm_open. There is no /dev/shm from which a user can remove what a killed process left: an
/// object made with O_EXCL holds the pid of its process, and is replaced once that process has
/// ended.
inline int macos_shm_open(const char *name, const int flags, const mode_t mode = 0) {
    const std::string ipc_name = macos_ipc_name(name);
    if ((flags & O_EXCL) == 0) {
        return shm_open(ipc_name.c_str(), flags, mode);
    }
    const int writable = (flags & ~O_ACCMODE) | O_RDWR;
    int fd             = shm_open(ipc_name.c_str(), writable, mode);
    if (fd == -1 && errno == EEXIST) {
        if (!macos_shm_is_stale(ipc_name)) {
            errno = EEXIST;
            return -1;
        }
        shm_unlink(ipc_name.c_str());
        fd = shm_open(ipc_name.c_str(), writable, mode);
    }
    if (fd != -1 && ftruncate(fd, sizeof(pid_t)) == 0) {
        void *const owner = mmap(nullptr, sizeof(pid_t), PROT_WRITE, MAP_SHARED, fd, 0);
        if (owner != MAP_FAILED) {
            *static_cast<pid_t *>(owner) = getpid();
            munmap(owner, sizeof(pid_t));
        }
    }
    return fd;
}

/// shm_unlink, with the name that shm_open gave to the object.
inline int macos_shm_unlink(const char *name) { return shm_unlink(macos_ipc_name(name).c_str()); }

/// ftruncate. A shared memory object takes a size only once: one that is large enough is left as it
/// is.
inline int macos_ftruncate(const int fd, const off_t size) {
    if (ftruncate(fd, size) == 0) {
        return 0;
    }
    const int error = errno;
    struct stat info{};
    if (error == EINVAL && size >= 0 && fstat(fd, &info) == 0 && info.st_size >= size) {
        return 0;
    }
    errno = error;
    return -1;
}

/* ------------------------------------------------------------- mapped files */

#define MREMAP_MAYMOVE 1

/// The descriptors of the shared mappings of this process, by address: mremap needs them.
struct MacosMappings {
    std::mutex mutex;                        ///< Protects descriptors.
    std::map<const void *, int> descriptors; ///< Descriptor given to mmap, by address.
};

/// The only MacosMappings. It is never destroyed: mappings are removed until the process ends.
inline MacosMappings &macos_mappings() {
    static auto *const mappings = new MacosMappings();
    return *mappings;
}

/// mmap, which notes the descriptor for mremap.
inline void *macos_mmap(void *address, const size_t size, const int protection, const int flags,
                        const int fd, const off_t offset) {
    void *const data = mmap(address, size, protection, flags, fd, offset);
    if (data != MAP_FAILED && fd != -1 && (flags & MAP_SHARED) != 0) {
        const std::lock_guard lock(macos_mappings().mutex);
        macos_mappings().descriptors[data] = fd;
    }
    return data;
}

/// munmap of a whole mapping.
inline int macos_munmap(void *address, const size_t size) {
    {
        const std::lock_guard lock(macos_mappings().mutex);
        macos_mappings().descriptors.erase(address);
    }
    return munmap(address, size);
}

/// mremap with MREMAP_MAYMOVE, of a whole shared mapping whose descriptor is still open: the file
/// is mapped again.
inline void *macos_mremap(void *address, const size_t size, const size_t new_size, int) {
    int fd = -1;
    {
        const std::lock_guard lock(macos_mappings().mutex);
        const auto mapping = macos_mappings().descriptors.find(address);
        if (mapping == macos_mappings().descriptors.end()) {
            errno = EINVAL;
            return MAP_FAILED;
        }
        fd = mapping->second;
    }
    void *const data = macos_mmap(nullptr, new_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (data != MAP_FAILED) {
        macos_munmap(address, size);
    }
    return data;
}

/* ------------------------------------------------------------- semaphores */

/// How many threads of this process wait on a semaphore. Two semaphores may share a counter: then
/// one may be left open when it could be closed.
inline std::atomic<int> &macos_sem_waiting(const sem_t *sem) {
    static std::array<std::atomic<int>, 1024> waiting{};
    return waiting[reinterpret_cast<std::uintptr_t>(sem) % waiting.size()];
}

/// sem_open, with the name that macOS takes.
inline sem_t *macos_sem_open(const char *name, const int flags, const mode_t mode = 0,
                             const unsigned value = 0) {
    return sem_open(macos_ipc_name(name).c_str(), flags, mode, value);
}

/// sem_unlink, with the name that sem_open gave to the semaphore.
inline int macos_sem_unlink(const char *name) { return sem_unlink(macos_ipc_name(name).c_str()); }

/// sem_wait, which goes on waiting after a signal, and tells sem_close that it waits.
inline int macos_sem_wait(sem_t *sem) {
    auto &waiting = macos_sem_waiting(sem);
    ++waiting;
    int result;
    do {
        result = sem_wait(sem);
    } while (result == -1 && errno == EINTR);
    --waiting;
    return result;
}

/// sem_close. On macOS it blocks while a thread of this process waits, as the reader of the
/// requests does when the server ends: the semaphore is then left to the end of the process.
inline int macos_sem_close(sem_t *sem) { return macos_sem_waiting(sem) != 0 ? 0 : sem_close(sem); }

/// sem_getvalue, which macOS does not implement: it takes the semaphore until it cannot, and gives
/// back what it took.
inline int macos_sem_getvalue(sem_t *sem, int *value) {
    *value = 0;
    while (sem_trywait(sem) == 0) {
        ++*value;
    }
    for (int i = 0; i < *value; ++i) {
        sem_post(sem);
    }
    return 0;
}

/* ------------------------------------------------------------- descriptors */

/// pipe2
inline int pipe2(int fds[2], const int flags) {
    if (pipe(fds) != 0) {
        return -1;
    }
    for (const int fd : {fds[0], fds[1]}) {
        if ((flags & O_CLOEXEC) != 0) {
            fcntl(fd, F_SETFD, FD_CLOEXEC);
        }
        if ((flags & O_NONBLOCK) != 0) {
            fcntl(fd, F_SETFL, O_NONBLOCK);
        }
    }
    return 0;
}

#define EFD_CLOEXEC O_CLOEXEC
#define EFD_NONBLOCK O_NONBLOCK

/// eventfd with an initial value of 0, to wake up a thread: a pipe open at both ends by one
/// descriptor. Each read takes one write, where that of an eventfd takes all of them.
inline int eventfd(unsigned, const int flags) {
    char directory[PATH_MAX];
    if (confstr(_CS_DARWIN_USER_TEMP_DIR, directory, sizeof(directory)) == 0) {
        return -1;
    }
    std::string path = std::string(directory) + "/capio_event_XXXXXX";
    if (mkdtemp(path.data()) == nullptr) {
        return -1;
    }
    const std::string pipe = path + "/pipe";
    const int fd =
        mkfifo(pipe.c_str(), S_IRUSR | S_IWUSR) == 0 ? open(pipe.c_str(), O_RDWR | flags) : -1;
    unlink(pipe.c_str());
    rmdir(path.c_str());
    return fd;
}

/* ------------------------------------------------------------- memory of the host */

#define _SC_AVPHYS_PAGES (-1000) // not a name of macOS

#ifndef CAPIO_MEMORY_CHECKS_NONE
#undef CAPIO_MEMORY_CHECKS_FAST
#define CAPIO_MEMORY_CHECKS_FAST // there is no /proc/meminfo, that the full check reads
#endif

/// sysconf, with _SC_AVPHYS_PAGES from the Mach kernel. It counts the inactive pages too, which
/// macOS frees on demand.
inline long macos_sysconf(const int name) {
    if (name != _SC_AVPHYS_PAGES) {
        return sysconf(name);
    }
    static const mach_port_t host = mach_host_self(); // each call would take one more reference
    vm_statistics64_data_t vm{};
    mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
    if (host_statistics64(host, HOST_VM_INFO64, reinterpret_cast<host_info64_t>(&vm), &count) !=
        KERN_SUCCESS) {
        return -1;
    }
    return static_cast<long>(vm.free_count) + static_cast<long>(vm.inactive_count);
}

/* ------------------------------------------------------------- the names of Linux */

// From here on, the calls are those above
#define syscall macos_syscall
#define shm_open macos_shm_open
#define shm_unlink macos_shm_unlink
#define ftruncate macos_ftruncate
#define mmap macos_mmap
#define munmap macos_munmap
#define mremap macos_mremap
#define sem_open macos_sem_open
#define sem_unlink macos_sem_unlink
#define sem_wait macos_sem_wait
#define sem_close macos_sem_close
#define sem_getvalue macos_sem_getvalue
#define sysconf macos_sysconf

#endif // __APPLE__

#endif // CAPIO_COMMON_PLATFORM_HPP

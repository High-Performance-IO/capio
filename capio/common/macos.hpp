#ifndef CAPIO_COMMON_MACOS_HPP
#define CAPIO_COMMON_MACOS_HPP

// What CAPIO takes from Linux and macOS lacks. Force-included in every source on Apple (see the
// top level CMakeLists.txt), and empty elsewhere.
#ifdef __APPLE__

#include <cerrno>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <string>

#include <fcntl.h>
#include <pthread.h>
#include <semaphore.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <unistd.h>

using off64_t = off_t;
using ino64_t = uint64_t;
using loff_t  = off_t;

// no such flag: it tests as never set
#define O_PATH 0

#ifndef HOST_NAME_MAX
#define HOST_NAME_MAX 255
#endif

inline pid_t gettid() {
    uint64_t tid = 0;
    pthread_threadid_np(nullptr, &tid);
    return static_cast<pid_t>(tid);
}

// the Linux names of the file times
#define st_atim st_atimespec
#define st_mtim st_mtimespec
#define st_ctim st_ctimespec

// CAPIO only asks the kernel for the thread id: macOS has a SYS_gettid, but it means another thing
inline long capio_macos_syscall(long number) { return number == SYS_gettid ? gettid() : -1; }

/// macOS limits the names of shared memory and named semaphores to 31 characters: longer ones are
/// replaced by their hash, the same in every process
inline std::string capio_ipc_name(const char *name) {
    const std::string full(name);
    if (full.size() < 31) {
        return full;
    }
    uint64_t hash = 14695981039346656037ULL; // FNV-1a
    for (const unsigned char c : full) {
        hash = (hash ^ c) * 1099511628211ULL;
    }
    char short_name[32];
    snprintf(short_name, sizeof(short_name), "/capio_%016llx",
             static_cast<unsigned long long>(hash));
    return short_name;
}

inline int capio_shm_open(const char *name, int flags, mode_t mode) {
    return shm_open(capio_ipc_name(name).c_str(), flags, mode);
}
inline int capio_shm_unlink(const char *name) { return shm_unlink(capio_ipc_name(name).c_str()); }
inline sem_t *capio_sem_open(const char *name, int flags) {
    return sem_open(capio_ipc_name(name).c_str(), flags);
}
inline sem_t *capio_sem_open(const char *name, int flags, mode_t mode, unsigned int value) {
    return sem_open(capio_ipc_name(name).c_str(), flags, mode, value);
}
inline int capio_sem_unlink(const char *name) { return sem_unlink(capio_ipc_name(name).c_str()); }

// macOS has no sem_getvalue (it fails with ENOSYS): count by taking the tokens and giving them back
// shortcut: another thread taking a token meanwhile makes the count too low, which is fine for the
// tests and polling loops that use it, not for exact accounting
inline int capio_sem_getvalue(sem_t *sem, int *value) {
    int count = 0;
    while (sem_trywait(sem) == 0) {
        ++count;
    }
    for (int i = 0; i < count; ++i) {
        sem_post(sem);
    }
    *value = count;
    return 0;
}

#define sem_getvalue capio_sem_getvalue
#define shm_open capio_shm_open
#define shm_unlink capio_shm_unlink
#define sem_open capio_sem_open
#define sem_unlink capio_sem_unlink

#endif // __APPLE__
#endif // CAPIO_COMMON_MACOS_HPP

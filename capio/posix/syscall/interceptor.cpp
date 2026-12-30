/**
 * @file interceptor.cpp
 * @brief Syscall classification helpers of `Interceptor` (`isThread` and `createsProcess`).
 *
 * Kept under `syscall/` rather than `src/` so programs that build the POSIX handler classes
 * without intercepting system calls (such as PyCAPIO or `libcapio`) do not compile raw Linux
 * `SYS_clone` / `SYS_clone3` / `SYS_fork` / `SYS_vfork` classification code.
 */

#include "syscall/interceptor.hpp"

#include <linux/sched.h>
#include <sys/syscall.h>

bool Interceptor::isThread(const long syscall_number, const long arg0) {
#ifdef SYS_clone3
    if (syscall_number == SYS_clone3) {
        const auto *args = reinterpret_cast<const struct clone_args *>(arg0);
        return args != nullptr && (args->flags & CLONE_THREAD) != 0;
    }
#endif
    return syscall_number == SYS_clone && (static_cast<unsigned long>(arg0) & CLONE_THREAD) != 0;
}

bool Interceptor::createsProcess(const long syscall_number, const long arg0) {
    bool clones = syscall_number == SYS_clone;
#ifdef SYS_clone3
    clones = clones || syscall_number == SYS_clone3;
#endif
    bool forks = false;
#ifdef SYS_fork
    forks = forks || syscall_number == SYS_fork;
#endif
#ifdef SYS_vfork
    forks = forks || syscall_number == SYS_vfork;
#endif
    return forks || (clones && !isThread(syscall_number, arg0));
}

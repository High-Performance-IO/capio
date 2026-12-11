#ifndef CAPIO_POSIX_HANDLERS_EXECVE_HPP
#define CAPIO_POSIX_HANDLERS_EXECVE_HPP

#if defined(SYS_execve)

#include "utils/data.hpp"
#include "utils/filesystem.hpp"
#include "utils/tid.hpp"
#include "utils/types.hpp"

CPResult_t execve_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    START_LOG(capio_tid(), "call()");

    // Nothing is closed before the exec works. The snapshot tells the program after it which
    // descriptors the kernel closed (close-on-exec), and that program tells the server.
    for (const int fd : fd_table->fds()) {
        const long fd_flags = syscall_no_intercept(SYS_fcntl, fd, F_GETFD);
        if (fd_flags < 0) { // closed by a call CAPIO does not handle yet
            fd_table->remove(fd);
        } else {
            fd_table->setCloexec(fd, (fd_flags & FD_CLOEXEC) != 0);
        }
    }
    // The caches do not survive the exec: the server needs the data written, and the offsets read
    MEMORY_MODE({
        write_cache->flush();
        read_cache->flush();
    })
    // Named after the process: after the exec, its only thread has the process id, whichever
    // thread called it
    fd_table->createSnapshot(syscall_no_intercept(SYS_getpid));

    return CAPIO_TO_KERNEL;
}

#endif // SYS_execve
#endif // CAPIO_POSIX_HANDLERS_EXECVE_HPP

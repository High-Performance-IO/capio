#include "handlers/process_handlers.hpp"

#include "utils/cache.hpp"
#include "utils/common.hpp"
#include "utils/data.hpp"
#include "utils/filesystem.hpp"
#include "utils/requests.hpp"
#include "utils/tid.hpp"
#include "utils/umask.hpp"

#include "handlers/read_handlers.hpp"
#include "utils/clone.hpp"
#include "utils/types.hpp"
#include <linux/fs.h>

#if defined(SYS_exit) || defined(SYS_exit_group)
void ProcessHandlers::capio_close_all_fs(const long tid) {
    START_LOG(tid, "call()");
    for (const int fd : fd_table->fds()) {
        close_request(fd, tid, flush_capio_fd(fd));
    }
}
#endif

#if defined(SYS_exit) || defined(SYS_exit_group)
bool ProcessHandlers::capio_is_last_thread_fs() {
    struct stat tasks{};
    // a directory has a link for each subdirectory, plus two
    return syscall_no_intercept(SYS_newfstatat, AT_FDCWD, "/proc/self/task", &tasks, 0) == 0 &&
           tasks.st_nlink <= 3;
}
#endif

#if defined(SYS_exit) || defined(SYS_exit_group)
void ProcessHandlers::capio_exit(const long tid, const bool whole_process) {
    START_LOG(tid, "call(whole_process=%s)", whole_process ? "true" : "false");

    LOG("Thread %d is a CAPIO thread: clean up", tid);
    MEMORY_MODE({
        read_cache->flush();
        write_cache->flush();
    })
    FS_MODE({
        // The end of a thread closes nothing: only the last one is the exit of the process
        if (whole_process || ProcessHandlers::capio_is_last_thread_fs()) {
            ProcessHandlers::capio_close_all_fs(tid);
        }
    })
    exit_group_request(tid);
}
#endif

#if defined(SYS_execve)
CPResult_t ProcessHandlers::capio_execve() {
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
#endif

#if defined(SYS_fork)
CPResult_t ProcessHandlers::capio_fork() {
    auto pid = static_cast<pid_t>(syscall_no_intercept(SYS_fork));
    if (pid == 0) {
        capio_reset_tid(); // the child has the id of its parent until here
    }
    START_LOG(capio_tid(), "call(pid=%ld)", pid);

    if (pid == 0) { // child
        initialize_new_thread();
    }

    return pid;
}
#endif

#if defined(SYS_ioctl)
CPResult_t ProcessHandlers::capio_ioctl([[maybe_unused]] const int fd,
                                        [[maybe_unused]] const unsigned long request,
                                        [[maybe_unused]] const long arg) {
    START_LOG(capio_tid(), "call(fd=%d, request=%lu)", fd, request);

    FS_MODE({
        // A real descriptor: the kernel runs it. FICLONE(dest, src) is an instant snapshot of src,
        // so it waits for its commit.
        int source = -1;
        if (request == FICLONE) {
            source = static_cast<int>(arg);
        } else if (request == FICLONERANGE && arg != 0) {
            source =
                static_cast<int>(reinterpret_cast<const struct file_clone_range *>(arg)->src_fd);
        }
        if (source >= 0) {
            ReadHandlers::capio_wait_for_data_fs(source, 0, CAPIO_UNTIL_COMMIT_FS, capio_tid());
        }
        return CAPIO_TO_KERNEL;
    })

    MEMORY_MODE({
        // TODO: support ioctl on CAPIO files properly (e.g. FIONREAD, FICLONE) instead of ENOTTY
        if (fd_table->contains(fd)) {
            return -ENOTTY;
        }
        return CAPIO_TO_KERNEL;
    })
}
#endif

#if defined(SYS_sync_file_range) || defined(SYS_sync_file_range2)
CPResult_t ProcessHandlers::capio_sync_file_range([[maybe_unused]] const int fd) {
    START_LOG(capio_tid(), "call(fd=%d)", fd);

    MEMORY_MODE({
        if (fd_table->contains(fd)) {
            throw CapioUnimplementedException("sync_file_range");
        }
    })
    return CAPIO_TO_KERNEL;
}
#endif

#if defined(SYS_umask)
CPResult_t ProcessHandlers::capio_set_umask(const mode_t mask) {
    const long previous = syscall_no_intercept(SYS_umask, mask);
    capio_umask         = mask & 0777;
    return previous;
}
#endif

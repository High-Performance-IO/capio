/**
 * @file capio_process.cpp
 * @brief Implementation of CapioProcess for process-lifecycle and control system calls.
 */

#include "handlers/capio_process.hpp"

#include <linux/sched.h>

#include <fcntl.h>
#include <linux/fs.h>
#include <sys/stat.h>
#include <sys/syscall.h>

#include "handlers/capio_read.hpp"
#include "utils/cache.hpp"
#include "utils/client_requests.hpp"
#include "utils/common.hpp"
#include "utils/kernel.hpp"
#include "utils/process_state.hpp"
#include "utils/thread_context.hpp"

void CapioProcess::closeAllFs() {
    START_LOG(ThreadContext::currentTid(), "call()");
    for (const int fd : fd_table->fds()) {
        client_requests->close(fd, process_state->flushFd(fd));
    }
}

bool CapioProcess::isLastThreadFs() {
    struct stat tasks{};
    // a directory has a link for each subdirectory, plus two
    return Kernel::fstatAt(AT_FDCWD, "/proc/self/task", &tasks, 0) == 0 && tasks.st_nlink <= 3;
}

void CapioProcess::exitThread(const bool whole_process) {
    if (thread_context == nullptr || cache == nullptr || client_requests == nullptr) {
        return;
    }
    START_LOG(ThreadContext::currentTid(), "call(whole_process=%s)",
              whole_process ? "true" : "false");

    LOG("Thread %d is a CAPIO thread: clean up", ThreadContext::currentTid());
    MEMORY_MODE({
        cache->flushReads();
        cache->flushWrites();
    })
    FS_MODE({
        // The end of a thread closes nothing: only the last one is the exit of the process
        if (whole_process || isLastThreadFs()) {
            closeAllFs();
        }
    })
    client_requests->exitGroup();
    if (!whole_process) {
        ThreadContext::destroy();
    }
}

CPResult_t CapioProcess::fork() {
#ifdef SYS_fork
    auto pid = static_cast<pid_t>(Kernel::fork());
    if (pid == 0) {
        ThreadContext::resetTid(); // the child has the id of its parent until here
    }
    START_LOG(ThreadContext::currentTid(), "call(pid=%ld)", pid);

    if (pid == 0) { // child
        // It is inside the fork of libc: see ThreadContext. No clone hook announces it
        ThreadContext::deferSetup(false);
    }

    return pid;
#else
    return CAPIO_TO_KERNEL;
#endif
}

CPResult_t CapioProcess::clone(const unsigned long flags) {
    ThreadContext::noteClone(flags); // no log, no allocation: see ThreadContext::noteClone
    return CAPIO_TO_KERNEL;
}

bool CapioProcess::isThread(const long syscall_number, const long arg0) {
#ifdef SYS_clone3
    if (syscall_number == SYS_clone3) {
        const auto *args = reinterpret_cast<const struct clone_args *>(arg0);
        return args != nullptr && (args->flags & CLONE_THREAD) != 0;
    }
#endif
    return syscall_number == SYS_clone && (static_cast<unsigned long>(arg0) & CLONE_THREAD) != 0;
}

bool CapioProcess::createsProcess(const long syscall_number, const long arg0) {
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

CPResult_t CapioProcess::execve() {
    START_LOG(ThreadContext::currentTid(), "call()");

    // Nothing is closed before the exec works. The snapshot tells the program after it which
    // descriptors the kernel closed (close-on-exec), and that program tells the server.
    for (const int fd : fd_table->fds()) {
        const long fd_flags = Kernel::fcntl(fd, F_GETFD);
        if (fd_flags < 0) { // closed by a call CAPIO does not handle yet
            fd_table->remove(fd);
        } else {
            fd_table->setCloexec(fd, (fd_flags & FD_CLOEXEC) != 0);
        }
    }
    // The caches do not survive the exec: the server needs the data written, and the offsets read
    MEMORY_MODE({
        cache->flushWrites();
        cache->flushReads();
    })
    // Named after the process: after the exec, its only thread has the process id, whichever
    // thread called it
    fd_table->createSnapshot(Kernel::getpid());

    return CAPIO_TO_KERNEL;
}

CPResult_t CapioProcess::exit() {
    exitThread(false);
    return CAPIO_TO_KERNEL;
}

CPResult_t CapioProcess::exitGroup() {
    exitThread(true);
    return CAPIO_TO_KERNEL;
}

CPResult_t CapioProcess::umask(const mode_t mask) {
    const long previous = Kernel::umask(mask);
    process_state->setUmask(mask);
    return previous;
}

CPResult_t CapioProcess::ioctl([[maybe_unused]] const int fd,
                               [[maybe_unused]] const unsigned long request,
                               [[maybe_unused]] const long arg) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%d, request=%lu)", fd, request);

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
            CapioRead::waitForDataFs(source, 0, CAPIO_UNTIL_COMMIT_FS);
        }
        return CAPIO_TO_KERNEL;
    })

    MEMORY_MODE({
        // TODO: support ioctl on CAPIO files properly (e.g. FIONREAD, FICLONE) instead of ENOTTY
        if (fd_table->isFile(fd)) {
            return -ENOTTY;
        }
        return CAPIO_TO_KERNEL;
    })
}

CPResult_t CapioProcess::syncFileRange([[maybe_unused]] const int fd) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%d)", fd);

    MEMORY_MODE({
        if (fd_table->isFile(fd)) {
            throw CapioUnimplementedException("sync_file_range");
        }
    })
    return CAPIO_TO_KERNEL;
}

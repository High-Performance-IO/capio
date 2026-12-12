#ifndef CAPIO_POSIX_UTILS_CLONE_HPP
#define CAPIO_POSIX_UTILS_CLONE_HPP

#include "calf/SyscallLogger.h"
#include "common/syscall.hpp"
#include "data.hpp"
#include "requests.hpp"
#include "utils/tid.hpp"

/**
 * Initialize the required data structures for the new child thread, and then proceed to execute a
 * handshake request, using the DEFAULT CAPIO APP NAME is no app name is provided.
 * The wait parameter is used to await for an explicit reply from the server that this client
 * has been successfully initialized on the server side, whenever the initialize_new_thread routine
 * is called after a SYS_clone is issued.
 */
inline void initialize_new_thread(const bool wait = false) {
    SET_CALF_SYSCALL_HANDLER(syscall_no_intercept);

    // Its system calls (the shared memory and the semaphores of the queues) are on no CAPIO file,
    // and must not reach CAPIO's handlers: in the child of a fork, this runs before the fork
    // handlers, while the descriptor table is still locked (FileDescriptorTable::protectAcrossFork)
    const bool flag_was_set   = syscall_no_intercept_flag;
    syscall_no_intercept_flag = true;

    capio_reset_tid(); // a new thread, or the child of a fork
    const long pid = syscall_no_intercept(SYS_getpid);

    const auto capio_app_name = get_capio_app_name();

    START_LOG(capio_tid(), "call(tid=%d, pid=%d, app_name=%s)", capio_tid(), pid, capio_app_name);

    initialize_data_queues(capio_tid());
    init_client(capio_tid());

    handshake_named_request(capio_tid(), pid, capio_app_name, wait);
    LOG("Starting child thread %d", capio_tid());
    syscall_no_intercept_flag = flag_was_set;
}

/**
 * FS variant: tell the server the descriptors that a child got with fork, as the server knows them
 * by process and they are new to it. They do not make the child a producer, as it did not create
 * them.
 *
 * Run by fork in the child, as a handler of pthread_atfork registered after the one of the table
 * (FileDescriptorTable::protectAcrossFork), and not in hook_clone_child: that hook runs before the
 * handlers, when the table is still locked by the fork.
 */
inline void announce_inherited_descriptors_fs() {
    START_LOG(capio_tid(), "call()");
    for (const int fd : fd_table->fds()) {
        if (fd_table->object(fd) != nullptr) {
            continue; // not a file: no path for the server
        }
        create_request_fs(fd_table->path(fd), fd, CAPIO_FS_NOT_PRODUCED, capio_tid());
    }
}

inline void hook_clone_parent(long child_tid) {
    // syscall_intercept invokes this hook even when the clone fails (e.g. clone3 returning
    // -ENOSYS under seccomp filters, after which glibc falls back to clone): do not register
    // a nonexistent child with the server.
    if (child_tid <= 0) {
        return;
    }
    // A child process starts with no read cache and goes on from the offsets the server gives it,
    // which must be the ones it sees
    MEMORY_MODE({ read_cache->flush(); })
    clone_request(capio_tid(), child_tid);
}

/**
 * Called in the child after a successful clone/clone3. When the child is a new thread, wait for
 * the server to acknowledge the handshake. When it is a new process (fork semantics, i.e. no
 * CLONE_THREAD, as issued by fork() on architectures without SYS_fork such as aarch64), behave
 * like fork_handler and do not wait: the child may be the one that is about to exec the CAPIO
 * server, so waiting for a reply would deadlock.
 */
inline void hook_clone_child() {
    initialize_new_thread(syscall_no_intercept(SYS_getpid) != capio_reset_tid());
}

#endif // CAPIO_POSIX_UTILS_CLONE_HPP

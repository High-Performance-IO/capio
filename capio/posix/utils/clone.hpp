#ifndef CAPIO_POSIX_UTILS_CLONE_HPP
#define CAPIO_POSIX_UTILS_CLONE_HPP

#include "calf/SyscallLogger.h"
#include "utils/client_requests.hpp"
#include "utils/filesystem.hpp"
#include "utils/thread_context.hpp"

/**
 * FS variant: tell the server the descriptors that a child got with fork, as the server knows them
 * by process and they are new to it. They do not make the child a producer, as it did not create
 * them.
 *
 * Run by fork in the child, as a handler of pthread_atfork registered after the one of the table
 * (FileDescriptorTable::protectAcrossFork), and not in ThreadContext::cloneChild: that hook runs
 * before the handlers, when the table is still locked by the fork.
 */
inline void announce_inherited_descriptors_fs() {
    START_LOG(ThreadContext::currentTid(), "call()");
    for (const int fd : fd_table->fds()) {
        client_requests->createFs(fd_table->path(fd), fd, CAPIO_FS_NOT_PRODUCED);
    }
}

#endif // CAPIO_POSIX_UTILS_CLONE_HPP

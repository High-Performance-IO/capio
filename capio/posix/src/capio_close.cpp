/**
 * @file capio_close.cpp
 * @brief Implementation of CapioClose for close and close_range system calls.
 */

#include "handlers/capio_close.hpp"

#include <unordered_map>
#include <vector>

#include "common/constants.hpp"
#include "utils/cache.hpp"
#include "utils/client_requests.hpp"
#include "utils/common.hpp"
#include "utils/process_state.hpp"
#include "utils/thread_context.hpp"

CPResult_t CapioClose::close(const int fd) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%ld)", fd);

    if (!fd_table->contains(fd)) {
        return CAPIO_TO_KERNEL;
    }
    MEMORY_MODE({
        cache->flushWrites();
        cache->flushReads(fd); // the number may be reused for another file
    })
    // The kernel closes first, then the server is told. FS variant: on NFS, close(2) is when the
    // data reaches the file server and when a full disk is reported, so the file must not be
    // committed before. The server does not count a close that failed. EINTR: Linux has closed it
    // anyway.
    return fd_table->close(fd, [fd](const long res) {
        client_requests->close(fd, res < 0 && res != -EINTR ? -res : 0);
    });
}

CPResult_t CapioClose::closeRange(const unsigned first, const unsigned last, const unsigned flags) {
    START_LOG(ThreadContext::currentTid(), "call(first=%u, last=%u, flags=%u)", first, last, flags);

    std::vector<int> affected;
    for (const int fd : fd_table->fds()) {
        if (static_cast<unsigned>(fd) >= first && static_cast<unsigned>(fd) <= last) {
            affected.push_back(fd);
        }
    }
    if (affected.empty()) { // e.g. before an exec, on descriptors of the program: not CAPIO files
        return CAPIO_TO_KERNEL;
    }
    // The kernel drops the errors of these closes: the FS variant flushes first to get them, the
    // memory variant sends the caches to the server, as close does
    const bool only_cloexec = (flags & CLOSE_RANGE_CLOEXEC) != 0;
    std::unordered_map<int, long> errors;
    if (!only_cloexec) {
        MEMORY_MODE({
            cache->flushWrites();
            cache->flushReads();
        })
        FS_MODE({
            for (const int fd : affected) {
                errors.emplace(fd, process_state->flushFd(fd));
            }
        })
    }
    return fd_table->closeRange(first, last, flags, [&errors](const int fd) {
        const auto error = errors.find(fd);
        client_requests->close(fd, error == errors.end() ? 0 : error->second);
    });
}

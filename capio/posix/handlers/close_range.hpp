#ifndef CAPIO_POSIX_HANDLERS_CLOSE_RANGE_HPP
#define CAPIO_POSIX_HANDLERS_CLOSE_RANGE_HPP

#if defined(SYS_close_range)

#include <unordered_map>
#include <vector>

#include <linux/close_range.h>

#include "utils/common.hpp"
#include "utils/requests.hpp"
#include "utils/tid.hpp"

CPResult_t close_range_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    const auto first                  = static_cast<unsigned>(arg0);
    const auto last                   = static_cast<unsigned>(arg1);
    [[maybe_unused]] const auto flags = static_cast<unsigned>(arg2); // FS variant, and the log
    START_LOG(capio_tid(), "call(first=%u, last=%u, flags=%u)", first, last, flags);

    std::vector<int> affected;
    for (const int fd : fd_table->fds()) {
        if (static_cast<unsigned>(fd) >= first && static_cast<unsigned>(fd) <= last) {
            affected.push_back(fd);
        }
    }
    if (affected.empty() && !fd_table->hasObjectBetween(first, last)) {
        return CAPIO_TO_KERNEL; // e.g. before an exec, on descriptors of the program: not CAPIO's
    }
    MEMORY_MODE({
        if (!affected.empty()) {
            throw CapioUnimplementedException("close_range");
        }
        return fd_table->closeRange(first, last, flags); // only rings: they close with the range
    })
    FS_MODE({
        // The kernel drops the errors of these closes: flushed first to get them
        const bool only_cloexec = (flags & CLOSE_RANGE_CLOEXEC) != 0;
        std::unordered_map<int, long> errors;
        if (!only_cloexec) {
            for (const int fd : affected) {
                errors.emplace(fd, flush_capio_fd(fd));
            }
        }
        return fd_table->closeRange(first, last, flags, [&errors](const int fd) {
            const auto error = errors.find(fd);
            close_request(fd, capio_tid(), error == errors.end() ? 0 : error->second);
        });
    })
}

#endif // SYS_close_range
#endif // CAPIO_POSIX_HANDLERS_CLOSE_RANGE_HPP

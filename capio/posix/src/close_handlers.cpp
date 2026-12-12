#include "handlers/close_handlers.hpp"

#include <unordered_map>
#include <vector>

#include <linux/close_range.h>

#include "utils/cache.hpp"
#include "utils/common.hpp"
#include "utils/filesystem.hpp"
#include "utils/requests.hpp"
#include "utils/tid.hpp"

CPResult_t CloseHandlers::capio_close(const int fd) {
    START_LOG(capio_tid(), "call(fd=%ld)", fd);

    if (!fd_table->contains(fd)) {
        return CAPIO_TO_KERNEL;
    }
    MEMORY_MODE({
        write_cache->flush();
        read_cache->flush(fd); // the number may be reused for another file
    })
    // The kernel closes first, then the server is told. FS variant: on NFS, close(2) is when the
    // data reaches the file server and when a full disk is reported, so the file must not be
    // committed before. The server does not count a close that failed. EINTR: Linux has closed it
    // anyway.
    return fd_table->close(fd, [fd](const long res) {
        close_request(fd, capio_tid(), res < 0 && res != -EINTR ? -res : 0);
    });
}

CPResult_t CloseHandlers::capio_close_range(const unsigned first, const unsigned last,
                                            const unsigned flags) {
    START_LOG(capio_tid(), "call(first=%u, last=%u, flags=%u)", first, last, flags);

    std::vector<int> affected;
    for (const int fd : fd_table->fds()) {
        if (static_cast<unsigned>(fd) >= first && static_cast<unsigned>(fd) <= last) {
            affected.push_back(fd);
        }
    }
    if (affected.empty()) { // e.g. before an exec, on descriptors of the program: not CAPIO files
        return CAPIO_TO_KERNEL;
    }
    MEMORY_MODE({ throw CapioUnimplementedException("close_range"); })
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

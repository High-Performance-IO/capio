/**
 * @file capio_seek.cpp
 * @brief Implementation of CapioSeek for the lseek system call.
 */

#include "handlers/capio_seek.hpp"

#include <fcntl.h>
#include <unistd.h>

#include "common/constants.hpp"

#include "handlers/capio_read.hpp"
#include "utils/cache.hpp"
#include "utils/client_requests.hpp"
#include "utils/common.hpp"
#include "utils/kernel.hpp"
#include "utils/process_state.hpp"
#include "utils/thread_context.hpp"

// clang-format off: each variant keeps one of the two lines
CPResult_t CapioSeek::lseek(int fd, off64_t offset, int whence) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%d, offset=%ld, whence=%d)", fd, offset, whence);

    if (!fd_table->isFile(fd)) {
        return CAPIO_TO_KERNEL;
    }

    MEMORY_MODE({ return lseekMemory(fd, offset, whence); })
    FS_MODE({ return lseekFs(fd, offset, whence); })
}
// clang-format on

off64_t CapioSeek::seekTarget(const off64_t base, const off64_t offset) {
    off64_t target;
    return __builtin_add_overflow(base, offset, &target) ? -1 : target;
}

CPResult_t CapioSeek::lseekMemory(int fd, off64_t offset, int whence) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%d, offset=%ld, whence=%d)", fd, offset,
              whence);

    cache->flushReads(fd); // the other files' lines stay
    cache->flushWrites();
    off64_t file_offset = fd_table->offset(fd);
    if (whence == SEEK_SET) {
        LOG("whence %d is SEEK_SET", whence);
        if (offset >= 0) {
            cache->setOffset(fd, offset);
            LOG("the new offset of file %d is %ld", fd, offset);
            return offset;
        } else {
            return -EINVAL;
        }
    } else if (whence == SEEK_CUR) {
        LOG("whence %d is SEEK_CUR", whence);
        off64_t new_offset = seekTarget(file_offset, offset);
        if (new_offset >= 0) {
            cache->setOffset(fd, new_offset);
            LOG("the new offset of file %d is %ld", fd, new_offset);
            return new_offset;
        } else {
            return -EINVAL;
        }
    } else if (whence == SEEK_END) {
        LOG("whence %d is SEEK_END", whence);
        const off64_t end = client_requests->seekEnd(fd);
        if (end == CAPIO_REPLY_SERVER_LOST) {
            return -EIO;
        }
        off64_t new_offset = seekTarget(end, offset);
        if (new_offset < 0) {
            return -EINVAL;
        }
        cache->setOffset(fd, new_offset);
        LOG("the new offset of file %d is %ld", fd, new_offset);
        return new_offset;
    } else if (whence == SEEK_DATA) {
        LOG("whence %d is SEEK_DATA", whence);
        const off64_t new_offset = client_requests->seekData(fd, offset);
        if (new_offset < 0) { // no data at or after offset
            return -ENXIO;
        }
        fd_table->setOffset(fd, new_offset);
        LOG("the new offset of file %d is %ld", fd, new_offset);
        return new_offset;
    } else if (whence == SEEK_HOLE) {
        LOG("whence %d is SEEK_HOLE", whence);
        const off64_t new_offset = client_requests->seekHole(fd, offset);
        if (new_offset < 0) { // at or past the end of the file
            return -ENXIO;
        }
        fd_table->setOffset(fd, new_offset);
        LOG("the new offset of file %d is %ld", fd, new_offset);
        return new_offset;
    } else {
        LOG("whence %d is invalid", whence);
        return -EINVAL;
    }
}

CPResult_t CapioSeek::lseekFs(int fd, off64_t offset, int whence) {
    // A directory that the server lists (see getdents) is sent the offset: a seek, as
    // rewinddir and seekdir make, only moves it. telldir reads it back.
    if ((fd_table->flags(fd) & O_DIRECTORY) != 0 && !cache->isListedByKernel(fd)) {
        const off64_t new_offset = whence == SEEK_SET   ? offset
                                   : whence == SEEK_CUR ? seekTarget(fd_table->offset(fd), offset)
                                                        : -1;
        if (new_offset < 0) {
            return -EINVAL;
        }
        fd_table->setOffset(fd, new_offset);
        return new_offset;
    }
    // The end of a file and its data are known only once the producer wrote them, so a reader
    // waits for them first. The other whence values only move the offset of a real descriptor.
    const bool looks_for_data = whence == SEEK_DATA || whence == SEEK_HOLE;
    if (whence == SEEK_END) {
        CapioRead::waitForDataFs(fd, 0, CAPIO_UNTIL_COMMIT_FS);
    } else if (looks_for_data && offset >= 0) {
        CapioRead::waitForDataFs(fd, offset, 1);
    }
    if (!looks_for_data) {
        return CAPIO_TO_KERNEL;
    }
    long res = Kernel::lseek(fd, offset, whence);
    if (res == -ENXIO) {
        // Only a hole so far. Whether data follows is known at the commit.
        CapioRead::waitForDataFs(fd, 0, CAPIO_UNTIL_COMMIT_FS);
        res = Kernel::lseek(fd, offset, whence);
    }
    return res;
}

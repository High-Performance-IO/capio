#include "handlers/seek_handlers.hpp"

#include "utils/cache.hpp"
#include "utils/common.hpp"
#include "utils/data.hpp"
#include "utils/filesystem.hpp"
#include "utils/requests.hpp"
#include "utils/tid.hpp"
#include "utils/umask.hpp"

#include "handlers/read_handlers.hpp"

#if defined(SYS_lseek)
off64_t SeekHandlers::capio_seek_target(const off64_t base, const off64_t offset) {
    off64_t target;
    return __builtin_add_overflow(base, offset, &target) ? -1 : target;
}
#endif

#if defined(SYS_lseek)
CPResult_t SeekHandlers::capio_lseek(int fd, off64_t offset, int whence, long tid) {
    START_LOG(tid, "call(fd=%d, offset=%ld, whence=%d)", fd, offset, whence);

    if (!fd_table->contains(fd)) {
        return CAPIO_TO_KERNEL;
    }

    MEMORY_MODE({
        read_cache->flush(fd); // the other files' lines stay
        write_cache->flush();
        off64_t file_offset = fd_table->offset(fd);
        if (whence == SEEK_SET) {
            LOG("whence %d is SEEK_SET", whence);
            if (offset >= 0) {
                capio_set_fd_offset(fd, offset, tid);
                LOG("the new offset of file %d is %ld", fd, offset);
                return offset;
            } else {
                return -EINVAL;
            }
        } else if (whence == SEEK_CUR) {
            LOG("whence %d is SEEK_CUR", whence);
            off64_t new_offset = SeekHandlers::capio_seek_target(file_offset, offset);
            if (new_offset >= 0) {
                capio_set_fd_offset(fd, new_offset, tid);
                LOG("the new offset of file %d is %ld", fd, new_offset);
                return new_offset;
            } else {
                return -EINVAL;
            }
        } else if (whence == SEEK_END) {
            LOG("whence %d is SEEK_END", whence);
            off64_t new_offset = SeekHandlers::capio_seek_target(seek_end_request(fd, tid), offset);
            if (new_offset < 0) {
                return -EINVAL;
            }
            capio_set_fd_offset(fd, new_offset, tid);
            LOG("the new offset of file %d is %ld", fd, new_offset);
            return new_offset;
        } else if (whence == SEEK_DATA) {
            LOG("whence %d is SEEK_DATA", whence);
            const off64_t new_offset = seek_data_request(fd, offset, tid);
            if (new_offset < 0) { // no data at or after offset
                return -ENXIO;
            }
            fd_table->setOffset(fd, new_offset);
            LOG("the new offset of file %d is %ld", fd, new_offset);
            return new_offset;
        } else if (whence == SEEK_HOLE) {
            LOG("whence %d is SEEK_HOLE", whence);
            const off64_t new_offset = seek_hole_request(fd, offset, tid);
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
    })
    FS_MODE({
        // A directory that the server lists (see getdents) is sent the offset: a seek, as
        // rewinddir and seekdir make, only moves it. telldir reads it back.
        if ((fd_table->flags(fd) & O_DIRECTORY) != 0 && !read_request_cache->isListedByKernel(fd)) {
            const off64_t new_offset =
                whence == SEEK_SET   ? offset
                : whence == SEEK_CUR ? SeekHandlers::capio_seek_target(fd_table->offset(fd), offset)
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
            ReadHandlers::capio_wait_for_data_fs(fd, 0, CAPIO_UNTIL_COMMIT_FS, tid);
        } else if (looks_for_data && offset >= 0) {
            ReadHandlers::capio_wait_for_data_fs(fd, offset, 1, tid);
        }
        if (!looks_for_data) {
            return CAPIO_TO_KERNEL;
        }
        long res = syscall_no_intercept(SYS_lseek, fd, offset, whence);
        if (res == -ENXIO) {
            // Only a hole so far. Whether data follows is known at the commit.
            ReadHandlers::capio_wait_for_data_fs(fd, 0, CAPIO_UNTIL_COMMIT_FS, tid);
            res = syscall_no_intercept(SYS_lseek, fd, offset, whence);
        }
        return res;
    })
}
#endif

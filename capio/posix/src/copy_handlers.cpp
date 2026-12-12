#include "handlers/copy_handlers.hpp"

#include "utils/cache.hpp"
#include "utils/common.hpp"
#include "utils/data.hpp"
#include "utils/filesystem.hpp"
#include "utils/requests.hpp"
#include "utils/tid.hpp"
#include "utils/umask.hpp"

#include "common/env.hpp"
#include "handlers/read_handlers.hpp"
#include "utils/types.hpp"
#include <sys/mman.h>
#include <sys/stat.h>

#if defined(SYS_copy_file_range)
CPCopyFileRangeEnd_t CopyHandlers::capio_copy_file_range_end(const int fd, loff_t *offset,
                                                             const long tid) {
    START_LOG(tid, "call(fd=%d, offset=0x%08x)", fd, offset);

    CPCopyFileRangeEnd_t end;
    end.fd       = fd;
    end.offset   = offset;
    end.is_capio = fd_table->contains(fd);

    if (end.is_capio) {
        // the file size must count the data still in the write cache
        write_cache->flush();
        const auto file = fstat_request(fd, tid);
        end.is_open     = true;
        end.flags       = fd_table->flags(fd);
        end.is_dir      = S_ISDIR(file.st_mode);
        end.is_regular  = !end.is_dir;
        end.size        = file.st_size < 0 ? 0 : file.st_size;

        // the CAPIO caches hold offsets the server does not know yet: this is the offset the
        // application sees
        end.saved_fd_offset = fd_table->offset(fd);
        end.position        = offset != nullptr ? *offset : end.saved_fd_offset;
        LOG("fd %d is a capio fd: flags=%d, is_dir=%s, size=%ld, position=%ld", fd, end.flags,
            end.is_dir ? "true" : "false", end.size, end.position);
        return end;
    }

    const long flags = syscall_no_intercept(SYS_fcntl, fd, F_GETFL);
    struct stat statbuf{};
    if (flags < 0 || syscall_no_intercept(SYS_fstat, fd, &statbuf) < 0) {
        LOG("fd %d is not an open descriptor", fd);
        return end;
    }
    end.is_open    = true;
    end.flags      = static_cast<int>(flags);
    end.is_dir     = S_ISDIR(statbuf.st_mode);
    end.is_regular = S_ISREG(statbuf.st_mode);
    end.size       = statbuf.st_size;
    end.position   = offset != nullptr ? *offset : syscall_no_intercept(SYS_lseek, fd, 0, SEEK_CUR);
    LOG("fd %d is a posix fd: flags=%d, is_dir=%s, size=%ld, position=%ld", fd, end.flags,
        end.is_dir ? "true" : "false", end.size, end.position);
    return end;
}
#endif

#if defined(SYS_copy_file_range)
void CopyHandlers::capio_copy_file_range_seek(const CPCopyFileRangeEnd_t &end, const long tid) {
    if (fd_table->offset(end.fd) != end.position) {
        capio_set_fd_offset(end.fd, end.position, tid);
    }
}
#endif

#if defined(SYS_copy_file_range)
off64_t CopyHandlers::capio_copy_file_range_read(CPCopyFileRangeEnd_t &end, char *buffer,
                                                 const off64_t count, const long tid) {
    START_LOG(tid, "call(fd=%d, count=%ld)", end.fd, count);

    if (end.is_capio) {
        CopyHandlers::capio_copy_file_range_seek(end, tid);
        const off64_t bytes_read = capio_cached_read(end.fd, buffer, count);
        end.position += bytes_read;
        return bytes_read;
    }
    if (end.offset != nullptr) {
        const long bytes_read =
            syscall_no_intercept(SYS_pread64, end.fd, buffer, count, end.position);
        if (bytes_read > 0) {
            end.position += bytes_read;
        }
        return bytes_read;
    }
    return syscall_no_intercept(SYS_read, end.fd, buffer, count);
}
#endif

#if defined(SYS_copy_file_range)
off64_t CopyHandlers::capio_copy_file_range_write(CPCopyFileRangeEnd_t &end, const char *buffer,
                                                  const off64_t count, const long tid) {
    START_LOG(tid, "call(fd=%d, count=%ld)", end.fd, count);

    if (end.is_capio) {
        CopyHandlers::capio_copy_file_range_seek(end, tid);
        capio_cached_write(end.fd, buffer, count);
        end.position += count;
        return count;
    }
    if (end.offset != nullptr) {
        const long bytes_written =
            syscall_no_intercept(SYS_pwrite64, end.fd, buffer, count, end.position);
        if (bytes_written > 0) {
            end.position += bytes_written;
        }
        return bytes_written;
    }
    return syscall_no_intercept(SYS_write, end.fd, buffer, count);
}
#endif

#if defined(SYS_copy_file_range)
off64_t CopyHandlers::capio_copy_file_range_write_all(CPCopyFileRangeEnd_t &end, const char *buffer,
                                                      const off64_t count, off64_t &error,
                                                      const long tid) {
    START_LOG(tid, "call(fd=%d, count=%ld)", end.fd, count);

    off64_t bytes_written = 0;
    while (bytes_written < count) {
        const off64_t res = CopyHandlers::capio_copy_file_range_write(end, buffer + bytes_written,
                                                                      count - bytes_written, tid);
        if (res <= 0) {
            LOG("write returned %ld after %ld bytes", res, bytes_written);
            // a write of 0 bytes makes no progress: it is reported as an I/O error
            error = res == 0 ? -EIO : res;
            break;
        }
        bytes_written += res;
    }
    return bytes_written;
}
#endif

#if defined(SYS_copy_file_range)
void CopyHandlers::capio_copy_file_range_unread(CPCopyFileRangeEnd_t &end, const off64_t count) {
    if (end.is_capio || end.offset != nullptr) {
        end.position -= count;
    } else {
        syscall_no_intercept(SYS_lseek, end.fd, -count, SEEK_CUR);
    }
}
#endif

#if defined(SYS_copy_file_range)
void CopyHandlers::capio_copy_file_range_finish(CPCopyFileRangeEnd_t &end, const off64_t copied,
                                                const long tid) {
    if (end.offset != nullptr) {
        *end.offset += copied;
        if (end.is_capio) {
            end.position = end.saved_fd_offset;
            CopyHandlers::capio_copy_file_range_seek(end, tid);
        }
    } else if (end.is_capio) {
        CopyHandlers::capio_copy_file_range_seek(end, tid);
    }
}
#endif

#if defined(SYS_copy_file_range)
off64_t CopyHandlers::capio_copy_file_range_on_server(CPCopyFileRangeEnd_t &in,
                                                      CPCopyFileRangeEnd_t &out,
                                                      const off64_t count, const long tid) {
    START_LOG(tid, "call(fd_in=%d, fd_out=%d, count=%ld)", in.fd, out.fd, count);

    // the server copies the data it holds: the data this thread wrote must reach it first, and the
    // read cache must not keep data of the output that the copy changes
    write_cache->flush();
    read_cache->flush();

    off64_t copied = 0;
    while (copied < count) {
        const off64_t bytes_copied =
            copy_file_range_request(in.fd, out.fd, in.position, out.position, count - copied, tid);
        if (bytes_copied == 0) {
            LOG("end of fd_in reached");
            break;
        }
        copied += bytes_copied;
        in.position += bytes_copied;
        out.position += bytes_copied;
    }
    return copied;
}
#endif

#if defined(SYS_copy_file_range)
off64_t CopyHandlers::capio_copy_file_range_through_buffer(CPCopyFileRangeEnd_t &in,
                                                           CPCopyFileRangeEnd_t &out,
                                                           const off64_t count, off64_t &error,
                                                           const long tid) {
    START_LOG(tid, "call(fd_in=%d, fd_out=%d, count=%ld)", in.fd, out.fd, count);

    // TODO: read and write CAPIO data in place in the shared memory caches, to avoid the copy into
    //  and out of this buffer
    const off64_t chunk_size = std::min<off64_t>(count, get_cache_line_size());

    // the buffer is not allocated with new or malloc: for a buffer this large, malloc issues mmap
    // and munmap itself, and those system calls would be intercepted again by CAPIO
    const long mapping = syscall_no_intercept(SYS_mmap, nullptr, chunk_size, PROT_READ | PROT_WRITE,
                                              MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (syscall_error_code(mapping) != 0) {
        LOG("cannot map a buffer of %ld bytes", chunk_size);
        error = -ENOMEM;
        return 0;
    }
    auto *buffer   = reinterpret_cast<char *>(mapping);
    off64_t copied = 0;
    while (copied < count) {
        const off64_t bytes_read = CopyHandlers::capio_copy_file_range_read(
            in, buffer, std::min(count - copied, chunk_size), tid);
        if (bytes_read == 0) {
            LOG("end of fd_in reached");
            break;
        }
        if (bytes_read < 0) {
            LOG("read from fd_in failed with %ld", bytes_read);
            error = bytes_read;
            break;
        }

        const off64_t bytes_written =
            CopyHandlers::capio_copy_file_range_write_all(out, buffer, bytes_read, error, tid);
        copied += bytes_written;
        if (bytes_written < bytes_read) {
            // the bytes read but not written are not copied: the input goes back to the first one
            CopyHandlers::capio_copy_file_range_unread(in, bytes_read - bytes_written);
            break;
        }
    }
    syscall_no_intercept(SYS_munmap, buffer, chunk_size);
    return copied;
}
#endif

#if defined(SYS_copy_file_range)
CPResult_t CopyHandlers::capio_copy_file_range(const int fd_in, loff_t *off_in, const int fd_out,
                                               loff_t *off_out, const size_t len,
                                               const unsigned int flags, const long tid) {
    START_LOG(tid, "call(fd_in=%d, off_in=0x%08x, fd_out=%d, off_out=0x%08x, len=%ld, flags=%u)",
              fd_in, off_in, fd_out, off_out, len, flags);

    FS_MODE({
        // The kernel copies, once there is data. It may copy less, but 0 only at the commit.
        if (len != 0) {
            ReadHandlers::capio_wait_for_data_fs(fd_in, off_in != nullptr ? *off_in : -1, 1, tid);
        }
        return CAPIO_TO_KERNEL;
    })

    if (!fd_table->contains(fd_in) && !fd_table->contains(fd_out)) {
        LOG("neither fd_in nor fd_out is a capio fd. skipping");
        return CAPIO_TO_KERNEL;
    }

    if (flags != 0) {
        LOG("flags must be 0");
        return -EINVAL;
    }

    CPCopyFileRangeEnd_t in = CopyHandlers::capio_copy_file_range_end(fd_in, off_in, tid);
    if (!in.is_open) {
        return -EBADF;
    }

    CPCopyFileRangeEnd_t out = CopyHandlers::capio_copy_file_range_end(fd_out, off_out, tid);
    if (!out.is_open) {
        return -EBADF;
    }

    if (in.is_dir || out.is_dir) {
        LOG("fd_in or fd_out is a directory");
        return -EISDIR;
    }

    if (!in.is_regular || !out.is_regular) {
        LOG("fd_in or fd_out is not a regular file");
        return -EINVAL;
    }

    if (!in.isReadable()) {
        LOG("fd_in is not open for reading");
        return -EBADF;
    }

    if (!out.isWritable() || (out.flags & O_APPEND) != 0) {
        LOG("fd_out is not open for writing, or is open in append mode");
        return -EBADF;
    }

    // fail with EOVERFLOW if a range [position, position + len) wraps past the largest 64-bit
    // offset just like in the kernel.
    const auto in_start = static_cast<uint64_t>(in.position);
    if (const auto out_start = static_cast<uint64_t>(out.position);
        in_start + len < in_start || out_start + len < out_start) {
        LOG("the range of fd_in at %ld or of fd_out at %ld overflows", in.position, out.position);
        return -EOVERFLOW;
    }

    // the kernel checks for negative offsets after the overlap below, but both fail with EINVAL:
    // the cheaper check goes first
    if (in.position < 0 || out.position < 0) {
        LOG("the offset of fd_in (%ld) or of fd_out (%ld) is negative", in.position, out.position);
        return -EINVAL;
    }

    // an empty copy still fails on everything checked above, as in the kernel, but the overlap
    // check below cannot fail with empty ranges
    if (len == 0) {
        LOG("nothing to copy");
        return 0;
    }

    // copying a range of a file onto itself is refused, as in the kernel. Only the data that exists
    // when the copy starts counts: the size is not used to shorten the copy, because a CAPIO file
    // may still be growing, and reading it waits for its data.
    // Only two CAPIO descriptors can name the same file: a path is handled either by CAPIO or by
    // the kernel. Both checks are also needed because fd_table->path() throws on a kernel fd.
    if (in.is_capio && out.is_capio && fd_table->path(in.fd) == fd_table->path(out.fd)) {

        const auto overlap_count = static_cast<off64_t>(
            in.position >= in.size ? 0 : std::min<uint64_t>(len, in.size - in.position));

        if (out.position + overlap_count > in.position &&
            out.position < in.position + overlap_count) {
            LOG("source and destination ranges of the same file overlap");
            return -EINVAL;
        }
    }

    // as in the kernel, a single call copies at most capio_max_rw_count() bytes
    const auto count = static_cast<off64_t>(std::min<size_t>(len, capio_max_rw_count()));

    off64_t error = 0;
    const off64_t copied =
        in.is_capio && out.is_capio
            ? CopyHandlers::capio_copy_file_range_on_server(in, out, count, tid)
            : CopyHandlers::capio_copy_file_range_through_buffer(in, out, count, error, tid);
    LOG("copied %ld bytes", copied);

    // when the two ends share the descriptor offset, the end without an offset passed by the caller
    // moves it, so it is finished last
    if (in.offset == nullptr) {
        CopyHandlers::capio_copy_file_range_finish(out, copied, tid);
        CopyHandlers::capio_copy_file_range_finish(in, copied, tid);
    } else {
        CopyHandlers::capio_copy_file_range_finish(in, copied, tid);
        CopyHandlers::capio_copy_file_range_finish(out, copied, tid);
    }

    // as in the kernel, an error is reported only when no byte was copied
    if (copied == 0 && error < 0) {
        return error;
    }
    return copied;
}
#endif

#if defined(SYS_splice) || defined(SYS_sendfile)
CPResult_t CopyHandlers::capio_in_kernel_copy(int fd_in, const loff_t *off_in, size_t count,
                                              int fd_out) {
    START_LOG(capio_tid(), "call(fd_in=%d, fd_out=%d)", fd_in, fd_out);

    FS_MODE({
        // It may copy less, but 0 only at the commit
        if (count != 0) {
            ReadHandlers::capio_wait_for_data_fs(fd_in, off_in != nullptr ? *off_in : -1, 1,
                                                 capio_tid());
        }
        return CAPIO_TO_KERNEL;
    })

    MEMORY_MODE({
        if (fd_table->contains(fd_in) || fd_table->contains(fd_out)) {
            return -EINVAL;
        }
        return CAPIO_TO_KERNEL;
    })
}
#endif

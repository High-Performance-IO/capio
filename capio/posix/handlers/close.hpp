#ifndef CAPIO_POSIX_HANDLERS_CLOSE_HPP
#define CAPIO_POSIX_HANDLERS_CLOSE_HPP

#if defined(SYS_close)

#include "utils/requests.hpp"
#include "utils/tid.hpp"
#include "utils/types.hpp"
#if defined(SYS_io_uring_setup)
#include "utils/uring.hpp"
#endif

CPResult_t close_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    int fd = static_cast<int>(arg0);
    START_LOG(capio_tid(), "call(fd=%ld)", fd);

#if defined(SYS_io_uring_setup)
    if (const CPResult_t closed = uring_close(fd); closed != CAPIO_TO_KERNEL) {
        return closed;
    }
#endif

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

#endif // SYS_close
#endif // CAPIO_POSIX_HANDLERS_CLOSE_HPP

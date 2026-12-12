#ifndef CAPIO_POSIX_HANDLERS_WRITE_HANDLERS_HPP
#define CAPIO_POSIX_HANDLERS_WRITE_HANDLERS_HPP

#include <string_view>

#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/uio.h>

#include "utils/types.hpp"

class WriteHandlers {
  public:
#if defined(SYS_write) || defined(SYS_writev)

    static CPResult_t capio_write(int fd, const void *buffer, off64_t count, long tid);

    static CPResult_t capio_writev(int fd, const struct iovec *iov, int iovcnt, long tid);

#endif // SYS_write || SYS_writev
};

#endif

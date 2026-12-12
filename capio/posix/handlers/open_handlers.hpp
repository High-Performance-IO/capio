#ifndef CAPIO_POSIX_HANDLERS_OPEN_HANDLERS_HPP
#define CAPIO_POSIX_HANDLERS_OPEN_HANDLERS_HPP

#include <string_view>

#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/uio.h>

#include "utils/types.hpp"

class OpenHandlers {
  public:
#if defined(SYS_creat) || defined(SYS_open) || defined(SYS_openat)

    static CPResult_t capio_openat(int dirfd, const std::string_view &pathname, int flags,
                                   mode_t mode, long tid);

#endif // SYS_creat || SYS_open || SYS_openat
};

#endif

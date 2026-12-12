#ifndef CAPIO_POSIX_HANDLERS_SEEK_HANDLERS_HPP
#define CAPIO_POSIX_HANDLERS_SEEK_HANDLERS_HPP

#include <string_view>

#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/uio.h>

#include "utils/types.hpp"

class SeekHandlers {
  public:
#if defined(SYS_lseek)

    /// @brief @p base + @p offset, or -1 if it overflows: Linux fails such a seek with EINVAL, as
    /// one before the start of the file
    static off64_t capio_seek_target(const off64_t base, const off64_t offset);

    static CPResult_t capio_lseek(int fd, off64_t offset, int whence, long tid);

#endif // SYS_lseek
};

#endif

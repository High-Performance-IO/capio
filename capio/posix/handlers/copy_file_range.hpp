#ifndef CAPIO_POSIX_HANDLERS_COPY_FILE_RANGE_HPP
#define CAPIO_POSIX_HANDLERS_COPY_FILE_RANGE_HPP

#if defined(SYS_copy_file_range)

#include "handlers/capio_copy.hpp"
#include "utils/tid.hpp"

inline CPResult_t copy_file_range_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                          long arg5) {
    // copy_file_range(fd_in, off_in, fd_out, off_out, len, flags)
    return CapioCopy::copyFileRange(static_cast<int>(arg0), reinterpret_cast<loff_t *>(arg1),
                                    static_cast<int>(arg2), reinterpret_cast<loff_t *>(arg3),
                                    static_cast<size_t>(arg4), static_cast<unsigned int>(arg5),
                                    capio_tid());
}

#endif // SYS_copy_file_range
#endif // CAPIO_POSIX_HANDLERS_COPY_FILE_RANGE_HPP

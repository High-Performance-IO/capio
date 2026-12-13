#ifndef CAPIO_POSIX_HANDLERS_SYNC_FILE_RANGE_HPP
#define CAPIO_POSIX_HANDLERS_SYNC_FILE_RANGE_HPP

#if defined(SYS_sync_file_range) || defined(SYS_sync_file_range2)

#include "handlers/capio_process.hpp"

inline CPResult_t sync_file_range_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                          long arg5) {
    return CapioProcess::syncFileRange(static_cast<int>(arg0));
}

#endif // SYS_sync_file_range || SYS_sync_file_range2
#endif // CAPIO_POSIX_HANDLERS_SYNC_FILE_RANGE_HPP

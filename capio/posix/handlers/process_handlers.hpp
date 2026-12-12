#ifndef CAPIO_POSIX_HANDLERS_PROCESS_HANDLERS_HPP
#define CAPIO_POSIX_HANDLERS_PROCESS_HANDLERS_HPP

#include <string_view>

#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/uio.h>

#include "utils/types.hpp"

class ProcessHandlers {
  public:
#if defined(SYS_exit) || defined(SYS_exit_group)

    /*
     * At an exit, the server removes the shared memory of the thread (its response and data
     * queues). A client killed by a signal never tells it, so its queues stay until the server
     * exits (#319).
     */

    /**
     * FS variant: at the exit of the process the kernel closes every descriptor, after CAPIO can
     * tell the server. Each CAPIO descriptor is flushed first, so that its data is on the file
     * system before the server commits the file, then its close is announced.
     */
    static void capio_close_all_fs(const long tid);

    /// @brief Whether the calling thread is the last one of the process
    static bool capio_is_last_thread_fs();

    /// @param whole_process exit_group, or exit of what may be the last thread
    static void capio_exit(const long tid, const bool whole_process);

#endif // SYS_exit || SYS_exit_group

#if defined(SYS_execve)
    static CPResult_t capio_execve();
#endif

#if defined(SYS_fork)
    static CPResult_t capio_fork();
#endif

#if defined(SYS_ioctl)
    static CPResult_t capio_ioctl([[maybe_unused]] const int fd,
                                  [[maybe_unused]] const unsigned long request,
                                  [[maybe_unused]] const long arg);
#endif

#if defined(SYS_sync_file_range) || defined(SYS_sync_file_range2)
    static CPResult_t capio_sync_file_range([[maybe_unused]] const int fd);
#endif

#if defined(SYS_umask)
    static CPResult_t capio_set_umask(const mode_t mask);
#endif
};

#endif

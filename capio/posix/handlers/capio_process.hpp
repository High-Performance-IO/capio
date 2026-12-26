#ifndef CAPIO_POSIX_HANDLERS_CAPIO_PROCESS_HPP
#define CAPIO_POSIX_HANDLERS_CAPIO_PROCESS_HPP

#include <sys/types.h>

#include "utils/types.hpp"

/**
 * What CAPIO does for the system calls on the process: fork, execve, exit, exit_group, umask, ioctl
 * and sync_file_range. Each member returns CAPIO_TO_KERNEL when the kernel must run the call;
 * otherwise it returns what the call returns, or the negated errno.
 *
 * At an exit, the server removes the shared memory of the thread (its response and data queues).
 * A client killed by a signal never tells it, so its queues stay until the server exits (#319).
 *
 * The members do not read the arguments of a system call: CapioSyscallAdapter does that.
 */
class CapioProcess {
    /**
     * What exit and exit_group share: flush the caches and tell the server.
     *
     * @param whole_process exit_group, or exit of what may be the last thread
     */
    static void exitThread(const bool whole_process);

  protected:
    /**
     * FS variant: at the exit of the process the kernel closes every descriptor, after CAPIO can
     * tell the server. Each CAPIO descriptor is flushed first, so that its data is on the file
     * system before the server commits the file, then its close is announced.
     *
     */
    static void closeAllFs();

    /**
     * @return whether the calling thread is the last one of the process
     */
    static bool isLastThreadFs();

  public:
    /**
     * fork. The child becomes a CAPIO client at its first system call that CAPIO handles.
     *
     * @return the result of the fork, or CAPIO_TO_KERNEL where there is no SYS_fork
     */
    static CPResult_t fork();

    /**
     * clone, clone3 and vfork. The kernel runs them: this only notes a child that will run in the
     * memory of the caller until it execs (a vfork or posix_spawn child), which is no client.
     *
     * @param flags the flags of the clone (CLONE_VM for a vfork)
     * @return CAPIO_TO_KERNEL
     */
    static CPResult_t clone(unsigned long flags);

    /**
     * @param syscall_number a system call
     * @param arg0 its first argument: the flags of a clone, the arguments of a clone3
     * @return whether it creates a thread: a clone or clone3 with CLONE_THREAD
     */
    static bool isThread(long syscall_number, long arg0);

    /**
     * @param syscall_number a system call
     * @param arg0 its first argument: the flags of a clone, the arguments of a clone3
     * @return whether it creates a process: fork, vfork, or a clone or clone3 that is no thread
     */
    static bool createsProcess(long syscall_number, long arg0);

    /**
     * execve. The descriptors and caches are saved for the program that follows.
     *
     * @return CAPIO_TO_KERNEL: the kernel runs the exec
     */
    static CPResult_t execve();

    /**
     * exit, the end of a thread.
     *
     * @return CAPIO_TO_KERNEL: the kernel runs the exit
     */
    static CPResult_t exit();

    /**
     * exit_group, the end of the process.
     *
     * @return CAPIO_TO_KERNEL: the kernel runs the exit
     */
    static CPResult_t exitGroup();

    /**
     * umask. The kernel runs it, and CAPIO keeps the mask for the files it creates.
     *
     * @param mask the new mask
     * @return the previous mask
     */
    static CPResult_t umask(const mode_t mask);

    /**
     * ioctl. The memory variant has none on CAPIO files. The FS variant waits for the commit of the
     * source of a clone.
     *
     * @param fd the descriptor
     * @param request the request
     * @param arg the argument of the request
     * @return -ENOTTY, or CAPIO_TO_KERNEL
     */
    static CPResult_t ioctl(const int fd, const unsigned long request, const long arg);

    /**
     * sync_file_range and sync_file_range2, which only differ in the order of their arguments after
     * the descriptor. The memory variant does not implement them: its descriptors are of /dev/null,
     * and the kernel would sync nothing. The FS variant lets the kernel run them, as its
     * descriptors are real.
     *
     * @param fd the descriptor
     * @return CAPIO_TO_KERNEL
     * @throws CapioUnimplementedException in the memory variant, for a CAPIO descriptor
     */
    static CPResult_t syncFileRange(const int fd);
};

#endif // CAPIO_POSIX_HANDLERS_CAPIO_PROCESS_HPP

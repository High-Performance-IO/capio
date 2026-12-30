/**
 * @file capio_process.hpp
 * @brief Handler declarations for process-lifecycle and miscellaneous control system calls.
 */

#ifndef CAPIO_POSIX_HANDLERS_CAPIO_PROCESS_HPP
#define CAPIO_POSIX_HANDLERS_CAPIO_PROCESS_HPP

#include <sys/types.h>

#include "utils/types.hpp"

/**
 * @brief Handler for process-lifecycle and miscellaneous control syscalls: fork, clone, clone3,
 * vfork, execve, exit, exit_group, umask, ioctl, and sync_file_range.
 *
 * Invoked by CapioSyscallAdapter after extracting raw syscall arguments (and by Interceptor::hook
 * to classify process-creation calls via createsProcess()). Coordinates ThreadContext,
 * ProcessState, FileDescriptorTable, ClientRequests, and Kernel across process boundaries.
 *
 * On normal thread or process exit, ClientRequests::exitGroup() tells the server to release the
 * thread's shared-memory queues (clients killed by an uncaught signal cannot notify the server, so
 * their queues persist until the server exits). Each syscall handler returns a CPResult_t: the
 * syscall result, a negated errno, or CAPIO_TO_KERNEL when the kernel must execute the call.
 */
class CapioProcess {
    /**
     * @brief Shared cleanup performed for exit(2) and exit_group(2).
     *
     * Returns immediately if thread-local CAPIO state is not initialized. In the memory variant,
     * flushes read and write caches; in the FS variant, flushes and closes all CAPIO descriptors
     * via closeAllFs() when @p whole_process is true or isLastThreadFs() holds. Notifies the
     * server via ClientRequests::exitGroup() and destroys ThreadContext for single-thread exits.
     *
     * @param whole_process True for exit_group(2), false for a single thread's exit(2).
     */
    static void exitThread(const bool whole_process);

  protected:
    /**
     * @brief Flush and announce close of every tracked CAPIO descriptor on FS-variant exit.
     *
     * Ensures buffered data reaches the host filesystem via ProcessState::flushFd() before the
     * server commits each file on ClientRequests::close(), since the kernel closes descriptors
     * only after CAPIO loses control at process exit.
     */
    static void closeAllFs();

    /**
     * @brief Check whether the calling thread is the last remaining thread in the process.
     *
     * Inspects the link count of /proc/self/task via Kernel::fstatAt() (a directory with at most
     * one task subdirectory has st_nlink <= 3).
     *
     * @return True if the calling thread is the last thread of the process, false otherwise.
     */
    static bool isLastThreadFs();

  public:
    /**
     * @brief Handle fork(2) on architectures that provide SYS_fork.
     *
     * Invokes Kernel::fork(). In the child process, resets the cached thread ID and defers
     * ThreadContext setup via ThreadContext::deferSetup(false) without allocating (glibc holds
     * its malloc lock across fork), so the child connects as a CAPIO client on its first handled
     * system call.
     *
     * @return The child PID in the parent, 0 in the child, a negated errno on failure, or
     * CAPIO_TO_KERNEL on architectures without SYS_fork.
     */
    static CPResult_t fork();

    /**
     * @brief Handle clone(2), clone3(2), and vfork(2) before the kernel runs them.
     *
     * Records @p flags via ThreadContext::noteClone() (without allocating or logging) so a child
     * sharing its parent's address space (CLONE_VM without CLONE_THREAD, such as vfork or
     * posix_spawn) bypasses CAPIO until exec.
     *
     * @param flags The clone flags (CLONE_VM for vfork).
     * @return Always CAPIO_TO_KERNEL so the kernel executes the call.
     */
    static CPResult_t clone(unsigned long flags);

    /**
     * @brief Determine whether a system call creates a thread rather than a new process.
     *
     * Inspects CLONE_THREAD in @p arg0 for SYS_clone or in `clone_args::flags` for SYS_clone3.
     *
     * @param syscall_number The kernel system call number.
     * @param arg0 The first raw argument (flags for clone, pointer to struct clone_args for
     * clone3).
     * @return True if the syscall is clone or clone3 with CLONE_THREAD set, false otherwise.
     */
    static bool isThread(long syscall_number, long arg0);

    /**
     * @brief Determine whether a system call creates a new process.
     *
     * Matches SYS_fork, SYS_vfork, and SYS_clone/SYS_clone3 calls without CLONE_THREAD.
     *
     * @param syscall_number The kernel system call number.
     * @param arg0 The first raw argument (flags for clone, pointer to struct clone_args for
     * clone3).
     * @return True if the syscall creates a new process, false otherwise.
     */
    static bool createsProcess(long syscall_number, long arg0);

    /**
     * @brief Handle execve(2) before the kernel replaces the process image.
     *
     * Refreshes FD_CLOEXEC flags in FileDescriptorTable (removing descriptors closed outside
     * CAPIO), flushes write and read caches in the memory variant, and writes a descriptor
     * snapshot keyed by PID via FileDescriptorTable::createSnapshot() for the new program to
     * restore on startup.
     *
     * @return Always CAPIO_TO_KERNEL so the kernel executes execve.
     */
    static CPResult_t execve();

    /**
     * @brief Handle exit(2) for a single thread via exitThread(false).
     *
     * @return Always CAPIO_TO_KERNEL so the kernel terminates the thread.
     */
    static CPResult_t exit();

    /**
     * @brief Handle exit_group(2) for the entire process via exitThread(true).
     *
     * @return Always CAPIO_TO_KERNEL so the kernel terminates the process.
     */
    static CPResult_t exitGroup();

    /**
     * @brief Handle umask(2).
     *
     * Updates the kernel umask via Kernel::umask() and records @p mask in ProcessState so files
     * and directories created in the memory variant apply the current umask.
     *
     * @param mask The new file mode creation mask.
     * @return The previous umask value returned by the kernel.
     */
    static CPResult_t umask(const mode_t mask);

    /**
     * @brief Handle ioctl(2).
     *
     * In the FS variant, intercepts FICLONE and FICLONERANGE to wait until the source descriptor
     * is committed via CapioRead::waitForDataFs() before delegating to the kernel. In the memory
     * variant, returns -ENOTTY for CAPIO files and CAPIO_TO_KERNEL for non-CAPIO descriptors.
     *
     * @param fd The target file descriptor.
     * @param request The ioctl request code (e.g., FICLONE, FICLONERANGE).
     * @param arg The raw third argument of ioctl (source fd for FICLONE, pointer to struct
     * file_clone_range for FICLONERANGE).
     * @return -ENOTTY for a CAPIO file in the memory variant, or CAPIO_TO_KERNEL otherwise.
     */
    static CPResult_t ioctl(const int fd, const unsigned long request, const long arg);

    /**
     * @brief Handle sync_file_range(2) and sync_file_range2(2).
     *
     * In the memory variant, CAPIO files back /dev/null and cannot be synced by the kernel, so
     * this throws CapioUnimplementedException. In the FS variant, descriptors are real files and
     * the call is delegated to the kernel.
     *
     * @param fd The file descriptor to synchronize.
     * @return CAPIO_TO_KERNEL for non-CAPIO descriptors or in the FS variant.
     * @throws CapioUnimplementedException In the memory variant when @p fd is a CAPIO file.
     */
    static CPResult_t syncFileRange(const int fd);
};

#endif // CAPIO_POSIX_HANDLERS_CAPIO_PROCESS_HPP

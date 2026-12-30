/**
 * @file interceptor.hpp
 * @brief Entry point of the POSIX system-call interception library.
 *
 * Declares Interceptor, the bridge between libsyscall_intercept and CapioSyscallAdapter.
 */

#ifndef CAPIO_POSIX_SYSCALL_INTERCEPTOR_HPP
#define CAPIO_POSIX_SYSCALL_INTERCEPTOR_HPP

#include <exception>
#include <string>

/**
 * @brief Hook registered with libsyscall_intercept to dispatch intercepted system calls.
 *
 * Receives every system call issued through libc, guards against re-entrancy and process-creation
 * races, dispatches handled calls through CapioSyscallAdapter to the Capio* handler classes
 * (which interact with ClientRequests, FileDescriptorTable, and Kernel), and reports any fatal
 * exception thrown by a handler before terminating the process.
 *
 * Its hook and exception-reporting implementation lives in `libcapio_posix.cpp` next to the
 * load-time library constructor `init()`, while its raw syscall classification helpers
 * (`isThread()` and `createsProcess()`) live in `syscall/interceptor.cpp` so both the preloaded
 * library and POSIX unit tests can link them without pulling them into `src/`.
 */
class Interceptor {
    /**
     * @brief Demangle the runtime type name of an exception.
     *
     * @param exception The exception whose type name is queried.
     * @return The demangled type name of @p exception, or its mangled name if demangling fails.
     */
    static std::string demangledName(const std::exception &exception);

    /**
     * @brief Print a diagnostic report for an uncaught exception thrown by a syscall handler.
     *
     * Writes the syscall number, raw arguments, thread/process IDs, and demangled exception
     * details to standard output.
     *
     * @param exception The exception thrown while handling the system call.
     * @param syscall_number The system call number that was being handled.
     * @param arg0 The first raw system call argument.
     * @param arg1 The second raw system call argument.
     * @param arg2 The third raw system call argument.
     * @param arg3 The fourth raw system call argument.
     * @param arg4 The fifth raw system call argument.
     * @param arg5 The sixth raw system call argument.
     */
    static void reportException(const std::exception &exception, long syscall_number, long arg0,
                                long arg1, long arg2, long arg3, long arg4, long arg5);

  public:
    /**
     * @brief libsyscall_intercept hook invoked for each intercepted libc system call.
     *
     * Passes through SYS_futex and re-entrant calls (when syscall_no_intercept_flag is set),
     * lazily initializes threads started before library load, settles forked/cloned children via
     * ThreadContext::settle(), and dispatches valid syscall numbers through the table built by
     * CapioSyscallAdapter::buildSyscallTable(). Translates CPResult_t values (result or negated
     * errno) into libsyscall_intercept's convention, and forwards CAPIO_TO_KERNEL calls to the
     * kernel. If a handler throws std::exception, reports the error and exits with EXIT_FAILURE.
     *
     * @param syscall_number The kernel system call number.
     * @param arg0 The first raw system call argument.
     * @param arg1 The second raw system call argument.
     * @param arg2 The third raw system call argument.
     * @param arg3 The fourth raw system call argument.
     * @param arg4 The fifth raw system call argument.
     * @param arg5 The sixth raw system call argument.
     * @param result Output pointer receiving the syscall result or negated errno when handled.
     * @return 0 if CAPIO handled the system call (and stored the result in @p result), or 1 if
     * the kernel must execute it.
     */
    static int hook(long syscall_number, long arg0, long arg1, long arg2, long arg3, long arg4,
                    long arg5, long *result);

    /**
     * @brief `libsyscall_intercept` child-side hook invoked after a successful `clone`/`clone3`.
     *
     * Configures CALF's thread-local syscall handler to `syscall_no_intercept` on the new thread
     * or process before delegating to `ThreadContext::cloneChild()`.
     */
    static void cloneChild();

    /**
     * @brief Determine whether an intercepted system call creates a thread rather than a process.
     *
     * Inspects `CLONE_THREAD` in @p arg0 for `SYS_clone` or in `clone_args::flags` for
     * `SYS_clone3`.
     *
     * @param syscall_number The kernel system call number.
     * @param arg0 The first raw argument (flags for `clone`, pointer to `struct clone_args` for
     * `clone3`).
     * @return `true` if the syscall is `clone` or `clone3` with `CLONE_THREAD` set, `false`
     * otherwise.
     */
    static bool isThread(long syscall_number, long arg0);

    /**
     * @brief Determine whether an intercepted system call creates a new process.
     *
     * Matches `SYS_fork`, `SYS_vfork`, and `SYS_clone`/`SYS_clone3` calls without `CLONE_THREAD`.
     *
     * @param syscall_number The kernel system call number.
     * @param arg0 The first raw argument (flags for `clone`, pointer to `struct clone_args` for
     * `clone3`).
     * @return `true` if the syscall creates a new process, `false` otherwise.
     */
    static bool createsProcess(long syscall_number, long arg0);
};

#endif // CAPIO_POSIX_SYSCALL_INTERCEPTOR_HPP

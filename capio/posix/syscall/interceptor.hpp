#ifndef CAPIO_POSIX_SYSCALL_INTERCEPTOR_HPP
#define CAPIO_POSIX_SYSCALL_INTERCEPTOR_HPP

#include <exception>
#include <string>

/**
 * What libsyscall_intercept calls: it gives each system call to CapioSyscallAdapter, and reports
 * the exception that a handler throws. Its code is in libcapio_posix.cpp, next to the load-time
 * constructor of the library, which registers the hook.
 */
class Interceptor {
    /**
     * @param exception an exception
     * @return the name of the type of @p exception, demangled if it can be
     */
    static std::string demangledName(const std::exception &exception);

    /**
     * Print the report of an exception that a handler has thrown.
     *
     * @param exception the exception
     * @param syscall_number the system call that was being handled
     * @param arg0 its first argument
     * @param arg1 its second argument
     * @param arg2 its third argument
     * @param arg3 its fourth argument
     * @param arg4 its fifth argument
     * @param arg5 its sixth argument
     */
    static void reportException(const std::exception &exception, long syscall_number, long arg0,
                                long arg1, long arg2, long arg3, long arg4, long arg5);

  public:
    /**
     * The hook of libsyscall_intercept, called for each system call that libc makes.
     *
     * @param syscall_number the system call
     * @param arg0 its first argument
     * @param arg1 its second argument
     * @param arg2 its third argument
     * @param arg3 its fourth argument
     * @param arg4 its fifth argument
     * @param arg5 its sixth argument
     * @param result where the result of a call that CAPIO handles goes
     * @return 0 if CAPIO handled the call, 1 if the kernel must run it
     */
    static int hook(long syscall_number, long arg0, long arg1, long arg2, long arg3, long arg4,
                    long arg5, long *result);
};

#endif // CAPIO_POSIX_SYSCALL_INTERCEPTOR_HPP

/**
 * @file common.hpp
 * @brief Common includes and the `CapioUnimplementedException` exception type for `capio/posix`.
 */
#ifndef CAPIO_FUNCTIONS_H
#define CAPIO_FUNCTIONS_H
#include <stdexcept>
#include <string>

#include "calf/SyscallLogger.h"
#include "utils/thread_context.hpp"
#include "utils/types.hpp"

/**
 * @brief Exception thrown when an intercepted system call on a CAPIO file is not implemented by
 * the active library variant (`libcapio_posix.so` or `libcapio_posix_fs.so`).
 *
 * Caught by `Interceptor::hook()`, which logs the offending system call and terminates the process
 * rather than returning an incorrect result.
 */
class CapioUnimplementedException : public std::logic_error {
    /// @brief Human-readable name of the compiled POSIX interception library variant.
    static constexpr const char *variant = MEMORY_MODE("memory variant (libcapio_posix.so)")
        FS_MODE("file system variant (libcapio_posix_fs.so)");

  public:
    /**
     * @brief Construct the exception with a diagnostic message naming the system call and variant.
     *
     * @param syscall Name of the unimplemented system call.
     */
    explicit CapioUnimplementedException(const std::string &syscall)
        : std::logic_error(syscall + " is not implemented yet by the " + variant) {}
};

#endif // CAPIO_FUNCTIONS_H

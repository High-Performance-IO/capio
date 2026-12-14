#ifndef CAPIO_FUNCTIONS_H
#define CAPIO_FUNCTIONS_H
#include <cerrno>
#include <climits>
#include <stdexcept>
#include <string>
#include <sys/auxv.h>

#include "calf/SyscallLogger.h"
#include "utils/thread_context.hpp"
#include "utils/types.hpp"

/**
 * Largest number of bytes a single read, write or copy system call moves, as in the kernel: the
 * caller asks again for the rest. The kernel limit, MAX_RW_COUNT, is INT_MAX rounded down to a
 * page, and is not exported to user space: it is computed here from the page size, which getauxval
 * reads without a system call.
 *
 * @return the largest number of bytes a call moves
 */
inline off64_t capio_max_rw_count() {
    static const off64_t max_count = INT_MAX & ~(static_cast<off64_t>(getauxval(AT_PAGESZ)) - 1);
    return max_count;
}

/// @brief Thrown by a system call on a CAPIO file that this variant of the library does not
/// handle yet. The message names the system call and the variant.
class CapioUnimplementedException : public std::logic_error {
    static constexpr const char *variant = MEMORY_MODE("memory variant (libcapio_posix.so)")
        FS_MODE("file system variant (libcapio_posix_fs.so)");

  public:
    explicit CapioUnimplementedException(const std::string &syscall)
        : std::logic_error(syscall + " is not implemented yet by the " + variant) {}
};

#endif // CAPIO_FUNCTIONS_H

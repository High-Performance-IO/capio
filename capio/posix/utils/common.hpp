#ifndef CAPIO_FUNCTIONS_H
#define CAPIO_FUNCTIONS_H
#include <stdexcept>
#include <string>

#include "calf/SyscallLogger.h"
#include "utils/thread_context.hpp"
#include "utils/types.hpp"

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

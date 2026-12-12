#ifndef CAPIO_POSIX_HANDLERS_CAPIO_OPEN_HPP
#define CAPIO_POSIX_HANDLERS_CAPIO_OPEN_HPP

#include <string_view>

#include <sys/types.h>

#include "utils/types.hpp"

/**
 * What CAPIO does for the system calls that open a file: creat, open and openat.
 *
 * The members do not read the arguments of a system call: an entry point extracts and casts them.
 */
class CapioOpen {
  private:
    /**
     * The open that creat, open and openAt share. A relative path is resolved against the
     * directory of @p dirfd, or against CAPIO's working directory for AT_FDCWD. A file under
     * CAPIO_DIR is opened by CAPIO: in the memory variant the descriptor is one of /dev/null and
     * the server holds the file, in the FS variant the kernel opens the file. In both the
     * descriptor is added to the descriptor table and the server is told.
     *
     * @param dirfd the directory a relative path starts from, or AT_FDCWD
     * @param pathname the path to open, NUL terminated
     * @param flags the flags of the open (O_CREAT, O_EXCL, O_CLOEXEC, ...)
     * @param mode the permissions of a file that is created, before the umask
     * @param tid the thread that made the call
     * @return the new descriptor, a negated errno, or CAPIO_TO_KERNEL for a path that is not
     * CAPIO's: forbidden, outside CAPIO_DIR, or excluded by the server
     */
    static CPResult_t _open(int dirfd, const std::string_view &pathname, int flags, mode_t mode,
                            long tid);

  public:
    /**
     * creat: an open of a path relative to the working directory, with O_CREAT, O_WRONLY and
     * O_TRUNC.
     *
     * @param pathname the file to create, NUL terminated
     * @param mode its permissions, before the umask
     * @param tid the thread that made the call
     * @return the new descriptor, a negated errno, or CAPIO_TO_KERNEL for a path that is not
     * CAPIO's
     */
    static CPResult_t creat(const std::string_view &pathname, mode_t mode, long tid);

    /**
     * open: a path relative to the working directory.
     *
     * @param pathname the path to open, NUL terminated
     * @param flags the flags of the open
     * @param mode the permissions of a file that is created, before the umask
     * @param tid the thread that made the call
     * @return the new descriptor, a negated errno, or CAPIO_TO_KERNEL for a path that is not
     * CAPIO's
     */
    static CPResult_t open(const std::string_view &pathname, int flags, mode_t mode, long tid);

    /**
     * openat: a relative path starts from the directory of @p dirfd.
     *
     * @param dirfd a directory, or AT_FDCWD for the working directory
     * @param pathname the path to open, NUL terminated
     * @param flags the flags of the open
     * @param mode the permissions of a file that is created, before the umask
     * @param tid the thread that made the call
     * @return the new descriptor, a negated errno, or CAPIO_TO_KERNEL for a path that is not
     * CAPIO's
     */
    static CPResult_t openAt(int dirfd, const std::string_view &pathname, int flags, mode_t mode,
                             long tid);
};

#endif // CAPIO_POSIX_HANDLERS_CAPIO_OPEN_HPP

/**
 * @file types.hpp
 * @brief Core handler return types, dispatch function pointer alias, and copy_file_range endpoint
 * metadata used across `capio/posix`.
 */
#ifndef CAPIO_POSIX_UTILS_TYPES_HPP
#define CAPIO_POSIX_UTILS_TYPES_HPP

#include <fcntl.h>
#include <optional>
#include <unordered_map>
#include <unordered_set>

#include "common/queue.hpp"

/**
 * @brief Return type of every POSIX system call handler and its helper functions.
 *
 * Holds the raw kernel-style return value (a non-negative result or negated errno) when CAPIO
 * serves the call, or `CAPIO_TO_KERNEL` (`std::nullopt`) when CAPIO declines the call so the
 * kernel executes it instead. Using `std::optional<long>` avoids colliding any valid return value
 * with a sentinel, and matches the representation returned by `syscall_no_intercept`.
 */
typedef std::optional<long> CPResult_t;

/// @brief Sentinel `CPResult_t` indicating that the kernel must execute the intercepted call.
inline constexpr std::nullopt_t CAPIO_TO_KERNEL = std::nullopt;

/**
 * @brief Signature of a system call adapter entry in `CapioSyscallAdapter`'s dispatch table.
 *
 * Takes the six raw Linux system call argument registers (`arg0` through `arg5`) and returns a
 * `CPResult_t`.
 */
typedef CPResult_t (*CPHandler_t)(long, long, long, long, long, long);

/**
 * @brief State describing one endpoint (source or destination) of a `copy_file_range(2)` call.
 *
 * Populated by `CapioCopy::gatherEnd()` with descriptor ownership, open status flags, file type,
 * initial size, and current transfer offset.
 */
struct CPCopyFileRangeEnd_t {
    int fd                  = -1;      ///< File descriptor of this endpoint.
    loff_t *offset          = nullptr; ///< Caller-supplied offset pointer, or `nullptr`.
    bool is_capio           = false;   ///< Whether CAPIO, rather than the kernel, owns `fd`.
    bool is_open            = false;   ///< Whether `fd` refers to an open file descriptor.
    int flags               = 0;       ///< Status flags and access mode as returned by `F_GETFL`.
    bool is_dir             = false;   ///< Whether `fd` refers to a directory.
    bool is_regular         = false;   ///< Whether `fd` refers to a regular file.
    off64_t size            = 0;       ///< File size observed when the copy begins.
    off64_t position        = 0;       ///< Offset of the next read or write operation.
    off64_t saved_fd_offset = 0;       ///< CAPIO fd offset to restore when `offset` is set.

    /**
     * @brief Check whether `fd` was opened for reading.
     *
     * Rejects `O_PATH` descriptors and descriptors opened with Linux's non-standard `O_ACCMODE`
     * (ioctl-only) access mode, which permits neither reading nor writing.
     *
     * @return `true` if `fd` can be read from, `false` otherwise.
     */
    [[nodiscard]] bool isReadable() const {
        const int mode = flags & O_ACCMODE;
        return (flags & O_PATH) == 0 && (mode == O_RDONLY || mode == O_RDWR);
    }

    /**
     * @brief Check whether `fd` was opened for writing.
     *
     * Rejects `O_PATH` descriptors and descriptors opened with Linux's non-standard `O_ACCMODE`
     * (ioctl-only) access mode, which permits neither reading nor writing.
     *
     * @return `true` if `fd` can be written to, `false` otherwise.
     */
    [[nodiscard]] bool isWritable() const {
        const int mode = flags & O_ACCMODE;
        return (flags & O_PATH) == 0 && (mode == O_WRONLY || mode == O_RDWR);
    }
};

#endif // CAPIO_POSIX_UTILS_TYPES_HPP

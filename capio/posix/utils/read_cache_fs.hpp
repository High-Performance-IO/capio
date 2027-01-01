/**
 * @file read_cache_fs.hpp
 * @brief FS-variant cache of confirmed readable file ranges and kernel-listed directories.
 */
#ifndef CAPIO_POSIX_UTILS_READ_CACHE_FS_HPP
#define CAPIO_POSIX_UTILS_READ_CACHE_FS_HPP

#include <string>
#include <sys/types.h>
#include <unordered_map>

#include "common/platform.hpp"

/**
 * @brief FS-variant cache tracking how many bytes of each CAPIO file are confirmed readable on
 * the underlying file system, as well as directories the kernel may list directly.
 */
class ReadCacheFS {
    friend class Cache;

    /// @brief Normalized path mapped to confirmed readable byte limit, or `-1` if fully readable /
    /// committed (or kernel-listed for directories).
    std::unordered_map<std::string, off64_t> available_read_cache;

  protected:
    /**
     * @brief Block until at least the first @p end_of_read bytes of @p fd's file are readable.
     *
     * Returns immediately if `covers(fd, end_of_read)` is already true; otherwise queries
     * `ClientRequests::readFs()`, updates `available_read_cache`, and forces an NFS size refresh
     * via `Kernel::statx()` (`AT_EMPTY_PATH | AT_STATX_FORCE_SYNC`, when `SYS_statx` is
     * available).
     *
     * @param fd Open CAPIO file descriptor.
     * @param end_of_read Exclusive end offset (in bytes) required to be visible on disk.
     * @throws std::out_of_range If @p fd is not a tracked `FileObject` in `fd_table`.
     */
    void read(const int fd, const off64_t end_of_read);

    /**
     * @brief Check whether @p end_of_read is already known to be readable without contacting the
     * server.
     *
     * @param fd Open CAPIO file descriptor.
     * @param end_of_read Exclusive end offset (in bytes) to check.
     * @return `true` if @p fd's file is cached as fully readable (`-1`) or readable up to at least
     * @p end_of_read, `false` otherwise.
     * @throws std::out_of_range If @p fd is not a tracked `FileObject` in `fd_table`.
     */
    [[nodiscard]] bool covers(const int fd, const off64_t end_of_read) const;

    /**
     * @brief Check whether the server has permitted the kernel to list directory @p fd directly.
     *
     * Stored as a `-1` entry in `available_read_cache` for @p fd's path.
     *
     * @param fd Open CAPIO directory descriptor.
     * @return `true` if directory @p fd is cached as kernel-listed, `false` otherwise.
     * @throws std::out_of_range If @p fd is not a tracked `FileObject` in `fd_table`.
     */
    [[nodiscard]] bool isListedByKernel(const int fd) const;

    /**
     * @brief Mark directory @p fd as permanently listable directly by the kernel.
     *
     * @param fd Open CAPIO directory descriptor.
     * @throws std::out_of_range If @p fd is not a tracked `FileObject` in `fd_table`.
     */
    void setListedByKernel(const int fd);
};

#endif // CAPIO_POSIX_UTILS_READ_CACHE_FS_HPP

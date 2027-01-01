/**
 * @file cache.hpp
 * @brief Unified per-thread cache facade owned by `ThreadContext`.
 */
#ifndef CAPIO_POSIX_UTILS_CACHE_HPP
#define CAPIO_POSIX_UTILS_CACHE_HPP

#include <filesystem>
#include <string>
#include <sys/types.h>

#include "common/platform.hpp"
#include "utils/consent_cache.hpp"
#include "utils/read_cache.hpp"
#include "utils/read_cache_fs.hpp"
#include "utils/write_cache.hpp"

/**
 * @brief Unified per-thread cache facade owned by `ThreadContext` and accessed via `cache`.
 *
 * Coordinates coherent memory-variant read/write streaming (`WriteCache` and `ReadCache`),
 * synchronized offset updates (`setOffset()`), and FS-variant consent and readability caching
 * (`ConsentCache` and `ReadCacheFS`). All POSIX handlers interact with the underlying
 * caches exclusively through this class.
 */
class Cache {
  protected:
    // the unit tests look at the lines of the read cache
    WriteCache _writes;     ///< Declared first because `_reads` holds a reference to it.
    ReadCache _reads;       ///< Memory-variant read-ahead cache.
    ConsentCache _consents; ///< FS-variant consent cache for path-level operations.
    ReadCacheFS _readable;  ///< FS-variant readability and directory-listing cache.

  public:
    /**
     * @brief Construct all caches for thread @p tid.
     *
     * @param tid Thread ID owning the underlying SPSC data queues.
     */
    explicit Cache(const long tid);

    /**
     * @brief Read up to @p count bytes from CAPIO descriptor @p fd at its current file offset.
     *
     * Terminates the process via `ERR_EXIT` if @p count is greater than or equal to `SSIZE_MAX`.
     *
     * @param fd Open CAPIO file or directory descriptor.
     * @param buffer Destination buffer for the read bytes.
     * @param count Maximum number of bytes to read.
     * @param is_getdents Whether to read directory entries in whole records
     * (`getdents`/`getdents64`).
     * @param is64bit For directory reads, `true` for `getdents64` (`linux_dirent64`) or `false`
     * for `getdents` (`linux_dirent`).
     * @return Number of bytes read (`0` at EOF), `-EBADF` on unknown server descriptor, or `-EIO`
     * if the remote server disconnected before any bytes were read.
     */
    off64_t read(const int fd, void *buffer, const off64_t count, const bool is_getdents = false,
                 const bool is64bit = false);

    /**
     * @brief Write @p count bytes to CAPIO descriptor @p fd at its current file offset.
     *
     * Invalidates any read-cache lines belonging to @p fd's file before buffering or streaming the
     * write through `_writes`.
     *
     * @param fd Open CAPIO file descriptor.
     * @param buffer Source buffer containing the bytes to write.
     * @param count Number of bytes to write.
     */
    void write(const int fd, const void *buffer, const off64_t count);

    /**
     * @brief Move the file offset of CAPIO descriptor @p fd to @p offset on client and server.
     *
     * Flushes read-cache lines for @p fd's file and pending writes first, updates `fd_table`, and
     * notifies the server via `ClientRequests::seek()`.
     *
     * @param fd Open CAPIO file descriptor.
     * @param offset New byte offset.
     */
    void setOffset(const int fd, const off64_t offset);

    /**
     * @brief Flush any buffered bytes still held in `_writes` to the server.
     */
    void flushWrites();

    /**
     * @brief Drop read-cache lines and synchronize their descriptors' offsets with the server.
     *
     * @param fd Descriptor whose file's lines should be dropped, or `-1` to drop every cached line.
     */
    void flushReads(const int fd = -1);

    /**
     * @brief FS variant: block until the server grants consent to proceed on @p path.
     *
     * @param path Normalized CAPIO path to request consent for.
     * @param source_func Calling handler name, recorded in debug logs.
     */
    void requestConsent(const std::filesystem::path &path, const std::string &source_func);

    /**
     * @brief FS variant: block until the first @p end_of_read bytes of @p fd's file are readable.
     *
     * @param fd Open CAPIO file descriptor.
     * @param end_of_read Exclusive end offset (in bytes) required on disk.
     */
    void waitForData(const int fd, const off64_t end_of_read);

    /**
     * @brief FS variant: check whether `waitForData()` would return immediately without IPC.
     *
     * @param fd Open CAPIO file descriptor.
     * @param end_of_read Exclusive end offset (in bytes) to check.
     * @return `true` if the range is already known to be readable, `false` otherwise.
     */
    [[nodiscard]] bool hasData(const int fd, const off64_t end_of_read) const;

    /**
     * @brief FS variant: check whether directory @p fd may be listed directly by the kernel.
     *
     * @param fd Open CAPIO directory descriptor.
     * @return `true` if the server has marked @p fd as kernel-listed, `false` otherwise.
     */
    [[nodiscard]] bool isListedByKernel(const int fd) const;

    /**
     * @brief FS variant: record that the server permits the kernel to list directory @p fd.
     *
     * @param fd Open CAPIO directory descriptor.
     */
    void setListedByKernel(const int fd);
};

/**
 * @brief Thread-local pointer to the calling thread's `Cache` instance.
 *
 * Points into `ThreadContext::_cache`; `nullptr` until `ThreadContext::initialize()` sets it up.
 */
inline thread_local Cache *cache = nullptr;

#endif // CAPIO_POSIX_UTILS_CACHE_HPP

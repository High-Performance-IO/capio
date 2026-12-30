/**
 * @file cache.hpp
 * @brief Per-thread data and FS-coordination caches (`WriteCache`, `ReadCache`,
 * `ConsentRequestCache`, `ReadCacheFS`, and their facade `Cache`) owned by `ThreadContext`.
 */
#ifndef CAPIO_POSIX_UTILS_CACHE_HPP
#define CAPIO_POSIX_UTILS_CACHE_HPP

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <sys/types.h>
#include <unordered_map>
#include <unordered_set>

#include "common/queue.hpp"

/**
 * @brief Per-thread write-coalescing cache for memory-variant CAPIO files.
 *
 * Small sequential writes to the same descriptor are accumulated in a single reserved slot of the
 * thread's client-to-server `SPSCQueue` and sent to the server once the line fills, when the
 * target descriptor changes, or when `flush()` is called. Writes larger than a cache line flush
 * any pending buffered bytes first and stream directly through the queue.
 */
class WriteCache {
    friend class Cache;
    friend class ReadCache; // flushes the writes before it asks the server for data

  private:
    char *_cache;           ///< Reserved SPSC queue slot currently being filled, or `nullptr`.
    int _fd;                ///< Descriptor that `_cache` buffers writes for, or `-1` initially.
    off64_t _max_line_size; ///< Capacity of one cache line in bytes (`get_cache_line_size()`).
    off64_t _actual_size;   ///< Number of buffered bytes currently accumulated in `_cache`.
    SPSCQueue _queue;       ///< Shared-memory SPSC queue carrying written data to the server.

    /**
     * @brief Copy @p count bytes from @p buffer into the active queue slot and flush if full.
     *
     * @param count Number of bytes to append; must fit in `_max_line_size - _actual_size`.
     * @param buffer Source buffer containing the bytes to copy.
     */
    void _write(off64_t count, const void *buffer);

  protected:
    /**
     * @brief Construct the write cache and open the thread's SPSC write queue.
     *
     * Queue depth, line size, and workflow name are read from the runtime environment.
     *
     * @param tid Thread ID owning this write data queue.
     */
    explicit WriteCache(long tid);

    /**
     * @brief Send any buffered bytes in `_cache` to the server via `CAPIO_REQUEST_WRITE`.
     */
    void flush();

    /**
     * @brief Write @p count bytes to @p fd at its current file offset and advance that offset.
     *
     * Flushes any pending data when switching descriptors or when @p count does not fit in the
     * remaining space of the current line. Writes exceeding `_max_line_size` are streamed directly
     * through `_queue.write()` after notifying the server. Updates `fd_table`'s offset by
     * @p count.
     *
     * @param fd CAPIO file descriptor to write to.
     * @param buffer Source buffer containing the bytes to write.
     * @param count Number of bytes to write.
     */
    void write(int fd, const void *buffer, off64_t count);
};

/**
 * @brief Per-thread read-ahead cache for memory-variant CAPIO files.
 *
 * Small file reads request a full cache line (`_max_line_size`) from the server so subsequent
 * reads can be served without additional IPC. Up to `MAX_LINES` descriptors can hold active lines
 * simultaneously to avoid thrashing when a thread interleaves reads across multiple files.
 *
 * Cached data is not copied out of shared memory: each `Line` points directly into the slot of
 * `_queue` written by the server until the server wraps around and reuses that slot. Because the
 * server's file offset advances by the full prefetched line while the client's offset in
 * `fd_table` advances only by bytes delivered to the caller, dropping a line sends
 * `ClientRequests::seek()` to resynchronize the server to the client's actual offset.
 */
class ReadCache {
    friend class Cache;

  private:
    /// @brief Prefetch slot holding unread bytes `data[offset, size)` for `fd` (`-1` if free).
    struct Line {
        int fd           = -1;      ///< Descriptor owning this line, or `-1` if free.
        const char *data = nullptr; ///< SPSC queue slot holding the prefetched bytes.
        off64_t size     = 0;       ///< Total number of valid bytes prefetched in this slot.
        off64_t offset   = 0;       ///< Number of bytes already consumed from this slot.
        uint64_t slot    = 0;       ///< Monotonic receive index identifying the slot in `_queue`.
    };

    static constexpr std::size_t MAX_LINES = 8; ///< Maximum descriptors cached simultaneously.

    off64_t _slots;                       ///< Number of slots in `_queue` (`get_cache_lines()`).
    off64_t _max_line_size;               ///< Capacity of one cache line in bytes.
    uint64_t _received = 0;               ///< Total SPSC slots received from the server so far.
    int _last_fd       = -1;              ///< Descriptor used by the previous `read()` call.
    std::array<Line, MAX_LINES> _lines{}; ///< Unordered pool of active prefetch lines.
    SPSCQueue _queue;                     ///< Shared-memory SPSC read queue from the server.
    WriteCache &_writes;                  ///< Sibling write cache flushed before server reads.

    /**
     * @brief Check whether the server has not yet overwritten the SPSC slot backing @p line.
     *
     * @param line Cached line to validate.
     * @return `true` if `_received - line.slot <= _slots`, `false` if the slot has wrapped around.
     */
    [[nodiscard]] bool _isInQueue(const Line &line) const;

    /**
     * @brief Find the active cache line belonging to descriptor @p fd.
     *
     * @param fd File descriptor to look up.
     * @return Pointer to the matching `Line`, or `nullptr` if @p fd has no cached line.
     */
    [[nodiscard]] Line *_find(const int fd);

    /**
     * @brief Invalidate @p line and resynchronize the server's offset if `line.fd` is still open.
     *
     * @param line Cached line to drop.
     */
    void _drop(Line &line) const;

    /**
     * @brief Obtain a free `Line` entry, evicting the oldest line if all `MAX_LINES` are occupied.
     *
     * @return Reference to an available `Line` slot.
     */
    Line &_freeLine();

    /**
     * @brief Copy @p count bytes from @p line into @p buffer and free @p line if fully consumed.
     *
     * @param line Active cache line with at least @p count unread bytes.
     * @param buffer Destination buffer in application memory.
     * @param count Number of bytes to copy.
     */
    static void _read(Line &line, void *buffer, const off64_t count);

    /**
     * @brief Complete a read after the server reports `CAPIO_REPLY_SERVER_LOST`.
     *
     * If bytes were already copied from the local read cache before contacting the server,
     * returns a short read of @p copied bytes and advances @p fd's offset accordingly so the
     * following read fails with `-EIO`.
     *
     * @param fd File descriptor being read.
     * @param offset File offset of @p fd before the read started.
     * @param copied Number of bytes already copied into the caller's buffer.
     * @return @p copied if non-zero, or `-EIO` if no bytes were copied.
     */
    static off64_t _serverLost(const int fd, const off64_t offset, const off64_t copied);

  protected:
    /**
     * @brief Construct the read cache and open the thread's SPSC read queue.
     *
     * Queue depth, line size, and workflow name are read from the runtime environment.
     *
     * @param tid Thread ID owning this read data queue.
     * @param writes Sibling `WriteCache` of the same thread, flushed before server reads.
     */
    ReadCache(long tid, WriteCache &writes);

    /**
     * @brief Drop cached lines whose data may be stale and resynchronize their server offsets.
     *
     * When @p fd is `-1`, drops every cached line; otherwise drops lines for @p fd and any other
     * descriptor currently open on the same file path.
     *
     * @param fd Target descriptor whose file's lines should be invalidated, or `-1` for all lines.
     */
    void flush(const int fd = -1);

    /**
     * @brief Read up to @p count bytes from @p fd at its current offset and advance that offset.
     *
     * Drops cached lines of duplicated descriptors sharing @p fd's offset, flushes `_writes`
     * before issuing a server request, and prefetches a full cache line for small regular-file
     * reads. For `getdents`/`getdents64`, rounds @p count down to whole `linux_dirent64` records
     * and requests the exact remaining size without prefetching.
     *
     * @param fd CAPIO file or directory descriptor to read from.
     * @param buffer Destination buffer for the read bytes.
     * @param count Maximum number of bytes to read.
     * @param is_getdents Whether to issue a directory-entry read (`getdents`/`getdents64`).
     * @param is64bit For directory reads, `true` for `getdents64` (`linux_dirent64`) or `false`
     * for `getdents` (`linux_dirent`).
     * @return Number of bytes read (`0` at EOF), `-EBADF` if the server does not know @p fd, or
     * `-EIO` if the remote home server disconnected before any bytes were read.
     */
    off64_t read(int fd, void *buffer, off64_t count, bool is_getdents, bool is64bit);
};

/**
 * @brief FS-variant cache of paths for which the server has already granted consent to proceed.
 *
 * Avoids repeating `CAPIO_REQUEST_CONSENT` round trips once a path is committed or requires no
 * further waiting, mirroring how `stat` waits for producers in the memory variant.
 */
class ConsentRequestCache {
    friend class Cache;

    /// @brief Paths already cleared by the server with no further waiting needed.
    std::unordered_set<std::string> received_consents;

  protected:
    /**
     * @brief Request server consent before operating on @p path, unless already cached.
     *
     * Sends `ClientRequests::consentToProceed()` when @p path is not cached. If the server
     * returns a non-zero reply (meaning the path requires no future waiting), forces an NFS
     * attribute refresh via `Kernel::statx()` (`AT_STATX_FORCE_SYNC`, when `SYS_statx` is
     * available) and caches @p path.
     *
     * @param path Normalized CAPIO path to request consent for.
     * @param source_func Calling handler name, recorded in debug logs.
     */
    void consent_request(const std::filesystem::path &path, const std::string &source_func);
};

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

/**
 * @brief Unified per-thread cache facade owned by `ThreadContext` and accessed via `cache`.
 *
 * Coordinates coherent memory-variant read/write streaming (`WriteCache` and `ReadCache`),
 * synchronized offset updates (`setOffset()`), and FS-variant consent and readability caching
 * (`ConsentRequestCache` and `ReadCacheFS`). All POSIX handlers interact with the underlying
 * caches exclusively through this class.
 */
class Cache {
  protected:
    // the unit tests look at the lines of the read cache
    WriteCache _writes;            ///< Declared first because `_reads` holds a reference to it.
    ReadCache _reads;              ///< Memory-variant read-ahead cache.
    ConsentRequestCache _consents; ///< FS-variant consent cache for path-level operations.
    ReadCacheFS _readable;         ///< FS-variant readability and directory-listing cache.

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

/**
 * @file read_cache.hpp
 * @brief Per-thread read-ahead cache for memory-variant CAPIO files.
 */
#ifndef CAPIO_POSIX_UTILS_READ_CACHE_HPP
#define CAPIO_POSIX_UTILS_READ_CACHE_HPP

#include <array>
#include <cstdint>
#include <sys/types.h>

#include "common/platform.hpp"
#include "utils/write_cache.hpp"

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

#endif // CAPIO_POSIX_UTILS_READ_CACHE_HPP

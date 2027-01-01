/**
 * @file write_cache.hpp
 * @brief Per-thread write-coalescing cache for memory-variant CAPIO files.
 */
#ifndef CAPIO_POSIX_UTILS_WRITE_CACHE_HPP
#define CAPIO_POSIX_UTILS_WRITE_CACHE_HPP

#include <sys/types.h>

#include "common/platform.hpp"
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

#endif // CAPIO_POSIX_UTILS_WRITE_CACHE_HPP

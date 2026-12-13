#ifndef CAPIO_POSIX_HANDLERS_DATA_CACHE_HPP
#define CAPIO_POSIX_HANDLERS_DATA_CACHE_HPP

#include <sys/types.h>

#include "utils/cache.hpp"

/**
 * The data a thread reads and writes on CAPIO files, which goes through a read cache and a write
 * cache. The two have to stay coherent, so they are reached only through this class, which also
 * moves the file offset of a descriptor. A thread reaches its object through data_cache.
 */
class DataCache {
  protected:
    // the unit tests look at the lines of the read cache
    WriteCache _writes; ///< declared first: the read cache holds a reference to it
    ReadCache _reads;

  public:
    /**
     * Create the caches of a thread.
     *
     * @param tid the thread, which the queues of the data are for
     */
    explicit DataCache(const long tid);

    /**
     * Read up to @p count bytes of the CAPIO descriptor @p fd, at its file offset, through the read
     * cache: the data of a file for read, or the entries of a directory for getdents.
     *
     * @param fd
     * @param buffer
     * @param count
     * @param is_getdents whether to read entries of a directory, in whole records
     * @param is64bit for getdents: whether the records are linux_dirent64 (getdents64)
     * @return the number of bytes read, 0 at the end of the file
     */
    off64_t read(const int fd, void *buffer, const off64_t count, const bool is_getdents = false,
                 const bool is64bit = false);

    /**
     * Write @p count bytes to the CAPIO descriptor @p fd, at its file offset, through the write
     * cache. The read cache drops what it holds of the same file, which the write makes stale.
     *
     * @param fd
     * @param buffer
     * @param count
     */
    void write(const int fd, const void *buffer, const off64_t count);

    /**
     * Move the file offset of the CAPIO descriptor @p fd to @p offset, on the client and on the
     * server, once the caches have given the server the data and offsets it does not know yet.
     *
     * @param fd
     * @param offset
     */
    void setOffset(const int fd, const off64_t offset);

    /**
     * Give the server the data that is still in the write cache.
     */
    void flushWrites();

    /**
     * Drop the lines of the read cache, and give the server the offsets of their descriptors.
     *
     * @param fd drop only the lines of the file of this descriptor, or every line if -1
     */
    void flushReads(const int fd = -1);
};

/// @brief The data cache of the calling thread, nullptr until it makes it
inline thread_local DataCache *data_cache = nullptr;

#endif // CAPIO_POSIX_HANDLERS_DATA_CACHE_HPP

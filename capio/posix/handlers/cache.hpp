#ifndef CAPIO_POSIX_HANDLERS_CACHE_HPP
#define CAPIO_POSIX_HANDLERS_CACHE_HPP

#include <sys/types.h>

#include "utils/caches.hpp"

/**
 * What a thread caches of the files of CAPIO: the data it reads and writes, which have to stay
 * coherent, and in the FS variant what the server let it do. The caches are reached only through
 * this class, which also moves the file offset of a descriptor. A thread reaches its object through
 * cache.
 */
class Cache {
  protected:
    // the unit tests look at the lines of the read cache
    WriteCache _writes; ///< declared first: the read cache holds a reference to it
    ReadCache _reads;
    ConsentRequestCache _consents; ///< FS variant: the paths the server let calls go on
    ReadCacheFS _readable;         ///< FS variant: how much of each file can be read

  public:
    /**
     * Create the caches of a thread.
     *
     * @param tid the thread, which the queues of the data are for
     */
    explicit Cache(const long tid);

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

    /**
     * FS variant: block until the server lets a call on @p path go on.
     *
     * @param path
     * @param tid
     * @param source_func the function that asks, for the logs
     */
    void requestConsent(const std::filesystem::path &path, const long tid,
                        const std::string &source_func);

    /**
     * FS variant: block until the first @p end_of_read bytes of the file of @p fd can be read.
     *
     * @param fd
     * @param end_of_read
     * @param tid
     */
    void waitForData(const int fd, const off64_t end_of_read, const long tid);

    /**
     * @param fd a descriptor of a directory
     * @return whether the server lets the kernel list it (see getdents)
     */
    [[nodiscard]] bool isListedByKernel(const int fd) const;

    /**
     * Remember that the server lets the kernel list the directory of @p fd.
     *
     * @param fd
     */
    void setListedByKernel(const int fd);
};

/// @brief The caches of the calling thread, nullptr until it makes them
inline thread_local Cache *cache = nullptr;

#endif // CAPIO_POSIX_HANDLERS_CACHE_HPP

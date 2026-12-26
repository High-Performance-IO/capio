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
 * What a thread writes to CAPIO files goes through this cache: small writes are collected in a line
 * of the queue to the server, which is told of them when the line is sent. A write larger than a
 * line goes to the server at once.
 */
class WriteCache {
    friend class Cache;
    friend class ReadCache; // flushes the writes before it asks the server for data

  private:
    char *_cache; ///< the line being filled, nullptr if none is reserved
    int _fd;      ///< the descriptor the data of the line is for, -1 before the first write
    off64_t _max_line_size; ///< the bytes of a line
    off64_t _actual_size;   ///< the bytes of the line filled so far
    SPSCQueue _queue;       ///< the lines of data to the server

    /**
     * Append to the line being filled, and send it once it is full.
     *
     * @param count bytes, which must fit in what is left of the line
     * @param buffer
     */
    void _write(off64_t count, const void *buffer);

  protected:
    /**
     * The queue has the number and the size of lines, and the workflow name, of the configuration.
     *
     * @param tid the thread, which the queue of the data is for
     */
    explicit WriteCache(long tid);

    /**
     * Send the server the data of the line being filled, if any.
     */
    void flush();

    /**
     * Write at the file offset of @p fd, which moves past the data. The data is sent once a line is
     * full, or a write to another descriptor or one that does not fit comes.
     *
     * @param fd
     * @param buffer
     * @param count
     */
    void write(int fd, const void *buffer, off64_t count);
};

/**
 * What a thread reads of CAPIO files goes through this cache: a small read asks the server for a
 * whole line, and the following ones are served from it.
 *
 * It keeps a line for each of up to MAX_LINES descriptors, so that a thread that reads several
 * files in turn does not lose a line at every switch. A line is not copied: it stays in the slot of
 * the queue where the server wrote it, until the server reuses the slot.
 *
 * The server's offset of a descriptor with a line is ahead of the client's by what was not read
 * yet: dropping the line sends the server the client's offset.
 */
class ReadCache {
    friend class Cache;

  private:
    /// The bytes data[offset, size) were prefetched for fd and not read yet. Free if fd is -1.
    struct Line {
        int fd           = -1;      ///< the descriptor the line is of, -1 if the line is free
        const char *data = nullptr; ///< the slot of the queue that holds the bytes
        off64_t size     = 0;       ///< the bytes of the line
        off64_t offset   = 0;       ///< the bytes already read
        uint64_t slot    = 0;       ///< which of the slots received from the server holds it
    };

    static constexpr std::size_t MAX_LINES = 8; ///< the descriptors that can have a line

    off64_t _slots;                       ///< the lines of the queue
    off64_t _max_line_size;               ///< the bytes of a line
    uint64_t _received = 0;               ///< slots of the queue received from the server so far
    int _last_fd       = -1;              ///< the descriptor of the last read
    std::array<Line, MAX_LINES> _lines{}; ///< the lines, in no order
    SPSCQueue _queue;                     ///< the lines of data from the server
    WriteCache &_writes;                  ///< the write cache of the same thread

    /**
     * @param line
     * @return whether the slot of @p line still holds it: the server fills the slots in turn
     */
    [[nodiscard]] bool _isInQueue(const Line &line) const;

    /**
     * @param fd
     * @return the line of @p fd, or nullptr if it has none
     */
    [[nodiscard]] Line *_find(const int fd);

    /**
     * Free a line, and send the server the offset of its descriptor, if it is still open.
     *
     * @param line
     */
    void _drop(Line &line) const;

    /**
     * @return a free line. If there is none, the oldest one is dropped: its slot is reused first.
     */
    Line &_freeLine();

    /**
     * Copy bytes of a line, and free the line once it is all read.
     *
     * @param line
     * @param buffer
     * @param count
     */
    static void _read(Line &line, void *buffer, const off64_t count);

    /**
     * Complete a read that the server could not serve, because the server that stores the file is
     * not connected.
     *
     * If part of the data was already copied from the cache, the call succeeds with a short read,
     * and the file offset is moved after that data. The next read then fails.
     *
     * @param fd File descriptor being read
     * @param offset Offset of @p fd before the read
     * @param copied Number of bytes already copied to the buffer of the application
     * @return @p copied, or -EIO if no byte was copied
     */
    static off64_t _serverLost(const int fd, const off64_t offset, const off64_t copied);

  protected:
    /**
     * The queue has the number and the size of lines, and the workflow name, of the configuration.
     *
     * @param tid the thread, which the queue of the data is for
     * @param writes the write cache of the same thread
     */
    ReadCache(long tid, WriteCache &writes);

    /**
     * Drop the lines of the file of @p fd, whichever descriptor read them: a write makes them
     * stale.
     *
     * @param fd with no descriptor (-1), drop every line
     */
    void flush(const int fd = -1);

    /**
     * Read at the file offset of @p fd, which moves past the data.
     *
     * @param fd
     * @param buffer
     * @param count
     * @param is_getdents whether to read entries of a directory, in whole records
     * @param is64bit for getdents: whether the records are linux_dirent64 (getdents64)
     * @return the number of bytes read, 0 at the end of the file
     */
    off64_t read(int fd, void *buffer, off64_t count, bool is_getdents, bool is64bit);
};

/// @brief FS variant: block until the server lets a call on a path go on, as stat waits in the
/// memory variant
class ConsentRequestCache {
    friend class Cache;

    std::unordered_set<std::string> received_consents; ///< the paths that have nothing to wait for

  protected:
    /**
     * Ask the server to let a call on a path go on, unless it already let one.
     *
     * @param path
     * @param source_func the function that asks, for the logs
     */
    void consent_request(const std::filesystem::path &path, const std::string &source_func);
};

/// @brief FS variant: block a read until the server says its bytes are on the file system
class ReadCacheFS {
    friend class Cache;

    /// path -> bytes known to be readable, -1 for all of them: committed, or nothing to wait for
    std::unordered_map<std::string, off64_t> available_read_cache;

  protected:
    /**
     * Block until the first @p end_of_read bytes of the file of @p fd can be read.
     *
     * @param fd
     * @param end_of_read
     */
    void read(const int fd, const off64_t end_of_read);

    /**
     * @param fd
     * @param end_of_read
     * @return whether the first @p end_of_read bytes of the file of @p fd are known to be readable
     */
    [[nodiscard]] bool covers(const int fd, const off64_t end_of_read) const;

    /**
     * @param fd a descriptor of a directory
     * @return whether the server lets the kernel list it (see getdents): it is kept as a file with
     * nothing to wait for
     */
    [[nodiscard]] bool isListedByKernel(const int fd) const;

    /**
     * @param fd a descriptor of a directory the server lets the kernel list
     */
    void setListedByKernel(const int fd);
};

/**
 * What a thread caches of the files of CAPIO: the data it reads and writes, which have to stay
 * coherent, and in the FS variant what the server let it do. The caches are reached only through
 * this class, which also moves the file offset of a descriptor. A thread reaches its object through
 * cache.
 */
class Cache {
  protected:
    // the unit tests look at the lines of the read cache
    WriteCache _writes;            ///< declared first: the read cache holds a reference to it
    ReadCache _reads;              ///< what the thread read ahead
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
     * @param source_func the function that asks, for the logs
     */
    void requestConsent(const std::filesystem::path &path, const std::string &source_func);

    /**
     * FS variant: block until the first @p end_of_read bytes of the file of @p fd can be read.
     *
     * @param fd
     * @param end_of_read
     */
    void waitForData(const int fd, const off64_t end_of_read);

    /**
     * FS variant.
     *
     * @param fd
     * @param end_of_read
     * @return whether waitForData would return without asking the server
     */
    [[nodiscard]] bool hasData(const int fd, const off64_t end_of_read) const;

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

#endif // CAPIO_POSIX_UTILS_CACHE_HPP

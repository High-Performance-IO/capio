#ifndef CAPIO_SERVER_CAPIO_FILE_HPP
#define CAPIO_SERVER_CAPIO_FILE_HPP
#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <utility>
#include <variant>
#include <vector>

#include "calf/StlLogger.h"

#include "commit_tracker.hpp"
#include "common/constants.hpp"
#include "common/dirent.hpp"
#include "common/queue.hpp"
#include "common/requests.hpp"
#include "file_buffer.hpp"
#include "file_metadata.hpp"
#include "sector_map.hpp"
#include "utils/types.hpp"

/**
 * @class CapioFile
 * @brief Manages file data, buffer access, and synchronization for the CAPIO server.
 */
class CapioFile {
    using HeapBuffer   = FileBuffer<HeapStorageInterface>;
    using MappedBuffer = FileBuffer<MappedStorageInterface>;

    /// Backing storage: plain heap for in-memory files, mmap of a file for permanent ones.
    std::variant<HeapBuffer, MappedBuffer> _buffer;
    off64_t _requested_size = 0; ///< Init size to allocate on createBuffer()

    CommitTracker _commit_tracker; ///< Open, close and directory-entry counts

    bool _home_node              = false; ///< True if this is the home node
    std::atomic<bool> _committed = false; ///< True if file is finalized. Changed under _mutex
    const bool _directory        = false; ///< True if this instance represents a directory
    const bool _permanent        = false; ///< True if file persists after server exit

    std::atomic<bool> _first_write = true; ///< True if no data has been written yet

    std::filesystem::path _path; ///< Path of the file in CAPIO_DIR, empty if it is not stored

    SectorMap _sectors; ///< Sparse data ranges
    mutable std::shared_mutex
        _mutex_sectors; ///< Shared lock for sector access and compound sector critical sections

    std::atomic<off64_t> _real_file_size = 0; ///< Total logical size of the file

    FileMetadata _metadata; ///< POSIX kind, permissions, owner and times

    /// @brief List of {Thread ID, FD} pairs associated with this file
    std::vector<std::pair<int, int>> _threads_fd;
    mutable std::mutex _mutex_threads_fd; ///< Mutex to access _threads_fd

    /// Held shared while the buffer is used without _mutex (useData()), and exclusively while it
    /// is reallocated. Taken after _mutex.
    mutable std::shared_mutex _mutex_buffer;

    mutable std::mutex _mutex;                      ///< Synchronization primitive for thread safety
    mutable std::condition_variable _committed_cv;  ///< Wait for commitment
    mutable std::condition_variable _data_avail_cv; ///< Wait for data at specific offsets
    mutable std::condition_variable _no_waiters_cv; ///< Wait for the end of every Waiter
    mutable int _waiters = 0;                       ///< How many Waiter there are
    bool _removed        = false;                   ///< The file is being destroyed

    /**
     * @brief Internal helper to calculate stored size without locking _mutex.
     * @return Logical size based on the furthest sector end.
     */
    off64_t _getStoredSize() const;

    /** @return Pointer to the buffer, nullptr if not allocated. The caller holds a lock. */
    [[nodiscard]] char *_data() const;

    /**
     * @brief Reallocate the buffer, keeping the data of the sectors. The caller holds _mutex.
     * @param data_size Required minimum size.
     */
    void _grow(off64_t data_size);

    /**
     * @brief Insert a sector under _mutex_sectors, without waking the waiting threads.
     * @param new_start Starting offset of the data.
     * @param new_end Ending offset of the data.
     */
    void _insertSector(off64_t new_start, off64_t new_end);

    /**
     * @brief What every read() does: grow the buffer if needed, fill [@p offset, @p offset + @p
     * nbytes) and record it, in one step under _mutex, then wake the threads waiting for data.
     * @param offset Destination offset in this file.
     * @param nbytes Number of bytes.
     * @param fill Writes @p nbytes bytes at the pointer it gets.
     */
    void _store(off64_t offset, off64_t nbytes, const std::function<void(char *dest)> &fill);

  public:
    /** @brief Default constructor. Initializes an empty file. */
    CapioFile();

    /**
     * @brief Explicit constructor for directory-specific initialization.
     * @param directory Whether the file is a directory.
     * @param n_files_expected Expected number of entries.
     * @param permanent Persistence flag.
     * @param init_size Initial buffer allocation size.
     * @param n_close_expected Expected number of close calls.
     */
    CapioFile(bool directory, unsigned int n_files_expected, bool permanent, off64_t init_size,
              unsigned int n_close_expected);

    /**
     * @brief Standard constructor for files.
     * @param directory Whether the file is a directory.
     * @param permanent Persistence flag.
     * @param init_size Initial buffer allocation size.
     * @param n_close_expected Expected number of close calls.
     */
    CapioFile(bool directory, bool permanent, off64_t init_size, unsigned int n_close_expected);

    CapioFile(const CapioFile &)            = delete;
    CapioFile &operator=(const CapioFile &) = delete;

    /** @brief Destructor. Cleans up allocated buffers and file descriptors. */
    /// @brief It ends the waits of every Waiter, and waits until none is left
    ~CapioFile();

    /**
     * @brief A wait that ends also when the file is removed. A client that waits has the file open,
     * so that it is not removed, but one that was released (ThreadManager::release()) may close it.
     */
    class Waiter {
        const CapioFile *_file; ///< file whose synchronization state is kept alive
        bool _active = true;    ///< whether this guard owns the file wait count

      public:
        /**
         * @param file the file: it is not destroyed before this object
         */
        explicit Waiter(const CapioFile &file);

        /**
         * @brief Transfer the wait count to another thread
         * @param other guard whose ownership is transferred
         */
        Waiter(Waiter &&other) noexcept;
        ~Waiter();
        Waiter(const Waiter &)            = delete;
        Waiter &operator=(const Waiter &) = delete;
        Waiter &operator=(Waiter &&)      = delete;

        /**
         * @brief Release the file wait count before another operation
         *
         * A reset guard is inert and cannot be used for another wait.
         */
        void reset();

        /**
         * @brief Access the file kept alive by this guard for mutation
         * @return the guarded file
         * @throws std::logic_error If this is a moved-from or reset guard
         */
        CapioFile &file();

        /**
         * @brief Access the file kept alive by this guard
         * @return the guarded file
         * @throws std::logic_error If this is a moved-from or reset guard
         */
        const CapioFile &file() const;

        /**
         * @brief Wait until the file is committed, or removed
         * @throws std::logic_error If this is a moved-from guard
         */
        void waitForCommit() const;
        /**
         * @brief Wait until the file has data up to @p offset, or is committed, or removed
         * @param offset first byte that must be available
         * @throws std::logic_error If this is a moved-from guard
         */
        void waitForData(off64_t offset) const;
    };

    /// @brief The path of the file, empty if it is not stored by a StorageManager
    [[nodiscard]] const std::filesystem::path &path() const;

    /// @brief Set the path, when the file is stored or renamed
    void setPath(const std::filesystem::path &path);

    /// @brief The server that is the home of the file, if it is not this one. Nothing if this
    /// server is the home, or does not know it.
    [[nodiscard]] std::optional<std::string> remoteHome() const;

    /// @brief Send the home the data [@p offset, @p end) written here, if it is another server:
    /// see CapioRemoteFile::forwardData()
    void forwardData(off64_t offset, off64_t end) const;

    /// @brief Ask the home to create the file, if it is another server
    void create() const;

    /// @brief Tell the home that a producer here closed the file, if it is another server. It does
    /// not count the close here: see close()
    void forwardClose() const;

    /// @brief Serve @p count bytes for client @p tid from descriptor @p fd, and answer it. A
    /// producer reads the copy it has, wherever the home is; otherwise a file held elsewhere is
    /// served from the copy kept here if it holds the data, and the home is asked if not.
    void serve(int tid, int fd, off64_t count, bool is_prod);

    /// @brief As serve(), for the entries of a directory
    void getdents(int tid, int fd, off64_t count, bool is_prod);

    /// @brief Answer client @p tid with the getStat() of the file: from the copy kept here if this
    /// server is the home or the client produces the file, and from the home otherwise
    void stat(int tid);

    /// @brief Set the permissions and the owner, here and on the home if it is another server.
    /// Values equal to CAPIO_ATTRIBUTE_UNCHANGED are left as they are.
    void setAttributes(mode_t mode, uid_t uid, gid_t gid);

    /// @brief As setAttributes(), here only
    void storeAttributes(mode_t mode, uid_t uid, gid_t gid);

    /// @return The size, kind, permissions, owner and times of the file: the other fields are zero
    [[nodiscard]] struct stat getStat() const;

    /// @brief Replace what getStat() returns, but the size, with what the home of the file says
    void storeStat(const struct stat &statbuf);

    /// @brief The data of the file, or the entries of the directory, changed now
    void markModified();

    /// @brief Copy from this file, the input of @p copy: as serve()
    void copyFileRange(const CSCopyFileRange_t &copy, bool is_prod);

    /// @brief Unlink the file: here if this server is the home, otherwise on the home, whose answer
    /// completes the request. @p tid is the client to answer, or -1 if another server asked. A
    /// file still open is kept. The file must not be used afterwards.
    void unlink(int tid);

    /// @brief Rename the file, as unlink(). An empty @p newpath makes it leave CAPIO_DIR: its name
    /// goes, the file stays for the descriptors open on it. A file already named @p newpath is
    /// replaced.
    void rename(int tid, const std::filesystem::path &newpath);

    /// @brief The home answered the rename requested by client @p tid: @p result is 0 if it renamed
    /// the file to @p newpath. The copy kept here follows it, with the files produced and the
    /// descriptors open, and the client is answered.
    void finishRename(int tid, long result, const std::filesystem::path &newpath);

    /// @brief Drop the file because another one is renamed onto its name, wherever its home is.
    /// A file still open here keeps its data, under a nameless key. The file must not be used
    /// afterwards.
    void dropAsReplaced();

    /// @brief The close rule is met: commit the file. A file held here is also dumped; the home of
    /// a file held elsewhere counts the closes itself.
    void commitOnClose();

    /// @brief The producer ended: commit the file. A file held here is also dumped; a file held
    /// elsewhere is committed in CAPIO-CL, where the home watches for it.
    void commitOnTermination();

    /** @return True if the file is committed and read-only. */
    [[nodiscard]] bool isCommitted() const;

    /** @return True if the internal buffer has not yet been allocated. */
    [[nodiscard]] bool bufferToAllocate() const;

    /** @return True if the close count matches expected closes. */
    [[nodiscard]] bool closed() const;

    /** @return True if the file is ready for removal. */
    [[nodiscard]] bool deletable() const;

    /** @return True if this is a directory. */
    [[nodiscard]] bool isDirectory() const;

    /** @return True if no write operations have been performed yet. */
    [[nodiscard]] bool isFirstWrite() const;

    /** @return isCommitted(), without waiting for a thread that receives data of the file. */
    [[nodiscard]] bool isCommittedNow() const { return _committed; }

    /** @brief Blocks until setCommitted() is called or the file is removed. */
    void waitForCommit() const;

    /**
     * @brief Blocks until the requested offset is available, committed, or the file is removed.
     * @param offset The file offset to wait for.
     */
    void waitForData(long offset) const;

    /**
     * @brief Marks the file as committed and notifies waiting threads.
     * @param commit The new status (defaults to true).
     */
    void setCommitted(bool commit = true);

    /**
     * @brief Maps a Thread ID to a specific File Descriptor.
     * @param tid Thread ID.
     * @param fd File descriptor.
     */
    void addFd(int tid, int fd);

    /**
     * @brief Removes a Thread ID/FD mapping.
     * @param tid Thread ID.
     * @param fd File descriptor.
     */
    void removeFd(int tid, int fd);

    /** @brief Increments the internal open counter. */
    void open();

    /**
     * @brief Increments the close count, while decrementing the open count. The open counter stops
     * at 0: a descriptor inherited by a clone is closed without having been opened.
     */
    void close();

    /**
     * @brief Initializes the memory buffer or mmap area.
     * @param path Path to the file.
     * @param home_node Whether this node is the home for the file.
     */
    void createBuffer(const std::filesystem::path &path, bool home_node);

    /**
     * @brief Resizes the internal buffer to accommodate more data.
     * @param data_size Required minimum size.
     */
    void expandBuffer(off64_t data_size);

    /** @brief Dump _buf buffer to the file system. */
    void dump();

    /**
     * @brief Tracks a new data range in the file.
     * @param new_start Starting offset of the data.
     * @param new_end Ending offset of the data.
     */
    void insertSector(off64_t new_start, off64_t new_end);

    /*
     * The data that enters the file: each read() fills a range of the buffer from the source its
     * arguments name, growing the buffer if needed, records the range as insertSector() does, and
     * wakes the threads waiting for it. createBuffer() must have been called.
     */

    /**
     * @brief Read from the queue of a client.
     * @param queue Source queue.
     * @param offset Destination offset in this file.
     * @param nbytes Number of bytes.
     */
    void read(SPSCQueue &queue, off64_t offset, off64_t nbytes);

    /**
     * @brief Read from another server, with a blocking receive.
     * @param node Source node identifier.
     * @param offset Destination offset in this file.
     * @param nbytes Number of bytes: with 0 nothing is received, and the empty range is recorded.
     */
    void read(const std::string &node, off64_t offset, off64_t nbytes);

    /**
     * @brief Read from another file, or from this one.
     * @param src Source file.
     * @param src_offset Offset in @p src.
     * @param dst_offset Destination offset in this file.
     * @param nbytes Number of bytes.
     */
    void read(const CapioFile &src, off64_t src_offset, off64_t dst_offset, off64_t nbytes);

    /**
     * @brief Read from memory.
     * @param data The bytes.
     * @param offset Destination offset in this file.
     */
    void read(std::string_view data, off64_t offset);

    /**
     * @brief Add an entry at the end of the listing of this directory, setting its d_off.
     * @param entry The entry.
     */
    void addDirectoryEntry(linux_dirent64 entry);

    /**
     * @brief Copy a range of the buffer out of the file.
     * @param offset Start of the range.
     * @param dest Where the bytes go.
     * @param count Number of bytes, which the buffer must hold.
     */
    void copyData(off64_t offset, char *dest, off64_t count) const;

    /**
     * @brief Copy the data of a range that is here now, without waiting for the rest, nor for a
     * thread that receives data of the file.
     * @param offset Start of the range.
     * @param count Number of bytes.
     * @return The pieces of the range that hold data, each with its offset, in order.
     */
    [[nodiscard]] std::vector<std::pair<off64_t, std::string>> peekData(off64_t offset,
                                                                        off64_t count) const;

    /**
     * @brief Use a range of the buffer without copying it, e.g. to send it. The buffer is not
     * reallocated meanwhile, and the other operations on the file go on.
     * @param offset Start of the range.
     * @param count Number of bytes, which the buffer must hold.
     * @param use Called once with the range, nullptr if @p count is 0. It must not write through
     * the pointer (the backends take a non-const one), nor resize the buffer of this file.
     */
    void useData(off64_t offset, off64_t count, const std::function<void(char *data)> &use) const;

    /** @brief Explicitly sets the total file size. */
    void setRealFileSize(off64_t size);

    /** @brief Empty the file and reset its logical size to zero. */
    void truncate();

    /** @brief Marks that at least one write has occurred. */
    void registerFirstWrite();

    /**
     * @brief Mark the first write, if it has not happened yet, in one step: among the threads that
     * write a file at the same time, only one gets true.
     * @return true if the caller made the first write
     */
    [[nodiscard]] bool claimFirstWrite();

    /// @brief The first write of the file, made by client @p tid (-1 if another server's): the
    /// caller that makes it decides the home of the file. If this server becomes the home it lists
    /// the file in its directory, and otherwise it asks the home to create the file.
    /// @return true if the caller made the first write
    [[nodiscard]] bool claimCreation(int tid);

    /**
     * @brief Increases the count of files contained in this directory.
     * @param count the number to increase the internal counter
     */
    void incrementDirectoryFileCount(unsigned int count = 1);

    /**
     * @brief Removes the entry called @p name from this directory's listing.
     * @return true if the directory listed it.
     */
    bool removeDirectoryEntry(const std::string &name);

    /** @return true if this directory lists an entry called @p name. */
    [[nodiscard]] bool hasDirectoryEntry(const std::string &name) const;

    /** @return A copy of the TID/FD pairs. */
    [[nodiscard]] std::vector<std::pair<int, int>> getFds() const;

    /** @return The physical size of the current buffer. */
    [[nodiscard]] off64_t getBufSize() const;

    /** @return The logical size of the file. */
    [[nodiscard]] off64_t getRealFileSize() const;

    /** @return The total size, accounting for holes and metadata. */
    [[nodiscard]] off64_t getFileSize() const;

    /** @return Size of data currently residing on this node. */
    [[nodiscard]] off64_t getStoredSize() const;

    /** @return Count of files currently indexed in this directory. */
    [[nodiscard]] unsigned int getCurrentDirectoryFileCount() const;

    /** @return Expected total files in this directory. */
    [[nodiscard]] unsigned int getDirectoryExpectedFileCount() const;

    /** @return A copy of the sectors, in order of offset. */
    [[nodiscard]] std::vector<std::pair<off64_t, off64_t>> getSectors() const;

    /**
     * @brief Finds the end of the sector containing the offset.
     * @param offset Position to check.
     * @return End offset of the sector, or CAPIO_SECTOR_NOT_FOUND if in a hole.
     */
    [[nodiscard]] off64_t getSectorEnd(off64_t offset) const;

    /**
     * @brief Finds the next data segment.
     * @param offset Start searching from here.
     * @return Offset of data, or error if beyond end of file.
     */
    off64_t seekData(off64_t offset) const;

    /**
     * @brief Finds the next hole in the file.
     * @param offset Start searching from here.
     * @return Offset of the hole.
     */
    [[nodiscard]] off64_t seekHole(off64_t offset) const;
};

#endif // CAPIO_SERVER_CAPIO_FILE_HPP
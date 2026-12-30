/**
 * @file file.hpp
 * @brief In-memory and memory-mapped file/directory representation for the CAPIO server.
 */

#ifndef CAPIO_SERVER_STORAGE_FILE_FILE_HPP
#define CAPIO_SERVER_STORAGE_FILE_FILE_HPP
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
#include "metadata.hpp"
#include "sector_map.hpp"
#include "storage/buffer/buffer.hpp"
#include "utils/types.hpp"

class CapioFileGuard;

/**
 * @class CapioFile
 * @brief Manages file or directory data, buffer access, and waiter synchronization on a server.
 *
 * `CapioFile` owns its backing buffer (`std::variant<HeapBuffer, MappedBuffer>`), virtual path,
 * open `(tid, fd)` tracking list, and waiter condition variables, while delegating specialized
 * responsibilities to focused sub-components:
 * - `SectorMap`: sparse half-open `[start, end)` intervals, merge/seek algorithms, and
 *   callback-based locking for compound directory/buffer operations.
 * - `FileMetadata`: synchronized POSIX `struct stat` storage and attribute/timestamp updates.
 * - `CommitTracker`: atomic open, close, and directory-entry counters and commit/removal rules.
 * - `CapioRemoteFile`: short-lived proxy constructed on demand when `remoteHome()` points to
 *   another server.
 * - `CapioFileGuard`: external RAII waiter registration pinning the file during async waits.
 */
class CapioFile {
    using HeapBuffer   = FileBuffer<HeapStorageInterface>; ///< In-memory heap-backed buffer type.
    /// @brief Persistent mmap-backed buffer type.
    using MappedBuffer = FileBuffer<MappedStorageInterface>;

    friend class CapioFileGuard; ///< Grants access to waiter counter and condition variables.

    /** @brief Backing buffer: HeapBuffer for in-memory files/directories, MappedBuffer for
     * permanent files. */
    std::variant<HeapBuffer, MappedBuffer> _buffer;
    off64_t _requested_size = 0; ///< Initial buffer size to request in createBuffer().

    CommitTracker _commit_tracker; ///< Atomic open, close, and directory-entry counters.

    bool _home_node              = false; ///< True if this server is the home node for the buffer.
    std::atomic<bool> _committed = false; ///< True once finalized; updated under _mutex.
    const bool _directory        = false; ///< True if this instance represents a directory.
    const bool _permanent        = false; ///< True if the file persists on disk after server exit.

    std::atomic<bool> _first_write = true; ///< True until the first write/creation is claimed.

    std::filesystem::path _path; ///< Virtual path inside CAPIO_DIR, or empty if detached.

    SectorMap _sectors; ///< Sparse [start, end) data ranges and their synchronization.

    /// @brief Logical file size tracked independently of local sectors.
    std::atomic<off64_t> _real_file_size = 0;

    FileMetadata _metadata; ///< Synchronized POSIX kind, permissions, owner, and timestamps.

    /** @brief Open `(tid, fd)` pairs referencing this file. */
    std::vector<std::pair<int, int>> _threads_fd;
    mutable std::mutex _mutex_threads_fd; ///< Protects _threads_fd.

    /**
     * @brief Protects buffer relocation against concurrent zero-copy readers (`useData()`,
     * `peekData()`).
     *
     * Held shared by readers that access `_buffer` without `_mutex`, and exclusively during
     * allocation or reallocation (`createBuffer()`, `_grow()`). Always acquired after `_mutex`.
     */
    mutable std::shared_mutex _mutex_buffer;

    mutable std::mutex _mutex; ///< Protects buffer writes, commit state, and waiters.
    mutable std::condition_variable _committed_cv; ///< Signaled on commitment or file removal.
    /// @brief Signaled when new data arrives, commit happens, or file is removed.
    mutable std::condition_variable _data_avail_cv;
    /// @brief Signaled when `_waiters` reaches zero for teardown.
    mutable std::condition_variable _no_waiters_cv;
    mutable int _waiters = 0;     ///< Count of active CapioFileGuard instances.
    bool _removed        = false; ///< True once ~CapioFile() begins teardown.

    /**
     * @brief Return the furthest stored sector end without locking `_mutex`.
     * @return End offset of the last stored sector in bytes, or 0 if empty.
     */
    off64_t _getStoredSize() const;

    /**
     * @brief Access the raw buffer base pointer of the active variant alternative.
     * @return Buffer base pointer, or nullptr if unallocated.
     * @pre The caller holds `_mutex` or `_mutex_buffer` (shared or exclusive).
     */
    [[nodiscard]] char *_data() const;

    /**
     * @brief Grow the active buffer to at least @p data_size, preserving stored sectors.
     *
     * Acquires `_mutex_buffer` exclusively and terminates via `ERR_EXIT` if reallocation fails.
     *
     * @param data_size Required minimum size in bytes.
     * @pre The caller holds `_mutex`.
     */
    void _grow(off64_t data_size);

    /**
     * @brief Record a `[new_start, new_end)` sector in `_sectors` without notifying data waiters.
     * @param new_start Starting byte offset of the data.
     * @param new_end Exclusive ending byte offset of the data.
     */
    void _insertSector(off64_t new_start, off64_t new_end);

    /**
     * @brief Grow the buffer if needed, populate `[offset, offset + nbytes)`, record the sector,
     * and wake data waiters under `_mutex`.
     * @param offset Destination byte offset in this file.
     * @param nbytes Number of bytes to write.
     * @param fill Callback invoked with the destination pointer to write @p nbytes bytes.
     */
    void _store(off64_t offset, off64_t nbytes, const std::function<void(char *dest)> &fill);

  public:
    /** @brief Default constructor; initializes an empty, non-permanent regular file. */
    CapioFile();

    /**
     * @brief Construct a file or directory with an expected directory-entry count.
     * @param directory True if this entry represents a directory.
     * @param n_files_expected Expected directory-entry count, excluding `"."` and `".."`.
     * @param permanent True if the file or directory persists on disk on its home node.
     * @param init_size Initial buffer size in bytes to allocate in `createBuffer()`.
     * @param n_close_expected Expected number of close calls for commit-on-close rules.
     */
    CapioFile(bool directory, unsigned int n_files_expected, bool permanent, off64_t init_size,
              unsigned int n_close_expected);

    /**
     * @brief Construct a file or directory without a directory-entry threshold.
     * @param directory True if this entry represents a directory.
     * @param permanent True if the file or directory persists on disk on its home node.
     * @param init_size Initial buffer size in bytes to allocate in `createBuffer()`.
     * @param n_close_expected Expected number of close calls for commit-on-close rules.
     */
    CapioFile(bool directory, bool permanent, off64_t init_size, unsigned int n_close_expected);

    /** @brief Copy construction is disabled because CapioFile owns mutexes and buffers. */
    CapioFile(const CapioFile &) = delete;

    /** @brief Copy assignment is disabled because CapioFile owns mutexes and buffers. */
    CapioFile &operator=(const CapioFile &) = delete;

    /**
     * @brief Tear down the file, waking all guards and waiting until none remain active.
     *
     * Marks `_removed = true`, notifies `_committed_cv` and `_data_avail_cv`, blocks on
     * `_no_waiters_cv` until `_waiters == 0`, and then destroys the backing buffer.
     */
    ~CapioFile();

    /**
     * @brief Get the virtual path of this file inside `CAPIO_DIR`.
     * @return Virtual path, or an empty path if the file is not registered in StorageManager.
     */
    [[nodiscard]] const std::filesystem::path &path() const;

    /**
     * @brief Update the virtual path when the file is registered or renamed.
     * @param path New virtual path or nameless key.
     */
    void setPath(const std::filesystem::path &path);

    /**
     * @brief Look up the remote home server for this file, if another server owns it.
     * @return Home node name if known and different from this server, or std::nullopt otherwise.
     */
    [[nodiscard]] std::optional<std::string> remoteHome() const;

    /**
     * @brief Forward locally buffered data in `[offset, end)` to the remote home server.
     *
     * No-op when this server is the home node or the home is unknown.
     *
     * @param offset Starting byte offset.
     * @param end Exclusive ending byte offset.
     */
    void forwardData(off64_t offset, off64_t end) const;

    /** @brief Notify the remote home server that a local producer created this file, if remote. */
    void create() const;

    /**
     * @brief Notify the remote home server that a local producer closed this file, if remote.
     *
     * Does not update local close counts (see `close()`).
     */
    void forwardClose() const;

    /**
     * @brief Serve a read of @p count bytes for client @p tid from descriptor @p fd.
     *
     * Producers always read their local copy regardless of home node; non-producers delegate to
     * `CapioRemoteFile::serve()` when another server is the home node.
     *
     * @param tid Client thread ID.
     * @param fd Client file descriptor number.
     * @param count Number of bytes requested.
     * @param is_prod True if @p tid is a producer of this file.
     */
    void serve(int tid, int fd, off64_t count, bool is_prod);

    /**
     * @brief Serve up to @p count bytes of directory entries for client @p tid from @p fd.
     *
     * Mirrors `serve()`, delegating to `CapioRemoteFile::getdents()` for non-producers when the
     * home node is remote.
     *
     * @param tid Client thread ID.
     * @param fd Client directory file descriptor number.
     * @param count Maximum number of bytes requested.
     * @param is_prod True if @p tid is a producer of this directory.
     */
    void getdents(int tid, int fd, off64_t count, bool is_prod);

    /**
     * @brief Reply to client @p tid with this file's `struct stat`.
     *
     * Replies directly from `getStat()` if this server is the home node or @p tid is a producer;
     * otherwise ensures a local buffer exists and queries the remote home via `CapioRemoteFile`.
     *
     * @param tid Client thread ID awaiting the stat reply.
     */
    void stat(int tid);

    /**
     * @brief Update permissions and ownership locally and forward to the remote home if remote.
     *
     * Fields equal to `CAPIO_ATTRIBUTE_UNCHANGED` are left unchanged.
     *
     * @param mode New permission bits, or `CAPIO_ATTRIBUTE_UNCHANGED`.
     * @param uid New owner UID, or `CAPIO_ATTRIBUTE_UNCHANGED`.
     * @param gid New group GID, or `CAPIO_ATTRIBUTE_UNCHANGED`.
     */
    void setAttributes(mode_t mode, uid_t uid, gid_t gid);

    /**
     * @brief Update permissions and ownership locally without forwarding to a remote home.
     * @param mode New permission bits, or `CAPIO_ATTRIBUTE_UNCHANGED`.
     * @param uid New owner UID, or `CAPIO_ATTRIBUTE_UNCHANGED`.
     * @param gid New group GID, or `CAPIO_ATTRIBUTE_UNCHANGED`.
     */
    void storeAttributes(mode_t mode, uid_t uid, gid_t gid);

    /**
     * @brief Build a `struct stat` from stored metadata with `st_size` set to `getFileSize()`.
     * @return Current `struct stat` snapshot for this file.
     */
    [[nodiscard]] struct stat getStat() const;

    /**
     * @brief Replace stored POSIX metadata (size is still derived dynamically in `getStat()`).
     * @param statbuf Metadata received from the home server.
     */
    void storeStat(const struct stat &statbuf);

    /** @brief Advance modification and status-change timestamps to the current time. */
    void markModified();

    /**
     * @brief Serve a `copy_file_range` read from this file, locally or via the remote home.
     * @param copy Copy-file-range request descriptor.
     * @param is_prod True if the requesting client produces this input file.
     */
    void copyFileRange(const CSCopyFileRange_t &copy, bool is_prod);

    /**
     * @brief Unlink this file locally (if home) or forward the unlink request to the remote home.
     *
     * On the home server, removes the file from `StorageManager`, its parent directory, and
     * `home_node_service` when `deletable()` is true; still replies `0` to @p tid when
     * @p tid >= 0. Callers must not use this object after `unlink()` returns.
     *
     * @param tid Client thread ID to answer, or -1 if requested by another server.
     */
    void unlink(int tid);

    /**
     * @brief Rename this file locally (if home) or forward the rename request to the remote home.
     *
     * An empty @p newpath detaches the file from `CAPIO_DIR` under a nameless key so open
     * descriptors continue working. If another file already exists at @p newpath, it is dropped
     * via `dropAsReplaced()`.
     *
     * @param tid Client thread ID to answer, or -1 if requested by another server.
     * @param newpath New virtual path, or empty when the file leaves `CAPIO_DIR`.
     */
    void rename(int tid, const std::filesystem::path &newpath);

    /**
     * @brief Complete a remote rename after the home server replies.
     *
     * When @p result is `0` and @p newpath is non-empty, updates local produced-file tracking and
     * renames the local cached entry before replying to @p tid.
     *
     * @param tid Client thread ID awaiting the rename result.
     * @param result Status code returned by the home server (`0` on success).
     * @param newpath New virtual path, or empty if the file left `CAPIO_DIR`.
     */
    void finishRename(int tid, long result, const std::filesystem::path &newpath);

    /**
     * @brief Drop this file because another file was renamed onto its path.
     *
     * Notifies the home node if remote, removes the entry from `StorageManager` if `deletable()`
     * (or renames it to a nameless key while descriptors remain open), and removes its parent
     * directory entry. Callers must not use this object afterwards.
     */
    void dropAsReplaced();

    /**
     * @brief Commit this file when a close-based commit rule is satisfied.
     *
     * Marks the file committed and finalizes a permanent mapped backing file via `dump()` on the
     * home node.
     */
    void commitOnClose();

    /**
     * @brief Commit this file when its producer terminates.
     *
     * Marks the file committed; publishes commitment in CAPIO-CL if the home is remote, or calls
     * `dump()` if this server is the home node.
     */
    void commitOnTermination();

    /**
     * @brief Check whether the file is committed, synchronizing with `_mutex`.
     * @return True if the file is committed.
     */
    [[nodiscard]] bool isCommitted() const;

    /**
     * @brief Check whether the backing buffer has not yet been allocated.
     * @return True if the active buffer is empty.
     */
    [[nodiscard]] bool bufferToAllocate() const;

    /**
     * @brief Check whether the commit-on-close threshold has been met.
     * @return True if no close count is expected or the close count equals the expected count.
     */
    [[nodiscard]] bool closed() const;

    /**
     * @brief Check whether no open descriptors remain on this file.
     * @return True if the open count is zero.
     */
    [[nodiscard]] bool deletable() const;

    /**
     * @brief Check whether this instance represents a directory.
     * @return True if this is a directory.
     */
    [[nodiscard]] bool isDirectory() const;

    /**
     * @brief Check whether no write or creation has been registered yet.
     * @return True if the first write has not occurred.
     */
    [[nodiscard]] bool isFirstWrite() const;

    /**
     * @brief Read the atomic committed flag without acquiring `_mutex`.
     * @return True if the file is currently marked committed.
     */
    [[nodiscard]] bool isCommittedNow() const { return _committed; }

    /** @brief Block via a local `CapioFileGuard` until committed or removed. */
    void waitForCommit() const;

    /**
     * @brief Block via a local `CapioFileGuard` until stored size reaches @p offset, committed, or
     * removed.
     * @param offset Minimum stored size in bytes required to unblock.
     */
    void waitForData(long offset) const;

    /**
     * @brief Set the committed state and notify all waiting guards when transitioning to true.
     * @param commit New committed state (defaults to true).
     */
    void setCommitted(bool commit = true);

    /**
     * @brief Record an open `(tid, fd)` pair referencing this file.
     * @param tid Client thread ID.
     * @param fd Client file descriptor number.
     */
    void addFd(int tid, int fd);

    /**
     * @brief Remove a previously recorded `(tid, fd)` pair from this file.
     * @param tid Client thread ID.
     * @param fd Client file descriptor number.
     */
    void removeFd(int tid, int fd);

    /** @brief Increment the open counter in `CommitTracker`. */
    void open();

    /**
     * @brief Increment the close counter and decrement the open counter without underflow.
     *
     * Clamping at zero accommodates descriptors inherited by a clone that were never opened
     * explicitly.
     */
    void close();

    /**
     * @brief Lazily allocate the backing buffer (`HeapBuffer` or `MappedBuffer`).
     *
     * No-op if already allocated. For permanent entries on their home node, directories are
     * created on disk under `fs_root().real(path)` with a `HeapBuffer`, while regular files are
     * mapped with `MappedBuffer` (terminating via `ERR_EXIT` on failure). All other cases use a
     * `HeapBuffer`.
     *
     * @param path Virtual path of the file or directory.
     * @param home_node True if this server is the home node for the entry.
     */
    void createBuffer(const std::filesystem::path &path, bool home_node);

    /**
     * @brief Grow the backing buffer under `_mutex` to hold at least @p data_size bytes.
     * @param data_size Required minimum size in bytes.
     */
    void expandBuffer(off64_t data_size);

    /**
     * @brief Finalize a permanent mapped regular file on its home node.
     *
     * Truncates the `MappedBuffer` backing file to `getFileSize()` and closes its backing fd,
     * terminating via `ERR_EXIT` if `MappedBuffer::commit()` fails. No-op for non-permanent,
     * non-home, or directory entries.
     */
    void dump();

    /**
     * @brief Record a `[new_start, new_end)` data range in `SectorMap` and wake data waiters.
     * @param new_start Starting byte offset of the data.
     * @param new_end Exclusive ending byte offset of the data.
     */
    void insertSector(off64_t new_start, off64_t new_end);

    /**
     * @brief Read @p nbytes from a client SPSC queue into `[offset, offset + nbytes)`.
     *
     * Grows the buffer if needed, records the sector, and wakes waiting threads.
     *
     * @param queue Source client SPSC data queue.
     * @param offset Destination byte offset in this file.
     * @param nbytes Number of bytes to read.
     * @pre `createBuffer()` has already been called.
     */
    void read(SPSCQueue &queue, off64_t offset, off64_t nbytes);

    /**
     * @brief Receive @p nbytes from another server into `[offset, offset + nbytes)`.
     *
     * Grows the buffer if needed, performs a blocking `backend->recv_file()` when @p nbytes is
     * non-zero, records the sector, and wakes waiting threads.
     *
     * @param node Source server node identifier.
     * @param offset Destination byte offset in this file.
     * @param nbytes Number of bytes to receive (0 skips the receive and records an empty range).
     * @pre `createBuffer()` has already been called.
     */
    void read(const std::string &node, off64_t offset, off64_t nbytes);

    /**
     * @brief Copy @p nbytes from another CapioFile (or an overlapping range of this file).
     *
     * Uses `std::lock` on both mutexes when copying across files and `memmove` for self-copies,
     * growing the destination buffer if needed, recording the sector, and waking waiters.
     *
     * @param src Source CapioFile.
     * @param src_offset Starting byte offset in @p src.
     * @param dst_offset Destination byte offset in this file.
     * @param nbytes Number of bytes to copy.
     * @pre `createBuffer()` has already been called on both files.
     */
    void read(const CapioFile &src, off64_t src_offset, off64_t dst_offset, off64_t nbytes);

    /**
     * @brief Copy in-memory bytes from @p data into this file at @p offset.
     *
     * Grows the buffer if needed, records the sector, and wakes waiting threads.
     *
     * @param data Source byte view.
     * @param offset Destination byte offset in this file.
     * @pre `createBuffer()` has already been called.
     */
    void read(std::string_view data, off64_t offset);

    /**
     * @brief Append a `linux_dirent64` entry to this directory's buffer, setting its `d_off`.
     * @param entry Directory entry record to append.
     */
    void addDirectoryEntry(linux_dirent64 entry);

    /**
     * @brief Copy @p count bytes starting at @p offset out of the buffer under `_mutex`.
     * @param offset Starting byte offset in this file.
     * @param dest Destination buffer receiving the bytes.
     * @param count Number of bytes to copy (must fit within the allocated buffer).
     */
    void copyData(off64_t offset, char *dest, off64_t count) const;

    /**
     * @brief Snapshot locally populated bytes intersecting `[offset, offset + count)` without
     * blocking on `_mutex` or remote transfers.
     * @param offset Starting byte offset.
     * @param count Maximum number of bytes in the inspected window.
     * @return Ordered list of `(offset, bytes)` slices present locally.
     */
    [[nodiscard]] std::vector<std::pair<off64_t, std::string>> peekData(off64_t offset,
                                                                        off64_t count) const;

    /**
     * @brief Expose a zero-copy view of `[offset, offset + count)` under a shared `_mutex_buffer`
     * lock so the buffer cannot be reallocated during @p use.
     * @param offset Starting byte offset in this file.
     * @param count Number of bytes required (must fit within the allocated buffer).
     * @param use Callback invoked once with the data pointer (or nullptr when @p count is 0);
     * must not mutate the bytes or resize this file's buffer.
     */
    void useData(off64_t offset, off64_t count, const std::function<void(char *data)> &use) const;

    /**
     * @brief Set the logical file size tracked independently of locally buffered sectors.
     * @param size New logical file size in bytes.
     */
    void setRealFileSize(off64_t size);

    /** @brief Clear all sectors, reset the logical file size to zero, and mark modified. */
    void truncate();

    /** @brief Mark that at least one write or creation has occurred. */
    void registerFirstWrite();

    /**
     * @brief Atomically claim the first write to this file.
     * @return True for the single caller that transitioned `_first_write` from true to false.
     */
    [[nodiscard]] bool claimFirstWrite();

    /**
     * @brief Atomically claim creation of this file on first write and establish its home node.
     *
     * Marks creation timestamps, calls `home_node_service->claimHome()`, and either registers the
     * entry in its parent directory (if this server becomes home) or notifies the remote home via
     * `create()`.
     *
     * @param tid Client thread ID making the first write, or -1 if triggered by another server.
     * @return True if this call won the first-write claim.
     */
    [[nodiscard]] bool claimCreation(int tid);

    /**
     * @brief Increase the tracked directory-entry count and notify data waiters.
     * @param count Amount by which to increment the directory-entry count.
     */
    void incrementDirectoryFileCount(unsigned int count = 1);

    /**
     * @brief Remove the fixed-size `linux_dirent64` entry named @p name from this directory.
     * @param name Filename to remove from the directory listing.
     * @return True if a matching entry was found and removed.
     */
    bool removeDirectoryEntry(const std::string &name);

    /**
     * @brief Check whether this directory currently lists an entry named @p name.
     * @param name Filename to look up in the directory listing.
     * @return True if an entry with name @p name is present.
     */
    [[nodiscard]] bool hasDirectoryEntry(const std::string &name) const;

    /**
     * @brief Return a snapshot of open `(tid, fd)` pairs associated with this file.
     * @return Copy of `_threads_fd`.
     */
    [[nodiscard]] std::vector<std::pair<int, int>> getFds() const;

    /**
     * @brief Get the current allocated logical size of the backing buffer.
     * @return Backing buffer capacity in bytes, or 0 if not allocated.
     */
    [[nodiscard]] off64_t getBufSize() const;

    /**
     * @brief Get the logical file size tracked in `_real_file_size`.
     * @return Logical file size in bytes.
     */
    [[nodiscard]] off64_t getRealFileSize() const;

    /**
     * @brief Get the end offset of the furthest locally stored sector.
     * @return End offset of the last sector in bytes, or 0 if no sectors exist.
     */
    [[nodiscard]] off64_t getFileSize() const;

    /**
     * @brief Get the furthest locally stored sector end while synchronized with `_mutex`.
     * @return End offset of the last stored sector in bytes, or 0 if empty.
     */
    [[nodiscard]] off64_t getStoredSize() const;

    /**
     * @brief Get the current number of entries recorded in this directory.
     * @return Current directory-entry count from `CommitTracker`.
     */
    [[nodiscard]] unsigned int getCurrentDirectoryFileCount() const;

    /**
     * @brief Get the expected number of entries in this directory.
     * @return Target directory-entry count (including `"."` and `".."` when configured).
     */
    [[nodiscard]] unsigned int getDirectoryExpectedFileCount() const;

    /**
     * @brief Return a snapshot of all locally stored `[start, end)` sectors.
     * @return Copy of sectors ordered by starting offset.
     */
    [[nodiscard]] std::vector<std::pair<off64_t, off64_t>> getSectors() const;

    /**
     * @brief Find the end offset of the sector containing (or ending at) @p offset.
     * @param offset Byte position to check.
     * @return End offset of the sector, or `CAPIO_SECTOR_NOT_FOUND` if in a hole.
     */
    [[nodiscard]] off64_t getSectorEnd(off64_t offset) const;

    /**
     * @brief Find the first data byte at or after @p offset (`SEEK_DATA` semantics).
     * @param offset Starting byte offset.
     * @return Offset of the next data byte, or -1 if @p offset is negative or no data exists.
     */
    off64_t seekData(off64_t offset) const;

    /**
     * @brief Find the first hole at or after @p offset (`SEEK_HOLE` semantics).
     * @param offset Starting byte offset.
     * @return Offset of the next hole (or EOF), or -1 if @p offset is negative, empty, or past EOF.
     */
    [[nodiscard]] off64_t seekHole(off64_t offset) const;
};

#endif // CAPIO_SERVER_STORAGE_FILE_FILE_HPP

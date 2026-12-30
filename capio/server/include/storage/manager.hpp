/**
 * @file manager.hpp
 * @brief In-memory file registry and descriptor coordinator for the CAPIO server.
 */

#ifndef CAPIO_STORAGE_MANAGER_HPP
#define CAPIO_STORAGE_MANAGER_HPP
#include <filesystem>
#include <mutex>
#include <optional>

#include "dto.hpp"
#include "fd/table.hpp"
#include "file/file.hpp"
#include "file/guard.hpp"
#include "utils/shared_mutex.hpp"

#include <unordered_map>
#include <vector>

/**
 * @brief Manages the in-memory file registry and client file descriptors for the memory variant.
 *
 * `StorageManager` owns the virtual-path-to-`CapioFile` registry (`_storage`, protected by
 * `_mutex_storage`) and serializes directory-listing mutations with `_mutex_directories`, while
 * delegating per-thread `(tid, fd)` mappings and shared offsets to `FdTable` (`_fd_table`).
 * Unlike `FsStorageManager`, which leaves file bytes on disk for the FS streaming variant,
 * `StorageManager` buffers file contents in memory (or via `MappedStorageInterface` for permanent
 * files).
 *
 * Lock ordering: whenever a compound operation holds both the descriptor-table lock and the
 * storage registry lock (`~StorageManager()`, `rename()`, `clone()`), it acquires
 * `_fd_table.lockExclusive()` before locking `_mutex_storage`.
 */
class StorageManager {
    /** @brief Shared/exclusive mutex protecting `_storage`. */
    mutable std::shared_mutex _mutex_storage;

    /**
     * @brief Mutex serializing directory-listing updates across local client requests and remote
     * server directory-entry requests.
     */
    std::mutex _mutex_directories;

    /** @brief Core file registry mapping virtual paths (or nameless keys) to `CapioFile` objects.
     */
    std::unordered_map<std::string, CapioFile> _storage;

    /** @brief Per-thread descriptor mappings and shared file offsets. */
    FdTable _fd_table;

    /**
     * @brief Kind of directory entry appended by `addDirectoryEntry()`.
     *
     * - `REGULAR_ENTRY`: regular file or subdirectory entry.
     * - `DOT_ENTRY`: current-directory entry (`"."`).
     * - `DOT_DOT_ENTRY`: parent-directory entry (`".."`).
     */
    typedef enum { REGULAR_ENTRY = 0, DOT_ENTRY = 1, DOT_DOT_ENTRY = 2 } ManagerDirEntryType;

    /**
     * @brief Append a directory entry to a directory's `CapioFile` buffer if not already listed.
     *
     * Determines the Linux `d_type` via registry lookup, constructs the `linux_dirent64` record
     * through `DirectoryEntryFormatter::make()`, appends it under `_mutex_directories`, registers
     * @p dir as produced by @p tid, and commits @p dir if its `ON_N_FILES` threshold is met.
     *
     * @param tid Thread ID performing the operation (or -1 for remote directory entries).
     * @param file_path Virtual path of the entry being added.
     * @param dir Virtual path of the parent directory receiving the entry.
     * @param type Kind of directory entry (`REGULAR_ENTRY`, `DOT_ENTRY`, or `DOT_DOT_ENTRY`).
     */
    void addDirectoryEntry(int tid, const std::filesystem::path &file_path, const std::string &dir,
                           ManagerDirEntryType type);

    /**
     * @brief Register a descriptor on the `CapioFile` at @p path without touching `_fd_table`.
     * @param tid Thread ID opening or inheriting the descriptor.
     * @param fd File descriptor number.
     * @param path Virtual path of the file in `_storage`.
     * @param register_open Whether to increment the file's open counter via `CapioFile::open()`.
     * @pre The caller holds `_mutex_storage` exclusively.
     */
    void _addNewFdToStorage(pid_t tid, int fd, const std::filesystem::path &path,
                            bool register_open);

    /**
     * @brief Insert a `CapioFile` for @p path if absent, reading CAPIO-CL metadata for it.
     *
     * Shared implementation for `addFile()` and `addDirectory()`. Overrides @p init_size with
     * `CAPIO_DEFAULT_DIR_INITIAL_SIZE` when CAPIO-CL declares more than one expected directory
     * entry for @p path.
     *
     * @param path Virtual path of the file or directory.
     * @param is_dir True for a directory, false for a regular file.
     * @param init_size Initial buffer size in bytes.
     * @return Reference to the newly inserted or existing `CapioFile`.
     */
    CapioFile &_add(const std::filesystem::path &path, bool is_dir, size_t init_size);

  public:
    /** @brief Construct and assign the global `storage_manager` server instance. */
    static void make();

    /** @brief Construct a `StorageManager` instance and log initialization completion. */
    StorageManager();

    /**
     * @brief Destroy the `StorageManager` instance.
     *
     * Acquires `_fd_table.lockExclusive()` before `_mutex_storage`, detaches all remaining open
     * file descriptors from their `CapioFile` objects, and logs teardown completion.
     */
    ~StorageManager();

    /**
     * @brief Look up a `CapioFile` by virtual path without terminating if absent.
     * @param path Virtual path of the file to retrieve.
     * @return Optional reference to the `CapioFile`, or `std::nullopt` if not present locally.
     */
    std::optional<std::reference_wrapper<CapioFile>>
    tryGet(const std::filesystem::path &path) const;

    /**
     * @brief Atomically look up @p path and construct an RAII `CapioFileGuard` under shared lock.
     *
     * Keeps the `CapioFile` and its condition variables alive after `_mutex_storage` is released,
     * preventing races with concurrent file removal. Separate from `ThreadManager` waiter threads.
     * Callers must call `CapioFileGuard::reset()` immediately after the wait finishes—before
     * another storage lookup or client/server reply—and re-resolve the path instead of using a
     * raw `CapioFile &` afterward.
     *
     * @param path Virtual path of the file.
     * @return Active `CapioFileGuard` if @p path exists locally, or `std::nullopt` otherwise.
     */
    [[nodiscard]] std::optional<CapioFileGuard>
    createFileGuard(const std::filesystem::path &path) const;

    /**
     * @brief Generate a unique internal registry key that no virtual path can collide with.
     *
     * All virtual paths start with `'/'`; nameless keys use the `"left:<counter>"` prefix for
     * unlinked or renamed-out files that still have open descriptors.
     *
     * @return Unique nameless key string.
     */
    static std::string namelessKey();

    /**
     * @brief Resolve @p path locally or create a local proxy entry if another server holds it.
     *
     * Returns the local `CapioFile` if present; otherwise queries `home_node_service` (optionally
     * asking peer servers when @p ask_servers is true) and creates a local placeholder via
     * `addFile()` if a home server is found.
     *
     * @param path Virtual path of the file.
     * @param ask_servers True to query peer servers if the home node is not yet cached locally.
     * @return Optional reference to the resolved `CapioFile`, or `std::nullopt` if unknown.
     */
    std::optional<std::reference_wrapper<CapioFile>> resolve(const std::filesystem::path &path,
                                                             bool ask_servers = true);

    /**
     * @brief Retrieve a `CapioFile` by virtual path, terminating the server if absent.
     *
     * Calls `ERR_EXIT` if @p path is not present in local storage; use `tryGet()` when absence is
     * expected.
     *
     * @param path Virtual path of the file to retrieve.
     * @return Reference to the associated `CapioFile`.
     */
    CapioFile &get(const std::filesystem::path &path) const;

    /**
     * @brief Retrieve the `CapioFile` associated with a thread ID and file descriptor.
     *
     * Delegates to `FdTable::get()`, terminating the server via `ERR_EXIT` if `(pid, fd)` is not
     * open.
     *
     * @param pid Thread ID of the calling client.
     * @param fd File descriptor number.
     * @return Reference to the associated `CapioFile`.
     */
    CapioFile &get(pid_t pid, int fd) const;

    /**
     * @brief Get the virtual path associated with a thread ID and file descriptor.
     * @param tid Thread ID.
     * @param fd File descriptor number.
     * @return Constant reference to the virtual path, or an empty path if unknown.
     */
    const std::filesystem::path &getPath(int tid, int fd) const;

    /**
     * @brief List all open file descriptors tracked for a single thread.
     * @param tid Thread ID.
     * @return Vector of open descriptor numbers in unspecified order.
     */
    std::vector<int> getFileDescriptors(pid_t tid) const;

    /**
     * @brief List all open file descriptors grouped by thread ID.
     * @return Map from thread ID to open descriptor numbers in unspecified order.
     */
    std::unordered_map<pid_t, std::vector<int>> getFileDescriptors() const;

    /**
     * @brief Set the shared file offset for an open descriptor.
     * @param tid Thread ID.
     * @param fd File descriptor number.
     * @param offset New offset in bytes.
     * @return Updated file offset.
     */
    off64_t setFileOffset(pid_t tid, int fd, off64_t offset) const;

    /**
     * @brief Get the current shared file offset for an open descriptor.
     * @param tid Thread ID.
     * @param fd File descriptor number.
     * @return Current file offset in bytes.
     */
    off64_t getFileOffset(pid_t tid, int fd) const;

    /**
     * @brief Rename a file across both `FdTable` and `_storage`.
     *
     * Acquires `_fd_table.lockExclusive()` before `_mutex_storage`, updates matching descriptor
     * paths, extracts and re-keys the `_storage` node, and updates `CapioFile::setPath()`.
     *
     * @param oldpath Current virtual path or registry key.
     * @param newpath New virtual path or nameless key.
     */
    void rename(const std::filesystem::path &oldpath, const std::filesystem::path &newpath);

    /**
     * @brief Insert a regular-file `CapioFile` into `_storage` unless @p path already exists.
     * @param path Virtual path of the file.
     * @param init_size Initial buffer size in bytes.
     * @return Reference to the newly created or existing `CapioFile`.
     */
    CapioFile &addFile(const std::filesystem::path &path, size_t init_size);

    /**
     * @brief Insert a regular-file `CapioFile` using `initialFileSize(path)` unless already
     * present.
     * @param path Virtual path of the file.
     * @return Reference to the newly created or existing `CapioFile`.
     */
    CapioFile &addFile(const std::filesystem::path &path);

    /**
     * @brief Insert a directory `CapioFile` into `_storage` unless @p path already exists.
     *
     * Unlike `createDirectory()`, neither writes `"."`/`".."` entries nor registers the directory
     * in its parent.
     *
     * @param path Virtual path of the directory.
     * @return Reference to the newly created or existing directory `CapioFile`.
     */
    CapioFile &addDirectory(const std::filesystem::path &path);

    /**
     * @brief Query CAPIO-CL for the configured initial buffer size of @p path.
     * @param path Virtual path of the file.
     * @return Initial buffer size in bytes.
     */
    static size_t initialFileSize(const std::filesystem::path &path);

    /**
     * @brief Duplicate an open file descriptor, sharing its `CapioFile` and file offset.
     * @param tid Thread ID owning both descriptors.
     * @param old_fd Existing descriptor number.
     * @param new_fd New descriptor number.
     */
    void dup(pid_t tid, int old_fd, int new_fd);

    /**
     * @brief Clone all open file descriptors from @p parent_tid to @p child_tid.
     *
     * Used when a client forks or clones. Acquires `_fd_table.lockExclusive()` before
     * `_mutex_storage`, copies each descriptor's path and current offset without incrementing the
     * file's open count, and registers `(child_tid, fd)` on each `CapioFile`.
     *
     * @param parent_tid Thread ID of the parent process or thread.
     * @param child_tid Thread ID of the child process or thread.
     */
    void clone(pid_t parent_tid, pid_t child_tid);

    /**
     * @brief List all virtual paths (and nameless keys) currently held in `_storage`.
     * @return Vector of stored paths in unspecified order.
     */
    std::vector<std::filesystem::path> getPaths() const;

    /** @brief Compatibility alias for `DTO::FileInfo`. */
    using FileInfo = DTO::FileInfo;

    /** @brief Compatibility alias for `DTO::FileBytes`. */
    using FileBytes = DTO::FileBytes;

    /**
     * @brief Return immutable metadata snapshots for stored files matching @p prefix.
     *
     * Executes without waiting on remote transfers so inspection queries never stall clients.
     *
     * @param prefix Virtual path prefix filter.
     * @param limit Maximum number of entries to return.
     * @return Pair of lexicographically ordered `DTO::FileInfo` entries and a boolean indicating
     * whether additional matching files were truncated by @p limit.
     */
    std::pair<std::vector<DTO::FileInfo>, bool> files(const std::string &prefix,
                                                      size_t limit) const;

    /**
     * @brief Snapshot locally available bytes of @p path within `[offset, offset + count)`.
     *
     * Never blocks on remote transfers or in-progress writes.
     *
     * @param path Virtual path of the file.
     * @param offset Starting byte offset.
     * @param count Maximum number of bytes in the window.
     * @return `DTO::FileBytes` snapshot, or `std::nullopt` if @p path is not held locally.
     * @throws std::runtime_error If @p path refers to a directory.
     */
    std::optional<DTO::FileBytes> peek(const std::string &path, off64_t offset,
                                       off64_t count) const;

    /**
     * @brief Detach all open descriptors referencing @p path and erase the entry from `_storage`.
     *
     * Detaches descriptors under `_fd_table.lockExclusive()`, then erases the entry under
     * `_mutex_storage` (invoking `~CapioFile()`).
     *
     * @param path Virtual path (or nameless key) of the file to remove.
     */
    void remove(const std::filesystem::path &path);

    /**
     * @brief Remove a single `(tid, fd)` descriptor mapping from `FdTable` and its `CapioFile`.
     *
     * Does not decrement `CommitTracker`'s open counter (call `CapioFile::close()` separately).
     *
     * @param tid Thread ID owning the descriptor.
     * @param fd File descriptor number to remove.
     */
    void removeFromTid(pid_t tid, int fd);

    /**
     * @brief Register a newly opened descriptor `(tid, fd)` for the file at @p path.
     *
     * Increments the file's open count and records `(tid, fd)` on the `CapioFile` under
     * `_mutex_storage`, then adds the descriptor and initial @p offset to `FdTable`.
     *
     * @param tid Thread ID opening the file.
     * @param fd File descriptor number.
     * @param path Virtual path of the opened file.
     * @param offset Initial file offset in bytes (typically 0).
     */
    void addFileToTid(pid_t tid, int fd, const std::filesystem::path &path, off64_t offset);

    /**
     * @brief Create and initialize a directory in `StorageManager` if not already present locally.
     *
     * Adds the directory `CapioFile`, establishes its home node (`"/"` stays local to every
     * server), registers it in its parent directory, and writes `"."` and `".."` entries.
     *
     * @param tid Thread ID performing the operation.
     * @param path Virtual path of the directory to create.
     * @return `0` if the directory was created, or `1` if it already existed locally.
     */
    off64_t createDirectory(pid_t tid, const std::filesystem::path &path);

    /**
     * @brief Ensure the parent directory of @p file_path lists an entry for @p file_path.
     *
     * Idempotent: calling again for an already-listed name does not duplicate the entry. If the
     * parent directory's home is another server, creates a local stand-in directory entry and
     * forwards `CAPIO_SERVER_REQUEST_DIRECTORY_ENTRY_ADD` to that home. Because every server owns
     * `"/"`, entries added to `"/"` are broadcast to all peer servers.
     *
     * @param tid Thread ID performing the operation.
     * @param file_path Virtual path of the file or directory to list in its parent.
     */
    void updateDirectory(pid_t tid, const std::filesystem::path &file_path);

    /**
     * @brief Remove @p file_path from its parent directory's listing locally or at the parent's
     * home.
     *
     * Forwards `CAPIO_SERVER_REQUEST_DIRECTORY_ENTRY_REMOVE` when the parent directory is owned by
     * another server, broadcasts removal to all peers when the parent is `"/"`, and removes the
     * local entry.
     *
     * @param file_path Virtual path of the removed file or directory.
     */
    void removeFromDirectory(const std::filesystem::path &file_path);

    /**
     * @brief Remove @p file_path from the local parent directory listing without notifying peers.
     *
     * Used when handling remote `CAPIO_SERVER_REQUEST_DIRECTORY_ENTRY_REMOVE` requests or location
     * forgets, in contrast to `removeFromDirectory()`.
     *
     * @param file_path Virtual path of the entry to remove locally.
     */
    void removeLocalDirectoryEntry(const std::filesystem::path &file_path);

    /**
     * @brief Add an entry for a remotely created file to its local parent directory.
     *
     * Handles `CAPIO_SERVER_REQUEST_DIRECTORY_ENTRY_ADD`. Ignored if this server does not hold
     * the parent directory.
     *
     * @param file_path Virtual path of the remotely created file or directory.
     */
    void addRemoteDirectoryEntry(const std::filesystem::path &file_path);
};

#endif // CAPIO_STORAGE_MANAGER_HPP

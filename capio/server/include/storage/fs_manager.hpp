/**
 * @file fs_manager.hpp
 * @brief File-system streaming variant commit, rename, and directory-listing manager.
 */

#ifndef CAPIO_SERVER_STORAGE_FS_MANAGER_HPP
#define CAPIO_SERVER_STORAGE_FS_MANAGER_HPP

#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <sys/types.h>

#include "common/dirent.hpp"
#include "fd/fs_table.hpp"

/**
 * @brief Manages commit coordination and directory listings for the FS streaming variant
 * (`libcapio_posix_fs.so`).
 *
 * Unlike `StorageManager`, files in the FS variant live directly on the underlying file system
 * under `fs_root()`, so `FsStorageManager` holds no byte buffers. Instead it tracks per-path close
 * counts, failed closes, `on_n_files` directory creation progress, and incremental directory
 * listings, delegating `(pid, fd) -> virtual path` mappings to `FsFdTable`. CAPIO-CL stores rules
 * and distributed commit state, while `ClientManager` tracks producer ownership.
 *
 * Non-static methods are serialized on the server request thread—so `_fd_table` and the tracking
 * maps need no internal mutex—except for `_listings`, which is shared with background listing
 * waiter threads under `_listings_mutex`.
 */
class FsStorageManager {
    /**
     * @brief Successful producer close counts per virtual path.
     *
     * Tracked for every file regardless of its current commit rule because a subsequent rename may
     * move it to a name governed by an `on_close` rule.
     */
    std::unordered_map<std::string, long> _close_counts;

    /** @brief Map from virtual path to the errno of a failed close; prevents future commits. */
    std::unordered_map<std::string, int> _failed_closes;

    /** @brief Lock-free `(pid, fd)` to virtual-path table for FS-variant descriptors. */
    FsFdTable _fd_table;

    /** @brief Creation progress for an `on_n_files` directory prior to its commitment. */
    struct NewEntries {
        std::unordered_set<std::string> names; ///< Distinct child filenames created by producers.
        bool committed = false;                ///< True once the directory has been committed.
    };
    /** @brief Per-directory entry tracking for `on_n_files` commit rules. */
    std::unordered_map<std::string, NewEntries> _new_entries;

    /**
     * @brief Monotonically growing directory listing snapshot for an open `(pid, fd)` descriptor.
     *
     * Used for `on_n_files` directories in `no_update` mode so entry offsets stay stable across
     * incremental `getdents` calls; erased once read to EOF after commitment.
     */
    struct Listing {
        std::vector<linux_dirent64> entries;   ///< Ordered `linux_dirent64` records seen so far.
        std::unordered_set<std::string> names; ///< Set of entry names already appended to entries.
    };
    /** @brief Active incremental directory listings indexed by `(pid, fd)`. */
    std::map<std::pair<pid_t, int>, Listing> _listings;
    /** @brief Protects `_listings` between the request thread and listing waiter threads. */
    std::mutex _listings_mutex;

    /**
     * @brief Apply an `on_close` rule for @p n_closes closes of @p path without blocking.
     *
     * Commits directly when the threshold is `<= 1`; otherwise spawns a `ThreadManager` task to
     * coordinate distributed close counting with peer nodes.
     *
     * @param path Virtual path of the closed file.
     * @param n_closes Number of successful closes to apply.
     */
    void applyOnClose(const std::filesystem::path &path, long n_closes);

    /**
     * @brief Increment `_close_counts` for @p path and apply any `on_close` rule.
     * @param path Virtual path of the closed file.
     */
    void countClose(const std::filesystem::path &path);

    /**
     * @brief Erase all tracked history at or below @p path (closes, entries, fds, and producers).
     * @param path Virtual file or directory prefix whose state is forgotten.
     */
    void forgetHistory(const std::string &path);

    /**
     * @brief Relocate all tracked history at or below @p from to the corresponding paths under @p
     * to.
     * @param from Old virtual path prefix.
     * @param to New virtual path prefix.
     */
    void moveHistory(const std::string &from, const std::string &to);

    /**
     * @brief Background waiter routine serving a client `getdents` on an `on_n_files` directory.
     * @param tid Client thread ID awaiting the listing reply.
     * @param key `(pid, fd)` key identifying the open directory stream.
     * @param path Virtual path of the directory.
     * @param offset Requested byte offset in the virtual listing.
     * @param count Maximum number of bytes to return.
     * @param as_it_grows True in `no_update` (firable) mode to stream entries before commitment;
     * false in `update` mode to wait for commitment before delegating to the kernel.
     */
    void serveListing(pid_t tid, std::pair<pid_t, int> key, const std::string &path, off64_t offset,
                      off64_t count, bool as_it_grows);

    /**
     * @brief Refresh the incremental listing for @p key from disk and slice records into @p
     * records.
     * @param key `(pid, fd)` key identifying the open directory stream.
     * @param path Virtual path of the directory.
     * @param offset Requested byte offset in the listing.
     * @param count Maximum number of bytes to return.
     * @param committed True if the directory is already committed.
     * @param records Output vector receiving the sliced `linux_dirent64` records.
     * @return True if @p records is ready to send (including EOF after commit); false if no new
     * entries are available yet and the directory is not yet committed.
     */
    bool nextEntries(std::pair<pid_t, int> key, const std::string &path, off64_t offset,
                     off64_t count, bool committed, std::vector<linux_dirent64> &records);

  public:
    /** @brief Construct and assign the global `fs_storage_manager` server instance. */
    static void make();

    /**
     * @brief Construct an `FsStorageManager`, initializing `fs_root()` if `capio.root` is set.
     */
    FsStorageManager();

    /** @brief Destroy the `FsStorageManager` and log teardown completion. */
    ~FsStorageManager();

    /**
     * @brief Check whether @p tid is a producer of @p path (via CAPIO-CL config or runtime state).
     * @param tid Client thread ID.
     * @param path Virtual path of the file or directory.
     * @return True if @p tid produces @p path.
     */
    [[nodiscard]] static bool isProducer(pid_t tid, const std::filesystem::path &path);

    /**
     * @brief Check whether @p tid should wait for a missing @p path to be created.
     *
     * When a CAPIO-CL configuration is loaded, only declared consumers wait so probes for optional
     * files return `ENOENT`. Without a configuration, every non-producer waits. Excluded paths
     * never wait.
     *
     * @param tid Client thread ID.
     * @param path Virtual path of the missing file or directory.
     * @return True if @p tid must block until @p path is created.
     */
    [[nodiscard]] static bool waitsForCreation(pid_t tid, const std::filesystem::path &path);

    /**
     * @brief Check whether @p path is governed by CAPIO-CL rules (directly or via a glob).
     *
     * Returns true for every path when no configuration is loaded. Avoids `Engine::contains()`,
     * which creates empty entries on lookup, by checking for declared producers or consumers.
     *
     * @param path Virtual path to check.
     * @return True if @p path is declared in the configuration (or no configuration is active).
     */
    [[nodiscard]] static bool isDeclared(const std::filesystem::path &path);

    /**
     * @brief Mark @p path committed in CAPIO-CL unless a previous close of it failed.
     *
     * Never blocks on the request thread: only emits the commit notification.
     *
     * @param path Virtual path to commit.
     */
    void commit(const std::filesystem::path &path);

    /**
     * @brief Record that process @p pid holds descriptor @p fd for @p path.
     *
     * Replaces any stale mapping for `(pid, fd)` (e.g., if closed via an unhandled syscall).
     *
     * @param pid Process ID owning the descriptor.
     * @param fd File descriptor number.
     * @param path Virtual path of the file or directory.
     */
    void addFileToPid(pid_t pid, int fd, const std::filesystem::path &path);

    /**
     * @brief Record that process @p pid duplicated @p old_fd onto @p new_fd.
     * @param pid Process ID owning both descriptors.
     * @param old_fd Existing descriptor number.
     * @param new_fd Duplicated descriptor number.
     */
    void dup(pid_t pid, int old_fd, int new_fd);

    /**
     * @brief Look up the virtual path associated with descriptor @p fd of process @p pid.
     * @param pid Process ID owning the descriptor.
     * @param fd File descriptor number.
     * @return Virtual path, or an empty string if unknown.
     */
    [[nodiscard]] std::string getPath(pid_t pid, int fd) const;

    /**
     * @brief Check whether `(pid, fd)` is tracked by the FS streaming variant.
     *
     * Because only the FS variant sends `CAPIO_REQUEST_CREATE_FS`, this distinguishes FS-variant
     * descriptors from memory-variant descriptors on `close`, `dup`, and `getdents`.
     *
     * @param pid Process ID owning the descriptor.
     * @param fd File descriptor number.
     * @return True if `(pid, fd)` belongs to the FS variant.
     */
    [[nodiscard]] bool ownsDescriptor(pid_t pid, int fd) const;

    /**
     * @brief Handle closing descriptor @p fd of process @p pid by thread @p tid.
     *
     * Drops any active directory listing for `(pid, fd)`, removes the descriptor from `FsFdTable`,
     * and dispatches to `closeFailed()` when @p error is non-zero or `closed(tid, path)` on
     * success.
     *
     * @param tid Thread ID performing the close.
     * @param pid Process ID owning the descriptor.
     * @param fd Closed file descriptor number.
     * @param error Errno reported by the kernel close, or `0` on success.
     */
    void closed(pid_t tid, pid_t pid, int fd, int error);

    /**
     * @brief Record a successful close of @p path by @p tid and apply `on_close` rules if producer.
     * @param tid Thread ID performing the close.
     * @param path Virtual path of the closed file.
     */
    void closed(pid_t tid, const std::filesystem::path &path);

    /**
     * @brief Record a failed close of @p path so this server never commits lost data.
     * @param tid Thread ID whose close failed.
     * @param path Virtual path of the file.
     * @param error Non-zero errno from the failed close.
     */
    void closeFailed(pid_t tid, const std::filesystem::path &path, int error);

    /**
     * @brief Update tracked state after thread @p tid renames @p from to @p to.
     *
     * Forgets any overwritten destination history, moves or forgets source history depending on
     * whether the rename crosses `CAPIO_DIR`, notes new directory entries for `on_n_files`
     * parents, updates producer ownership, and applies `on_close` rules under the new names.
     *
     * @param tid Thread ID that performed the rename.
     * @param from Old path (virtual when @p from_capio is true).
     * @param from_capio True if @p from lies inside `CAPIO_DIR`.
     * @param to New path (virtual when @p to_capio is true).
     * @param to_capio True if @p to lies inside `CAPIO_DIR`.
     */
    void rename(pid_t tid, const std::string &from, bool from_capio, const std::string &to,
                bool to_capio);

    /**
     * @brief Record that a producer created @p path and commit its `on_n_files` parent if full.
     *
     * Ensures `on_n_files` directories commit even when no consumer is actively listing them.
     *
     * @param path Virtual path of the newly created file or subdirectory.
     */
    void noteNewEntry(const std::filesystem::path &path);

    /**
     * @brief Serve a directory listing (`getdents`) for thread @p tid on `(pid, fd)`.
     *
     * Replies immediately with `KERNEL_LISTS_MARKER` unless the caller is a consumer of an
     * `on_n_files` directory; in that case spawns a `ThreadManager` waiter (`serveListing()`) so
     * the request thread never blocks.
     *
     * @param tid Client thread ID requesting directory entries.
     * @param pid Process ID owning descriptor @p fd.
     * @param fd Directory file descriptor number.
     * @param offset Requested byte offset in the directory stream (`0` resets any cached listing).
     * @param count Maximum number of bytes to return.
     */
    void list(pid_t tid, pid_t pid, int fd, off64_t offset, off64_t count);

    /**
     * @brief Block with polling backoff until @p path exists on disk under `fs_root()`.
     * @param path Virtual path to wait for.
     */
    void waitForCreation(const std::filesystem::path &path) const;

    /**
     * @brief Check whether the first @p end_of_read bytes of a firable file are readable on disk.
     * @param path Virtual path of the file.
     * @param end_of_read Required minimum file size in bytes.
     * @return Current on-disk file size if @p path is firable and at least @p end_of_read bytes
     * long; `std::nullopt` otherwise.
     */
    [[nodiscard]] static std::optional<off64_t> readable(const std::filesystem::path &path,
                                                         off64_t end_of_read);

    /**
     * @brief Block with polling backoff until @p end_of_read bytes of @p path are readable or
     * @p path is committed.
     * @param path Virtual path of the file.
     * @param end_of_read Required minimum byte offset to read up to.
     * @return Current on-disk size once readable, or `-1` if @p path was committed with fewer
     * bytes.
     */
    [[nodiscard]] off64_t waitForData(const std::filesystem::path &path, off64_t end_of_read) const;

    /**
     * @brief Block until @p path exists on disk and satisfies read-consent rules.
     *
     * Returns immediately once @p path exists if it is an undeclared path or a directory without
     * an `on_n_files` rule; otherwise waits until @p path is firable or committed (for `on_n_files`
     * directories, until it contains its expected N entries or is committed).
     *
     * @param path Virtual path to wait on.
     * @return `1` if read consent is permanently granted from now on, or `0` for undeclared paths
     * and non-`on_n_files` directories.
     */
    [[nodiscard]] off64_t waitForConsent(const std::filesystem::path &path) const;
};

#endif // CAPIO_SERVER_STORAGE_FS_MANAGER_HPP

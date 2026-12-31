/**
 * @file file_descriptor_table.hpp
 * @brief Process-wide table of CAPIO-tracked descriptors (`FileObject` and other
 * `DescriptorObject` subclasses) with fork synchronization and exec snapshot support.
 */
#ifndef CAPIO_POSIX_UTILS_FILE_DESCRIPTOR_TABLE_HPP
#define CAPIO_POSIX_UTILS_FILE_DESCRIPTOR_TABLE_HPP

#include <climits>
#include <functional>
#include <memory>
#include <optional>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <sys/types.h>

#include "common/platform.hpp"
#include "utils/descriptor_object.hpp"
#include "utils/file_object.hpp"

/**
 * @brief Process-wide table of CAPIO descriptors: open files (`FileObject`) with their paths,
 * offsets, sizes, status flags, and close-on-exec state, together with other tracked
 * `DescriptorObject` instances (such as `CapioRing`).
 *
 * All threads in a process share one `FileDescriptorTable`, owned by `ProcessState` and exposed
 * through `fd_table`. Every public method acquires the table's internal `std::shared_mutex`
 * (shared for reads, exclusive for mutations); callers never lock it directly. Because the lock is
 * non-recursive, code holding it—including callbacks passed to `close()` and `closeRange()`—must
 * not re-enter `FileDescriptorTable` or invoke CAPIO-intercepted system calls.
 * `protectAcrossFork()` acquires the lock across `fork()` so the child observes a consistent table
 * and receives a fresh unlocked mutex.
 *
 * Because the kernel may immediately reuse a closed descriptor number in another thread while the
 * server still tracks descriptors by number, `close()` and `closeRange()` invoke their `announce`
 * callbacks while holding the exclusive table lock, serializing server close notifications ahead of
 * any concurrent `add()` or `dup()` reusing the same descriptor number.
 *
 * File-specific handlers (`read`, `write`, `lseek`, `fstat`, ...) check `isFile()` so non-file
 * descriptors pass through to the kernel; descriptor-level operations (`close`, `close_range`,
 * `dup`, `fcntl`) check `contains()` or `object()`. File-only getters (`path`, `offset`, `size`,
 * `sharesOffset`) throw `std::out_of_range` if a descriptor is missing or is not a `FileObject`
 * (check `isFile()` first or use `findPath()`); descriptor-level getters (`flags`, `cloexec`) throw
 * only if the descriptor is not in the table.
 *
 * Across `execve(2)`, process memory is replaced while open descriptors survive. Before `exec`,
 * `createSnapshot()` serializes open `FileObject` entries into a `/dev/shm` snapshot file via
 * `Kernel` calls; the replacement image reconstructs its table via `FileDescriptorTable(long tid)`.
 */
class FileDescriptorTable final {
    /// @brief Descriptor number mapped to its `DescriptorObject` (`FileObject`, `CapioRing`, ...).
    std::unordered_map<int, std::shared_ptr<DescriptorObject>> _descriptors;
    /// @brief Normalized CAPIO path mapped to its open descriptor numbers.
    std::unordered_map<std::string, std::unordered_set<int>> _paths;
    std::vector<int> _closed_by_exec; ///< Descriptors present in the exec snapshot with `cloexec`.

    /// @brief Header at the start of an `exec` descriptor snapshot in `/dev/shm`.
    struct SnapshotHeader {
        size_t count; ///< Number of `SnapshotEntry` records following this header.
    };

    /// @brief Serialized `FileObject` record stored in an `exec` descriptor snapshot.
    struct SnapshotEntry {
        int fd;              ///< Descriptor number.
        int copy_of;         ///< First entry index sharing this offset (`dup`), or own index.
        off64_t offset;      ///< File offset at the time of `exec`.
        off64_t size;        ///< File size recorded when the descriptor was opened.
        int flags;           ///< Status flags and access mode (`F_GETFL`).
        bool cloexec;        ///< Whether the descriptor was marked close-on-exec.
        char path[PATH_MAX]; ///< NUL-terminated normalized CAPIO path.
    };

    /**
     * @brief Build the `/dev/shm` snapshot file path for a process.
     *
     * @param tid Thread/process identifier of the process calling `exec`.
     * @return Full path to the snapshot file (`SHM_SNAPSHOT_PREFIX` + @p tid).
     */
    static std::string snapshotPath(long tid);

    /**
     * @brief Compute the serialized byte size of a snapshot holding @p count entries.
     *
     * @param count Number of `SnapshotEntry` records.
     * @return Total size in bytes (`sizeof(SnapshotHeader) + count * sizeof(SnapshotEntry)`).
     */
    static size_t snapshotLength(size_t count);

    /**
     * @brief Memory-map an open snapshot file via `Kernel::mmap()`.
     *
     * @param fd File descriptor of the snapshot file.
     * @param length Number of bytes to map.
     * @param protection Memory protection flags (`PROT_READ` or `PROT_READ | PROT_WRITE`).
     * @return Pointer to the mapped region, or `nullptr` if `Kernel::mmap()` fails.
     */
    static void *mapSnapshot(long fd, size_t length, int protection);

    /**
     * @brief Unlink a snapshot file via `Kernel::unlinkAt()`.
     *
     * @param path Path of the snapshot file to remove.
     */
    static void removeSnapshot(const std::string &path);

    /**
     * @brief Return the process-wide `std::shared_mutex` protecting descriptor table operations.
     *
     * Function-local static so it is initialized on first use even before library constructors run.
     *
     * @return Reference to the table mutex.
     */
    static std::shared_mutex &mutex();

    /**
     * @brief Remove @p fd from `_descriptors` and (if it is a `FileObject`) from `_paths`.
     *
     * Caller must hold `mutex()` exclusively.
     *
     * @param fd Descriptor number to remove.
     */
    void _remove(int fd);

    /**
     * @brief Look up @p fd as a `FileObject` with `mutex()` already held by the caller.
     *
     * @param fd Descriptor number to look up.
     * @return Shared pointer to the descriptor's `FileObject`.
     * @throws std::out_of_range If @p fd is not in the table or is not a `FileObject`.
     */
    [[nodiscard]] std::shared_ptr<FileObject> _file(int fd) const;

  public:
    /// @brief Construct an empty descriptor table.
    FileDescriptorTable() = default;

    /**
     * @brief Construct the table from an `exec` snapshot previously created for process @p tid.
     *
     * Reads and immediately unlinks the `/dev/shm` snapshot if present, restoring surviving
     * `FileObject` descriptors (and their `dup` offset-sharing links) with `cloexec = false`.
     * Descriptors marked `cloexec` in the snapshot are not restored and are instead recorded in
     * `closedByExec()`. Leaves the table empty if no snapshot exists or if it cannot be mapped.
     *
     * @param tid Thread/process identifier used to locate the snapshot file.
     */
    explicit FileDescriptorTable(long tid);

    /**
     * @brief Return the descriptors that were present in the `exec` snapshot with `FD_CLOEXEC` set.
     *
     * Used during library initialization after `exec` to notify the server that those descriptors
     * were closed by the kernel.
     *
     * @return Vector of descriptor numbers closed by `exec`.
     */
    [[nodiscard]] const std::vector<int> &closedByExec() const { return _closed_by_exec; }

    /**
     * @brief Serialize open `FileObject` entries into a `/dev/shm` snapshot before `exec`.
     *
     * Replaces any stale snapshot for @p tid (e.g. from a previous failed `exec`), or removes any
     * stale snapshot and writes nothing if no `FileObject` is open. Non-file `DescriptorObject`
     * entries (such as `CapioRing`) are skipped. Preserves shared-offset relationships across `dup`
     * copies and takes a shared table lock so the snapshot reflects a consistent point in time.
     *
     * @param tid Thread/process identifier of the process about to `exec`.
     */
    void createSnapshot(long tid) const;

    /**
     * @brief Register `pthread_atfork` handlers so the table lock stays consistent across `fork()`.
     *
     * Acquires `mutex()` exclusively in the parent before `fork()`, releases it in the parent
     * afterward, and in the child placement-reconstructs `mutex()` and calls
     * `fd_table->afterFork()`. Call once during initialization before spawning threads.
     */
    static void protectAcrossFork();

    /**
     * @brief Record @p path in the table even without an open descriptor (e.g. after `mkdir`).
     *
     * @param path Normalized CAPIO path to register.
     */
    void addPath(const std::string &path);

    /**
     * @brief Register a CAPIO file descriptor, replacing any existing entry for @p fd.
     *
     * @param fd Descriptor number.
     * @param path Normalized CAPIO path of the opened file or directory.
     * @param offset Initial file offset.
     * @param size File size when opened.
     * @param flags Status flags and access mode (`F_GETFL`).
     * @param cloexec Whether the descriptor is marked close-on-exec.
     */
    void add(int fd, const std::string &path, off64_t offset, off64_t size, int flags,
             bool cloexec);

    /**
     * @brief Register a non-file `DescriptorObject` (such as a `CapioRing`), replacing any
     * existing entry for @p fd.
     *
     * Assigns @p fd and @p cloexec on @p object before storing it.
     *
     * @param fd Descriptor number.
     * @param object Descriptor object to store.
     * @param cloexec Whether the descriptor is marked close-on-exec (defaults to `true`).
     */
    void addObject(int fd, std::shared_ptr<DescriptorObject> object, bool cloexec = true);

    /**
     * @brief Retrieve the `DescriptorObject` associated with @p fd.
     *
     * @param fd Descriptor number to look up.
     * @return Shared pointer to the object, or `nullptr` if @p fd is not in the table.
     */
    [[nodiscard]] std::shared_ptr<DescriptorObject> object(int fd) const;

    /**
     * @brief Check whether @p fd is tracked and refers to a CAPIO file (`FileObject`).
     *
     * @param fd Descriptor number to check.
     * @return `true` if @p fd is in the table and is a `FileObject`, `false` otherwise.
     */
    [[nodiscard]] bool isFile(int fd) const;

    /**
     * @brief Notify all stored `DescriptorObject` entries after `fork()` in the child process.
     *
     * Calls `DescriptorObject::afterFork()` on each entry without locking (the child is
     * single-threaded and `mutex()` was just reset by `protectAcrossFork()`).
     */
    void afterFork();

    /**
     * @brief Duplicate @p old_fd onto @p new_fd, replacing any existing entry at @p new_fd.
     *
     * Uses `DescriptorObject::duplicate()` so shared state (such as a `FileObject`'s offset or a
     * `CapioRing`'s mapping) is shared between the two descriptors.
     *
     * @param old_fd Existing descriptor number to duplicate.
     * @param new_fd Target descriptor number for the duplicate.
     * @param cloexec Close-on-exec flag for @p new_fd.
     * @throws std::out_of_range If @p old_fd is not in the table.
     */
    void dup(int old_fd, int new_fd, bool cloexec);

    /**
     * @brief Remove @p fd from the table without closing it in the kernel.
     *
     * Does nothing if @p fd is not present.
     *
     * @param fd Descriptor number to forget.
     */
    void remove(int fd);

    /**
     * @brief Forget @p fd, close it via `Kernel::close()`, and optionally announce the result.
     *
     * Removes @p fd unconditionally (Linux frees the descriptor number even if `close(2)` returns
     * an I/O error) and invokes @p announce while still holding the exclusive lock so no other
     * thread can reuse @p fd before the server is notified.
     *
     * @param fd Descriptor number to close.
     * @param announce Optional callback receiving the return value of `Kernel::close()`; must not
     * call back into `FileDescriptorTable`.
     * @return Return value of `Kernel::close()`: `0` on success or negated errno on failure.
     */
    long close(int fd, const std::function<void(long result)> &announce = {});

    /**
     * @brief Execute `Kernel::closeRange()` and mirror its effect in the table under the lock.
     *
     * If `Kernel::closeRange()` fails, the table is unchanged and @p announce is not called.
     * Otherwise, tracked descriptors in `[first, last]` are marked `cloexec` when
     * `CLOSE_RANGE_CLOEXEC` is set in @p flags, or removed with @p announce invoked for each
     * removed descriptor before releasing the exclusive lock.
     *
     * @param first Lower bound of the descriptor range (inclusive).
     * @param last Upper bound of the descriptor range (inclusive).
     * @param flags `CLOSE_RANGE_*` flags passed to `close_range(2)`.
     * @param announce Optional callback invoked for each removed descriptor (only when
     * `CLOSE_RANGE_CLOEXEC` is not set); must not call back into `FileDescriptorTable`.
     * @return Return value of `Kernel::closeRange()`: `0` on success or negated errno on failure.
     */
    long closeRange(unsigned first, unsigned last, unsigned flags,
                    const std::function<void(int fd)> &announce = {});

    /**
     * @brief Forget @p path and all descendants under it, along with their open descriptors.
     *
     * @param path Normalized CAPIO file or directory path to remove.
     */
    void removePath(const std::string &path);

    /**
     * @brief Update tracked paths and open `FileObject` entries for a rename from @p old_path to
     * @p new_path (including all descendants if @p old_path is a directory).
     *
     * If @p new_path already has open descriptors (renaming over an open file), both descriptor
     * sets are merged under @p new_path.
     *
     * @param old_path Original normalized CAPIO path.
     * @param new_path Destination normalized CAPIO path.
     */
    void renamePath(const std::string &old_path, const std::string &new_path);

    /**
     * @brief Check whether @p fd is present in the table (file or other `DescriptorObject`).
     *
     * @param fd Descriptor number to check.
     * @return `true` if @p fd is tracked, `false` otherwise.
     */
    [[nodiscard]] bool contains(int fd) const;

    /**
     * @brief Check whether @p path is registered in the table.
     *
     * @param path Normalized CAPIO path to check.
     * @return `true` if @p path is known to the table, `false` otherwise.
     */
    [[nodiscard]] bool containsPath(const std::string &path) const;

    /**
     * @brief Return a snapshot of all descriptor numbers currently tracked in the table.
     *
     * Includes both `FileObject` and non-file `DescriptorObject` descriptors.
     *
     * @return Vector of tracked descriptor numbers.
     */
    [[nodiscard]] std::vector<int> fds() const;

    /**
     * @brief Return a copy of the path of an open CAPIO file descriptor.
     *
     * Returns by value because another thread may close or rename @p fd concurrently.
     *
     * @param fd Descriptor number of a CAPIO file.
     * @return Normalized CAPIO path of @p fd.
     * @throws std::out_of_range If @p fd is not in the table or is not a `FileObject`.
     */
    [[nodiscard]] std::string path(int fd) const;

    /**
     * @brief Look up the path of @p fd if it is a tracked `FileObject`.
     *
     * @param fd Descriptor number to look up.
     * @return Normalized CAPIO path, or `std::nullopt` if @p fd is missing or not a file.
     */
    [[nodiscard]] std::optional<std::string> findPath(int fd) const;

    /**
     * @brief Return the current file offset of CAPIO file descriptor @p fd.
     *
     * @param fd Descriptor number of a CAPIO file.
     * @return Current byte offset.
     * @throws std::out_of_range If @p fd is not in the table or is not a `FileObject`.
     */
    [[nodiscard]] off64_t offset(int fd) const;

    /**
     * @brief Update the shared file offset of CAPIO file descriptor @p fd.
     *
     * @param fd Descriptor number of a CAPIO file.
     * @param offset New byte offset.
     * @throws std::out_of_range If @p fd is not in the table or is not a `FileObject`.
     */
    void setOffset(int fd, off64_t offset);

    /**
     * @brief Check whether @p fd and @p other share their underlying open-file offset (`dup`).
     *
     * @param fd First CAPIO file descriptor.
     * @param other Second CAPIO file descriptor.
     * @return `true` if both descriptors refer to the same shared offset, `false` otherwise.
     * @throws std::out_of_range If either descriptor is not in the table or is not a `FileObject`.
     */
    [[nodiscard]] bool sharesOffset(int fd, int other) const;

    /**
     * @brief Return the file size recorded when @p fd was opened.
     *
     * @param fd Descriptor number of a CAPIO file.
     * @return Initial file size in bytes.
     * @throws std::out_of_range If @p fd is not in the table or is not a `FileObject`.
     */
    [[nodiscard]] off64_t size(int fd) const;

    /**
     * @brief Return the status flags and access mode of descriptor @p fd.
     *
     * @param fd Tracked descriptor number.
     * @return Status flags and access mode bitmask (`F_GETFL`).
     * @throws std::out_of_range If @p fd is not in the table.
     */
    [[nodiscard]] int flags(int fd) const;

    /**
     * @brief Update the status flags and access mode of descriptor @p fd.
     *
     * @param fd Tracked descriptor number.
     * @param flags New status flags and access mode bitmask.
     * @throws std::out_of_range If @p fd is not in the table.
     */
    void setFlags(int fd, int flags);

    /**
     * @brief Return whether descriptor @p fd is marked close-on-exec.
     *
     * @param fd Tracked descriptor number.
     * @return `true` if `FD_CLOEXEC` is set, `false` otherwise.
     * @throws std::out_of_range If @p fd is not in the table.
     */
    [[nodiscard]] bool cloexec(int fd) const;

    /**
     * @brief Update the close-on-exec flag of descriptor @p fd.
     *
     * @param fd Tracked descriptor number.
     * @param cloexec `true` to mark @p fd close-on-exec, `false` otherwise.
     * @throws std::out_of_range If @p fd is not in the table.
     */
    void setCloexec(int fd, bool cloexec);
};

/**
 * @brief Process-wide pointer to the CAPIO descriptor table.
 *
 * Points to the `FileDescriptorTable` owned by `process_state`; assigned explicitly when
 * `ProcessState` is constructed.
 */
inline FileDescriptorTable *fd_table = nullptr;

#endif // CAPIO_POSIX_UTILS_FILE_DESCRIPTOR_TABLE_HPP

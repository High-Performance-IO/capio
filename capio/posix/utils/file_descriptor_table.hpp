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

#include "utils/descriptor_object.hpp"
#include "utils/file_object.hpp"

/**
 * @brief The CAPIO files of a process: which descriptors are open on which paths, with their
 * offset, size, flags and close-on-exec, and the other objects. Implemented in
 * src/file_descriptor_table.cpp.
 *
 * The threads of a process share their descriptors, so every method takes the lock of the table,
 * shared to read and exclusive to change it: the callers never lock. The lock is not recursive, so
 * a method holding it neither calls another one nor makes a system call that CAPIO handles, whose
 * handler would use the table. fork takes it (see protectAcrossFork), so that the child gets a
 * whole table and a free lock.
 *
 * The server knows a descriptor by its number, which the kernel gives to another thread once it is
 * closed. So close and closeRange tell the server while they hold the lock, and add and dup take
 * it: a thread that gets the number adds it, then tells the server, after the close of what had
 * the number before.
 *
 * A descriptor stands for a DescriptorObject: a CAPIO file (FileObject), or something else that
 * CAPIO serves (e.g. an io_uring ring), which has no path, no data and no entry of the server (the
 * server ignores a descriptor it does not know). Every descriptor is in the table, so that close,
 * close_range, dup, fork and exec treat it alike, and contains is true for it. Whoever needs to
 * tell the two apart asks isFile.
 *
 * The getters of one file (path, offset, size) throw std::out_of_range if the descriptor is not in
 * the table, or is not a file: check with isFile first, or use findPath. What every object has
 * (flags, close-on-exec) throws only if the descriptor is not in the table.
 *
 * The handlers of the calls on files (read, write, lseek, fstat, ...) start with isFile, so that
 * the others (e.g. a ring) go to the kernel; close, dup, fcntl and the like use contains.
 *
 * execve replaces the memory of the process, table included, but keeps its descriptors. So before
 * an exec the table writes a snapshot of itself to /dev/shm (createSnapshot), and the program
 * after it builds its table from that snapshot (FileDescriptorTable(tid)).
 */
class FileDescriptorTable final {
    std::unordered_map<int, std::shared_ptr<DescriptorObject>> _descriptors;
    std::unordered_map<std::string, std::unordered_set<int>> _paths; ///< path -> its descriptors
    std::vector<int> _closed_by_exec; ///< in the snapshot, but closed by the exec (close-on-exec)

    /*
     * The snapshot: a file in /dev/shm, named after the process that execs, holding the number of
     * descriptors, then one entry for each. Its system calls go to the kernel through
     * syscall_no_intercept, as CAPIO would handle them otherwise, and its handlers use the table.
     */

    /// @brief The start of a snapshot
    struct SnapshotHeader {
        size_t count; ///< the number of entries that follow
    };

    /// @brief A descriptor in a snapshot
    struct SnapshotEntry {
        int fd;
        int copy_of; ///< the first entry that shares its offset (dup): its own index if none
        off64_t offset;
        off64_t size;
        int flags;
        bool cloexec;
        char path[PATH_MAX];
    };

    /**
     * @param tid the process that execs
     * @return the path of its snapshot
     */
    static std::string snapshotPath(long tid);

    /**
     * @param count a number of descriptors
     * @return the bytes of a snapshot of that many
     */
    static size_t snapshotLength(size_t count);

    /**
     * mmap of a snapshot.
     *
     * @param fd the descriptor of the snapshot
     * @param length the bytes to map
     * @param protection PROT_READ, or PROT_READ | PROT_WRITE
     * @return the mapping, nullptr if it fails
     */
    static void *mapSnapshot(long fd, size_t length, int protection);

    /**
     * Unlink a snapshot.
     *
     * @param path the path of the snapshot
     */
    static void removeSnapshot(const std::string &path);

    /// @brief The lock of the tables: one, as a process has one table of descriptors
    static std::shared_mutex &mutex();

    void _remove(int fd);

    /**
     * @param fd a descriptor
     * @return its file, with the lock held by the caller
     * @throws std::out_of_range if @p fd is not in the table, or is not a file
     */
    [[nodiscard]] std::shared_ptr<FileObject> _file(int fd) const;

  public:
    FileDescriptorTable() = default;

    /**
     * @brief The table of the program that process @p tid has execed: the one in the snapshot that
     * it wrote before the exec, without the descriptors that the exec closed
     * (close-on-exec), which closedByExec lists. The snapshot is removed. Empty if there is none: a
     * program that did not start with an exec, or whose previous program had no CAPIO file open.
     */
    explicit FileDescriptorTable(long tid);

    /// @brief The descriptors of the snapshot that the exec closed (close-on-exec): see the
    /// constructor from a snapshot
    [[nodiscard]] const std::vector<int> &closedByExec() const { return _closed_by_exec; }

    /**
     * @brief Write the table to a snapshot for the program that process @p tid is about to exec. It
     * replaces any snapshot of @p tid left by an exec that failed. Nothing is written if the table
     * is empty, or if the snapshot cannot be made: the next program then starts with no CAPIO file.
     * Written under the lock, so that it is the table of one moment.
     */
    void createSnapshot(long tid) const;

    /// @brief Lock the tables across fork(): the child gets a free lock, whatever its other threads
    /// were doing. Call once, before there are threads.
    static void protectAcrossFork();

    /// @brief Know @p path, also with no descriptor open on it (e.g. a directory made by mkdir)
    void addPath(const std::string &path);

    /// @brief Add the descriptor @p fd of @p path, in place of what @p fd was
    void add(int fd, const std::string &path, off64_t offset, off64_t size, int flags,
             bool cloexec);

    /// @brief Add the descriptor @p fd of @p object, which is not a file, in place of what @p fd
    /// was. The object is given its number, and @p cloexec is whether it closes on exec
    void addObject(int fd, std::shared_ptr<DescriptorObject> object, bool cloexec = true);

    /// @brief The object of @p fd, or nullptr if @p fd is not in the table
    [[nodiscard]] std::shared_ptr<DescriptorObject> object(int fd) const;

    /// @brief Whether @p fd is in the table and is a CAPIO file, not another object
    [[nodiscard]] bool isFile(int fd) const;

    /// @brief In the child of a fork, tell the objects (see DescriptorObject::afterFork). The lock
    /// of the table is free there: the child has one thread.
    void afterFork();

    /// @brief Make @p new_fd a copy of @p old_fd, in place of what @p new_fd was: its object says
    /// what the copy shares (see DescriptorObject::duplicate)
    void dup(int old_fd, int new_fd, bool cloexec);

    /// @brief Forget the descriptor @p fd, if it is in the table
    void remove(int fd);

    /**
     * @brief Close the descriptor @p fd in the kernel and forget it. It is forgotten also if the
     * close fails: Linux frees the number anyway, except for a number that is not open (EBADF).
     * @param fd
     * @param announce called with what close(2) returned, to tell the server, before another thread
     * can add the number again. It must not use the table.
     * @return what close(2) returned: 0, or -errno
     */
    long close(int fd, const std::function<void(long result)> &announce = {});

    /**
     * @brief close_range(2) in the kernel, and the same in the table: the descriptors from @p first
     * to @p last are forgotten, or, with CLOSE_RANGE_CLOEXEC in @p flags, made close-on-exec.
     * @param first
     * @param last
     * @param flags
     * @param announce called with each descriptor forgotten, once the call worked, before another
     * thread can add it again. It must not use the table.
     * @return what close_range(2) returned: 0, or -errno
     */
    long closeRange(unsigned first, unsigned last, unsigned flags,
                    const std::function<void(int fd)> &announce = {});

    /// @brief Forget @p path, and everything inside it if it is a directory, including the open
    /// descriptors
    void removePath(const std::string &path);

    /// @brief Rename @p old_path to @p new_path, together with everything inside it if it is a
    /// directory and the descriptors open on all of them
    void renamePath(const std::string &old_path, const std::string &new_path);

    /// @brief Whether @p fd is in the table: a CAPIO file, or another object
    [[nodiscard]] bool contains(int fd) const;

    [[nodiscard]] bool containsPath(const std::string &path) const;

    /// @brief All the descriptors in the table, those of objects that are not files too
    [[nodiscard]] std::vector<int> fds() const;

    /// @return a copy: another thread may close @p fd meanwhile
    [[nodiscard]] std::string path(int fd) const;

    /// @brief The path of @p fd, if it is in the table and is a file
    [[nodiscard]] std::optional<std::string> findPath(int fd) const;

    [[nodiscard]] off64_t offset(int fd) const;

    void setOffset(int fd, off64_t offset);

    /// @brief Whether @p fd and @p other are copies of each other, that share their offset
    [[nodiscard]] bool sharesOffset(int fd, int other) const;

    [[nodiscard]] off64_t size(int fd) const;

    [[nodiscard]] int flags(int fd) const;

    void setFlags(int fd, int flags);

    [[nodiscard]] bool cloexec(int fd) const;

    void setCloexec(int fd, bool cloexec);
};

/// @brief The CAPIO files of the process. It points into the ProcessState that owns them: set by
/// who makes it.
inline FileDescriptorTable *fd_table = nullptr;

#endif // CAPIO_POSIX_UTILS_FILE_DESCRIPTOR_TABLE_HPP

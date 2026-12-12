#ifndef CAPIO_POSIX_UTILS_FILE_DESCRIPTOR_TABLE_HPP
#define CAPIO_POSIX_UTILS_FILE_DESCRIPTOR_TABLE_HPP

#include <functional>
#include <memory>
#include <optional>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <sys/types.h>

/**
 * @brief What a descriptor stands for when it is not a CAPIO file, and CAPIO still serves it (e.g.
 * an io_uring ring): the table keeps it with the descriptor, so that close, close_range, dup and
 * fork treat the descriptor as they do for a CAPIO file.
 */
class DescriptorObject {
  public:
    virtual ~DescriptorObject() = default;

    /// @brief Called in the child of a fork, where the threads that held the locks of the object
    /// are gone
    virtual void afterFork() {}
};

/**
 * @brief The CAPIO files of a process: which descriptors are open on which paths, with their
 * offset, size, flags and close-on-exec. Implemented in src/file_descriptor_table.cpp.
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
 * A descriptor can also stand for a DescriptorObject, with no path and no server: contains is false
 * for it, as it is not a CAPIO file, and tracked is true. close, closeRange, remove and dup treat
 * it as a file, but never tell the server (announce is called for files only).
 *
 * The getters of one descriptor (path, offset, ...) throw std::out_of_range if it is not in the
 * table: check with contains first, or use findPath.
 *
 * execve replaces the memory of the process, table included, but keeps its descriptors. So before
 * an exec the table writes a snapshot of itself to /dev/shm (createSnapshot), and the program
 * after it builds its table from that snapshot (FileDescriptorTable(tid)).
 */
class FileDescriptorTable final {
    struct Descriptor {
        std::string path;
        std::shared_ptr<off64_t> offset; ///< shared by the copies of a descriptor (dup)
        off64_t size;
        int flags;
        bool cloexec;
    };

    std::unordered_map<int, Descriptor> _descriptors;
    std::unordered_map<std::string, std::unordered_set<int>> _paths; ///< path -> its descriptors
    std::unordered_map<int, std::shared_ptr<DescriptorObject>> _objects; ///< no path, no server
    std::vector<int> _closed_by_exec; ///< in the snapshot, but closed by the exec (close-on-exec)

    /// @brief The lock of the tables: one, as a process has one table of descriptors
    static std::shared_mutex &mutex();

    void _remove(int fd);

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

    /// @brief Add the descriptor @p fd of @p object, in place of what @p fd was
    void addObject(int fd, std::shared_ptr<DescriptorObject> object);

    /// @brief The object of @p fd, or nullptr if @p fd is not the descriptor of one
    [[nodiscard]] std::shared_ptr<DescriptorObject> object(int fd) const;

    /// @brief Whether the table knows @p fd: a CAPIO file (contains), or an object such as a ring
    [[nodiscard]] bool tracked(int fd) const;

    /// @brief Whether an object has a descriptor from @p first to @p last, both included
    [[nodiscard]] bool hasObjectBetween(unsigned first, unsigned last) const;

    /// @brief In the child of a fork, tell the objects (see DescriptorObject::afterFork). The lock
    /// of the table is free there: the child has one thread.
    void afterFork();

    /// @brief Make @p new_fd a copy of @p old_fd, sharing its offset (a file) or its object, in
    /// place of what @p new_fd was
    void dup(int old_fd, int new_fd, bool cloexec);

    /// @brief Forget the descriptor @p fd, a file or an object, if it is in the table
    void remove(int fd);

    /**
     * @brief Close the descriptor @p fd in the kernel and forget it. It is forgotten also if the
     * close fails: Linux frees the number anyway, except for a number that is not open (EBADF).
     * @param fd
     * @param announce called with what close(2) returned, to tell the server, before another thread
     * can add the number again. It must not use the table. Not called for an object.
     * @return what close(2) returned: 0, or -errno
     */
    long close(int fd, const std::function<void(long result)> &announce = {});

    /**
     * @brief close_range(2) in the kernel, and the same in the table: the descriptors from @p first
     * to @p last are forgotten, or, with CLOSE_RANGE_CLOEXEC in @p flags, made close-on-exec.
     * @param first
     * @param last
     * @param flags
     * @param announce called with each file forgotten, once the call worked, before another thread
     * can add it again. It must not use the table.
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

    /// @brief Whether @p fd is a CAPIO file. Not true for an object (see tracked)
    [[nodiscard]] bool contains(int fd) const;

    [[nodiscard]] bool containsPath(const std::string &path) const;

    /// @brief All the CAPIO files in the table, not the objects
    [[nodiscard]] std::vector<int> fds() const;

    /// @return a copy: another thread may close @p fd meanwhile
    [[nodiscard]] std::string path(int fd) const;

    /// @brief The path of @p fd, if it is in the table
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

#endif // CAPIO_POSIX_UTILS_FILE_DESCRIPTOR_TABLE_HPP

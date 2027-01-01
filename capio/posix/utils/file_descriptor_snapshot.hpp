/**
 * @file file_descriptor_snapshot.hpp
 * @brief Exec snapshot file format and `/dev/shm` I/O for `FileDescriptorTable`.
 */
#ifndef CAPIO_POSIX_UTILS_FILE_DESCRIPTOR_SNAPSHOT_HPP
#define CAPIO_POSIX_UTILS_FILE_DESCRIPTOR_SNAPSHOT_HPP

#include <climits>
#include <cstddef>
#include <string>
#include <sys/types.h>

#include "common/platform.hpp"

class FileDescriptorTable;

/**
 * @brief Serializes and restores the open file descriptors of a `FileDescriptorTable` across
 * `execve(2)`.
 *
 * Owns the snapshot file format, validation, memory mapping, and `/dev/shm` I/O. The table keeps
 * its public snapshot constructor and `createSnapshot()` facade, while this class handles the
 * serialization and restoration mechanics. Writing holds the table's shared mutex so its
 * descriptors cannot change while the snapshot is produced.
 */
class FileDescriptorSnapshot final {
    /// @brief Header at the start of an exec descriptor snapshot in `/dev/shm`.
    struct SnapshotHeader {
        size_t count; ///< Number of `SnapshotEntry` records following this header.
    };

    /// @brief Serialized `FileObject` record stored in an exec descriptor snapshot.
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

  public:
    /**
     * @brief Restore a descriptor table from the exec snapshot for @p tid.
     *
     * Reads and immediately unlinks the `/dev/shm` snapshot if present, restoring surviving
     * `FileObject` descriptors (and their `dup` offset-sharing links) with `cloexec = false`.
     * Descriptors marked `cloexec` in the snapshot are not restored and are instead recorded in
     * `FileDescriptorTable::closedByExec()`. Leaves the table empty if no snapshot exists or if it
     * cannot be mapped or validated.
     *
     * @param table Table to populate from the snapshot.
     * @param tid Thread/process identifier used to locate the snapshot file.
     */
    static void read(FileDescriptorTable &table, long tid);

    /**
     * @brief Serialize open `FileObject` entries into a `/dev/shm` snapshot before `exec`.
     *
     * Replaces any stale snapshot for @p tid (for example, from a previous failed `exec`), or
     * removes any stale snapshot and writes nothing if no `FileObject` is open. Non-file
     * `DescriptorObject` entries are skipped. Preserves shared-offset relationships across `dup`
     * copies and takes a shared table lock so the snapshot reflects a consistent point in time.
     *
     * @param table Table whose file descriptors are serialized.
     * @param tid Thread/process identifier of the process about to `exec`.
     */
    static void write(const FileDescriptorTable &table, long tid);
};

#endif // CAPIO_POSIX_UTILS_FILE_DESCRIPTOR_SNAPSHOT_HPP

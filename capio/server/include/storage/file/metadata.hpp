/**
 * @file metadata.hpp
 * @brief Synchronized POSIX struct stat storage for CapioFile.
 */

#ifndef CAPIO_SERVER_STORAGE_FILE_METADATA_HPP
#define CAPIO_SERVER_STORAGE_FILE_METADATA_HPP

#include <mutex>
#include <sys/stat.h>
#include <sys/types.h>

#include "common/platform.hpp"

/**
 * @brief Owns and synchronizes the POSIX metadata (`struct stat`) of a CapioFile.
 *
 * Initializes default file type, permissions (`0755` for directories, `0644` for regular files),
 * server UID/GID, and timestamps. `CapioFile::getStat()` populates `st_size` dynamically from
 * `SectorMap`.
 */
class FileMetadata {
    struct stat _stat;              ///< Stored POSIX kind, permissions, owner, and timestamps.
    mutable std::mutex _mutex_stat; ///< Protects concurrent reads and updates to _stat.

    /**
     * @brief Read the current wall-clock time from `CLOCK_REALTIME`.
     * @return Current real-time timestamp.
     */
    static timespec _now();

    /**
     * @brief Construct default metadata for a newly created file or directory.
     * @param directory True for a directory (`S_IFDIR | 0755`), false for a regular file
     * (`S_IFREG | 0644`).
     * @return Zero-initialized `struct stat` owned by the server UID/GID with current timestamps.
     */
    static struct stat _newStat(bool directory);

  public:
    /**
     * @brief Initialize default POSIX metadata.
     * @param directory Whether the entry represents a directory.
     */
    explicit FileMetadata(bool directory = false);

    /**
     * @brief Replace the stored `struct stat` snapshot.
     * @param statbuf Replacement metadata.
     */
    void store(const struct stat &statbuf);

    /**
     * @brief Return a thread-safe copy of the stored metadata.
     * @return Copy of the stored `struct stat`.
     */
    [[nodiscard]] struct stat stat() const;

    /** @brief Set both `st_mtim` and `st_ctim` to the current time. */
    void markModified();

    /**
     * @brief Update permissions and ownership, leaving unchanged fields untouched.
     *
     * Always advances `st_ctim` to the current time. When @p mode is modified, preserves the
     * existing file-type bits (`S_IFMT`) and applies only the lower permission bits (`07777`).
     *
     * @param mode New permission bits, or `CAPIO_ATTRIBUTE_UNCHANGED`.
     * @param uid New owner UID, or `CAPIO_ATTRIBUTE_UNCHANGED`.
     * @param gid New group GID, or `CAPIO_ATTRIBUTE_UNCHANGED`.
     */
    void setAttributes(mode_t mode, uid_t uid, gid_t gid);

    /** @brief Set `st_atim`, `st_mtim`, and `st_ctim` to the current first-write creation time. */
    void markCreated();
};

#endif // CAPIO_SERVER_STORAGE_FILE_METADATA_HPP

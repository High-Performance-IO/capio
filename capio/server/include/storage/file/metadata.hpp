#ifndef CAPIO_SERVER_STORAGE_FILE_METADATA_HPP
#define CAPIO_SERVER_STORAGE_FILE_METADATA_HPP

#include <mutex>
#include <sys/stat.h>
#include <sys/types.h>

#include "common/platform.hpp"

/** @brief Owns and synchronizes the POSIX metadata of a file. */
class FileMetadata {
    /// @brief Kind, permissions, owner and times.
    struct stat _stat;
    mutable std::mutex _mutex_stat; ///< Mutex to access _stat

    /**
     * @brief Read the current real time.
     * @return The current real time.
     */
    static timespec _now();

    /**
     * @brief Make the metadata of a file nobody has changed.
     * @param directory Whether the file is a directory.
     * @return Default metadata owned by the server user and created now.
     */
    static struct stat _newStat(bool directory);

  public:
    /**
     * @brief Initialize file metadata.
     * @param directory Whether the file is a directory.
     */
    explicit FileMetadata(bool directory = false);

    /**
     * @brief Replace the stored metadata.
     * @param statbuf The new metadata.
     */
    void store(const struct stat &statbuf);

    /** @return A copy of the stored metadata. */
    [[nodiscard]] struct stat stat() const;

    /** @brief Set the modification and change times to now. */
    void markModified();

    /**
     * @brief Set the permissions and owner, leaving unchanged values as they are.
     * @param mode The new permissions, or CAPIO_ATTRIBUTE_UNCHANGED.
     * @param uid The new owner, or CAPIO_ATTRIBUTE_UNCHANGED.
     * @param gid The new group, or CAPIO_ATTRIBUTE_UNCHANGED.
     */
    void setAttributes(mode_t mode, uid_t uid, gid_t gid);

    /** @brief Set all three timestamps to the first-write time. */
    void markCreated();
};

#endif // CAPIO_SERVER_STORAGE_FILE_METADATA_HPP

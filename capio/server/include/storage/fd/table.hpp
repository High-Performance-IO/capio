#ifndef CAPIO_SERVER_STORAGE_FD_TABLE_HPP
#define CAPIO_SERVER_STORAGE_FD_TABLE_HPP

#include <filesystem>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>
#include <vector>

#include <sys/types.h>

#include "common/platform.hpp"

class CapioFile;

/**
 * @brief Maps thread IDs and file descriptors to files and their shared offsets.
 *
 * The table owns descriptor state and its lock. StorageManager owns the path registry and keeps
 * the registry lock when a compound operation also changes that registry.
 */
class FdTable {
    /// @brief One opened descriptor and the file state it shares with its duplicates.
    struct ThreadFileDescriptor {
        CapioFile *_pointer;              ///< the file in the StorageManager registry
        std::shared_ptr<off64_t> _offset; ///< the offset shared by duplicate descriptors
        std::filesystem::path _path;      ///< the path of the opened file
    };

    /// @brief Descriptors of one thread, indexed by file descriptor number.
    using DescriptorMap = std::unordered_map<int, ThreadFileDescriptor>;

    mutable std::shared_mutex _mutex; ///< protects _opened_fd_map

    /// @brief Thread ID to descriptor map; the table does not own the referenced files.
    mutable std::unordered_map<pid_t, DescriptorMap> _opened_fd_map;

    friend class StorageManager;

    /**
     * @brief Get a file without locking; the caller holds _mutex shared or exclusively.
     * @param pid Thread ID of the caller.
     * @param fd File descriptor number.
     * @return The referenced file.
     */
    CapioFile &_get(pid_t pid, int fd) const;

    /**
     * @brief Get a path without locking; the caller holds _mutex shared or exclusively.
     * @param tid Thread ID of the caller.
     * @param fd File descriptor number.
     * @return The path, or a static empty path when the descriptor is unknown.
     */
    const std::filesystem::path &_getPath(pid_t tid, int fd) const;

    /**
     * @brief List one thread's descriptors without locking.
     * @param tid Thread ID whose descriptors are listed.
     * @return Descriptor numbers in unspecified order.
     */
    std::vector<int> _getFileDescriptors(pid_t tid) const;

    /**
     * @brief List every thread's descriptors without locking.
     * @return Descriptor numbers grouped by thread ID, in unspecified order.
     */
    std::unordered_map<pid_t, std::vector<int>> _getFileDescriptors() const;

    /**
     * @brief Set an offset without locking; the caller holds _mutex exclusively.
     * @param tid Thread ID of the descriptor.
     * @param fd File descriptor number.
     * @param offset New shared offset.
     * @return The new offset.
     */
    off64_t _setFileOffset(pid_t tid, int fd, off64_t offset) const;

    /**
     * @brief Get an offset without locking; the caller holds _mutex shared or exclusively.
     * @param tid Thread ID of the descriptor.
     * @param fd File descriptor number.
     * @return The shared offset.
     */
    off64_t _getFileOffset(pid_t tid, int fd) const;

    /**
     * @brief Change descriptor paths without locking; the caller holds _mutex exclusively.
     * @param oldpath Current path.
     * @param newpath New path.
     */
    void _rename(const std::filesystem::path &oldpath, const std::filesystem::path &newpath);

    /**
     * @brief Duplicate a descriptor without locking; the caller holds _mutex exclusively.
     * @param tid Thread ID owning both descriptors.
     * @param old_fd Existing descriptor.
     * @param new_fd New descriptor number.
     */
    void _dup(pid_t tid, int old_fd, int new_fd);

    /**
     * @brief Remove a descriptor without locking; the caller holds _mutex exclusively.
     * @param tid Thread ID owning the descriptor.
     * @param fd File descriptor number.
     */
    void _removeFromTid(pid_t tid, int fd);

    /**
     * @brief Add a mapping without locking; the caller holds _mutex exclusively.
     * @param tid Thread ID owning the descriptor.
     * @param fd File descriptor number.
     * @param path Path of the file.
     * @param file File referenced by the mapping.
     * @param offset Initial shared offset.
     */
    void _add(pid_t tid, int fd, const std::filesystem::path &path, CapioFile *file,
              off64_t offset);

  public:
    /** @brief Create an empty descriptor table. */
    FdTable() = default;

    /**
     * @brief Lock the table exclusively for a compound registry and descriptor operation.
     * @return The held exclusive lock; it unlocks the table on destruction.
     */
    std::unique_lock<std::shared_mutex> lockExclusive();

    /**
     * @brief Get the file associated with a descriptor.
     * @param pid Thread ID of the caller.
     * @param fd File descriptor number.
     * @return The referenced file.
     */
    CapioFile &get(pid_t pid, int fd) const;

    /**
     * @brief Get the path associated with a descriptor.
     * @param tid Thread ID of the caller.
     * @param fd File descriptor number.
     * @return A const reference to the path, or a static empty path if unknown.
     */
    const std::filesystem::path &getPath(pid_t tid, int fd) const;

    /**
     * @brief List the descriptors of one thread.
     * @param tid Thread ID whose descriptors are listed.
     * @return Descriptor numbers in unspecified order.
     */
    std::vector<int> getFileDescriptors(pid_t tid) const;

    /**
     * @brief List every thread's descriptors.
     * @return Descriptor numbers grouped by thread ID, in unspecified order.
     */
    std::unordered_map<pid_t, std::vector<int>> getFileDescriptors() const;

    /**
     * @brief Set the shared offset of a descriptor.
     * @param tid Thread ID of the descriptor.
     * @param fd File descriptor number.
     * @param offset New offset.
     * @return The new offset.
     */
    off64_t setFileOffset(pid_t tid, int fd, off64_t offset) const;

    /**
     * @brief Get the shared offset of a descriptor.
     * @param tid Thread ID of the descriptor.
     * @param fd File descriptor number.
     * @return The current offset.
     */
    off64_t getFileOffset(pid_t tid, int fd) const;

    /**
     * @brief Add a mapping for a file whose open count StorageManager has already registered.
     * @param tid Thread ID owning the descriptor.
     * @param fd File descriptor number.
     * @param path Path of the file.
     * @param file File referenced by the mapping.
     * @param offset Initial shared offset.
     */
    void add(pid_t tid, int fd, const std::filesystem::path &path, CapioFile &file, off64_t offset);

    /**
     * @brief Duplicate a descriptor, sharing its file and offset.
     * @param tid Thread ID owning both descriptors.
     * @param old_fd Existing descriptor.
     * @param new_fd New descriptor number.
     */
    void dup(pid_t tid, int old_fd, int new_fd);

    /**
     * @brief Remove a descriptor and decrement its file's descriptor count.
     * @param tid Thread ID owning the descriptor.
     * @param fd File descriptor number.
     */
    void removeFromTid(pid_t tid, int fd);
};

#endif // CAPIO_SERVER_STORAGE_FD_TABLE_HPP

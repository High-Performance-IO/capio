/**
 * @file table.hpp
 * @brief Thread-safe file-descriptor table for the in-memory StorageManager.
 */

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
 * @brief Maps thread IDs and file descriptors to CapioFile objects and their shared offsets.
 *
 * `FdTable` owns per-thread open descriptor state and its shared/exclusive lock (`_mutex`), while
 * `StorageManager` owns the path-to-`CapioFile` registry (`_storage`) and its lock
 * (`_mutex_storage`). When a compound operation holds both locks, it always acquires
 * `FdTable::lockExclusive()` before locking `_mutex_storage`.
 *
 * The table does not own the `CapioFile` objects; stored pointers refer to entries inside
 * `StorageManager::_storage`.
 */
class FdTable {
    /** @brief One opened descriptor and the file state it shares with its duplicates. */
    struct ThreadFileDescriptor {
        CapioFile *_pointer; ///< Non-owning pointer to the CapioFile in StorageManager.
        std::shared_ptr<off64_t> _offset; ///< File offset shared across duplicated descriptors.
        std::filesystem::path _path;      ///< Virtual path of the opened file.
    };

    /** @brief Open descriptors of a single thread, indexed by file descriptor number. */
    using DescriptorMap = std::unordered_map<int, ThreadFileDescriptor>;

    mutable std::shared_mutex _mutex; ///< Protects _opened_fd_map.

    /** @brief Thread ID to descriptor map; does not own the referenced CapioFile objects. */
    mutable std::unordered_map<pid_t, DescriptorMap> _opened_fd_map;

    friend class StorageManager;

    /**
     * @brief Get the CapioFile for a descriptor without locking.
     *
     * Terminates the server via `ERR_EXIT` if @p fd is not open for @p pid.
     *
     * @param pid Thread ID of the caller.
     * @param fd File descriptor number.
     * @return Reference to the associated CapioFile.
     * @pre The caller holds `_mutex` shared or exclusively.
     */
    CapioFile &_get(pid_t pid, int fd) const;

    /**
     * @brief Get a descriptor's virtual path without locking.
     * @param tid Thread ID of the caller.
     * @param fd File descriptor number.
     * @return Path of the descriptor, or a static empty path when the descriptor is unknown.
     * @pre The caller holds `_mutex` shared or exclusively.
     */
    const std::filesystem::path &_getPath(pid_t tid, int fd) const;

    /**
     * @brief List one thread's open descriptors without locking.
     * @param tid Thread ID whose descriptors are listed.
     * @return Descriptor numbers in unspecified order.
     * @pre The caller holds `_mutex` shared or exclusively.
     */
    std::vector<int> _getFileDescriptors(pid_t tid) const;

    /**
     * @brief List every thread's open descriptors without locking.
     * @return Descriptor numbers grouped by thread ID, in unspecified order.
     * @pre The caller holds `_mutex` shared or exclusively.
     */
    std::unordered_map<pid_t, std::vector<int>> _getFileDescriptors() const;

    /**
     * @brief Set a descriptor's shared offset without locking.
     * @param tid Thread ID of the descriptor.
     * @param fd File descriptor number.
     * @param offset New shared offset in bytes.
     * @return The new offset.
     * @pre The caller holds `_mutex` exclusively.
     */
    off64_t _setFileOffset(pid_t tid, int fd, off64_t offset) const;

    /**
     * @brief Get a descriptor's shared offset without locking.
     * @param tid Thread ID of the descriptor.
     * @param fd File descriptor number.
     * @return The current shared offset in bytes.
     * @pre The caller holds `_mutex` shared or exclusively.
     */
    off64_t _getFileOffset(pid_t tid, int fd) const;

    /**
     * @brief Update the stored path of every descriptor matching @p oldpath without locking.
     * @param oldpath Current virtual path.
     * @param newpath New virtual path.
     * @pre The caller holds `_mutex` exclusively.
     */
    void _rename(const std::filesystem::path &oldpath, const std::filesystem::path &newpath);

    /**
     * @brief Duplicate a descriptor without locking, sharing its file and offset.
     *
     * Also increments the file's open count (`CapioFile::open()`) and registers `(tid, new_fd)`
     * with `CapioFile::addFd()`.
     *
     * @param tid Thread ID owning both descriptors.
     * @param old_fd Existing descriptor number.
     * @param new_fd New descriptor number.
     * @pre The caller holds `_mutex` exclusively.
     */
    void _dup(pid_t tid, int old_fd, int new_fd);

    /**
     * @brief Remove a descriptor mapping without locking.
     *
     * Removes `(tid, fd)` from the referenced `CapioFile`'s descriptor list (`CapioFile::removeFd`)
     * and erases the table entry; does not decrement the file's commit-tracker open count.
     *
     * @param tid Thread ID owning the descriptor.
     * @param fd File descriptor number.
     * @pre The caller holds `_mutex` exclusively.
     */
    void _removeFromTid(pid_t tid, int fd);

    /**
     * @brief Add a descriptor mapping with a fresh shared offset without locking.
     * @param tid Thread ID owning the descriptor.
     * @param fd File descriptor number.
     * @param path Virtual path of the file.
     * @param file Non-owning pointer to the referenced CapioFile.
     * @param offset Initial shared offset in bytes.
     * @pre The caller holds `_mutex` exclusively.
     */
    void _add(pid_t tid, int fd, const std::filesystem::path &path, CapioFile *file,
              off64_t offset);

  public:
    /** @brief Create an empty descriptor table. */
    FdTable() = default;

    /**
     * @brief Lock the table exclusively for a compound descriptor and registry operation.
     *
     * Callers that also lock `StorageManager::_mutex_storage` must acquire this lock first.
     *
     * @return Held exclusive lock that unlocks the table on destruction.
     */
    std::unique_lock<std::shared_mutex> lockExclusive();

    /**
     * @brief Get the CapioFile associated with a descriptor.
     *
     * Terminates the server via `ERR_EXIT` if @p fd is not open for @p pid.
     *
     * @param pid Thread ID of the caller.
     * @param fd File descriptor number.
     * @return Reference to the associated CapioFile.
     */
    CapioFile &get(pid_t pid, int fd) const;

    /**
     * @brief Get the virtual path associated with a descriptor.
     * @param tid Thread ID of the caller.
     * @param fd File descriptor number.
     * @return Constant reference to the path, or a static empty path if unknown.
     */
    const std::filesystem::path &getPath(pid_t tid, int fd) const;

    /**
     * @brief List all open descriptors of a single thread.
     * @param tid Thread ID whose descriptors are listed.
     * @return Descriptor numbers in unspecified order.
     */
    std::vector<int> getFileDescriptors(pid_t tid) const;

    /**
     * @brief List every thread's open descriptors.
     * @return Descriptor numbers grouped by thread ID, in unspecified order.
     */
    std::unordered_map<pid_t, std::vector<int>> getFileDescriptors() const;

    /**
     * @brief Set the shared offset of a descriptor.
     * @param tid Thread ID of the descriptor.
     * @param fd File descriptor number.
     * @param offset New offset in bytes.
     * @return The new offset.
     */
    off64_t setFileOffset(pid_t tid, int fd, off64_t offset) const;

    /**
     * @brief Get the shared offset of a descriptor.
     * @param tid Thread ID of the descriptor.
     * @param fd File descriptor number.
     * @return The current offset in bytes.
     */
    off64_t getFileOffset(pid_t tid, int fd) const;

    /**
     * @brief Add a descriptor mapping for a file already registered in StorageManager.
     * @param tid Thread ID owning the descriptor.
     * @param fd File descriptor number.
     * @param path Virtual path of the file.
     * @param file Referenced CapioFile in StorageManager.
     * @param offset Initial shared offset in bytes.
     */
    void add(pid_t tid, int fd, const std::filesystem::path &path, CapioFile &file, off64_t offset);

    /**
     * @brief Duplicate a descriptor, sharing its CapioFile and offset.
     *
     * Increments the file's open count and registers `(tid, new_fd)` with the file.
     *
     * @param tid Thread ID owning both descriptors.
     * @param old_fd Existing descriptor number.
     * @param new_fd New descriptor number.
     */
    void dup(pid_t tid, int old_fd, int new_fd);

    /**
     * @brief Remove a descriptor mapping and detach `(tid, fd)` from its CapioFile.
     * @param tid Thread ID owning the descriptor.
     * @param fd File descriptor number.
     */
    void removeFromTid(pid_t tid, int fd);
};

#endif // CAPIO_SERVER_STORAGE_FD_TABLE_HPP

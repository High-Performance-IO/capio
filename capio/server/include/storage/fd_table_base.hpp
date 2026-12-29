#ifndef CAPIO_SERVER_STORAGE_FD_TABLE_BASE_HPP
#define CAPIO_SERVER_STORAGE_FD_TABLE_BASE_HPP

#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include <sys/types.h>

/**
 * @brief Owns the process or thread to file-descriptor path mappings shared by storage variants.
 *
 * Derived tables add the state and synchronization required by their variant. The mapping helpers
 * do not lock; the memory variant holds its mutex around every call that uses them.
 */
class FdTableBase {
    /// @brief Descriptors of one process or thread, indexed by file descriptor number.
    using DescriptorMap = std::unordered_map<int, std::filesystem::path>;

    /// @brief Process or thread ID to descriptor path map.
    mutable std::unordered_map<pid_t, DescriptorMap> _opened_fd_map;

  protected:
    /**
     * @brief Get a descriptor path without locking.
     * @param pid Process or thread ID owning the descriptor.
     * @param fd File descriptor number.
     * @return The path, or a static empty path when the descriptor is unknown.
     */
    const std::filesystem::path &_path(pid_t pid, int fd) const;

    /**
     * @brief Get a descriptor path for update without locking.
     * @param pid Process or thread ID owning the descriptor.
     * @param fd File descriptor number.
     * @return The path stored for the descriptor, creating an empty entry if necessary.
     */
    std::filesystem::path &_pathForUpdate(pid_t pid, int fd) const;

    /**
     * @brief Associate a descriptor with a path without locking.
     * @param pid Process or thread ID owning the descriptor.
     * @param fd File descriptor number.
     * @param path Path of the file.
     */
    void _addPath(pid_t pid, int fd, const std::filesystem::path &path);

    /**
     * @brief Copy a descriptor path to another descriptor number without locking.
     * @param pid Process or thread ID owning both descriptors.
     * @param old_fd Existing descriptor.
     * @param new_fd New descriptor number.
     */
    void _dupPath(pid_t pid, int old_fd, int new_fd);

    /**
     * @brief Erase a descriptor path without locking, retaining an empty process entry.
     * @param pid Process or thread ID owning the descriptor.
     * @param fd File descriptor number.
     */
    void _erasePath(pid_t pid, int fd);

    /**
     * @brief Remove a descriptor path without locking.
     * @param pid Process or thread ID owning the descriptor.
     * @param fd File descriptor number.
     * @return The removed path, or nothing when the descriptor is unknown.
     */
    std::optional<std::filesystem::path> _removePath(pid_t pid, int fd);

    /**
     * @brief Check whether a descriptor has a path mapping without locking.
     * @param pid Process or thread ID owning the descriptor.
     * @param fd File descriptor number.
     * @return true when the mapping exists.
     */
    bool _owns(pid_t pid, int fd) const;

    /**
     * @brief Check whether a process or thread has a descriptor map without locking.
     * @param pid Process or thread ID to check.
     * @return true when the process or thread is present in the table.
     */
    bool _hasProcess(pid_t pid) const;

    /**
     * @brief List one process or thread's descriptors without locking.
     * @param pid Process or thread ID whose descriptors are listed.
     * @return Descriptor numbers in unspecified order.
     */
    std::vector<int> _fileDescriptors(pid_t pid) const;

    /**
     * @brief List every process or thread's descriptors without locking.
     * @return Descriptor numbers grouped by process or thread ID, in unspecified order.
     */
    std::unordered_map<pid_t, std::vector<int>> _fileDescriptors() const;

    /**
     * @brief Change descriptor paths without locking.
     * @param oldpath Current path.
     * @param newpath New path.
     */
    void _renamePath(const std::filesystem::path &oldpath, const std::filesystem::path &newpath);

    /**
     * @brief Forget every descriptor whose path is at or below a directory without locking.
     * @param path Directory whose history is forgotten.
     */
    void _forgetAtOrBelow(const std::string &path);

    /**
     * @brief Move every descriptor path at or below one directory without locking.
     * @param from Old directory prefix.
     * @param to New directory prefix.
     */
    void _moveAtOrBelow(const std::string &from, const std::string &to);

  public:
    /** @brief Create an empty descriptor table. */
    FdTableBase() = default;

    /** @brief Destroy the descriptor table. */
    virtual ~FdTableBase() = default;
};

#endif // CAPIO_SERVER_STORAGE_FD_TABLE_BASE_HPP

#ifndef CAPIO_SERVER_STORAGE_FD_FS_TABLE_HPP
#define CAPIO_SERVER_STORAGE_FD_FS_TABLE_HPP

#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>

#include <sys/types.h>

/**
 * @brief Maps process IDs and file descriptors to paths in the file-system variant.
 *
 * FsStorageManager serializes request-thread access, so this table adds no lock of its own. Its
 * operations only manipulate descriptor mappings; commit and listing state stay with the manager.
 */
class FsFdTable {
    /// @brief Descriptors of one process, indexed by file descriptor number.
    using DescriptorMap = std::unordered_map<int, std::string>;

    /// @brief Process ID to descriptor map.
    std::unordered_map<pid_t, DescriptorMap> _opened_fd_map;

  public:
    /** @brief Create an empty file-system descriptor table. */
    FsFdTable() = default;

    /**
     * @brief Associate a descriptor with a path, replacing any previous mapping.
     * @param pid Process ID owning the descriptor.
     * @param fd File descriptor number.
     * @param path Path of the file.
     */
    void add(pid_t pid, int fd, const std::filesystem::path &path);

    /**
     * @brief Copy a descriptor mapping to another descriptor number.
     * @param pid Process ID owning both descriptors.
     * @param old_fd Existing descriptor.
     * @param new_fd New descriptor number.
     */
    void dup(pid_t pid, int old_fd, int new_fd);

    /**
     * @brief Get a descriptor's path.
     * @param pid Process ID owning the descriptor.
     * @param fd File descriptor number.
     * @return The path, or an empty string if the descriptor is unknown.
     */
    [[nodiscard]] std::string getPath(pid_t pid, int fd) const;

    /**
     * @brief Check whether a descriptor belongs to the file-system variant.
     * @param pid Process ID owning the descriptor.
     * @param fd File descriptor number.
     * @return true when the mapping exists.
     */
    [[nodiscard]] bool owns(pid_t pid, int fd) const;

    /**
     * @brief Check whether a process has any descriptor mappings.
     * @param pid Process ID to check.
     * @return true when the process is present in the table.
     */
    [[nodiscard]] bool hasProcess(pid_t pid) const;

    /**
     * @brief Remove a descriptor mapping.
     * @param pid Process ID owning the descriptor.
     * @param fd File descriptor number.
     * @return The removed path, or nothing when the descriptor is unknown.
     */
    std::optional<std::filesystem::path> remove(pid_t pid, int fd);

    /**
     * @brief Forget every descriptor whose path is at or below a directory.
     * @param path Directory whose history is forgotten.
     */
    void forgetAtOrBelow(const std::string &path);

    /**
     * @brief Move every descriptor path at or below one directory to another.
     * @param from Old directory prefix.
     * @param to New directory prefix.
     */
    void moveAtOrBelow(const std::string &from, const std::string &to);
};

#endif // CAPIO_SERVER_STORAGE_FD_FS_TABLE_HPP

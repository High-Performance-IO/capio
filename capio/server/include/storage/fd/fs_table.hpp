/**
 * @file fs_table.hpp
 * @brief Process-scoped file-descriptor table for the FS streaming variant (FsStorageManager).
 */

#ifndef CAPIO_SERVER_STORAGE_FD_FS_TABLE_HPP
#define CAPIO_SERVER_STORAGE_FD_FS_TABLE_HPP

#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>

#include <sys/types.h>

/**
 * @brief Maps process IDs and file descriptors to virtual paths in the file-system variant.
 *
 * Unlike `FdTable` (used by `StorageManager`), `FsFdTable` tracks only `(pid, fd) -> virtual path`
 * because the kernel owns file data and seek offsets on disk. `FsStorageManager` serializes all
 * descriptor mutations on the request thread, so this table needs no internal lock; commit and
 * directory-listing state remain with `FsStorageManager`.
 */
class FsFdTable {
    /** @brief Open descriptors of one process, indexed by file descriptor number. */
    using DescriptorMap = std::unordered_map<int, std::string>;

    /** @brief Process ID to per-process descriptor map. */
    std::unordered_map<pid_t, DescriptorMap> _opened_fd_map;

  public:
    /** @brief Create an empty file-system descriptor table. */
    FsFdTable() = default;

    /**
     * @brief Associate a descriptor with a virtual path, replacing any previous mapping.
     * @param pid Process ID owning the descriptor.
     * @param fd File descriptor number.
     * @param path Virtual path of the file.
     */
    void add(pid_t pid, int fd, const std::filesystem::path &path);

    /**
     * @brief Copy a descriptor mapping to another descriptor number.
     *
     * Does nothing if @p old_fd is unknown or @p old_fd equals @p new_fd.
     *
     * @param pid Process ID owning both descriptors.
     * @param old_fd Existing descriptor number.
     * @param new_fd New descriptor number.
     */
    void dup(pid_t pid, int old_fd, int new_fd);

    /**
     * @brief Get a descriptor's virtual path.
     * @param pid Process ID owning the descriptor.
     * @param fd File descriptor number.
     * @return Virtual path, or an empty string if the descriptor is unknown.
     */
    [[nodiscard]] std::string getPath(pid_t pid, int fd) const;

    /**
     * @brief Check whether a descriptor is tracked by the file-system variant.
     * @param pid Process ID owning the descriptor.
     * @param fd File descriptor number.
     * @return True when the mapping exists.
     */
    [[nodiscard]] bool owns(pid_t pid, int fd) const;

    /**
     * @brief Check whether a process has any tracked descriptor mappings.
     * @param pid Process ID to check.
     * @return True when the process is present in the table.
     */
    [[nodiscard]] bool hasProcess(pid_t pid) const;

    /**
     * @brief Remove a descriptor mapping, pruning the process entry when its last fd is removed.
     * @param pid Process ID owning the descriptor.
     * @param fd File descriptor number.
     * @return Removed virtual path, or std::nullopt when the descriptor is unknown.
     */
    std::optional<std::filesystem::path> remove(pid_t pid, int fd);

    /**
     * @brief Erase every descriptor whose path is equal to or below @p path.
     * @param path Virtual file or directory prefix whose descriptor entries are forgotten.
     */
    void forgetAtOrBelow(const std::string &path);

    /**
     * @brief Rewrite every descriptor path equal to or below @p from so it lives under @p to.
     * @param from Old virtual path prefix.
     * @param to New virtual path prefix.
     */
    void moveAtOrBelow(const std::string &from, const std::string &to);
};

#endif // CAPIO_SERVER_STORAGE_FD_FS_TABLE_HPP

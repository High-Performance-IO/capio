/**
 * @file dto.hpp
 * @brief Immutable inspection DTOs returned by storage managers.
 */

#ifndef CAPIO_SERVER_STORAGE_DTO_HPP
#define CAPIO_SERVER_STORAGE_DTO_HPP

#include <string>
#include <utility>
#include <vector>

#include "common/platform.hpp"

/** @brief Immutable data-transfer objects for non-blocking storage inspection snapshots. */
namespace DTO {

/**
 * @brief Immutable description of a file or directory held by StorageManager.
 *
 * Captured without blocking on ongoing remote transfers so control queries never stall clients.
 */
struct FileInfo {
    std::string path;                      ///< Virtual path of the file inside CAPIO_DIR.
    bool directory;                        ///< True if the entry represents a directory.
    bool committed;                        ///< True if the entry is currently committed.
    off64_t size;                          ///< Logical file size in bytes.
    off64_t stored;                        ///< Total bytes currently stored locally on this server.
    std::vector<std::pair<int, int>> open; ///< Currently open (tid, fd) pairs for this file.
};

/**
 * @brief Immutable snapshot of locally available bytes for a file held by StorageManager.
 *
 * Only populated sectors residing on this server are included; unpopulated holes are omitted.
 */
struct FileBytes {
    off64_t size;                                        ///< Logical file size in bytes.
    std::vector<std::pair<off64_t, std::string>> pieces; ///< Contiguous (offset, bytes) slices.
};

} // namespace DTO

#endif // CAPIO_SERVER_STORAGE_DTO_HPP

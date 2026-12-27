#ifndef CAPIO_SERVER_STORAGE_INSPECTION_HPP
#define CAPIO_SERVER_STORAGE_INSPECTION_HPP

#include <string>
#include <utility>
#include <vector>

#include "common/platform.hpp"

namespace inspection {

/// @brief An immutable description of a file held by a storage manager.
struct FileInfo {
    std::string path;                      ///< its path in CAPIO_DIR
    bool directory;                        ///< whether it is a directory
    bool committed;                        ///< whether it is committed
    off64_t size;                          ///< its logical size
    off64_t stored;                        ///< how many of its bytes this server holds
    std::vector<std::pair<int, int>> open; ///< the (tid, fd) pairs that have it open
};

/// @brief An immutable snapshot of the bytes of a file held by a storage manager.
struct FileBytes {
    off64_t size;                                        ///< the logical size of the file
    std::vector<std::pair<off64_t, std::string>> pieces; ///< its bytes, by offset
};

} // namespace inspection

#endif // CAPIO_SERVER_STORAGE_INSPECTION_HPP

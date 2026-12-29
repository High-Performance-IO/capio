#ifndef CAPIO_SERVER_STORAGE_DTO_FILE_BYTES_HPP
#define CAPIO_SERVER_STORAGE_DTO_FILE_BYTES_HPP

#include <string>
#include <utility>
#include <vector>

#include "common/platform.hpp"

namespace DTO {

/// @brief An immutable snapshot of the bytes of a file held by a storage manager.
struct FileBytes {
    off64_t size;                                        ///< the logical size of the file
    std::vector<std::pair<off64_t, std::string>> pieces; ///< its bytes, by offset
};

} // namespace DTO

#endif // CAPIO_SERVER_STORAGE_DTO_FILE_BYTES_HPP

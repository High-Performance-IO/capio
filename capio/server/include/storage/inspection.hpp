#ifndef CAPIO_SERVER_STORAGE_INSPECTION_HPP
#define CAPIO_SERVER_STORAGE_INSPECTION_HPP

#include "storage/DTO/file_bytes.hpp"
#include "storage/DTO/file_info.hpp"

namespace inspection {

/// @brief Compatibility name for the immutable file inspection DTO.
using FileInfo = DTO::FileInfo;

/// @brief Compatibility name for the immutable file-byte inspection DTO.
using FileBytes = DTO::FileBytes;

} // namespace inspection

#endif // CAPIO_SERVER_STORAGE_INSPECTION_HPP

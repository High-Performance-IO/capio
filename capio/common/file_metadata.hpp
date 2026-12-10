#ifndef CAPIO_COMMON_FILE_METADATA_HPP
#define CAPIO_COMMON_FILE_METADATA_HPP

#include <sys/types.h>

/**
 * What stat reports about a file. On the server CapioFile keeps it, with every field set. It always
 * travels whole: to a client as one reply per field, in the order of FILE_METADATA_FIELDS, and in
 * the same order between servers.
 */
struct FileMetadata {
    /// -1 if there is no such file, or CAPIO_REPLY_EXCLUDED: the other fields then mean nothing
    off64_t size   = 0;
    off64_t is_dir = 0;
    off64_t mode   = 0; ///< permission bits
    off64_t uid    = 0;
    off64_t gid    = 0;
};

inline constexpr off64_t FileMetadata::*FILE_METADATA_FIELDS[] = {
    &FileMetadata::size, &FileMetadata::is_dir, &FileMetadata::mode, &FileMetadata::uid,
    &FileMetadata::gid};

#endif // CAPIO_COMMON_FILE_METADATA_HPP

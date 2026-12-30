/**
 * @file dirent.hpp
 * @brief Definition of the Linux `getdents64` directory entry record shared by client and server.
 */
#ifndef CAPIO_SERVER_UTILS_DATA_STRUCTURE_HPP
#define CAPIO_SERVER_UTILS_DATA_STRUCTURE_HPP

#include <semaphore.h>

#include <atomic>
#include <climits>
#include <string>
#include <vector>

#include <sys/types.h>

#include "common/platform.hpp"

/**
 * @brief Kernel layout of a directory entry returned by `getdents64(2)`.
 *
 * DirectoryEntryFormatter packs variable-length records with this header into directory buffers
 * and streams them back to clients handling `getdents` and `getdents64`.
 */
struct linux_dirent64 {
    ino64_t d_ino;           ///< 64-bit inode number of the directory entry.
    off64_t d_off;           ///< 64-bit byte offset to the next entry in the directory stream.
    unsigned short d_reclen; ///< Total serialized length of this record, in bytes.
    unsigned char d_type;    ///< File type constant (`DT_REG`, `DT_DIR`, etc.).
    char d_name[NAME_MAX];   ///< NUL-terminated entry filename (variable-length on the wire).
};

#endif // CAPIO_SERVER_UTILS_DATA_STRUCTURE_HPP

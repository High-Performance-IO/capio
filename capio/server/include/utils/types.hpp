/**
 * @file types.hpp
 * @brief Shared server-side type aliases and request descriptor structures.
 */
#ifndef CAPIO_SERVER_UTILS_TYPES_HPP
#define CAPIO_SERVER_UTILS_TYPES_HPP

#include <filesystem>
#include <list>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "common/queue.hpp"

/// @brief Map from remote peer node name to the set of virtual file paths sent to it.
typedef std::unordered_map<std::string, std::unordered_set<std::string>> CSFilesSentMap_t;

/// @brief Map from client thread id to per-path writer activity flags.
typedef std::unordered_map<int, std::unordered_map<std::string, bool>> CSWritersMap_t;

/// @brief Map from remote directory path to pending multi-file reply entries awaiting completion.
typedef std::unordered_map<std::string,
                           std::list<std::tuple<const std::filesystem::path, size_t, std::string,
                                                std::vector<std::string> *, Semaphore *>>>
    CSClientsRemotePendingNFilesMap_t;

/// @brief Client request handler function pointer taking the request text after its code.
typedef void (*CSHandler_t)(const char *const);

/**
 * @brief Descriptor for a server-side `copy_file_range` request between two CAPIO files.
 *
 * The server copies bytes directly from the input buffer to the output buffer so data never
 * traverses the client IPC channel. Each request copies at most up to the end of the contiguous
 * input sector at `offset_in`, as a read does, and the client issues follow-up requests for the
 * remainder. File offsets are updated by the client after the copy completes.
 */
struct CSCopyFileRange_t {
    int tid;                        ///< Client thread identifier that requested the copy.
    int fd_in;                      ///< Open client descriptor of the input file.
    int fd_out;                     ///< Open client descriptor of the output file.
    off64_t offset_in;              ///< Byte offset in the input file.
    off64_t offset_out;             ///< Byte offset in the output file.
    off64_t count;                  ///< Maximum number of bytes to copy.
    std::filesystem::path path_in;  ///< Virtual path of the input file.
    std::filesystem::path path_out; ///< Virtual path of the output file.
};

#endif // CAPIO_SERVER_UTILS_TYPES_HPP

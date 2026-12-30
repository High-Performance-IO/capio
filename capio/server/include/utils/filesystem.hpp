/**
 * @file filesystem.hpp
 * @brief Server path utilities for navigating virtual directory hierarchies.
 */
#ifndef CAPIO_SERVER_UTILS_FILESYSTEM_HPP
#define CAPIO_SERVER_UTILS_FILESYSTEM_HPP

#include <filesystem>
#include <unistd.h>

#include "calf/StlLogger.h"
#include "common/path.hpp"

#include "runtime_configuration.hpp"

/**
 * @brief Return the parent directory of an absolute virtual path.
 *
 * Returns `/` for both `/` and direct children such as `/file`, and strips the final path
 * component for deeper paths.
 *
 * @param file_path Absolute virtual path whose parent directory is requested.
 * @return Parent directory path.
 */
inline std::filesystem::path get_parent_dir_path(const std::filesystem::path &file_path) {
    START_LOG(gettid(), "call(file_path=%s)", file_path.c_str());
    if (file_path == file_path.root_path()) {
        return file_path;
    }
    const size_t pos = file_path.native().rfind('/');
    if (pos == std::string::npos) {
        LOG("invalid file_path in get_parent_dir_path");
    }
    if (pos == 0) {
        return file_path.root_path(); // the parent of /f is /
    }
    return {file_path.native().substr(0, pos)};
}

#endif // CAPIO_SERVER_UTILS_FILESYSTEM_HPP

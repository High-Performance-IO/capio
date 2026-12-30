/**
 * @file path.hpp
 * @brief Path hierarchy checks, virtual-path translation, and exclusion predicates shared between
 * the POSIX client libraries and the server.
 */
#ifndef CAPIO_COMMON_PATH_HPP
#define CAPIO_COMMON_PATH_HPP

#include <algorithm>
#include <array>
#include <filesystem>
#include <string>
#include <string_view>

/**
 * @brief Check whether @p path equals @p name or lies inside the directory @p name.
 *
 * Ensures a directory boundary (`'/'`) follows @p name so `/foo_bar` does not match `/foo`.
 *
 * @param path Normalized path to test.
 * @param name Normalized directory or file prefix to match against.
 * @return `true` if @p path is @p name or a descendant of @p name.
 */
inline bool is_at_or_below(const std::string &path, const std::string &name) {
    return path.compare(0, name.size(), name) == 0 &&
           (path.size() == name.size() || path[name.size()] == '/');
}

/**
 * The name of @p path in the virtual file system whose "/" is @p root, e.g. "/d/f" for root/d/f and
 * "/" for the root. The client and the server name a file through this, each with its own root.
 *
 * @param path a normalized path under @p root
 * @param root the directory that is "/" in the virtual file system
 * @return the virtual path
 */
inline std::filesystem::path virtual_path(const std::filesystem::path &path,
                                          const std::filesystem::path &root) {
    const auto relative = path.lexically_relative(root);
    return relative == "." ? std::filesystem::path("/") : "/" / relative;
}

/// @brief Paths under these prefixes are never handled by CAPIO, and cannot be CAPIO_DIR
constexpr std::array CAPIO_FORBIDDEN_PREFIXES = {std::string_view{"/proc/"},
                                                 std::string_view{"/sys/"}};

/// @brief Suffixes of the token files that CAPIO-CL's file system monitor creates next to a file
/// (`.<name>.commit` and `.<name>.home_node`). They are not files of the workflow.
constexpr std::array CAPIO_CL_TOKEN_SUFFIXES = {std::string_view{".commit"},
                                                std::string_view{".home_node"}};

/**
 * @brief Check whether CAPIO must ignore @p path.
 *
 * Returns `true` when @p path starts with a forbidden kernel pseudo-filesystem prefix
 * (`CAPIO_FORBIDDEN_PREFIXES`) or ends with a CAPIO-CL metadata token suffix
 * (`CAPIO_CL_TOKEN_SUFFIXES`). @p path may be a full path or a bare filename such as a directory
 * entry name.
 *
 * @param path Path or filename to check.
 * @return `true` if CAPIO must leave @p path untouched.
 */
inline bool is_forbidden_path(const std::string_view path) {
    const auto starts_with = [path](const std::string_view prefix) {
        return path.compare(0, prefix.size(), prefix) == 0;
    };
    const auto ends_with =
        [path](const std::string_view suffix) { // string_view::ends_with is C++20
            return path.size() >= suffix.size() &&
                   path.compare(path.size() - suffix.size(), suffix.size(), suffix) == 0;
        };
    return std::any_of(CAPIO_FORBIDDEN_PREFIXES.begin(), CAPIO_FORBIDDEN_PREFIXES.end(),
                       starts_with) ||
           std::any_of(CAPIO_CL_TOKEN_SUFFIXES.begin(), CAPIO_CL_TOKEN_SUFFIXES.end(), ends_with);
}

#endif // CAPIO_COMMON_PATH_HPP

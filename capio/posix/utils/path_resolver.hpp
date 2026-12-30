/**
 * @file path_resolver.hpp
 * @brief Stateless path normalization, `CAPIO_DIR` classification, and virtual-path translation
 * (`PathResolver`) for `capio/posix`.
 */
#ifndef CAPIO_POSIX_UTILS_PATH_RESOLVER_HPP
#define CAPIO_POSIX_UTILS_PATH_RESOLVER_HPP

#include <filesystem>
#include <string>

/**
 * @brief Stateless utilities for resolving, normalizing, and classifying POSIX paths against
 * `CAPIO_DIR`.
 *
 * Reads the process working directory from `process_state` and open CAPIO directory paths from
 * `fd_table`, translating paths inside `CAPIO_DIR` to server-side virtual paths rooted at `"/"`.
 */
class PathResolver {
    /**
     * @brief Check whether @p dirfd refers to an open directory.
     *
     * @param dirfd File descriptor to inspect.
     * @return `true` if `fstat()` succeeds and reports `S_ISDIR`, `false` otherwise.
     */
    static bool isDirectory(const int dirfd);

  public:
    /**
     * @brief Return the resolved `CAPIO_DIR` mount point for this process, read once from the
     * environment.
     *
     * Represents the client-side directory corresponding to `"/"` on `capio_server`. Returns an
     * empty path if `CAPIO_DIR` is unset, in which case CAPIO interception is inactive and all
     * system calls pass through to the kernel.
     *
     * In the memory variant, the directory need not exist on disk: if it exists it is resolved
     * via `capio_realpath()`, otherwise it is made absolute and lexically normalized without a
     * trailing slash. In the FS variant, `CAPIO_DIR` must exist on disk or the process exits via
     * `ERR_EXIT`. A forbidden path (`is_forbidden_path()`) also terminates via `ERR_EXIT`. The
     * cached path is intentionally never destroyed so teardown syscalls remain safe.
     *
     * @return Resolved `CAPIO_DIR` path, or an empty path when `CAPIO_DIR` is unset.
     */
    static const std::filesystem::path &capioDir();

    /**
     * @brief Check whether @p path_2 is equal to @p path_1 or lies inside it.
     *
     * Uses `lexically_relative()` so sibling names sharing a string prefix are rejected while
     * filenames starting with `".."` (such as `"..f"`) inside @p path_1 are accepted.
     *
     * @param path_1 Base directory path.
     * @param path_2 Candidate path to test.
     * @return `true` if @p path_2 is at or beneath @p path_1, `false` otherwise.
     */
    static bool isPrefix(const std::filesystem::path &path_1, const std::filesystem::path &path_2);

    /**
     * @brief Check whether @p path is exactly `CAPIO_DIR`.
     *
     * @param path Normalized path to test.
     * @return `true` if @p path equals `capioDir()`, `false` otherwise.
     */
    static bool isCapioDir(const std::filesystem::path &path);

    /**
     * @brief Check whether @p path is `CAPIO_DIR` or lies inside it.
     *
     * @param path Normalized path to test.
     * @return `true` if @p path is at or beneath `capioDir()`, `false` otherwise.
     */
    static bool isCapioPath(const std::filesystem::path &path);

    /**
     * @brief Translate a normalized client CAPIO path into the server's virtual path rooted at
     * `"/"`.
     *
     * Maps `CAPIO_DIR` to `"/"` and `CAPIO_DIR/d/f` to `"/d/f"`, giving every node the same
     * virtual path regardless of where `CAPIO_DIR` is mounted locally.
     *
     * @param path Normalized path inside `CAPIO_DIR`.
     * @return Server-side virtual path string.
     */
    static std::string virtualPath(const std::filesystem::path &path);

    /**
     * @brief Lexically normalize @p path and strip trailing slashes (preserving `"/"`).
     *
     * Produces the canonical form in which CAPIO registers paths (e.g. `"d/."`, `"d/"`, and
     * `"d/x/.."` all normalize to `"d"`).
     *
     * @param path Path to normalize.
     * @return Normalized path without `.`, `..`, or redundant trailing slashes.
     */
    static std::filesystem::path normalPath(const std::filesystem::path &path);

    /**
     * @brief Resolve @p pathname to an absolute normalized path, resolving symlinks outside
     * `CAPIO_DIR`.
     *
     * Relative paths are joined against `process_state->currentDir()` (which tracks CAPIO
     * working directories after `chdir`). Paths already inside `CAPIO_DIR` are resolved lexically
     * because CAPIO does not have symlinks. Otherwise, walks up prefixes calling
     * `capio_realpath()` so symlinks—including symlinks pointing into `CAPIO_DIR` with a
     * non-existent suffix—resolve accurately.
     *
     * @param pathname Absolute or relative path to resolve.
     * @return Resolved absolute path; if resolution fails, returns the lexically normalized path
     * when @p pathname is absolute, or an empty path when @p pathname is relative.
     */
    static std::filesystem::path posixRealpath(const std::filesystem::path &pathname);

    /**
     * @brief Convert @p path to an absolute normalized path.
     *
     * Returns `normalPath(path)` directly when @p path is already absolute; otherwise delegates
     * to `posixRealpath(path)`.
     *
     * @param path Absolute or relative path.
     * @return Absolute normalized path, or an empty path if a relative @p path cannot be resolved.
     */
    static std::filesystem::path absolute(const std::filesystem::path &path);

    /**
     * @brief Resolve a `*at()` directory descriptor (`dirfd`) to its path.
     *
     * Returns `process_state->currentDir()` for `AT_FDCWD`, looks up CAPIO directory descriptors
     * in `fd_table`, and falls back to reading `/proc/self/fd/<dirfd>` via `Kernel::readlinkAt()`.
     *
     * @param dirfd Directory file descriptor, or `AT_FDCWD`.
     * @return Resolved directory path, or an empty path if @p dirfd is not an open directory or
     * its path cannot be read.
     */
    static std::filesystem::path dirPath(const int dirfd);
};

#endif // CAPIO_POSIX_UTILS_PATH_RESOLVER_HPP

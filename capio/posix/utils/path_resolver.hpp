#ifndef CAPIO_POSIX_UTILS_PATH_RESOLVER_HPP
#define CAPIO_POSIX_UTILS_PATH_RESOLVER_HPP

#include <filesystem>
#include <string>

/**
 * The paths of the system calls: makes them absolute, and tells which ones are CAPIO's, from
 * CAPIO_DIR. It keeps no state: the current directory is that of process_state, and the paths of
 * the CAPIO descriptors are in fd_table.
 */
class PathResolver {
    /**
     * @param dirfd a descriptor
     * @return whether @p dirfd is a directory, false also if it is not an open
     * descriptor
     */
    static bool isDirectory(const int dirfd);

  public:
    /**
     * The CAPIO_DIR of this process, read once: the mount point of the virtual file system that the
     * server sees, whose "/" it is. Empty if CAPIO_DIR is not set: then no path is CAPIO's, and the
     * library leaves every system call to the kernel.
     *
     * The memory variant does not need the directory to exist: if it does, it is resolved like the
     * paths the process gets from the kernel, otherwise it is only made absolute. The FS variant
     * keeps its files there, so the directory must exist.
     *
     * @return CAPIO_DIR, or an empty path
     */
    static const std::filesystem::path &capioDir();

    /**
     * @param path_1 a directory
     * @param path_2 a path
     * @return whether @p path_2 is @p path_1 or is inside it
     */
    static bool isPrefix(const std::filesystem::path &path_1, const std::filesystem::path &path_2);

    /**
     * @param path the path to check
     * @return whether @p path is CAPIO_DIR
     */
    static bool isCapioDir(const std::filesystem::path &path);

    /**
     * @param path the path to check
     * @return whether @p path is CAPIO_DIR or is inside it
     */
    static bool isCapioPath(const std::filesystem::path &path);

    /**
     * The name the server knows a CAPIO path by: its place in the virtual file system whose "/" is
     * CAPIO_DIR, e.g. "/d/f" for CAPIO_DIR/d/f and "/" for CAPIO_DIR. The same file has the same
     * name on every node, wherever CAPIO_DIR is mounted.
     *
     * @param path a normalized CAPIO path
     * @return the name of @p path
     */
    static std::string virtualPath(const std::filesystem::path &path);

    /**
     * The form in which CAPIO registers a path: "d/.", "d/" and "d/x/.." all name the directory
     * that mkdir registered as "d", as realpath would return for a path on disk.
     *
     * @param path the path
     * @return @p path without ".", ".." and trailing slashes
     */
    static std::filesystem::path normalPath(const std::filesystem::path &path);

    /**
     * @param pathname a path
     * @return @p pathname as an absolute path: a CAPIO path is resolved lexically, another by the
     * kernel. Empty if a relative path does not resolve.
     */
    static std::filesystem::path posixRealpath(const std::filesystem::path &pathname);

    /**
     * @param path a path
     * @return the absolute path of @p path
     */
    static std::filesystem::path absolute(const std::filesystem::path &path);

    /**
     * @param dirfd a descriptor of a directory, or AT_FDCWD
     * @return the path of @p dirfd, empty if it is not an open descriptor of a directory, or its
     * path cannot be found
     */
    static std::filesystem::path dirPath(const int dirfd);
};

#endif // CAPIO_POSIX_UTILS_PATH_RESOLVER_HPP

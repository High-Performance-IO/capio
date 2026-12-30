/**
 * @file fs.hpp
 * @brief Shared-filesystem server discovery (`FSDiscoveryInterface`) and metadata-keyed token file
 * cache (`FsTokenCache`).
 */

#ifndef CAPIO_DISCOVERY_FS_HPP
#define CAPIO_DISCOVERY_FS_HPP

#include <ctime>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

#include <sys/types.h>

/**
 * @brief Caches token files read by `FSDiscoveryInterface` so periodic directory scans only reopen
 * files that are new or changed since the previous scan.
 *
 * A file is treated as changed when its inode, modification timestamp, or byte size differs from
 * the cached metadata—for example when a restarted server atomically renames a new token file over
 * the previous one. Removed files are forgotten so re-created files are reported again.
 */
class FsTokenCache {
    /// @brief Cached file metadata and last token read for one `<host>.capio` file.
    struct Entry {
        ino_t inode = 0;     ///< Inode number from `stat(2)`.
        timespec modified{}; ///< Last modification time (`st_mtim`) from `stat(2)`.
        off_t size = 0;      ///< File size in bytes (`st_size`) from `stat(2)`.
        std::string token;   ///< Connection token read from the file.
    };

    /// @brief Cached token entries indexed by full token file path.
    std::unordered_map<std::string, Entry> _entries;

  public:
    /**
     * @brief Scan non-hidden `*.capio` token files in @p directory and return new or changed
     * tokens.
     *
     * Empty files (e.g., still being written in place by an older server) are skipped without
     * caching so they are retried on the next scan.
     *
     * @param directory Shared discovery directory containing `<host>.capio` token files.
     * @return List of newly discovered or updated connection tokens to pass to
     * `Backend::connect_to()`.
     */
    std::vector<std::string> scan(const std::filesystem::path &directory);

    /**
     * @brief Return the last token cached for @p token_file.
     * @param token_file Path to a previously scanned token file.
     * @return Cached token string, or an empty string if @p token_file is not in the cache.
     */
    [[nodiscard]] std::string token(const std::filesystem::path &token_file) const;

    /**
     * @brief Return the number of token files currently tracked in the cache.
     * @return Entry count in `_entries`.
     */
    [[nodiscard]] size_t size() const { return _entries.size(); }
};

/**
 * @brief Discovers CAPIO servers by publishing and scanning `<host>.capio` files in a shared
 * directory.
 *
 * On `start()`, the local token is written to a hidden temporary file and atomically renamed into
 * place so peers on a shared filesystem never observe a partially written file. A background
 * thread periodically scans the directory using `FsTokenCache` and passes new or changed tokens to
 * `Backend::connect_to()`.
 */
class FSDiscoveryInterface : public DiscoveryInterface {

    /// @brief Shared directory used to publish and scan `.capio` token files.
    std::filesystem::path token_directory_path;
    /// @brief Basename (`<hostname>.capio`) of this server's published token file.
    std::filesystem::path token_filename;

    /// @brief Background thread running the periodic directory scan loop.
    std::thread *fs_listener_thread = nullptr;

  public:
    /**
     * @brief Construct a filesystem discovery interface, creating @p token_directory if missing.
     * @param token_directory Shared directory used to publish and discover token files.
     * @throws std::runtime_error If @p token_directory is empty.
     */
    explicit FSDiscoveryInterface(const std::string &token_directory);

    /// @brief Remove this server's published token file on destruction.
    ~FSDiscoveryInterface() override;

    /**
     * @brief Atomically publish this server's token file and start scanning for peer token files.
     * @param token Connection token published by this server.
     * @param adv_delay Delay in milliseconds between consecutive directory scans.
     * @throws std::runtime_error If writing the temporary token file fails.
     */
    void start(const std::string &token, unsigned int adv_delay) override;

    /// @brief Stop and join the filesystem scanning thread.
    void stop() override;
};

#endif // CAPIO_DISCOVERY_FS_HPP

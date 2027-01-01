/**
 * @file consent_cache.hpp
 * @brief FS-variant cache of paths for which the server has granted consent.
 */
#ifndef CAPIO_POSIX_UTILS_CONSENT_CACHE_HPP
#define CAPIO_POSIX_UTILS_CONSENT_CACHE_HPP

#include <filesystem>
#include <string>
#include <unordered_set>

/**
 * @brief FS-variant cache of paths for which the server has already granted consent to proceed.
 *
 * Avoids repeating `CAPIO_REQUEST_CONSENT` round trips once a path is committed or requires no
 * further waiting, mirroring how `stat` waits for producers in the memory variant.
 */
class ConsentCache {
    friend class Cache;

    /// @brief Paths already cleared by the server with no further waiting needed.
    std::unordered_set<std::string> received_consents;

  protected:
    /**
     * @brief Request server consent before operating on @p path, unless already cached.
     *
     * Sends `ClientRequests::consentToProceed()` when @p path is not cached. If the server
     * returns a non-zero reply (meaning the path requires no future waiting), forces an NFS
     * attribute refresh via `Kernel::statx()` (`AT_STATX_FORCE_SYNC`, when `SYS_statx` is
     * available) and caches @p path.
     *
     * @param path Normalized CAPIO path to request consent for.
     * @param source_func Calling handler name, recorded in debug logs.
     */
    void consent_request(const std::filesystem::path &path, const std::string &source_func);
};

#endif // CAPIO_POSIX_UTILS_CONSENT_CACHE_HPP

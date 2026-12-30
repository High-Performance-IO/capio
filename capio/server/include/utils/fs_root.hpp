/**
 * @file fs_root.hpp
 * @brief Write-once mapping between CAPIO virtual `/` paths and the real backing directory.
 */
#ifndef CAPIO_SERVER_UTILS_FS_ROOT_HPP
#define CAPIO_SERVER_UTILS_FS_ROOT_HPP

#include <atomic>
#include <filesystem>

#include "common/path.hpp"

/**
 * @brief The real directory backing virtual `/` to which client paths are relative.
 *
 * Set at most once: either from `capio.root` at startup (via `FsStorageManager`) or from the
 * `CAPIO_DIR` sent by the first FS-variant client during `handshake_named_handler`. Because the
 * root is immutable once published via a release store on `_set`, concurrent readers inspect it
 * lock-free with acquire loads. Server code accesses the process-wide instance through fs_root().
 */
class FsRoot {
    std::filesystem::path _root;    ///< Backing real directory path once `_set` is true.
    std::atomic<bool> _set = false; ///< Release/acquire flag publishing `_root`.

  public:
    /**
     * @brief Set the backing root directory if it has not been set yet.
     *
     * Callers are serialized by design: first `FsStorageManager` during startup before worker
     * threads start, and otherwise the serialized client request loop on the first FS handshake.
     *
     * @param root Real host directory path corresponding to virtual `/`.
     * @return True if this call set the root; false if it was already set.
     */
    bool set(const std::filesystem::path &root) {
        if (_set.load(std::memory_order_acquire)) {
            return false;
        }
        _root = root;
        _set.store(true, std::memory_order_release);
        return true;
    }

    /**
     * @brief Get the configured backing root directory.
     * @return The real root path, or an empty path if not known yet.
     */
    [[nodiscard]] std::filesystem::path get() const {
        return _set.load(std::memory_order_acquire) ? _root : std::filesystem::path{};
    }

    /**
     * @brief Check whether the backing root directory has been established.
     * @return True if set() has already succeeded.
     */
    [[nodiscard]] bool known() const { return _set.load(std::memory_order_acquire); }

    /**
     * @brief Translate a virtual path under `/` to its real file-system path.
     * @param path Virtual path in `CAPIO_DIR`.
     * @return Path beneath `_root`, or @p path unchanged when known() is false.
     */
    [[nodiscard]] std::filesystem::path real(const std::filesystem::path &path) const {
        return known() ? _root / path.relative_path() : path;
    }

    /**
     * @brief Translate a real file-system path beneath the root back to a virtual path.
     * @param real_path Real host path under `_root`.
     * @return Virtual path relative to `/` (the inverse of real()), or @p real_path when known()
     * is false.
     */
    [[nodiscard]] std::filesystem::path virtualPath(const std::filesystem::path &real_path) const {
        return known() ? virtual_path(real_path, _root) : real_path;
    }
};

/**
 * @brief Access the process-wide FsRoot singleton for this server.
 * @return Mutable reference to the server's FsRoot instance.
 */
inline FsRoot &fs_root() {
    static FsRoot root;
    return root;
}

#endif // CAPIO_SERVER_UTILS_FS_ROOT_HPP

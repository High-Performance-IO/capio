/**
 * @file identity.hpp
 * @brief Per-node tailnet hostname sanitization and locked state-directory management.
 *
 * This header and its implementation use no server globals so that standalone tools such as
 * `capio-tools` can compile and share the same tailnet identity isolation logic.
 */
#ifndef CAPIO_SERVER_REMOTE_BACKEND_TAILNET_IDENTITY_HPP
#define CAPIO_SERVER_REMOTE_BACKEND_TAILNET_IDENTITY_HPP

#include <stdexcept>
#include <string>

/**
 * @brief Derive the default tailnet DNS label from a machine hostname.
 *
 * Takes the first dot-separated label of @p host_name, lowercases alphanumerics, replaces other
 * characters with `-`, truncates to 63 characters, and trims leading/trailing `-`. Falls back to
 * `"capio"` if no valid characters remain.
 *
 * @param host_name Machine hostname (short or fully qualified).
 * @return Valid DNS label suitable as a tailnet node name and single path component.
 */
std::string tailnet_hostname_from(const std::string &host_name);

/// @brief Thrown when another running node already holds the lock on a `TailnetIdentity`
/// directory.
class TailnetIdentityInUse : public std::runtime_error {
  public:
    using std::runtime_error::runtime_error;
};

/**
 * @brief Private locked directory where a single tailnet node stores its persistent keys.
 *
 * Multiple servers may share the configured `state_dir` on a shared filesystem, but Headscale
 * treats two processes using the same identity as a single conflicting node. Each node therefore
 * creates and `flock(2)`-locks a private subdirectory named after its sanitized tailnet hostname.
 */
class TailnetIdentity {
    std::string directory; ///< Full path to this node's private identity subdirectory.
    int lock_fd = -1;      ///< File descriptor of `capio.lock` held with an exclusive `flock(2)`.

  public:
    /**
     * @brief Create the per-node identity subdirectory if needed and acquire its exclusive lock.
     * @param base Configured base `state_dir` that servers may share.
     * @param tailnet_hostname Unique name of this node in the tailnet.
     * @throws TailnetIdentityInUse If another running node holds the directory lock.
     * @throws std::runtime_error If the directory or lock file cannot be created.
     */
    TailnetIdentity(const std::string &base, const std::string &tailnet_hostname);

    /// @brief Release the directory lock by closing `lock_fd`.
    ~TailnetIdentity();

    /// @brief Non-copyable because it owns a unique lock file descriptor.
    TailnetIdentity(const TailnetIdentity &)            = delete;
    /// @brief Non-assignable because it owns a unique lock file descriptor.
    TailnetIdentity &operator=(const TailnetIdentity &) = delete;

    /**
     * @brief Return the path to this node's private identity directory.
     * @return Subdirectory path under the configured `state_dir`.
     */
    [[nodiscard]] const std::string &path() const { return directory; }
};

#endif // CAPIO_SERVER_REMOTE_BACKEND_TAILNET_IDENTITY_HPP

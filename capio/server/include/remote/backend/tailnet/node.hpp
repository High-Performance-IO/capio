/**
 * @file node.hpp
 * @brief Self-contained `libtailscale` node wrapper (`TailnetNode`).
 *
 * Uses no server globals so that standalone tools such as `capio-tools` can compile `TailnetNode`
 * directly and join a CAPIO tailnet without linking the server.
 */
#ifndef CAPIO_SERVER_REMOTE_BACKEND_TAILNET_NODE_HPP
#define CAPIO_SERVER_REMOTE_BACKEND_TAILNET_NODE_HPP

#include <atomic>
#include <functional>
#include <string>

#include "remote/backend/tailnet/identity.hpp"

/**
 * @brief A userspace Headscale tailnet node backed by `libtailscale` (no root or TUN device).
 *
 * Joins the tailnet in the constructor and leaves it in the destructor (or earlier via `leave()`).
 * Uses no server globals so external programs (`capio-tools`) can compile and reuse this class.
 *
 * Every accepted or dialed connection is a file descriptor compatible with `read(2)`, `write(2)`,
 * and `poll(2)`, which the caller owns and closes. All public operations are thread-safe.
 */
class TailnetNode {
    /// @brief Background helper polling node status for an interactive login URL during startup.
    class LoginUrlWatcher;

    TailnetIdentity _identity;       ///< Persistent keys locked until the node leaves the tailnet.
    int _node;                       ///< `libtailscale` node handle (`tailscale` in `tailscale.h`).
    std::atomic_bool _closed{false}; ///< Guards idempotent teardown in `leave()`.

    /**
     * @brief Retrieve the last error string reported by `libtailscale` for `_node`.
     * @return Error message text from `tailscale_errmsg()`.
     */
    std::string _lastError() const;

  public:
    /// @brief Callback invoked on a watcher thread to present an interactive login URL to the user.
    using ShowLoginUrl = std::function<void(const std::string &url)>;

    /**
     * @brief Configure the `libtailscale` node, join the tailnet, and block until connected.
     * @param control_url URL of the Headscale coordination server.
     * @param auth_key Pre-auth key (creates an ephemeral node), or empty string to log in via a
     * URL and retain the identity for subsequent starts.
     * @param hostname Name of the node inside the tailnet.
     * @param state_dir Base directory where the node keeps its identity (see `TailnetIdentity`).
     * @param show_login_url Callback presenting the login URL when @p auth_key is empty.
     * @throws TailnetIdentityInUse If another running node holds the identity for @p hostname.
     * @throws std::runtime_error If configuration or joining the tailnet fails.
     */
    TailnetNode(const std::string &control_url, const std::string &auth_key,
                const std::string &hostname, const std::string &state_dir,
                ShowLoginUrl show_login_url);

    /// @brief Leave the tailnet via `leave()` and release the identity lock.
    ~TailnetNode();

    /// @brief Non-copyable because it owns a `libtailscale` handle and identity lock.
    TailnetNode(const TailnetNode &)            = delete;
    /// @brief Non-assignable because it owns a `libtailscale` handle and identity lock.
    TailnetNode &operator=(const TailnetNode &) = delete;

    /// @brief Close the `libtailscale` node and leave the tailnet (idempotent).
    void leave();

    /**
     * @brief Open a TCP listener on @p port inside the tailnet.
     * @param port Port number to listen on.
     * @return Listener descriptor readable when a connection can be accepted, or `-1` on error.
     */
    int listen(unsigned int port);

    /**
     * @brief Accept an incoming connection on a listener returned by `listen()`.
     * @param listener Listener descriptor returned by `listen()`.
     * @return Connected file descriptor, or `-1` on error.
     */
    static int accept(int listener);

    /**
     * @brief Dial another node inside the tailnet over TCP.
     * @param host Target tailnet hostname or IP address.
     * @param port Target port number.
     * @return Connected file descriptor, or `-1` on error.
     */
    int dial(const std::string &host, unsigned int port);

    /**
     * @brief Query the tailnet status JSON consumed by `parse_tailnet_status()` and
     * `tailnet_login_url()`.
     * @return Raw JSON from Tailscale's `GET /localapi/v0/status`.
     * @throws std::runtime_error If the node cannot return its status.
     */
    std::string status();
};

#endif // CAPIO_SERVER_REMOTE_BACKEND_TAILNET_NODE_HPP

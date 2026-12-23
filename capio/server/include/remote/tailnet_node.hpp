#ifndef CAPIO_SERVER_REMOTE_TAILNET_NODE_HPP
#define CAPIO_SERVER_REMOTE_TAILNET_NODE_HPP

#include <atomic>
#include <functional>
#include <string>

#include "remote/tailnet_identity.hpp"

/**
 * @brief A node of a Headscale tailnet, made with libtailscale: without root or a TUN device.
 *
 * It joins the tailnet in the constructor and leaves it in the destructor. The server is one (the
 * tailnet backend), and so is a monitor (capio-tools, which compiles this class) that connects to
 * the control service of the servers. It uses no global of the server.
 *
 * Every connection is a file descriptor for read(2), write(2) and poll(2), which the caller closes.
 * The members can be called from any thread.
 */
class TailnetNode {
    class LoginUrlWatcher;

    TailnetIdentity _identity;       ///< its keys: locked until the node has left the tailnet
    int _node;                       ///< the node in libtailscale (`tailscale` of tailscale.h)
    std::atomic_bool _closed{false}; ///< whether the node has left the tailnet

    /// @return the last error that libtailscale reported for the node
    std::string _lastError() const;

  public:
    /// @brief Shows a login URL to the user. It is called from a thread of the node.
    using ShowLoginUrl = std::function<void(const std::string &url)>;

    /**
     * @brief Join the tailnet, and wait until the node is in it.
     * @param control_url URL of Headscale
     * @param auth_key Pre-auth key: the node is ephemeral. Empty: the node logs in by a URL, and
     * keeps its identity for the next start.
     * @param hostname Name of the node in the tailnet
     * @param state_dir Directory where the node keeps its identity, see TailnetIdentity
     * @param show_login_url Shows the URL that adds the node to the tailnet, when there is no key
     * @throws TailnetIdentityInUse If another node uses the identity of @p hostname.
     * @throws std::runtime_error If the node cannot join.
     */
    TailnetNode(const std::string &control_url, const std::string &auth_key,
                const std::string &hostname, const std::string &state_dir,
                ShowLoginUrl show_login_url);

    /// @brief leave()
    ~TailnetNode();

    TailnetNode(const TailnetNode &)            = delete;
    TailnetNode &operator=(const TailnetNode &) = delete;

    /// @brief Leave the tailnet; it can be called more than once
    void leave();

    /// @brief Listen on a port @param port the port @return a listener that is readable when a
    /// connection can be accepted, or -1
    int listen(unsigned int port);

    /// @brief Accept a connection @param listener what listen() returned @return the connection, or
    /// -1
    static int accept(int listener);

    /// @brief Connect to another node @param host its name or address @param port the port
    /// @return the connection, or -1
    int dial(const std::string &host, unsigned int port);

    /**
     * @brief The state of the tailnet as the node sees it, which parse_tailnet_status() reads
     * @return The JSON of `GET /localapi/v0/status` of Tailscale
     * @throws std::runtime_error If the node does not answer.
     */
    std::string status();
};

#endif // CAPIO_SERVER_REMOTE_TAILNET_NODE_HPP

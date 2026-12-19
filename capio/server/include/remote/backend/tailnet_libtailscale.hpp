#ifndef CAPIO_SERVER_REMOTE_BACKEND_TAILNET_LIBTAILSCALE_HPP
#define CAPIO_SERVER_REMOTE_BACKEND_TAILNET_LIBTAILSCALE_HPP

#include <memory>
#include <string>

#include "remote/backend/tailnet_transport.hpp"

/// Reads the log of libtailscale for the login URL (defined in tailnet_libtailscale.cpp)
class LoginUrlWatcher;

/**
 * @brief The TailnetTransport of the server: a userspace WireGuard node, made with libtailscale,
 * that joins a Headscale tailnet without root and without a TUN device.
 *
 * The node joins in the constructor and leaves in the destructor. It has no tag of its own: the
 * tag that the discovery looks for comes from the pre-auth key, or is given to the node by hand in
 * Headscale (Headscale reads the tags that a node asks for only when it registers).
 */
class LibtailscaleTransport : public TailnetTransport {
    /// Handle of the node in libtailscale (`tailscale` of tailscale.h)
    int server;
    /// Only with no key: shows the URL that adds the node to the tailnet
    std::unique_ptr<LoginUrlWatcher> login_watcher;
    /// Address and password of the LocalAPI of this node, on the loopback interface
    std::string local_api_address;
    std::string local_api_password;

    /// @return The last error that libtailscale reported for the node
    std::string last_error() const;

  public:
    /**
     * @param control_url URL of Headscale
     * @param auth_key Pre-auth key (never logged). Empty: the node logs in by a URL, which is
     * printed, and it is not ephemeral: it keeps its identity in @p state_dir, so that the next
     * start does not enroll again.
     * @param hostname Name of the node in the tailnet
     * @param state_dir Directory where the node keeps its identity
     * @throws std::runtime_error If the node cannot join the tailnet.
     */
    LibtailscaleTransport(const std::string &control_url, const std::string &auth_key,
                          const std::string &hostname, const std::string &state_dir);

    ~LibtailscaleTransport() override;

    int listen(unsigned int port) override;

    int accept(int listener) override;

    int dial(const std::string &host, unsigned int port) override;

    /// @throws std::runtime_error If the LocalAPI of the node is not available, or does not answer
    std::string status() override;
};

#endif // CAPIO_SERVER_REMOTE_BACKEND_TAILNET_LIBTAILSCALE_HPP

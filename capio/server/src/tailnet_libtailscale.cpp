/**
 * @file tailnet_libtailscale.cpp
 * @brief Production `TailnetBackend::LibtailscaleTransport` adapting `TailnetNode` to
 * `TailnetBackend::Transport` (compiled only when `CAPIO_TAILNET_LIBTAILSCALE` is enabled).
 */
#include "remote/backend/tailnet.hpp"
#include "remote/backend/tailnet/node.hpp"

#include <memory>
#include <string>

#include "calf/StdOutLogger.h"

/// @brief Production `TailnetBackend::Transport` delegating to a `TailnetNode`.
class TailnetBackend::LibtailscaleTransport : public TailnetBackend::Transport {
    TailnetNode node; ///< Embedded tailnet node, leaving the tailnet on destruction.

    /**
     * @brief Log an interactive Headscale login URL when joining without an auth key.
     * @param url Login URL reported by `TailnetNode`.
     */
    static void showLoginUrl(const std::string &url) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING,
                         "No auth_key is configured: open this URL to add this node to the "
                         "tailnet: %s",
                         url.c_str());
    }

  public:
    /**
     * @brief Join the tailnet via `TailnetNode`.
     * @param control_url Headscale server URL.
     * @param auth_key Pre-auth key, or empty string for interactive URL login.
     * @param hostname Node name inside the tailnet.
     * @param state_dir Base directory for persistent node identity.
     */
    LibtailscaleTransport(const std::string &control_url, const std::string &auth_key,
                          const std::string &hostname, const std::string &state_dir)
        : node(control_url, auth_key, hostname, state_dir, showLoginUrl) {}

    /// @brief Open a listening descriptor on @p port inside the tailnet.
    /// @param port Port number to listen on.
    /// @return Listener descriptor, or `-1` on error.
    int listen(const unsigned int port) override { return node.listen(port); }

    /// @brief Accept an incoming tailnet connection on @p listener.
    /// @param listener Listener descriptor returned by `listen()`.
    /// @return Accepted descriptor, or `-1` on error.
    int accept(const int listener) override { return TailnetNode::accept(listener); }

    /// @brief Dial @p host on @p port inside the tailnet.
    /// @param host Peer tailnet hostname.
    /// @param port Peer tailnet port.
    /// @return Connected descriptor, or `-1` on error.
    int dial(const std::string &host, const unsigned int port) override {
        return node.dial(host, port);
    }

    /// @brief Leave the tailnet by closing `node`.
    void leave() override { node.leave(); }

    /// @brief Query the tailnet status JSON from `node`.
    /// @return Raw status JSON string.
    std::string status() override { return node.status(); }
};

std::unique_ptr<TailnetBackend::Transport>
TailnetBackend::joinTailnet(const std::string &control_url, const std::string &auth_key,
                            const std::string &hostname, const std::string &state_dir) {
    return std::make_unique<LibtailscaleTransport>(control_url, auth_key, hostname, state_dir);
}

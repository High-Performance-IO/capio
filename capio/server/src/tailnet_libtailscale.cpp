#include "remote/backend/tailnet.hpp"
#include "remote/backend/tailnet/node.hpp"

#include <memory>
#include <string>

#include "calf/StdOutLogger.h"

/// @brief The Transport of the server: its node in the tailnet
class TailnetBackend::LibtailscaleTransport : public TailnetBackend::Transport {
    TailnetNode node; ///< the node, which leaves the tailnet when it is destroyed

    /// @brief Ask the user to add the node to the tailnet @param url where to do it
    static void showLoginUrl(const std::string &url) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING,
                         "No auth_key is configured: open this URL to add this node to the "
                         "tailnet: %s",
                         url.c_str());
    }

  public:
    /// @see TailnetNode::TailnetNode
    LibtailscaleTransport(const std::string &control_url, const std::string &auth_key,
                          const std::string &hostname, const std::string &state_dir)
        : node(control_url, auth_key, hostname, state_dir, showLoginUrl) {}

    int listen(const unsigned int port) override { return node.listen(port); }

    int accept(const int listener) override { return TailnetNode::accept(listener); }

    int dial(const std::string &host, const unsigned int port) override {
        return node.dial(host, port);
    }

    void leave() override { node.leave(); }

    std::string status() override { return node.status(); }
};

std::unique_ptr<TailnetBackend::Transport>
TailnetBackend::joinTailnet(const std::string &control_url, const std::string &auth_key,
                            const std::string &hostname, const std::string &state_dir) {
    return std::make_unique<LibtailscaleTransport>(control_url, auth_key, hostname, state_dir);
}

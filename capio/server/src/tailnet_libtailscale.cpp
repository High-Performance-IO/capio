#include "remote/backend/tailnet.hpp"

#include <stdexcept>

#include <tailscale.h>

namespace {
/// Joins the tailnet in the constructor and leaves it in the destructor
class LibtailscaleTransport : public TailnetTransport {
    tailscale server;
    /// Address and password of the LocalAPI of this node, on the loopback interface
    std::string local_api_address;
    std::string local_api_password;

    std::string last_error() const {
        char message[512] = {0};
        tailscale_errmsg(server, message, sizeof(message));
        return message;
    }

  public:
    LibtailscaleTransport(const std::string &control_url, const std::string &auth_key,
                          const std::string &hostname, const std::string &state_dir)
        : server(tailscale_new()) {
        // The messages of the failures below never contain the key
        if (tailscale_set_dir(server, state_dir.c_str()) != 0 ||
            tailscale_set_hostname(server, hostname.c_str()) != 0 ||
            tailscale_set_authkey(server, auth_key.c_str()) != 0 ||
            tailscale_set_control_url(server, control_url.c_str()) != 0 ||
            // The node disappears from Headscale when the server stops
            tailscale_set_ephemeral(server, 1) != 0 || tailscale_set_logfd(server, -1) != 0) {
            const auto error = last_error();
            tailscale_close(server);
            throw std::runtime_error("tailnet configuration failed: " + error);
        }
        if (tailscale_up(server) != 0) {
            const auto error = last_error();
            tailscale_close(server);
            throw std::runtime_error("cannot join the tailnet: " + error);
        }
        char address[64] = {0}, proxy_password[33] = {0}, api_password[33] = {0};
        if (tailscale_loopback(server, address, sizeof(address), proxy_password, api_password) ==
            0) {
            local_api_address  = address;
            local_api_password = api_password;
        }
    }

    ~LibtailscaleTransport() override { tailscale_close(server); }

    int listen(const unsigned int port) override {
        tailscale_listener listener = -1;
        if (tailscale_listen(server, "tcp", (":" + std::to_string(port)).c_str(), &listener) != 0) {
            return -1;
        }
        return listener;
    }

    int accept(const int listener) override {
        tailscale_conn connection = -1;
        return tailscale_accept(listener, &connection) == 0 ? connection : -1;
    }

    int dial(const std::string &host, const unsigned int port) override {
        tailscale_conn connection = -1;
        const std::string address = host + ":" + std::to_string(port);
        return tailscale_dial(server, "tcp", address.c_str(), &connection) == 0 ? connection : -1;
    }

    std::string status() override {
        if (local_api_address.empty()) {
            throw std::runtime_error("the local API of the tailnet node is not available");
        }
        // The node is in this process: never through a proxy
        return tailnet_http_get("http://" + local_api_address + "/localapi/v0/status",
                                "Sec-Tailscale: localapi", ":" + local_api_password, false);
    }
};
} // namespace

std::unique_ptr<TailnetTransport> make_libtailscale_transport(const std::string &control_url,
                                                              const std::string &auth_key,
                                                              const std::string &hostname,
                                                              const std::string &state_dir) {
    return std::make_unique<LibtailscaleTransport>(control_url, auth_key, hostname, state_dir);
}

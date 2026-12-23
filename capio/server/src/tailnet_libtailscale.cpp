#include "remote/backend/tailnet.hpp"

#include <atomic>
#include <stdexcept>
#include <string>
#include <thread>

#include <poll.h>
#include <unistd.h>

#include <tailscale.h>

#include "utils/common.hpp"
#include "utils/http_client.hpp"

namespace {
/**
 * @brief Reads the log of libtailscale and shows the login URL that it prints when the node has no
 * key. The log is read until the end, so that libtailscale never blocks on a full pipe.
 */
class LoginUrlWatcher {
    int read_fd = -1;
    std::atomic_bool stop{false};
    std::thread reader;

    void run() {
        std::string pending;
        std::string last_url;
        char buffer[1024];
        while (!stop) {
            pollfd entry{read_fd, POLLIN, 0};
            if (poll(&entry, 1, 200) <= 0) {
                continue;
            }
            const ssize_t n = read(read_fd, buffer, sizeof(buffer));
            if (n <= 0) {
                return;
            }
            pending.append(buffer, static_cast<size_t>(n));
            size_t end;
            while ((end = pending.find('\n')) != std::string::npos) {
                const auto url = findUrl(pending.substr(0, end));
                pending.erase(0, end + 1);
                if (!url.empty() && url != last_url) {
                    last_url = url;
                    CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING,
                                     "No auth_key is configured: open this URL to add this node "
                                     "to the tailnet: %s",
                                     url.c_str());
                }
            }
        }
    }

  public:
    /// @return the URL that follows "go to: " in a line of the log of libtailscale, or ""
    static std::string findUrl(const std::string &line) {
        const std::string marker = "go to: ";
        const auto at            = line.find(marker);
        if (at == std::string::npos) {
            return "";
        }
        const auto start = at + marker.size();
        const auto end   = line.find_first_of(" \t\r", start);
        const auto url   = line.substr(start, end == std::string::npos ? end : end - start);
        return url.rfind("http", 0) == 0 ? url : "";
    }

    /// @return the descriptor to give to tailscale_set_logfd, or -1 if there is no pipe
    int start() {
        int fds[2];
        if (pipe(fds) != 0) {
            return -1;
        }
        read_fd = fds[0];
        reader  = std::thread([this] { run(); });
        return fds[1]; // belongs to libtailscale since tailscale_set_logfd
    }

    ~LoginUrlWatcher() {
        stop = true;
        if (reader.joinable()) {
            reader.join();
        }
        if (read_fd >= 0) {
            close(read_fd);
        }
    }
};
} // namespace

/**
 * @brief The Transport of the server: a userspace WireGuard node, made with libtailscale, that
 * joins a Headscale tailnet without root and without a TUN device. It joins in the constructor and
 * leaves in the destructor.
 */
class TailnetBackend::LibtailscaleTransport : public TailnetBackend::Transport {
    /// Where the node keeps its keys: locked until the node has left the tailnet
    TailnetIdentity identity;
    /// Handle of the node in libtailscale (`tailscale` of tailscale.h)
    int server;
    /// Whether the node has left the tailnet
    std::atomic_bool closed{false};
    /// Only with no key: shows the URL that adds the node to the tailnet
    std::unique_ptr<LoginUrlWatcher> login_watcher;
    /// Address and password of the LocalAPI of this node, on the loopback interface
    std::string local_api_address;
    std::string local_api_password;

    /// @return The last error that libtailscale reported for the node
    std::string last_error() const;

  public:
    /// @throws std::runtime_error If the node cannot join the tailnet.
    LibtailscaleTransport(const std::string &control_url, const std::string &auth_key,
                          const std::string &hostname, const std::string &state_dir);

    ~LibtailscaleTransport() override;

    int listen(unsigned int port) override;

    int accept(int listener) override;

    int dial(const std::string &host, unsigned int port) override;

    void leave() override;

    /// @throws std::runtime_error If the LocalAPI of the node is not available, or does not answer
    std::string status() override;
};

TailnetBackend::LibtailscaleTransport::LibtailscaleTransport(const std::string &control_url,
                                                             const std::string &auth_key,
                                                             const std::string &hostname,
                                                             const std::string &state_dir)
    : identity(state_dir, hostname), server(tailscale_new()) {
    // Without a key the node logs in by a URL, which libtailscale writes in its log
    int log_fd = -1;
    if (auth_key.empty()) {
        login_watcher = std::make_unique<LoginUrlWatcher>();
        log_fd        = login_watcher->start();
    }
    // The messages of the failures below never contain the key
    if (tailscale_set_dir(server, identity.path().c_str()) != 0 ||
        tailscale_set_hostname(server, hostname.c_str()) != 0 ||
        (!auth_key.empty() && tailscale_set_authkey(server, auth_key.c_str()) != 0) ||
        tailscale_set_control_url(server, control_url.c_str()) != 0 ||
        // With a key the node disappears from Headscale when the server stops. Without one it
        // stays, with its identity, so that the next start does not enroll again
        tailscale_set_ephemeral(server, auth_key.empty() ? 0 : 1) != 0 ||
        tailscale_set_logfd(server, log_fd) != 0) {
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
    if (tailscale_loopback(server, address, sizeof(address), proxy_password, api_password) == 0) {
        local_api_address  = address;
        local_api_password = api_password;
    }
}

TailnetBackend::LibtailscaleTransport::~LibtailscaleTransport() { LibtailscaleTransport::leave(); }

void TailnetBackend::LibtailscaleTransport::leave() {
    if (!closed.exchange(true)) {
        tailscale_close(server);
    }
}

std::string TailnetBackend::LibtailscaleTransport::last_error() const {
    char message[512] = {0};
    tailscale_errmsg(server, message, sizeof(message));
    return message;
}

int TailnetBackend::LibtailscaleTransport::listen(const unsigned int port) {
    tailscale_listener listener = -1;
    if (tailscale_listen(server, "tcp", (":" + std::to_string(port)).c_str(), &listener) != 0) {
        return -1;
    }
    return listener;
}

int TailnetBackend::LibtailscaleTransport::accept(const int listener) {
    tailscale_conn connection = -1;
    return tailscale_accept(listener, &connection) == 0 ? connection : -1;
}

int TailnetBackend::LibtailscaleTransport::dial(const std::string &host, const unsigned int port) {
    tailscale_conn connection = -1;
    const std::string address = host + ":" + std::to_string(port);
    return tailscale_dial(server, "tcp", address.c_str(), &connection) == 0 ? connection : -1;
}

std::string TailnetBackend::LibtailscaleTransport::status() {
    if (local_api_address.empty()) {
        throw std::runtime_error("the local API of the tailnet node is not available");
    }
    // The node is in this process: never through a proxy
    return HttpClient::get("http://" + local_api_address + "/localapi/v0/status",
                           "Sec-Tailscale: localapi", ":" + local_api_password, false);
}

std::unique_ptr<TailnetBackend::Transport>
TailnetBackend::joinTailnet(const std::string &control_url, const std::string &auth_key,
                            const std::string &hostname, const std::string &state_dir) {
    return std::make_unique<LibtailscaleTransport>(control_url, auth_key, hostname, state_dir);
}

#include "remote/backend/tailnet.hpp"

#include <atomic>
#include <chrono>
#include <stdexcept>
#include <string>
#include <thread>

#include <curl/curl.h>
#include <poll.h>
#include <unistd.h>

#include <tailscale.h>

#include "remote/discovery.hpp"
#include "utils/common.hpp"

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

/// Joins the tailnet in the constructor and leaves it in the destructor
class LibtailscaleTransport : public TailnetTransport {
    tailscale server;
    LoginUrlWatcher login_watcher;
    /// Address and password of the LocalAPI of this node, on the loopback interface
    std::string local_api_address;
    std::string local_api_password;

    std::string last_error() const {
        char message[512] = {0};
        tailscale_errmsg(server, message, sizeof(message));
        return message;
    }

    /**
     * @brief Ask Headscale for a tag through the local API of the node (PATCH /prefs).
     * @return false if the request failed
     */
    bool advertise_tag(const std::string &tag) {
        CURL *curl = curl_easy_init();
        if (curl == nullptr) {
            return false;
        }
        const std::string url  = "http://" + local_api_address + "/localapi/v0/prefs";
        const std::string body = R"({"AdvertiseTags":[")" + tag + R"("],"AdvertiseTagsSet":true})";
        const std::string credential = ":" + local_api_password;
        curl_slist *headers          = curl_slist_append(nullptr, "Sec-Tailscale: localapi");
        headers                      = curl_slist_append(headers, "Content-Type: application/json");
        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "PATCH");
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.c_str());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));
        curl_easy_setopt(curl, CURLOPT_USERPWD, credential.c_str());
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION,
                         +[](char *, size_t size, size_t count, void *) { return size * count; });
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        const CURLcode result = curl_easy_perform(curl);
        long http_status      = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_status);
        curl_slist_free_all(headers);
        curl_easy_cleanup(curl);
        return result == CURLE_OK && http_status == 200;
    }

  public:
    LibtailscaleTransport(const std::string &control_url, const std::string &auth_key,
                          const std::string &hostname, const std::string &state_dir,
                          const std::string &tag)
        : server(tailscale_new()) {
        // Without a key the node logs in by a URL, which libtailscale writes in its log
        const int log_fd = auth_key.empty() ? login_watcher.start() : -1;
        // The messages of the failures below never contain the key
        if (tailscale_set_dir(server, state_dir.c_str()) != 0 ||
            tailscale_set_hostname(server, hostname.c_str()) != 0 ||
            (!auth_key.empty() && tailscale_set_authkey(server, auth_key.c_str()) != 0) ||
            tailscale_set_control_url(server, control_url.c_str()) != 0 ||
            // With a key the node disappears from Headscale when the server stops. Without one it
            // stays, with its identity in state_dir, so that the next start does not enroll again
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
        if (tailscale_loopback(server, address, sizeof(address), proxy_password, api_password) ==
            0) {
            local_api_address  = address;
            local_api_password = api_password;
        }
        if (!tag.empty()) {
            // Headscale gives the tag only if the policy allows it, and says nothing otherwise:
            // look at the node to tell the user
            bool has_tag = false;
            if (!local_api_address.empty() && advertise_tag(tag)) {
                for (int i = 0; i < 20 && !has_tag; ++i) {
                    try {
                        has_tag = tailnet_status_has_tag(status(), tag);
                    } catch (const std::exception &) {
                    }
                    if (!has_tag) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(250));
                    }
                }
            }
            if (!has_tag) {
                CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING,
                                 "This node did not get the tag %s: add it in tagOwners of the "
                                 "Headscale policy for the user of the node, or tag the node by "
                                 "hand",
                                 tag.c_str());
            }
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
                                                              const std::string &state_dir,
                                                              const std::string &tag) {
    return std::make_unique<LibtailscaleTransport>(control_url, auth_key, hostname, state_dir,
                                                   tag);
}

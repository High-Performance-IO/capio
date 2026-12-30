/**
 * @file tailnet_node.cpp
 * @brief `TailnetNode` implementation over `libtailscale` and interactive login URL watcher.
 */
#include "remote/backend/tailnet/node.hpp"

#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <thread>
#include <utility>

#include <tailscale.h>

#include "remote/backend/tailnet/status.hpp"

/// @brief Shows the login URL of a node that joins without a key: it is in the status of the node
class TailnetNode::LoginUrlWatcher {
    TailnetNode &_owner;           ///< the node that joins
    ShowLoginUrl _show;            ///< shows a URL to the user
    std::mutex _mutex;             ///< protects _joined
    std::condition_variable _wake; ///< notified when _joined changes
    bool _joined = false;          ///< whether there is nothing to show any more
    std::thread _reader;           ///< the thread of _run()

    /// @brief Show each new URL, until the node has joined
    void _run() {
        std::string last;
        std::unique_lock lock(_mutex);
        while (!_wake.wait_for(lock, std::chrono::milliseconds(500), [this] { return _joined; })) {
            lock.unlock();
            std::string url;
            try {
                url = tailnet_login_url(_owner.status());
            } catch (const std::runtime_error &) {
                // the node does not answer yet
            }
            if (!url.empty() && url != last) {
                last = url;
                _show(url);
            }
            lock.lock();
        }
    }

  public:
    /**
     * @brief Start polling @p owner for login URLs and pass each new URL to @p show.
     * @param owner Tailnet node currently executing `tailscale_up()`.
     * @param show Callback invoked whenever a new non-empty login URL appears.
     */
    LoginUrlWatcher(TailnetNode &owner, ShowLoginUrl show)
        : _owner(owner), _show(std::move(show)), _reader([this] { _run(); }) {}

    /// @brief Stop polling and join the watcher thread once `tailscale_up()` completes.
    ~LoginUrlWatcher() {
        {
            const std::lock_guard guard(_mutex);
            _joined = true;
        }
        _wake.notify_all();
        _reader.join();
    }
};

TailnetNode::TailnetNode(const std::string &control_url, const std::string &auth_key,
                         const std::string &hostname, const std::string &state_dir,
                         ShowLoginUrl show_login_url)
    : _identity(state_dir, hostname), _node(tailscale_new()) {
    // The messages of the failures below never contain the key
    if (tailscale_set_dir(_node, _identity.path().c_str()) != 0 ||
        tailscale_set_hostname(_node, hostname.c_str()) != 0 ||
        (!auth_key.empty() && tailscale_set_authkey(_node, auth_key.c_str()) != 0) ||
        tailscale_set_control_url(_node, control_url.c_str()) != 0 ||
        // With a key the node is ephemeral; without one it stays, for the next start
        tailscale_set_ephemeral(_node, auth_key.empty() ? 0 : 1) != 0 ||
        tailscale_set_logfd(_node, -1) != 0) {
        const auto error = _lastError();
        tailscale_close(_node);
        throw std::runtime_error("tailnet configuration failed: " + error);
    }
    int joined;
    {
        std::optional<LoginUrlWatcher> watcher;
        if (auth_key.empty()) {
            watcher.emplace(*this, std::move(show_login_url));
        }
        joined = tailscale_up(_node);
    }
    if (joined != 0) {
        const auto error = _lastError();
        tailscale_close(_node);
        throw std::runtime_error("cannot join the tailnet: " + error);
    }
}

TailnetNode::~TailnetNode() { leave(); }

void TailnetNode::leave() {
    if (!_closed.exchange(true)) {
        tailscale_close(_node);
    }
}

std::string TailnetNode::_lastError() const {
    char message[512] = {0};
    tailscale_errmsg(_node, message, sizeof(message));
    return message;
}

int TailnetNode::listen(const unsigned int port) {
    tailscale_listener listener = -1;
    if (tailscale_listen(_node, "tcp", (":" + std::to_string(port)).c_str(), &listener) != 0) {
        return -1;
    }
    return listener;
}

int TailnetNode::accept(const int listener) {
    tailscale_conn connection = -1;
    return tailscale_accept(listener, &connection) == 0 ? connection : -1;
}

int TailnetNode::dial(const std::string &host, const unsigned int port) {
    tailscale_conn connection = -1;
    const std::string address = host + ":" + std::to_string(port);
    return tailscale_dial(_node, "tcp", address.c_str(), &connection) == 0 ? connection : -1;
}

std::string TailnetNode::status() {
    char *json = nullptr;
    if (tailscale_status_json(_node, &json) != 0) {
        throw std::runtime_error("cannot read the status of the tailnet node: " + _lastError());
    }
    const std::unique_ptr<char, decltype(&std::free)> owner(json, &std::free);
    return json;
}

/**
 * @file home_node_service.cpp
 * @brief `HomeNodeService` implementation for file-location tracking, broadcasts, and peer
 * queries.
 */
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>
#include <unistd.h>
#include <vector>

#include "calf/StdOutLogger.h"
#include "calf/StlLogger.h"
#include "common/requests.hpp"
#include "remote/home_node_service.hpp"
#include "remote/requests.hpp"
#include "storage/manager.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/filesystem.hpp"
#include "utils/runtime_configuration.hpp"
#include "utils/server_state.hpp"

namespace {

/**
 * @brief Collect the node names of all connected peer servers, excluding this server.
 * @return Vector of peer server node names from `Backend::get_nodes()`.
 */
std::vector<std::string> other_servers() {
    std::vector<std::string> servers;
    for (const auto &node : backend->get_nodes()) {
        if (node != backend->get_node_name()) {
            servers.push_back(node);
        }
    }
    return servers;
}

} // namespace

std::size_t HomeNodeService::_broadcast(const std::string &message) {
    const auto servers = other_servers();
    for (const auto &server : servers) {
        backend->send_request(message.c_str(), static_cast<int>(message.size()), server);
    }
    return servers.size();
}

void HomeNodeService::make(const RuntimeConfiguration &configuration) {
    home_node_service = new HomeNodeService(configuration.getLocationQueryTimeout(),
                                            configuration.getLocationRequeryInterval());
}

HomeNodeService::HomeNodeService(const std::chrono::milliseconds query_timeout,
                                 const std::chrono::milliseconds requery_interval)
    : _query_timeout(query_timeout), _requery_interval(requery_interval) {}

std::optional<std::string> HomeNodeService::getHome(const std::filesystem::path &path) const {
    START_LOG(gettid(), "call(path=%s)", path.c_str());
    const std::lock_guard lg(_mutex);
    if (const auto it = _homes.find(path); it != _homes.end()) {
        LOG("path %s is on node %s", path.c_str(), it->second.c_str());
        return it->second;
    }
    LOG("path %s is not known to this server", path.c_str());
    return {};
}

std::optional<std::string> HomeNodeService::lookup(const std::filesystem::path &path) {
    START_LOG(gettid(), "call(path=%s)", path.c_str());

    const auto servers = other_servers();
    long query_id;
    {
        const std::lock_guard lg(_mutex);
        if (const auto it = _homes.find(path); it != _homes.end()) {
            return it->second;
        }
        if (servers.empty()) {
            return {};
        }
        // Registered before any request is sent, so that no answer arrives before its query
        query_id = _next_query_id++;
        _queries.emplace(query_id, Query{servers.size(), {}});
    }

    const std::string message = server_request(CAPIO_SERVER_REQUEST_LOCATION_QUERY, path, query_id);
    for (const auto &server : servers) {
        backend->send_request(message.c_str(), static_cast<int>(message.size()), server);
    }

    std::unique_lock lock(_mutex);
    const bool answered = _changed.wait_for(lock, _query_timeout, [this, query_id, &path] {
        const auto &query = _queries.at(query_id);
        return query.home || query.awaited == 0 || _homes.find(path) != _homes.end();
    });
    const Query query   = _queries.at(query_id);
    _queries.erase(query_id);
    if (!answered) {
        LOG("lookup of %s timed out with %zu answers missing", path.c_str(), query.awaited);
    }

    if (const auto it = _homes.find(path); it != _homes.end()) {
        return it->second; // announced while this server was asking
    }
    if (query.home) {
        _homes.emplace(path, *query.home);
        return query.home;
    }
    LOG("no running server holds %s", path.c_str());
    return {};
}

std::string HomeNodeService::waitForHome(const std::filesystem::path &path) {
    START_LOG(gettid(), "call(path=%s)", path.c_str());
    while (true) {
        if (auto home = lookup(path)) {
            return *home;
        }
        // The announcement of its creation wakes this wait; asking again now and then covers a
        // server this one could not hear from yet, such as one that connected later.
        std::unique_lock lock(_mutex);
        if (_changed.wait_for(lock, _requery_interval,
                              [this, &path] { return _homes.find(path) != _homes.end(); })) {
            return _homes.at(path);
        }
    }
}

void HomeNodeService::setHome(const std::filesystem::path &path) {
    START_LOG(gettid(), "call(path=%s)", path.c_str());
    {
        const std::lock_guard lg(_mutex);
        _homes[path] = backend->get_node_name();
    }
    _changed.notify_all();
    _broadcast(server_request(CAPIO_SERVER_REQUEST_LOCATION_ANNOUNCE, path));
}

std::optional<std::string> HomeNodeService::_designatedHome(const std::filesystem::path &path) {
    const auto policy = CapioCLEngine::get().getHomeNodePolicy(path);
    if (policy.empty() || policy == "create") {
        return {};
    }
    return policy;
}

bool HomeNodeService::_waitForServer(const std::string &node) const {
    const auto deadline = std::chrono::steady_clock::now() + _query_timeout;
    while (backend->get_nodes().count(node) == 0) {
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return true;
}

bool HomeNodeService::claimHome(const std::filesystem::path &path) {
    START_LOG(gettid(), "call(path=%s)", path.c_str());
    if (const auto home = getHome(path)) {
        return *home == backend->get_node_name();
    }
    std::string home = backend->get_node_name();
    if (const auto designated = _designatedHome(path); designated && *designated != home) {
        if (_waitForServer(*designated)) {
            home = *designated;
        } else {
            CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING,
                             "Home node %s of %s is not connected: the file stays on this node",
                             designated->c_str(), path.c_str());
        }
    }
    bool inserted;
    {
        const std::lock_guard lg(_mutex);
        const auto [it, added] = _homes.emplace(path, home);
        inserted               = added;
        home                   = it->second;
    }
    const bool is_here = home == backend->get_node_name();
    if (inserted) {
        _changed.notify_all();
        if (is_here) {
            _broadcast(server_request(CAPIO_SERVER_REQUEST_LOCATION_ANNOUNCE, path));
        }
    }
    return is_here;
}

bool HomeNodeService::settleConflict(const std::filesystem::path &path, const std::string &other) {
    START_LOG(gettid(), "call(path=%s, other=%s)", path.c_str(), other.c_str());
    const auto designated = _designatedHome(path);
    bool give_up;
    {
        const std::lock_guard lg(_mutex);
        const auto it = _homes.find(path);
        if (it == _homes.end() || it->second != backend->get_node_name()) {
            return false;
        }
        give_up = designated && (*designated == other || *designated == it->second)
                      ? *designated == other
                      : other < it->second;
        if (give_up) {
            it->second = other;
        }
    }
    if (give_up) {
        _changed.notify_all();
    } else {
        _broadcast(server_request(CAPIO_SERVER_REQUEST_LOCATION_ANNOUNCE, path));
    }
    return give_up;
}

bool HomeNodeService::isHomeNode(const std::filesystem::path &path) const {
    return getHome(path) == backend->get_node_name();
}

int HomeNodeService::remove(const std::filesystem::path &path) {
    START_LOG(gettid(), "call(path=%s)", path.c_str());
    bool was_home;
    {
        const std::lock_guard lg(_mutex);
        const auto it = _homes.find(path);
        if (it == _homes.end()) {
            LOG("path %s is not known to this server", path.c_str());
            return 2;
        }
        was_home = it->second == backend->get_node_name();
        _homes.erase(it);
    }
    if (was_home) {
        _broadcast(server_request(CAPIO_SERVER_REQUEST_LOCATION_FORGET, path));
    }
    return 1;
}

void HomeNodeService::rename(const std::filesystem::path &oldpath,
                             const std::filesystem::path &newpath) {
    START_LOG(gettid(), "call(oldpath=%s, newpath=%s)", oldpath.c_str(), newpath.c_str());
    remove(oldpath);
    if (!getHome(newpath)) {
        setHome(newpath);
    }
}

void HomeNodeService::learn(const std::filesystem::path &path, const std::string &home) {
    START_LOG(gettid(), "call(path=%s, home=%s)", path.c_str(), home.c_str());
    {
        const std::lock_guard lg(_mutex);
        const auto [it, inserted] = _homes.emplace(path, home);
        if (!inserted && it->second != backend->get_node_name()) {
            it->second = home;
        }
    }
    _changed.notify_all();
}

bool HomeNodeService::forget(const std::filesystem::path &path, const std::string &home) {
    START_LOG(gettid(), "call(path=%s, home=%s)", path.c_str(), home.c_str());
    const std::lock_guard lg(_mutex);
    if (const auto it = _homes.find(path); it != _homes.end() && it->second == home) {
        _homes.erase(it);
        return true;
    }
    return false;
}

void HomeNodeService::answerQuery(const long query_id, const std::filesystem::path &path,
                                  const std::string &source) const {
    START_LOG(gettid(), "call(query_id=%ld, path=%s, source=%s)", query_id, path.c_str(),
              source.c_str());
    bool holds;
    {
        const std::lock_guard lg(_mutex);
        const auto it = _homes.find(path);
        holds         = it != _homes.end() && it->second == backend->get_node_name();
    }
    const std::string answer =
        server_request(CAPIO_SERVER_REQUEST_LOCATION_ANSWER, path, query_id, holds ? 1 : 0);
    backend->send_request(answer.c_str(), static_cast<int>(answer.size()), source);
}

void HomeNodeService::receiveAnswer(const long query_id, const bool holds,
                                    const std::string &source) {
    START_LOG(gettid(), "call(query_id=%ld, holds=%s, source=%s)", query_id,
              holds ? "true" : "false", source.c_str());
    {
        const std::lock_guard lg(_mutex);
        const auto it = _queries.find(query_id);
        if (it == _queries.end()) {
            LOG("query %ld already ended", query_id);
            return;
        }
        if (holds) {
            it->second.home = source;
        }
        if (it->second.awaited > 0) {
            it->second.awaited--;
        }
    }
    _changed.notify_all();
}

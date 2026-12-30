/**
 * @file client_history.cpp
 * @brief Implementation of ClientHistory bounded client connection tracking.
 */
#include "client-manager/history.hpp"

#include <algorithm>
#include <mutex>

ClientHistory::ClientHistory(const bool keep_history) : _keep_history(keep_history) {
    if (_keep_history) {
        _history.emplace();
    }
}

void ClientHistory::_recordDisconnected(const pid_t tid) {
    const auto client = std::find_if(_history->rbegin(), _history->rend(),
                                     [tid](const PastClient &past) { return past.tid == tid; });
    if (client != _history->rend() && !client->disconnected) {
        client->disconnected = std::chrono::system_clock::now();
    }
}

void ClientHistory::recordConnected(const ClientInfo &client) {
    if (!_keep_history) {
        return;
    }
    const std::unique_lock lock(_mutex);
    _recordDisconnected(client.tid); // the program before the exec
    _history->push_back({client, std::chrono::system_clock::now(), std::nullopt});
    if (_history->size() > _HISTORY_SIZE) {
        _history->pop_front();
    }
}

void ClientHistory::recordDisconnected(const pid_t tid) {
    if (!_keep_history) {
        return;
    }
    const std::unique_lock lock(_mutex);
    _recordDisconnected(tid);
}

std::vector<PastClient> ClientHistory::snapshot() const {
    if (!_keep_history) {
        return {};
    }
    const std::shared_lock lock(_mutex);
    return {_history->begin(), _history->end()};
}

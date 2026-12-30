/**
 * @file remote_replies.cpp
 * @brief `RemoteReplies` implementation for request-ID correlation and server-loss error delivery.
 */
#include "remote/remote_replies.hpp"

#include <climits>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#include "calf/StlLogger.h"
#include "client-manager/manager.hpp"
#include "common/requests.hpp"
#include "remote/backend.hpp"
#include "utils/server_state.hpp"

void RemoteReplies::make() { remote_replies = new RemoteReplies(); }

void RemoteReplies::_fail(const Awaited &awaited) {
    START_LOG(gettid(), "call(tid=%d, server=%s)", awaited.tid, awaited.server.c_str());
    if (awaited.format == ReplyFormat::STAT) {
        struct stat statbuf{};
        statbuf.st_size = CAPIO_REPLY_SERVER_LOST;
        client_manager->replyToClient(awaited.tid, statbuf);
    } else {
        client_manager->replyToClient(awaited.tid, CAPIO_REPLY_SERVER_LOST);
    }
}

std::optional<int> RemoteReplies::expect(const pid_t tid, const std::string &server,
                                         const ReplyFormat format) {
    START_LOG(gettid(), "call(tid=%d, server=%s)", tid, server.c_str());
    int id;
    {
        const std::lock_guard lock(_mutex);
        do {
            _last = _last == INT_MAX ? 1 : _last + 1;
        } while (_awaited.count(_last) != 0);
        id = _last;
        _awaited.emplace(id, Awaited{tid, server, format});
    }
    // Checked after the request is registered: if the server is lost after this check, serverLost()
    // finds the request and answers the client
    if (backend->isConnected(server)) {
        return id;
    }
    LOG("server %s is not connected", server.c_str());
    if (arrived(id)) { // otherwise serverLost() has already answered the client
        _fail({tid, server, format});
    }
    return {};
}

std::optional<pid_t> RemoteReplies::arrived(const int id) {
    START_LOG(gettid(), "call(id=%d)", id);
    const std::lock_guard lock(_mutex);
    const auto awaited = _awaited.find(id);
    if (awaited == _awaited.end()) {
        LOG("the request %d is no longer registered", id);
        return {};
    }
    const pid_t tid = awaited->second.tid;
    _awaited.erase(awaited);
    return tid;
}

void RemoteReplies::serverLost(const std::string &server) {
    START_LOG(gettid(), "call(server=%s)", server.c_str());
    std::vector<Awaited> lost;
    {
        const std::lock_guard lock(_mutex);
        for (auto it = _awaited.begin(); it != _awaited.end();) {
            if (it->second.server == server) {
                lost.push_back(std::move(it->second));
                it = _awaited.erase(it);
            } else {
                ++it;
            }
        }
    }
    for (const auto &awaited : lost) {
        _fail(awaited);
    }
}

void RemoteReplies::forgetClient(const pid_t tid) {
    START_LOG(gettid(), "call(tid=%d)", tid);
    const std::lock_guard lock(_mutex);
    for (auto it = _awaited.begin(); it != _awaited.end();) {
        it = it->second.tid == tid ? _awaited.erase(it) : std::next(it);
    }
}

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>
#include <unistd.h>
#include <vector>

#include "calf/StdOutLogger.h"
#include "calf/StlLogger.h"
#include "client-manager/client_manager.hpp"
#include "common/requests.hpp"
#include "remote/home_node_service.hpp"
#include "storage/manager.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/filesystem.hpp"
#include "utils/thread_manager.hpp"

namespace {

/// @brief How often the home asks CAPIO-CL whether a file it holds was committed
constexpr std::chrono::milliseconds COMMIT_POLL_INTERVAL{100};

/// @brief The other servers this one knows of
std::vector<std::string> other_servers() {
    std::vector<std::string> servers;
    for (const auto &node : backend->get_nodes()) {
        if (node != backend->get_node_name()) {
            servers.push_back(node);
        }
    }
    return servers;
}

/// @brief A request to another server: the code, the fields, and the path (or the paths) last, so
/// that it is the rest of the request and may hold spaces
std::string location_request(const int code, const std::string &fields,
                             const std::filesystem::path &path) {
    char code_str[16];
    snprintf(code_str, sizeof(code_str), "%04d ", code);
    std::string message = code_str + fields + path.native();
    // The backends send message_len bytes (MTCL) or message_len + 1 (MPI): end the message with
    // a terminator of its own, so that both read only what the string holds.
    message.push_back('\0');
    return message;
}

/// @brief The fields and paths of a rename request: "<tid> [<result>] <old size> " and both paths
std::string rename_fields(const std::string &fields, const std::filesystem::path &oldpath) {
    return fields + std::to_string(oldpath.native().size()) + " ";
}

/// @brief A key no virtual path can name (they all start with "/"), for a file that lost its name
/// but may still be open
std::string nameless_file_key() {
    static std::atomic<unsigned long> count = 0;
    return "left:" + std::to_string(++count);
}

} // namespace

HomeNodeService::HomeNodeService(const std::chrono::milliseconds query_timeout,
                                 const std::chrono::milliseconds requery_interval)
    : _query_timeout(query_timeout), _requery_interval(requery_interval) {}

void HomeNodeService::_send(const int code, const std::string &fields,
                            const std::filesystem::path &path, const std::string &target) {
    START_LOG(gettid(), "call(code=%d, fields=%s, path=%s, target=%s)", code, fields.c_str(),
              path.c_str(), target.c_str());
    const std::string message = location_request(code, fields, path);
    backend->send_request(message.c_str(), static_cast<int>(message.size()), target);
}

std::size_t HomeNodeService::_broadcast(const int code, const std::string &fields,
                                        const std::filesystem::path &path) {
    START_LOG(gettid(), "call(code=%d, fields=%s, path=%s)", code, fields.c_str(), path.c_str());
    const auto servers = other_servers();
    for (const auto &server : servers) {
        _send(code, fields, path, server);
    }
    return servers.size();
}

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

    const std::string fields = std::to_string(query_id) + " ";
    for (const auto &server : servers) {
        _send(CAPIO_SERVER_REQUEST_LOCATION_QUERY, fields, path, server);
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
    _broadcast(CAPIO_SERVER_REQUEST_LOCATION_ANNOUNCE, "", path);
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
            _broadcast(CAPIO_SERVER_REQUEST_LOCATION_ANNOUNCE, "", path);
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
        _broadcast(CAPIO_SERVER_REQUEST_LOCATION_ANNOUNCE, "", path);
    }
    return give_up;
}

bool HomeNodeService::isHeldElsewhere(const std::filesystem::path &path) const {
    const auto home = getHome(path);
    return home && *home != backend->get_node_name();
}

void HomeNodeService::forwardData(const std::filesystem::path &path, const CapioFile &c_file,
                                  off64_t offset, const off64_t end) {
    START_LOG(gettid(), "call(path=%s, offset=%ld, end=%ld)", path.c_str(), offset, end);
    const auto home = getHome(path);
    if (!home || *home == backend->get_node_name()) {
        return;
    }
    if (offset >= end) {
        _send(CAPIO_SERVER_REQUEST_WRITE, std::to_string(offset) + " 0 ", path, *home);
        return;
    }
    while (offset < end) {
        const off64_t nbytes = std::min<off64_t>(end - offset, backend->max_file_transfer_size());
        const std::string message =
            location_request(CAPIO_SERVER_REQUEST_WRITE,
                             std::to_string(offset) + " " + std::to_string(nbytes) + " ", path);
        backend->send_file(message.c_str(), static_cast<int>(message.size()),
                           c_file.getBuffer() + offset, nbytes, *home);
        offset += nbytes;
    }
}

void HomeNodeService::forwardClose(const std::filesystem::path &path) {
    if (const auto home = getHome(path); home && *home != backend->get_node_name()) {
        _send(CAPIO_SERVER_REQUEST_CLOSE, "", path, *home);
    }
}

void HomeNodeService::publishCommit(const std::filesystem::path &path) const {
    if (isHeldElsewhere(path)) {
        CapioCLEngine::get().setCommitted(path);
    }
}

void HomeNodeService::watchCommit(const std::filesystem::path &path) {
    thread_manager().startWaiter(
        thread_name("commit", path, backend->get_node_name(), "CAPIO-CL"), [path] {
            // CAPIO-CL tells nothing when a file is committed: it is asked, until the file is
            // committed, removed, or the server stops
            while (!thread_manager().stopped()) {
                const auto c_file = storage_manager->tryGet(path);
                if (!c_file) {
                    return;
                }
                if (c_file->get().isCommitted()) {
                    return; // by its close
                }
                if (CapioCLEngine::get().isCommitted(path)) {
                    c_file->get().setCommitted();
                    c_file->get().dump();
                    return;
                }
                std::this_thread::sleep_for(COMMIT_POLL_INTERVAL);
            }
        });
}

void HomeNodeService::receiveData(const std::filesystem::path &path, const std::string &source,
                                  const off64_t offset, const off64_t nbytes) {
    START_LOG(gettid(), "call(path=%s, source=%s, offset=%ld, nbytes=%ld)", path.c_str(),
              source.c_str(), offset, nbytes);
    const auto existing = storage_manager->tryGet(path);
    CapioFile &c_file   = existing ? existing->get() : storage_manager->addFile(path);
    if (nbytes > 0) {
        c_file.createBuffer(path, true);
        if (offset + nbytes > c_file.getBufSize()) {
            c_file.expandBuffer(offset + nbytes);
        }
        c_file.readFromNode(source, offset, nbytes);
        c_file.insertSector(offset, offset + nbytes);
    }
    if (c_file.claimFirstWrite()) {
        if (claimHome(path)) {
            storage_manager->updateDirectory(-1, path);
        }
        watchCommit(path);
    }
}

void HomeNodeService::receiveClose(const std::filesystem::path &path) {
    START_LOG(gettid(), "call(path=%s)", path.c_str());
    const auto existing = storage_manager->tryGet(path);
    if (!existing) {
        LOG("file was removed");
        return;
    }
    CapioFile &c_file = existing->get();
    c_file.open(); // the close of the other server: it leaves the descriptors open here alone
    c_file.close();
    if (CapioCLEngine::get().getCommitRule(path) == capiocl::commitRules::ON_CLOSE &&
        c_file.closed()) {
        c_file.setCommitted();
        c_file.dump();
    }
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
        _broadcast(CAPIO_SERVER_REQUEST_LOCATION_FORGET, "", path);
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

void HomeNodeService::setHome(const std::filesystem::path &path, const std::string &home) {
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

bool HomeNodeService::dropHome(const std::filesystem::path &path, const std::string &home) {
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
    _send(CAPIO_SERVER_REQUEST_LOCATION_ANSWER,
          std::to_string(query_id) + " " + (holds ? "1" : "0") + " ", path, source);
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

std::optional<std::string> HomeNodeService::_remoteHome(const std::filesystem::path &path) {
    auto home = getHome(path);
    if (!home && !storage_manager->tryGet(path)) {
        home = lookup(path);
    }
    if (home && *home != backend->get_node_name()) {
        return home;
    }
    return {};
}

long HomeNodeService::_unlinkHere(const std::filesystem::path &path) {
    const auto c_file = storage_manager->tryGet(path);
    if (!c_file) {
        return -1;
    }
    if (c_file->get().deletable()) {
        storage_manager->remove(path);
        storage_manager->removeFromDirectory(path);
        remove(path);
    }
    return 0;
}

void HomeNodeService::_dropReplaced(const std::filesystem::path &path) {
    const auto home = getHome(path);
    if (home && *home != backend->get_node_name()) {
        _send(CAPIO_SERVER_REQUEST_UNLINK, "-1 ", path, *home);
        dropHome(path, *home);
    } else if (home) {
        remove(path);
    }
    if (const auto c_file = storage_manager->tryGet(path)) {
        if (c_file->get().deletable()) {
            storage_manager->remove(path);
        } else {
            storage_manager->rename(path, nameless_file_key());
        }
    }
    storage_manager->removeFromDirectory(path);
}

long HomeNodeService::_renameHere(const int tid, const std::filesystem::path &oldpath,
                                  const std::filesystem::path &newpath) {
    if (!storage_manager->tryGet(oldpath)) {
        return 1;
    }
    if (oldpath == newpath) {
        return 0; // it must not be dropped as the file it replaces
    }
    _dropReplaced(newpath);
    storage_manager->rename(oldpath, newpath);
    // The files produced under the old name are committed under the new one
    if (tid < 0) {
        client_manager->renameProducedFiles(oldpath, newpath);
    } else if (const auto &produced = client_manager->getProducedFiles(tid);
               produced.find(oldpath) != produced.end()) {
        client_manager->removeProducedFile(tid, oldpath);
        client_manager->registerProducedFile(tid, newpath);
    }
    storage_manager->removeFromDirectory(oldpath);
    if (storage_manager->tryGet(get_parent_dir_path(newpath))) {
        storage_manager->updateDirectory(tid, newpath);
    }
    rename(oldpath, newpath);
    return 0;
}

long HomeNodeService::_leaveHere(const int tid, const std::filesystem::path &oldpath) {
    if (!storage_manager->tryGet(oldpath)) {
        return 1;
    }
    storage_manager->rename(oldpath, nameless_file_key());
    if (tid < 0) {
        client_manager->forgetProducedFiles(oldpath);
    } else {
        client_manager->removeProducedFile(tid, oldpath);
    }
    storage_manager->removeFromDirectory(oldpath);
    remove(oldpath);
    return 0;
}

void HomeNodeService::unlinkFile(const int tid, const std::filesystem::path &path) {
    START_LOG(gettid(), "call(tid=%d, path=%s)", tid, path.c_str());
    if (const auto home = _remoteHome(path)) {
        _send(CAPIO_SERVER_REQUEST_UNLINK, std::to_string(tid) + " ", path, *home);
        return;
    }
    client_manager->replyToClient(tid, _unlinkHere(path));
}

void HomeNodeService::renameFile(const int tid, const std::filesystem::path &oldpath,
                                 const std::filesystem::path &newpath) {
    START_LOG(gettid(), "call(tid=%d, oldpath=%s, newpath=%s)", tid, oldpath.c_str(),
              newpath.c_str());
    if (const auto home = _remoteHome(oldpath)) {
        _send(CAPIO_SERVER_REQUEST_RENAME, rename_fields(std::to_string(tid) + " ", oldpath),
              oldpath.native() + newpath.native(), *home);
        return;
    }
    client_manager->replyToClient(tid, newpath.empty() ? _leaveHere(tid, oldpath)
                                                       : _renameHere(tid, oldpath, newpath));
}

void HomeNodeService::serveUnlink(const int tid, const std::filesystem::path &path,
                                  const std::string &source) {
    START_LOG(gettid(), "call(tid=%d, path=%s, source=%s)", tid, path.c_str(), source.c_str());
    const bool is_home = getHome(path) == backend->get_node_name();
    if (tid < 0) {
        if (is_home) {
            _dropReplaced(path);
        }
        return;
    }
    const long result = is_home ? _unlinkHere(path) : -1;
    _send(CAPIO_SERVER_REQUEST_UNLINK_REPLY,
          std::to_string(tid) + " " + std::to_string(result) + " ", path, source);
}

void HomeNodeService::serveRename(const int tid, const std::filesystem::path &oldpath,
                                  const std::filesystem::path &newpath, const std::string &source) {
    START_LOG(gettid(), "call(tid=%d, oldpath=%s, newpath=%s, source=%s)", tid, oldpath.c_str(),
              newpath.c_str(), source.c_str());
    long result = 1;
    if (getHome(oldpath) == backend->get_node_name()) {
        result = newpath.empty() ? _leaveHere(-1, oldpath) : _renameHere(-1, oldpath, newpath);
    }
    _send(CAPIO_SERVER_REQUEST_RENAME_REPLY,
          rename_fields(std::to_string(tid) + " " + std::to_string(result) + " ", oldpath),
          oldpath.native() + newpath.native(), source);
}

void HomeNodeService::completeRename(const int tid, const long result,
                                     const std::filesystem::path &oldpath,
                                     const std::filesystem::path &newpath) {
    START_LOG(gettid(), "call(tid=%d, result=%ld, oldpath=%s, newpath=%s)", tid, result,
              oldpath.c_str(), newpath.c_str());
    if (result == 0 && !newpath.empty()) {
        client_manager->renameProducedFiles(oldpath, newpath);
        // Descriptors open here on the old name follow the file
        if (storage_manager->tryGet(oldpath) && !storage_manager->tryGet(newpath)) {
            storage_manager->rename(oldpath, newpath);
        }
    }
    client_manager->replyToClient(tid, result);
}

void HomeNodeService::onAnnounce(const std::filesystem::path &path, const std::string &source) {
    START_LOG(gettid(), "call(path=%s, source=%s)", path.c_str(), source.c_str());
    const auto c_file = storage_manager->tryGet(path);
    if (!c_file || c_file->get().isDirectory() || getHome(path) != backend->get_node_name()) {
        setHome(path, source);
        return;
    }
    // Both servers created the file before hearing from each other: only one keeps it, and gets
    // what the other one wrote
    if (settleConflict(path, source)) {
        storage_manager->removeFromDirectory(path);
        const auto sectors = c_file->get().getSectors();
        forwardData(path, c_file->get(), 0, 0);
        for (const auto &[start, end] : sectors) {
            forwardData(path, c_file->get(), start, end);
        }
        if (c_file->get().isCommitted()) {
            publishCommit(path);
        }
    }
}

void HomeNodeService::onForget(const std::filesystem::path &path, const std::string &source) {
    START_LOG(gettid(), "call(path=%s, source=%s)", path.c_str(), source.c_str());
    if (!dropHome(path, source)) {
        return;
    }
    // Drop what this server kept of the file, such as data read from it, so that a new file of the
    // same name does not find it. A file still open here keeps it, as an unlinked file does.
    if (const auto c_file = storage_manager->tryGet(path);
        c_file && !c_file->get().isDirectory() && c_file->get().deletable()) {
        storage_manager->remove(path);
        storage_manager->removeFromDirectory(path);
    }
}

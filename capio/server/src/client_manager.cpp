/**
 * @file client_manager.cpp
 * @brief Implementation of ClientManager client registration, IPC reply helpers, and producer
 * tracking.
 */
#include <algorithm>

#include "client-manager/manager.hpp"

#include "calf/StdOutLogger.h"
#include "calf/StlLogger.h"
#include "common/constants.hpp"
#include "common/queue.hpp"
#include "remote/remote_replies.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/common.hpp"
#include "utils/filesystem.hpp"
#include "utils/runtime_configuration.hpp"
#include "utils/server_state.hpp"
#include "utils/thread_manager.hpp"

void ClientManager::make() { client_manager = new ClientManager(); }

ClientManager::ClientManager()
    : _channels(CapioCLEngine::get()), _history(RuntimeConfiguration::get().getControlEnabled()) {
    CALF_PRINT_COLOR(CALF_CLI_LEVEL_STATUS, "initialization completed.");
}

ClientManager::~ClientManager() { CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "teardown completed."); }

void ClientManager::registerClient(pid_t tid, const std::string &app_name, const bool wait,
                                   const pid_t pid, const char variant) {
    START_LOG(gettid(), "call(tid=%ld, app_name=%s, pid=%ld)", tid, app_name.c_str(), pid);
    _channels.openDataBuffers(tid, RuntimeConfiguration::get(), CapioCLEngine::get());
    app_names.emplace(tid, app_name);
    const ClientInfo client{tid, pid < 0 ? tid : pid, app_name, variant};
    {
        const std::unique_lock lock(_clients_mutex);
        _clients.insert_or_assign(tid, client); // an exec registers the thread again
        files_created_by_producer.emplace(tid, std::initializer_list<std::string>{});
        _history.recordConnected(client);
    }
    files_created_by_app_name.emplace(app_name, std::initializer_list<std::string>{});

    _channels.openReplies(tid, CapioCLEngine::get());

    DBG(tid, [](const int tid_app, const std::string &app_name_) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_INFO, "Registered PID %d with app name %s", tid_app,
                         app_name_.c_str());
    }(tid, app_name));

    if (wait) {
        const auto answer = [this, tid] { replyToClient(tid, 1); };
        thread_manager().startReleasable(
            {"clone of " + std::to_string(tid) + ": its parent lets it continue", tid}, answer,
            [this, target_tid = tid] { _clone_gate.wait(target_tid); }, answer);
    }
}

void ClientManager::unlockClonedChild(const pid_t tid) { _clone_gate.allow(tid); }

void ClientManager::removeClient(const pid_t tid) {
    START_LOG(gettid(), "call(tid=%ld)", tid);
    _channels.closeDataBuffers(tid);
    // Its parent also announces a child that execed and did not wait: the next client with this
    // id must not find that
    _clone_gate.forget(tid);
    const std::string &app_name = this->getAppName(tid);
    remote_replies->forgetClient(tid);
    {
        const std::unique_lock lock(_clients_mutex);
        _clients.erase(tid);
        files_created_by_producer.erase(tid);
        _history.recordDisconnected(tid);
    }
    // The app keeps producing while one of its clients is alive
    if (std::none_of(files_created_by_producer.begin(), files_created_by_producer.end(),
                     [&](const auto &client) { return getAppName(client.first) == app_name; })) {
        files_created_by_app_name.erase(app_name);
    }

    _channels.closeReplies(tid);
    DBG(tid, [&](const int tid_app, const std::string &app_name) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "Removed PID %d with app name %s", tid_app,
                         app_name.c_str());
    }(tid, app_name));
}

void ClientManager::replyToClientWithData(const pid_t tid, const off64_t end_offset,
                                          const char *data, const off64_t size) {
    _channels.replyToClientWithData(tid, end_offset, data, size);
}

// NOTE: do not use const reference for path here as the emplace method leaves the original in an
// invalid state
void ClientManager::registerProducedFile(const pid_t tid, std::string path) {
    START_LOG(gettid(), "call(tid=%ld, path=%s)", tid, path.c_str());
    if (const auto itm = files_created_by_producer.find(tid);
        itm != files_created_by_producer.end()) {
        const std::unique_lock lock(_clients_mutex);
        itm->second.insert(path);
    } else {
        LOG("Error: tid is not present in files_created_by_producers map");
        return;
    }
    const std::string &app_name = this->getAppName(tid);
    if (const auto itm = files_created_by_app_name.find(app_name);
        itm != files_created_by_app_name.end()) {
        itm->second.insert(path);

    } else {
        LOG("Error: app_name is not present in files_created_by_app_name map");
    }
}

void ClientManager::removeProducedFile(const pid_t tid, const std::filesystem::path &path) {
    if (const auto itm = files_created_by_producer.find(tid);
        itm != files_created_by_producer.end()) {
        const std::unique_lock lock(_clients_mutex);
        itm->second.erase(path.c_str());
    }

    const std::string &app_name = this->getAppName(tid);
    if (const auto itm = files_created_by_app_name.find(app_name);
        itm != files_created_by_app_name.end()) {
        itm->second.erase(path.c_str());
    }
}

bool ClientManager::isProducer(const pid_t tid, const std::filesystem::path &path) const {
    bool is_producer = false;

    if (const auto itm = files_created_by_producer.find(tid);
        itm != files_created_by_producer.end()) {
        is_producer |= itm->second.count(path.native()) != 0;
    }

    const std::string &app_name = this->getAppName(tid);
    if (const auto itm = files_created_by_app_name.find(app_name);
        itm != files_created_by_app_name.end()) {
        is_producer |= itm->second.count(path.native()) != 0;
    }

    return is_producer;
}

bool ClientManager::hasProducer(const std::filesystem::path &path) const {
    return std::any_of(files_created_by_app_name.begin(), files_created_by_app_name.end(),
                       [&](const auto &group) { return group.second.count(path.native()) != 0; });
}

void ClientManager::renameProducedFiles(const std::string &from, const std::string &to) {
    const auto rename_in = [&](std::unordered_set<std::string> &files) {
        std::vector<std::string> moved;
        for (auto file = files.begin(); file != files.end();) {
            if (is_at_or_below(*file, from)) {
                moved.push_back(to + file->substr(from.size()));
                file = files.erase(file);
            } else {
                ++file;
            }
        }
        files.insert(moved.begin(), moved.end());
    };
    const std::unique_lock lock(_clients_mutex);
    for (auto &[tid, files] : files_created_by_producer) {
        rename_in(files);
    }
    for (auto &[group, files] : files_created_by_app_name) {
        rename_in(files);
    }
}

void ClientManager::forgetProducedFiles(const std::string &path) {
    const auto forget_in = [&](std::unordered_set<std::string> &files) {
        for (auto file = files.begin(); file != files.end();) {
            file = is_at_or_below(*file, path) ? files.erase(file) : std::next(file);
        }
    };
    const std::unique_lock lock(_clients_mutex);
    for (auto &[tid, files] : files_created_by_producer) {
        forget_in(files);
    }
    for (auto &[group, files] : files_created_by_app_name) {
        forget_in(files);
    }
}

const std::unordered_set<std::string> &ClientManager::getProducedFiles(const pid_t tid) const {
    START_LOG(gettid(), "call(tid=%ld)", tid);
    static const std::unordered_set<std::string> none;
    const auto files = files_created_by_producer.find(tid);
    return files == files_created_by_producer.end() ? none : files->second;
}

const std::string &ClientManager::getAppName(const pid_t tid) const {
    START_LOG(gettid(), "call(tid=%ld)", tid);
    if (const auto itm = app_names.find(tid); itm != app_names.end()) {
        return itm->second;
    } else {
        return default_app_name;
    }
}

pid_t ClientManager::getPid(const pid_t tid) const {
    const auto client = _clients.find(tid);
    return client == _clients.end() ? tid : client->second.pid;
}

SPSCQueue &ClientManager::getClientToServerDataBuffers(const pid_t tid) {
    return _channels.clientToServerDataBuffers(tid);
}

size_t ClientManager::getConnectedPosixClients() const {
    const std::shared_lock lock(_clients_mutex);
    return _clients.size();
}

std::vector<ConnectedClient> ClientManager::clients() const {
    START_LOG(gettid(), "call()");
    std::vector<ConnectedClient> clients;
    {
        const std::shared_lock lock(_clients_mutex);
        clients.reserve(_clients.size());
        for (const auto &[tid, client] : _clients) {
            const auto &files = files_created_by_producer.at(tid);
            clients.push_back({client, {files.begin(), files.end()}});
        }
    }
    for (auto &client : clients) {
        std::sort(client.produced.begin(), client.produced.end());
    }
    std::sort(clients.begin(), clients.end(),
              [](const auto &one, const auto &other) { return one.tid < other.tid; });
    return clients;
}

std::vector<PastClient> ClientManager::history() const {
    const std::shared_lock lock(_clients_mutex);
    return _history.snapshot();
}

int ClientManager::readNextRequest(char *str) { return _channels.readNextRequest(str); }

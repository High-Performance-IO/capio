#include <algorithm>
#include <thread>

#include "client-manager/client_manager.hpp"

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

ClientManager::ClientDataBuffers::ClientDataBuffers(const std::string &clientToServerName,
                                                    const std::string &serverToClientName,
                                                    const std::string &wf_name)
    : ClientToServer(clientToServerName, RuntimeConfiguration::get().getCacheLines(),
                     RuntimeConfiguration::get().getCacheLineSize(), wf_name),
      ServerToClient(serverToClientName, RuntimeConfiguration::get().getCacheLines(),
                     RuntimeConfiguration::get().getCacheLineSize(), wf_name) {}

void ClientManager::make() { client_manager = new ClientManager(); }

ClientManager::ClientManager()
    : requests{SHM_COMM_CHAN_NAME, CAPIO_REQ_BUFF_CNT, CAPIO_REQ_MAX_SIZE,
               CapioCLEngine::get().getWorkflowName()},
      _keep_history(RuntimeConfiguration::get().getControlEnabled()) {
    CALF_PRINT_COLOR(CALF_CLI_LEVEL_STATUS, "initialization completed.");
}

ClientManager::~ClientManager() { CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "teardown completed."); }

void ClientManager::registerClient(pid_t tid, const std::string &app_name, const bool wait,
                                   const pid_t pid, const char variant) {
    START_LOG(capio_tid(), "call(tid=%ld, app_name=%s, pid=%ld)", tid, app_name.c_str(), pid);
    data_buffers.try_emplace(tid, SHM_SPSC_PREFIX_WRITE + std::to_string(tid),
                             SHM_SPSC_PREFIX_READ + std::to_string(tid),
                             CapioCLEngine::get().getWorkflowName());
    app_names.emplace(tid, app_name);
    {
        const ClientInfo client{tid, pid < 0 ? tid : pid, app_name, variant};
        const std::unique_lock lock(_clients_mutex);
        _clients.insert_or_assign(tid, client); // an exec registers the thread again
        files_created_by_producer.emplace(tid, std::initializer_list<std::string>{});
        if (_keep_history) {
            _closeHistory(tid); // the program before the exec
            _history.push_back({client, std::chrono::system_clock::now(), std::nullopt});
            if (_history.size() > _HISTORY_SIZE) {
                _history.pop_front();
            }
        }
    }
    files_created_by_app_name.emplace(app_name, std::initializer_list<std::string>{});

    {
        const std::unique_lock lock(responses_mutex);
        responses.try_emplace(tid, SHM_COMM_CHAN_NAME_RESP + std::to_string(tid),
                              CAPIO_REQ_BUFF_CNT, sizeof(off_t),
                              CapioCLEngine::get().getWorkflowName());
    }

    DBG(tid, [](const int tid_app, const std::string &app_name_) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_INFO, "Registered PID %d with app name %s", tid_app,
                         app_name_.c_str());
    }(tid, app_name));

    if (wait) {
        const auto answer = [this, tid] { replyToClient(tid, 1); };
        thread_manager().startReleasable(
            {"clone of " + std::to_string(tid) + ": its parent lets it continue", tid}, answer,
            [this, target_tid = tid] {
                std::unique_lock<std::mutex> lock(mutex_thread_allowed_to_continue);
                cv_thread_allowed_to_continue.wait(lock, [&, target_tid]() {
                    return std::find(thread_allowed_to_continue.begin(),
                                     thread_allowed_to_continue.end(),
                                     target_tid) != thread_allowed_to_continue.end();
                });
                const auto it = std::find(thread_allowed_to_continue.begin(),
                                          thread_allowed_to_continue.end(), target_tid);
                thread_allowed_to_continue.erase(it);
            },
            answer);
    }
}

void ClientManager::_closeHistory(const pid_t tid) {
    const auto client = std::find_if(_history.rbegin(), _history.rend(),
                                     [tid](const PastClient &past) { return past.tid == tid; });
    if (client != _history.rend() && !client->disconnected) {
        client->disconnected = std::chrono::system_clock::now();
    }
}

void ClientManager::unlockClonedChild(const pid_t tid) {
    {
        std::lock_guard lock(mutex_thread_allowed_to_continue);
        thread_allowed_to_continue.push_back(tid);
        cv_thread_allowed_to_continue.notify_all();
    }
}

void ClientManager::removeClient(const pid_t tid) {
    START_LOG(capio_tid(), "call(tid=%ld)", tid);
    if (const auto it_resp = data_buffers.find(tid); it_resp != data_buffers.end()) {
        data_buffers.erase(it_resp);
    }
    {
        // Its parent also announces a child that execed and did not wait: the next client with this
        // id must not find that
        const std::lock_guard lock(mutex_thread_allowed_to_continue);
        thread_allowed_to_continue.erase(
            std::remove(thread_allowed_to_continue.begin(), thread_allowed_to_continue.end(), tid),
            thread_allowed_to_continue.end());
    }
    const std::string &app_name = this->getAppName(tid);
    remote_replies->forgetClient(tid);
    {
        const std::unique_lock lock(_clients_mutex);
        _clients.erase(tid);
        files_created_by_producer.erase(tid);
        _closeHistory(tid);
    }
    // The app keeps producing while one of its clients is alive
    if (std::none_of(files_created_by_producer.begin(), files_created_by_producer.end(),
                     [&](const auto &client) { return getAppName(client.first) == app_name; })) {
        files_created_by_app_name.erase(app_name);
    }

    {
        const std::unique_lock lock(responses_mutex);
        if (const auto response_buffer = responses.find(tid); response_buffer != responses.end()) {
            responses.erase(response_buffer);
        }
    }
    DBG(tid, [&](const int tid_app, const std::string &app_name) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "Removed PID %d with app name %s", tid_app,
                         app_name.c_str());
    }(tid, app_name));
}

bool ClientManager::_reply(const pid_t tid, const void *reply, const size_t size) {
    START_LOG(capio_tid(), "call(tid=%d, size=%zu)", tid, size);
    const std::shared_lock lock(responses_mutex);
    const auto response = responses.find(tid);
    if (response == responses.end()) {
        LOG("Client %d is gone: reply dropped", tid);
        return false;
    }
    response->second.write(static_cast<const off64_t *>(reply), size);
    return true;
}

void ClientManager::replyToClientWithData(const pid_t tid, const off64_t end_offset,
                                          const char *data, const off64_t size) {
    START_LOG(capio_tid(), "call(tid=%d, end_offset=%ld, size=%ld)", tid, end_offset, size);
    const auto out = data_buffers.find(tid);
    if (out == data_buffers.end() || !replyToClient(tid, end_offset)) {
        LOG("Client %d is gone: reply dropped", tid);
        return;
    }
    if (size > 0) {
        out->second.ServerToClient.write(data, size);
    }
}

// NOTE: do not use const reference for path here as the emplace method leaves the original in an
// invalid state
void ClientManager::registerProducedFile(const pid_t tid, std::string path) {
    START_LOG(capio_tid(), "call(tid=%ld, path=%s)", tid, path.c_str());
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
    START_LOG(capio_tid(), "call(tid=%ld)", tid);
    static const std::unordered_set<std::string> none;
    const auto files = files_created_by_producer.find(tid);
    return files == files_created_by_producer.end() ? none : files->second;
}

const std::string &ClientManager::getAppName(const pid_t tid) const {
    START_LOG(capio_tid(), "call(tid=%ld)", tid);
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
    return data_buffers.at(tid).ClientToServer;
}

size_t ClientManager::getConnectedPosixClients() const {
    const std::shared_lock lock(_clients_mutex);
    return _clients.size();
}

std::vector<ConnectedClient> ClientManager::clients() const {
    START_LOG(capio_tid(), "call()");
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
    return {_history.begin(), _history.end()};
}

void ClientManager::stop() {
    _stopped.store(true, std::memory_order_release);
    requests.stop();
}

int ClientManager::readNextRequest(char *str) {
    char req[CAPIO_REQ_MAX_SIZE]{};
    requests.read(req);
    if (_stopped.load(std::memory_order_acquire)) {
        return -1;
    }
    START_LOG(capio_tid(), "call(req=%s)", req);
    int code       = -1;
    auto [ptr, ec] = std::from_chars(req, req + 4, code);
    if (ec == std::errc()) {
        strcpy(str, ptr + 1);
    } else {

        CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR, "Received invalid request: %s", req);
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR, "Code: %d is not mapped to a valid request handler",
                         code);

        return -1;
    }
    return code;
}

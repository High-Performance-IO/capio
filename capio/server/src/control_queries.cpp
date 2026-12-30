/**
 * @file control_queries.cpp
 * @brief Implementation of ControlQueries read-only and diagnostic control handlers.
 */
#include "control/queries.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <exception>
#include <fcntl.h>
#include <limits>
#include <map>
#include <numeric>
#include <sstream>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

#include "calf/StlLogger.h"

#include "client-manager/manager.hpp"
#include "common/control.hpp"
#include "common/path.hpp"
#include "common/requests.hpp"
#include "control/relay.hpp"
#include "remote/backend.hpp"
#include "remote/home_node_service.hpp"
#include "utils/fs_root.hpp"
#include "utils/runtime_configuration.hpp"
#include "utils/thread_manager.hpp"

ControlQueries::ControlQueries(Backend &backend, ClientManager &clients, StorageManager &storage,
                               HomeNodeService &homes, ThreadManager &threads, ControlRelay &relay,
                               const RuntimeConfiguration &configuration,
                               const capiocl::engine::Engine &engine, FsRoot &root,
                               ControlSerializer &serializer,
                               const std::chrono::steady_clock::time_point started)
    : _backend(backend), _clients(clients), _storage(storage), _homes(homes), _threads(threads),
      _relay(relay), _configuration(configuration), _engine(engine), _root(root),
      _serializer(serializer), _started(started) {}

std::optional<std::filesystem::path> ControlQueries::_onDisk(const std::string &path) const {
    if (!_root.known()) {
        return std::nullopt;
    }
    std::error_code error;
    const auto root = std::filesystem::canonical(_root.get(), error);
    const auto real = std::filesystem::canonical(_root.real(path), error);
    if (error) {
        return std::nullopt;
    }
    if (std::mismatch(root.begin(), root.end(), real.begin(), real.end()).first != root.end()) {
        throw std::runtime_error(path + " is outside CAPIO_DIR");
    }
    return real;
}

DTO::FileBytes ControlQueries::_readDisk(const std::filesystem::path &real, const off64_t offset,
                                         const off64_t count) const {
    // O_NONBLOCK: to open a FIFO would wait for its writer
    const int fd = open(real.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) {
        throw std::runtime_error(std::string("cannot open it: ") + strerror(errno));
    }
    struct stat status{};
    std::string data(static_cast<size_t>(count), '\0');
    const bool regular = fstat(fd, &status) == 0 && S_ISREG(status.st_mode);
    const auto got     = regular ? pread(fd, data.data(), data.size(), offset) : -1;
    const int failure  = errno;
    close(fd);
    if (!regular) {
        throw std::runtime_error("it is not a regular file");
    }
    if (got < 0) {
        throw std::runtime_error(std::string("cannot read it: ") + strerror(failure));
    }
    data.resize(static_cast<size_t>(got));
    DTO::FileBytes bytes{status.st_size, {}};
    if (got > 0) {
        bytes.pieces.emplace_back(offset, std::move(data));
    }
    return bytes;
}

std::pair<std::vector<ControlSerializer::DiskFile>, bool>
ControlQueries::_listDisk(const std::string &prefix) const {
    std::vector<ControlSerializer::DiskFile> files;
    if (!_root.known()) {
        return {files, false};
    }
    constexpr auto skip = std::filesystem::directory_options::skip_permission_denied;
    std::error_code error;
    std::filesystem::recursive_directory_iterator entry(_root.get(), skip, error);
    for (; !error && entry != std::filesystem::end(entry); entry.increment(error)) {
        const auto path = _root.virtualPath(entry->path()).string();
        if (path.compare(0, prefix.size(), prefix) != 0 || is_forbidden_path(path)) {
            continue;
        }
        if (files.size() == CAPIO_CONTROL_MAX_LISTED_FILES) {
            return {files, true};
        }
        std::error_code gone; // it may be removed meanwhile
        const bool directory = entry->is_directory(gone);
        const auto size      = directory ? 0 : entry->file_size(gone);
        ControlSerializer::DiskFile file;
        file.path      = path;
        file.directory = directory;
        file.committed = _engine.isCommitted(path);
        file.size      = gone ? 0 : size;
        files.push_back(std::move(file));
    }
    return {files, static_cast<bool>(error)};
}

jsoncons::json ControlQueries::_dataOf(const std::string &text) {
    auto json = jsoncons::json::parse(text);
    if (!json["ok"].as<bool>()) {
        throw std::runtime_error(json["node"].as<std::string>() + ": " +
                                 json["error"].as<std::string>());
    }
    return json["data"];
}

std::pair<std::string, long> ControlQueries::_nodeAndNumber(const std::string &args,
                                                            const long otherwise) {
    std::istringstream words(args);
    std::string name;
    long number = otherwise;
    words >> name;
    if (!(words >> std::ws).eof() && !(words >> number)) {
        throw std::runtime_error("expected a node and a number");
    }
    return {name, number};
}

std::string ControlQueries::info() const {
    const std::chrono::duration<double> uptime = std::chrono::steady_clock::now() - _started;
    ControlSerializer::Info info;
    info.version   = CAPIO_VERSION;
    info.protocol  = CAPIO_CONTROL_PROTOCOL_VERSION;
    info.pid       = getpid();
    info.workflow  = _engine.getWorkflowName();
    info.backend   = _configuration.getBackendName();
    info.discovery = _configuration.getDiscoveryType();
    info.root      = _root.known() ? _root.real("/").string() : std::string{};
    info.uptime_s  = uptime.count();
    info.clients   = _clients.getConnectedPosixClients();
    info.threads   = _threads.waiterSnapshot().size();
    info.files     = _storage.getPaths().size();
    return _serializer.info(info);
}

std::string ControlQueries::peers() const {
    ControlSerializer::Peers peers;
    peers.backend = _configuration.getBackendName();
    try {
        if (const auto status = _backend.status(); !status.empty()) {
            peers.status = jsoncons::json::parse(status);
        }
    } catch (const std::exception &failure) {
        peers.status_error = failure.what();
    }
    for (const auto &name : _backend.get_nodes()) {
        peers.nodes.emplace_back(name.c_str()); // names may be padded with NULs
    }
    std::sort(peers.nodes.begin(), peers.nodes.end());
    peers.nodes.erase(std::unique(peers.nodes.begin(), peers.nodes.end()), peers.nodes.end());
    return _serializer.peers(peers);
}

std::string ControlQueries::clients() const {
    std::vector<ControlSerializer::Client> clients;
    for (const auto &client : _clients.clients()) {
        ControlSerializer::Client one;
        one.tid      = client.tid;
        one.pid      = client.pid;
        one.app      = client.app_name;
        one.variant  = client.variant;
        one.produced = client.produced;
        clients.push_back(std::move(one));
    }
    return _serializer.clients(clients);
}

std::string ControlQueries::history() const {
    std::vector<ControlSerializer::History> history;
    for (const auto &client : _clients.history()) {
        ControlSerializer::History one;
        one.client.tid     = client.tid;
        one.client.pid     = client.pid;
        one.client.app     = client.app_name;
        one.client.variant = client.variant;
        one.connected      = client.connected;
        one.disconnected   = client.disconnected;
        history.push_back(std::move(one));
    }
    return _serializer.history(history);
}

std::string ControlQueries::files(const std::string &prefix) const {
    const auto [held, more] = _storage.files(prefix, CAPIO_CONTROL_MAX_LISTED_FILES);
    ControlSerializer::Files files;
    for (const auto &file : held) {
        ControlSerializer::File one;
        one.path        = file.path;
        one.directory   = file.directory;
        one.committed   = file.committed;
        one.size        = file.size;
        one.stored      = file.stored;
        const auto home = _homes.getHome(file.path);
        one.home        = home ? *home : _serializer.node();
        for (const auto &[tid, fd] : file.open) {
            one.open.push_back({tid, fd});
        }
        files.memory.push_back(std::move(one));
    }
    auto [disk, more_on_disk] = _listDisk(prefix);
    files.disk                = std::move(disk);
    files.truncated           = more || more_on_disk;
    return _serializer.files(files);
}

std::string ControlQueries::read(const std::string &args) const {
    std::istringstream words(args);
    long offset = -1, wanted = 0;
    std::string path;
    words >> offset >> wanted >> std::ws;
    std::getline(words, path, '\0');
    if (offset < 0 || wanted <= 0 || path.empty() || path.front() != '/' ||
        offset > std::numeric_limits<off64_t>::max() - CAPIO_CONTROL_MAX_READ_SIZE) {
        throw std::runtime_error("expected an offset, a number of bytes, and a path in CAPIO_DIR");
    }
    const long count   = std::min(wanted, CAPIO_CONTROL_MAX_READ_SIZE);
    auto bytes         = _storage.peek(path, offset, count);
    const bool in_here = bytes.has_value();
    if (!in_here) {
        const auto real = _onDisk(path);
        if (!real) {
            throw std::runtime_error("this server does not have " + path);
        }
        bytes = _readDisk(*real, offset, count);
    }
    ControlSerializer::Read result;
    result.path   = path;
    result.memory = in_here;
    result.size   = bytes->size;
    result.offset = offset;
    result.count  = count;
    for (const auto &[start, piece] : bytes->pieces) {
        result.pieces.emplace_back(start, piece);
    }
    return _serializer.read(result);
}

std::string ControlQueries::waiters() const {
    std::map<pid_t, std::string> apps;
    for (auto client : _clients.clients()) {
        apps.emplace(client.tid, std::move(client.app_name));
    }
    const auto now = std::chrono::steady_clock::now();
    std::vector<ControlSerializer::Waiter> waiters;
    for (const auto &thread : _threads.waiterSnapshot()) {
        const std::chrono::duration<double> since = now - thread.since;
        const auto app                            = apps.find(thread.client);
        ControlSerializer::Waiter one;
        one.id         = thread.id;
        one.waiter     = thread.kind == ThreadManager::Kind::WAITER;
        one.name       = thread.name;
        one.seconds    = since.count();
        one.client     = thread.client;
        one.releasable = thread.releasable;
        one.released   = thread.released;
        if (app != apps.end()) {
            one.app = app->second;
        }
        waiters.push_back(std::move(one));
    }
    return _serializer.waiters(waiters);
}

double ControlQueries::_roundTrip(const std::string &node) const {
    const auto start = std::chrono::steady_clock::now();
    const auto reply = _relay.ask(node, std::to_string(CAPIO_CONTROL_REQUEST_PING) + " " +
                                            CAPIO_CONTROL_TARGET_SELF);
    const std::chrono::duration<double, std::micro> took = std::chrono::steady_clock::now() - start;
    static_cast<void>(_dataOf(reply));
    return took.count();
}

std::string ControlQueries::ping(const std::string &args) const {
    const auto [to, asked] = _nodeAndNumber(args, 5);
    ControlSerializer::Ping ping;
    if (to.empty() || to == _serializer.node()) {
        ping.pong = true;
        return _serializer.ping(ping);
    }
    for (long round = std::clamp(asked, 1L, 100L); round > 0; --round) {
        ping.round_trips.push_back(_roundTrip(to));
    }
    ping.to = to;
    return _serializer.ping(ping);
}

std::string ControlQueries::probe(const std::string &args, const long payload_bytes) const {
    const auto [to, asked] = _nodeAndNumber(args, 4L * 1024L * 1024L);
    ControlSerializer::Probe probe;
    if (to.empty()) {
        probe.received       = true;
        probe.received_bytes = payload_bytes;
        return _serializer.probe(probe);
    }
    if (to == _serializer.node()) {
        throw std::runtime_error("a server cannot probe the link to itself");
    }
    const long most     = std::min(CAPIO_CONTROL_MAX_PROBE_SIZE, _backend.max_file_transfer_size());
    const long bytes    = std::clamp(asked, 1L, most);
    const double rtt_us = std::min({_roundTrip(to), _roundTrip(to), _roundTrip(to)});
    const auto start    = std::chrono::steady_clock::now();
    const auto answer   = _dataOf(_relay.ask(
        to, std::to_string(CAPIO_CONTROL_REQUEST_PROBE) + " " + CAPIO_CONTROL_TARGET_SELF, bytes));
    const std::chrono::duration<double> took = std::chrono::steady_clock::now() - start;
    if (answer["received"].as<long>() != bytes) {
        throw std::runtime_error("'" + to + "' did not receive the whole probe");
    }
    // The request and its reply also take a round trip, which is not the time of the bytes
    const double alone = took.count() - rtt_us / 1e6;
    probe.to           = to;
    probe.bytes        = bytes;
    probe.seconds      = took.count();
    probe.rtt_us       = rtt_us;
    probe.mbit_s       = static_cast<double>(bytes) * 8 / 1e6 / (alone > 0 ? alone : took.count());
    return _serializer.probe(probe);
}

std::string ControlQueries::config() const {
    return _serializer.config(_configuration.getValues());
}

#include "control/control_requests.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <exception>
#include <fcntl.h>
#include <filesystem>
#include <limits>
#include <map>
#include <numeric>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <variant>
#include <vector>

#include <jsoncons/json.hpp>
#include <jsoncons/utility/unicode_traits.hpp>

#include "calf/StdOutLogger.h"
#include "calf/StlLogger.h"

#include "client-manager/client_manager.hpp"
#include "common/control.hpp"
#include "common/path.hpp"
#include "common/requests.hpp"
#include "remote/backend.hpp"
#include "remote/home_node_service.hpp"
#include "storage/manager.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/fs_root.hpp"
#include "utils/runtime_configuration.hpp"
#include "utils/server_state.hpp"
#include "utils/thread_manager.hpp"

namespace {

/// @brief The node name of this server, which may be padded with NULs @return the name
std::string node() { return backend == nullptr ? std::string{} : backend->get_node_name().c_str(); }

/// @brief The text of a reply. JSON is UTF-8, and the name of a file or an app need not be: each
/// byte that is not valid becomes a '?'
/// @param json the reply @return its text
std::string text_of(const jsoncons::json &json) {
    auto text        = json.to_string();
    auto *const last = text.data() + text.size();
    for (auto *next = text.data(); next != last; ++next) {
        const auto rest = static_cast<size_t>(last - next);
        const auto bad  = jsoncons::unicode_traits::validate(next, rest);
        if (bad.ec == jsoncons::unicode_traits::conv_errc::success) {
            break;
        }
        next  = text.data() + (bad.ptr - text.data());
        *next = '?';
    }
    return text;
}

/// @brief A reply that succeeded: {"ok":true,"node":...,"data":...}
/// @param data the data of the reply @return the JSON of the reply
std::string reply(jsoncons::json data) {
    jsoncons::json json;
    json["ok"]   = true;
    json["node"] = node();
    json["data"] = std::move(data);
    return text_of(json);
}

/// @brief Whether the option @p key holds a secret, which no monitor sees
/// @param key the key @return whether it does
bool is_secret(const std::string_view key) {
    constexpr std::array<std::string_view, 3> names = {"auth_key", "api_key", "token"};
    const auto name                                 = key.substr(key.rfind('.') + 1);
    return std::find(names.begin(), names.end(), name) != names.end();
}

/// @brief What a reply tells about a client
/// @param client the client @return the JSON object
jsoncons::json description(const ClientInfo &client) {
    jsoncons::json json;
    json["tid"]     = client.tid;
    json["pid"]     = client.pid;
    json["app"]     = client.app_name;
    json["variant"] = client.variant == CAPIO_VARIANT_MEMORY ? "memory"
                      : client.variant == CAPIO_VARIANT_FS   ? "fs"
                                                             : "";
    json["kind"]    = client.kind;
    return json;
}

/// @brief A time as the replies tell it
/// @param time the time @return the milliseconds since the epoch
std::int64_t milliseconds(const std::chrono::system_clock::time_point time) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(time.time_since_epoch()).count();
}

/// @brief Where a file is on the file system. Neither ".." nor a symbolic link leads out of the
/// root
/// @param path its path in CAPIO_DIR @return its real path, or nothing if it is not there
/// @throws std::runtime_error If it is out of the root.
std::optional<std::filesystem::path> on_disk(const std::string &path) {
    if (!fs_root().known()) {
        return std::nullopt;
    }
    std::error_code error;
    const auto root = std::filesystem::canonical(fs_root().get(), error);
    const auto real = std::filesystem::canonical(fs_root().real(path), error);
    if (error) {
        return std::nullopt;
    }
    if (std::mismatch(root.begin(), root.end(), real.begin(), real.end()).first != root.end()) {
        throw std::runtime_error(path + " is outside CAPIO_DIR");
    }
    return real;
}

/// @brief Read some bytes of a file of the file system
/// @param real its real path @param offset the first byte @param count the number of bytes
/// @return the bytes that are there
/// @throws std::runtime_error If it cannot be read.
StorageManager::FileBytes read_disk(const std::filesystem::path &real, const off64_t offset,
                                    const off64_t count) {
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
    StorageManager::FileBytes bytes{status.st_size, {}};
    if (got > 0) {
        bytes.pieces.emplace_back(offset, std::move(data));
    }
    return bytes;
}

/// @brief List the files under the root, where the FS variant keeps them
/// @param prefix only the files whose path starts with it
/// @return the JSON of the files, and whether some are missing from it
std::pair<jsoncons::json, bool> list_disk(const std::string &prefix) {
    jsoncons::json files(jsoncons::json_array_arg);
    if (!fs_root().known()) {
        return {files, false};
    }
    constexpr auto skip = std::filesystem::directory_options::skip_permission_denied;
    std::error_code error;
    std::filesystem::recursive_directory_iterator entry(fs_root().get(), skip, error);
    for (; !error && entry != std::filesystem::end(entry); entry.increment(error)) {
        const auto path = fs_root().virtualPath(entry->path()).string();
        if (path.compare(0, prefix.size(), prefix) != 0 || is_forbidden_path(path)) {
            continue;
        }
        if (files.size() == CAPIO_CONTROL_MAX_LISTED_FILES) {
            return {files, true};
        }
        std::error_code gone; // it may be removed meanwhile
        const bool directory = entry->is_directory(gone);
        const auto size      = directory ? 0 : entry->file_size(gone);
        jsoncons::json file;
        file["path"]      = path;
        file["directory"] = directory;
        file["committed"] = CapioCLEngine::get().isCommitted(path);
        file["size"]      = gone ? 0 : size;
        files.push_back(std::move(file));
    }
    return {files, static_cast<bool>(error)};
}

/// @brief Bytes as text @param bytes the bytes @return two hexadecimal digits for each
std::string hex(const std::string &bytes) {
    constexpr char digits[] = "0123456789abcdef";
    std::string text;
    text.reserve(bytes.size() * 2);
    for (const char byte : bytes) {
        text.push_back(digits[static_cast<unsigned char>(byte) >> 4]);
        text.push_back(digits[static_cast<unsigned char>(byte) & 0xf]);
    }
    return text;
}

/// @brief Split "[<node> [<number>]]"
/// @param args the arguments @param otherwise the number when there is none
/// @return the node, empty if there is none, and the number
/// @throws std::runtime_error If what follows the node is not a number.
std::pair<std::string, long> node_and_number(const std::string &args, const long otherwise) {
    std::istringstream words(args);
    std::string name;
    long number = otherwise;
    words >> name;
    if (!(words >> std::ws).eof() && !(words >> number)) {
        throw std::runtime_error("expected a node and a number");
    }
    return {name, number};
}

/// @brief The reply of another server
/// @param text its JSON @return its data
/// @throws std::runtime_error If the request failed there.
jsoncons::json data_of(const std::string &text) {
    auto json = jsoncons::json::parse(text);
    if (!json["ok"].as<bool>()) {
        throw std::runtime_error(json["node"].as<std::string>() + ": " +
                                 json["error"].as<std::string>());
    }
    return json["data"];
}

} // namespace

std::string ControlRequests::error(const std::string &message) {
    jsoncons::json json;
    json["ok"]    = false;
    json["node"]  = node();
    json["error"] = message;
    return text_of(json);
}

std::string ControlRequests::execute(const std::string &request, const long payload_bytes) const {
    START_LOG(gettid(), "call()");
    std::istringstream words(request);
    std::string code, target, args;
    words >> code >> target >> std::ws;
    std::getline(words, args, '\0');
    try {
        if (!target.empty() && target != CAPIO_CONTROL_TARGET_SELF && target != node()) {
            return _relay.ask(target, code + " " + CAPIO_CONTROL_TARGET_SELF + " " + args);
        }
        if (code == std::to_string(CAPIO_CONTROL_REQUEST_HELLO)) {
            return hello();
        }
        if (code == std::to_string(CAPIO_CONTROL_REQUEST_INFO)) {
            return info();
        }
        if (code == std::to_string(CAPIO_CONTROL_REQUEST_PEERS)) {
            return peers();
        }
        if (code == std::to_string(CAPIO_CONTROL_REQUEST_CLIENTS)) {
            return clients();
        }
        if (code == std::to_string(CAPIO_CONTROL_REQUEST_FILES)) {
            return files(args);
        }
        if (code == std::to_string(CAPIO_CONTROL_REQUEST_READ)) {
            return read(args);
        }
        if (code == std::to_string(CAPIO_CONTROL_REQUEST_COMMIT)) {
            return commit(args);
        }
        if (code == std::to_string(CAPIO_CONTROL_REQUEST_WAITERS)) {
            return waiters();
        }
        if (code == std::to_string(CAPIO_CONTROL_REQUEST_RELEASE)) {
            return release(args);
        }
        if (code == std::to_string(CAPIO_CONTROL_REQUEST_HISTORY)) {
            return history();
        }
        if (code == std::to_string(CAPIO_CONTROL_REQUEST_PING)) {
            return ping(args);
        }
        if (code == std::to_string(CAPIO_CONTROL_REQUEST_PROBE)) {
            return probe(args, payload_bytes);
        }
        if (code == std::to_string(CAPIO_CONTROL_REQUEST_CONFIG)) {
            return config();
        }
        return error("invalid request code");
    } catch (const std::exception &failure) {
        return error(failure.what());
    }
}

std::string ControlRequests::hello() {
    jsoncons::json data;
    data["protocol"] = CAPIO_CONTROL_PROTOCOL_VERSION;
    data["version"]  = CAPIO_VERSION;
    return reply(std::move(data));
}

std::string ControlRequests::info() const {
    const auto &config                         = RuntimeConfiguration::get();
    const std::chrono::duration<double> uptime = std::chrono::steady_clock::now() - _started;
    jsoncons::json data;
    data["version"]   = CAPIO_VERSION;
    data["protocol"]  = CAPIO_CONTROL_PROTOCOL_VERSION;
    data["pid"]       = getpid();
    data["workflow"]  = CapioCLEngine::get().getWorkflowName();
    data["backend"]   = config.getBackendName();
    data["discovery"] = config.getDiscoveryType();
    data["root"]      = fs_root().known() ? fs_root().real("/").string() : std::string{};
    data["uptime_s"]  = uptime.count();
    data["clients"]   = client_manager->getConnectedPosixClients();
    data["threads"]   = thread_manager().running().size();
    data["files"]     = storage_manager == nullptr ? 0 : storage_manager->getPaths().size();
    return reply(std::move(data));
}

std::string ControlRequests::peers() {
    std::vector<std::string> nodes;
    jsoncons::json data;
    data["backend"] = RuntimeConfiguration::get().getBackendName();
    data["status"]  = jsoncons::null_type();
    if (backend != nullptr) {
        for (const auto &name : backend->get_nodes()) {
            nodes.emplace_back(name.c_str()); // names may be padded with NULs
        }
        try {
            if (const auto status = backend->status(); !status.empty()) {
                data["status"] = jsoncons::json::parse(status);
            }
        } catch (const std::exception &failure) {
            data["status_error"] = failure.what();
        }
    }
    std::sort(nodes.begin(), nodes.end());
    nodes.erase(std::unique(nodes.begin(), nodes.end()), nodes.end());
    data["nodes"] = nodes;
    return reply(std::move(data));
}

std::string ControlRequests::clients() {
    jsoncons::json data(jsoncons::json_array_arg);
    for (const auto &client : client_manager->clients()) {
        auto json        = description(client);
        json["produced"] = client.produced;
        data.push_back(std::move(json));
    }
    return reply(std::move(data));
}

std::string ControlRequests::history() {
    jsoncons::json data(jsoncons::json_array_arg);
    for (const auto &client : client_manager->history()) {
        auto json               = description(client);
        json["connected_ms"]    = milliseconds(client.connected);
        json["disconnected_ms"] = jsoncons::null_type();
        if (client.disconnected) {
            json["disconnected_ms"] = milliseconds(*client.disconnected);
        }
        data.push_back(std::move(json));
    }
    return reply(std::move(data));
}

std::string ControlRequests::files(const std::string &prefix) {
    const auto [held, more] = storage_manager->files(prefix, CAPIO_CONTROL_MAX_LISTED_FILES);
    jsoncons::json memory(jsoncons::json_array_arg);
    for (const auto &file : held) {
        jsoncons::json open(jsoncons::json_array_arg);
        for (const auto &[tid, fd] : file.open) {
            jsoncons::json descriptor;
            descriptor["tid"] = tid;
            descriptor["fd"]  = fd;
            open.push_back(std::move(descriptor));
        }
        const auto home = home_node_service->getHome(file.path);
        jsoncons::json json;
        json["path"]      = file.path;
        json["directory"] = file.directory;
        json["committed"] = file.committed;
        json["size"]      = file.size;
        json["stored"]    = file.stored;
        json["home"]      = home ? home->c_str() : node();
        json["open"]      = std::move(open);
        memory.push_back(std::move(json));
    }
    auto [disk, more_on_disk] = list_disk(prefix);
    jsoncons::json data;
    data["memory"]    = std::move(memory);
    data["fs"]        = std::move(disk);
    data["truncated"] = more || more_on_disk;
    return reply(std::move(data));
}

std::string ControlRequests::read(const std::string &args) {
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
    auto bytes         = storage_manager->peek(path, offset, count);
    const bool in_here = bytes.has_value();
    if (!in_here) {
        const auto real = on_disk(path);
        if (!real) {
            throw std::runtime_error("this server does not have " + path);
        }
        bytes = read_disk(*real, offset, count);
    }
    jsoncons::json pieces(jsoncons::json_array_arg);
    for (const auto &[start, piece] : bytes->pieces) {
        jsoncons::json json;
        json["offset"] = start;
        json["hex"]    = hex(piece);
        pieces.push_back(std::move(json));
    }
    jsoncons::json data;
    data["path"]   = path;
    data["held"]   = in_here ? "memory" : "disk";
    data["size"]   = bytes->size;
    data["offset"] = offset;
    data["count"]  = count;
    data["pieces"] = std::move(pieces);
    return reply(std::move(data));
}

std::string ControlRequests::commit(const std::string &path) {
    START_LOG(gettid(), "call(path=%s)", path.c_str());
    if (const auto c_file = storage_manager->tryGet(path)) {
        c_file->get().commitOnTermination();
    } else if (on_disk(path)) {
        CapioCLEngine::get().setCommitted(path);
    } else {
        throw std::runtime_error("this server does not have " + path);
    }
    CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "control: %s committed by a monitor", path.c_str());
    jsoncons::json data;
    data["path"] = path;
    return reply(std::move(data));
}

std::string ControlRequests::waiters() {
    std::map<pid_t, std::string> apps;
    for (auto &client : client_manager->clients()) {
        apps.emplace(client.tid, std::move(client.app_name));
    }
    const auto now = std::chrono::steady_clock::now();
    jsoncons::json data(jsoncons::json_array_arg);
    for (const auto &thread : thread_manager().running()) {
        const std::chrono::duration<double> since = now - thread.since;
        const auto app                            = apps.find(thread.client);
        jsoncons::json json;
        json["id"]      = thread.id;
        json["kind"]    = thread.kind == ThreadManager::Kind::WAITER ? "waiter" : "task";
        json["name"]    = thread.name;
        json["seconds"] = since.count();
        json["client"]  = thread.client;
        json["app"]     = app == apps.end() ? jsoncons::json::null() : jsoncons::json(app->second);
        json["releasable"] = thread.releasable;
        json["released"]   = thread.released;
        data.push_back(std::move(json));
    }
    return reply(std::move(data));
}

std::string ControlRequests::release(const std::string &args) {
    std::uint64_t id = 0;
    if (!(std::istringstream(args) >> id)) {
        throw std::runtime_error("expected the number of a waiter");
    }
    thread_manager().release(id);
    CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "control: waiter %s released by a monitor",
                     std::to_string(id).c_str());
    jsoncons::json data;
    data["released"] = id;
    return reply(std::move(data));
}

double ControlRequests::_roundTrip(const std::string &node) const {
    const auto start = std::chrono::steady_clock::now();
    const auto reply = _relay.ask(node, std::to_string(CAPIO_CONTROL_REQUEST_PING) + " " +
                                            CAPIO_CONTROL_TARGET_SELF);
    const std::chrono::duration<double, std::micro> took = std::chrono::steady_clock::now() - start;
    data_of(reply);
    return took.count();
}

std::string ControlRequests::ping(const std::string &args) const {
    const auto [to, asked] = node_and_number(args, 5);
    jsoncons::json data;
    if (to.empty() || to == node()) {
        data["pong"] = true;
        return reply(std::move(data));
    }
    std::vector<double> times;
    for (long round = std::clamp(asked, 1L, 100L); round > 0; --round) {
        times.push_back(_roundTrip(to));
    }
    std::sort(times.begin(), times.end());
    data["to"]            = to;
    data["rounds"]        = times.size();
    data["rtt_us_min"]    = times.front();
    data["rtt_us_median"] = times[times.size() / 2];
    data["rtt_us_avg"] =
        std::accumulate(times.begin(), times.end(), 0.0) / static_cast<double>(times.size());
    data["rtt_us_max"] = times.back();
    return reply(std::move(data));
}

std::string ControlRequests::probe(const std::string &args, const long payload_bytes) const {
    const auto [to, asked] = node_and_number(args, 4L * 1024L * 1024L);
    jsoncons::json data;
    if (to.empty()) {
        data["received"] = payload_bytes;
        return reply(std::move(data));
    }
    if (to == node()) {
        throw std::runtime_error("a server cannot probe the link to itself");
    }
    const long most     = std::min(CAPIO_CONTROL_MAX_PROBE_SIZE, backend->max_file_transfer_size());
    const long bytes    = std::clamp(asked, 1L, most);
    const double rtt_us = std::min({_roundTrip(to), _roundTrip(to), _roundTrip(to)});
    const auto start    = std::chrono::steady_clock::now();
    const auto answer   = data_of(_relay.ask(
        to, std::to_string(CAPIO_CONTROL_REQUEST_PROBE) + " " + CAPIO_CONTROL_TARGET_SELF, bytes));
    const std::chrono::duration<double> took = std::chrono::steady_clock::now() - start;
    if (answer["received"].as<long>() != bytes) {
        throw std::runtime_error("'" + to + "' did not receive the whole probe");
    }
    // The request and its reply also take a round trip, which is not the time of the bytes
    const double alone = took.count() - rtt_us / 1e6;
    data["to"]         = to;
    data["bytes"]      = bytes;
    data["seconds"]    = took.count();
    data["rtt_us"]     = rtt_us;
    data["mbit_s"]     = static_cast<double>(bytes) * 8 / 1e6 / (alone > 0 ? alone : took.count());
    return reply(std::move(data));
}

std::string ControlRequests::config() {
    jsoncons::json data(jsoncons::json_object_arg);
    for (const auto &[key, value] : RuntimeConfiguration::get().getValues()) {
        const auto *text = std::get_if<std::string>(&value);
        if (text != nullptr && !text->empty() && is_secret(key)) {
            data[key] = "<hidden>";
        } else {
            std::visit([&data, &name = key](const auto &held) { data[name] = held; }, value);
        }
    }
    return reply(std::move(data));
}

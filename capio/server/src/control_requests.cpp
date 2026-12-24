#include "control/control_requests.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <exception>
#include <numeric>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <unistd.h>
#include <utility>
#include <variant>
#include <vector>

#include <jsoncons/json.hpp>
#include <jsoncons/utility/unicode_traits.hpp>

#include "calf/StlLogger.h"

#include "client-manager/client_manager.hpp"
#include "common/control.hpp"
#include "common/requests.hpp"
#include "remote/backend.hpp"
#include "storage/manager.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/fs_root.hpp"
#include "utils/runtime_configuration.hpp"
#include "utils/server_state.hpp"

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

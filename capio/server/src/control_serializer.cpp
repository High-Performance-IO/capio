#include "control/control_serializer.hpp"

#include <algorithm>
#include <array>
#include <numeric>
#include <string_view>
#include <utility>

#include <jsoncons/utility/unicode_traits.hpp>

#include "common/control.hpp"
#include "common/requests.hpp"

std::string ControlSerializer::_textOf(const jsoncons::json &json) {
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

std::string ControlSerializer::_reply(const std::string &node, jsoncons::json data) {
    jsoncons::json json;
    json["ok"]   = true;
    json["node"] = node;
    json["data"] = std::move(data);
    return _textOf(json);
}

std::string ControlSerializer::hello(const std::string &node) {
    jsoncons::json data;
    data["protocol"] = CAPIO_CONTROL_PROTOCOL_VERSION;
    data["version"]  = CAPIO_VERSION;
    return _reply(node, std::move(data));
}

std::string ControlSerializer::hello() const { return hello(_node); }

std::string ControlSerializer::error(const std::string &node, const std::string &message) {
    jsoncons::json json;
    json["ok"]    = false;
    json["node"]  = node;
    json["error"] = message;
    return _textOf(json);
}

std::string ControlSerializer::error(const std::string &message) const {
    return error(_node, message);
}

jsoncons::json ControlSerializer::_description(const Client &client) {
    jsoncons::json json;
    json["tid"]     = client.tid;
    json["pid"]     = client.pid;
    json["app"]     = client.app;
    json["variant"] = client.variant == CAPIO_VARIANT_MEMORY ? "memory"
                      : client.variant == CAPIO_VARIANT_FS   ? "fs"
                                                             : "";
    return json;
}

std::int64_t ControlSerializer::_milliseconds(const std::chrono::system_clock::time_point time) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(time.time_since_epoch()).count();
}

std::string ControlSerializer::_hex(const std::string &bytes) {
    constexpr char digits[] = "0123456789abcdef";
    std::string text;
    text.reserve(bytes.size() * 2);
    for (const char byte : bytes) {
        text.push_back(digits[static_cast<unsigned char>(byte) >> 4]);
        text.push_back(digits[static_cast<unsigned char>(byte) & 0xf]);
    }
    return text;
}

bool ControlSerializer::_isSecret(const std::string_view key) {
    constexpr std::array<std::string_view, 3> names = {"auth_key", "api_key", "token"};
    const auto name                                 = key.substr(key.rfind('.') + 1);
    return std::find(names.begin(), names.end(), name) != names.end();
}

std::string ControlSerializer::info(const Info &info) const {
    jsoncons::json data;
    data["version"]   = info.version;
    data["protocol"]  = info.protocol;
    data["pid"]       = info.pid;
    data["workflow"]  = info.workflow;
    data["backend"]   = info.backend;
    data["discovery"] = info.discovery;
    data["root"]      = info.root;
    data["uptime_s"]  = info.uptime_s;
    data["clients"]   = info.clients;
    data["threads"]   = info.threads;
    data["files"]     = info.files;
    return _reply(_node, std::move(data));
}

std::string ControlSerializer::peers(const Peers &peers) const {
    jsoncons::json data;
    data["backend"] = peers.backend;
    data["status"]  = peers.status;
    if (peers.status_error) {
        data["status_error"] = *peers.status_error;
    }
    data["nodes"] = peers.nodes;
    return _reply(_node, std::move(data));
}

std::string ControlSerializer::clients(const std::vector<Client> &clients) const {
    jsoncons::json data(jsoncons::json_array_arg);
    for (const auto &client : clients) {
        auto json        = _description(client);
        json["produced"] = client.produced;
        data.push_back(std::move(json));
    }
    return _reply(_node, std::move(data));
}

std::string ControlSerializer::history(const std::vector<History> &history) const {
    jsoncons::json data(jsoncons::json_array_arg);
    for (const auto &past : history) {
        auto json               = _description(past.client);
        json["connected_ms"]    = _milliseconds(past.connected);
        json["disconnected_ms"] = jsoncons::null_type();
        if (past.disconnected) {
            json["disconnected_ms"] = _milliseconds(*past.disconnected);
        }
        data.push_back(std::move(json));
    }
    return _reply(_node, std::move(data));
}

std::string ControlSerializer::files(const Files &files) const {
    jsoncons::json memory(jsoncons::json_array_arg);
    for (const auto &file : files.memory) {
        jsoncons::json open(jsoncons::json_array_arg);
        for (const auto &descriptor : file.open) {
            jsoncons::json json;
            json["tid"] = descriptor.tid;
            json["fd"]  = descriptor.fd;
            open.push_back(std::move(json));
        }
        jsoncons::json json;
        json["path"]      = file.path;
        json["directory"] = file.directory;
        json["committed"] = file.committed;
        json["size"]      = file.size;
        json["stored"]    = file.stored;
        json["home"]      = file.home;
        json["open"]      = std::move(open);
        memory.push_back(std::move(json));
    }
    jsoncons::json disk(jsoncons::json_array_arg);
    for (const auto &file : files.disk) {
        jsoncons::json json;
        json["path"]      = file.path;
        json["directory"] = file.directory;
        json["committed"] = file.committed;
        json["size"]      = file.size;
        disk.push_back(std::move(json));
    }
    jsoncons::json data;
    data["memory"]    = std::move(memory);
    data["fs"]        = std::move(disk);
    data["truncated"] = files.truncated;
    return _reply(_node, std::move(data));
}

std::string ControlSerializer::read(const Read &read) const {
    jsoncons::json pieces(jsoncons::json_array_arg);
    for (const auto &[start, piece] : read.pieces) {
        jsoncons::json json;
        json["offset"] = start;
        json["hex"]    = _hex(piece);
        pieces.push_back(std::move(json));
    }
    jsoncons::json data;
    data["path"]   = read.path;
    data["held"]   = read.memory ? "memory" : "disk";
    data["size"]   = read.size;
    data["offset"] = read.offset;
    data["count"]  = read.count;
    data["pieces"] = std::move(pieces);
    return _reply(_node, std::move(data));
}

std::string ControlSerializer::waiters(const std::vector<Waiter> &waiters) const {
    jsoncons::json data(jsoncons::json_array_arg);
    for (const auto &waiter : waiters) {
        jsoncons::json json;
        json["id"]         = waiter.id;
        json["kind"]       = waiter.waiter ? "waiter" : "task";
        json["name"]       = waiter.name;
        json["seconds"]    = waiter.seconds;
        json["client"]     = waiter.client;
        json["app"]        = waiter.app ? jsoncons::json(*waiter.app) : jsoncons::json::null();
        json["releasable"] = waiter.releasable;
        json["released"]   = waiter.released;
        data.push_back(std::move(json));
    }
    return _reply(_node, std::move(data));
}

std::string ControlSerializer::ping(const Ping &ping) const {
    jsoncons::json data;
    if (ping.pong) {
        data["pong"] = true;
        return _reply(_node, std::move(data));
    }
    const auto &times          = ping.round_trips;
    std::vector<double> sorted = times;
    std::sort(sorted.begin(), sorted.end());
    data["to"]            = ping.to;
    data["rounds"]        = sorted.size();
    data["rtt_us_min"]    = sorted.front();
    data["rtt_us_median"] = sorted[sorted.size() / 2];
    data["rtt_us_avg"] =
        std::accumulate(sorted.begin(), sorted.end(), 0.0) / static_cast<double>(sorted.size());
    data["rtt_us_max"] = sorted.back();
    return _reply(_node, std::move(data));
}

std::string ControlSerializer::probe(const Probe &probe) const {
    jsoncons::json data;
    if (probe.received) {
        data["received"] = probe.received_bytes;
        return _reply(_node, std::move(data));
    }
    data["to"]      = probe.to;
    data["bytes"]   = probe.bytes;
    data["seconds"] = probe.seconds;
    data["rtt_us"]  = probe.rtt_us;
    data["mbit_s"]  = probe.mbit_s;
    return _reply(_node, std::move(data));
}

std::string
ControlSerializer::config(const std::map<std::string, RuntimeConfiguration::Value> &values) const {
    jsoncons::json data(jsoncons::json_object_arg);
    for (const auto &[key, value] : values) {
        const auto *text = std::get_if<std::string>(&value);
        if (text != nullptr && !text->empty() && _isSecret(key)) {
            data[key] = "<hidden>";
        } else {
            std::visit([&data, &name = key](const auto &held) { data[name] = held; }, value);
        }
    }
    return _reply(_node, std::move(data));
}

std::string ControlSerializer::commit(const std::string &path) const {
    jsoncons::json data;
    data["path"] = path;
    return _reply(_node, std::move(data));
}

std::string ControlSerializer::release(const std::uint64_t id) const {
    jsoncons::json data;
    data["released"] = id;
    return _reply(_node, std::move(data));
}

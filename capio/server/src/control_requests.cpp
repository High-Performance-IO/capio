#include "control/control_requests.hpp"

#include <algorithm>
#include <array>
#include <exception>
#include <sstream>
#include <string_view>
#include <unistd.h>
#include <variant>
#include <vector>

#include <jsoncons/json.hpp>

#include "calf/StlLogger.h"

#include "common/control.hpp"
#include "remote/backend.hpp"
#include "storage/manager.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/fs_root.hpp"
#include "utils/runtime_configuration.hpp"
#include "utils/server_state.hpp"

namespace {

/// @brief The node name of this server, which may be padded with NULs @return the name
std::string node() { return backend == nullptr ? std::string{} : backend->get_node_name().c_str(); }

/// @brief A reply that succeeded: {"ok":true,"node":...,"data":...}
/// @param data the data of the reply @return the JSON of the reply
std::string reply(jsoncons::json data) {
    jsoncons::json json;
    json["ok"]   = true;
    json["node"] = node();
    json["data"] = std::move(data);
    return json.to_string();
}

/// @brief Whether the option @p key holds a secret, which no monitor sees
/// @param key the key @return whether it does
bool is_secret(const std::string_view key) {
    constexpr std::array<std::string_view, 3> names = {"auth_key", "api_key", "token"};
    const auto name                                 = key.substr(key.rfind('.') + 1);
    return std::find(names.begin(), names.end(), name) != names.end();
}

} // namespace

std::string ControlRequests::error(const std::string &message) {
    jsoncons::json json;
    json["ok"]    = false;
    json["node"]  = node();
    json["error"] = message;
    return json.to_string();
}

std::string ControlRequests::execute(const std::string &request) const {
    START_LOG(gettid(), "call()");
    std::istringstream words(request);
    std::string code, target;
    words >> code >> target;
    if (!target.empty() && target != CAPIO_CONTROL_TARGET_SELF && target != node()) {
        return error("this server is not '" + target + "'");
    }
    try {
        if (code == std::to_string(CAPIO_CONTROL_REQUEST_HELLO)) {
            return hello();
        }
        if (code == std::to_string(CAPIO_CONTROL_REQUEST_INFO)) {
            return info();
        }
        if (code == std::to_string(CAPIO_CONTROL_REQUEST_PEERS)) {
            return peers();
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

/**
 * @file tailnet_status.cpp
 * @brief JSON status parsing (`parse_tailnet_status()`, `tailnet_login_url()`) using `yaml-cpp`.
 */
#include "remote/backend/tailnet/status.hpp"

#include <algorithm>
#include <stdexcept>

#include <yaml-cpp/yaml.h>

#include "common/control.hpp"

namespace {
/**
 * @brief Extract a scalar field value from a YAML/JSON mapping node.
 * @param node Mapping node to query.
 * @param key Field name to look up.
 * @return Scalar string value, or an empty string if missing or not a scalar.
 */
std::string scalar_field(const YAML::Node &node, const char *key) {
    const YAML::Node value = node[key];
    return value.IsDefined() && value.IsScalar() ? value.Scalar() : std::string{};
}
} // namespace

std::string tailnet_login_url(const std::string &json) {
    try {
        const YAML::Node root = YAML::Load(json);
        return root.IsMap() ? scalar_field(root, "AuthURL") : std::string{};
    } catch (const YAML::Exception &) {
        return {};
    }
}

std::vector<HeadscalePeer> parse_tailnet_status(const std::string &json, const std::string &tag) {
    YAML::Node root;
    try {
        root = YAML::Load(json);
    } catch (const YAML::Exception &error) {
        throw std::runtime_error(std::string{"tailnet status is not valid JSON: "} + error.what());
    }
    if (!root.IsMap() || !root["Self"].IsDefined()) {
        throw std::runtime_error("not a tailnet status");
    }
    std::vector<HeadscalePeer> peers;
    // null, or missing, when the node sees no other node
    const YAML::Node nodes = root["Peer"];
    if (!nodes.IsDefined() || !nodes.IsMap()) {
        return peers;
    }
    for (const auto &entry : nodes) {
        const YAML::Node &node = entry.second;
        if (!node.IsMap()) {
            continue;
        }
        const std::string dns_name = scalar_field(node, "DNSName");
        std::string name           = dns_name.substr(0, dns_name.find('.'));
        if (name.empty()) {
            name = scalar_field(node, "HostName");
        }
        if (name.empty() || name.rfind(CAPIO_MONITOR_HOSTNAME_PREFIX, 0) == 0) {
            continue;
        }
        std::vector<std::string> tags;
        if (const YAML::Node list = node["Tags"]; list.IsDefined() && list.IsSequence()) {
            for (const auto &item : list) {
                if (item.IsScalar()) {
                    tags.push_back(item.Scalar());
                }
            }
        }
        if (!tag.empty() && std::find(tags.begin(), tags.end(), tag) == tags.end()) {
            continue;
        }
        peers.push_back({std::move(name), scalar_field(node, "Online") == "true", std::move(tags)});
    }
    return peers;
}

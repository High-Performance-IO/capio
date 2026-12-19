#include <algorithm>
#include <functional>
#include <set>
#include <stdexcept>

#include <yaml-cpp/yaml.h>

#include <curl/curl.h>

#include "calf/StdOutLogger.h"
#include "calf/StlLogger.h"

#include "remote/backend.hpp"
#include "remote/discovery.hpp"
#include "remote/tailnet_status.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/common.hpp"
#include "utils/server_state.hpp"

namespace {
/// The text of a scalar field of @p node, or an empty string if it is missing or not a scalar
std::string scalar_field(const YAML::Node &node, const char *key) {
    const YAML::Node value = node[key];
    return value.IsDefined() && value.IsScalar() ? value.Scalar() : std::string{};
}
} // namespace

std::vector<HeadscalePeer> parse_headscale_nodes(const std::string &json,
                                                 const std::string &tag) {
    // JSON is a subset of YAML, so the parser that CAPIO already has reads the answer.
    YAML::Node root;
    try {
        root = YAML::Load(json);
    } catch (const YAML::Exception &error) {
        throw std::runtime_error(std::string{"Headscale answer is not valid JSON: "} +
                                 error.what());
    }
    if (!root.IsMap() || !root["nodes"].IsDefined()) {
        // An empty list is serialized without the field by the protobuf JSON mapping
        if (root.IsMap() && root.size() == 0) {
            return {};
        }
        throw std::runtime_error("Headscale answer has no 'nodes' list");
    }
    const YAML::Node nodes = root["nodes"];
    if (!nodes.IsSequence()) {
        throw std::runtime_error("Headscale 'nodes' is not a list");
    }

    std::vector<HeadscalePeer> peers;
    for (const auto &node : nodes) {
        if (!node.IsMap()) {
            continue;
        }
        // A missing field is not an error: Headscale omits the empty ones
        std::string name = scalar_field(node, "givenName");
        if (name.empty()) {
            name = scalar_field(node, "name");
        }
        if (name.empty()) {
            continue;
        }
        std::vector<std::string> tags;
        if (const YAML::Node list = node["tags"]; list.IsDefined() && list.IsSequence()) {
            for (const auto &item : list) {
                if (item.IsScalar()) {
                    tags.push_back(item.Scalar());
                }
            }
        }
        if (!tag.empty() && std::find(tags.begin(), tags.end(), tag) == tags.end()) {
            continue;
        }
        const std::string online_text = scalar_field(node, "online");
        const bool online             = online_text == "true";
        peers.push_back({std::move(name), online, std::move(tags)});
    }
    return peers;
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
        if (name.empty()) {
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

bool tailnet_status_has_tag(const std::string &json, const std::string &tag) {
    YAML::Node root;
    try {
        root = YAML::Load(json);
    } catch (const YAML::Exception &error) {
        throw std::runtime_error(std::string{"tailnet status is not valid JSON: "} + error.what());
    }
    if (!root.IsMap() || !root["Self"].IsDefined()) {
        throw std::runtime_error("not a tailnet status");
    }
    const YAML::Node tags = root["Self"]["Tags"];
    if (!tags.IsDefined() || !tags.IsSequence()) {
        return false;
    }
    return std::any_of(tags.begin(), tags.end(),
                       [&](const YAML::Node &item) { return item.IsScalar() && item.Scalar() == tag; });
}

std::string headscale_peer_token(const std::string &own_token, const std::string &peer_name) {
    const auto first = own_token.find(':');
    const auto last  = own_token.rfind(':');
    if (first == std::string::npos || first == last || last + 1 == own_token.size()) {
        return {};
    }
    return own_token.substr(0, first + 1) + peer_name + own_token.substr(last);
}

namespace {
size_t append_to_string(char *data, size_t size, size_t count, void *out) {
    static_cast<std::string *>(out)->append(data, size * count);
    return size * count;
}
} // namespace

std::string tailnet_http_get(const std::string &url, const std::string &header,
                             const std::string &user_password, const bool use_proxy) {
    CURL *curl = curl_easy_init();
    if (curl == nullptr) {
        throw std::runtime_error("cannot initialize libcurl");
    }
    std::string body;
    curl_slist *headers = curl_slist_append(nullptr, header.c_str());

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, append_to_string);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    if (!user_password.empty()) {
        curl_easy_setopt(curl, CURLOPT_USERPWD, user_password.c_str());
    }
    if (!use_proxy) {
        curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
    }
    const CURLcode result = curl_easy_perform(curl);
    long status           = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);

    // The message never contains the secrets: curl does not echo them.
    if (result != CURLE_OK) {
        throw std::runtime_error(curl_easy_strerror(result));
    }
    if (status != 200) {
        throw std::runtime_error("HTTP " + std::to_string(status));
    }
    return body;
}

namespace {
void headscale_discovery_service(const std::atomic_bool *terminate,
                                 const std::function<std::vector<HeadscalePeer>()> &list_nodes,
                                 const std::string &own_token, const unsigned int delay_ms) {
    START_LOG(gettid(), "call()");
    // Own name in Headscale: the host of the token this server advertises
    const std::string own_name = own_token.substr(own_token.find(':') + 1,
                                                  own_token.rfind(':') - own_token.find(':') - 1);
    bool failing = false;
    // The servers announced so far, so that each one is announced once per time it comes online
    std::set<std::string> announced;
    while (!*terminate) {
        try {
            std::set<std::string> online;
            for (const auto &peer : list_nodes()) {
                if (!peer.online || peer.name == own_name) {
                    continue;
                }
                online.insert(peer.name);
                const auto token = headscale_peer_token(own_token, peer.name);
                if (token.empty()) {
                    continue;
                }
                if (announced.insert(peer.name).second) {
                    CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "Discovered server %s (%s)",
                                     peer.name.c_str(), token.c_str());
                }
                backend->connect_to(token);
            }
            // A server that went offline is announced again when it comes back
            for (auto name = announced.begin(); name != announced.end();) {
                name = online.count(*name) == 0 ? announced.erase(name) : std::next(name);
            }
            failing = false;
        } catch (const std::exception &error) {
            // Report once per outage, not at every poll
            if (!failing) {
                CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "Headscale discovery failed: %s",
                                 error.what());
            }
            failing = true;
        }
        // Sleep in small steps so that stop() does not wait for a whole interval
        for (unsigned int slept = 0; slept < delay_ms && !*terminate; slept += 100) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
}
} // namespace

HeadscaleDiscoveryInterface::HeadscaleDiscoveryInterface(std::string headscale_url,
                                                         std::string headscale_api_key,
                                                         std::string node_tag)
    : url(std::move(headscale_url)), api_key(std::move(headscale_api_key)),
      tag(std::move(node_tag)) {
    if (!api_key.empty() && url.empty()) {
        throw std::runtime_error("Headscale discovery with an api_key needs "
                                 "capio.discovery.config.headscale.url");
    }
    while (!url.empty() && url.back() == '/') {
        url.pop_back();
    }
}

HeadscaleDiscoveryInterface::~HeadscaleDiscoveryInterface() { stop(); }

void HeadscaleDiscoveryInterface::start(const std::string &token, unsigned int adv_delay) {
    advertisement_token = token;
    std::function<std::vector<HeadscalePeer>()> list_nodes;
    if (api_key.empty()) {
        auto *source = dynamic_cast<TailnetStatusSource *>(backend);
        if (source == nullptr) {
            throw std::runtime_error("Headscale discovery without an api_key needs the tailnet "
                                     "backend");
        }
        list_nodes = [source, tag = tag] {
            return parse_tailnet_status(source->tailnet_status(), tag);
        };
    } else {
        list_nodes = [url = url, key = api_key, tag = tag] {
            return parse_headscale_nodes(tailnet_http_get(url + "/api/v1/node",
                                                          "Authorization: Bearer " + key, "", true),
                                         tag);
        };
    }
    poll_thread = new std::thread(headscale_discovery_service, &terminate, std::move(list_nodes),
                                  advertisement_token, adv_delay);
}

void HeadscaleDiscoveryInterface::stop() {
    terminate = true;
    if (poll_thread != nullptr && poll_thread->joinable()) {
        poll_thread->join();
        delete poll_thread;
        poll_thread = nullptr;
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_INFO, "Headscale discovery service stopped.");
    }
}

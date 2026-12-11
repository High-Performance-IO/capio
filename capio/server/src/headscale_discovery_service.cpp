#include <algorithm>
#include <stdexcept>

#include <yaml-cpp/yaml.h>

#ifdef CAPIO_HAS_CURL
#include <curl/curl.h>
#endif

#include "calf/StdOutLogger.h"
#include "calf/StlLogger.h"

#include "remote/backend.hpp"
#include "remote/discovery.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/common.hpp"
#include "utils/server_state.hpp"

std::vector<HeadscalePeer> parse_headscale_nodes(const std::string &json,
                                                 const std::string &name_prefix) {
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
        std::string name;
        if (node["givenName"].IsScalar()) {
            name = node["givenName"].as<std::string>();
        }
        if (name.empty() && node["name"].IsScalar()) {
            name = node["name"].as<std::string>();
        }
        if (name.empty() || name.compare(0, name_prefix.size(), name_prefix) != 0) {
            continue;
        }
        bool online = false;
        if (node["online"].IsScalar()) {
            online = node["online"].as<bool>(false);
        }
        peers.push_back({std::move(name), online});
    }
    return peers;
}

std::string headscale_peer_token(const std::string &own_token, const std::string &peer_name) {
    const auto first = own_token.find(':');
    const auto last  = own_token.rfind(':');
    if (first == std::string::npos || first == last || last + 1 == own_token.size()) {
        return {};
    }
    return own_token.substr(0, first + 1) + peer_name + own_token.substr(last);
}

#ifdef CAPIO_HAS_CURL
namespace {
size_t append_to_string(char *data, size_t size, size_t count, void *out) {
    static_cast<std::string *>(out)->append(data, size * count);
    return size * count;
}

/// @throws std::runtime_error If the request fails or Headscale does not answer 200.
std::string fetch_node_list(const std::string &url, const std::string &api_key) {
    CURL *curl = curl_easy_init();
    if (curl == nullptr) {
        throw std::runtime_error("cannot initialize libcurl");
    }
    std::string body;
    const std::string authorization = "Authorization: Bearer " + api_key;
    curl_slist *headers             = curl_slist_append(nullptr, authorization.c_str());
    const std::string endpoint      = url + "/api/v1/node";

    curl_easy_setopt(curl, CURLOPT_URL, endpoint.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, append_to_string);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    const CURLcode result = curl_easy_perform(curl);
    long status           = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);

    // The message never contains the key: it is in a header that curl does not echo.
    if (result != CURLE_OK) {
        throw std::runtime_error(curl_easy_strerror(result));
    }
    if (status != 200) {
        throw std::runtime_error("Headscale answered HTTP " + std::to_string(status));
    }
    return body;
}

void headscale_discovery_service(const std::atomic_bool *terminate, const std::string &url,
                                 const std::string &api_key, const std::string &name_prefix,
                                 const std::string &own_token, const unsigned int delay_ms) {
    START_LOG(gettid(), "call(url=%s)", url.c_str());
    bool failing = false;
    while (!*terminate) {
        try {
            for (const auto &peer : parse_headscale_nodes(fetch_node_list(url, api_key),
                                                          name_prefix)) {
                if (!peer.online || peer.name == backend->get_node_name()) {
                    continue;
                }
                if (const auto token = headscale_peer_token(own_token, peer.name);
                    !token.empty()) {
                    backend->connect_to(token);
                }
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
#endif

HeadscaleDiscoveryInterface::HeadscaleDiscoveryInterface(std::string headscale_url,
                                                         std::string headscale_api_key,
                                                         std::string node_name_prefix)
    : url(std::move(headscale_url)), api_key(std::move(headscale_api_key)),
      name_prefix(std::move(node_name_prefix)) {
    if (url.empty() || api_key.empty()) {
        throw std::runtime_error("Headscale discovery needs capio.discovery.config.headscale.url "
                                 "and an API key (CAPIO_HEADSCALE_API_KEY)");
    }
    while (url.back() == '/') {
        url.pop_back();
    }
#ifndef CAPIO_HAS_CURL
    throw std::runtime_error("Headscale discovery requested, but libcurl support is not "
                             "compiled in");
#endif
}

HeadscaleDiscoveryInterface::~HeadscaleDiscoveryInterface() { stop(); }

void HeadscaleDiscoveryInterface::start([[maybe_unused]] const std::string &token,
                                        [[maybe_unused]] unsigned int adv_delay) {
#ifdef CAPIO_HAS_CURL
    advertisement_token = token;
    poll_thread         = new std::thread(headscale_discovery_service, &terminate, url, api_key,
                                          name_prefix, advertisement_token, adv_delay);
#endif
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

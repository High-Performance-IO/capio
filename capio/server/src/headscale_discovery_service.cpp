/**
 * @file headscale_discovery_service.cpp
 * @brief `HeadscaleDiscoveryInterface` and `headscale_peer_token()` implementations.
 */
#include <set>
#include <stdexcept>

#include "calf/StdOutLogger.h"
#include "calf/StlLogger.h"

#include "remote/backend.hpp"
#include "remote/discovery.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/common.hpp"
#include "utils/server_state.hpp"

std::string headscale_peer_token(const std::string &own_token, const std::string &peer_name) {
    const auto first = own_token.find(':');
    const auto last  = own_token.rfind(':');
    if (first == std::string::npos || first == last || last + 1 == own_token.size()) {
        return {};
    }
    return own_token.substr(0, first + 1) + peer_name + own_token.substr(last);
}

namespace {
/**
 * @brief Background thread loop polling `Backend::status()`, filtering peers via
 * `parse_tailnet_status()`, and passing online peer tokens to `Backend::connect_to()`.
 * @param terminate Atomic stop flag checked between polls and sleep slices.
 * @param tag Optional ACL tag filter (empty accepts all non-monitor peers).
 * @param own_token Local tailnet token supplying the peer port.
 * @param delay_ms Polling interval in milliseconds.
 */
void headscale_discovery_service(const std::atomic_bool *terminate, const std::string &tag,
                                 const std::string &own_token, const unsigned int delay_ms) {
    START_LOG(gettid(), "call()");
    bool failing = false;
    // The servers announced so far, so that each one is announced once per time it comes online
    std::set<std::string> announced;
    while (!*terminate) {
        try {
            std::set<std::string> online;
            for (const auto &peer : parse_tailnet_status(backend->status(), tag)) {
                if (!peer.online) {
                    continue;
                }
                online.insert(peer.name);
                const auto token = headscale_peer_token(own_token, peer.name);
                if (token.empty()) {
                    continue;
                }
                if (announced.insert(peer.name).second) {
                    CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "Discovered node %s (%s)",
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

HeadscaleDiscoveryInterface::HeadscaleDiscoveryInterface(std::string node_tag)
    : tag(std::move(node_tag)) {}

HeadscaleDiscoveryInterface::~HeadscaleDiscoveryInterface() { stop(); }

void HeadscaleDiscoveryInterface::start(const std::string &token, unsigned int adv_delay) {
    advertisement_token = token;
    if (backend->status().empty()) { // every backend but the tailnet one has no status
        throw std::runtime_error("the headscale discovery needs the tailnet backend");
    }
    poll_thread = new std::thread(headscale_discovery_service, &terminate, tag, advertisement_token,
                                  adv_delay);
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

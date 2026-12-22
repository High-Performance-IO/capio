#include "calf/StdOutLogger.h"
#include "calf/StlLogger.h"

#include "remote/backend.hpp"
#include "remote/discovery.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/common.hpp"
#include "utils/server_state.hpp"

void DiscoveryService::make(const RuntimeConfiguration &configuration) {
    if (configuration.getDiscoveryType() == CAPIO_MCAST_PROTO_FLAG) {
        discovery_service = new DiscoveryService(std::make_unique<MulticastDiscoveryInterface>(
            configuration.getMulticastDiscoveryAddress(),
            configuration.getMulticastDiscoveryPort()));
#ifdef CAPIO_HAS_TAILNET
    } else if (configuration.getDiscoveryType() == CAPIO_HEADSCALE_PROTO_FLAG) {
        try {
            discovery_service = new DiscoveryService(std::make_unique<HeadscaleDiscoveryInterface>(
                configuration.getHeadscaleUrl(), configuration.getHeadscaleApiKey(),
                configuration.getHeadscaleTag()));
        } catch (const std::exception &error) {
            CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR, "Headscale discovery failed: %s", error.what());
            exit(EXIT_FAILURE);
        }
#endif
    } else {
#ifndef CAPIO_HAS_TAILNET
        if (configuration.getDiscoveryType() == CAPIO_HEADSCALE_PROTO_FLAG) {
            CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING,
                             "Headscale discovery requested, but it is not compiled in (build with "
                             "-DCAPIO_ENABLE_TAILNET=ON): using the 'fs' discovery");
        }
#endif
        discovery_service = new DiscoveryService(
            std::make_unique<FSDiscoveryInterface>(configuration.getFsDiscoveryTokenDirectory()));
    }
}

DiscoveryService::DiscoveryService(std::unique_ptr<DiscoveryInterface> discovery_backend)
    : shm_canary(std::make_unique<CapioShmCanary>(CapioCLEngine::get().getWorkflowName())),
      discovery_interface(std::move(discovery_backend)) {}

DiscoveryService::~DiscoveryService() {
    // if destructor is called before stop(), then stop the the service first.
    discovery_interface->stop();
}

void DiscoveryService::start(const std::string &token, unsigned int adv_delay) const {

    if (token.empty()) {
        throw std::runtime_error("Advertisement token is empty");
    }

    discovery_interface->start(token, adv_delay);

    CALF_PRINT_COLOR(CALF_CLI_LEVEL_INFO, "DiscoveryService will advertise %s every %u ms.",
                     token.c_str(), adv_delay);
}

void DiscoveryService::stop() const { discovery_interface->stop(); }

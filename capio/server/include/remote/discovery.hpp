#ifndef CAPIO_DISCOVERY_HPP
#define CAPIO_DISCOVERY_HPP

#include "calf/StdOutLogger.h"
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>

#include "common/constants.hpp"
#include "utils/runtime_configuration.hpp"
#include "utils/shm_canary.hpp"

/**
 * @brief Interface implemented by CAPIO discovery services.
 *
 * A discovery service advertises the local server connection token and discovers tokens published
 * by other server instances.
 */
class DiscoveryInterface {
  protected:
    /// @brief Variable used to signal termination to child threads
    std::atomic_bool terminate = false;
    /// @brief Token to be advertised by this server
    std::string advertisement_token;

  public:
    /// @brief Destroy a discovery interface.
    virtual ~DiscoveryInterface() = default;

    /**
     * @brief Start advertising and discovering server tokens.
     * @param token Connection token advertised by this server.
     * @param delay Delay in milliseconds between advertisements or filesystem scans.
     */
    virtual void start(const std::string &token, unsigned int delay) = 0;

    /// @brief Stop all work performed by the discovery interface.
    virtual void stop() = 0;
};

/**
 * @brief Coordinates local instance protection and remote server discovery.
 *
 * The shared-memory canary prevents two CAPIO servers with the same workflow name from running on
 * one node. The selected discovery interface finds other server instances and passes their
 * connection tokens to the active communication interface.
 */
class DiscoveryService {

    /// @brief Canary variable to detect other server instances running locally that are logically
    /// equivalent to the one starting up
    std::unique_ptr<CapioShmCanary> shm_canary;

    /// @brief Selected multicast or filesystem discovery interface.
    std::unique_ptr<DiscoveryInterface> discovery_interface;

  public:
    /**
     * @brief Create the discovery service selected by the server configuration.
     * @param configuration Resolved server settings.
     */
    static void make(const RuntimeConfiguration &configuration);

    /**
     * @param discovery_interface interface that will execute the actual discovery of other running
     * instances
     * @throws std::runtime_error If @p protocol is unsupported or the selected interface cannot be
     * initialized.
     */
    explicit DiscoveryService(std::unique_ptr<DiscoveryInterface> discovery_interface);

    /// @brief Stop discovery and destroy the selected interface and shared-memory canary.
    ~DiscoveryService();

    /**
     * @brief Start the selected discovery interface.
     *
     * Multicast discovery broadcasts and listens for tokens. Filesystem discovery writes the local
     * token file and scans the configured directory for tokens from other servers.
     * @param token Connection token provided by the communication backend.
     * @param adv_delay Delay in milliseconds between advertisements or filesystem scans.
     * @throws std::runtime_error If @p token is empty.
     */
    void start(const std::string &token, unsigned int adv_delay) const;

    /**
     * @brief Stop advertising and discovering server tokens.
     * @note The shared-memory canary remains active until this object is destroyed.
     */
    void stop() const;
};

#include "discovery/include.hpp"

inline DiscoveryService *select_discovery_service() {
    const auto &config = RuntimeConfiguration::get();
    if (config.getDiscoveryType() == CAPIO_MCAST_PROTO_FLAG) {
        return new DiscoveryService(std::make_unique<MulticastDiscoveryInterface>(
            config.getMulticastDiscoveryAddress(), config.getMulticastDiscoveryPort()));
#ifdef CAPIO_HAS_TAILNET
    } else if (config.getDiscoveryType() == CAPIO_HEADSCALE_PROTO_FLAG) {
        try {
            return new DiscoveryService(std::make_unique<HeadscaleDiscoveryInterface>(
                config.getHeadscaleUrl(), config.getHeadscaleApiKey(), config.getHeadscaleTag()));
        } catch (const std::exception &error) {
            CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR, "Headscale discovery failed: %s", error.what());
            exit(EXIT_FAILURE);
        }
#else
    } else if (config.getDiscoveryType() == CAPIO_HEADSCALE_PROTO_FLAG) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING,
                         "Headscale discovery requested, but it is not compiled in (build with "
                         "-DCAPIO_ENABLE_TAILNET=ON): using the 'fs' discovery");
        return new DiscoveryService(
            std::make_unique<FSDiscoveryInterface>(config.getFsDiscoveryTokenDirectory()));
#endif
    } else {
        return new DiscoveryService(
            std::make_unique<FSDiscoveryInterface>(config.getFsDiscoveryTokenDirectory()));
    }
}

#endif // CAPIO_DISCOVERY_HPP

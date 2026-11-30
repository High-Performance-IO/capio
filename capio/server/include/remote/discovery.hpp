#ifndef CAPIO_DISCOVERY_HPP
#define CAPIO_DISCOVERY_HPP

#include <atomic>
#include <filesystem>
#include <string>
#include <memory>
#include <thread>
#include <vector>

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

/// @brief Runs several discovery interfaces at once (capio.discovery.selected = all)
class CompositeDiscoveryInterface : public DiscoveryInterface {
    std::vector<std::unique_ptr<DiscoveryInterface>> interfaces;

  public:
    explicit CompositeDiscoveryInterface(std::vector<std::unique_ptr<DiscoveryInterface>> members)
        : interfaces(std::move(members)) {}

    void start(const std::string &token, unsigned int delay) override {
        for (const auto &interface : interfaces) {
            interface->start(token, delay);
        }
    }

    void stop() override {
        for (const auto &interface : interfaces) {
            interface->stop();
        }
    }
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
    const auto &type   = config.getDiscoveryType();
    const auto mcast   = [&config] {
        return std::make_unique<MulticastDiscoveryInterface>(config.getMulticastDiscoveryAddress(),
                                                             config.getMulticastDiscoveryPort());
    };
    const auto fs = [&config] {
        return std::make_unique<FSDiscoveryInterface>(config.getFsDiscoveryTokenDirectory());
    };
    if (type == CAPIO_MCAST_PROTO_FLAG) {
        return new DiscoveryService(mcast());
    }
    if (type == CAPIO_ALL_PROTO_FLAG) {
        std::vector<std::unique_ptr<DiscoveryInterface>> members;
        members.push_back(mcast());
        members.push_back(fs());
        return new DiscoveryService(std::make_unique<CompositeDiscoveryInterface>(std::move(members)));
    }
    return new DiscoveryService(fs());
}

#endif // CAPIO_DISCOVERY_HPP

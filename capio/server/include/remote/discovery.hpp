/**
 * @file discovery.hpp
 * @brief Server peer discovery interface (`DiscoveryInterface`) and coordinator
 * (`DiscoveryService`).
 *
 * Dynamic backends (`MTCLBackend`, `TailnetBackend`) rely on `DiscoveryService` to advertise
 * their connection token and discover peers via one of three strategies:
 * `MulticastDiscoveryInterface` (UDP multicast), `FSDiscoveryInterface` (token files in a shared
 * directory), or `HeadscaleDiscoveryInterface` (tailnet node status polling, when built with
 * `CAPIO_ENABLE_TAILNET`). Discovered peer tokens are handed directly to `Backend::connect_to()`.
 */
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
 * @brief Abstract interface implemented by CAPIO server discovery mechanisms.
 *
 * Concrete implementations (`MulticastDiscoveryInterface`, `FSDiscoveryInterface`, and optional
 * `HeadscaleDiscoveryInterface`) advertise or derive peer connection tokens and feed each
 * discovered peer token into `Backend::connect_to()`.
 */
class DiscoveryInterface {
  protected:
    /// @brief Flag set by `stop()` to signal background discovery/advertisement threads to exit.
    std::atomic_bool terminate = false;
    /// @brief Connection token advertised by this server instance.
    std::string advertisement_token;

  public:
    /// @brief Destroy the discovery interface.
    virtual ~DiscoveryInterface() = default;

    /**
     * @brief Start advertising this server's token and discovering remote server tokens.
     * @param token Connection token advertised by this server.
     * @param delay Interval in milliseconds between advertisements, directory scans, or status
     * polls.
     */
    virtual void start(const std::string &token, unsigned int delay) = 0;

    /// @brief Signal and join all background threads owned by this discovery interface.
    virtual void stop() = 0;
};

/**
 * @brief Coordinates local-node instance uniqueness and peer server discovery.
 *
 * Owns a `CapioShmCanary` shared-memory guard that prevents two CAPIO servers with the same
 * workflow name from running on the same node, together with the selected `DiscoveryInterface`
 * (`MulticastDiscoveryInterface`, `FSDiscoveryInterface`, or `HeadscaleDiscoveryInterface`) that
 * discovers peer endpoints and forwards their tokens to `Backend::connect_to()`.
 */
class DiscoveryService {

    /// @brief Shared-memory canary preventing duplicate local servers for the same workflow.
    std::unique_ptr<CapioShmCanary> shm_canary;

    /// @brief Active discovery strategy (multicast, shared filesystem, or Headscale).
    std::unique_ptr<DiscoveryInterface> discovery_interface;

  public:
    /**
     * @brief Create the configured `DiscoveryService` and assign it to the global
     * `discovery_service`.
     * @param configuration Resolved server settings choosing the discovery strategy and options.
     */
    static void make(const RuntimeConfiguration &configuration);

    /**
     * @brief Construct a discovery service wrapping @p discovery_interface and acquire the
     * workflow's `CapioShmCanary`.
     * @param discovery_interface Concrete discovery implementation that locates peer servers.
     * @throws std::runtime_error If the local shared-memory canary cannot be acquired.
     */
    explicit DiscoveryService(std::unique_ptr<DiscoveryInterface> discovery_interface);

    /// @brief Stop discovery threads and destroy the discovery interface and shared-memory canary.
    ~DiscoveryService();

    /**
     * @brief Start the selected discovery interface.
     *
     * Multicast discovery broadcasts and receives tokens over UDP; filesystem discovery publishes
     * `<host>.capio` atomically and scans the shared directory; Headscale discovery polls
     * `Backend::status()` for online tailnet peers.
     *
     * @param token Connection token provided by the active communication backend.
     * @param adv_delay Delay in milliseconds between advertisements, directory scans, or polls.
     * @throws std::runtime_error If @p token is empty or the underlying interface cannot start.
     */
    void start(const std::string &token, unsigned int adv_delay) const;

    /**
     * @brief Stop advertising and discovering server tokens.
     * @note The shared-memory canary remains active until this object is destroyed.
     */
    void stop() const;
};

#include "discovery/include.hpp"

/// @brief Initialize the global `discovery_service` using `RuntimeConfiguration::get()`.
inline void select_discovery_service() { DiscoveryService::make(RuntimeConfiguration::get()); }

#endif // CAPIO_DISCOVERY_HPP

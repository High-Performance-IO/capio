/**
 * @file headscale.hpp
 * @brief Headscale tailnet peer discovery (`HeadscaleDiscoveryInterface`) and peer token builder.
 *
 * Built only when `CAPIO_ENABLE_TAILNET` is enabled (`CAPIO_HAS_TAILNET`). Works exclusively with
 * `TailnetBackend` by reading the local tailnet node's peer list via `Backend::status()` without
 * needing a Headscale API key.
 */
#ifndef CAPIO_DISCOVERY_HEADSCALE_HPP
#define CAPIO_DISCOVERY_HEADSCALE_HPP

#include <string>
#include <thread>

#include "remote/backend/tailnet/status.hpp"

/**
 * @brief Build a peer connection token accepted by `TailnetBackend::connect_to()`.
 *
 * Replaces the host segment of @p own_token (`"tailnet:<host>:<port>"`) with @p peer_name while
 * preserving the scheme and port.
 *
 * @param own_token Token advertised by this server: `"tailnet:<host>:<port>"`.
 * @param peer_name Headscale node name of the discovered peer.
 * @return `"tailnet:<peer_name>:<port>"`, or an empty string if @p own_token is malformed.
 */
std::string headscale_peer_token(const std::string &own_token, const std::string &peer_name);

/**
 * @brief Discovers peer CAPIO servers from the node list of a Headscale tailnet.
 *
 * Requires `TailnetBackend` (no active advertisement or Headscale API key is needed): a background
 * thread periodically queries `Backend::status()`, filters peers via `parse_tailnet_status()`
 * using the optional ACL `tag`, and passes every online peer token to `Backend::connect_to()`.
 * `TailnetBackend` then validates workflow membership during its hello exchange, so `tag` is only
 * an optional filter to skip unrelated machines on the tailnet.
 */
class HeadscaleDiscoveryInterface : public DiscoveryInterface {
    std::string tag;                    ///< Optional ACL tag filter (empty accepts all tailnet
                                        ///< peers).
    std::thread *poll_thread = nullptr; ///< Background thread polling `Backend::status()`.

  public:
    /**
     * @brief Construct a Headscale discovery interface.
     * @param node_tag Optional ACL tag filter (e.g., `"tag:capio"`); empty connects to all online
     * non-monitor nodes.
     */
    explicit HeadscaleDiscoveryInterface(std::string node_tag);

    /// @brief Stop and join the polling thread before destruction.
    ~HeadscaleDiscoveryInterface() override;

    /**
     * @brief Verify that the active backend provides tailnet status and start polling for peers.
     * @param token Local tailnet token (`"tailnet:<host>:<port>"`) supplying the peer port.
     * @param adv_delay Delay in milliseconds between consecutive tailnet status polls.
     * @throws std::runtime_error If the active backend is not a tailnet backend (`status()` is
     * empty).
     */
    void start(const std::string &token, unsigned int adv_delay) override;

    /// @brief Signal and join the Headscale status polling thread.
    void stop() override;
};

#endif // CAPIO_DISCOVERY_HEADSCALE_HPP

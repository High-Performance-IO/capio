/**
 * @file status.hpp
 * @brief Parsers for Tailscale/Headscale local status JSON (`HeadscalePeer`,
 * `parse_tailnet_status()`, and `tailnet_login_url()`).
 *
 * Uses no server globals so that standalone tools such as `capio-tools` can compile and reuse the
 * status parser directly.
 */
#ifndef CAPIO_SERVER_REMOTE_BACKEND_TAILNET_STATUS_HPP
#define CAPIO_SERVER_REMOTE_BACKEND_TAILNET_STATUS_HPP

#include <string>
#include <vector>

/// @brief Peer node reported by Headscale in a tailnet status response.
struct HeadscalePeer {
    /// @brief Short DNS or host name of the node in the tailnet, used by `Backend::connect_to()`.
    std::string name;
    /// @brief Whether Headscale currently reports the node as online.
    bool online = false;
    /// @brief ACL tags attached to the node (for example `"tag:capio"`).
    std::vector<std::string> tags;
};

/**
 * @brief Parse peer nodes from a Tailscale local status JSON payload.
 *
 * Monitor nodes whose names start with `CAPIO_MONITOR_HOSTNAME_PREFIX` are filtered out so
 * servers do not attempt to dial monitoring clients.
 *
 * @param json Status JSON as returned by `TailnetNode::status()`.
 * @param tag Optional ACL tag filter (for example `"tag:capio"`); empty accepts all peers.
 * @return List of matching peer entries (excluding monitors).
 * @throws std::runtime_error If @p json is not valid JSON or lacks the `Self` status field.
 */
std::vector<HeadscalePeer> parse_tailnet_status(const std::string &json, const std::string &tag);

/**
 * @brief Extract the interactive login URL (`AuthURL`) from a tailnet status JSON payload.
 * @param json Status JSON as returned by `TailnetNode::status()`.
 * @return Login URL string, or an empty string if the node is not waiting for interactive login
 * or @p json cannot be parsed.
 */
std::string tailnet_login_url(const std::string &json);

#endif // CAPIO_SERVER_REMOTE_BACKEND_TAILNET_STATUS_HPP

#ifndef CAPIO_SERVER_REMOTE_BACKEND_TAILNET_STATUS_HPP
#define CAPIO_SERVER_REMOTE_BACKEND_TAILNET_STATUS_HPP

#include <string>
#include <vector>

/// @brief A node of the tailnet: another CAPIO server, or a machine that runs none.
struct HeadscalePeer {
    /// Name of the node in the tailnet, which connect_to() takes
    std::string name;
    /// Whether Headscale reports the node as connected
    bool online = false;
    /// Tags of the node, e.g. "tag:capio"
    std::vector<std::string> tags;
};

/**
 * @brief Read the other nodes from the status of a tailnet node.
 *
 * @param json The status, as TailnetNode::status() returns it
 * @param tag Tag of the nodes of interest, e.g. "tag:capio"; empty accepts every node
 * @return The nodes with @p tag, without the monitors (CAPIO_MONITOR_HOSTNAME_PREFIX)
 * @throws std::runtime_error If @p json is not a status.
 */
std::vector<HeadscalePeer> parse_tailnet_status(const std::string &json, const std::string &tag);

/**
 * @brief The address where the user adds a node that joins without a key.
 * @param json The status of the node, as for parse_tailnet_status()
 * @return The URL, or an empty string if the node waits for no login
 */
std::string tailnet_login_url(const std::string &json);

#endif // CAPIO_SERVER_REMOTE_BACKEND_TAILNET_STATUS_HPP

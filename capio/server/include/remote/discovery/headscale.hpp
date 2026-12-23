#ifndef CAPIO_DISCOVERY_HEADSCALE_HPP
#define CAPIO_DISCOVERY_HEADSCALE_HPP

#include <string>
#include <thread>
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
 * @param json The status, as Backend::status() returns it
 * @param tag Tag of the nodes of interest, e.g. "tag:capio"; empty accepts every node
 * @return The nodes with @p tag
 * @throws std::runtime_error If @p json is not a status.
 */
std::vector<HeadscalePeer> parse_tailnet_status(const std::string &json, const std::string &tag);

/**
 * @brief Build the token that the tailnet backend accepts in connect_to().
 * @param own_token Token advertised by this server: "tailnet:<host>:<port>".
 * @param peer_name Headscale name of the peer.
 * @return "tailnet:<peer_name>:<port>", or an empty string if @p own_token is malformed.
 */
std::string headscale_peer_token(const std::string &own_token, const std::string &peer_name);

/**
 * @brief Finds the servers for the tailnet backend, among the nodes of its tailnet.
 *
 * Nothing is advertised and no key is needed: the node of the backend lists the others, and each
 * one that is online is given to Backend::connect_to(), which refuses the servers of other
 * workflows. A tag, if one is configured, leaves out the other machines.
 */
class HeadscaleDiscoveryInterface : public DiscoveryInterface {
    std::string tag;
    std::thread *poll_thread = nullptr;

  public:
    /// @param node_tag Connect only to the nodes with this tag (empty: to all)
    explicit HeadscaleDiscoveryInterface(std::string node_tag);

    ~HeadscaleDiscoveryInterface() override;

    /**
     * @brief Start listing the nodes of the tailnet, and connecting to them.
     * @param token Connection token of this server, which gives the port of the peers
     * @param adv_delay Delay in milliseconds between two reads of the list
     * @throws std::runtime_error If the backend is not the tailnet one.
     */
    void start(const std::string &token, unsigned int adv_delay) override;

    void stop() override;
};

#endif // CAPIO_DISCOVERY_HEADSCALE_HPP

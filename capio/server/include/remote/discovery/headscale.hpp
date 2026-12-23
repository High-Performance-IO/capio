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
 * @brief Decode the status of a tailnet node: the other nodes that it sees. The name is the first
 * label of the `DNSName` of the node, or its `HostName` when there is none.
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
 * @return "tailnet:<peer_name>:<port>", as all servers listen on the same port; an empty string if
 * @p own_token is malformed.
 */
std::string headscale_peer_token(const std::string &own_token, const std::string &peer_name);

/**
 * @brief Discovers the CAPIO servers among the nodes of a Headscale tailnet, for the tailnet
 * backend.
 *
 * Nothing is advertised, and no key is needed: joining the tailnet is what announces a server. The
 * tailnet node of the backend lists the others (Backend::status()) at every interval, and each one
 * that is online is handed to Backend::connect_to(). The tailnet may have other machines, and
 * servers of other workflows: the backend tells them apart when it connects. A tag, if one is
 * configured, leaves them out before that.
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
     * @param token Connection token of this server: the tokens of the peers are made from it with
     * their names
     * @param adv_delay Delay in milliseconds between two reads of the list
     * @throws std::runtime_error If the backend is not the tailnet one.
     */
    void start(const std::string &token, unsigned int adv_delay) override;

    void stop() override;
};

#endif // CAPIO_DISCOVERY_HEADSCALE_HPP

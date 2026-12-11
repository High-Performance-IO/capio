#ifndef CAPIO_DISCOVERY_HEADSCALE_HPP
#define CAPIO_DISCOVERY_HEADSCALE_HPP

#include <string>
#include <thread>
#include <vector>

/**
 * @brief A CAPIO peer found in the Headscale node list.
 */
struct HeadscalePeer {
    /// Node name in Headscale, which is also the CAPIO node name (hostname) of the peer
    std::string name;
    /// Whether Headscale reports the node as connected to the control server
    bool online = false;
    /// Tags of the node, e.g. "tag:capio"
    std::vector<std::string> tags;
};

/**
 * @brief Decode the answer of the Headscale REST gateway to `GET /api/v1/node`.
 *
 * Only the nodes that have the tag @p tag are returned, so that a Headscale shared with other uses
 * lists only the CAPIO servers. The name is the `givenName` of the node, or its
 * `name` when there is none.
 *
 * @param json Body of the HTTP answer.
 * @param tag Tag of the nodes of interest, e.g. "tag:capio"; empty accepts every node.
 * @throws std::runtime_error If @p json is not an answer of the node list.
 */
std::vector<HeadscalePeer> parse_headscale_nodes(const std::string &json,
                                                 const std::string &tag);

/**
 * @brief Build the token that the tailnet backend accepts in connect_to().
 * @param own_token Token advertised by this server: "tailnet:<host>:<port>".
 * @param peer_name Headscale name of the peer.
 * @return "tailnet:<peer_name>:<port>", as all servers listen on the same port; an empty string if
 * @p own_token is malformed.
 */
std::string headscale_peer_token(const std::string &own_token, const std::string &peer_name);

/**
 * @brief Discovers CAPIO servers by asking a Headscale control server which nodes it knows.
 *
 * Nothing is advertised: joining the tailnet is what announces a server. The list of nodes is
 * read at every interval through the REST gateway of Headscale, and each node that is online,
 * is not this one and has the configured tag is handed to Backend::connect_to().
 */
class HeadscaleDiscoveryInterface : public DiscoveryInterface {
    std::string url;
    std::string api_key;
    std::string tag;
    std::thread *poll_thread = nullptr;

  public:
    /**
     * @param headscale_url Base URL of Headscale, e.g. https://headscale.example.org
     * @param headscale_api_key API key of Headscale (never logged)
     * @param node_tag Only the nodes with this tag are CAPIO servers (empty: all)
     * @throws std::runtime_error If the URL or the API key are empty.
     */
    HeadscaleDiscoveryInterface(std::string headscale_url, std::string headscale_api_key,
                                std::string node_tag);

    ~HeadscaleDiscoveryInterface() override;

    /// @param adv_delay Delay in milliseconds between two reads of the node list
    void start(const std::string &token, unsigned int adv_delay) override;

    void stop() override;
};

#endif // CAPIO_DISCOVERY_HEADSCALE_HPP

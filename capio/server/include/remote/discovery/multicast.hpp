/**
 * @file multicast.hpp
 * @brief UDP multicast server discovery (`MulticastDiscoveryInterface`).
 */
#ifndef CAPIO_DISCOVERY_MULTICAST_HPP
#define CAPIO_DISCOVERY_MULTICAST_HPP
#include <string>

/**
 * @brief Discovers CAPIO servers by exchanging connection tokens over IPv4 UDP multicast.
 *
 * Spawns one thread that periodically multicasts this server's connection token and a second
 * thread that listens on the multicast group and feeds every received token to
 * `Backend::connect_to()`.
 */
class MulticastDiscoveryInterface : public DiscoveryInterface {

    /// @brief Background thread periodically broadcasting this server's connection token.
    std::thread *advertisement_thread = nullptr;

    /// @brief Background thread listening for peer tokens on the multicast group.
    std::thread *mcast_listener_thread = nullptr;

    /// @brief IPv4 multicast group address used to advertise and receive tokens.
    const std::string capio_multicast_adv_address;

    /// @brief UDP port number for the multicast group.
    const unsigned int capio_multicast_adv_port;

  public:
    /**
     * @brief Construct a multicast discovery interface.
     * @param mcast_addr IPv4 multicast group address used to exchange tokens.
     * @param mcast_port UDP port used to exchange tokens.
     */
    MulticastDiscoveryInterface(const std::string &mcast_addr, unsigned int mcast_port);

    /// @brief Destroy the multicast discovery interface (caller must invoke `stop()` first).
    ~MulticastDiscoveryInterface() override;

    /**
     * @brief Start the multicast listener and periodic advertisement threads.
     * @param token Connection token advertised by this server.
     * @param adv_delay Delay in milliseconds between consecutive advertisements.
     */
    void start(const std::string &token, unsigned int adv_delay) override;

    /// @brief Signal and join both the multicast listener and advertisement threads.
    void stop() override;
};

#endif // CAPIO_DISCOVERY_MULTICAST_HPP

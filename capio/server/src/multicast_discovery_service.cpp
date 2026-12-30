/**
 * @file multicast_discovery_service.cpp
 * @brief `MulticastDiscoveryInterface` implementation and UDP multicast worker threads.
 */

#include <arpa/inet.h>
#include <sys/socket.h>

#include "calf/StdOutLogger.h"
#include "calf/StlLogger.h"

#include "remote/backend.hpp"
#include "remote/discovery.hpp"
#include "server/include/remote/discovery.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/common.hpp"
#include "utils/server_state.hpp"

/// @brief Option value enabling `SO_REUSEADDR` on the multicast listener socket.
int REUSE_MCAST_SOCKET = 1;

/**
 * @brief Background thread periodically sending @p advertisement_token to the UDP multicast group.
 * @param terminate Atomic stop flag checked before each datagram send.
 * @param delay_ms Sleep interval in milliseconds between multicast announcements.
 * @param advertisement_token Connection token broadcast to peers.
 * @param adv_addr IPv4 multicast group address.
 * @param adv_port UDP multicast port number.
 */
void advertise(const std::atomic_bool *terminate, const unsigned int delay_ms,
               const std::string &advertisement_token, const std::string &adv_addr,
               const unsigned int adv_port) {
    const int advert_sock_fd = socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in advert_multicast_addr{};
    advert_multicast_addr.sin_family      = AF_INET;
    advert_multicast_addr.sin_port        = htons(adv_port);
    advert_multicast_addr.sin_addr.s_addr = inet_addr(adv_addr.c_str());

    while (!*terminate) {
        std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
        sendto(advert_sock_fd, advertisement_token.data(), advertisement_token.size(), 0,
               reinterpret_cast<sockaddr *>(&advert_multicast_addr), sizeof(advert_multicast_addr));
    }

    close(advert_sock_fd);
}

/**
 * @brief Background thread joining the IPv4 multicast group and forwarding received tokens to
 * `Backend::connect_to()`.
 * @param terminate Atomic stop flag checked after each 100 ms receive timeout.
 * @param adv_addr IPv4 multicast group address to join.
 * @param adv_port UDP port to bind for incoming discovery datagrams.
 */
void mcast_thread_discovery_service(const std::atomic_bool *terminate, const std::string &adv_addr,
                                    const unsigned int adv_port) {
    START_LOG(gettid(), "call()");

    int sockfd = socket(AF_INET, SOCK_DGRAM, 0);

    setsockopt(sockfd, SOL_SOCKET, SO_REUSEADDR, &REUSE_MCAST_SOCKET, sizeof(REUSE_MCAST_SOCKET));

    timeval tv{};
    tv.tv_sec  = 0;
    tv.tv_usec = 100000; // 100,000 microseconds = 100ms
    setsockopt(sockfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    sockaddr_in local_addr{};
    local_addr.sin_family      = AF_INET;
    local_addr.sin_port        = htons(adv_port);
    local_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(sockfd, reinterpret_cast<sockaddr *>(&local_addr), sizeof(local_addr)) == -1) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR,
                         "Error: unable to bind to multicast socket. Error is: %s",
                         std::strerror(errno));
        close(sockfd);
        return;
    }

    ip_mreq mreq{};
    mreq.imr_multiaddr.s_addr = inet_addr(adv_addr.c_str());
    mreq.imr_interface.s_addr = htonl(INADDR_ANY);
    setsockopt(sockfd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq));

    char incoming_token[2 * HOST_NAME_MAX] = {0};

    while (!*terminate) {

        bzero(incoming_token, 2 * HOST_NAME_MAX);

        if (recvfrom(sockfd, incoming_token, sizeof(incoming_token) - 1, 0, nullptr, nullptr) > 0) {
            backend->connect_to(incoming_token);
        }
    }
    close(sockfd);
}

void MulticastDiscoveryInterface::stop() {
    terminate = true;

    if (mcast_listener_thread != nullptr && mcast_listener_thread->joinable()) {
        mcast_listener_thread->join();
        delete mcast_listener_thread;
        mcast_listener_thread = nullptr;
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_INFO, "Multicast listener service stopped.");
    }

    if (advertisement_thread != nullptr && advertisement_thread->joinable()) {
        advertisement_thread->join();
        delete advertisement_thread;
        advertisement_thread = nullptr;
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_INFO, "Multicast advertisement service stopped.");
    }
}

MulticastDiscoveryInterface::~MulticastDiscoveryInterface() = default;

MulticastDiscoveryInterface::MulticastDiscoveryInterface(const std::string &mcast_addr,
                                                         unsigned int mcast_port)
    : capio_multicast_adv_address(mcast_addr), capio_multicast_adv_port(mcast_port) {}

void MulticastDiscoveryInterface::start(const std::string &token, unsigned int adv_delay) {
    mcast_listener_thread = new std::thread(mcast_thread_discovery_service, &terminate,
                                            capio_multicast_adv_address, capio_multicast_adv_port);

    advertisement_thread = new std::thread(advertise, &terminate, adv_delay, token,
                                           capio_multicast_adv_address, capio_multicast_adv_port);
}

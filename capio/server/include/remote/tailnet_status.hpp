#ifndef CAPIO_SERVER_REMOTE_TAILNET_STATUS_HPP
#define CAPIO_SERVER_REMOTE_TAILNET_STATUS_HPP

#include <string>
#include <vector>

/**
 * @brief Something that knows the tailnet from the inside: the nodes that this one can see.
 *
 * Implemented by the tailnet backend, and used by the discovery when it has no API key of
 * Headscale: the pre-auth key that joined the tailnet is then the only key needed.
 */
class TailnetStatusSource {
  public:
    virtual ~TailnetStatusSource() = default;

    /**
     * @return The status of this node, as `GET /localapi/v0/status` of Tailscale answers it
     * @throws std::runtime_error If it cannot be read.
     */
    virtual std::string tailnet_status() = 0;
};

/**
 * @brief GET @p url with libcurl.
 *
 * @param header One more header of the request
 * @param user_password "user:password" of the basic authentication (empty: none)
 * @param use_proxy Whether to honour the proxy variables of the environment
 * @throws std::runtime_error If the request fails or the answer is not 200. The message contains
 * neither the header nor the password.
 */
std::string tailnet_http_get(const std::string &url, const std::string &header,
                             const std::string &user_password, bool use_proxy);

#endif // CAPIO_SERVER_REMOTE_TAILNET_STATUS_HPP

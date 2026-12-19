#ifndef CAPIO_SERVER_UTILS_HTTP_CLIENT_HPP
#define CAPIO_SERVER_UTILS_HTTP_CLIENT_HPP

#include <string>

/**
 * @class HttpClient
 * @brief The one HTTP request that the tailnet parts of the server make: a blocking GET that
 * returns the body of the answer.
 *
 * @section users Who uses it
 * - The tailnet backend asks the **LocalAPI of its own node** (Tailscale's `GET
 *   /localapi/v0/status`) which nodes it sees, so that the discovery can find the other servers
 *   without a Headscale API key. That server is in this process, on the loopback interface, and
 *   needs a header and a password.
 * - The Headscale discovery, when it is given an API key, reads the node list of **Headscale**
 *   (`GET /api/v1/node`), with a bearer token. That server is somewhere else, perhaps behind the
 *   proxy that the environment names.
 *
 * Both only ever read, and both treat anything but "200 and a body" as a failure to report and try
 * again at the next interval, so the class has one operation and no state.
 *
 * @section behaviour Behaviour
 * - It blocks for up to 10 seconds (connecting, sending and receiving together).
 * - Redirects are not followed.
 * - Each call has its own libcurl handle: it can be called from any thread, at the same time as
 *   other calls. (libcurl initializes itself at the first call.)
 *
 * @section secrets Secrets
 * The header and the password are credentials. They are never logged, and the messages of the
 * exceptions never contain them: those say what libcurl says (it does not repeat them) or the
 * status code of the answer.
 *
 * It needs libcurl, so it is built only with CAPIO_ENABLE_TAILNET.
 */
class HttpClient {
  public:
    /**
     * @brief GET @p url and return the body of the answer.
     *
     * @param url Complete URL, e.g. `http://127.0.0.1:41112/localapi/v0/status` or
     * `https://headscale.example.org/api/v1/node`
     * @param header One more header of the request, as a whole line (`Name: value`, e.g.
     * `Authorization: Bearer <key>`); empty: none
     * @param user_password `user:password` of a basic authentication; empty: none. The user may be
     * empty (`:password`), as for the LocalAPI of Tailscale
     * @param use_proxy Whether to honour the proxy variables of the environment (`http_proxy`,
     * `https_proxy`, `no_proxy`). A server in this process must not go through one: pass false
     * @return The body of the answer, whatever its content
     * @throws std::runtime_error If the request cannot be made or does not finish (the message is
     * the one of libcurl, e.g. "Couldn't connect to server" or "Timeout was reached"), or the
     * answer is not 200 (the message is "HTTP <code>"; no other 2xx counts).
     */
    static std::string get(const std::string &url, const std::string &header,
                           const std::string &user_password, bool use_proxy);
};

#endif // CAPIO_SERVER_UTILS_HTTP_CLIENT_HPP

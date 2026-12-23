#ifndef CAPIO_SERVER_CONTROL_CONTROL_REQUESTS_HPP
#define CAPIO_SERVER_CONTROL_CONTROL_REQUESTS_HPP

#include <array>
#include <chrono>
#include <functional>
#include <optional>
#include <string>
#include <utility>

#include "common/control.hpp"
#include "control/control_relay.hpp"
#include "storage/manager.hpp"

class JsonWriter;

/**
 * @brief The control requests of a server: what a monitor asks it, and what it answers.
 *
 * A request is "<code> <target> <arguments>" (see common/control.hpp). execute() runs it here when
 * the target is this server, and relays it to the target otherwise, so that every server answers
 * through any of them, whatever the backend. There is one public member for each request, named
 * after it; each returns the JSON of the reply. The table from codes to members is written by
 * hand.
 *
 * The requests read the state of the server with the getters of its managers, which copy it under
 * their locks: they never change it, but for COMMIT and RELEASE.
 */
class ControlRequests {
    /// @brief A request to run here: its arguments, and the bytes of payload that came with it
    struct Request {
        std::string args; ///< what follows the target, the path last
        long payload = 0; ///< bytes of payload, for a probe of the link
    };

    /// @brief A member that answers one request
    using Handler = std::string (ControlRequests::*)(const Request &);

    ControlRelay &_relay; ///< carries the requests for other servers
    /// When the server started, for its uptime
    const std::chrono::steady_clock::time_point _started = std::chrono::steady_clock::now();
    /// The member of each request code
    const std::array<Handler, CAPIO_CONTROL_NR_REQUESTS> _handlers;

    /// @brief The table from codes to members @return the table
    static std::array<Handler, CAPIO_CONTROL_NR_REQUESTS> _buildTable();

    /**
     * @brief Split the first word from @p text
     * @param text the text
     * @return the first word, and the rest after the spaces that follow it
     */
    static std::pair<std::string, std::string> _splitWord(const std::string &text);

    /**
     * @brief Read a number
     * @param text the number, in decimal
     * @param fallback what to return if @p text is empty or not a number
     * @return the number
     */
    static long long _toNumber(const std::string &text, long long fallback);

    /**
     * @brief The name of a variant, as the replies write it
     * @param variant CAPIO_VARIANT_MEMORY, CAPIO_VARIANT_FS, or 0
     * @return "memory", "fs" or "unknown"
     */
    static const char *_variantName(char variant);

    /// @brief The node name of this server @return the name
    static std::string _node();

    /**
     * @brief A reply that succeeded: {"ok":true,"node":...,"data":...}
     * @param data writes the data of the reply
     * @return the JSON of the reply
     */
    static std::string _ok(const std::function<void(JsonWriter &)> &data);

    /**
     * @brief A reply that failed: {"ok":false,"node":...,"error":...}
     * @param message what went wrong
     * @return the JSON of the reply
     */
    static std::string _error(const std::string &message);

    /// @brief The hexadecimal digits of some bytes, two for each @param bytes the bytes
    /// @return the digits
    static std::string _toHex(const std::string &bytes);

    /**
     * @brief The bytes of a file of the FS variant, which is on the file system
     * @param path its path in CAPIO_DIR
     * @param offset the first byte
     * @param count the number of bytes
     * @return the bytes, or nothing if there is no such file under the root of the server
     * @throws std::runtime_error If @p path is not a regular file, or cannot be read.
     */
    static std::optional<StorageManager::FileBytes> _readFromDisk(const std::string &path,
                                                                  off64_t offset, off64_t count);

    /// @brief The microseconds of a round trip to @p node, through the relay
    /// @param node the node name of the server
    /// @return the microseconds
    /// @throws std::runtime_error If @p node does not answer.
    double _roundTrip(const std::string &node);

  public:
    /// @param relay carries the requests for other servers
    explicit ControlRequests(ControlRelay &relay);

    /**
     * @brief Run a request here, or relay it to its target
     * @param request "<code> <target> <arguments>"
     * @param payload bytes of payload that came with it
     * @return the JSON of the reply
     */
    std::string execute(const std::string &request, long payload = 0);

    /// @brief HELLO: the protocol and the node @param request the request @return the reply
    std::string hello(const Request &request);
    /// @brief INFO: what the server is @param request the request @return the reply
    std::string info(const Request &request);
    /// @brief PEERS: the other servers @param request the request @return the reply
    std::string peers(const Request &request);
    /// @brief CLIENTS: the clients @param request the request @return the reply
    std::string clients(const Request &request);
    /// @brief FILES: the files, "[prefix]" @param request the request @return the reply
    std::string files(const Request &request);
    /// @brief WAITERS: the threads that wait @param request the request @return the reply
    std::string waiters(const Request &request);
    /// @brief PING: "[node [rounds]]" @param request the request @return the reply
    std::string ping(const Request &request);
    /// @brief PROBE: "[node bytes]" @param request the request @return the reply
    std::string probe(const Request &request);
    /// @brief COMMIT: "<path>" @param request the request @return the reply
    std::string commit(const Request &request);
    /// @brief RELEASE: "<waiter id>" @param request the request @return the reply
    std::string release(const Request &request);
    /// @brief HISTORY: the clients that connected @param request the request @return the reply
    std::string history(const Request &request);
    /// @brief CONFIG: the resolved configuration @param request the request @return the reply
    std::string config(const Request &request);
    /// @brief READ: "<offset> <count> <path>" @param request the request @return the reply
    std::string read(const Request &request);
};

#endif // CAPIO_SERVER_CONTROL_CONTROL_REQUESTS_HPP

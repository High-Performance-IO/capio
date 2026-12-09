#ifndef CAPIO_SERVER_REMOTE_HOME_NODE_SERVICE_HPP
#define CAPIO_SERVER_REMOTE_HOME_NODE_SERVICE_HPP

#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>

#include "calf/StlLogger.h"
#include "remote/backend.hpp"
#include "utils/server_state.hpp"
#include "utils/types.hpp"

class CapioFile;

/**
 * @brief Knows which server holds each file: its home node.
 *
 * Each server keeps a table of the files it has heard of and their homes, updated over the
 * communication backend:
 * - the server that creates a file is its home and announces it to the others (claimHome());
 * - the home that removes a file tells the others to forget it (remove());
 * - a server that does not know a file asks the others (lookup());
 *
 * The home follows the policy `storage.home_node` of CAPIO-CL: `create` (default) is the server of
 * the first producer, a node name (manual) is that server. It does nothing else: what is done to a
 * file once its home is known (data, unlink, rename) is up to the handlers.
 *
 * Lookups and waits block until the other servers answer: never call them from the remote listener
 * thread.
 */
class HomeNodeService {
    /// @brief Protects every member below
    mutable std::mutex _mutex;
    /// @brief Signalled when a home is learnt or a query is answered
    std::condition_variable _changed;
    /// @brief Home node of each known path
    std::unordered_map<std::string, std::string> _homes;

    /// @brief A lookup waiting for the answers of the other servers
    struct Query {
        std::size_t awaited;               ///< answers still missing
        std::optional<std::string> home;   ///< set when a server answers that it holds the file
    };
    /// @brief Lookups in progress, by identifier
    std::unordered_map<long, Query> _queries;
    /// @brief Identifier of the next lookup
    long _next_query_id = 0;

    /// @brief How long a lookup waits for the other servers
    std::chrono::milliseconds _query_timeout;
    /// @brief How often waitForHome() asks again, in case an announcement was missed
    std::chrono::milliseconds _requery_interval;

    /// @brief Send a request to every other server, as Backend::send_server_request()
    /// @return how many servers it was sent to
    template <typename... Fields>
    static std::size_t _broadcast(int code, const std::filesystem::path &path,
                                  const Fields &...fields) {
        std::size_t sent = 0;
        for (const auto &node : backend->get_nodes()) {
            if (node != backend->get_node_name()) {
                backend->send_server_request(node, code, path, fields...);
                ++sent;
            }
        }
        return sent;
    }

    /// @brief The node the manual policy gives @p path to, if any
    static std::optional<std::string> _designatedHome(const std::filesystem::path &path);

    /// @brief Whether the backend knows @p node, waiting up to the query timeout for it to connect
    bool _waitForServer(const std::string &node) const;

  public:
    /// @brief A service that knows no file. The timeouts are the server's
    /// --location-query-timeout and --location-requery-interval.
    HomeNodeService(std::chrono::milliseconds query_timeout,
                    std::chrono::milliseconds requery_interval);

    HomeNodeService(const HomeNodeService &)            = delete;
    HomeNodeService &operator=(const HomeNodeService &) = delete;

    /// @brief Home of a file, if this server knows it. Asks nobody.
    [[nodiscard]] std::optional<std::string> getHome(const std::filesystem::path &path) const;

    /// @brief Home of a file, asking the other servers if this one does not know it. Blocks until
    /// all answered, one holds the file, or the query timeout passes.
    std::optional<std::string> lookup(const std::filesystem::path &path);

    /// @brief Wait, as long as it takes, until some server holds a file. Wakes on the announcement.
    std::string waitForHome(const std::filesystem::path &path);

    /// @brief Make this server the home of a file just created here, and announce it
    void setHome(const std::filesystem::path &path);

    /**
     * @brief Give a file just produced here its home, if it has none: this server with the create
     * policy, the designated node with the manual one. If that is another server, the caller sends
     * it the file with forward_data(). A designated node that does not connect in time is ignored,
     * with a warning.
     * @return true if this server is the home
     */
    [[nodiscard]] bool claimHome(const std::filesystem::path &path);

    /**
     * @brief Settle which server keeps a file that this one and @p other both created: the
     * designated node if it is one of them, otherwise the one whose name sorts first.
     * @return true if this server gave the file up
     */
    [[nodiscard]] bool settleConflict(const std::filesystem::path &path, const std::string &other);

    /// @brief Forget a removed file, and tell the others if this server was its home.
    /// @return 1 if this server knew the file, 2 otherwise, as rmdir replies
    int remove(const std::filesystem::path &path);

    /// @brief Update the table after a rename done here
    void rename(const std::filesystem::path &oldpath, const std::filesystem::path &newpath);

    /// @brief Record that @p home holds a file, telling nobody. A home this server has for itself
    /// is kept, so a directory both write into is not taken away.
    void learn(const std::filesystem::path &path, const std::string &home);

    /// @brief Forget that @p home holds a file, telling nobody. A path now held by another server
    /// is kept.
    /// @return true if the path was recorded as held by @p home
    bool forget(const std::filesystem::path &path, const std::string &home);

    /// @brief Whether another server is known to hold a file
    [[nodiscard]] bool isHeldElsewhere(const std::filesystem::path &path) const;

    /// @brief Answer another server's lookup: whether this server is the home of the file
    void answerQuery(long query_id, const std::filesystem::path &path,
                     const std::string &source) const;

    /// @brief Record an answer to one of this server's lookups. One that already ended is ignored.
    void receiveAnswer(long query_id, bool holds, const std::string &source);
};

#endif // CAPIO_SERVER_REMOTE_HOME_NODE_SERVICE_HPP

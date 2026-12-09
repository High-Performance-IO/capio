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
 * - unlink and rename are done by the home: the other servers send it the request.
 *
 * The home follows the policy `storage.home_node` of CAPIO-CL: `create` (default) is the server of
 * the first producer, a node name (manual) is that server. A server producing a file held elsewhere
 * sends the home its data (forwardData()) and closes (forwardClose()). The commit goes through
 * CAPIO-CL: the producer's server records it (publishCommit()), the home watches for it
 * (watchCommit()).
 *
 * Thread id -1 stands for no client of this server: another server asked the operation.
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

    /// @brief Send a request to every other server. The path goes last, so it may hold spaces.
    /// @return how many servers it was sent to
    static std::size_t _broadcast(int code, const std::string &fields,
                                  const std::filesystem::path &path);

    /// @brief Send a request to the server @p target. The path goes last, so it may hold spaces.
    static void _send(int code, const std::string &fields, const std::filesystem::path &path,
                      const std::string &target);

    /// @brief The node the manual policy gives @p path to, if any
    static std::optional<std::string> _designatedHome(const std::filesystem::path &path);

    /// @brief Whether the backend knows @p node, waiting up to the query timeout for it to connect
    bool _waitForServer(const std::string &node) const;

    /// @brief The server that has to unlink or rename @p path, if it is not this one. May ask
    /// every other server
    std::optional<std::string> _remoteHome(const std::filesystem::path &path);

    /// @brief Unlink a file held here, unless it is still open. Returns the client's reply: 0, or
    /// -1 if the file is not here
    long _unlinkHere(const std::filesystem::path &path);

    /// @brief Rename a file held here. Returns the client's reply: 0, or 1 if the file is not here
    long _renameHere(int tid, const std::filesystem::path &oldpath,
                     const std::filesystem::path &newpath);

    /// @brief A file held here leaves CAPIO_DIR: its name goes, the file stays for the descriptors
    /// open on it. Returns as _renameHere()
    long _leaveHere(int tid, const std::filesystem::path &oldpath);

    /// @brief Remove the file a rename replaces, wherever it is
    void _dropReplaced(const std::filesystem::path &path);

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
     * it the file with forwardData(). A designated node that does not connect in time is ignored,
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

    /// @brief Unlink a file for a client: here if this server is the home, otherwise on the home,
    /// whose reply answers the client. Not from the remote listener thread.
    void unlinkFile(int tid, const std::filesystem::path &path);

    /// @brief Rename a file for a client, as unlinkFile(). An empty @p newpath leaves CAPIO_DIR.
    void renameFile(int tid, const std::filesystem::path &oldpath,
                    const std::filesystem::path &newpath);

    /// @brief The home side of unlinkFile(). @p tid is -1 if @p source expects no reply.
    void serveUnlink(int tid, const std::filesystem::path &path, const std::string &source);

    /// @brief The home side of renameFile()
    void serveRename(int tid, const std::filesystem::path &oldpath,
                     const std::filesystem::path &newpath, const std::string &source);

    /// @brief The home answered a rename: let the descriptors open here follow the file, and
    /// answer the client. @p result is 0 if the home renamed it.
    static void completeRename(int tid, long result, const std::filesystem::path &oldpath,
                               const std::filesystem::path &newpath);

    /// @brief Another server announced a file: learn() it, or settleConflict() if this server
    /// created it too
    void announced(const std::filesystem::path &path, const std::string &source);

    /// @brief Another server removed a file it was home of: forget() it, and drop what this server
    /// kept of it, unless it is still open
    void removed(const std::filesystem::path &path, const std::string &source);

    /// @brief Whether another server is known to hold a file
    [[nodiscard]] bool isHeldElsewhere(const std::filesystem::path &path) const;

    /// @brief Send the home the data [@p offset, @p end) written here. Nothing if this server is
    /// the home or it is unknown. With @p end equal to @p offset the home only creates the file.
    void forwardData(const std::filesystem::path &path, const CapioFile &c_file, off64_t offset,
                     off64_t end);

    /// @brief Tell the home that a producer here closed the file
    void forwardClose(const std::filesystem::path &path);

    /// @brief Record in CAPIO-CL that a producer here committed a file held elsewhere. The home
    /// sees it with watchCommit().
    void publishCommit(const std::filesystem::path &path) const;

    /// @brief Another server sent data it wrote, or created the file here. Called by the remote
    /// listener thread.
    void receiveData(const std::filesystem::path &path, const std::string &source, off64_t offset,
                     off64_t nbytes);

    /// @brief A producer on another server closed the file: count it, and commit the file if its
    /// rule is on_close and all closes happened
    static void receiveClose(const std::filesystem::path &path);

    /// @brief Commit a file held here when CAPIO-CL says it was committed elsewhere. CAPIO-CL has
    /// no notification, so a waiter polls it.
    static void watchCommit(const std::filesystem::path &path);

    /// @brief Answer another server's lookup: whether this server is the home of the file
    void answerQuery(long query_id, const std::filesystem::path &path,
                     const std::string &source) const;

    /// @brief Record an answer to one of this server's lookups. One that already ended is ignored.
    void receiveAnswer(long query_id, bool holds, const std::string &source);
};

#endif // CAPIO_SERVER_REMOTE_HOME_NODE_SERVICE_HPP

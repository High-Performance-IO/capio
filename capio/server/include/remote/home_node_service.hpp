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
 * @brief Knows which server holds each CAPIO file: its home node.
 *
 * Each server keeps a table of the files it has heard of and their home nodes. The table is kept
 * up to date over the communication backend, much like ARP keeps a table of addresses:
 *
 * - When a server creates a file, it becomes the file's home and announces it to every other
 *   server (claimHome()). A file has one home: a server that knows of one does not claim it. If two
 *   servers create a file before hearing from each other, the one whose name sorts first keeps it
 *   (settleConflict()). A directory is different: every server that creates it keeps its own.
 * - When it removes a file it is home of, it tells every other server to forget it (remove()).
 *   A migration, or a rename, is a removal followed by a creation.
 * - A server that does not know a file asks every other server (lookup()). The home answers
 *   that it holds the file; every other server answers that it does not, so a lookup of a file
 *   that no server holds ends as soon as every server has answered, without a timeout.
 * - A server that waits for a file to be created (waitForHome()) is woken by the announcement.
 * - Only the home of a file unlinks or renames it. unlinkFile() and renameFile() do it here if
 *   this server is the home, and otherwise send the request to the home (serveUnlink() and
 *   serveRename() on that side), whose reply answers the client.
 *
 * The home of a file follows its home node policy, `storage.home_node` in CAPIO-CL: with `create`,
 * the default, it is the server of the first producer; with the name of a node (manual), it is that
 * server, whoever produces the file. A server producing a file held elsewhere keeps its own copy
 * and sends the home what it writes (forwardData()) and its closes (forwardClose()). The home
 * applies them to the file, which readers get from it. Its commit on termination is not sent: it is
 * recorded in CAPIO-CL (publishCommit()), which spreads it, and the home commits the file when
 * CAPIO-CL says so (watchCommit()).
 *
 * Thread id -1 stands for no client of this server: the operation was asked by another one.
 *
 * Only running servers are asked. A file whose producer and server ended before its readers
 * started is assumed to have been written to the file system, where the readers find it.
 *
 * Lookups and waits block until the other servers answer, which the remote listener thread
 * handles: never call them from that thread.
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
        /// @brief Answers still missing
        std::size_t awaited;
        /// @brief Home node, once a server has answered that it holds the file
        std::optional<std::string> home;
    };
    /// @brief Lookups in progress, by identifier
    std::unordered_map<long, Query> _queries;
    /// @brief Identifier of the next lookup
    long _next_query_id = 0;

    /// @brief How long a lookup waits for the other servers to answer
    std::chrono::milliseconds _query_timeout;
    /// @brief How often a wait for a file asks the other servers again, in case an announcement
    /// was sent before this server could receive it
    std::chrono::milliseconds _requery_interval;

    /**
     * @brief Send the same request to every other server the backend knows.
     * @param code request code, one of the CAPIO_SERVER_REQUEST_LOCATION_* codes
     * @param fields the request's fields before the path, each followed by a space; may be empty
     * @param path the file the request is about, sent last so that it may hold spaces
     * @return how many servers the request was sent to
     */
    static std::size_t _broadcast(int code, const std::string &fields,
                                  const std::filesystem::path &path);

    /**
     * @brief Send a request to one server.
     * @param code request code, one of the CAPIO_SERVER_REQUEST_LOCATION_* codes
     * @param fields the request's fields before the path, each followed by a space; may be empty
     * @param path the file the request is about, sent last so that it may hold spaces
     * @param target the server to send it to, as the backend names it
     */
    static void _send(int code, const std::string &fields, const std::filesystem::path &path,
                      const std::string &target);

    /// @brief The node the manual policy gives @p path to, if any
    static std::optional<std::string> _designatedHome(const std::filesystem::path &path);

    /// @brief Whether the backend knows @p node, waiting up to the query timeout for it to connect
    bool _waitForServer(const std::string &node) const;

    /// @brief The server that has to unlink or rename @p path, if it is not this one. May ask
    /// every other server
    std::optional<std::string> _remoteHome(const std::filesystem::path &path);

    /// @brief Unlink a file this server holds, unless it is still open. Returns the reply to the
    /// client: 0, or -1 if this server does not have the file
    long _unlinkHere(const std::filesystem::path &path);

    /// @brief Rename a file this server holds. Returns the reply to the client: 0, or 1 if this
    /// server does not have the file
    long _renameHere(int tid, const std::filesystem::path &oldpath,
                     const std::filesystem::path &newpath);

    /// @brief A file this server holds leaves CAPIO_DIR: its name goes, the file stays for the
    /// descriptors open on it. Returns as _renameHere()
    long _leaveHere(int tid, const std::filesystem::path &oldpath);

    /// @brief Remove the file a rename replaces, wherever it is. Its name is free afterwards, and
    /// the servers that kept data of it drop it
    void _dropReplaced(const std::filesystem::path &path);

  public:
    /**
     * @brief Create a service that knows no file yet. The server passes the values of
     * RuntimeConfiguration, set with --location-query-timeout and --location-requery-interval.
     * @param query_timeout how long lookup() waits for the other servers to answer
     * @param requery_interval how often waitForHome() asks the other servers again
     */
    HomeNodeService(std::chrono::milliseconds query_timeout,
                    std::chrono::milliseconds requery_interval);

    HomeNodeService(const HomeNodeService &)            = delete;
    HomeNodeService &operator=(const HomeNodeService &) = delete;

    /**
     * @brief Home node of a file, if this server knows it. Asks no other server.
     * @param path the file
     * @return the home node, or nothing if this server does not know @p path
     */
    [[nodiscard]] std::optional<std::string> getHome(const std::filesystem::path &path) const;

    /**
     * @brief Home node of a file, asking every other server if this one does not know it, and
     * recording the answer. Blocks until all of them have answered, one of them holds the file,
     * or the query timeout passes.
     * @param path the file
     * @return the home node, or nothing if no server that answered in time holds @p path
     */
    std::optional<std::string> lookup(const std::filesystem::path &path);

    /**
     * @brief Wait until some server holds a file, however long that takes. Asks the other servers
     * with lookup(), then again every requery interval, and wakes early when the file's creation
     * is announced.
     * @param path the file
     * @return the home node
     */
    std::string waitForHome(const std::filesystem::path &path);

    /**
     * @brief Make this server the home of a file, and announce it to every other server.
     * @param path the file, just created on this server
     */
    void setHome(const std::filesystem::path &path);

    /**
     * @brief Give a file just produced on this server its home, if it has none. With the create
     * policy it is this server, which announces it, as setHome() does. With the manual policy it is
     * the designated node: if that is another server, it is recorded as the home, and the caller
     * sends it the file with forwardData(). A designated node that does not connect within the
     * query timeout is ignored, with a warning.
     * @param path the file, just produced on this server
     * @return true if this server is the home of @p path
     */
    [[nodiscard]] bool claimHome(const std::filesystem::path &path);

    /**
     * @brief Settle which server keeps a file that this server and another one both created: the
     * node the manual policy designates, if it is one of the two, and otherwise the one whose name
     * sorts first. Either this server records the other as the home, or it announces the file
     * again, for the other server and those that heard from it last.
     * @param path a file, not a directory
     * @param other the server that announced it
     * @return true if this server gave the file up
     */
    [[nodiscard]] bool settleConflict(const std::filesystem::path &path, const std::string &other);

    /**
     * @brief Forget a file. If this server was its home, tell every other server to forget it.
     * @param path the file, just removed
     * @return 1 if this server knew @p path, 2 otherwise, as rmdir replies to its clients
     */
    int remove(const std::filesystem::path &path);

    /**
     * @brief Update the table after a rename done on this server: remove() the old path, then
     * setHome() the new one unless this server already knows a home for it.
     * @param oldpath the file's path before the rename
     * @param newpath the file's path after it
     */
    void rename(const std::filesystem::path &oldpath, const std::filesystem::path &newpath);

    /**
     * @brief Record that a server holds a file, without telling anyone: what another server's
     * announcement does. A home this server has for itself is kept: another server announcing the
     * same path, such as a directory both write into, does not take it away.
     * @param path the file
     * @param home the server that holds it
     */
    void setHome(const std::filesystem::path &path, const std::string &home);

    /**
     * @brief Forget that a server holds a file, without telling anyone: what another server's
     * removal does. A path whose recorded home is another server is kept: it moved there after
     * @p home removed it.
     * @param path the file
     * @param home the server that removed it
     * @return true if the path was recorded as held by @p home
     */
    bool dropHome(const std::filesystem::path &path, const std::string &home);

    /**
     * @brief Unlink a file for a client: on this server if it is the home, replying at once, and
     * otherwise on the home, whose reply answers the client. Never call it from the remote
     * listener thread.
     * @param tid the client
     * @param path the file
     */
    void unlinkFile(int tid, const std::filesystem::path &path);

    /**
     * @brief Rename a file for a client, as unlinkFile() unlinks it.
     * @param tid the client
     * @param oldpath the file
     * @param newpath its new path, or empty if it leaves CAPIO_DIR
     */
    void renameFile(int tid, const std::filesystem::path &oldpath,
                    const std::filesystem::path &newpath);

    /**
     * @brief Another server asks this one, as the home, to unlink a file.
     * @param tid the client of @p source to answer, or -1 if @p source renamed another file onto
     * this name and expects no reply
     * @param path the file
     * @param source the server that asked
     */
    void serveUnlink(int tid, const std::filesystem::path &path, const std::string &source);

    /**
     * @brief Another server asks this one, as the home, to rename a file.
     * @param tid the client of @p source to answer
     * @param oldpath the file
     * @param newpath its new path, or empty if it leaves CAPIO_DIR
     * @param source the server that asked
     */
    void serveRename(int tid, const std::filesystem::path &oldpath,
                     const std::filesystem::path &newpath, const std::string &source);

    /**
     * @brief The home answered a rename this server asked for: let the descriptors open here
     * follow the file, and answer the client.
     * @param tid the client
     * @param result the home's reply, 0 if it renamed the file
     * @param oldpath the file's path before the rename
     * @param newpath the file's path after it, empty if it left CAPIO_DIR
     */
    static void completeRename(int tid, long result, const std::filesystem::path &oldpath,
                               const std::filesystem::path &newpath);

    /**
     * @brief Another server announced that it holds a file: setHome() it, or, if this server created
     * the same file, settleConflict().
     * @param path the file
     * @param source the server that announced it
     */
    void onAnnounce(const std::filesystem::path &path, const std::string &source);

    /**
     * @brief Another server removed a file it was home of: dropHome() it, and drop what this server
     * kept of it, unless it is still open here.
     * @param path the file
     * @param source the server that removed it
     */
    void onForget(const std::filesystem::path &path, const std::string &source);

    /**
     * @brief Whether another server is known to hold a file.
     * @param path the file
     */
    [[nodiscard]] bool isHeldElsewhere(const std::filesystem::path &path) const;

    /**
     * @brief Send the home of a file data written to it here. Does nothing if this server is the
     * home, or the home is unknown.
     * @param path the file
     * @param c_file the file, whose buffer holds the data
     * @param offset start of the data
     * @param end end of the data, excluded. With @p end equal to @p offset, the home only creates
     * the file
     */
    void forwardData(const std::filesystem::path &path, const CapioFile &c_file, off64_t offset,
                     off64_t end);

    /**
     * @brief Tell the home of a file that a producer here closed it, if the home is another server.
     * @param path the file
     */
    void forwardClose(const std::filesystem::path &path);

    /**
     * @brief Record in CAPIO-CL that a producer here committed a file, if the home is another
     * server: the home sees it there (watchCommit()). A file held here is committed by its flag.
     * @param path the file
     */
    void publishCommit(const std::filesystem::path &path) const;

    /**
     * @brief Another server sent data it wrote to a file this server holds, or created it. Call it
     * from the remote listener thread, which receives the data.
     * @param path the file
     * @param source the server that sent it
     * @param offset where the data goes
     * @param nbytes size of the data, 0 to only create the file
     */
    void receiveData(const std::filesystem::path &path, const std::string &source, off64_t offset,
                     off64_t nbytes);

    /**
     * @brief A producer on another server closed a file this server holds: count the close, and
     * commit the file if its commit rule is on_close and all closes happened.
     * @param path the file
     */
    static void receiveClose(const std::filesystem::path &path);

    /**
     * @brief Commit a file this server holds when CAPIO-CL says a producer on another server
     * committed it (publishCommit()). CAPIO-CL has no notification, so a waiter asks it.
     * @param path the file
     */
    static void watchCommit(const std::filesystem::path &path);

    /**
     * @brief Answer another server's lookup: whether this server is the home of a file.
     * @param query_id the asking server's identifier of its lookup, sent back with the answer
     * @param path the file
     * @param source the server that asked, which the answer goes to
     */
    void answerQuery(long query_id, const std::filesystem::path &path,
                     const std::string &source) const;

    /**
     * @brief Record another server's answer to one of this server's lookups. An answer to a lookup
     * that already ended, by an earlier home or the timeout, is ignored.
     * @param query_id this server's identifier of the lookup
     * @param holds whether @p source is the file's home
     * @param source the server that answered
     */
    void receiveAnswer(long query_id, bool holds, const std::string &source);
};

#endif // CAPIO_SERVER_REMOTE_HOME_NODE_SERVICE_HPP

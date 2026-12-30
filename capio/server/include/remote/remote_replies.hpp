/**
 * @file remote_replies.hpp
 * @brief Request-ID correlation table (`RemoteReplies`) matching asynchronous peer replies to
 * blocked local clients and failing them on peer loss.
 */
#ifndef CAPIO_SERVER_REMOTE_REMOTE_REPLIES_HPP
#define CAPIO_SERVER_REMOTE_REMOTE_REPLIES_HPP

#include <mutex>
#include <optional>
#include <string>
#include <sys/types.h>
#include <unordered_map>

#include "common/platform.hpp"

/**
 * @brief Keeps track of the clients that are blocked until another server replies.
 *
 * Some calls of a client need another server: for example, a read of a file that is stored there.
 * This server forwards the request, and the client stays blocked until the reply arrives.
 *
 * Each forwarded request gets a unique number. The other server copies the number into its reply,
 * and this class uses it to find the client to answer.
 *
 * If the connection to the other server is lost, no reply will come. The backend then calls
 * serverLost(), which sends CAPIO_REPLY_SERVER_LOST to every client blocked on that server, and
 * their calls fail with EIO.
 *
 * A reply can also arrive too late, after its client has received that error. Its number is no
 * longer registered, so the reply is discarded. Without the number, it could be mistaken for the
 * reply to a newer request of the same client.
 */
class RemoteReplies {
  public:
    /**
     * @brief What a client reads from its response queue when its request is answered.
     *
     * The client reads a fixed number of bytes, which depends on the call that it made. An error
     * must therefore be sent in the same format as the reply that it replaces: a number sent to a
     * client that expects a struct stat would leave it blocked, waiting for the missing bytes.
     */
    enum class ReplyFormat {
        /**
         * @brief One `off64_t` numeric reply. Every forwarded request except `stat` uses this
         * format:
         * - `read` and `getdents`: updated file offset followed by the payload bytes;
         * - `copy_file_range`: number of bytes copied;
         * - `unlink`, `truncate`, and `rename`: operation result code.
         *
         * When the peer server is lost, `CAPIO_REPLY_SERVER_LOST` is sent with no trailing data.
         */
        NUMBER,
        /**
         * @brief One `struct stat` reply for forwarded `stat` requests.
         *
         * When the peer server is lost, `st_size` is set to `CAPIO_REPLY_SERVER_LOST` and all
         * other fields are zero-initialized.
         */
        STAT
    };

  private:
    /// @brief A forwarded request that has not been answered yet
    struct Awaited {
        pid_t tid;          ///< Thread id of the blocked client
        std::string server; ///< Name of the server that must reply
        ReplyFormat format; ///< Format of the reply that the client expects
    };

    /// @brief Protects all the members below
    std::mutex _mutex;
    /// @brief The unanswered requests, indexed by request number
    std::unordered_map<int, Awaited> _awaited;
    /// @brief The last request number that was assigned. Request numbers are always positive.
    int _last = 0;

    /**
     * @brief Unblock a client with the error CAPIO_REPLY_SERVER_LOST.
     * @param awaited The request that will not be answered
     */
    static void _fail(const Awaited &awaited);

  public:
    /// @brief Create the instance used by the server, and assign it to the global remote_replies.
    static void make();

    /**
     * @brief Register a request before it is forwarded to another server.
     *
     * If that server is not connected, the client receives the error immediately, and the caller
     * must not send the request.
     *
     * @param tid Thread id of the client that made the request
     * @param server Name of the server that the request is for
     * @param format Format of the reply that the client expects
     * @return The number to include in the request, or std::nullopt if the server is not connected
     */
    std::optional<int> expect(pid_t tid, const std::string &server, ReplyFormat format);

    /**
     * @brief Find the client that a reply is for, and mark its request as answered.
     * @param id The request number contained in the reply
     * @return Thread id of the client, or std::nullopt if the request is no longer registered: the
     * caller must then discard the reply
     */
    std::optional<pid_t> arrived(int id);

    /**
     * @brief Send an error to every client that is blocked on a server.
     * @param server Name of the server whose connection was lost
     */
    void serverLost(const std::string &server);

    /**
     * @brief Remove the requests of a client that has terminated.
     *
     * The system can assign the same thread id to a new client, which must not receive replies
     * meant for the old one.
     *
     * @param tid Thread id of the client
     */
    void forgetClient(pid_t tid);
};

#endif // CAPIO_SERVER_REMOTE_REMOTE_REPLIES_HPP

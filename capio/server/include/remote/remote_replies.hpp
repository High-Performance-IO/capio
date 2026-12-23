#ifndef CAPIO_SERVER_REMOTE_REMOTE_REPLIES_HPP
#define CAPIO_SERVER_REMOTE_REMOTE_REPLIES_HPP

#include <mutex>
#include <optional>
#include <string>
#include <sys/types.h>
#include <unordered_map>

/**
 * @brief Knows which clients of this server wait for a reply of which other server.
 *
 * A request that a client waits on has a number, which the other server sends back with its reply.
 * When the backend loses a server, every client that waits for it is answered
 * CAPIO_REPLY_SERVER_LOST, instead of waiting for ever. The number tells a reply that arrives after
 * that, when the server is back, from the reply to a later request of the same client.
 */
class RemoteReplies {
  public:
    /// @brief What the client waits for, which is what an error must look like
    enum class Kind {
        VALUE, ///< one number, which is an error if negative
        STAT   ///< a struct stat, with the error in st_size
    };

  private:
    /// @brief A reply that has not arrived
    struct Awaited {
        pid_t tid;          ///< the client that waits
        std::string server; ///< the server that was asked
        Kind kind;          ///< what the client waits for
    };

    /// @brief Protects every member below
    std::mutex _mutex;
    /// @brief The replies that have not arrived, by the number of their request
    std::unordered_map<int, Awaited> _awaited;
    /// @brief Number of the last request; the numbers are positive
    int _last = 0;

    /// @brief Answer CAPIO_REPLY_SERVER_LOST to the client of @p awaited
    static void _fail(const Awaited &awaited);

  public:
    /// @brief Create the object of the server.
    static void make();

    /**
     * @brief Expect a reply: to be called before the request is sent.
     * @param tid Client that waits for it
     * @param server Server that is about to be asked
     * @param kind What the client waits for
     * @return The number to send in the request, or nothing if @p server is not connected: the
     * client has its error already, and there is nothing to send
     */
    std::optional<int> expect(pid_t tid, const std::string &server, Kind kind);

    /**
     * @brief A reply arrived.
     * @param id Number of its request
     * @return The client that waits for it, or nothing if none does any more: the reply is to be
     * dropped
     */
    std::optional<pid_t> arrived(int id);

    /**
     * @brief A server is gone: answer an error to every client that waits for it.
     * @param server Name of the server
     */
    void serverLost(const std::string &server);

    /**
     * @brief A client is gone: a new one with the same id must not get its replies.
     * @param tid The client
     */
    void forgetClient(pid_t tid);
};

#endif // CAPIO_SERVER_REMOTE_REMOTE_REPLIES_HPP

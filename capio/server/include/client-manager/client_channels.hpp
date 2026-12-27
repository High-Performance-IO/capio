#ifndef CAPIO_SERVER_CLIENT_MANAGER_CLIENT_CHANNELS_HPP
#define CAPIO_SERVER_CLIENT_MANAGER_CLIENT_CHANNELS_HPP

#include <cstddef>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <sys/types.h>
#include <unordered_map>

#include "common/queue.hpp"

namespace capiocl::engine {
class Engine;
} // namespace capiocl::engine

class RuntimeConfiguration;

/**
 * @brief Owns the shared request queue and the per-client data and reply queues.
 *
 * Queue construction and destruction stay with this class so that shared-memory ownership and
 * unlink-on-destroy behavior remain unchanged. The response map has its own lock because replies
 * can arrive from threads other than the request thread. Open operations receive the current
 * configuration and engine so re-registration keeps the existing lookup behavior.
 */
class ClientChannels {
    /**
     * @brief The two shared-memory data queues associated with one client
     */
    struct ClientDataBuffers {
        SPSCQueue _clientToServer; ///< requests from the client
        SPSCQueue _serverToClient; ///< data sent to the client

        /**
         * @brief Construct the data queues for a client
         * @param configuration resolved server settings
         * @param clientToServerName shared-memory name of the client-to-server queue
         * @param serverToClientName shared-memory name of the server-to-client queue
         * @param workflow_name workflow prefix of the queues
         */
        ClientDataBuffers(const RuntimeConfiguration &configuration,
                          const std::string &clientToServerName,
                          const std::string &serverToClientName, const std::string &workflow_name);
    };

    CircularBuffer<char> _requests; ///< the shared queue of client requests
    std::unordered_map<int, CircularBuffer<off64_t>> _responses; ///< per-client reply queues
    /// @brief Replies also arrive from threads other than the request thread
    mutable std::shared_mutex _responses_mutex;                ///< protects the responses map
    std::unordered_map<long, ClientDataBuffers> _data_buffers; ///< per-client data queues

  public:
    /**
     * @brief Create the client channels
     * @param engine CAPIO-CL engine that supplies the workflow name
     */
    explicit ClientChannels(const capiocl::engine::Engine &engine);

    /**
     * @brief Open the data queues for @p tid
     * @param tid the client thread
     * @param configuration resolved server settings
     * @param engine CAPIO-CL engine that supplies the workflow name
     * @throws std::bad_alloc If a queue map entry cannot be allocated
     */
    void openDataBuffers(pid_t tid, const RuntimeConfiguration &configuration,
                         const capiocl::engine::Engine &engine);

    /**
     * @brief Open the reply queue for @p tid
     * @param tid the client thread
     * @param engine CAPIO-CL engine that supplies the workflow name
     * @throws std::bad_alloc If a queue map entry cannot be allocated
     */
    void openReplies(pid_t tid, const capiocl::engine::Engine &engine);

    /**
     * @brief Close and erase the data queues for @p tid
     * @param tid the client thread
     */
    void closeDataBuffers(pid_t tid);

    /**
     * @brief Close and erase the reply queue for @p tid
     * @param tid the client thread
     */
    void closeReplies(pid_t tid);

    /**
     * @brief Write a reply to the reply queue of @p tid
     * @param tid the client thread
     * @param reply the reply bytes
     * @param size the number of bytes to write
     * @return false if the client is gone: the reply is dropped
     */
    bool replyToClient(pid_t tid, const void *reply, size_t size);

    /**
     * @brief Reply with @p end_offset and then send @p size bytes of @p data
     * @param tid the client thread
     * @param end_offset the offset sent as the reply
     * @param data the data bytes
     * @param size the number of data bytes
     */
    void replyToClientWithData(pid_t tid, off64_t end_offset, const char *data, off64_t size);

    /**
     * @brief Get the client-to-server data queue of @p tid
     * @param tid the client thread
     * @return the data queue
     * @throws std::out_of_range If the client has no data queues
     */
    [[nodiscard]] SPSCQueue &clientToServerDataBuffers(pid_t tid);

    /**
     * @brief Fetch the next request from the shared request queue
     * @param str allocated character buffer that receives the request text
     * @return the request code, or -1 for an invalid code
     */
    int readNextRequest(char *str);
};

#endif // CAPIO_SERVER_CLIENT_MANAGER_CLIENT_CHANNELS_HPP

/**
 * @file channel.hpp
 * @brief Shared-memory IPC channels between POSIX clients and the CAPIO server.
 */
#ifndef CAPIO_SERVER_CLIENT_MANAGER_CHANNEL_HPP
#define CAPIO_SERVER_CLIENT_MANAGER_CHANNEL_HPP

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
 * POSIX clients connect to the server through POSIX shared-memory queues scoped to the workflow
 * name supplied by the CAPIO-CL engine:
 * - A single shared CircularBuffer (`request_buffer`, `SHM_COMM_CHAN_NAME`) carrying fixed-size
 *   ASCII requests (`CAPIO_REQ_MAX_SIZE` bytes) from all local client threads to the server.
 * - One per-thread response CircularBuffer (`response_buffer_<tid>`, `SHM_COMM_CHAN_NAME_RESP`)
 *   carrying `off64_t` or `struct stat` replies back to thread `<tid>`.
 * - Two per-thread single-producer/single-consumer (SPSC) data queues (`capio_write_tid_<tid>`
 *   and `capio_read_tid_<tid>`, `SHM_SPSC_PREFIX_WRITE` and `SHM_SPSC_PREFIX_READ`) streaming
 *   written file bytes from client to server and read/getdents payloads from server to client.
 *
 * Queue construction and destruction stay with this class so that shared-memory ownership and
 * unlink-on-destroy behavior remain unchanged. The response map has its own lock because replies
 * can arrive from threads other than the request thread (for example, async waiters and remote
 * reply handlers). Open operations receive the current configuration and engine so re-registration
 * keeps the existing lookup behavior.
 */
class ClientChannels {
    /**
     * @brief The two shared-memory SPSC data queues associated with one client thread.
     */
    struct ClientDataBuffers {
        SPSCQueue _clientToServer; ///< SPSC queue (`capio_write_tid_<tid>`) streaming written bytes
                                   ///< from the client
        SPSCQueue _serverToClient; ///< SPSC queue (`capio_read_tid_<tid>`) streaming read/dirent
                                   ///< bytes to the client

        /**
         * @brief Construct the SPSC data queues for a client thread.
         * @param configuration resolved server settings supplying cache line count and size
         * @param clientToServerName shared-memory base name of the client-to-server queue
         * (`capio_write_tid_<tid>`)
         * @param serverToClientName shared-memory base name of the server-to-client queue
         * (`capio_read_tid_<tid>`)
         * @param workflow_name workflow prefix applied to the shared-memory queue names
         */
        ClientDataBuffers(const RuntimeConfiguration &configuration,
                          const std::string &clientToServerName,
                          const std::string &serverToClientName, const std::string &workflow_name);
    };

    /// @brief Shared request queue (`request_buffer`) read by the request thread.
    CircularBuffer<char> _requests;
    /// @brief Per-thread reply queues (`response_buffer_<tid>`).
    std::unordered_map<int, CircularBuffer<off64_t>> _responses;
    /// @brief Shared-exclusive lock protecting `_responses`, since replies may be written from
    /// waiter or remote-listener threads.
    mutable std::shared_mutex _responses_mutex;
    /// @brief Per-thread SPSC data queues keyed by thread ID.
    std::unordered_map<long, ClientDataBuffers> _data_buffers;

  public:
    /**
     * @brief Create the shared client request channel (`request_buffer`).
     * @param engine CAPIO-CL engine that supplies the workflow name prefix
     */
    explicit ClientChannels(const capiocl::engine::Engine &engine);

    /**
     * @brief Open the SPSC data queues (`capio_write_tid_<tid>` and `capio_read_tid_<tid>`) for @p
     * tid.
     *
     * If queues for @p tid are already open (for instance across `exec`), the existing entry is
     * kept untouched.
     *
     * @param tid client thread ID
     * @param configuration resolved server settings supplying SPSC cache geometry
     * @param engine CAPIO-CL engine that supplies the workflow name prefix
     * @throws std::bad_alloc If a queue map entry cannot be allocated
     */
    void openDataBuffers(pid_t tid, const RuntimeConfiguration &configuration,
                         const capiocl::engine::Engine &engine);

    /**
     * @brief Open the reply queue (`response_buffer_<tid>`) for @p tid.
     *
     * If a reply queue for @p tid is already open, the existing entry is kept untouched.
     *
     * @param tid client thread ID
     * @param engine CAPIO-CL engine that supplies the workflow name prefix
     * @throws std::bad_alloc If a queue map entry cannot be allocated
     */
    void openReplies(pid_t tid, const capiocl::engine::Engine &engine);

    /**
     * @brief Close and unlink the SPSC data queues for @p tid, if present.
     * @param tid client thread ID
     */
    void closeDataBuffers(pid_t tid);

    /**
     * @brief Close and unlink the reply queue for @p tid, if present.
     * @param tid client thread ID
     */
    void closeReplies(pid_t tid);

    /**
     * @brief Write a reply payload to the response queue of @p tid.
     *
     * Safe to call concurrently from async waiter threads and the remote listener thread.
     *
     * @param tid client thread ID
     * @param reply pointer to the reply bytes (typically an `off64_t` or `struct stat`)
     * @param size number of bytes to write
     * @return `true` if the reply was enqueued; `false` if @p tid is gone and the reply was dropped
     */
    bool replyToClient(pid_t tid, const void *reply, size_t size);

    /**
     * @brief Reply with @p end_offset and then stream @p size bytes of @p data on the SPSC read
     * queue.
     *
     * Used to answer `read` and `getdents`/`getdents64` requests. If @p tid is already gone, both
     * the reply and the data payload are dropped.
     *
     * @param tid client thread ID
     * @param end_offset offset sent on the response queue before streaming data
     * @param data pointer to the payload bytes to stream (ignored when @p size is `<= 0`)
     * @param size number of payload bytes to write to `capio_read_tid_<tid>`
     */
    void replyToClientWithData(pid_t tid, off64_t end_offset, const char *data, off64_t size);

    /**
     * @brief Get the client-to-server SPSC data queue (`capio_write_tid_<tid>`) of @p tid.
     * @param tid client thread ID
     * @return reference to the client-to-server SPSCQueue
     * @throws std::out_of_range If @p tid has no open data queues
     */
    [[nodiscard]] SPSCQueue &clientToServerDataBuffers(pid_t tid);

    /**
     * @brief Block until the next client request arrives on `request_buffer`, then parse its code.
     *
     * Strips the leading numeric request code and following space separator, copying the remaining
     * NUL-terminated request argument text into @p str.
     *
     * @param str caller-allocated buffer of at least `CAPIO_REQ_MAX_SIZE` bytes receiving the
     * request text
     * @return parsed `CAPIO_REQUEST_*` code, or `-1` if the leading code could not be parsed
     */
    int readNextRequest(char *str);
};

#endif // CAPIO_SERVER_CLIENT_MANAGER_CHANNEL_HPP

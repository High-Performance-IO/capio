#ifndef CLIENT_MANAGER_HPP
#define CLIENT_MANAGER_HPP

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <optional>
#include <shared_mutex>
#include <string>
#include <sys/stat.h>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "calf/StlLogger.h"

#include "common/queue.hpp"

/// @brief What a client is
struct ClientInfo {
    pid_t tid;            ///< the thread
    pid_t pid;            ///< its process
    std::string app_name; ///< the name of its app
    char variant = 0;     ///< CAPIO_VARIANT_MEMORY or CAPIO_VARIANT_FS, 0 if not known
};

/// @brief A client that is connected
struct ConnectedClient : ClientInfo {
    std::vector<std::string> produced; ///< the files that it produces
};

/// @brief A client that connected, and may have left
struct PastClient : ClientInfo {
    std::chrono::system_clock::time_point connected;                   ///< its handshake
    std::optional<std::chrono::system_clock::time_point> disconnected; ///< when it left
};

/**
 * @brief Class to handle libcapio_posix clients applications
 */
class ClientManager {

    /**
     * Request and Response buffer variables
     */
    CircularBuffer<char> requests;
    std::atomic_bool _stopped{false}; ///< Set by stop() to unblock readNextRequest() at teardown.
    std::unordered_map<int, CircularBuffer<off64_t>> responses;
    /// @brief Replies (shared) also come from threads other than the request thread, which adds
    /// and removes clients (unique): a client is removed only once its replies are written.
    mutable std::shared_mutex responses_mutex;

    /// @brief default app name
    const std::string default_app_name = CAPIO_DEFAULT_APP_NAME;

    /**
     * Data buffers variables
     */
    struct ClientDataBuffers {
        SPSCQueue ClientToServer;
        SPSCQueue ServerToClient;

        /// @brief Constructor for struct so that try_emplace can be called with no explicit call to
        /// new()
        ClientDataBuffers(const std::string &clientToServerName,
                          const std::string &serverToClientName, const std::string &workflow_name);
    };

    std::unordered_map<long, ClientDataBuffers> data_buffers;
    std::unordered_map<int, const std::string> app_names;

    std::unordered_map<pid_t, ClientInfo> _clients; ///< tid -> the client

    /// @brief The clients that connected, oldest first. Only the control service reads it: without
    /// it, it stays empty
    std::deque<PastClient> _history;
    const bool _keep_history; ///< whether the control service is on
    /// @brief The most clients that _history remembers: it forgets the oldest
    static constexpr size_t _HISTORY_SIZE = 4096;

    /// @brief Protects _clients, _history and files_created_by_producer from the threads of the
    /// control service, which read them (shared) while the request thread changes them (unique).
    /// The request thread reads them without it
    mutable std::shared_mutex _clients_mutex;

    /// @brief Write in the history that client @p tid left; _clients_mutex is held
    void _closeHistory(pid_t tid);

    /**
     * Variables to handle the init process after a SYS_clone occurs
     */
    std::mutex mutex_thread_allowed_to_continue;
    std::vector<int> thread_allowed_to_continue;
    std::condition_variable cv_thread_allowed_to_continue;

    /**
     * Files that are produced by a given pid. Used for Commit On Termination fallback rule
     */
    mutable std::unordered_map<pid_t, std::unordered_set<std::string>> files_created_by_producer;

    /**
     * Files that are produced by a given app_name. Used to non block execution of multithreaded
     * applications with same app name when doing IO operations on files, and for
     * Commit On Termination fallback rule
     */
    mutable std::unordered_map<std::string, std::unordered_set<std::string>>
        files_created_by_app_name;

    /// @brief Write the @p size bytes of @p reply to the reply queue of @p tid
    /// @return false if the client is gone: the reply is dropped
    bool _reply(pid_t tid, const void *reply, size_t size);

  public:
    /// @brief Create the server client manager.
    static void make();

    ClientManager();

    ~ClientManager();

    /**
     * Add a new response buffer for thread @p tid
     * @param tid
     * @param app_name
     * @param wait: wait flag is used whenever the handshake is called after a SYS_clone occurred.
     * if wait == true, then the server will spawn a thread waiting for the child tid to have its
     * data structures initialized
     * @param pid the process of @p tid, -1 if not known: @p tid itself
     * @param variant CAPIO_VARIANT_MEMORY or CAPIO_VARIANT_FS, 0 if not known
     */
    void registerClient(pid_t tid, const std::string &app_name = CAPIO_DEFAULT_APP_NAME,
                        bool wait = false, pid_t pid = -1, char variant = 0);

    /**
     * Unlok a child tid after the data structures have been allocated
     * @param tid
     */
    void unlockClonedChild(pid_t tid);

    /**
     * Delete the response buffer associated with thread @p tid
     * @param tid
     */
    void removeClient(pid_t tid);

    /**
     * Send an offset as a reply to a request to a connected client
     * @param tid
     * @param offset
     * @return false if the client is gone: the reply is dropped
     */
    bool replyToClient(pid_t tid, off64_t offset) { return _reply(tid, &offset, sizeof(offset)); }

    /// @brief Answer a stat of client @p tid. Only st_size, st_mode, st_uid, st_gid and the times
    /// are set: a st_size of -1 (no such file) or CAPIO_REPLY_EXCLUDED means the others are not.
    /// @return false if the client is gone
    bool replyToClient(pid_t tid, const struct stat &statbuf) {
        return _reply(tid, &statbuf, sizeof(statbuf));
    }

    /**
     * @brief Reply @p end_offset to @p tid, then send it the @p size bytes of @p data, as a read
     * or a getdents is answered. Dropped if the client is gone.
     */
    void replyToClientWithData(pid_t tid, off64_t end_offset, const char *data, off64_t size);

    /**
     * @brief Add a file that is not yet ready to be consumed by a process to a list of files
     * waiting to be ready
     *
     * @param tid
     * @param path
     */
    void registerProducedFile(pid_t tid, std::string path);

    /**
     * Remove a file from an app name
     * @param tid
     * @param path
     */
    void removeProducedFile(pid_t tid, const std::filesystem::path &path);

    [[nodiscard]] bool isProducer(pid_t tid, const std::filesystem::path &path) const;

    /// @brief Whether any client registered as producer of @p path
    [[nodiscard]] bool hasProducer(const std::filesystem::path &path) const;

    /// @brief After a rename: the produced files at or inside @p from are now at or inside @p to
    void renameProducedFiles(const std::string &from, const std::string &to);

    /// @brief Stop tracking producers for @p path and everything inside it
    void forgetProducedFiles(const std::string &path);

    /**
     * @brief Get the files that a given pid is waiting to be produced
     *
     * @param tid
     * @return auto
     */
    [[nodiscard]] const std::unordered_set<std::string> &getProducedFiles(pid_t tid) const;

    /**
     * @brief Get the app name given a process pid
     *
     * @param tid
     * @return std::string
     */
    [[nodiscard]] const std::string &getAppName(pid_t tid) const;

    /// @brief The process of thread @p tid, @p tid itself if it is not a client
    [[nodiscard]] pid_t getPid(pid_t tid) const;

    /**
     * Get the data queues associated with a give process id
     * @param tid
     * @return
     */
    [[nodiscard]] SPSCQueue &getClientToServerDataBuffers(pid_t tid);

    /// @return the number of connected clients. Any thread can call it
    [[nodiscard]] size_t getConnectedPosixClients() const;

    /// @return a copy of the connected clients, by thread. Any thread can call it
    [[nodiscard]] std::vector<ConnectedClient> clients() const;

    /// @return a copy of the clients that connected, oldest first, up to a limit; empty if the
    /// control service is off. Any thread can call it
    [[nodiscard]] std::vector<PastClient> history() const;

    /**
     * Unblock any thread waiting in readNextRequest() so the server can close request semaphores
     * cleanly during teardown.
     */
    void stop();

    /**
     * Whether stop() has been called on this manager.
     *
     * @return True once teardown has stopped request reading.
     */
    [[nodiscard]] bool isStopped() const noexcept {
        return _stopped.load(std::memory_order_acquire);
    }

    /**
     * Fetch next request from a connected posix client
     * @param str Allocated char buffer where the content of the request will be available
     * @return request code
     */
    int readNextRequest(char *str);
};

#endif // CLIENT_MANAGER_HPP
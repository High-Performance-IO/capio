#ifndef CLIENT_MANAGER_HPP
#define CLIENT_MANAGER_HPP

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

/// @brief A client, as clients() describes it
struct ClientInfo {
    pid_t tid;                         ///< the thread
    pid_t pid;                         ///< its process
    std::string app_name;              ///< the name of its app
    char variant;                      ///< CAPIO_VARIANT_MEMORY or CAPIO_VARIANT_FS, 0 if not known
    std::string kind;                  ///< what it is (CAPIO_CLIENT_KIND_*), empty if not sent
    std::vector<std::string> produced; ///< the files it produces
};

/// @brief A client that connected, as history() describes it
struct ClientHistoryEntry {
    pid_t tid;                                       ///< the thread
    pid_t pid;                                       ///< its process
    std::string app_name;                            ///< the name of its app
    char variant;                                    ///< its variant, 0 if not known
    std::string kind;                                ///< what it is, empty if not sent
    std::chrono::system_clock::time_point connected; ///< when it made its handshake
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

    std::unordered_map<pid_t, pid_t> pids; ///< tid -> the process of the thread

    /// @brief What a client is, as its handshake says
    struct ClientKind {
        char variant = 0; ///< CAPIO_VARIANT_MEMORY or CAPIO_VARIANT_FS, 0 if not known
        std::string kind; ///< CAPIO_CLIENT_KIND_* or another name, empty if not sent
    };
    std::unordered_map<pid_t, ClientKind> kinds; ///< tid -> what the client is

    /// @brief Whether the history of the clients is kept: only for the control service, so that a
    /// server without it keeps nothing
    const bool _keep_history;
    /// @brief The most clients the history remembers: the oldest are forgotten first
    static constexpr size_t _HISTORY_SIZE = 4096;
    /// @brief The clients that connected, oldest first, under _registry_mutex
    std::deque<ClientHistoryEntry> _history;

    /// @brief Held to change the clients and the files they produce (unique), and by clients()
    /// (shared), which the control service calls from its own thread. The getters of the request
    /// thread, which is the one that changes them, do not take it.
    mutable std::shared_mutex _registry_mutex;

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
     * @param variant the variant of the client (CAPIO_VARIANT_MEMORY or CAPIO_VARIANT_FS), 0 if
     * not known
     * @param kind what the client is (CAPIO_CLIENT_KIND_*), empty if it did not say
     */
    void registerClient(pid_t tid, const std::string &app_name = CAPIO_DEFAULT_APP_NAME,
                        bool wait = false, pid_t pid = -1, char variant = 0,
                        const std::string &kind = {});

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

    /// @brief A copy of the history of the clients, oldest first: empty unless the control
    /// service is on (capio.control.enabled)
    /// @return the clients that connected, and when they left
    [[nodiscard]] std::vector<ClientHistoryEntry> history() const;

    /// @brief A copy of the clients and the files they produce, for the control service
    /// @return the clients, by thread
    [[nodiscard]] std::vector<ClientInfo> clients() const;

    /**
     * Get the number of connected posix clients
     * @return
     */
    size_t getConnectedPosixClients() const;

    /**
     * Fetch next request from a connected posix client
     * @param str Allocated char buffer where the content of the request will be available
     * @return request code
     */
    int readNextRequest(char *str);
};

#endif // CLIENT_MANAGER_HPP
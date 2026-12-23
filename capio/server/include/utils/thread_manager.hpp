#ifndef CAPIO_SERVER_UTILS_THREAD_MANAGER_HPP
#define CAPIO_SERVER_UTILS_THREAD_MANAGER_HPP

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <pthread.h>
#include <string>
#include <sys/types.h>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "common/constants.hpp"

/**
 * @brief Masks the termination signals (SIGTERM, SIGINT, SIGQUIT, SIGPIPE) in the calling thread
 * for as long as the object lives, so that the threads started in its scope never receive them.
 *
 * Why: the kernel delivers a signal sent to the process to any one thread that does not mask it.
 * The handler of these signals (sig_term_handler) frees the managers of the server: run on a thread
 * in the middle of a request it would free what that request is using, and run on a thread that
 * holds a lock (malloc's, CAPIO-CL's, a CapioFile's) it would wait for that lock forever. Masked in
 * every other thread, the signals can only reach the main thread, which just joins the others.
 *
 * How the mask reaches the new threads: the object itself is never passed to them. The signal mask
 * is an attribute of each thread, and a new thread starts with a copy of the mask of the thread
 * that creates it (pthread_create, under std::thread, is specified so by POSIX). So:
 *   - the constructor masks the signals in the calling thread, and keeps its previous mask;
 *   - each std::thread started while the object lives is born with the signals masked, before it
 *     runs any of its code, and keeps them masked for its whole life;
 *   - the destructor gives the calling thread its previous mask back. It changes only the mask of
 *     the calling thread: the threads already started keep their own copy.
 *
 * Usage:
 * @code
 * {
 *     const TerminationSignalMasker masker;
 *     std::thread worker(body); // worker never receives SIGTERM, SIGINT, SIGQUIT or SIGPIPE
 * }                             // the calling thread receives them again
 * @endcode
 */
class TerminationSignalMasker {
    /// Mask of the calling thread before the constructor, given back by the destructor
    sigset_t _previous{};

  public:
    TerminationSignalMasker() {
        sigset_t signals;
        sigemptyset(&signals);
        for (const int signal : {SIGTERM, SIGINT, SIGQUIT, SIGPIPE}) {
            sigaddset(&signals, signal);
        }
        // adds the signals to the mask of the calling thread only (not of the whole process)
        pthread_sigmask(SIG_BLOCK, &signals, &_previous);
    }

    /// Also runs if std::thread throws in the scope: the caller never stays masked by mistake
    ~TerminationSignalMasker() { pthread_sigmask(SIG_SETMASK, &_previous, nullptr); }

    TerminationSignalMasker(const TerminationSignalMasker &)            = delete;
    TerminationSignalMasker &operator=(const TerminationSignalMasker &) = delete;
};

/**
 * @brief What the server knows of a thread it starts: its name, for the log and the monitor, and,
 * for a waiter that answers a client, how to answer that client without waiting.
 *
 * A string converts to a label with a name only. A waiter that can be released gets a label with
 * releasedBy(): RELEASE of the control service then calls @ref release, and whatever the waiter
 * answers afterwards is dropped (see ThreadManager::claimReply()).
 */
struct ThreadLabel {
    std::string name;              ///< only for the log and the monitor: see thread_name()
    pid_t client = -1;             ///< the client the thread answers, -1 if none
    std::function<void()> release; ///< answers @ref client now; empty: it cannot be released

    /// @param thread_name the name of the thread
    ThreadLabel(std::string thread_name) : name(std::move(thread_name)) {} // NOLINT

    /// @param thread_name the name of the thread
    ThreadLabel(const char *thread_name) : name(thread_name) {} // NOLINT

    /**
     * @brief The label of a waiter of @p tid that the control service can release.
     * @param tid the client that the waiter answers
     * @param answer what the server answers @p tid when it does not wait: it must reply once, in
     * the form that the client expects for its request
     * @return this label
     */
    ThreadLabel &&releasedBy(const pid_t tid, std::function<void()> answer) && {
        client  = tid;
        release = std::move(answer);
        return std::move(*this);
    }
};

/**
 * @brief Owns the threads the server starts besides its two main ones (the request loop and the
 * remote listener): every one of them starts here.
 *
 * A thread is of one of two kinds:
 *   - a waiter waits for something (a file, its data, its commit, the home of a file) before it
 *     answers a client. What it waits for may never come (a file nobody produces), so the shutdown
 *     does not wait for it;
 *   - a task is work that must be done before the server exits (counting the closes of a file:
 *     lost, it would leave the file uncommitted for the servers that start later), so the shutdown
 *     waits for it, for a bounded time.
 *
 * Each thread starts inside a TerminationSignalMasker, so it never runs the handler of the
 * termination signals. Each has a name, only for the log: stop() prints the names of the threads
 * still running, to tell which wait is stuck.
 *
 * One thread per wait, not a pool: a waiter can wait forever, so a bounded pool would make the
 * other waits queue behind it, and hang clients that have nothing to do with it.
 */
class ThreadManager {
  public:
    enum class Kind { WAITER, TASK };

    /// @brief A thread running, as stop() logs it and the control service lists it
    struct Running {
        Kind kind;
        std::string name; ///< only for the log and the monitor: see thread_name()
        std::chrono::steady_clock::time_point since;
        std::uint64_t id = 0;          ///< its number, which RELEASE names
        pid_t client     = -1;         ///< the client it answers, -1 if none
        bool releasable  = false;      ///< whether release() can answer its client
        bool released    = false;      ///< whether release() answered its client
        bool answered    = false;      ///< whether it answered a client already
        std::function<void()> release; ///< how release() answers its client
    };

    /// @brief The result of release()
    enum class Release { RELEASED, NOT_FOUND, NOT_RELEASABLE, ALREADY_ANSWERED };

    /**
     * @brief The pause between two checks of a condition that nothing notifies, such as a file on
     * the file system or a CAPIO-CL commit. It starts short, so that a short wait ends soon after
     * its condition holds, and doubles up to a maximum, so that a long wait costs little. A waiter
     * gets one from pollBackoff().
     */
    class PollBackoff {
        std::chrono::milliseconds _delay{1};
        const std::chrono::milliseconds _max;

      public:
        explicit PollBackoff(const std::chrono::milliseconds max) : _max(max) {}

        /// @brief How long the next call to wait() sleeps
        [[nodiscard]] std::chrono::milliseconds delay() const { return std::min(_delay, _max); }

        void wait() {
            std::this_thread::sleep_for(delay());
            _delay = std::min(delay() * 2, _max);
        }
    };

    ThreadManager()                                 = default;
    ThreadManager(const ThreadManager &)            = delete;
    ThreadManager &operator=(const ThreadManager &) = delete;

    /**
     * @brief Run @p body(@p args...) on a thread that waits for something before it answers a
     * client.
     * @param name the name of the thread, only for the log of stop(): see thread_name()
     * @param body what the thread runs
     * @param args the arguments of @p body
     * @return false if the manager is stopped, and the thread is not started
     */
    template <typename Body, typename... Args>
    bool startWaiter(ThreadLabel name, Body &&body, Args &&...args) {
        return start(Kind::WAITER, std::move(name), std::forward<Body>(body),
                     std::forward<Args>(args)...);
    }

    /**
     * @brief Run @p body(@p args...) on a thread doing work that must be done before the server
     * exits: stop() waits for it.
     * @param name the name of the thread, only for the log of stop()
     * @param body what the thread runs
     * @param args the arguments of @p body
     * @return false if the manager is stopped, and the thread is not started
     */
    template <typename Body, typename... Args>
    bool startTask(ThreadLabel name, Body &&body, Args &&...args) {
        return start(Kind::TASK, std::move(name), std::forward<Body>(body),
                     std::forward<Args>(args)...);
    }

    /// @brief The pauses of one wait, up to the maximum set with setMaxPollInterval()
    [[nodiscard]] PollBackoff pollBackoff() const { return PollBackoff(_max_poll_interval.load()); }

    /// @brief Set the longest pause of the PollBackoffs made from now on
    void setMaxPollInterval(const std::chrono::milliseconds max) { _max_poll_interval = max; }

    /**
     * @brief For the shutdown: start no more threads, wait at most @p timeout for the tasks
     * running, then log every thread still running. The waiters are not waited for. Called from a
     * thread of the manager (a fault in it), that thread is not waited for.
     * @return whether every task finished
     */
    bool stop(std::chrono::milliseconds timeout);

    /// @brief Whether stop() was called: a thread that loops ends then
    [[nodiscard]] bool stopped() const;

    /// @brief The threads running now, oldest first
    [[nodiscard]] std::vector<Running> running() const;

    /**
     * @brief Answer the client of the waiter @p id now, with the answer of its label, and drop what
     * the waiter answers later. For debugging: the waiter still runs, and what it does besides its
     * answer (the offset of a read, for instance) still happens when it wakes.
     * @param id the number of the waiter, from running()
     * @return whether it was released, or why not
     */
    Release release(std::uint64_t id);

    /**
     * @brief Called before a reply to a client: whether the calling thread may send it. A thread
     * that the manager did not start always may. A waiter that was released may not; otherwise it
     * is marked as having answered, so that it can no longer be released.
     * @return false if the reply must be dropped
     */
    [[nodiscard]] bool claimReply();

  private:
    mutable std::mutex _mutex;
    std::condition_variable _task_ended;
    std::map<std::uint64_t, Running> _running;
    std::uint64_t _next_id = 1;
    int _tasks             = 0;
    bool _stopped          = false;
    std::atomic<std::chrono::milliseconds> _max_poll_interval{
        std::chrono::milliseconds(CAPIO_POLL_MAX_INTERVAL_DEFAULT_MS)};

    /// @brief Whether the calling thread is a task of a manager: stop() does not wait for itself
    static inline thread_local bool _in_task = false;

    /// @brief The id of the calling thread in its manager, 0 if a manager did not start it
    static inline thread_local std::uint64_t _current = 0;

    /// @brief The manager that started the calling thread, if any
    static inline thread_local ThreadManager *_current_manager = nullptr;

    /// @brief Register a thread about to start. @return its id, or 0 if the manager is stopped
    std::uint64_t enter(Kind kind, ThreadLabel label);

    /// @brief Forget the thread @p id: it ended, or it could not start
    void leave(std::uint64_t id);

    template <typename Body, typename... Args>
    bool start(const Kind kind, ThreadLabel name, Body &&body, Args &&...args) {
        const std::uint64_t id = enter(kind, std::move(name));
        if (id == 0) {
            return false;
        }
        try {
            const TerminationSignalMasker masker; // the thread below inherits the masked signals
            // As std::thread does, the body and the arguments are copied (or moved) into the
            // thread, and std::ref passes a reference
            std::thread([this, id, kind, body = std::decay_t<Body>(std::forward<Body>(body)),
                         arguments = std::make_tuple(std::forward<Args>(args)...)]() mutable {
                _in_task         = kind == Kind::TASK;
                _current         = id;
                _current_manager = this;
                const Leave leave{*this, id};
                std::apply(std::move(body), std::move(arguments));
            }).detach();
        } catch (...) {
            leave(id);
            throw;
        }
        return true;
    }

    /// @brief Forgets the thread when it ends, also by an exception
    struct Leave {
        ThreadManager &manager;
        std::uint64_t id;
        ~Leave();
    };
};

/**
 * @brief The name of a waiter, which ThreadManager::stop() prints if the thread is still running at
 * shutdown. Only a name: nothing else reads it. All the waiters are named so, to read alike in the
 * log: "<request> of <path> by <client>: <what it waits for>", e.g.
 * "open of /a/b by 1234: its creation". The label also records the client, which the control
 * service lists.
 */
inline ThreadLabel thread_name(const char *request, const std::filesystem::path &path,
                               const pid_t client, const char *waits_for) {
    ThreadLabel label(std::string(request) + " of " + path.string() + " by " +
                      std::to_string(client) + ": " + waits_for);
    label.client = client;
    return label;
}

/// @brief As thread_name() for a waiter of a request of the server @p server: "<request> of <path>
/// for <server>: <what it waits for>"
inline std::string thread_name(const char *request, const std::filesystem::path &path,
                               const std::string &server, const char *waits_for) {
    return std::string(request) + " of " + path.string() + " for " + server + ": " + waits_for;
}

/// @brief The thread manager of the server. Never destroyed: the threads it owns are detached, and
/// may still run while the process exits.
ThreadManager &thread_manager();

#endif // CAPIO_SERVER_UTILS_THREAD_MANAGER_HPP

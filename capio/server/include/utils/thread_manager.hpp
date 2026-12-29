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

/// @brief The name of a thread, for the log and the monitors (see thread_name()), and its client
struct ThreadLabel {
    std::string name;
    pid_t client = -1; ///< the client that the thread answers, -1 if none

    ThreadLabel(std::string name, const pid_t client = -1) // NOLINT: a name is a label
        : name(std::move(name)), client(client) {}
    ThreadLabel(const char *name) : name(name) {} // NOLINT: a name is a label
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
 * termination signals. Each has a name: stop() prints the names of the threads still running, to
 * tell which wait is stuck, and the control service lists them.
 *
 * A waiter started with startReleasable() can be released: its client gets an answer now, and what
 * the thread waits for does not matter any more. Every waiter has one synchronized lifecycle:
 * Active, Completed, Released, or Cancelled. A terminal transition wins exactly once, so completion
 * and release cannot both answer. stop() cancels active waiters without terminating their threads.
 * running() and waiterSnapshot() return immutable DTO snapshots.
 *
 * One thread per wait, not a pool: a waiter can wait forever, so a bounded pool would make the
 * other waits queue behind it, and hang clients that have nothing to do with it.
 */
class ThreadManager {
  public:
    /// @brief The kind of work owned by a registry entry
    enum class Kind {
        WAITER, ///< a wait that may answer a client
        TASK    ///< work that stop() waits for
    };

    /// @brief The synchronized lifecycle of a waiter
    enum class WaiterState {
        Active,    ///< the condition has not produced a terminal outcome
        Completed, ///< the normal wait completed and may answer
        Released,  ///< RELEASE answered the client
        Cancelled  ///< teardown cancelled the wait
    };

    /// @brief An immutable snapshot of a registry entry
    struct Running {
        const Kind kind;                                   ///< whether this is a waiter or a task
        const std::string name;                            ///< see thread_name()
        const std::chrono::steady_clock::time_point since; ///< start time
        const std::uint64_t id;                            ///< its number, for release()
        const pid_t client;                                ///< the client answered, -1 if none
        const bool releasable;                             ///< whether RELEASE can answer
        const bool released;                               ///< whether RELEASE answered
        const WaiterState state;                           ///< lifecycle at the snapshot

        /**
         * @brief Copy registry fields into an immutable DTO
         * @param kind whether this is a waiter or a task
         * @param name thread label
         * @param since start time
         * @param id registry identifier
         * @param client client answered by the thread
         * @param releasable whether RELEASE can answer
         * @param released whether RELEASE answered
         * @param state lifecycle at the snapshot
         */
        Running(const Kind kind, std::string name,
                const std::chrono::steady_clock::time_point since, const std::uint64_t id,
                const pid_t client, const bool releasable, const bool released,
                const WaiterState state)
            : kind(kind), name(std::move(name)), since(since), id(id), client(client),
              releasable(releasable), released(released), state(state) {}
    };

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
     * @param label the name of the thread, and its client: see thread_name()
     * @param body what the thread runs
     * @param args the arguments of @p body
     * @return false if the manager is stopped, and the thread is not started
     */
    template <typename Body, typename... Args>
    bool startWaiter(ThreadLabel label, Body &&body, Args &&...args) {
        return start(Kind::WAITER, std::move(label), {}, std::forward<Body>(body),
                     std::forward<Args>(args)...);
    }

    /**
     * @brief Run @p wait, then @p answer, on a thread. release() or stop() can finish the wait
     * before: then @p answer never runs, so that the client gets at most one answer.
     * @param label the name of the thread, and its client: see thread_name()
     * @param released answers the client when the thread is released, as the server does when there
     * is nothing to wait for. It does not wait
     * @param wait waits, and changes nothing that the client sees
     * @param answer answers the client
     * @return false if the manager is stopped, and the thread is not started
     */
    bool startReleasable(ThreadLabel label, std::function<void()> released,
                         std::function<void()> wait, std::function<void()> answer);

    /**
     * @brief Run @p body(@p args...) on a thread doing work that must be done before the server
     * exits: stop() waits for it.
     * @param name the name of the thread, only for the log of stop()
     * @param body what the thread runs
     * @param args the arguments of @p body
     * @return false if the manager is stopped, and the thread is not started
     */
    template <typename Body, typename... Args>
    bool startTask(std::string name, Body &&body, Args &&...args) {
        return start(Kind::TASK, std::move(name), {}, std::forward<Body>(body),
                     std::forward<Args>(args)...);
    }

    /// @brief The pauses of one wait, up to the maximum set with setMaxPollInterval()
    [[nodiscard]] PollBackoff pollBackoff() const { return PollBackoff(_max_poll_interval.load()); }

    /// @brief Set the longest pause of the PollBackoffs made from now on
    void setMaxPollInterval(const std::chrono::milliseconds max) { _max_poll_interval = max; }

    /**
     * @brief For the shutdown: start no more threads, cancel active waiters, wait at most @p
     * timeout for the tasks running, then log every thread still running. The waiters are not
     * waited for. Called from a thread of the manager (a fault in it), that thread is not waited
     * for.
     * @param timeout maximum time to wait for tasks
     * @return whether every task finished
     */
    bool stop(std::chrono::milliseconds timeout);

    /// @brief Whether stop() was called: a thread that loops ends then
    [[nodiscard]] bool stopped() const;

    /// @brief The threads running now, oldest first
    /// @return immutable snapshots of all registry entries
    [[nodiscard]] std::vector<Running> running() const;

    /// @brief An immutable snapshot of the registry, oldest first
    /// @return immutable snapshots of all registry entries
    [[nodiscard]] std::vector<Running> waiterSnapshot() const;

    /**
     * @brief Complete an active waiter without running its answer
     * @param id the number of the waiter
     * @return true if this call won the transition to Completed
     */
    [[nodiscard]] bool completeWaiter(std::uint64_t id);

    /**
     * @brief Cancel an active waiter without terminating its thread
     * @param id the number of the waiter
     * @return true if this call won the transition to Cancelled
     *
     * The owner of the wait must wake it; cancellation changes only the registry state.
     */
    [[nodiscard]] bool cancelWaiter(std::uint64_t id);

    /**
     * @brief Answer the client of a waiter now. The thread still waits, and then ends.
     * @param id the number of the waiter, from running()
     * @throws std::runtime_error If it cannot be released: the message tells why.
     */
    void releaseWaiter(std::uint64_t id);

    /**
     * @brief Compatibility name for releaseWaiter()
     * @param id the number of the waiter, from running()
     * @throws std::runtime_error If it cannot be released: the message tells why.
     */
    void release(std::uint64_t id);

  private:
    mutable std::mutex _mutex;
    std::condition_variable _task_ended;
    /// @brief A thread running, and how to release it
    struct Thread {
        Kind kind;                                   ///< whether this is a waiter or a task
        std::string name;                            ///< see thread_name()
        std::chrono::steady_clock::time_point since; ///< start time
        std::uint64_t id;                            ///< registry identifier
        pid_t client;                                ///< client answered by the thread
        WaiterState state = WaiterState::Active;     ///< synchronized lifecycle
        std::function<void()> on_release;            ///< empty after release or completion
    };
    std::map<std::uint64_t, Thread> _running;
    std::uint64_t _next_id = 1;
    int _tasks             = 0;
    bool _stopped          = false;
    std::atomic<std::chrono::milliseconds> _max_poll_interval{
        std::chrono::milliseconds(CAPIO_POLL_MAX_INTERVAL_DEFAULT_MS)};

    /// @brief Whether the calling thread is a task of a manager: stop() does not wait for itself
    static inline thread_local bool _in_task = false;

    /// @brief The number of the calling thread, 0 if no manager started it
    static inline thread_local std::uint64_t _current = 0;

    /// @brief Register a thread about to start. @return its id, or 0 if the manager is stopped
    std::uint64_t enter(Kind kind, ThreadLabel label, std::function<void()> on_release);

    /**
     * @brief Claim the normal answer of the calling waiter
     * @return true only when this call won Active -> Completed
     *
     * Released and Cancelled waiters do not run the normal answer.
     */
    bool claimAnswer();

    /// @brief Forget the thread @p id: it ended, or it could not start
    void leave(std::uint64_t id);

    template <typename Body, typename... Args>
    bool start(const Kind kind, ThreadLabel label, std::function<void()> on_release, Body &&body,
               Args &&...args) {
        const std::uint64_t id = enter(kind, std::move(label), std::move(on_release));
        if (id == 0) {
            return false;
        }
        try {
            const TerminationSignalMasker masker; // the thread below inherits the masked signals
            // As std::thread does, the body and the arguments are copied (or moved) into the
            // thread, and std::ref passes a reference
            std::thread([this, id, kind, body = std::decay_t<Body>(std::forward<Body>(body)),
                         arguments = std::make_tuple(std::forward<Args>(args)...)]() mutable {
                _in_task = kind == Kind::TASK;
                _current = id;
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
 * @brief The label of a waiter, which ThreadManager::stop() prints if the thread is still running
 * at shutdown, and the control service lists. All the waiters are named so, as a monitor reads the
 * parts of the name: "<request> of <path> by <client>: <what it waits for>", e.g.
 * "open of /a/b by 1234: its creation".
 */
inline ThreadLabel thread_name(const char *request, const std::filesystem::path &path,
                               const pid_t client, const char *waits_for) {
    return {std::string(request) + " of " + path.string() + " by " + std::to_string(client) + ": " +
                waits_for,
            client};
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

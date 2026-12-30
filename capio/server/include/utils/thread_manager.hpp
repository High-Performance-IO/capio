/**
 * @file thread_manager.hpp
 * @brief Server worker/waiter thread registry, waiter lifecycle arbitration, and signal masking.
 */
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
    /// @brief Block `SIGTERM`, `SIGINT`, `SIGQUIT`, and `SIGPIPE` in the calling thread.
    TerminationSignalMasker() {
        sigset_t signals;
        sigemptyset(&signals);
        for (const int signal : {SIGTERM, SIGINT, SIGQUIT, SIGPIPE}) {
            sigaddset(&signals, signal);
        }
        // adds the signals to the mask of the calling thread only (not of the whole process)
        pthread_sigmask(SIG_BLOCK, &signals, &_previous);
    }

    /// @brief Restore the calling thread's previous signal mask (also on exception unwind).
    ~TerminationSignalMasker() { pthread_sigmask(SIG_SETMASK, &_previous, nullptr); }

    TerminationSignalMasker(const TerminationSignalMasker &)            = delete;
    TerminationSignalMasker &operator=(const TerminationSignalMasker &) = delete;
};

/// @brief Label identifying a managed thread for logs and monitors (see thread_name()).
struct ThreadLabel {
    std::string name;  ///< Formatted human-readable description of the thread.
    pid_t client = -1; ///< Client thread answered by this waiter, or `-1` if none.

    /**
     * @brief Construct a label from a string name and optional client thread identifier.
     * @param name Formatted thread description.
     * @param client Client thread identifier answered by the thread, or `-1` if none.
     */
    ThreadLabel(std::string name, const pid_t client = -1) // NOLINT: a name is a label
        : name(std::move(name)), client(client) {}

    /**
     * @brief Construct a label with no associated client from a C-string name.
     * @param name Null-terminated thread description.
     */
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
        std::chrono::milliseconds _delay{1};  ///< Next sleep duration before clamping to `_max`.
        const std::chrono::milliseconds _max; ///< Maximum sleep duration cap.

      public:
        /**
         * @brief Create a poll backoff capped at @p max.
         * @param max Upper bound on the sleep duration between polls.
         */
        explicit PollBackoff(const std::chrono::milliseconds max) : _max(max) {}

        /**
         * @brief Get the duration the next wait() call will sleep.
         * @return Current backoff delay clamped to `_max`.
         */
        [[nodiscard]] std::chrono::milliseconds delay() const { return std::min(_delay, _max); }

        /// @brief Sleep for delay() and double the next interval up to `_max`.
        void wait() {
            std::this_thread::sleep_for(delay());
            _delay = std::min(delay() * 2, _max);
        }
    };

    /// @brief Construct an active ThreadManager with default poll backoff settings.
    ThreadManager()                                 = default;
    ThreadManager(const ThreadManager &)            = delete;
    ThreadManager &operator=(const ThreadManager &) = delete;

    /**
     * @brief Start a non-releasable waiter thread executing @p body with @p args.
     *
     * The waiter is registered as `Kind::WAITER` in `WaiterState::Active` with no release
     * callback, inherits masked termination signals via TerminationSignalMasker, and removes
     * itself from the registry upon return.
     *
     * @tparam Body Callable type executed by the waiter thread.
     * @tparam Args Argument types forwarded into the waiter thread.
     * @param label Thread name and optional client identifier (see thread_name()).
     * @param body Callable executed by the thread.
     * @param args Arguments copied or moved into the thread and passed to @p body.
     * @return True if the thread was started; false if stop() was already called.
     */
    template <typename Body, typename... Args>
    bool startWaiter(ThreadLabel label, Body &&body, Args &&...args) {
        return start(Kind::WAITER, std::move(label), {}, std::forward<Body>(body),
                     std::forward<Args>(args)...);
    }

    /**
     * @brief Start a waiter thread with single-winner completion vs. `RELEASE` arbitration.
     *
     * Runs @p wait on a detached waiter thread; when @p wait returns, calls claimAnswer() to
     * attempt the `Active -> Completed` transition and executes @p answer only if that transition
     * wins. If @p released is non-null, releaseWaiter() can win `Active -> Released` first and
     * invoke @p released outside `_mutex` (preventing @p answer from running later). If stop()
     * wins `Active -> Cancelled`, neither @p answer nor @p released runs.
     *
     * @param label Thread name and client identifier (see thread_name()).
     * @param released Non-blocking callback answering the client on `RELEASE`, or empty for a
     * non-releasable waiter.
     * @param wait Blocking wait routine that produces no client-visible side effects.
     * @param answer Normal completion callback answering the client if the wait wins completion.
     * @return True if the thread was started; false if stop() was already called.
     */
    bool startReleasable(ThreadLabel label, std::function<void()> released,
                         std::function<void()> wait, std::function<void()> answer);

    /**
     * @brief Start a task thread whose completion stop() waits for during shutdown.
     *
     * @tparam Body Callable type executed by the task thread.
     * @tparam Args Argument types forwarded into the task thread.
     * @param name Human-readable task name logged by stop() if still running.
     * @param body Callable executed by the thread.
     * @param args Arguments copied or moved into the thread and passed to @p body.
     * @return True if the thread was started; false if stop() was already called.
     */
    template <typename Body, typename... Args>
    bool startTask(std::string name, Body &&body, Args &&...args) {
        return start(Kind::TASK, std::move(name), {}, std::forward<Body>(body),
                     std::forward<Args>(args)...);
    }

    /**
     * @brief Create a PollBackoff capped at the currently configured maximum interval.
     * @return Exponential poll backoff starting at 1 ms.
     */
    [[nodiscard]] PollBackoff pollBackoff() const { return PollBackoff(_max_poll_interval.load()); }

    /**
     * @brief Set the upper bound for future PollBackoff instances created by pollBackoff().
     * @param max Maximum interval between consecutive polls.
     */
    void setMaxPollInterval(const std::chrono::milliseconds max) { _max_poll_interval = max; }

    /**
     * @brief Stop accepting new threads, cancel active waiters, and wait for tasks to finish.
     *
     * Marks the manager stopped, transitions every `Active` waiter to `Cancelled` (clearing its
     * release callback without terminating its OS thread), waits up to @p timeout for running
     * tasks (excluding the calling thread if stop() was invoked from inside a task), and logs any
     * remaining tasks or waiters. Waiters are not joined.
     *
     * @param timeout Maximum time to wait for running tasks to complete.
     * @return True if every running task finished within @p timeout.
     */
    bool stop(std::chrono::milliseconds timeout);

    /**
     * @brief Check whether stop() has been called.
     * @return True once shutdown has begun; polling loops should exit promptly.
     */
    [[nodiscard]] bool stopped() const;

    /**
     * @brief Return immutable snapshots of all currently registered threads, oldest first.
     * @return Vector of Running DTO snapshots (alias for waiterSnapshot()).
     */
    [[nodiscard]] std::vector<Running> running() const;

    /**
     * @brief Capture an immutable snapshot of all active registry entries, oldest first.
     * @return Vector of Running DTO snapshots with `releasable` and `released` derived from state.
     */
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
    mutable std::mutex _mutex;           ///< Synchronizes `_running`, `_tasks`, and `_stopped`.
    std::condition_variable _task_ended; ///< Notified by leave() whenever a thread exits.
    /// @brief Internal mutable registry entry for a running waiter or task.
    struct Thread {
        Kind kind;                                   ///< Whether this is a waiter or a task.
        std::string name;                            ///< Formatted label (see thread_name()).
        std::chrono::steady_clock::time_point since; ///< Start timestamp.
        std::uint64_t id;                            ///< Unique monotonic registry identifier.
        pid_t client;                                ///< Client answered by the thread, or `-1`.
        WaiterState state = WaiterState::Active;     ///< Synchronized waiter lifecycle state.
        std::function<void()> on_release;            ///< Release callback, cleared on transition.
    };
    std::map<std::uint64_t, Thread> _running; ///< Live registry entries ordered by creation id.
    std::uint64_t _next_id = 1;               ///< Next monotonic identifier assigned by enter().
    int _tasks             = 0;               ///< Count of currently running `Kind::TASK` threads.
    bool _stopped          = false;           ///< Set by stop(); blocks new registrations.
    /// @brief Maximum poll interval handed out by pollBackoff().
    std::atomic<std::chrono::milliseconds> _max_poll_interval{
        std::chrono::milliseconds(CAPIO_POLL_MAX_INTERVAL_DEFAULT_MS)};

    /// @brief Whether the calling thread is a task of a manager: stop() does not wait for itself.
    static inline thread_local bool _in_task = false;

    /// @brief Registry identifier of the calling thread, or `0` if not started by ThreadManager.
    static inline thread_local std::uint64_t _current = 0;

    /**
     * @brief Register a thread about to start under `_mutex`.
     * @param kind Whether the entry is a waiter or a task.
     * @param label Thread label and client identifier.
     * @param on_release Optional release callback for releasable waiters.
     * @return Assigned monotonic identifier, or `0` if the manager is already stopped.
     */
    std::uint64_t enter(Kind kind, ThreadLabel label, std::function<void()> on_release);

    /**
     * @brief Claim the normal completion answer for the calling waiter thread.
     *
     * Atomically transitions `_current` from `Active` to `Completed` and clears `on_release`.
     * Waiters already `Released` or `Cancelled` return false so the client is answered at most
     * once.
     *
     * @return True only if this call won the `Active -> Completed` transition.
     */
    bool claimAnswer();

    /**
     * @brief Remove a finished or failed-to-start thread from the registry and notify stop().
     * @param id Registry identifier returned by enter().
     */
    void leave(std::uint64_t id);

    /**
     * @brief Register and launch a detached worker thread with termination signals masked.
     *
     * @tparam Body Callable type executed by the thread.
     * @tparam Args Argument types forwarded into the thread.
     * @param kind Whether the thread is a waiter or a task.
     * @param label Thread label and optional client identifier.
     * @param on_release Optional release callback for releasable waiters.
     * @param body Callable executed by the thread.
     * @param args Arguments copied or moved into the thread.
     * @return True if the thread was launched; false if the manager is stopped.
     */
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

    /// @brief Scope guard that calls leave() when a managed thread exits normally or via exception.
    struct Leave {
        ThreadManager &manager; ///< Owning ThreadManager instance.
        std::uint64_t id;       ///< Registry identifier to erase on destruction.
        /// @brief Unregister `id` from `manager`.
        ~Leave();
    };
};

/**
 * @brief Build a standardized waiter label for a client request.
 *
 * Formats `<request> of <path> by <client>: <what it waits for>` (for example,
 * `open of /a/b by 1234: its creation`), which ThreadManager::stop() logs on shutdown and
 * `capio-tools` monitors parse from `WAITERS`.
 *
 * @param request Request name (e.g. `"open"`, `"read"`, `"getdents"`).
 * @param path Virtual path of the file being awaited.
 * @param client Client thread identifier waiting for the reply.
 * @param waits_for Short description of the awaited condition.
 * @return ThreadLabel holding the formatted name and @p client.
 */
inline ThreadLabel thread_name(const char *request, const std::filesystem::path &path,
                               const pid_t client, const char *waits_for) {
    return {std::string(request) + " of " + path.string() + " by " + std::to_string(client) + ": " +
                waits_for,
            client};
}

/**
 * @brief Build a standardized waiter label for a peer-server request.
 *
 * Formats `<request> of <path> for <server>: <what it waits for>`.
 *
 * @param request Request name.
 * @param path Virtual path of the file being awaited.
 * @param server Peer server node name that sent the request.
 * @param waits_for Short description of the awaited condition.
 * @return Formatted thread label string.
 */
inline std::string thread_name(const char *request, const std::filesystem::path &path,
                               const std::string &server, const char *waits_for) {
    return std::string(request) + " of " + path.string() + " for " + server + ": " + waits_for;
}

/**
 * @brief Access the process-wide ThreadManager singleton.
 *
 * Allocated once and intentionally never destroyed because detached waiter threads may still be
 * executing when the process exits.
 *
 * @return Mutable reference to the server's ThreadManager.
 */
ThreadManager &thread_manager();

#endif // CAPIO_SERVER_UTILS_THREAD_MANAGER_HPP

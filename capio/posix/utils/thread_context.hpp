#ifndef CAPIO_POSIX_UTILS_THREAD_CONTEXT_HPP
#define CAPIO_POSIX_UTILS_THREAD_CONTEXT_HPP

#include "utils/cache.hpp"
#include "utils/client_requests.hpp"

/**
 * What CAPIO keeps for a thread: its id, its caches and its requests to the server. A thread makes
 * its object when libcapio sets it up (the main one, the children of clone and fork, and the
 * threads started before libcapio), reaches it through thread_context, and reaches the caches and
 * the requests through cache and client_requests, which point into it.
 *
 * NOTE: a vfork child runs on the TLS of its parent, so it uses the object of the parent:
 * syscall_intercept calls no hook for vfork.
 */
class ThreadContext {
    /// The id of the thread, kept because gettid is a system call (about 50 ns), and the handlers
    /// need the id for nearly every request and log line
    long _tid;
    Cache _cache;             ///< the caches of the thread
    ClientRequests _requests; ///< the requests of the thread to the server

  public:
    /**
     * Create the caches and the queues of a thread. It sets no global pointer: the caller keeps the
     * object in thread_context, and points cache and client_requests into it.
     *
     * @param tid the thread
     */
    explicit ThreadContext(const long tid);

    ThreadContext(const ThreadContext &)            = delete;
    ThreadContext &operator=(const ThreadContext &) = delete;

    /**
     * @return the caches of the thread
     */
    Cache &getCache();

    /**
     * @return the requests of the thread to the server
     */
    ClientRequests &getRequests();

    /**
     * @return the id of the calling thread. A thread with no context asks the kernel.
     */
    static long currentTid();

    /**
     * Ask the kernel again for the id of the calling thread: the child of a fork has the context of
     * its parent until it makes its own.
     *
     * @return the id of the calling thread
     */
    static long resetTid();

    /**
     * Create the context of a new thread, or of the child of a fork, and make the handshake with
     * the server, with the default CAPIO app name if no app name is given.
     *
     * @param wait whether to wait for the reply of the server, as after a clone
     */
    static void initialize(const bool wait = false);

    /**
     * Called in the parent after a clone: tell the server about the child.
     *
     * @param child_tid the result of the clone
     */
    static void cloneParent(const long child_tid);

    /**
     * Called in the child after a successful clone/clone3. When the child is a new thread, wait for
     * the server to acknowledge the handshake. When it is a new process (fork semantics, i.e. no
     * CLONE_THREAD, as issued by fork() on architectures without SYS_fork such as aarch64), behave
     * like CapioProcess::fork and do not wait: the child may be the one that is about to exec the
     * CAPIO server, so waiting for a reply would deadlock.
     */
    static void cloneChild();
};

/// @brief The context of the calling thread, nullptr until it makes it
inline thread_local ThreadContext *thread_context = nullptr;

#endif // CAPIO_POSIX_UTILS_THREAD_CONTEXT_HPP

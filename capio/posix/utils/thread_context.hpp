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
 * A forked child does not make its context as soon as it exists (see deferSetup and settle): right
 * after the fork, still inside glibc's fork(), the malloc lock and the lock of the descriptor table
 * (FileDescriptorTable::protectAcrossFork) are held, and making a context allocates. A child of a
 * process that had threads hung there. It makes it at its first system call that CAPIO handles,
 * when both are free.
 *
 * A child of vfork or posix_spawn runs in the memory of its parent, thread-local variables
 * included, until it execs. It must not make a context at all: it would replace the one of its
 * parent, and the flag above would be the parent's too. Its system calls go to the kernel, and the
 * program it execs becomes a client.
 */
class ThreadContext {
    /// The id of the thread, kept because gettid is a system call (about 50 ns), and the handlers
    /// need the id for nearly every request and log line
    long _tid;
    Cache _cache;             ///< the caches of the thread
    ClientRequests _requests; ///< the requests of the thread to the server

    static constexpr unsigned char needsSetup  = 1; ///< a forked child, not a client yet
    static constexpr unsigned char vforkParent = 2; ///< a child may run in the memory of this one

    /// What the hook does for the thread before it handles a call: 0 outside of the creation of a
    /// process, so that the hook tests one variable for each call
    static inline thread_local unsigned char _process = 0;
    /// The thread that made a vfork or posix_spawn child, which has the same variables
    static inline thread_local long _vforkParentTid   = 0;

    /// @return whether the caller is a child that runs in the memory of its parent until it execs
    static bool inVforkChild();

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

    /// @return whether a process is being created: the hook then calls settle
    static bool isCreatingProcess() { return _process != 0; }

    /**
     * Called in the child of a fork, before it does anything: it makes its context at its first
     * system call that CAPIO handles (see settle). A vfork child never does.
     */
    static void deferSetup();

    /**
     * Called before a clone, clone3 or vfork. A child that shares the memory of the caller, and is
     * not a thread, runs in it until it execs. Not allocating: fork() makes its clone while holding
     * the malloc lock.
     *
     * @param flags the flags of the clone (CLONE_VM for a vfork)
     */
    static void noteClone(unsigned long flags);

    /**
     * Called by the hook before a system call, while a process is being created. At the first call
     * that CAPIO handles, a forked child makes its context, unless the call creates a process,
     * which fork() makes holding the locks that the setup needs.
     *
     * @param handled whether CAPIO handles the call, or the kernel runs it alone
     * @param createsProcess whether the call is a fork, vfork, or a clone that is not a thread
     * @return false if the kernel must run the call alone: a vfork child, until it execs
     */
    static bool settle(bool handled, bool createsProcess);
};

/// @brief The context of the calling thread, nullptr until it makes it
inline thread_local ThreadContext *thread_context = nullptr;

#endif // CAPIO_POSIX_UTILS_THREAD_CONTEXT_HPP

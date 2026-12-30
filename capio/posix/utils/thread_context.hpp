/**
 * @file thread_context.hpp
 * @brief Per-thread CAPIO context (`ThreadContext`) owning `Cache` and `ClientRequests`, and
 * managing thread/process lifecycle across `fork`, `vfork`, `posix_spawn`, and `clone`.
 */
#ifndef CAPIO_POSIX_UTILS_THREAD_CONTEXT_HPP
#define CAPIO_POSIX_UTILS_THREAD_CONTEXT_HPP

#include "utils/cache.hpp"
#include "utils/client_requests.hpp"

/**
 * @brief Per-thread state owned by CAPIO: cached thread ID, `Cache`, and `ClientRequests`.
 *
 * Each active thread creates a `ThreadContext` during library initialization, thread creation
 * (`cloneChild()`), lazy first-syscall setup (for threads spawned before `libcapio_posix` loaded),
 * or deferred post-fork setup (`settle()`). The owning pointer lives in the thread-local
 * `thread_context`, while `cache` and `client_requests` point to its `_cache` and `_requests`
 * members.
 *
 * **Fork invariant (no allocation in fork/clone hooks):** glibc holds its internal malloc lock
 * and `FileDescriptorTable::protectAcrossFork()` holds the descriptor table lock across `fork()`.
 * A forked child therefore defers context creation via `deferSetup()` and performs `initialize()`
 * (plus `ProcessState::announceInheritedDescriptorsFs()` in FS mode) in `settle()` on its first
 * CAPIO-handled system call once both locks are released. When the parent announced the child via
 * `CAPIO_REQUEST_CLONE`, the child's handshake waits for that clone request so inherited
 * descriptors are already registered on the server.
 *
 * **vfork / posix_spawn invariant:** A child created with `CLONE_VM` and without `CLONE_THREAD`
 * shares its parent's address space and TLS until `execve` or exit. It must never allocate or
 * replace `thread_context`; `settle()` detects it via `inVforkChild()` and routes all of its
 * system calls directly to the kernel.
 */
class ThreadContext {
    /// @brief Cached kernel thread ID (`gettid(2)` is avoided on the hot path for IPC and logging).
    long _tid;
    Cache _cache;             ///< Per-thread read/write and FS-coordination caches.
    ClientRequests _requests; ///< Per-thread IPC channel to `capio_server`.

    /// @brief `_process` flag: forked child whose `ThreadContext` setup is still deferred.
    static constexpr unsigned char needsSetup   = 1;
    /// @brief `_process` flag: thread has spawned a `vfork`/`posix_spawn` child sharing its TLS.
    static constexpr unsigned char vforkParent  = 2;
    /// @brief `_process` flag: forked child whose parent sends `CAPIO_REQUEST_CLONE` for it.
    static constexpr unsigned char awaitsParent = 4;

    /// @brief Bitmask of `needsSetup`, `vforkParent`, and `awaitsParent` checked on every hook
    /// entry; `0` outside process creation so the fast path is a single branch.
    static inline thread_local unsigned char _process = 0;
    /// @brief Kernel TID of the parent that started a `vfork`/`posix_spawn` child sharing this TLS.
    static inline thread_local long _vforkParentTid   = 0;
    /// @brief Whether the parent will send `CAPIO_REQUEST_CLONE` for the next child process.
    static inline thread_local bool _announcesChild   = false;

    /**
     * @brief Check whether the caller is currently executing inside a `vfork`/`posix_spawn` child.
     *
     * @return `true` if `vforkParent` is set in `_process` and `Kernel::gettid()` differs from
     * `_vforkParentTid`.
     */
    static bool inVforkChild();

  public:
    /**
     * @brief Construct the per-thread `Cache` and `ClientRequests` for @p tid.
     *
     * Does not assign `thread_context`, `cache`, or `client_requests`; the caller assigns those
     * thread-local pointers explicitly.
     *
     * @param tid Kernel thread ID of the owning thread.
     */
    explicit ThreadContext(const long tid);

    /// @brief Non-copyable because `ThreadContext` owns shared-memory IPC queues.
    ThreadContext(const ThreadContext &)            = delete;
    /// @brief Non-assignable because `ThreadContext` owns shared-memory IPC queues.
    ThreadContext &operator=(const ThreadContext &) = delete;

    /**
     * @brief Return the thread's `Cache` instance.
     *
     * @return Reference to `_cache`.
     */
    Cache &getCache();

    /**
     * @brief Return the thread's `ClientRequests` instance.
     *
     * @return Reference to `_requests`.
     */
    ClientRequests &getRequests();

    /**
     * @brief Return the cached kernel thread ID, or query `Kernel::gettid()` if no context exists.
     *
     * @return Kernel thread ID of the calling thread.
     */
    static long currentTid();

    /**
     * @brief Refresh and return the calling thread's kernel TID from `Kernel::gettid()`.
     *
     * Needed after `fork()`, where the child initially inherits its parent's `ThreadContext` and
     * cached `_tid` until its own context is created.
     *
     * @return Current kernel thread ID.
     */
    static long resetTid();

    /**
     * @brief Allocate a fresh `ThreadContext` for the calling thread and complete server handshake.
     *
     * Disables interception while creating queues, tears down any inherited parent context via
     * `destroy()` (unmapping without unlinking the parent's queues), sets `thread_context`,
     * `cache`, and `client_requests`, and calls `ClientRequests::handshake()` with
     * `ProcessState::appName()`.
     *
     * @param wait Whether the server must wait for the parent's `CAPIO_REQUEST_CLONE` before
     * replying to the handshake.
     */
    static void initialize(const bool wait = false);

    /**
     * @brief Destroy the calling thread's `ThreadContext` and clear `thread_context`, `cache`,
     * and `client_requests`.
     *
     * Runs with interception disabled. Queues created by another thread (for example inherited
     * across `fork()`) are unmapped without unlinking their shared-memory names.
     */
    static void destroy();

    /**
     * @brief `libsyscall_intercept` parent-side hook invoked after `clone`/`clone3`.
     *
     * Ignores failed clones (`child_tid <= 0`) and unsettled forked children (`needsSetup` set).
     * In the memory variant, flushes the parent's read cache so server offsets match what the
     * child inherits, then sends `CAPIO_REQUEST_CLONE`.
     *
     * @param child_tid Return value of `clone`/`clone3` in the parent (child TID on success, or
     * negated errno on failure).
     */
    static void cloneParent(const long child_tid);

    /**
     * @brief `libsyscall_intercept` child-side hook invoked after a successful `clone`/`clone3`.
     *
     * If the child is a new process (`Kernel::getpid() == Kernel::gettid()`), defers context
     * setup via `deferSetup(_announcesChild)` to avoid allocating under glibc's fork locks. If the
     * child is a new thread, initializes its `ThreadContext` immediately with `initialize(true)`.
     */
    static void cloneChild();

    /**
     * @brief Fast-path check used by `Interceptor::hook()` to detect active process creation.
     *
     * @return `true` if `_process` has any pending fork/vfork state bits requiring `settle()`.
     */
    static bool isCreatingProcess() { return _process != 0; }

    /**
     * @brief Mark a newly forked child so its `ThreadContext` is created lazily by `settle()`.
     *
     * Does nothing when called inside a `vfork`/`posix_spawn` child (`inVforkChild()`).
     *
     * @param announced Whether the parent will send `CAPIO_REQUEST_CLONE` for this child.
     */
    static void deferSetup(bool announced);

    /**
     * @brief Record clone flags prior to `clone`, `clone3`, or `vfork` without allocating.
     *
     * Sets `_announcesChild` when the parent will announce the child while it runs (neither
     * `CLONE_VFORK` nor `needsSetup` is set), and records `vforkParent` and `_vforkParentTid`
     * when `CLONE_VM` is set without `CLONE_THREAD` (`vfork`/`posix_spawn`). Safe to call while
     * glibc's `fork()` holds the malloc lock.
     *
     * @param flags Clone flags bitmask (`CLONE_VM` for `vfork`).
     */
    static void noteClone(unsigned long flags);

    /**
     * @brief Resolve pending `vfork` or deferred `fork` state before handling an intercepted call.
     *
     * Called by `Interceptor::hook()` whenever `isCreatingProcess()` is `true`:
     * - in a `vfork`/`posix_spawn` child, returns `false` so the kernel handles the call directly;
     * - once the `vfork` parent resumes, clears `vforkParent`;
     * - in a deferred forked child, on the first CAPIO-handled call that does not itself create a
     *   process, runs `initialize(announced)` and (in FS mode)
     *   `ProcessState::announceInheritedDescriptorsFs()`.
     *
     * @param handled Whether CAPIO has a handler for the current system call.
     * @param createsProcess Whether the current system call is `fork`, `vfork`, or a non-thread
     * `clone`/`clone3`.
     * @return `true` if CAPIO may proceed to handle the call, `false` if the kernel must execute
     * it without interception (a `vfork`/`posix_spawn` child).
     */
    static bool settle(bool handled, bool createsProcess);
};

/**
 * @brief Thread-local pointer to the calling thread's `ThreadContext`.
 *
 * `nullptr` until `ThreadContext::initialize()` creates the context.
 */
inline thread_local ThreadContext *thread_context = nullptr;

#endif // CAPIO_POSIX_UTILS_THREAD_CONTEXT_HPP

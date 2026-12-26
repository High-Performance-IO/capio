#include "utils/thread_context.hpp"

#include <libsyscall_intercept_hook_point.h>
#include <linux/sched.h>
#include <sys/syscall.h>

#include "calf/SyscallLogger.h"
#include "common/syscall.hpp"
#include "utils/process_state.hpp"

ThreadContext::ThreadContext(const long tid) : _tid(tid), _cache(tid), _requests(tid) {}

Cache &ThreadContext::getCache() { return _cache; }

ClientRequests &ThreadContext::getRequests() { return _requests; }

long ThreadContext::currentTid() {
    return thread_context != nullptr ? thread_context->_tid : syscall_no_intercept(SYS_gettid);
}

long ThreadContext::resetTid() {
    const long tid = syscall_no_intercept(SYS_gettid);
    if (thread_context != nullptr) {
        thread_context->_tid = tid;
    }
    return tid;
}

void ThreadContext::initialize(const bool wait) {
    SET_CALF_SYSCALL_HANDLER(syscall_no_intercept);

    // Its system calls (the shared memory and the semaphores of the queues) are on no CAPIO file,
    // and must not reach CAPIO's handlers: in the child of a fork, this runs before the fork
    // handlers, while the descriptor table is still locked (FileDescriptorTable::protectAcrossFork)
    const bool flag_was_set   = syscall_no_intercept_flag;
    syscall_no_intercept_flag = true;

    const long tid = resetTid(); // a new thread, or the child of a fork
    const long pid = syscall_no_intercept(SYS_getpid);

    const auto capio_app_name = ProcessState::appName();

    START_LOG(tid, "call(tid=%d, pid=%d, app_name=%s)", tid, pid, capio_app_name);

    destroy(); // unmap a context inherited across fork without unlinking the parent's queues

    thread_context  = new ThreadContext(tid);
    cache           = &thread_context->getCache();
    client_requests = &thread_context->getRequests();

    // Register teardown on thread exit for this thread. A forked child replaces its inherited
    // context safely because Queue and NamedSemaphore only unlink when called by their owner tid.
    struct ThreadContextGuard {
        ~ThreadContextGuard() { ThreadContext::destroy(); }
    };
    static thread_local ThreadContextGuard guard;
    (void) guard;

    client_requests->handshake(pid, capio_app_name, wait);
    LOG("Starting child thread %d", tid);
    syscall_no_intercept_flag = flag_was_set;
}

void ThreadContext::destroy() {
    if (thread_context == nullptr) {
        return;
    }
    const bool flag_was_set   = syscall_no_intercept_flag;
    syscall_no_intercept_flag = true;

    ThreadContext *old = thread_context;
    thread_context     = nullptr;
    cache              = nullptr;
    client_requests    = nullptr;
    delete old;

    syscall_no_intercept_flag = flag_was_set;
}

bool ThreadContext::inVforkChild() {
    return (_process & vforkParent) != 0 && syscall_no_intercept(SYS_gettid) != _vforkParentTid;
}

void ThreadContext::deferSetup(const bool announced) {
    if (!inVforkChild()) {
        _process = announced ? needsSetup | awaitsParent : needsSetup;
    }
}

void ThreadContext::noteClone(const unsigned long flags) {
    // cloneParent announces no child of a process that is not a client yet, and with CLONE_VFORK it
    // runs only after the child has execed or exited
    _announcesChild = (flags & CLONE_VFORK) == 0 && (_process & needsSetup) == 0;
    if ((flags & CLONE_VM) != 0 && (flags & CLONE_THREAD) == 0) {
        _vforkParentTid = syscall_no_intercept(SYS_gettid);
        _process |= vforkParent;
    }
}

bool ThreadContext::settle(const bool handled, const bool createsProcess) {
    if ((_process & vforkParent) != 0) {
        if (syscall_no_intercept(SYS_gettid) != _vforkParentTid) {
            return false; // the child, until it execs
        }
        _process &= ~vforkParent; // the parent runs again: the child has execed or exited
    }
    if ((_process & needsSetup) != 0 && handled && !createsProcess) {
        const bool announced = (_process & awaitsParent) != 0;
        _process &= ~(needsSetup | awaitsParent);
        // The memory server copies the descriptors of the parent at its clone request: before it,
        // the server does not know the descriptors that the child uses
        initialize(announced);
        FS_MODE({ ProcessState::announceInheritedDescriptorsFs(); })
    }
    return true;
}

void ThreadContext::cloneParent(const long child_tid) {
    // syscall_intercept invokes this hook even when the clone fails (e.g. clone3 returning
    // -ENOSYS under seccomp filters, after which glibc falls back to clone): do not register
    // a nonexistent child with the server.
    if (child_tid <= 0) {
        return;
    }
    // A forked child that is not a client yet has the queues of its parent: it must not use them
    if ((_process & needsSetup) != 0) {
        return;
    }
    // A child process starts with no read cache and goes on from the offsets the server gives it,
    // which must be the ones it sees
    MEMORY_MODE({ cache->flushReads(); })
    client_requests->clone(child_tid);
}

void ThreadContext::cloneChild() {
    if (syscall_no_intercept(SYS_getpid) == syscall_no_intercept(SYS_gettid)) {
        deferSetup(_announcesChild); // a new process: see the description of the class
        return;
    }
    initialize(true); // a new thread waits for the server to acknowledge it
}

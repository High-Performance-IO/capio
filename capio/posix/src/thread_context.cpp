#include "utils/thread_context.hpp"

#include <libsyscall_intercept_hook_point.h>
#include <sys/syscall.h>

#include "calf/SyscallLogger.h"
#include "common/syscall.hpp"
#include "utils/capio_process_state.hpp"

ThreadContext::ThreadContext(const long tid) : _tid(tid), _cache(tid), _requests(tid) {
    cache           = &_cache;
    client_requests = &_requests;
}

ThreadContext::~ThreadContext() {
    if (cache == &_cache) {
        cache = nullptr;
    }
    if (client_requests == &_requests) {
        client_requests = nullptr;
    }
    if (thread_context == this) {
        thread_context = nullptr;
    }
}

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

    const auto capio_app_name = CapioProcessState::appName();

    START_LOG(tid, "call(tid=%d, pid=%d, app_name=%s)", tid, pid, capio_app_name);

    thread_context = new ThreadContext(tid);

    client_requests->handshake(pid, capio_app_name, wait);
    LOG("Starting child thread %d", tid);
    syscall_no_intercept_flag = flag_was_set;
}

void ThreadContext::cloneParent(const long child_tid) {
    // syscall_intercept invokes this hook even when the clone fails (e.g. clone3 returning
    // -ENOSYS under seccomp filters, after which glibc falls back to clone): do not register
    // a nonexistent child with the server.
    if (child_tid <= 0) {
        return;
    }
    // A child process starts with no read cache and goes on from the offsets the server gives it,
    // which must be the ones it sees
    MEMORY_MODE({ cache->flushReads(); })
    client_requests->clone(child_tid);
}

void ThreadContext::cloneChild() { initialize(syscall_no_intercept(SYS_getpid) != resetTid()); }

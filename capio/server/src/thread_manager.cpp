#include "utils/thread_manager.hpp"

#include <stdexcept>
#include <utility>

#include "calf/StdOutLogger.h"
#include "calf/StlLogger.h"

#include "common/syscall.hpp"

std::uint64_t ThreadManager::enter(const Kind kind, ThreadLabel label,
                                   std::function<void()> on_release) {
    const std::lock_guard lock(_mutex);
    if (_stopped) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "Shutting down: not starting %s",
                         label.name.c_str());
        return 0;
    }
    const std::uint64_t id = _next_id++;
    const bool releasable  = static_cast<bool>(on_release);
    _running.emplace(id, Thread{{kind, std::move(label.name), std::chrono::steady_clock::now(), id,
                                 label.client, releasable, false},
                                std::move(on_release)});
    if (kind == Kind::TASK) {
        ++_tasks;
    }
    return id;
}

void ThreadManager::leave(const std::uint64_t id) {
    const std::lock_guard lock(_mutex);
    const auto it = _running.find(id);
    if (it == _running.end()) {
        return;
    }
    if (it->second.kind == Kind::TASK) {
        --_tasks;
    }
    _running.erase(it);
    // Notified under the lock: once the thread is erased, running() is empty and the owner may
    // destroy the manager, so after releasing the lock this thread must not touch it again
    _task_ended.notify_all();
}

ThreadManager::Leave::~Leave() { manager.leave(id); }

bool ThreadManager::stopped() const {
    const std::lock_guard lock(_mutex);
    return _stopped;
}

bool ThreadManager::stop(const std::chrono::milliseconds timeout) {
    std::unique_lock lock(_mutex);
    _stopped       = true;
    // the calling thread, if it is a task, cannot end while it waits here
    const int self = _in_task ? 1 : 0;
    const bool finished =
        _task_ended.wait_for(lock, timeout, [this, self] { return _tasks <= self; });

    const auto now = std::chrono::steady_clock::now();
    for (const auto &[id, thread] : _running) {
        const auto seconds =
            std::chrono::duration_cast<std::chrono::seconds>(now - thread.since).count();
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "%s still running, for %llds: %s",
                         thread.kind == Kind::TASK ? "Task" : "Waiter",
                         static_cast<long long>(seconds), thread.name.c_str());
    }
    return finished;
}

std::vector<ThreadManager::Running> ThreadManager::running() const {
    const std::lock_guard lock(_mutex);
    std::vector<Running> threads;
    threads.reserve(_running.size());
    for (const auto &[id, thread] : _running) {
        threads.push_back(thread);
    }
    return threads;
}

bool ThreadManager::startReleasable(ThreadLabel label, std::function<void()> released,
                                    std::function<void()> wait, std::function<void()> answer) {
    return start(Kind::WAITER, std::move(label), std::move(released),
                 [this, wait = std::move(wait), answer = std::move(answer)] {
                     wait();
                     if (claimAnswer()) {
                         answer();
                     }
                 });
}

bool ThreadManager::claimAnswer() {
    const std::lock_guard lock(_mutex);
    auto &thread      = _running.at(_current);
    thread.releasable = false;
    thread.on_release = nullptr;
    return !thread.released;
}

void ThreadManager::release(const std::uint64_t id) {
    START_LOG(capio_tid(), "call(id=%lu)", id);
    std::function<void()> answer;
    {
        const std::lock_guard lock(_mutex);
        const auto thread = _running.find(id);
        if (thread == _running.end()) {
            throw std::runtime_error("no thread has this number: it may have ended");
        }
        if (thread->second.released) {
            throw std::runtime_error("it was released already");
        }
        if (!thread->second.releasable) {
            throw std::runtime_error("this wait cannot be released");
        }
        thread->second.releasable = false;
        thread->second.released   = true;
        answer                    = std::exchange(thread->second.on_release, nullptr);
    }
    answer(); // without the lock: it may wait for the client to read its last reply
}

ThreadManager &thread_manager() {
    static auto *const manager = new ThreadManager();
    return *manager;
}

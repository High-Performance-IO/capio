#include "utils/thread_manager.hpp"

#include "calf/StdOutLogger.h"
#include "calf/StlLogger.h"

std::uint64_t ThreadManager::enter(const Kind kind, ThreadLabel label) {
    const std::lock_guard lock(_mutex);
    if (_stopped) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "Shutting down: not starting %s",
                         label.name.c_str());
        return 0;
    }
    const std::uint64_t id = _next_id++;
    Running running{kind, std::move(label.name), std::chrono::steady_clock::now()};
    running.id         = id;
    running.client     = label.client;
    running.releasable = kind == Kind::WAITER && static_cast<bool>(label.release);
    running.release    = std::move(label.release);
    _running.emplace(id, std::move(running));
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
        threads.back().release = nullptr; // only release() calls it
    }
    return threads;
}

ThreadManager::Release ThreadManager::release(const std::uint64_t id) {
    START_LOG(gettid(), "call(id=%llu)", static_cast<unsigned long long>(id));
    std::function<void()> answer;
    {
        const std::lock_guard lock(_mutex);
        const auto it = _running.find(id);
        if (it == _running.end()) {
            return Release::NOT_FOUND;
        }
        if (!it->second.releasable || it->second.released) {
            return Release::NOT_RELEASABLE;
        }
        if (it->second.answered) {
            return Release::ALREADY_ANSWERED;
        }
        it->second.released = true;
        answer              = it->second.release;
    }
    // Outside the lock: the answer replies to the client, and the reply calls claimReply(). The
    // calling thread is not one of the waiter, so its reply goes through.
    LOG("releasing waiter %llu", static_cast<unsigned long long>(id));
    answer();
    return Release::RELEASED;
}

bool ThreadManager::claimReply() {
    if (_current == 0 || _current_manager != this) {
        return true;
    }
    const std::lock_guard lock(_mutex);
    const auto it = _running.find(_current);
    if (it == _running.end()) {
        return true;
    }
    if (it->second.released) {
        return false;
    }
    it->second.answered = true;
    return true;
}

ThreadManager &thread_manager() {
    static auto *const manager = new ThreadManager();
    return *manager;
}

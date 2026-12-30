/**
 * @file thread_manager.cpp
 * @brief Implementation of ThreadManager waiter/task lifecycle and release arbitration.
 */
#include "utils/thread_manager.hpp"

#include <stdexcept>
#include <utility>

#include "calf/StdOutLogger.h"
#include "calf/StlLogger.h"

std::uint64_t ThreadManager::enter(const Kind kind, ThreadLabel label,
                                   std::function<void()> on_release) {
    const std::lock_guard lock(_mutex);
    if (_stopped) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "Shutting down: not starting %s",
                         label.name.c_str());
        return 0;
    }
    const std::uint64_t id = _next_id++;
    _running.emplace(id, Thread{kind, std::move(label.name), std::chrono::steady_clock::now(), id,
                                label.client, WaiterState::Active, std::move(on_release)});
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
    auto &thread = it->second;
    if (thread.kind == Kind::WAITER && thread.state == WaiterState::Active) {
        thread.state      = _stopped ? WaiterState::Cancelled : WaiterState::Completed;
        thread.on_release = nullptr;
    }
    if (thread.kind == Kind::TASK) {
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
    _stopped = true;
    // Cancellation is a state transition, not thread termination. File waits are woken by their
    // CapioFile teardown; other waiters keep their existing shutdown behaviour.
    for (auto &[id, thread] : _running) {
        if (thread.kind == Kind::WAITER && thread.state == WaiterState::Active) {
            thread.state      = WaiterState::Cancelled;
            thread.on_release = nullptr;
        }
    }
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

std::vector<ThreadManager::Running> ThreadManager::running() const { return waiterSnapshot(); }

std::vector<ThreadManager::Running> ThreadManager::waiterSnapshot() const {
    const std::lock_guard lock(_mutex);
    std::vector<Running> threads;
    threads.reserve(_running.size());
    for (const auto &[id, thread] : _running) {
        const bool released = thread.state == WaiterState::Released;
        const bool releasable =
            thread.state == WaiterState::Active && static_cast<bool>(thread.on_release);
        threads.emplace_back(thread.kind, thread.name, thread.since, thread.id, thread.client,
                             releasable, released, thread.state);
    }
    return threads;
}

bool ThreadManager::completeWaiter(const std::uint64_t id) {
    const std::lock_guard lock(_mutex);
    const auto it = _running.find(id);
    if (it == _running.end() || it->second.kind != Kind::WAITER ||
        it->second.state != WaiterState::Active) {
        return false;
    }
    it->second.state      = WaiterState::Completed;
    it->second.on_release = nullptr;
    return true;
}

bool ThreadManager::cancelWaiter(const std::uint64_t id) {
    const std::lock_guard lock(_mutex);
    const auto it = _running.find(id);
    if (it == _running.end() || it->second.kind != Kind::WAITER ||
        it->second.state != WaiterState::Active) {
        return false;
    }
    it->second.state      = WaiterState::Cancelled;
    it->second.on_release = nullptr;
    return true;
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
    const auto it = _running.find(_current);
    if (it == _running.end()) {
        return false;
    }
    auto &thread = it->second;
    if (thread.state != WaiterState::Active) {
        return false;
    }
    thread.state      = WaiterState::Completed;
    thread.on_release = nullptr;
    return true;
}

void ThreadManager::releaseWaiter(const std::uint64_t id) {
    START_LOG(gettid(), "call(id=%lu)", id);
    std::function<void()> answer;
    {
        const std::lock_guard lock(_mutex);
        const auto thread = _running.find(id);
        if (thread == _running.end()) {
            throw std::runtime_error("no thread has this number: it may have ended");
        }
        if (thread->second.state == WaiterState::Released) {
            throw std::runtime_error("it was released already");
        }
        if (thread->second.kind != Kind::WAITER || thread->second.state != WaiterState::Active ||
            !thread->second.on_release) {
            throw std::runtime_error("this wait cannot be released");
        }
        thread->second.state = WaiterState::Released;
        answer               = std::exchange(thread->second.on_release, nullptr);
    }
    answer(); // without the lock: it may wait for the client to read its last reply
}

void ThreadManager::release(const std::uint64_t id) { releaseWaiter(id); }

ThreadManager &thread_manager() {
    static auto *const manager = new ThreadManager();
    return *manager;
}

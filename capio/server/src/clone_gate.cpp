/**
 * @file clone_gate.cpp
 * @brief Implementation of CloneGate synchronization between cloned children and their parent.
 */
#include "client-manager/clone.hpp"

#include <algorithm>

void CloneGate::allow(const pid_t tid) {
    const std::lock_guard lock(_mutex);
    _allowed.push_back(tid);
    _cv.notify_all();
}

void CloneGate::wait(const pid_t tid) {
    std::unique_lock lock(_mutex);
    _cv.wait(lock, [this, tid] {
        return std::find(_allowed.begin(), _allowed.end(), tid) != _allowed.end();
    });
    const auto it = std::find(_allowed.begin(), _allowed.end(), tid);
    _allowed.erase(it);
}

void CloneGate::forget(const pid_t tid) {
    const std::lock_guard lock(_mutex);
    _allowed.erase(std::remove(_allowed.begin(), _allowed.end(), tid), _allowed.end());
}

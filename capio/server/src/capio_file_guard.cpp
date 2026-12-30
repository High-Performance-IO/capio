/**
 * @file capio_file_guard.cpp
 * @brief Implementation of CapioFileGuard.
 */

#include "storage/file/guard.hpp"

#include <mutex>
#include <stdexcept>
#include <utility>

#include "storage/file/file.hpp"

CapioFileGuard::CapioFileGuard(const CapioFile &file) : _file(&file) {
    const std::lock_guard lock(_file->_mutex);
    ++_file->_waiters;
}

CapioFileGuard::CapioFileGuard(CapioFileGuard &&other) noexcept
    : _file(other._file), _active(std::exchange(other._active, false)) {}

CapioFileGuard::~CapioFileGuard() { reset(); }

void CapioFileGuard::reset() {
    if (!_active) {
        return;
    }
    _active = false;
    const std::lock_guard lock(_file->_mutex); // held to notify: the file may be destroyed after it
    --_file->_waiters;
    _file->_no_waiters_cv.notify_all();
}

CapioFile &CapioFileGuard::file() {
    if (!_active) {
        throw std::logic_error("a reset CapioFileGuard cannot be inspected");
    }
    return const_cast<CapioFile &>(*_file);
}

const CapioFile &CapioFileGuard::file() const {
    if (!_active) {
        throw std::logic_error("a reset CapioFileGuard cannot be inspected");
    }
    return *_file;
}

void CapioFileGuard::waitForCommit() const {
    if (!_active) {
        throw std::logic_error("a moved-from CapioFileGuard cannot wait");
    }
    std::unique_lock lock(_file->_mutex);
    _file->_committed_cv.wait(lock, [this] { return _file->_committed || _file->_removed; });
}

void CapioFileGuard::waitForData(const off64_t offset) const {
    if (!_active) {
        throw std::logic_error("a moved-from CapioFileGuard cannot wait");
    }
    std::unique_lock lock(_file->_mutex);
    _file->_data_avail_cv.wait(lock, [this, offset] {
        return _file->_getStoredSize() >= offset || _file->_committed || _file->_removed;
    });
}

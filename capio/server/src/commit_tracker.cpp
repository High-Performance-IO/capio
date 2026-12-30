/**
 * @file commit_tracker.cpp
 * @brief Implementation of CommitTracker.
 */

#include "storage/file/commit_tracker.hpp"

CommitTracker::CommitTracker() = default;

CommitTracker::CommitTracker(const unsigned int n_close_expected)
    : _n_close_expected(n_close_expected) {}

CommitTracker::CommitTracker(const unsigned int n_files_expected,
                             const unsigned int n_close_expected)
    : _n_files_expected(n_files_expected + 2), _n_close_expected(n_close_expected) {}

void CommitTracker::_decrementIfPositive(std::atomic<unsigned int> &counter) {
    unsigned int value = counter.load();
    while (value > 0 && !counter.compare_exchange_weak(value, value - 1)) {
    }
}

void CommitTracker::open() { ++_n_opens; }

void CommitTracker::close() {
    ++_n_close;
    // A descriptor inherited by a clone is closed without having been counted as an open
    _decrementIfPositive(_n_opens);
}

bool CommitTracker::closed() const {
    return _n_close_expected == 0 || _n_close == _n_close_expected;
}

bool CommitTracker::deletable() const { return _n_opens == 0; }

void CommitTracker::incrementDirectoryFileCount(const unsigned int count) { _n_files += count; }

void CommitTracker::decrementDirectoryFileCount() { _decrementIfPositive(_n_files); }

unsigned int CommitTracker::directoryFileCount() const { return _n_files; }

unsigned int CommitTracker::expectedDirectoryFileCount() const { return _n_files_expected; }

unsigned int CommitTracker::openCount() const { return _n_opens; }

unsigned int CommitTracker::closeCount() const { return _n_close; }

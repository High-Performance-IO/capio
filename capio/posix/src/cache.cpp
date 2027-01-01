/**
 * @file cache.cpp
 * @brief Implementation of the `Cache` facade.
 */
#include "utils/cache.hpp"

#include <climits>

#include "calf/SyscallLogger.h"
#include "common/syscall.hpp"
#include "utils/client_requests.hpp"
#include "utils/process_state.hpp"
#include "utils/thread_context.hpp"

Cache::Cache(const long tid) : _writes(tid), _reads(tid, _writes) {}

off64_t Cache::read(const int fd, void *buffer, const off64_t count, const bool is_getdents,
                    const bool is64bit) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%d, count=%ld, is_getdents=%s, is64bit=%s)", fd,
              count, is_getdents ? "true" : "false", is64bit ? "true" : "false");
    if (count >= SSIZE_MAX) {
        ERR_EXIT("CAPIO does not support read bigger than SSIZE_MAX yet");
    }
    return _reads.read(fd, buffer, count, is_getdents, is64bit);
}

void Cache::write(const int fd, const void *buffer, const off64_t count) {
    _reads.flush(fd);
    _writes.write(fd, buffer, count);
}

void Cache::setOffset(const int fd, const off64_t offset) {
    _reads.flush(fd);
    _writes.flush();
    fd_table->setOffset(fd, offset);
    client_requests->seek(fd, offset);
}

void Cache::flushWrites() { _writes.flush(); }

void Cache::flushReads(const int fd) { _reads.flush(fd); }

void Cache::requestConsent(const std::filesystem::path &path, const std::string &source_func) {
    _consents.consent_request(path, source_func);
}

void Cache::waitForData(const int fd, const off64_t end_of_read) {
    _readable.read(fd, end_of_read);
}

bool Cache::hasData(const int fd, const off64_t end_of_read) const {
    return _readable.covers(fd, end_of_read);
}

bool Cache::isListedByKernel(const int fd) const { return _readable.isListedByKernel(fd); }

void Cache::setListedByKernel(const int fd) { _readable.setListedByKernel(fd); }

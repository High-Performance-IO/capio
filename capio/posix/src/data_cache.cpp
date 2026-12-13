#include "handlers/data_cache.hpp"

#include <climits>

#include "calf/SyscallLogger.h"
#include "handlers/client_requests.hpp"
#include "utils/env.hpp"
#include "utils/filesystem.hpp"
#include "utils/tid.hpp"

DataCache::DataCache(const long tid)
    : _writes(tid, get_cache_lines(), get_cache_line_size(), get_capio_workflow_name()),
      _reads(tid, get_cache_lines(), get_cache_line_size(), get_capio_workflow_name(), _writes) {}

off64_t DataCache::read(const int fd, void *buffer, const off64_t count, const bool is_getdents,
                        const bool is64bit) {
    START_LOG(capio_tid(), "call(fd=%d, count=%ld, is_getdents=%s, is64bit=%s)", fd, count,
              is_getdents ? "true" : "false", is64bit ? "true" : "false");
    if (count >= SSIZE_MAX) {
        ERR_EXIT("CAPIO does not support read bigger than SSIZE_MAX yet");
    }
    return _reads.read(fd, buffer, count, is_getdents, is64bit);
}

void DataCache::write(const int fd, const void *buffer, const off64_t count) {
    _reads.flush(fd);
    _writes.write(fd, buffer, count);
}

void DataCache::setOffset(const int fd, const off64_t offset) {
    _reads.flush(fd);
    _writes.flush();
    fd_table->setOffset(fd, offset);
    client_requests->seek(fd, offset);
}

void DataCache::flushWrites() { _writes.flush(); }

void DataCache::flushReads(const int fd) { _reads.flush(fd); }

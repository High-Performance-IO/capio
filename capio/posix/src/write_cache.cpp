/**
 * @file write_cache.cpp
 * @brief Implementation of `WriteCache`.
 */
#include "utils/write_cache.hpp"

#include <cstring>

#include "calf/SyscallLogger.h"
#include "common/constants.hpp"
#include "common/env.hpp"
#include "utils/client_requests.hpp"
#include "utils/process_state.hpp"
#include "utils/thread_context.hpp"

void WriteCache::_write(off64_t count, const void *buffer) {
    START_LOG(ThreadContext::currentTid(), "call(count=%ld)", count);

    if (count > 0) {
        if (_cache == nullptr) {
            _cache = _queue.reserve();
        }
        memcpy(_cache + _actual_size, buffer, count);
        _actual_size += count;
        if (_actual_size == _max_line_size) {
            flush();
        }
    }
}

WriteCache::WriteCache(long tid)
    : _cache(nullptr), _fd(-1), _max_line_size(get_cache_line_size()), _actual_size(0),
      _queue(SHM_SPSC_PREFIX_WRITE + std::to_string(tid), get_cache_lines(), _max_line_size,
             get_capio_workflow_name()) {}

void WriteCache::flush() {
    START_LOG(ThreadContext::currentTid(), "call()");

    if (_actual_size != 0) {
        client_requests->write(_fd, _actual_size);
        _cache       = nullptr;
        _actual_size = 0;
    }
}

void WriteCache::write(int fd, const void *buffer, off64_t count) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%d, buffer=0x%08x, count=%ld)", fd, buffer,
              count);

    if (_fd != fd) {
        LOG("changed fd from %d to %d: flushing", _fd, fd);
        flush();
        _fd = fd;
    }

    if (count <= _max_line_size - _actual_size) {
        LOG("count %ld <= _max_line_size - _actual_size %ld", count, _max_line_size - _actual_size);
        _write(count, buffer);
    } else {
        LOG("count %ld > _max_line_size - _actual_size %ld", count, _max_line_size - _actual_size);
        flush();
        if (count - _actual_size > _max_line_size) {
            LOG("count - _actual_size %ld > _max_line_size %ld", count - _actual_size,
                _max_line_size);
            client_requests->write(_fd, count);
            _queue.write(reinterpret_cast<const char *>(buffer), count);
        } else {
            LOG("count - _actual_size %ld <= _max_line_size %ld", count - _actual_size,
                _max_line_size);
            _write(count, buffer);
        }
    }

    fd_table->setOffset(fd, fd_table->offset(fd) + count);
}

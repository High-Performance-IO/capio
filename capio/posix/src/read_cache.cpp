/**
 * @file read_cache.cpp
 * @brief Implementation of `ReadCache`.
 */
#include "utils/read_cache.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <optional>
#include <string>

#include "calf/SyscallLogger.h"
#include "common/constants.hpp"
#include "common/dirent.hpp"
#include "common/env.hpp"
#include "common/requests.hpp"
#include "utils/client_requests.hpp"
#include "utils/process_state.hpp"
#include "utils/thread_context.hpp"

bool ReadCache::_isInQueue(const Line &line) const {
    return _received - line.slot <= static_cast<uint64_t>(_slots);
}

ReadCache::Line *ReadCache::_find(const int fd) {
    for (auto &line : _lines) {
        if (line.fd == fd) {
            return &line;
        }
    }
    return nullptr;
}

void ReadCache::_drop(Line &line) const {
    if (fd_table->isFile(line.fd)) {
        client_requests->seek(line.fd, fd_table->offset(line.fd));
    }
    line = Line{};
}

ReadCache::Line &ReadCache::_freeLine() {
    Line *oldest = &_lines.front();
    for (auto &line : _lines) {
        if (line.fd == -1) {
            return line;
        }
        if (line.slot < oldest->slot) {
            oldest = &line;
        }
    }
    _drop(*oldest);
    return *oldest;
}

void ReadCache::_read(Line &line, void *buffer, const off64_t count) {
    START_LOG(ThreadContext::currentTid(), "call(count=%ld)", count);

    memcpy(buffer, line.data + line.offset, count);
    line.offset += count;
    if (line.offset == line.size) {
        line = Line{};
    }
}

ReadCache::ReadCache(long tid, WriteCache &writes)
    : _slots(get_cache_lines()), _max_line_size(get_cache_line_size()),
      _queue(SHM_SPSC_PREFIX_READ + std::to_string(tid), _slots, _max_line_size,
             get_capio_workflow_name()),
      _writes(writes) {}

void ReadCache::flush(const int fd) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%d)", fd);

    std::optional<std::string> path; // looked up only if another descriptor has a line
    for (auto &line : _lines) {
        if (line.fd == -1) {
            continue;
        }
        if (fd != -1 && line.fd != fd) {
            if (!path) {
                path = fd_table->path(fd);
            }
            if (fd_table->findPath(line.fd) != path) {
                continue;
            }
        }
        _drop(line);
    }
}

off64_t ReadCache::_serverLost(const int fd, const off64_t offset, const off64_t copied) {
    if (copied == 0) {
        return -EIO;
    }
    fd_table->setOffset(fd, offset + copied);
    return copied;
}

off64_t ReadCache::read(int fd, void *buffer, off64_t count, bool is_getdents, bool is64bit) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%d, count=%ld, is_getdents=%s, is64bit=%s)", fd,
              count, is_getdents ? "true" : "false", is64bit ? "true" : "false");

    // A copy of fd has the same offset on the server: drop its line before reading through fd
    if (_last_fd != fd) {
        for (auto &line : _lines) {
            if (line.fd != -1 && line.fd != fd && fd_table->isFile(line.fd) &&
                fd_table->sharesOffset(fd, line.fd)) {
                _drop(line);
            }
        }
        _last_fd = fd;
    }

    Line *line = _find(fd);
    if (line != nullptr && !_isInQueue(*line)) {
        LOG("The server reused the slot of the line");
        _drop(*line);
        line = nullptr;
    }

    const off64_t remaining_bytes = line != nullptr ? line->size - line->offset : 0;
    off64_t file_offset           = fd_table->offset(fd);
    off64_t bytes_read;

    if (is_getdents) {
        auto dirent_size = static_cast<off64_t>(sizeof(linux_dirent64));
        count            = (count / dirent_size) * dirent_size;
    }

    auto read_size = count - remaining_bytes;
    LOG("Read() will need to read %ld bytes", read_size);

    if (count <= remaining_bytes) {
        LOG("count %ld <= remaining_bytes %ld", count, remaining_bytes);
        if (count > 0) {
            _read(*line, buffer, count);
        }
        bytes_read = count;
    } else {
        LOG("count %ld > remaining_bytes %ld", count, remaining_bytes);
        // The server is asked, and may wait: it needs the data this thread wrote first
        _writes.flush();
        if (remaining_bytes > 0) {
            _read(*line, buffer, remaining_bytes);
        }
        buffer = reinterpret_cast<char *>(buffer) + remaining_bytes;

        // NOTE: if getdents send a request for exactly the correct amount of data.
        if (read_size > _max_line_size || is_getdents) {
            LOG("count - remaining_bytes %ld > _max_line_size %ld", read_size, _max_line_size);
            LOG("Reading exactly requested size");
            off64_t end_of_read = is_getdents ? client_requests->getdents(fd, read_size, is64bit)
                                              : client_requests->read(fd, read_size);
            if (end_of_read == CAPIO_REPLY_BAD_DESCRIPTOR) {
                return -EBADF;
            }
            if (end_of_read == CAPIO_REPLY_SERVER_LOST) {
                return _serverLost(fd, file_offset, remaining_bytes);
            }
            // The server sends what follows the bytes taken from the cache, already copied
            bytes_read             = end_of_read - file_offset;
            const off64_t received = bytes_read - remaining_bytes;
            _queue.read(reinterpret_cast<char *>(buffer), received);
            _received += (received + _max_line_size - 1) / _max_line_size;
        } else {
            LOG("count - remaining_bytes %ld <= _max_line_size %ld", read_size, _max_line_size);
            LOG("Reading more to use pre fetching and caching");
            off64_t end_of_read = is_getdents
                                      ? client_requests->getdents(fd, _max_line_size, is64bit)
                                      : client_requests->read(fd, _max_line_size);
            if (end_of_read == CAPIO_REPLY_BAD_DESCRIPTOR) {
                return -EBADF;
            }
            if (end_of_read == CAPIO_REPLY_SERVER_LOST) {
                return _serverLost(fd, file_offset, remaining_bytes);
            }
            LOG("request return value is %ld", end_of_read);
            const off64_t size = end_of_read - file_offset - remaining_bytes;
            LOG("ReaderCache actual size, after requested read is: %ld bytes", size);
            bytes_read = remaining_bytes;
            if (size > 0) {
                LOG("Fetching data from shm _queue");
                Line &fetched        = _freeLine();
                fetched              = Line{fd, _queue.fetch(), size, 0, _received++};
                const off64_t copied = std::min(read_size, size);
                _read(fetched, buffer, copied);
                bytes_read += copied;
            }
        }
    }
    LOG("%ld bytes have been read. setting fd offset to %ld", bytes_read, file_offset + bytes_read);
    fd_table->setOffset(fd, file_offset + bytes_read);
    return bytes_read;
}

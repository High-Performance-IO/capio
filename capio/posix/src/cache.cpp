/**
 * @file cache.cpp
 * @brief Implementation of `WriteCache`, `ReadCache`, `ConsentRequestCache`, `ReadCacheFS`, and
 * `Cache`.
 */
#include "utils/cache.hpp"

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstring>
#include <fcntl.h>
#include <optional>
#include <sys/stat.h>

#include "calf/SyscallLogger.h"
#include "common/dirent.hpp"
#include "common/env.hpp"
#include "common/requests.hpp"
#include "common/syscall.hpp"
#include "utils/client_requests.hpp"
#include "utils/kernel.hpp"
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

void ConsentRequestCache::consent_request(const std::filesystem::path &path,
                                          const std::string &source_func) {
    START_LOG(ThreadContext::currentTid(), "call(path=%s, source=%s)", path.c_str(),
              source_func.c_str());

    if (received_consents.find(path) != received_consents.end()) {
        return;
    }
    // 0 holds only now: the path may be created or committed later
    if (client_requests->consentToProceed(path, source_func) != 0) {
#ifdef SYS_statx
        // NFS may still have the size from before the wait cached
        struct statx fresh{};
        Kernel::statx(AT_FDCWD, path.c_str(), AT_STATX_FORCE_SYNC, STATX_SIZE, &fresh);
#endif
        received_consents.emplace(path);
    }
}

void ReadCacheFS::read(const int fd, const off64_t end_of_read) {
    const std::string &path = fd_table->path(fd);
    START_LOG(ThreadContext::currentTid(), "call(path=%s, end_of_read=%ld)", path.c_str(),
              end_of_read);

    if (covers(fd, end_of_read)) {
        return;
    }
    available_read_cache[path] = client_requests->readFs(fd, end_of_read);
#ifdef SYS_statx
    // NFS may still have the old size cached, and would answer end of file
    struct statx fresh{};
    Kernel::statx(fd, "", AT_EMPTY_PATH | AT_STATX_FORCE_SYNC, STATX_SIZE, &fresh);
#endif
}

bool ReadCacheFS::covers(const int fd, const off64_t end_of_read) const {
    const auto known = available_read_cache.find(fd_table->path(fd));
    return known != available_read_cache.end() &&
           (known->second == -1 || end_of_read <= known->second);
}

bool ReadCacheFS::isListedByKernel(const int fd) const {
    const auto known = available_read_cache.find(fd_table->path(fd));
    return known != available_read_cache.end() && known->second == -1;
}

void ReadCacheFS::setListedByKernel(const int fd) { available_read_cache[fd_table->path(fd)] = -1; }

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

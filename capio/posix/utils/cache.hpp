#ifndef CAPIO_SERVER_UTILS_CACHE
#define CAPIO_SERVER_UTILS_CACHE

#include <algorithm>
#include <array>
#include <optional>

#include "common/dirent.hpp"
#include "common/queue.hpp"

#include "requests.hpp"

#include "utils/tid.hpp"
#include <fcntl.h>
#include <sys/stat.h>

/// @brief Flush the write cache of this thread, which is defined after the read cache
inline void flush_write_cache();

/**
 * What a thread reads of CAPIO files goes through this cache: a small read asks the server for a
 * whole line, and the following ones are served from it.
 *
 * It keeps a line for each of up to MAX_LINES descriptors, so that a thread that reads several
 * files in turn does not lose a line at every switch. A line is not copied: it stays in the slot of
 * the queue where the server wrote it, until the server reuses the slot.
 *
 * The server's offset of a descriptor with a line is ahead of the client's by what was not read
 * yet: dropping the line sends the server the client's offset.
 */
class ReadCache {
  private:
    /// The bytes data[offset, size) were prefetched for fd and not read yet. Free if fd is -1.
    struct Line {
        int fd           = -1;
        const char *data = nullptr;
        off64_t size     = 0;
        off64_t offset   = 0;
        uint64_t slot    = 0; ///< which of the slots received from the server holds it
    };

    static constexpr std::size_t MAX_LINES = 8;

    long _tid;
    off64_t _slots, _max_line_size;
    uint64_t _received = 0; ///< slots of the queue received from the server so far
    int _last_fd       = -1;
    std::array<Line, MAX_LINES> _lines{};
    SPSCQueue _queue;

    /// @brief Whether the slot of @p line still holds it: the server fills the slots in turn
    [[nodiscard]] bool _isInQueue(const Line &line) const {
        return _received - line.slot <= static_cast<uint64_t>(_slots);
    }

    [[nodiscard]] Line *_find(const int fd) {
        for (auto &line : _lines) {
            if (line.fd == fd) {
                return &line;
            }
        }
        return nullptr;
    }

    inline void _drop(Line &line) {
        if (fd_table->contains(line.fd)) {
            seek_request(line.fd, fd_table->offset(line.fd), _tid);
        }
        line = Line{};
    }

    /// @brief A free line. If there is none, the oldest one is dropped: its slot is reused first.
    inline Line &_freeLine() {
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

    /// @brief Copy @p count bytes of @p line to @p buffer, and free the line once it is all read
    static inline void _read(Line &line, void *buffer, const off64_t count) {
        START_LOG(capio_tid(), "call(count=%ld)", count);

        memcpy(buffer, line.data + line.offset, count);
        line.offset += count;
        if (line.offset == line.size) {
            line = Line{};
        }
    }

  public:
    ReadCache(long tid, off64_t lines, off64_t line_size, const std::string &workflow_name)
        : _tid(tid), _slots(lines), _max_line_size(line_size),
          _queue(SHM_SPSC_PREFIX_READ + std::to_string(tid), lines, line_size, workflow_name) {}

    /// @brief Drop every line
    inline void flush() {
        START_LOG(capio_tid(), "call()");

        for (auto &line : _lines) {
            if (line.fd != -1) {
                _drop(line);
            }
        }
    }

    /// @brief Drop the line of @p fd, and those of its copies (dup), which share its offset
    inline void flush(const int fd) {
        START_LOG(capio_tid(), "call(fd=%d)", fd);

        for (auto &line : _lines) {
            if (line.fd != -1 && (line.fd == fd || (fd_table->contains(line.fd) &&
                                                    fd_table->sharesOffset(fd, line.fd)))) {
                _drop(line);
            }
        }
    }

    /// @brief Drop the lines of every descriptor of the file of @p fd, which a write makes stale
    inline void flushFileOf(const int fd) {
        START_LOG(capio_tid(), "call(fd=%d)", fd);

        std::optional<std::string> path; // looked up only if another descriptor has a line
        for (auto &line : _lines) {
            if (line.fd == -1) {
                continue;
            }
            if (line.fd != fd) {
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

    inline off64_t read(int fd, void *buffer, off64_t count, bool is_getdents, bool is64bit) {
        START_LOG(capio_tid(), "call(fd=%d, count=%ld, is_getdents=%s, is64bit=%s)", fd, count,
                  is_getdents ? "true" : "false", is64bit ? "true" : "false");

        // A copy of fd has the same offset on the server: drop its line before reading through fd
        if (_last_fd != fd) {
            for (auto &line : _lines) {
                if (line.fd != -1 && line.fd != fd && fd_table->contains(line.fd) &&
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
            flush_write_cache();
            if (remaining_bytes > 0) {
                _read(*line, buffer, remaining_bytes);
            }
            buffer = reinterpret_cast<char *>(buffer) + remaining_bytes;

            // NOTE: if getdents send a request for exactly the correct amount of data.
            if (read_size > _max_line_size || is_getdents) {
                LOG("count - remaining_bytes %ld > _max_line_size %ld", read_size, _max_line_size);
                LOG("Reading exactly requested size");
                off64_t end_of_read = is_getdents ? getdents_request(fd, read_size, is64bit, _tid)
                                                  : read_request(fd, read_size, _tid);
                // The server sends what follows the bytes taken from the cache, already copied
                bytes_read          = end_of_read - file_offset;
                const off64_t received = bytes_read - remaining_bytes;
                _queue.read(reinterpret_cast<char *>(buffer), received);
                _received += (received + _max_line_size - 1) / _max_line_size;
            } else {
                LOG("count - remaining_bytes %ld <= _max_line_size %ld", read_size, _max_line_size);
                LOG("Reading more to use pre fetching and caching");
                off64_t end_of_read = is_getdents
                                          ? getdents_request(fd, _max_line_size, is64bit, _tid)
                                          : read_request(fd, _max_line_size, _tid);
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
        LOG("%ld bytes have been read. setting fd offset to %ld", bytes_read,
            file_offset + bytes_read);
        fd_table->setOffset(fd, file_offset + bytes_read);
        return bytes_read;
    }
};

class WriteCache {
  private:
    char *_cache;
    long _tid;
    int _fd;
    off64_t _max_line_size, _actual_size;
    SPSCQueue _queue;

    inline void _write(off64_t count, const void *buffer) {
        START_LOG(capio_tid(), "call(count=%ld)", count);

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

  public:
    WriteCache(long tid, off64_t lines, off64_t line_size, const std::string &workflow_name)
        : _cache(nullptr), _tid(tid), _fd(-1), _max_line_size(line_size), _actual_size(0),
          _queue(SHM_SPSC_PREFIX_WRITE + std::to_string(tid), lines, line_size, workflow_name) {}

    inline void flush() {
        START_LOG(capio_tid(), "call()");

        if (_actual_size != 0) {
            write_request(_fd, _actual_size, _tid);
            _cache       = nullptr;
            _actual_size = 0;
        }
    }

    inline void write(int fd, const void *buffer, off64_t count) {
        START_LOG(capio_tid(), "call(fd=%d, buffer=0x%08x, count=%ld)", fd, buffer, count);

        if (_fd != fd) {
            LOG("changed fd from %d to %d: flushing", _fd, fd);
            flush();
            _fd = fd;
        }

        if (count <= _max_line_size - _actual_size) {
            LOG("count %ld <= _max_line_size - _actual_size %ld", count,
                _max_line_size - _actual_size);
            _write(count, buffer);
        } else {
            LOG("count %ld > _max_line_size - _actual_size %ld", count,
                _max_line_size - _actual_size);
            flush();
            if (count - _actual_size > _max_line_size) {
                LOG("count - _actual_size %ld > _max_line_size %ld", count - _actual_size,
                    _max_line_size);
                write_request(_fd, count, _tid);
                _queue.write(reinterpret_cast<const char *>(buffer), count);
            } else {
                LOG("count - _actual_size %ld <= _max_line_size %ld", count - _actual_size,
                    _max_line_size);
                _write(count, buffer);
            }
        }

        fd_table->setOffset(fd, fd_table->offset(fd) + count);
    }
};

/// @brief FS variant: block until the server lets a call on a path go on, as stat waits in the
/// memory variant
class ConsentRequestCache {
    std::unordered_set<std::string> received_consents;

  public:
    void consent_request(const std::filesystem::path &path, const long tid,
                         const std::string &source_func) {
        START_LOG(capio_tid(), "call(path=%s, tid=%ld, source=%s)", path.c_str(), tid,
                  source_func.c_str());

        if (received_consents.find(path) != received_consents.end()) {
            return;
        }
        // 0 holds only now: the path may be created or committed later
        if (consent_to_proceed_request(path, tid, source_func) != 0) {
#ifdef SYS_statx
            // NFS may still have the size from before the wait cached
            struct statx fresh{};
            capio_syscall(SYS_statx, AT_FDCWD, path.c_str(), AT_STATX_FORCE_SYNC, STATX_SIZE,
                          &fresh);
#endif
            received_consents.emplace(path);
        }
    }
};

/// @brief FS variant: block a read until the server says its bytes are on the file system
class ReadCacheFS {
    // path -> bytes known to be readable, -1 for all of them: committed, or nothing to wait for
    std::unordered_map<std::string, off64_t> available_read_cache;

  public:
    /// @brief Block until the first @p end_of_read bytes of the file of @p fd can be read
    void read(const int fd, const off64_t end_of_read, const long tid) {
        const std::string &path = fd_table->path(fd);
        START_LOG(capio_tid(), "call(path=%s, end_of_read=%ld, tid=%ld)", path.c_str(), end_of_read,
                  tid);

        const auto known = available_read_cache.find(path);
        if (known != available_read_cache.end() &&
            (known->second == -1 || end_of_read <= known->second)) {
            return;
        }
        available_read_cache[path] = read_request_fs(fd, end_of_read, tid);
#ifdef SYS_statx
        // NFS may still have the old size cached, and would answer end of file
        struct statx fresh{};
        capio_syscall(SYS_statx, fd, "", AT_EMPTY_PATH | AT_STATX_FORCE_SYNC, STATX_SIZE, &fresh);
#endif
    }

    /// @brief Whether the server lets the kernel list the directory of @p fd (see getdents): it is
    /// kept as a file with nothing to wait for
    [[nodiscard]] bool isListedByKernel(const int fd) const {
        const auto known = available_read_cache.find(fd_table->path(fd));
        return known != available_read_cache.end() && known->second == -1;
    }

    void setListedByKernel(const int fd) { available_read_cache[fd_table->path(fd)] = -1; }
};

inline thread_local WriteCache *write_cache;
inline thread_local ReadCache *read_cache;
inline thread_local ConsentRequestCache *consent_request_cache;
inline thread_local ReadCacheFS *read_request_cache;

inline void flush_write_cache() { write_cache->flush(); }

#endif // CAPIO_SERVER_UTILS_CACHE

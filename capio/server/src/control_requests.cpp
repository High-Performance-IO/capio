#include "control/control_requests.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <limits>
#include <map>
#include <sstream>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>

#include "calf/StdOutLogger.h"
#include "calf/StlLogger.h"

#include "client-manager/client_manager.hpp"
#include "common/requests.hpp"
#include "control/json_writer.hpp"
#include "remote/backend.hpp"
#include "remote/home_node_service.hpp"
#include "storage/manager.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/fs_root.hpp"
#include "utils/runtime_configuration.hpp"
#include "utils/server_state.hpp"
#include "utils/thread_manager.hpp"

std::pair<std::string, std::string> ControlRequests::_splitWord(const std::string &text) {
    const auto start = text.find_first_not_of(' ');
    if (start == std::string::npos) {
        return {};
    }
    const auto end = text.find(' ', start);
    const auto word =
        text.substr(start, end == std::string::npos ? std::string::npos : end - start);
    if (end == std::string::npos) {
        return {word, {}};
    }
    const auto rest = text.find_first_not_of(' ', end);
    return {word, rest == std::string::npos ? std::string{} : text.substr(rest)};
}

long long ControlRequests::_toNumber(const std::string &text, const long long fallback) {
    if (text.empty()) {
        return fallback;
    }
    char *end         = nullptr;
    const long long n = std::strtoll(text.c_str(), &end, 10);
    return end != nullptr && *end == '\0' ? n : fallback;
}

ControlRequests::ControlRequests(ControlRelay &relay) : _relay(relay), _handlers(_buildTable()) {}

std::array<ControlRequests::Handler, CAPIO_CONTROL_NR_REQUESTS> ControlRequests::_buildTable() {
    std::array<Handler, CAPIO_CONTROL_NR_REQUESTS> table{};
    table[CAPIO_CONTROL_REQUEST_HELLO]   = &ControlRequests::hello;
    table[CAPIO_CONTROL_REQUEST_INFO]    = &ControlRequests::info;
    table[CAPIO_CONTROL_REQUEST_PEERS]   = &ControlRequests::peers;
    table[CAPIO_CONTROL_REQUEST_CLIENTS] = &ControlRequests::clients;
    table[CAPIO_CONTROL_REQUEST_FILES]   = &ControlRequests::files;
    table[CAPIO_CONTROL_REQUEST_WAITERS] = &ControlRequests::waiters;
    table[CAPIO_CONTROL_REQUEST_PING]    = &ControlRequests::ping;
    table[CAPIO_CONTROL_REQUEST_PROBE]   = &ControlRequests::probe;
    table[CAPIO_CONTROL_REQUEST_COMMIT]  = &ControlRequests::commit;
    table[CAPIO_CONTROL_REQUEST_RELEASE] = &ControlRequests::release;
    table[CAPIO_CONTROL_REQUEST_HISTORY] = &ControlRequests::history;
    table[CAPIO_CONTROL_REQUEST_CONFIG]  = &ControlRequests::config;
    table[CAPIO_CONTROL_REQUEST_READ]    = &ControlRequests::read;
    return table;
}

std::string ControlRequests::_node() {
    return backend == nullptr ? std::string{} : std::string(backend->get_node_name().c_str());
}

std::string ControlRequests::_ok(const std::function<void(JsonWriter &)> &data) {
    JsonWriter json;
    json.beginObject().key("ok").value(true).key("node").value(_node()).key("data");
    data(json);
    json.endObject();
    return json.str();
}

std::string ControlRequests::_error(const std::string &message) {
    JsonWriter json;
    json.beginObject()
        .key("ok")
        .value(false)
        .key("node")
        .value(_node())
        .key("error")
        .value(message)
        .endObject();
    return json.str();
}

std::string ControlRequests::execute(const std::string &request, const long payload) {
    START_LOG(gettid(), "call(request=%s, payload=%ld)", request.c_str(), payload);
    const auto [code_text, after_code] = _splitWord(request);
    const auto [target, args]          = _splitWord(after_code);
    const long long code               = _toNumber(code_text, -1);
    if (code < 0 || code >= CAPIO_CONTROL_NR_REQUESTS) {
        return _error("invalid request code: " + code_text);
    }
    if (!target.empty() && target != CAPIO_CONTROL_TARGET_SELF && target != _node()) {
        try {
            return _relay.ask(target, code_text + " " + CAPIO_CONTROL_TARGET_SELF + " " + args);
        } catch (const std::exception &error) {
            return _error(error.what());
        }
    }
    try {
        return (this->*_handlers[code])(Request{args, payload});
    } catch (const std::exception &error) {
        return _error(error.what());
    }
}

std::string ControlRequests::hello([[maybe_unused]] const Request &request) {
    return _ok([](JsonWriter &json) {
        json.beginObject()
            .key("protocol")
            .value(CAPIO_CONTROL_PROTOCOL_VERSION)
            .key("version")
            .value(CAPIO_VERSION)
            .endObject();
    });
}

std::string ControlRequests::info([[maybe_unused]] const Request &request) {
    const auto &config = RuntimeConfiguration::get();
    const auto uptime =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - _started).count();
    const size_t n_clients = client_manager == nullptr ? 0 : client_manager->clients().size();
    const size_t n_files   = storage_manager == nullptr ? 0 : storage_manager->getPaths().size();
    const auto threads     = thread_manager().running();
    const auto n_waiters   = std::count_if(threads.begin(), threads.end(), [](const auto &t) {
        return t.kind == ThreadManager::Kind::WAITER;
    });
    return _ok([&](JsonWriter &json) {
        json.beginObject()
            .key("version")
            .value(CAPIO_VERSION)
            .key("protocol")
            .value(CAPIO_CONTROL_PROTOCOL_VERSION)
            .key("pid")
            .value(static_cast<long long>(getpid()))
            .key("workflow")
            .value(CapioCLEngine::get().getWorkflowName())
            .key("backend")
            .value(config.getBackendName())
            .key("discovery")
            .value(config.getDiscoveryType())
            .key("root")
            .value(fs_root().known() ? fs_root().real("/").string() : std::string{})
            .key("uptime_s")
            .value(uptime)
            .key("clients")
            .value(static_cast<unsigned long>(n_clients))
            .key("files")
            .value(static_cast<unsigned long>(n_files))
            .key("waiters")
            .value(static_cast<long long>(n_waiters))
            .key("threads")
            .value(static_cast<unsigned long>(threads.size()))
            .endObject();
    });
}

std::string ControlRequests::peers([[maybe_unused]] const Request &request) {
    std::vector<std::string> nodes;
    std::string status, status_error;
    if (backend != nullptr) {
        for (const auto &node : backend->get_nodes()) {
            nodes.emplace_back(node.c_str()); // names may be padded with NULs
        }
        try {
            status = backend->status();
        } catch (const std::exception &error) {
            status_error = error.what();
        }
    }
    std::sort(nodes.begin(), nodes.end());
    nodes.erase(std::unique(nodes.begin(), nodes.end()), nodes.end());
    return _ok([&](JsonWriter &json) {
        json.beginObject().key("backend").value(RuntimeConfiguration::get().getBackendName());
        json.key("nodes").beginArray();
        for (const auto &node : nodes) {
            json.value(node);
        }
        json.endArray().key("status");
        if (status.empty()) {
            json.null();
        } else {
            json.raw(status); // the JSON of the network, as the backend reads it
        }
        if (!status_error.empty()) {
            json.key("status_error").value(status_error);
        }
        json.endObject();
    });
}

std::string ControlRequests::clients([[maybe_unused]] const Request &request) {
    const auto clients =
        client_manager == nullptr ? std::vector<ClientInfo>{} : client_manager->clients();
    return _ok([&](JsonWriter &json) {
        json.beginArray();
        for (const auto &client : clients) {
            json.beginObject()
                .key("tid")
                .value(static_cast<long long>(client.tid))
                .key("pid")
                .value(static_cast<long long>(client.pid))
                .key("app")
                .value(client.app_name)
                .key("variant")
                .value(_variantName(client.variant))
                .key("kind")
                .value(client.kind)
                .key("produced")
                .beginArray();
            for (const auto &file : client.produced) {
                json.value(file);
            }
            json.endArray().endObject();
        }
        json.endArray();
    });
}

std::string ControlRequests::files(const Request &request) {
    const std::string &prefix = request.args;
    std::vector<StorageManager::FileInfo> memory;
    bool truncated = false;
    if (storage_manager != nullptr) {
        std::tie(memory, truncated) =
            storage_manager->files(prefix, CAPIO_CONTROL_MAX_LISTED_FILES);
    }

    // The FS variant keeps the files on the file system, under the root: they are listed from it
    struct FsFile {
        std::string path;
        off64_t size;
        bool directory;
    };
    std::vector<FsFile> on_disk;
    if (fs_root().known()) {
        std::error_code error;
        const auto root = fs_root().real("/");
        for (auto it = std::filesystem::recursive_directory_iterator(
                 root, std::filesystem::directory_options::skip_permission_denied, error);
             !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error)) {
            const auto virtual_path = "/" + std::filesystem::relative(it->path(), root).string();
            if (virtual_path.compare(0, prefix.size(), prefix) != 0) {
                continue;
            }
            if (on_disk.size() >= CAPIO_CONTROL_MAX_LISTED_FILES) {
                truncated = true;
                break;
            }
            std::error_code ignored;
            const bool directory = it->is_directory(ignored);
            on_disk.push_back({virtual_path,
                               directory ? 0 : static_cast<off64_t>(it->file_size(ignored)),
                               directory});
        }
        std::sort(on_disk.begin(), on_disk.end(),
                  [](const FsFile &a, const FsFile &b) { return a.path < b.path; });
    }

    return _ok([&](JsonWriter &json) {
        json.beginObject().key("memory").beginArray();
        for (const auto &file : memory) {
            json.beginObject()
                .key("path")
                .value(file.path)
                .key("directory")
                .value(file.directory)
                .key("committed")
                .value(file.committed)
                .key("size")
                .value(static_cast<long long>(file.size))
                .key("stored")
                .value(static_cast<long long>(file.stored))
                .key("home");
            if (file.remote_home) {
                json.value(*file.remote_home);
            } else {
                json.value(_node());
            }
            json.key("open").beginArray();
            for (const auto &[tid, fd] : file.open) {
                json.beginObject().key("tid").value(tid).key("fd").value(fd).endObject();
            }
            json.endArray().endObject();
        }
        json.endArray().key("fs").beginArray();
        for (const auto &file : on_disk) {
            json.beginObject()
                .key("path")
                .value(file.path)
                .key("directory")
                .value(file.directory)
                .key("committed")
                .value(CapioCLEngine::get().isCommitted(file.path))
                .key("size")
                .value(static_cast<long long>(file.size))
                .endObject();
        }
        json.endArray().key("truncated").value(truncated).endObject();
    });
}

std::string ControlRequests::waiters([[maybe_unused]] const Request &request) {
    const auto threads = thread_manager().running();
    std::map<pid_t, std::string> apps;
    if (client_manager != nullptr) {
        for (const auto &client : client_manager->clients()) {
            apps.emplace(client.tid, client.app_name);
        }
    }
    const auto now = std::chrono::steady_clock::now();
    return _ok([&](JsonWriter &json) {
        json.beginArray();
        for (const auto &thread : threads) {
            json.beginObject()
                .key("id")
                .value(static_cast<unsigned long long>(thread.id))
                .key("kind")
                .value(thread.kind == ThreadManager::Kind::WAITER ? "waiter" : "task")
                .key("name")
                .value(thread.name)
                .key("seconds")
                .value(std::chrono::duration<double>(now - thread.since).count())
                .key("client")
                .value(static_cast<long long>(thread.client))
                .key("app");
            if (const auto app = apps.find(thread.client); app != apps.end()) {
                json.value(app->second);
            } else {
                json.null();
            }
            json.key("releasable")
                .value(thread.releasable)
                .key("released")
                .value(thread.released)
                .endObject();
        }
        json.endArray();
    });
}

double ControlRequests::_roundTrip(const std::string &node) {
    const auto start        = std::chrono::steady_clock::now();
    const std::string reply = _relay.ask(node, std::to_string(CAPIO_CONTROL_REQUEST_PING) + " " +
                                                   CAPIO_CONTROL_TARGET_SELF);
    const auto took         = std::chrono::steady_clock::now() - start;
    if (reply.find("\"ok\":true") == std::string::npos) {
        throw std::runtime_error(node + " did not answer the ping: " + reply);
    }
    return std::chrono::duration<double, std::micro>(took).count();
}

std::string ControlRequests::ping(const Request &request) {
    const auto [node, rounds_text] = _splitWord(request.args);
    if (node.empty() || node == _node()) {
        return _ok(
            [](JsonWriter &json) { json.beginObject().key("pong").value(true).endObject(); });
    }
    const long long rounds = std::clamp(_toNumber(rounds_text, 5), 1LL, 100LL);
    std::vector<double> times;
    for (long long i = 0; i < rounds; ++i) {
        times.push_back(_roundTrip(node));
    }
    std::sort(times.begin(), times.end());
    double sum = 0;
    for (const double t : times) {
        sum += t;
    }
    return _ok([&](JsonWriter &json) {
        json.beginObject()
            .key("to")
            .value(node)
            .key("rounds")
            .value(rounds)
            .key("rtt_us_min")
            .value(times.front())
            .key("rtt_us_median")
            .value(times[times.size() / 2])
            .key("rtt_us_avg")
            .value(sum / static_cast<double>(times.size()))
            .key("rtt_us_max")
            .value(times.back())
            .endObject();
    });
}

std::string ControlRequests::probe(const Request &request) {
    const auto [node, bytes_text] = _splitWord(request.args);
    if (node.empty()) {
        return _ok([&](JsonWriter &json) {
            json.beginObject().key("received").value(request.payload).endObject();
        });
    }
    if (node == _node()) {
        throw std::runtime_error("a server cannot probe the link to itself");
    }
    long long bytes = _toNumber(bytes_text, 4LL * 1024 * 1024);
    bytes           = std::clamp<long long>(bytes, 1, CAPIO_CONTROL_MAX_PROBE_SIZE);
    if (backend != nullptr) {
        bytes = std::min<long long>(bytes, backend->max_file_transfer_size());
    }
    const double rtt_us     = _roundTrip(node);
    const auto start        = std::chrono::steady_clock::now();
    const std::string reply = _relay.ask(
        node, std::to_string(CAPIO_CONTROL_REQUEST_PROBE) + " " + CAPIO_CONTROL_TARGET_SELF,
        static_cast<long>(bytes));
    const double seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    if (reply.find("\"received\":" + std::to_string(bytes)) == std::string::npos) {
        throw std::runtime_error(node + " did not receive the probe: " + reply);
    }
    // The transfer is the time of the probe less the round trip of its request and reply
    const double transfer = std::max(seconds - rtt_us / 1e6, 1e-9);
    return _ok([&](JsonWriter &json) {
        json.beginObject()
            .key("to")
            .value(node)
            .key("bytes")
            .value(bytes)
            .key("seconds")
            .value(seconds)
            .key("rtt_us")
            .value(rtt_us)
            .key("mbit_s")
            .value(static_cast<double>(bytes) * 8 / transfer / 1e6)
            .endObject();
    });
}

std::string ControlRequests::commit(const Request &request) {
    const std::string &path = request.args;
    if (path.empty() || path.front() != '/') {
        throw std::runtime_error("COMMIT needs the path of a file in CAPIO_DIR");
    }
    START_LOG(gettid(), "call(path=%s)", path.c_str());
    bool held = false;
    if (storage_manager != nullptr) {
        if (const auto c_file = storage_manager->tryGet(path)) {
            c_file->get().setCommitted(); // wakes the waiters of its commit and of its data
            held = true;
        }
    }
    // The FS variant, and the other servers, read the commit from CAPIO-CL
    CapioCLEngine::get().setCommitted(path);
    CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "control: %s committed by hand", path.c_str());
    return _ok([&](JsonWriter &json) {
        json.beginObject().key("path").value(path).key("held").value(held).endObject();
    });
}

std::string ControlRequests::release(const Request &request) {
    const long long id = _toNumber(request.args, 0);
    if (id <= 0) {
        throw std::runtime_error("RELEASE needs the id of a waiter");
    }
    switch (thread_manager().release(static_cast<std::uint64_t>(id))) {
    case ThreadManager::Release::RELEASED:
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "control: waiter %lld released by hand", id);
        return _ok(
            [&](JsonWriter &json) { json.beginObject().key("released").value(id).endObject(); });
    case ThreadManager::Release::NOT_FOUND:
        throw std::runtime_error("no waiter " + std::to_string(id) + ": it may have ended");
    case ThreadManager::Release::NOT_RELEASABLE:
        throw std::runtime_error("waiter " + std::to_string(id) +
                                 " cannot be released: it answers no client, or it was released");
    case ThreadManager::Release::ALREADY_ANSWERED:
        throw std::runtime_error("waiter " + std::to_string(id) + " already answered its client");
    }
    throw std::runtime_error("unknown result of release");
}

const char *ControlRequests::_variantName(const char variant) {
    if (variant == CAPIO_VARIANT_MEMORY) {
        return "memory";
    }
    return variant == CAPIO_VARIANT_FS ? "fs" : "unknown";
}

std::string ControlRequests::history([[maybe_unused]] const Request &request) {
    const auto entries =
        client_manager == nullptr ? std::vector<ClientHistoryEntry>{} : client_manager->history();
    const auto milliseconds = [](const std::chrono::system_clock::time_point time) {
        return static_cast<long long>(
            std::chrono::duration_cast<std::chrono::milliseconds>(time.time_since_epoch()).count());
    };
    return _ok([&](JsonWriter &json) {
        json.beginArray();
        for (const auto &entry : entries) {
            json.beginObject()
                .key("tid")
                .value(static_cast<long long>(entry.tid))
                .key("pid")
                .value(static_cast<long long>(entry.pid))
                .key("app")
                .value(entry.app_name)
                .key("variant")
                .value(_variantName(entry.variant))
                .key("kind")
                .value(entry.kind)
                .key("connected_ms")
                .value(milliseconds(entry.connected))
                .key("disconnected_ms");
            if (entry.disconnected) {
                json.value(milliseconds(*entry.disconnected));
            } else {
                json.null();
            }
            json.endObject();
        }
        json.endArray();
    });
}

std::string ControlRequests::config([[maybe_unused]] const Request &request) {
    return _ok([](JsonWriter &json) { json.raw(RuntimeConfiguration::get().json(true)); });
}

std::optional<StorageManager::FileBytes>
ControlRequests::_readFromDisk(const std::string &path, const off64_t offset, const off64_t count) {
    START_LOG(gettid(), "call(path=%s, offset=%ld, count=%ld)", path.c_str(), offset, count);
    if (!fs_root().known()) {
        return {};
    }
    // Neither ".." nor a symbolic link leads out of the root
    std::error_code error;
    const auto root = std::filesystem::canonical(fs_root().real("/"), error);
    const auto real = error ? root : std::filesystem::canonical(fs_root().real(path), error);
    if (error) {
        return {};
    }
    if (std::mismatch(root.begin(), root.end(), real.begin(), real.end()).first != root.end()) {
        throw std::runtime_error(path + " is outside CAPIO_DIR");
    }
    // O_NONBLOCK: the open of a FIFO would wait for its writer
    const int fd = open(real.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
    if (fd == -1) {
        throw std::runtime_error("cannot open " + path + ": " + strerror(errno));
    }
    struct stat status{};
    if (fstat(fd, &status) != 0 || !S_ISREG(status.st_mode)) {
        close(fd);
        throw std::runtime_error(path + " is not a regular file");
    }
    std::string data(static_cast<size_t>(count), '\0');
    const ssize_t n        = pread(fd, data.data(), data.size(), offset);
    const int read_failure = errno;
    close(fd);
    if (n < 0) {
        throw std::runtime_error("cannot read " + path + ": " + strerror(read_failure));
    }
    data.resize(static_cast<size_t>(n));
    StorageManager::FileBytes bytes{status.st_size, {}};
    if (n > 0) {
        bytes.pieces.emplace_back(offset, std::move(data));
    }
    return bytes;
}

std::string ControlRequests::read(const Request &request) {
    const auto [offset_text, after_offset] = _splitWord(request.args);
    const auto [count_text, path]          = _splitWord(after_offset);
    const long long offset                 = _toNumber(offset_text, -1);
    const long long wanted                 = _toNumber(count_text, -1);
    START_LOG(gettid(), "call(path=%s, offset=%lld, count=%lld)", path.c_str(), offset, wanted);
    if (offset < 0 || wanted <= 0 || path.empty() || path.front() != '/') {
        throw std::runtime_error(
            "READ needs an offset, a number of bytes, and the path of a file in CAPIO_DIR");
    }
    const long long count = std::min<long long>(wanted, CAPIO_CONTROL_MAX_READ_SIZE);
    if (offset > std::numeric_limits<off64_t>::max() - count) {
        throw std::runtime_error("the offset is too large");
    }
    auto bytes =
        storage_manager == nullptr ? std::nullopt : storage_manager->peek(path, offset, count);
    const bool in_memory = bytes.has_value();
    if (!in_memory) {
        bytes = _readFromDisk(path, offset, count);
    }
    if (!bytes) {
        throw std::runtime_error("this server does not hold " + path);
    }
    return _ok([&](JsonWriter &json) {
        json.beginObject()
            .key("path")
            .value(path)
            .key("held")
            .value(in_memory ? "memory" : "disk")
            .key("size")
            .value(static_cast<long long>(bytes->size))
            .key("offset")
            .value(offset)
            .key("count")
            .value(count)
            .key("pieces")
            .beginArray();
        for (const auto &[start, data] : bytes->pieces) {
            json.beginObject()
                .key("offset")
                .value(static_cast<long long>(start))
                .key("hex")
                .value(_toHex(data))
                .endObject();
        }
        json.endArray().endObject();
    });
}

std::string ControlRequests::_toHex(const std::string &bytes) {
    constexpr char digits[] = "0123456789abcdef";
    std::string hex;
    hex.reserve(bytes.size() * 2);
    for (const char c : bytes) {
        const auto byte = static_cast<unsigned char>(c);
        hex.push_back(digits[byte >> 4]);
        hex.push_back(digits[byte & 0xf]);
    }
    return hex;
}

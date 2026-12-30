/**
 * @file control_service.cpp
 * @brief Implementation of ControlService monitor connection handling and authentication.
 */
#include "control/service.hpp"

#include <arpa/inet.h>
#include <array>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <stdexcept>
#include <sys/socket.h>
#include <system_error>
#include <unistd.h>
#include <utility>

#include "calf/StdOutLogger.h"
#include "calf/StlLogger.h"

#include "common/control.hpp"
#include "control/dispatcher.hpp"
#include "control/serializer.hpp"
#include "remote/backend.hpp"
#include "utils/runtime_configuration.hpp"
#include "utils/server_state.hpp"

bool ControlService::_sameToken(const std::string &given, const std::string &token) {
    unsigned char difference = given.size() == token.size() ? 0 : 1;
    for (size_t i = 0; i < given.size(); ++i) {
        difference |= static_cast<unsigned char>(given[i] ^ token[i % token.size()]);
    }
    return difference == 0;
}

void ControlService::make() {
    if (!RuntimeConfiguration::get().getControlEnabled()) {
        return;
    }
    control_service = new ControlService(*backend, RuntimeConfiguration::get());
}

ControlService::ControlService(Backend &backend, const RuntimeConfiguration &configuration)
    : _token(configuration.getControlToken()), _tailnet_port(configuration.getControlTailnetPort()),
      _over_backend(backend.acceptsMonitors()), _in_network(backend.hasNetwork()),
      _backend(backend), _start_time(std::chrono::steady_clock::now()) {
    if ((_over_backend || _in_network) && _token.empty()) {
        throw std::runtime_error("the control service lets monitors in only with a token "
                                 "(capio.control.token or CAPIO_CONTROL_TOKEN)");
    }
}

ControlService::~ControlService() { stop(); }

void ControlService::setDispatcher(std::unique_ptr<ControlDispatcher> dispatcher) {
    _dispatcher = std::move(dispatcher);
}

void ControlService::start() {
    START_LOG(gettid(), "call()");
    if (_started) {
        return;
    }
    if (!_over_backend && !_in_network) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING,
                         "control: no monitor can connect to this server: it needs the 'mtcl' or "
                         "the 'tailnet' backend");
        return;
    }
    if (_in_network) {
        _tailnet_fd = _backend.listenService(_tailnet_port);
        if (_tailnet_fd < 0) {
            CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR,
                             "control: cannot listen on port %u of the tailnet "
                             "(capio.control.tailnet_port): no monitor can connect to this server",
                             _tailnet_port);
        }
    }
    if (_tailnet_fd >= 0) {
        if (pipe2(_wake, O_CLOEXEC) != 0) {
            CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR, "control: cannot create a pipe: %s",
                             strerror(errno));
            close(_tailnet_fd);
            _tailnet_fd = -1;
        } else {
            _acceptor = std::thread(&ControlService::_acceptLoop, this);
        }
    }
    _started = _over_backend || _tailnet_fd >= 0;
    if (_over_backend) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_INFO, "control service over the backend");
    }
    if (_tailnet_fd >= 0) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_INFO, "control service on tailnet port %u", _tailnet_port);
    }
}

void ControlService::stop() {
    if (_dispatcher != nullptr) {
        _dispatcher->relay().stop(); // no request waits for another server any more
    }
    if (!_started || _stopping.exchange(true)) {
        return;
    }
    START_LOG(gettid(), "call()");
    if (_wake[1] >= 0) {
        const char wake                     = 1;
        [[maybe_unused]] const auto written = write(_wake[1], &wake, 1);
    }
    if (_acceptor.joinable() && _acceptor.get_id() != std::this_thread::get_id()) {
        _acceptor.join();
    }
    for (int *fd : {&_tailnet_fd, &_wake[0], &_wake[1]}) {
        if (*fd >= 0) {
            close(*fd);
            *fd = -1;
        }
    }
    // The connections end when their reads fail; their threads are waited for, a little
    std::unique_lock lock(_mutex);
    for (const int fd : _connections) {
        shutdown(fd, SHUT_RDWR);
    }
    _ended.wait_for(lock, std::chrono::seconds(1), [this] { return _connections.empty(); });
}

void ControlService::_acceptLoop() {
    START_LOG(gettid(), "call()");
    while (!_stopping) {
        std::array<pollfd, 2> fds = {{{_wake[0], POLLIN, 0}, {_tailnet_fd, POLLIN, 0}}};
        if (poll(fds.data(), fds.size(), -1) < 0) {
            if (errno == EINTR) {
                continue;
            }
            CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR, "control: poll failed: %s", strerror(errno));
            return;
        }
        if (fds[0].revents != 0 || _stopping) {
            return;
        }
        if ((fds[1].revents & POLLIN) == 0) {
            continue;
        }
        if (const int fd = _backend.acceptService(_tailnet_fd); fd >= 0) {
            _adopt(fd);
        } else {
            LOG("accept failed: %s", strerror(errno));
        }
    }
}

int ControlService::connect() {
    START_LOG(gettid(), "call()");
    int fds[2];
    if (!_started || socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds) != 0) {
        return -1;
    }
    if (!_adopt(fds[0])) {
        close(fds[1]);
        return -1;
    }
    return fds[1];
}

bool ControlService::_adopt(const int fd) {
    START_LOG(gettid(), "call(fd=%d)", fd);
    // stop() sets _stopping before it takes the lock: no connection is added after it closed them
    const std::lock_guard lock(_mutex);
    if (_stopping || _connections.size() >= _MAX_CONNECTIONS) {
        LOG("stopping, or too many control connections: closing %d", fd);
        close(fd);
        return false;
    }
    try {
        std::thread(&ControlService::_serve, this, fd).detach();
    } catch (const std::system_error &) {
        close(fd);
        return false;
    }
    _connections.insert(fd); // _serve() takes the lock before it erases it
    return true;
}

void ControlService::_serve(const int fd) {
    START_LOG(gettid(), "call(fd=%d)", fd);
    const std::string node = _backend.get_node_name().c_str();
    bool authenticated     = false;
    std::string request;
    while (!_stopping && readFrame(fd, request, CAPIO_CONTROL_MAX_REQUEST_SIZE)) {
        const auto space = request.find(' ');
        const bool hello =
            request.compare(0, space, std::to_string(CAPIO_CONTROL_REQUEST_HELLO)) == 0;
        std::string reply;
        if (hello) {
            // "0 <target> <token>": the token is what follows the target
            const auto second = space == std::string::npos ? space : request.find(' ', space + 1);
            const auto token =
                second == std::string::npos ? std::string{} : request.substr(second + 1);
            const bool accepted = _sameToken(token, _token);
            authenticated |= accepted;
            if (accepted) {
                reply = ControlSerializer::hello(node);
            }
        }
        if (reply.empty()) {
            if (!authenticated) {
                writeFrame(fd, ControlSerializer::error(
                                   node, "send HELLO with the token of the server first"));
                break;
            }
            reply = _dispatcher == nullptr
                        ? ControlSerializer::error(
                              node, "the control service is not enabled on this server "
                                    "(capio.control.enabled)")
                        : _dispatcher->execute(request);
        }
        if (!writeFrame(fd, reply)) {
            break;
        }
    }
    const std::lock_guard lock(_mutex);
    _connections.erase(fd);
    close(fd); // under the lock: a new connection may get the same number
    _ended.notify_all();
}

bool ControlService::readFrame(const int fd, std::string &frame, const std::uint32_t max_size) {
    const auto read_all = [fd](char *data, size_t size) {
        while (size > 0) {
            const ssize_t got = read(fd, data, size);
            if (got < 0 && errno == EINTR) {
                continue;
            }
            if (got <= 0) {
                return false;
            }
            data += got;
            size -= static_cast<size_t>(got);
        }
        return true;
    };
    std::uint32_t length = 0;
    if (!read_all(reinterpret_cast<char *>(&length), sizeof(length))) {
        return false;
    }
    length = ntohl(length);
    if (length > max_size) {
        return false;
    }
    frame.resize(length);
    return read_all(frame.data(), length);
}

bool ControlService::writeFrame(const int fd, const std::string &frame) {
    if (frame.size() > CAPIO_CONTROL_MAX_FRAME_SIZE) {
        return false;
    }
    const std::uint32_t length = htonl(static_cast<std::uint32_t>(frame.size()));
    std::string bytes(reinterpret_cast<const char *>(&length), sizeof(length));
    bytes += frame;
    const char *data = bytes.data();
    size_t size      = bytes.size();
    while (size > 0) {
        // send() on a socket does not raise SIGPIPE; a tailnet connection is a socket too
        ssize_t sent = send(fd, data, size, MSG_NOSIGNAL);
        if (sent < 0 && errno == ENOTSOCK) {
            sent = write(fd, data, size);
        }
        if (sent < 0 && errno == EINTR) {
            continue;
        }
        if (sent <= 0) {
            return false;
        }
        data += sent;
        size -= static_cast<size_t>(sent);
    }
    return true;
}

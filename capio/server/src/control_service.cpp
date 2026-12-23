#include "control/control_service.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <stdexcept>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <vector>

#include "calf/StdOutLogger.h"
#include "calf/StlLogger.h"

#include "common/control.hpp"
#include "control/json_writer.hpp"
#include "remote/backend.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/runtime_configuration.hpp"
#include "utils/server_state.hpp"

void ControlService::make() { control_service = new ControlService(); }

ControlService::ControlService()
    : _token(RuntimeConfiguration::get().getControlToken()),
      _socket_path(RuntimeConfiguration::get().getControlSocket().empty()
                       ? "/tmp/capio_control_" + CapioCLEngine::get().getWorkflowName() + ".sock"
                       : RuntimeConfiguration::get().getControlSocket()),
      _address(RuntimeConfiguration::get().getControlAddress()),
      _tailnet_port(RuntimeConfiguration::get().getControlTailnetPort()),
      _relay(RuntimeConfiguration::get().getControlRelayTimeout()), _requests(_relay) {}

ControlService::~ControlService() { stop(); }

int ControlService::_listenUnix() {
    sockaddr_un address{};
    if (_socket_path.size() >= sizeof(address.sun_path)) {
        throw std::runtime_error("the control socket path is too long: " + _socket_path);
    }
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        throw std::runtime_error(std::string("cannot create the control socket: ") +
                                 strerror(errno));
    }
    address.sun_family = AF_UNIX;
    std::strncpy(address.sun_path, _socket_path.c_str(), sizeof(address.sun_path) - 1);
    // A socket left by a server of the workflow that did not exit cleanly: the canary of the
    // discovery already ensures that no other server of the workflow runs here
    unlink(_socket_path.c_str());
    if (bind(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0 ||
        chmod(_socket_path.c_str(), S_IRUSR | S_IWUSR) != 0 || listen(fd, 16) != 0) {
        const std::string error = strerror(errno);
        close(fd);
        throw std::runtime_error("cannot listen on " + _socket_path + ": " + error);
    }
    return fd;
}

int ControlService::_listenTcp() {
    const auto colon = _address.rfind(':');
    if (colon == std::string::npos) {
        throw std::runtime_error("capio.control.address is not host:port: " + _address);
    }
    std::string host       = _address.substr(0, colon);
    const std::string port = _address.substr(colon + 1);
    if (host.size() >= 2 && host.front() == '[' && host.back() == ']') {
        host = host.substr(1, host.size() - 2); // [::1]:port
    }
    addrinfo hints{};
    hints.ai_family   = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags    = AI_PASSIVE;
    addrinfo *found   = nullptr;
    if (const int error =
            getaddrinfo(host.empty() ? nullptr : host.c_str(), port.c_str(), &hints, &found);
        error != 0) {
        throw std::runtime_error("cannot resolve " + _address + ": " + gai_strerror(error));
    }
    int fd = -1;
    for (const addrinfo *candidate = found; candidate != nullptr; candidate = candidate->ai_next) {
        fd = socket(candidate->ai_family, candidate->ai_socktype | SOCK_CLOEXEC,
                    candidate->ai_protocol);
        if (fd < 0) {
            continue;
        }
        const int on = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
        if (bind(fd, candidate->ai_addr, candidate->ai_addrlen) == 0 && listen(fd, 16) == 0) {
            break;
        }
        close(fd);
        fd = -1;
    }
    freeaddrinfo(found);
    if (fd < 0) {
        throw std::runtime_error("cannot listen on " + _address);
    }
    sockaddr_storage bound{};
    socklen_t length = sizeof(bound);
    if (getsockname(fd, reinterpret_cast<sockaddr *>(&bound), &length) == 0) {
        _tcp_port =
            ntohs(bound.ss_family == AF_INET6 ? reinterpret_cast<sockaddr_in6 *>(&bound)->sin6_port
                                              : reinterpret_cast<sockaddr_in *>(&bound)->sin_port);
    }
    return fd;
}

void ControlService::start() {
    START_LOG(gettid(), "call()");
    if (_started) {
        return;
    }
    if ((!_address.empty() || _tailnet_port != 0) && _token.empty()) {
        throw std::runtime_error("the control service listens over TCP or the tailnet only with a "
                                 "token (capio.control.token or CAPIO_CONTROL_TOKEN)");
    }
    if (pipe2(_wake, O_CLOEXEC) != 0) {
        throw std::runtime_error(std::string("cannot create a pipe: ") + strerror(errno));
    }
    _unix_fd = _listenUnix();
    if (!_address.empty()) {
        _tcp_fd = _listenTcp();
    }
    if (_tailnet_port != 0) {
        _tailnet_fd = backend == nullptr ? -1 : backend->listenService(_tailnet_port);
        if (_tailnet_fd < 0) {
            CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING,
                             "control: the backend cannot listen on port %u of its network: "
                             "capio.control.tailnet_port needs the 'tailnet' backend",
                             _tailnet_port);
        }
    }
    _started  = true;
    _acceptor = std::thread(&ControlService::_acceptLoop, this);
    CALF_PRINT_COLOR(CALF_CLI_LEVEL_INFO, "control service on %s%s%s%s", _socket_path.c_str(),
                     _tcp_fd >= 0 ? (", tcp port " + std::to_string(_tcp_port)).c_str() : "",
                     _tailnet_fd >= 0 ? ", tailnet port " : "",
                     _tailnet_fd >= 0 ? std::to_string(_tailnet_port).c_str() : "");
}

void ControlService::stop() {
    if (!_started || _stopping.exchange(true)) {
        return;
    }
    START_LOG(gettid(), "call()");
    const char wake                     = 1;
    [[maybe_unused]] const auto written = write(_wake[1], &wake, 1);
    if (_acceptor.joinable() && _acceptor.get_id() != std::this_thread::get_id()) {
        _acceptor.join();
    }
    for (int *fd : {&_unix_fd, &_tcp_fd, &_tailnet_fd, &_wake[0], &_wake[1]}) {
        if (*fd >= 0) {
            close(*fd);
            *fd = -1;
        }
    }
    unlink(_socket_path.c_str());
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
        std::vector<pollfd> fds = {{_wake[0], POLLIN, 0}, {_unix_fd, POLLIN, 0}};
        if (_tcp_fd >= 0) {
            fds.push_back({_tcp_fd, POLLIN, 0});
        }
        if (_tailnet_fd >= 0) {
            fds.push_back({_tailnet_fd, POLLIN, 0});
        }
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
        for (size_t i = 1; i < fds.size(); ++i) {
            if ((fds[i].revents & POLLIN) == 0) {
                continue;
            }
            const bool tailnet     = fds[i].fd == _tailnet_fd;
            // Over the network the token is always asked for; on the socket, when there is one
            const bool needs_token = fds[i].fd != _unix_fd || !_token.empty();
            _accept(fds[i].fd, tailnet, needs_token);
        }
    }
}

void ControlService::_accept(const int listener, const bool tailnet, const bool needs_token) {
    START_LOG(gettid(), "call(listener=%d, tailnet=%s)", listener, tailnet ? "true" : "false");
    const int fd = tailnet ? backend->acceptService(listener)
                           : accept4(listener, nullptr, nullptr, SOCK_CLOEXEC);
    if (fd < 0) {
        LOG("accept failed: %s", strerror(errno));
        return;
    }
    {
        const std::lock_guard lock(_mutex);
        if (_connections.size() >= _MAX_CONNECTIONS) {
            LOG("too many control connections: closing %d", fd);
            close(fd);
            return;
        }
        _connections.insert(fd);
    }
    try {
        std::thread(&ControlService::_serve, this, fd, needs_token).detach();
    } catch (const std::system_error &) {
        const std::lock_guard lock(_mutex);
        _connections.erase(fd);
        close(fd);
    }
}

void ControlService::_serve(const int fd, const bool needs_token) {
    START_LOG(gettid(), "call(fd=%d, needs_token=%s)", fd, needs_token ? "true" : "false");
    bool authenticated = !needs_token;
    std::string request;
    while (!_stopping && readFrame(fd, request, _MAX_REQUEST_SIZE)) {
        const auto space = request.find(' ');
        const bool hello =
            request.compare(0, space, std::to_string(CAPIO_CONTROL_REQUEST_HELLO)) == 0;
        std::string reply;
        if (hello) {
            // "0 <target> <token>": the token is what follows the target
            const auto second = space == std::string::npos ? space : request.find(' ', space + 1);
            const auto token =
                second == std::string::npos ? std::string{} : request.substr(second + 1);
            const bool accepted = _token.empty() || token == _token;
            authenticated |= accepted;
            if (accepted) {
                reply = _requests.execute(std::to_string(CAPIO_CONTROL_REQUEST_HELLO) + " " +
                                          CAPIO_CONTROL_TARGET_SELF);
            }
        }
        if (reply.empty()) {
            if (!authenticated) {
                JsonWriter json;
                json.beginObject()
                    .key("ok")
                    .value(false)
                    .key("error")
                    .value("send HELLO with the token of the server first")
                    .endObject();
                writeFrame(fd, json.str());
                break;
            }
            reply = _requests.execute(request);
        }
        if (!writeFrame(fd, reply)) {
            break;
        }
    }
    close(fd);
    const std::lock_guard lock(_mutex);
    _connections.erase(fd);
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

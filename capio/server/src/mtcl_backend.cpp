/**
 * @file mtcl_backend.cpp
 * @brief `MTCLBackend` implementation and file-local peer connection and monitor bridge helpers.
 */
#include "common/control.hpp"
#include "control/service.hpp"
#include "remote/backend/mtcl.hpp"
#include "remote/discovery.hpp"
#include "remote/remote_replies.hpp"
#include "remote/wire_frame.hpp"
#include "utils/common.hpp"
#include "utils/runtime_configuration.hpp"

#include "utils/server_state.hpp"
#include <algorithm>
#include <arpa/inet.h>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mtcl.hpp>
#include <stdexcept>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

/** @brief Cap on `MTCL::Manager::getNext()` sleep timeout (in microseconds) while a monitor awaits
 * a reply from `ControlService` on another thread. */
constexpr int MTCL_MONITOR_POLL_INTERVAL = 1000;

/**
 * @brief Owns an MTCL peer connection and buffers for in-flight asynchronous sends.
 *
 * Sent frames remain owned by the connection until `MTCL::test()` reports completion.
 */
class MTCLConnection {

    /// @brief One in-flight asynchronous MTCL send and its retained wire buffer.
    struct PendingSend {
        std::vector<unsigned char> frame; ///< Serialized frame kept alive until send finishes.
        MTCL::Request request;            ///< MTCL asynchronous request handle.
    };

    MTCL::HandleUser handle;                ///< Underlying MTCL connection handle.
    std::mutex send_lock;                   ///< Serializes sends and completion checks.
    std::vector<PendingSend> pending_sends; ///< In-flight asynchronous sends awaiting completion.

    /**
     * @brief Remove finished sends and detect short writes while caller holds `send_lock`.
     * @return `false` if a completed send transferred fewer/more bytes than `frame.size()`.
     */
    bool _cleanup_completed_sends() {
        for (auto send = pending_sends.begin(); send != pending_sends.end();) {
            if (!MTCL::test(send->request)) {
                ++send;
            } else if (send->request.count() != static_cast<ssize_t>(send->frame.size())) {
                return false;
            } else {
                send = pending_sends.erase(send);
            }
        }
        return true;
    }

  public:
    /**
     * @brief Takes ownership of an established MTCL handle.
     * @param connection_handle Handle connected to a remote CAPIO server.
     */
    explicit MTCLConnection(MTCL::HandleUser connection_handle)
        : handle(std::move(connection_handle)) {}

    /** @brief Cancels pending sends and closes the connection. */
    ~MTCLConnection() {
        pending_sends.clear();
        handle.close();
    }

    /** The connection is the unique owner of its MTCL handle and pending sends. */
    MTCLConnection(const MTCLConnection &)            = delete;
    /** The connection cannot be copied because its handle, mutex, and sends have unique ownership.
     */
    MTCLConnection &operator=(const MTCLConnection &) = delete;

    /** @brief Returns receive-side ownership of the handle to MTCL. */
    void yield() { handle.yield(); }

    /**
     * @brief Starts an asynchronous send of a complete message frame.
     * @param message Frame retained until the send completes.
     * @return true if MTCL accepted the send, false if the connection failed.
     */
    bool send(std::vector<unsigned char> message) {
        const std::lock_guard lock(send_lock);
        if (!_cleanup_completed_sends()) {
            return false;
        }

        // NOTE: MTCL requires the message buffer and request to remain alive until the send
        // completes. also, the isend is async so a reference needs to keep existing
        pending_sends.push_back({std::move(message), {}});
        auto &[frame, request] = pending_sends.back();
        if (handle.isend(frame.data(), frame.size(), request) < 0) {
            pending_sends.pop_back();
            return false;
        }
        return true;
    }

    /**
     * @brief Releases buffers for completed sends.
     * @return false if a completed send transferred an unexpected number of bytes.
     *
     * Periodic cleanup is required because MTCL sends are asynchronous and their buffers cannot
     * be released when send() returns.
     */
    bool cleanup_completed_sends() {
        const std::lock_guard lock(send_lock);
        return _cleanup_completed_sends();
    }

    /**
     * @brief Check whether any asynchronous MTCL send is still pending completion.
     * @return `true` if at least one send request has not yet completed.
     */
    bool sending() {
        const std::lock_guard lock(send_lock);
        return !pending_sends.empty();
    }
};

/**
 * @brief A monitor (capio-tools) that is connected over MTCL.
 *
 * It carries the messages of the monitor to a connection of the control service, and the replies
 * back. The service checks the token, and runs each request on a thread that is not the listening
 * one, which delivers the replies of the other servers. No operation here waits, as they run on the
 * listening thread.
 */
class MTCLMonitor {
    MTCLConnection _connection; ///< the monitor
    const int _service;         ///< the connection to the control service, closed at the end
    std::string _received;      ///< what the service sent and is not a whole frame yet
    unsigned long _waiting = 0; ///< how many requests have no reply yet

    /// The most reads of one call to forwardReplies(), so that the servers are not kept waiting
    static constexpr int _MAX_READS = 16;

  public:
    /// @brief Construct a bridge between an MTCL monitor handle and a `ControlService` socket.
    /// @param handle Accepted MTCL handle for the monitor.
    /// @param service Local socket descriptor returned by `ControlService::connect()`.
    MTCLMonitor(MTCL::HandleUser handle, const int service)
        : _connection(std::move(handle)), _service(service) {}

    /// @brief Close the local control-service socket and tear down the MTCL connection.
    ~MTCLMonitor() { close(_service); }

    /// @brief Non-copyable because it owns a socket descriptor and an `MTCLConnection`.
    MTCLMonitor(const MTCLMonitor &)            = delete;
    /// @brief Non-assignable because it owns a socket descriptor and an `MTCLConnection`.
    MTCLMonitor &operator=(const MTCLMonitor &) = delete;

    /** @brief Returns receive-side ownership of the handle to MTCL. */
    void yield() { _connection.yield(); }

    /// @brief Releases buffers for completed sends. @return false if a send failed
    bool cleanupCompletedSends() { return _connection.cleanup_completed_sends(); }

    /// @return whether the monitor still waits for a reply, or for the rest of one
    bool isWaiting() { return _waiting > 0 || _connection.sending(); }

    /**
     * @brief Give a request to the control service
     * @param request the bytes of the request
     * @return false if the service ended the connection, or the monitor sends more than it reads
     */
    bool forwardRequest(const std::string &request) {
        ++_waiting;
        const std::uint32_t length = htonl(static_cast<std::uint32_t>(request.size()));
        std::string frame(reinterpret_cast<const char *>(&length), sizeof(length));
        frame += request;
        return ::send(_service, frame.data(), frame.size(), MSG_DONTWAIT | MSG_NOSIGNAL) ==
               static_cast<ssize_t>(frame.size());
    }

    /**
     * @brief Send the monitor the replies that the control service gave
     * @return false if the service ended the connection, or the monitor is gone
     */
    bool forwardReplies() {
        std::array<char, 64 * 1024> buffer;
        for (int reads = 0; reads < _MAX_READS; ++reads) {
            const ssize_t got = recv(_service, buffer.data(), buffer.size(), MSG_DONTWAIT);
            if (got < 0) {
                return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
            }
            if (got == 0) {
                return false;
            }
            _received.append(buffer.data(), static_cast<size_t>(got));
            std::uint32_t length = 0;
            while (_received.size() >= sizeof(length)) {
                std::memcpy(&length, _received.data(), sizeof(length));
                const size_t end = sizeof(length) + ntohl(length);
                if (_received.size() < end) {
                    break;
                }
                if (!_connection.send({_received.begin() + sizeof(length),
                                       _received.begin() + static_cast<std::ptrdiff_t>(end)})) {
                    return false;
                }
                _received.erase(0, end);
                _waiting -= _waiting > 0 ? 1 : 0;
            }
        }
        return true;
    }
};

/**
 * @brief Receive one blocking MTCL message and verify that it fills @p size bytes exactly.
 * @param handle Active MTCL handle to read from.
 * @param data Writable destination buffer.
 * @param size Exact number of bytes expected.
 * @return `true` only when all @p size bytes were received.
 */
static bool receive_message(MTCL::HandleUser &handle, void *data, size_t size) {
    return handle.receive(data, size) == static_cast<ssize_t>(size);
}

/**
 * @brief Drain a malformed queued MTCL message before removing its connection.
 * @param handle MTCL handle with an invalid pending message.
 */
static void discard_message(MTCL::HandleUser &handle) {
    char byte = 0;
    if (MTCL::Request request; handle.ireceive(&byte, sizeof(byte), request) == 0) {
        [[maybe_unused]] const auto r = request.wait();
    }
}

void MTCLBackend::progress_sends() {
    const std::shared_lock connections_lock(open_connections_lock);
    for (auto &[hostname, connection] : open_connections) {
        // A failed send is reported again by the next cleanup_completed_sends(), which removes
        // the connection; removing it here could free the handle being received on.
        [[maybe_unused]] const bool ok = connection->cleanup_completed_sends();
    }
    for (auto &[name, monitor] : monitors) {
        [[maybe_unused]] const bool ok = monitor->cleanupCompletedSends();
    }
}

bool MTCLBackend::receive_frame(MTCL::HandleUser &handle, void *data, size_t size) {
    START_LOG(gettid(), "call(size=%zu)", size);
    MTCL::Request request;
    if (handle.ireceive(data, size, request) < 0) {
        return false;
    }
    while (!MTCL::test(request)) {
        if (!continue_execution) {
            return false;
        }
        progress_sends();
        std::this_thread::yield();
    }
    return request.count() == static_cast<ssize_t>(size);
}

RemoteRequest MTCLBackend::read_next_request() {
    START_LOG(gettid(), "call()");
    // A valid READ_REPLY consumes this before asking for another request.
    if (pending_file) {
        LOG("Discarding unread MTCL file payload from %s", pending_file->source.c_str());
    }
    pending_file.reset();
    while (continue_execution) {
        cleanup_completed_sends();
        report_lost();
        const int sleep_time = serve_monitors()
                                   ? std::min(thread_sleep_times, MTCL_MONITOR_POLL_INTERVAL)
                                   : thread_sleep_times;
        auto handle          = MTCL::Manager::getNext(std::chrono::microseconds(sleep_time));
        if (!handle.isValid()) {
            continue;
        }
        if (handle.isNewConnection()) {
            accept_connection(std::move(handle));
            continue;
        }

        const std::string remote_hostname = handle.getName();
        if (const auto monitor = monitors.find(remote_hostname); monitor != monitors.end()) {
            if (!receive_from_monitor(handle, *monitor->second)) {
                monitors.erase(monitor);
            }
            continue;
        }
        size_t available = 0;
        if (handle.probe(available) <= 0) {
            LOG("Failed to probe MTCL connection from %s", remote_hostname.c_str());
            remove_connection(remote_hostname);
            continue;
        }

        if (available < WireFrame::header_size || available > WireFrame::max_frame_size) {
            LOG("Rejecting MTCL frame from %s: size %zu is outside [%zu, %zu]",
                remote_hostname.c_str(), available, WireFrame::header_size,
                WireFrame::max_frame_size);
            discard_message(handle);
            remove_connection(remote_hostname);
            continue;
        }

        std::vector<unsigned char> frame(available);
        if (!receive_frame(handle, frame.data(), frame.size())) {
            LOG("Failed to receive %zu-byte MTCL frame from %s", available,
                remote_hostname.c_str());
            remove_connection(remote_hostname);
            continue;
        }

        const auto header = WireFrame::read_header(frame.data(), frame.size());
        if (!header) {
            remove_connection(remote_hostname);
            continue;
        }
        const auto type             = static_cast<WireFrame::Type>(header->type);
        const uint64_t request_size = header->request_size;
        const uint64_t file_size    = header->file_size;

        if (type != WireFrame::Type::request && type != WireFrame::Type::request_with_file) {
            LOG("Rejecting MTCL frame from %s: invalid message type %u", remote_hostname.c_str(),
                static_cast<unsigned int>(header->type));
            remove_connection(remote_hostname);
            continue;
        }

        if (request_size == 0 || request_size > CAPIO_SERVER_REQUEST_MAX_SIZE) {
            LOG("Rejecting MTCL frame from %s: request size %llu is outside [1, %zu]",
                remote_hostname.c_str(), static_cast<unsigned long long>(request_size),
                static_cast<size_t>(CAPIO_SERVER_REQUEST_MAX_SIZE));
            remove_connection(remote_hostname);
            continue;
        }

        if (file_size > WireFrame::max_file_transfer_size) {
            LOG("Rejecting MTCL frame from %s: file size %llu exceeds maximum %llu",
                remote_hostname.c_str(), static_cast<unsigned long long>(file_size),
                static_cast<unsigned long long>(WireFrame::max_file_transfer_size));
            remove_connection(remote_hostname);
            continue;
        }

        const bool expects_file = type == WireFrame::Type::request_with_file;
        const bool has_file     = file_size != 0;
        if (expects_file != has_file) {
            LOG("Rejecting MTCL frame from %s: message type %u does not match file size %llu",
                remote_hostname.c_str(), static_cast<unsigned int>(header->type),
                static_cast<unsigned long long>(file_size));
            remove_connection(remote_hostname);
            continue;
        }

        if (request_size + file_size != available - WireFrame::header_size) {
            LOG("Rejecting MTCL frame from %s: declared payload %llu does not match actual %zu",
                remote_hostname.c_str(), static_cast<unsigned long long>(request_size + file_size),
                available - WireFrame::header_size);
            remove_connection(remote_hostname);
            continue;
        }

        auto decoded = WireFrame::decode(std::move(frame));
        if (!decoded) {
            remove_connection(remote_hostname);
            continue;
        }
        std::string request = decoded->request();
        if (expects_file) {
            pending_file.emplace(PendingFile{remote_hostname, std::move(*decoded)});
        }

        handle.yield();
        return {std::move(request), remote_hostname};
    }
    return {std::string{}, std::string{}};
}

void MTCLBackend::accept_connection(MTCL::HandleUser handle) {
    START_LOG(gettid(), "call()");
    size_t hostname_size = 0;
    if (!receive_message(handle, &hostname_size, sizeof(hostname_size)) || hostname_size == 0 ||
        hostname_size > HOST_NAME_MAX) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR,
                         "Rejecting incoming MTCL connection: invalid hostname size %zu",
                         hostname_size);
        LOG("Rejecting incoming MTCL connection: invalid hostname size %zu", hostname_size);
        handle.close();
        return;
    }

    std::string remote_hostname(hostname_size, '\0');
    if (!receive_message(handle, remote_hostname.data(), remote_hostname.size())) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR,
                         "Rejecting incoming MTCL connection: failed to receive hostname");
        LOG("Rejecting incoming MTCL connection: failed to receive hostname");
        handle.close();
        return;
    }

    handle.setName(remote_hostname);
    if (remote_hostname.rfind(CAPIO_CONTROL_MTCL_PREFIX, 0) == 0) {
        accept_monitor(std::move(handle), remote_hostname);
        return;
    }
    const std::unique_lock lock(open_connections_lock);
    if (open_connections.count(remote_hostname) != 0) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR, "Rejecting duplicate MTCL connection from %s",
                         remote_hostname.c_str());
        LOG("Rejecting duplicate MTCL connection from %s", remote_hostname.c_str());
        handle.close();
        return;
    }
    auto connection = std::make_unique<MTCLConnection>(std::move(handle));
    connection->yield();
    open_connections.emplace(remote_hostname, std::move(connection));
    CALF_PRINT_COLOR(CALF_CLI_LEVEL_INFO, "Connected to %s:%s:%s (incoming)", used_protocol.c_str(),
                     remote_hostname.c_str(), own_port.c_str());
    LOG("Connected to %s:%s:%s (incoming)", used_protocol.c_str(), remote_hostname.c_str(),
        own_port.c_str());
}

void MTCLBackend::accept_monitor(MTCL::HandleUser handle, const std::string &name) {
    START_LOG(gettid(), "call(name=%s)", name.c_str());
    const bool known  = monitors.count(name) != 0;
    const int service = known || control_service == nullptr ? -1 : control_service->connect();
    if (service < 0) {
        LOG("Rejecting monitor %s: %s", name.c_str(),
            known ? "its name is taken" : "the control service does not let it in");
        handle.close();
        return;
    }
    auto monitor = std::make_unique<MTCLMonitor>(std::move(handle), service);
    monitor->yield();
    monitors.emplace(name, std::move(monitor));
    LOG("Connected to monitor %s", name.c_str());
}

bool MTCLBackend::receive_from_monitor(MTCL::HandleUser &handle, MTCLMonitor &monitor) {
    START_LOG(gettid(), "call()");
    size_t available = 0;
    if (handle.probe(available) <= 0) {
        return false;
    }
    if (available > CAPIO_CONTROL_MAX_REQUEST_SIZE) {
        LOG("Rejecting a request of %zu bytes of a monitor", available);
        discard_message(handle);
        return false;
    }
    std::string request(available, '\0');
    if (!receive_frame(handle, request.data(), request.size()) ||
        !monitor.forwardRequest(request)) {
        return false;
    }
    handle.yield();
    return true;
}

bool MTCLBackend::serve_monitors() {
    bool waiting = false;
    for (auto monitor = monitors.begin(); monitor != monitors.end();) {
        const bool connected =
            monitor->second->forwardReplies() && monitor->second->cleanupCompletedSends();
        waiting |= connected && monitor->second->isWaiting();
        monitor = connected ? std::next(monitor) : monitors.erase(monitor);
    }
    return waiting;
}

size_t MTCLBackend::_validateRequest(const char *message, const int message_len,
                                     const char *error_message) const {
    if (message == nullptr || message_len <= 0 ||
        static_cast<size_t>(message_len) > CAPIO_SERVER_REQUEST_MAX_SIZE) {
        throw std::invalid_argument(error_message);
    }
    return static_cast<size_t>(message_len);
}

size_t MTCLBackend::_validateFile(const char *message, const int message_len, const char *shm,
                                  const long int nbytes) const {
    const size_t request_size =
        _validateRequest(message, message_len, "Invalid MTCL request or file buffer");
    if (nbytes < 0 || static_cast<uint64_t>(nbytes) > WireFrame::max_file_transfer_size ||
        (nbytes != 0 && shm == nullptr)) {
        throw std::invalid_argument("Invalid MTCL request or file buffer");
    }
    return request_size;
}

void MTCLBackend::send_frame(std::vector<unsigned char> frame, const std::string &target) {
    bool failed = false;
    {
        const std::shared_lock connections_lock(open_connections_lock);
        const auto found = open_connections.find(target);
        if (found == open_connections.end()) {
            CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "MTCL connection to %s is not available",
                             target.c_str());
            return;
        }
        auto &connection = *found->second;
        failed           = !connection.send(std::move(frame));
    }
    if (failed) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "MTCL connection to %s failed", target.c_str());
        remove_connection(target);
    }
}

void MTCLBackend::cleanup_completed_sends() {
    // Collect failed hostnames under a shared lock first to avoid an unsafe lock upgrade.
    std::vector<std::string> failed;
    {
        const std::shared_lock connections_lock(open_connections_lock);
        for (auto &[hostname, connection] : open_connections) {
            if (!connection->cleanup_completed_sends()) {
                failed.emplace_back(hostname);
            }
        }
    }
    for (const auto &hostname : failed) {
        remove_connection(hostname);
    }
}

void MTCLBackend::remove_connection(const std::string &hostname) {
    const std::unique_lock lock(open_connections_lock);
    const auto connection = open_connections.find(hostname);
    if (connection == open_connections.end()) {
        return;
    }
    open_connections.erase(connection);
    lost.push_back(hostname);
}

void MTCLBackend::report_lost() {
    std::vector<std::string> gone;
    {
        const std::unique_lock lock(open_connections_lock);
        gone.swap(lost);
    }
    for (const auto &hostname : gone) {
        remote_replies->serverLost(hostname);
    }
}

std::string make_advertisement_token(const std::string &proto, const std::string &port,
                                     const std::string &hostname) {
    const char *host = std::getenv("CAPIO_MTCL_ADVERTISE_HOST");
    if (host == nullptr || *host == '\0') {
        return proto + ":" + hostname + ":" + port;
    }
    return proto + ":" + host + ":" + port + "|" + hostname;
}

void MTCLBackend::make(const RuntimeConfiguration &configuration) {
    backend = new MTCLBackend(configuration.getMtclProtocol(),
                              std::to_string(configuration.getMtclPort()),
                              configuration.getMtclPollInterval());
}

MTCLBackend::MTCLBackend(const std::string &proto, const std::string &port, const int sleep_time)
    : Backend(HOST_NAME_MAX), thread_sleep_times(sleep_time),
      listen_token(proto + ":0.0.0.0:" + port),
      advertisement_token(make_advertisement_token(proto, port, node_name)), own_port(port),
      used_protocol(proto) {
    MTCL::Manager::init("server-" + node_name);
    // A server that cannot listen (e.g. the port is taken by another server on this node) must
    // not run: peers would connect to whichever process owns the port.
    if (MTCL::Manager::listen(listen_token) < 0) {
        const int error = errno;
        MTCL::Manager::finalize();
        throw std::runtime_error("MTCL backend cannot listen on " + listen_token + ": " +
                                 std::strerror(error));
    }
    CALF_PRINT_COLOR(CALF_CLI_LEVEL_INFO, "MTCL backend listening on %s", listen_token.c_str());
}

MTCLBackend::~MTCLBackend() {
    continue_execution = false;
    monitors.clear();
    {
        // Destroy all connections before Manager::finalize() invalidates MTCL resources.
        const std::unique_lock lock(open_connections_lock);
        open_connections.clear();
    }
    MTCL::Manager::finalize();
}

void MTCLBackend::handshake_servers() {
    discovery_service->start(advertisement_token, std::max(1, thread_sleep_times / 1000));
}

bool MTCLBackend::interrupt() {
    continue_execution = false;
    return true;
}

bool MTCLBackend::isConnected(const std::string &server) {
    const std::shared_lock lock(open_connections_lock);
    return server == node_name || open_connections.count(server) != 0;
}

const std::set<std::string> MTCLBackend::get_nodes() {
    std::set nodes{node_name};
    const std::shared_lock lock(open_connections_lock);
    for (const auto &[hostname, connection] : open_connections) {
        nodes.insert(hostname);
    }
    return nodes;
}

void MTCLBackend::send_request(const char *message, const int message_len,
                               const std::string &target) {
    const size_t request_size = _validateRequest(message, message_len, "Invalid MTCL request");
    send_frame(WireFrame::encode(WireFrame::Type::request, message, request_size, nullptr, 0),
               target);
}

void MTCLBackend::send_file(const char *message, const int message_len, char *shm,
                            const long int nbytes, const std::string &target) {
    const size_t request_size = _validateFile(message, message_len, shm, nbytes);
    send_frame(WireFrame::encode(
                   nbytes == 0 ? WireFrame::Type::request : WireFrame::Type::request_with_file,
                   message, request_size, nbytes == 0 ? nullptr : shm, static_cast<size_t>(nbytes)),
               target);
}

long int MTCLBackend::max_file_transfer_size() const {
    return static_cast<long int>(WireFrame::max_file_transfer_size);
}

bool MTCLBackend::_pendingFileMatches(const std::string &source, const size_t file_size) const {
    return pending_file && pending_file->source == source &&
           pending_file->frame.file_size() == file_size;
}

void MTCLBackend::_copyPendingFile(char *shm) {
    std::memcpy(shm, pending_file->frame.file_data(), pending_file->frame.file_size());
    pending_file.reset();
}

void MTCLBackend::recv_file(char *shm, const long int bytes_expected, const std::string &source) {
    if (shm == nullptr || bytes_expected < 0) {
        throw std::invalid_argument("Invalid MTCL destination buffer");
    }
    if (!_pendingFileMatches(source, static_cast<size_t>(bytes_expected))) {
        throw std::runtime_error("MTCL file does not match the pending request");
    }
    _copyPendingFile(shm);
}

void MTCLBackend::connect_to(const std::string &advertised_token) {
    // "PROTO:host:port", or "PROTO:address:port|hostname" (see make_advertisement_token)
    const auto bar                 = advertised_token.find('|');
    const std::string target_token = advertised_token.substr(0, bar);
    const auto first_colon         = target_token.find(':');
    const auto last_colon          = target_token.rfind(':');
    if (first_colon == std::string::npos || first_colon == last_colon) {
        return;
    }
    const std::string remote_hostname =
        bar != std::string::npos
            ? advertised_token.substr(bar + 1)
            : target_token.substr(first_colon + 1, last_colon - first_colon - 1);
    if (remote_hostname.empty() || node_name >= remote_hostname) {
        return;
    }
    {
        const std::shared_lock lock(open_connections_lock);
        if (open_connections.count(remote_hostname) != 0) {
            return;
        }
    }

    auto handle = MTCL::Manager::connect(target_token);
    if (!handle.isValid()) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "Unable to connect to %s", target_token.c_str());
        return;
    }
    const size_t hostname_size = node_name.size();
    if (handle.send(&hostname_size, sizeof(hostname_size)) !=
            static_cast<ssize_t>(sizeof(hostname_size)) ||
        handle.send(node_name.data(), hostname_size) != static_cast<ssize_t>(hostname_size)) {
        handle.close();
        return;
    }

    handle.setName(remote_hostname);
    const std::unique_lock lock(open_connections_lock);
    if (open_connections.count(remote_hostname) != 0) {
        handle.close();
        return;
    }
    auto connection = std::make_unique<MTCLConnection>(std::move(handle));
    connection->yield();
    open_connections.emplace(remote_hostname, std::move(connection));
    CALF_PRINT_COLOR(CALF_CLI_LEVEL_INFO, "Connected to %s (node %s)", target_token.c_str(),
                     remote_hostname.c_str());
}

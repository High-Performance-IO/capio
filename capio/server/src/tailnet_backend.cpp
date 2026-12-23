#include "remote/backend/tailnet.hpp"
#include "remote/discovery.hpp"
#include "remote/remote_replies.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/common.hpp"
#include "utils/server_state.hpp"
#include "utils/thread_manager.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <climits>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <system_error>

#include <fcntl.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <unistd.h>

/**
 * Tailnet message layout, the one of the MTCL backend plus a hello frame:
 *
 * +----------+---------------------+------------------+-----------------+----------------+
 * | type     | request size (BE)   | file size (BE)   | request bytes   | file bytes     |
 * +----------+---------------------+------------------+-----------------+----------------+
 * | 1 byte   | 8 bytes             | 8 bytes          | request size    | file size      |
 * +----------+---------------------+------------------+-----------------+----------------+
 *
 * Types: 1 request, 2 request with file, 3 hello, 4 heartbeat. A hello is the first frame that each
 * side sends on a connection: its request bytes are the CAPIO node name of the sender, a NUL, and
 * the name of its workflow, as a tailnet may have the servers of several. A heartbeat is a header
 * alone, with both sizes 0: it only tells that the sender is there.
 */
namespace {
constexpr size_t HEADER_SIZE = 17;

/// How often the discovery looks for new servers
constexpr unsigned int DISCOVERY_INTERVAL_MS = 1000;

/// A host that was not seen online for this long is treated as a new one, see must_knock()
constexpr std::chrono::seconds KNOCK_FORGET{10};

/// Longest hello: a node name, a NUL, and the name of a workflow, which also names files
constexpr size_t MAX_HELLO_SIZE = HOST_NAME_MAX + 1 + NAME_MAX;

/// Maximum file payload of one frame: 4GB, as for the MTCL backend
constexpr std::uint64_t MAX_FILE_TRANSFER_SIZE = 4ULL * 1024 * 1024 * 1024;

constexpr unsigned char TYPE_REQUEST           = 1;
constexpr unsigned char TYPE_REQUEST_WITH_FILE = 2;
constexpr unsigned char TYPE_HELLO             = 3;
constexpr unsigned char TYPE_HEARTBEAT         = 4;

/// Longest wait for something to happen, so that a shutdown is noticed
constexpr int POLL_TIMEOUT_MS = 200;

void write_u64(unsigned char *destination, uint64_t value) {
    for (int i = 7; i >= 0; --i) {
        destination[i] = static_cast<unsigned char>(value);
        value >>= 8;
    }
}

uint64_t read_u64(const unsigned char *source) {
    uint64_t value = 0;
    for (int i = 0; i < 8; ++i) {
        value = (value << 8) | source[i];
    }
    return value;
}

std::vector<unsigned char> make_frame(unsigned char type, const char *message, size_t message_len,
                                      const char *file, size_t file_len) {
    std::vector<unsigned char> frame(HEADER_SIZE + message_len + file_len);
    frame[0] = type;
    write_u64(frame.data() + 1, message_len);
    write_u64(frame.data() + 9, file_len);
    if (message_len != 0) {
        std::memcpy(frame.data() + HEADER_SIZE, message, message_len);
    }
    if (file_len != 0) {
        std::memcpy(frame.data() + HEADER_SIZE + message_len, file, file_len);
    }
    return frame;
}

void set_non_blocking(int fd) {
    const int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

/// A connection of libtailscale is a socketpair, but a pipe would work as well
ssize_t write_no_signal(int fd, const unsigned char *data, size_t size) {
    ssize_t written = send(fd, data, size, MSG_NOSIGNAL);
    if (written < 0 && errno == ENOTSOCK) {
        written = write(fd, data, size);
    }
    return written;
}
} // namespace

std::string tailnet_hostname_from(const std::string &host_name) {
    std::string label = host_name.substr(0, host_name.find('.'));
    for (auto &c : label) {
        c = std::isalnum(static_cast<unsigned char>(c))
                ? static_cast<char>(std::tolower(static_cast<unsigned char>(c)))
                : '-';
    }
    label.resize(std::min<size_t>(label.size(), 63));
    const auto first = label.find_first_not_of('-');
    if (first == std::string::npos) {
        return "capio";
    }
    label.erase(0, first);
    label.erase(label.find_last_not_of('-') + 1);
    return label;
}

TailnetIdentity::TailnetIdentity(const std::string &base, const std::string &tailnet_hostname)
    // The name may be configured: made a DNS label, it is always a single path component
    : directory((std::filesystem::path(base) / tailnet_hostname_from(tailnet_hostname)).string()) {
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    if (error) {
        throw std::runtime_error("cannot create " + directory + ": " + error.message());
    }
    // It holds the private key of the node
    std::filesystem::permissions(directory, std::filesystem::perms::owner_all, error);

    const std::string lock_path = directory + "/capio.lock";
    lock_fd = open(lock_path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, S_IRUSR | S_IWUSR);
    if (lock_fd < 0) {
        throw std::runtime_error("cannot write in " + directory + ": " + std::strerror(errno));
    }
    if (flock(lock_fd, LOCK_EX | LOCK_NB) != 0) {
        const int reason = errno;
        if (reason == EWOULDBLOCK) {
            close(lock_fd);
            throw std::runtime_error("another server named " + tailnet_hostname + " uses " +
                                     directory +
                                     ": every server needs its own "
                                     "capio.backend.config.tailnet.hostname");
        }
        // Some distributed file systems have no locks: the name alone keeps the servers apart
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "Cannot lock %s (%s): no other server may be %s",
                         directory.c_str(), std::strerror(reason), tailnet_hostname.c_str());
    }
}

TailnetIdentity::~TailnetIdentity() { close(lock_fd); }

void TailnetBackend::make(const RuntimeConfiguration &configuration) {
    if (configuration.getTailnetControlUrl().empty()) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR,
                         "The tailnet backend needs capio.backend.config.tailnet.control_url");
        exit(EXIT_FAILURE);
    }
    // Like the node name of the other backends, the name defaults to the host name
    std::array<char, HOST_NAME_MAX + 1> host{};
    gethostname(host.data(), HOST_NAME_MAX);
    const std::string tailnet_hostname = configuration.getTailnetHostname().empty()
                                             ? tailnet_hostname_from(host.data())
                                             : configuration.getTailnetHostname();
    try {
        backend = new TailnetBackend(
            configuration.getTailnetControlUrl(), configuration.getTailnetAuthKey(),
            tailnet_hostname, configuration.getTailnetStateDir(), configuration.getTailnetPort());
    } catch (const std::exception &error) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR, "Tailnet backend failed: %s", error.what());
        exit(EXIT_FAILURE);
    }
}

TailnetBackend::TailnetBackend(const std::string &control_url, const std::string &auth_key,
                               const std::string &tailnet_hostname_, const std::string &state_dir,
                               const unsigned int port_)
    : TailnetBackend(joinTailnet(control_url, auth_key, tailnet_hostname_, state_dir),
                     tailnet_hostname_, port_, Liveness{}) {}

#ifndef CAPIO_HAS_LIBTAILSCALE
std::unique_ptr<TailnetBackend::Transport> TailnetBackend::joinTailnet(const std::string &,
                                                                       const std::string &,
                                                                       const std::string &,
                                                                       const std::string &) {
    throw std::runtime_error("libtailscale support is not compiled in (build with "
                             "-DCAPIO_TAILNET_LIBTAILSCALE=ON)");
}
#endif

TailnetBackend::TailnetBackend(std::unique_ptr<Transport> transport_, std::string tailnet_hostname_,
                               const unsigned int port_, const Liveness liveness_)
    : Backend(HOST_NAME_MAX), workflow_name(CapioCLEngine::get().getWorkflowName()),
      transport(std::move(transport_)), dials(std::make_shared<Dials>()), port(port_),
      tailnet_hostname(std::move(tailnet_hostname_)),
      advertisement_token("tailnet:" + tailnet_hostname + ":" + std::to_string(port_)),
      liveness(liveness_) {
    dials->owner = this;
    listener     = transport->listen(port);
    if (listener < 0) {
        throw std::runtime_error("tailnet backend cannot listen on port " + std::to_string(port));
    }
    wake_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (wake_fd < 0) {
        close(listener);
        throw std::runtime_error("tailnet backend cannot create its wake-up event");
    }
    CALF_PRINT_COLOR(CALF_CLI_LEVEL_INFO, "Tailnet backend listening as %s on port %u",
                     tailnet_hostname.c_str(), port);
    // The server shuts down in its signal handler, which joins this thread: another one must get
    // the signals
    const TerminationSignalMasker masker;
    heartbeat_thread = std::thread([this] { send_heartbeats(); });
}

void TailnetBackend::shutdown() {
    {
        const std::lock_guard guard(lock); // so that no thread is about to wait for it
        continue_execution = false;
    }
    stopping.notify_all();
    wake();
}

bool TailnetBackend::interrupt() {
    shutdown();
    return true;
}

void TailnetBackend::send_heartbeats() {
    std::unique_lock guard(lock);
    while (
        !stopping.wait_for(guard, liveness.heartbeat / 2, [this] { return !continue_execution; })) {
        const auto now = std::chrono::steady_clock::now();
        for (const auto &connection : connections) {
            // A peer with frames in its queue is told enough by them
            if (connection->tx.empty() && now - connection->told >= liveness.heartbeat) {
                connection->tx.push_back(make_frame(TYPE_HEARTBEAT, nullptr, 0, nullptr, 0));
                // The listening thread finds out by itself if the connection is closed
                write_to(*connection);
            }
        }
    }
}

TailnetBackend::~TailnetBackend() {
    shutdown();
    heartbeat_thread.join();
    {
        const std::lock_guard guard(dials->lock);
        dials->owner = nullptr;
    }
    const std::lock_guard guard(lock);
    for (const auto &connection : connections) {
        close(connection->fd);
    }
    connections.clear();
    close(listener);
    close(wake_fd);
    transport->leave();
}

void TailnetBackend::wake() {
    const uint64_t one            = 1;
    [[maybe_unused]] const auto r = write(wake_fd, &one, sizeof(one));
}

void TailnetBackend::add_connection(const int fd, std::string dialed_host) {
    set_non_blocking(fd);
    auto connection         = std::make_unique<Connection>();
    connection->fd          = fd;
    connection->dialed_host = std::move(dialed_host);
    connection->rx.resize(HEADER_SIZE);
    const std::string hello = node_name + '\0' + workflow_name;
    connection->tx.push_back(make_frame(TYPE_HELLO, hello.data(), hello.size(), nullptr, 0));
    connections.push_back(std::move(connection));
    wake();
}

void TailnetBackend::remove_connection(Connection *connection, const std::string &reason) {
    if (!connection->peer.empty()) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "Server %s left: %s", connection->peer.c_str(),
                         reason.c_str());
        lost.push_back(connection->peer);
        awaited.erase(tailnet_hostname_from(connection->peer)); // it may need help to connect again
    }
    close(connection->fd);
    // Erasing lets discovery dial the peer again
    connections.erase(std::find_if(connections.begin(), connections.end(),
                                   [&](const auto &c) { return c.get() == connection; }));
}

TailnetBackend::Connection *TailnetBackend::find_peer(const std::string &peer) {
    for (const auto &connection : connections) {
        if (!connection->peer.empty() && connection->peer == peer) {
            return connection.get();
        }
    }
    return nullptr;
}

bool TailnetBackend::write_to(Connection &connection) {
    while (!connection.tx.empty()) {
        const auto &frame     = connection.tx.front();
        const ssize_t written = write_no_signal(connection.fd, frame.data() + connection.tx_offset,
                                                frame.size() - connection.tx_offset);
        if (written < 0) {
            if (errno == EINTR) {
                continue;
            }
            return errno == EAGAIN || errno == EWOULDBLOCK;
        }
        connection.told = std::chrono::steady_clock::now();
        connection.tx_offset += static_cast<size_t>(written);
        if (connection.tx_offset == frame.size()) {
            connection.tx.pop_front();
            connection.tx_offset = 0;
        }
    }
    return true;
}

bool TailnetBackend::read_from(Connection &connection) {
    while (true) {
        const ssize_t received = read(connection.fd, connection.rx.data() + connection.rx_have,
                                      connection.rx.size() - connection.rx_have);
        if (received < 0) {
            if (errno == EINTR) {
                continue;
            }
            return errno == EAGAIN || errno == EWOULDBLOCK;
        }
        if (received == 0) {
            return false; // closed by the peer
        }
        connection.heard = std::chrono::steady_clock::now();
        connection.rx_have += static_cast<size_t>(received);
        if (!decode_frames(connection)) {
            return false;
        }
    }
}

bool TailnetBackend::decode_frames(Connection &connection) {
    START_LOG(gettid(), "call(peer=%s)", connection.peer.c_str());
    auto &rx = connection.rx;
    while (connection.rx_have == rx.size()) {
        if (rx.size() == HEADER_SIZE) {
            // The header is complete: check it, then wait for the rest of the frame
            const unsigned char type    = rx[0];
            const uint64_t request_size = read_u64(rx.data() + 1);
            const uint64_t file_size    = read_u64(rx.data() + 9);
            if (type == TYPE_HEARTBEAT && request_size == 0 && file_size == 0) {
                connection.rx_have = 0; // reading it was all there is to do
                return true;
            }
            const size_t max_request =
                type == TYPE_HELLO ? MAX_HELLO_SIZE : CAPIO_SERVER_REQUEST_MAX_SIZE;
            if (type != TYPE_REQUEST && type != TYPE_REQUEST_WITH_FILE && type != TYPE_HELLO) {
                LOG("Rejecting tailnet frame: invalid message type %u", type);
                return false;
            }
            if (request_size == 0 || request_size > max_request ||
                file_size > MAX_FILE_TRANSFER_SIZE ||
                (type == TYPE_REQUEST_WITH_FILE) != (file_size != 0) ||
                (type == TYPE_HELLO && file_size != 0)) {
                LOG("Rejecting tailnet frame: type %u, request size %llu, file size %llu", type,
                    static_cast<unsigned long long>(request_size),
                    static_cast<unsigned long long>(file_size));
                return false;
            }
            rx.resize(HEADER_SIZE + request_size + file_size);
            continue;
        }

        const unsigned char type    = rx[0];
        const uint64_t request_size = read_u64(rx.data() + 1);
        const auto request_begin    = rx.begin() + HEADER_SIZE;
        const auto file_begin       = request_begin + static_cast<ptrdiff_t>(request_size);
        std::string request(request_begin, file_begin);

        if (type == TYPE_HELLO) {
            const auto name_end = request.find('\0');
            const std::string workflow =
                name_end == std::string::npos ? std::string{} : request.substr(name_end + 1);
            request.resize(std::min(name_end, request.size()));
            if (workflow != workflow_name) {
                // Discovery connects again at every poll
                if (reported.insert(request).second) {
                    CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING,
                                     "Ignoring server %s: it is of the workflow '%s', not '%s'",
                                     request.c_str(), workflow.c_str(), workflow_name.c_str());
                }
                return false;
            }
            if (!connection.peer.empty() || find_peer(request) != nullptr) {
                CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR,
                                 "Rejecting tailnet connection: duplicate hello from %s",
                                 request.c_str());
                return false;
            }
            connection.peer = std::move(request);
            reported.erase(connection.peer);
            reported.erase(connection.dialed_host);
            // INFO is green: the connection is established in both directions
            CALF_PRINT_COLOR(CALF_CLI_LEVEL_INFO, "Successfully connected to server %s (%s)",
                             connection.peer.c_str(),
                             connection.dialed_host.empty() ? "incoming" : "outgoing");
        } else {
            if (connection.peer.empty()) {
                LOG("Rejecting tailnet frame received before the hello");
                return false;
            }
            ready.push_back({connection.peer, std::move(request),
                             std::vector<unsigned char>(file_begin, rx.end())});
        }
        rx.assign(HEADER_SIZE, 0);
        connection.rx_have = 0;
    }
    return true;
}

RemoteRequest TailnetBackend::read_next_request() {
    START_LOG(gettid(), "call()");
    {
        const std::lock_guard guard(lock);
        if (pending_file) {
            LOG("Discarding unread tailnet file payload from %s", pending_file->source.c_str());
        }
        pending_file.reset();
    }

    while (continue_execution) {
        std::vector<pollfd> descriptors;
        std::vector<std::string> gone;
        {
            const std::lock_guard guard(lock);
            if (!ready.empty()) {
                pending_file = std::move(ready.front());
                ready.pop_front();
                return {pending_file->request, pending_file->source};
            }
            // Only after the replies that arrived before the loss
            gone.swap(lost);
        }
        // Not under the lock: it answers the clients
        for (const auto &peer : gone) {
            remote_replies->serverLost(peer);
        }
        {
            const std::lock_guard guard(lock);
            descriptors.push_back({listener, POLLIN, 0});
            descriptors.push_back({wake_fd, POLLIN, 0});
            for (const auto &connection : connections) {
                descriptors.push_back(
                    {connection->fd,
                     static_cast<short>(POLLIN | (connection->tx.empty() ? 0 : POLLOUT)), 0});
            }
        }

        if (poll(descriptors.data(), descriptors.size(), POLL_TIMEOUT_MS) < 0) {
            continue; // EINTR
        }
        // Before anything is read, which may take long: a peer with nothing to read was silent
        // until now
        const auto polled = std::chrono::steady_clock::now();

        const std::lock_guard guard(lock);
        if (descriptors[1].revents & POLLIN) {
            uint64_t counter              = 0;
            [[maybe_unused]] const auto r = read(wake_fd, &counter, sizeof(counter));
        }
        if (descriptors[0].revents & POLLIN) {
            if (const int fd = transport->accept(listener); fd >= 0) {
                add_connection(fd, {});
            }
        }
        for (size_t i = 2; i < descriptors.size(); ++i) {
            // Look the connection up again: it may have been removed since the poll
            const auto found = std::find_if(connections.begin(), connections.end(),
                                            [&](auto &c) { return c->fd == descriptors[i].fd; });
            if (found == connections.end()) {
                continue;
            }
            Connection *connection = found->get();
            bool alive             = true;
            if (descriptors[i].revents & (POLLIN | POLLHUP | POLLERR)) {
                alive = read_from(*connection);
            } else if (polled - connection->heard > liveness.timeout) {
                remove_connection(connection, "nothing was heard from it for " +
                                                  std::to_string(liveness.timeout.count()) + " ms");
                continue;
            }
            if (alive && (descriptors[i].revents & POLLOUT)) {
                alive = write_to(*connection);
            }
            if (!alive) {
                LOG("Tailnet connection to %s closed", connection->peer.c_str());
                remove_connection(connection, "its connection closed");
            }
        }
    }
    return {std::string{}, std::string{}};
}

void TailnetBackend::handshake_servers() {
    // Joining the tailnet announced this server; the discovery service looks for the others
    discovery_service->start(advertisement_token, DISCOVERY_INTERVAL_MS);
}

const std::set<std::string> TailnetBackend::get_nodes() {
    std::set nodes{node_name};
    const std::lock_guard guard(lock);
    for (const auto &connection : connections) {
        if (!connection->peer.empty()) {
            nodes.insert(connection->peer);
        }
    }
    return nodes;
}

bool TailnetBackend::isConnected(const std::string &server) {
    const std::lock_guard guard(lock);
    return server == node_name || find_peer(server) != nullptr;
}

void TailnetBackend::send_frame(const unsigned char type, const char *message,
                                const size_t message_len, const char *file, const size_t file_len,
                                const std::string &target) {
    auto frame = make_frame(type, message, message_len, file, file_len);
    const std::lock_guard guard(lock);
    Connection *connection = find_peer(target);
    if (connection == nullptr) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "Tailnet connection to %s is not available",
                         target.c_str());
        return;
    }
    connection->tx.push_back(std::move(frame));
    if (!write_to(*connection) || !connection->tx.empty()) {
        // The listening thread writes the rest when the peer accepts more, or removes the
        // connection if it failed
        wake();
    }
}

void TailnetBackend::send_request(const char *message, const int message_len,
                                  const std::string &target) {
    if (message == nullptr || message_len <= 0 ||
        static_cast<size_t>(message_len) > CAPIO_SERVER_REQUEST_MAX_SIZE) {
        throw std::invalid_argument("Invalid tailnet request");
    }
    send_frame(TYPE_REQUEST, message, static_cast<size_t>(message_len), nullptr, 0, target);
}

void TailnetBackend::send_file(const char *message, const int message_len, char *shm,
                               const long int nbytes, const std::string &target) {
    if (message == nullptr || message_len <= 0 ||
        static_cast<size_t>(message_len) > CAPIO_SERVER_REQUEST_MAX_SIZE || nbytes < 0 ||
        static_cast<uint64_t>(nbytes) > MAX_FILE_TRANSFER_SIZE || (nbytes != 0 && shm == nullptr)) {
        throw std::invalid_argument("Invalid tailnet request or file buffer");
    }
    send_frame(nbytes == 0 ? TYPE_REQUEST : TYPE_REQUEST_WITH_FILE, message,
               static_cast<size_t>(message_len), nbytes == 0 ? nullptr : shm,
               static_cast<size_t>(nbytes), target);
}

long int TailnetBackend::max_file_transfer_size() const {
    return static_cast<long int>(MAX_FILE_TRANSFER_SIZE);
}

void TailnetBackend::recv_file(char *shm, const long int bytes_expected,
                               const std::string &source) {
    if (shm == nullptr || bytes_expected < 0) {
        throw std::invalid_argument("Invalid tailnet destination buffer");
    }
    // Only the listening thread, which called read_next_request(), touches pending_file
    if (!pending_file || pending_file->source != source ||
        pending_file->file.size() != static_cast<size_t>(bytes_expected)) {
        throw std::runtime_error("Tailnet file does not match the pending request");
    }
    std::memcpy(shm, pending_file->file.data(), static_cast<size_t>(bytes_expected));
    pending_file.reset();
}

void TailnetBackend::connect_to(const std::string &target_token) {
    // "tailnet:<host>:<port>"
    const auto first = target_token.find(':');
    const auto last  = target_token.rfind(':');
    if (first == std::string::npos || first == last || last + 1 == target_token.size()) {
        return;
    }
    const std::string host    = target_token.substr(first + 1, last - first - 1);
    unsigned long target_port = 0;
    try {
        target_port = std::stoul(target_token.substr(last + 1));
    } catch (const std::exception &) {
        return;
    }
    if (host.empty() || target_port == 0 || target_port > 65535 || host == tailnet_hostname) {
        return;
    }
    // Only the side with the smaller name connects, so that two servers never dial each other
    const bool connects = tailnet_hostname < host;
    {
        const std::lock_guard guard(lock);
        if (!continue_execution || dialing.count(host) != 0 ||
            std::any_of(connections.begin(), connections.end(), [&](const auto &c) {
                return c->dialed_host == host ||
                       (!connects && tailnet_hostname_from(c->peer) == host);
            })) {
            return;
        }
        if (!connects && !must_knock(host)) {
            return;
        }
        dialing.insert(host);
    }

    // On a thread of its own, which nobody waits for: a host that does not answer must delay
    // neither the discovery of the others nor the end of the server
    thread_manager().startWaiter("connection to " + host, [transport = transport, dials = dials,
                                                           host, target_port, connects] {
        int fd = transport->dial(host, static_cast<unsigned int>(target_port));
        if (!connects && fd >= 0) {
            close(fd); // the tunnel is open now, which is all that was needed
            fd = -1;
        }
        const std::lock_guard guard(dials->lock);
        if (dials->owner != nullptr) {
            dials->owner->dialed(host, fd, connects);
        } else if (fd >= 0) {
            close(fd);
        }
    });
}

bool TailnetBackend::must_knock(const std::string &host) {
    const auto now = std::chrono::steady_clock::now();
    auto &waiting  = awaited.try_emplace(host, Awaited{now, now, false}).first->second;
    if (now - waiting.last > KNOCK_FORGET) {
        waiting = {now, now, false}; // it was offline, and has come back
    }
    waiting.last = now;
    if (waiting.knocked || now - waiting.first < liveness.knock) {
        return false;
    }
    waiting.knocked = true;
    return true;
}

void TailnetBackend::dialed(const std::string &host, const int fd, const bool connects) {
    const std::lock_guard guard(lock);
    dialing.erase(host);
    if (fd >= 0) {
        add_connection(fd, host);
    } else if (connects && reported.insert(host).second) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "No CAPIO server answers on %s", host.c_str());
    }
}

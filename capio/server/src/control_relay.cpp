#include "control/control_relay.hpp"

#include <stdexcept>
#include <vector>

#include "calf/StlLogger.h"

#include "common/constants.hpp"
#include "common/requests.hpp"
#include "control/control_requests.hpp"
#include "control/control_service.hpp"
#include "remote/backend.hpp"
#include "remote/requests.hpp"
#include "utils/server_state.hpp"
#include "utils/thread_manager.hpp"

ControlRelay::ControlRelay(const std::chrono::milliseconds timeout) : _timeout(timeout) {}

std::string ControlRelay::ask(const std::string &node, const std::string &request,
                              const long payload_bytes) {
    START_LOG(capio_tid(), "call(node=%s, payload_bytes=%ld)", node.c_str(), payload_bytes);
    if (backend == nullptr || !backend->isConnected(node)) {
        throw std::runtime_error("this server is not connected to '" + node + "'");
    }
    long id;
    {
        const std::lock_guard lock(_mutex);
        id = _next_id++;
    }
    const std::string message =
        server_request(CAPIO_SERVER_REQUEST_CONTROL, request, id, payload_bytes);
    if (message.size() > CAPIO_SERVER_REQUEST_MAX_SIZE) {
        throw std::runtime_error("the request is too long for another server");
    }
    {
        const std::lock_guard lock(_mutex);
        _waiting.emplace(id, std::nullopt);
    }
    if (payload_bytes > 0) {
        std::vector<char> payload(static_cast<size_t>(payload_bytes));
        backend->send_file(message.c_str(), static_cast<int>(message.size()), payload.data(),
                           payload_bytes, node);
    } else {
        backend->send_request(message.c_str(), static_cast<int>(message.size()), node);
    }

    const auto timeout = _timeout + std::chrono::milliseconds(payload_bytes / 1024);
    std::unique_lock lock(_mutex);
    _changed.wait_for(lock, timeout, [&] { return _stopping || _waiting.at(id).has_value(); });
    const auto reply = std::move(_waiting.at(id));
    _waiting.erase(id);
    if (reply) {
        return *reply;
    }
    throw std::runtime_error(_stopping ? "this server is stopping"
                                       : "'" + node + "' did not answer in " +
                                             std::to_string(timeout.count()) + " ms");
}

bool ControlRelay::answer(const long id, std::string reply) {
    const std::lock_guard lock(_mutex);
    const auto waiting = _waiting.find(id);
    if (waiting == _waiting.end()) {
        return false;
    }
    waiting->second = std::move(reply);
    _changed.notify_all();
    return true;
}

void ControlRelay::stop() {
    const std::lock_guard lock(_mutex);
    _stopping = true;
    _changed.notify_all();
}

void ControlRelay::serve(const std::string &source, const long id, const std::string &request,
                         const long payload_bytes) {
    START_LOG(capio_tid(), "call(source=%s, id=%ld)", source.c_str(), id);
    thread_manager().startTask(
        "control request of " + source, [source, id, request, payload_bytes] {
            std::string reply =
                control_service == nullptr
                    ? ControlRequests::error("the control service is not enabled on this server "
                                             "(capio.control.enabled)")
                    : control_service->requests().execute(request, payload_bytes);
            if (static_cast<long>(reply.size()) > backend->max_file_transfer_size()) {
                reply = ControlRequests::error("the reply is too large to be relayed");
            }
            const std::string message =
                server_request(CAPIO_SERVER_REQUEST_CONTROL_REPLY, "", id, reply.size());
            backend->send_file(message.c_str(), static_cast<int>(message.size()), reply.data(),
                               static_cast<long>(reply.size()), source);
        });
}

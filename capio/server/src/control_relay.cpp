/**
 * @file control_relay.cpp
 * @brief Implementation of ControlRelay server-to-server control request forwarding.
 */
#include "control/relay.hpp"

#include <stdexcept>
#include <vector>

#include "calf/StlLogger.h"

#include "common/constants.hpp"
#include "common/requests.hpp"
#include "control/dispatcher.hpp"
#include "control/serializer.hpp"
#include "remote/backend.hpp"
#include "remote/requests.hpp"
#include "utils/thread_manager.hpp"

ControlRelay::ControlRelay(Backend &backend, const std::chrono::milliseconds timeout)
    : _backend(backend), _timeout(timeout) {}

std::string ControlRelay::ask(const std::string &node, const std::string &request,
                              const long payload_bytes) {
    START_LOG(gettid(), "call(node=%s, payload_bytes=%ld)", node.c_str(), payload_bytes);
    if (!_backend.isConnected(node)) {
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
        _backend.send_file(message.c_str(), static_cast<int>(message.size()), payload.data(),
                           payload_bytes, node);
    } else {
        _backend.send_request(message.c_str(), static_cast<int>(message.size()), node);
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

void ControlRelay::serve(ControlDispatcher *dispatcher, Backend &backend, ThreadManager &threads,
                         const std::string &source, const long id, const std::string &request,
                         const long payload_bytes) {
    START_LOG(gettid(), "call(source=%s, id=%ld)", source.c_str(), id);
    Backend *const backend_ptr = &backend;
    threads.startTask("control request of " + source, [dispatcher, backend_ptr, source, id, request,
                                                       payload_bytes] {
        const std::string node = backend_ptr->get_node_name().c_str();
        std::string reply      = dispatcher == nullptr
                                     ? ControlSerializer::error(
                                           node, "the control service is not enabled on this server "
                                                 "(capio.control.enabled)")
                                     : dispatcher->execute(request, payload_bytes);
        if (static_cast<long>(reply.size()) > backend_ptr->max_file_transfer_size()) {
            reply = ControlSerializer::error(node, "the reply is too large to be relayed");
        }
        const std::string message =
            server_request(CAPIO_SERVER_REQUEST_CONTROL_REPLY, "", id, reply.size());
        backend_ptr->send_file(message.c_str(), static_cast<int>(message.size()), reply.data(),
                               static_cast<long>(reply.size()), source);
    });
}

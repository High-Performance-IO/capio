#include "control/control_relay.hpp"

#include <memory>
#include <stdexcept>
#include <thread>
#include <vector>

#include "calf/StdOutLogger.h"
#include "calf/StlLogger.h"

#include "common/requests.hpp"
#include "control/control_requests.hpp"
#include "control/control_service.hpp"
#include "control/json_writer.hpp"
#include "remote/backend.hpp"
#include "remote/requests.hpp"
#include "utils/server_state.hpp"

ControlRelay::ControlRelay(const std::chrono::milliseconds timeout) : _timeout(timeout) {}

std::string ControlRelay::ask(const std::string &node, const std::string &request,
                              const long payload_bytes) {
    START_LOG(gettid(), "call(node=%s, request=%s, payload_bytes=%ld)", node.c_str(),
              request.c_str(), payload_bytes);
    if (backend == nullptr) {
        throw std::runtime_error("no backend to reach " + node);
    }
    long id;
    {
        const std::lock_guard lock(_mutex);
        id = _next_id++;
        _pending.emplace(id, std::nullopt);
    }
    const std::string message = server_request(CAPIO_SERVER_REQUEST_CONTROL,
                                               std::filesystem::path(request), id, payload_bytes);
    if (payload_bytes > 0) {
        std::vector<char> payload(static_cast<size_t>(payload_bytes), '\0');
        backend->send_file(message.c_str(), static_cast<int>(message.size()), payload.data(),
                           payload_bytes, node);
    } else {
        backend->send_request(message.c_str(), static_cast<int>(message.size()), node);
    }

    std::unique_lock lock(_mutex);
    const bool answered =
        _cv.wait_for(lock, _timeout, [this, id] { return _pending.at(id).has_value(); });
    auto reply = std::move(_pending.at(id));
    _pending.erase(id);
    if (!answered) {
        throw std::runtime_error(node + " did not answer in " + std::to_string(_timeout.count()) +
                                 " ms");
    }
    return std::move(*reply);
}

bool ControlRelay::answer(const long id, std::string reply) {
    const std::lock_guard lock(_mutex);
    const auto pending = _pending.find(id);
    if (pending == _pending.end()) {
        return false;
    }
    pending->second = std::move(reply);
    _cv.notify_all();
    return true;
}

void ControlRelay::serve(const std::string &source, const long id, const std::string &request,
                         const long payload_bytes) {
    START_LOG(gettid(), "call(source=%s, id=%ld, request=%s)", source.c_str(), id, request.c_str());
    // Not on the remote listener: a request may itself ask other servers, and wait for them. The
    // thread inherits the masked termination signals of the listener.
    std::thread([source, id, request, payload_bytes] {
        std::string reply;
        if (control_service == nullptr) {
            JsonWriter json;
            json.beginObject()
                .key("ok")
                .value(false)
                .key("node")
                .value(std::string(backend->get_node_name().c_str()))
                .key("error")
                .value("the control service is not enabled on this server "
                       "(capio.control.enabled)")
                .endObject();
            reply = json.str();
        } else {
            reply = control_service->requests().execute(request, payload_bytes);
        }
        ControlRelay::reply(source, id, reply);
    }).detach();
}

void ControlRelay::reply(const std::string &target, const long id, const std::string &reply) {
    START_LOG(gettid(), "call(target=%s, id=%ld, size=%zu)", target.c_str(), id, reply.size());
    const std::string message =
        server_request(CAPIO_SERVER_REQUEST_CONTROL_REPLY, "", id, reply.size());
    std::string payload = reply;
    backend->send_file(message.c_str(), static_cast<int>(message.size()), payload.data(),
                       static_cast<long>(payload.size()), target);
}

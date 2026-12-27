#ifndef CAPIO_SERVER_REMOTE_HANDLERS_CONTROL_HPP
#define CAPIO_SERVER_REMOTE_HANDLERS_CONTROL_HPP

#include <cstdio>
#include <string>

#include "calf/StlLogger.h"

#include "control/control_dispatcher.hpp"
#include "control/control_relay.hpp"
#include "control/control_service.hpp"
#include "remote/backend.hpp"
#include "remote/requests.hpp"
#include "utils/server_state.hpp"
#include "utils/thread_manager.hpp"

/// @brief A control request that another server relays: "<id> <payload bytes> <request>", followed
/// by the payload, which is only counted
inline void remote_control_handler(const RemoteRequest &request) {
    START_LOG(gettid(), "call(source=%s)", request.get_source().c_str());
    long id = 0, payload_bytes = 0;
    int start = 0;
    if (sscanf(request.get_content(), "%ld %ld %n", &id, &payload_bytes, &start) != 2 ||
        payload_bytes < 0) {
        LOG("malformed control request");
        return;
    }
    discard_file(request.get_source(), payload_bytes);
    ControlDispatcher *dispatcher =
        control_service == nullptr ? nullptr : control_service->dispatcher();
    ControlRelay::serve(dispatcher, *backend, thread_manager(), request.get_source(), id,
                        request.get_content() + start, payload_bytes);
}

/// @brief The reply to a control request that this server relayed: "<id> <bytes>", followed by its
/// JSON
inline void remote_control_reply_handler(const RemoteRequest &request) {
    START_LOG(gettid(), "call(source=%s)", request.get_source().c_str());
    long id = 0, size = 0;
    if (sscanf(request.get_content(), "%ld %ld", &id, &size) != 2 || size <= 0) {
        LOG("malformed control reply");
        return;
    }
    std::string reply(static_cast<size_t>(size), '\0');
    backend->recv_file(reply.data(), size, request.get_source());
    ControlDispatcher *dispatcher =
        control_service == nullptr ? nullptr : control_service->dispatcher();
    if (dispatcher == nullptr || !dispatcher->relay().answer(id, std::move(reply))) {
        LOG("nobody waits for the control reply %ld", id);
    }
}

#endif // CAPIO_SERVER_REMOTE_HANDLERS_CONTROL_HPP

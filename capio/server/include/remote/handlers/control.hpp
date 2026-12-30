/**
 * @file remote/handlers/control.hpp
 * @brief Server-to-server handlers for relayed control-service requests and JSON replies.
 *
 * When a monitor sends a control request targeting a peer node, the receiving server relays it
 * over the active `Backend` (`CAPIO_SERVER_REQUEST_CONTROL`) without requiring re-authentication
 * on the target peer. The target executes the control request on a `ThreadManager` worker thread
 * (never blocking the `RemoteListener` thread) and sends the JSON response back as
 * `CAPIO_SERVER_REQUEST_CONTROL_REPLY`, which wakes the monitor's waiting thread on the
 * originating server via `ControlRelay::answer()`.
 */
#ifndef CAPIO_SERVER_REMOTE_HANDLERS_CONTROL_HPP
#define CAPIO_SERVER_REMOTE_HANDLERS_CONTROL_HPP

#include <cstdio>
#include <string>

#include "calf/StlLogger.h"

#include "control/dispatcher.hpp"
#include "control/relay.hpp"
#include "control/service.hpp"
#include "remote/backend.hpp"
#include "remote/requests.hpp"
#include "utils/server_state.hpp"
#include "utils/thread_manager.hpp"

/**
 * @brief Handle a relayed control request (`CAPIO_SERVER_REQUEST_CONTROL`) from a peer server.
 *
 * Wire content: `"<id> <payload_bytes> <request>"`, followed by `<payload_bytes>` of attached
 * data (drained immediately via `discard_file()` on the `RemoteListener` thread). Dispatches the
 * control command off the listener thread via `ControlRelay::serve()` using `thread_manager()`.
 *
 * @param request Decoded remote request from the relaying server.
 */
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

/**
 * @brief Handle a relayed control reply (`CAPIO_SERVER_REQUEST_CONTROL_REPLY`) from a peer server.
 *
 * Wire content: `"<id> <size>"`, followed by `<size>` bytes of JSON payload received via
 * `Backend::recv_file()`. Runs on the `RemoteListener` thread and delivers the reply to the
 * blocked monitor thread via `ControlRelay::answer()`.
 *
 * @param request Decoded remote reply carrying the relay ID and JSON payload length.
 */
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

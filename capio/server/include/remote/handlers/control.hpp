#ifndef CAPIO_SERVER_REMOTE_HANDLERS_CONTROL_HPP
#define CAPIO_SERVER_REMOTE_HANDLERS_CONTROL_HPP

#include <cstdio>
#include <string>
#include <vector>

#include "calf/StlLogger.h"

#include "control/control_relay.hpp"
#include "control/control_service.hpp"
#include "remote/backend.hpp"
#include "utils/server_state.hpp"

/*
 * The remote listener calls its handlers through a table of function pointers, so these two are
 * free functions, like the other remote handlers: each only reads its request and hands it to the
 * ControlRelay.
 */

/// A control request relayed by another server: "<id> <payload bytes> <request>", followed by the
/// payload. The payload is read here, as it follows this request; the request runs elsewhere.
inline void remote_control_handler(const RemoteRequest &request) {
    START_LOG(gettid(), "call(source=%s, content=%s)", request.get_source().c_str(),
              request.get_content());
    long id = 0, payload_bytes = 0;
    int start = 0;
    if (sscanf(request.get_content(), "%ld %ld %n", &id, &payload_bytes, &start) < 2 ||
        start == 0 || payload_bytes < 0) {
        LOG("malformed control request");
        return;
    }
    if (payload_bytes > 0) {
        std::vector<char> payload(static_cast<size_t>(payload_bytes));
        backend->recv_file(payload.data(), payload_bytes, request.get_source());
    }
    ControlRelay::serve(request.get_source(), id, request.get_content() + start, payload_bytes);
}

/// The reply to a control request that this server relayed: "<id> <bytes>", followed by its JSON
inline void remote_control_reply_handler(const RemoteRequest &request) {
    START_LOG(gettid(), "call(source=%s, content=%s)", request.get_source().c_str(),
              request.get_content());
    long id = 0, size = 0;
    if (sscanf(request.get_content(), "%ld %ld", &id, &size) != 2 || size < 0) {
        LOG("malformed control reply");
        return;
    }
    std::string reply(static_cast<size_t>(size), '\0');
    if (size > 0) {
        backend->recv_file(reply.data(), size, request.get_source());
    }
    if (control_service == nullptr || !control_service->relay().answer(id, std::move(reply))) {
        LOG("nobody waits for the control reply %ld: dropped", id);
    }
}

#endif // CAPIO_SERVER_REMOTE_HANDLERS_CONTROL_HPP

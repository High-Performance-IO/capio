#include <cstdio>

#include "calf/StlLogger.h"
#include "remote/backend.hpp"
#include "remote/messages.hpp"
#include "utils/server_state.hpp"

std::string request_message(const int code, const std::string &fields,
                            const std::filesystem::path &path) {
    char code_str[16];
    snprintf(code_str, sizeof(code_str), "%04d ", code);
    std::string message = code_str + fields + path.native();
    // The backends send message_len bytes (MTCL) or message_len + 1 (MPI): end the message with
    // a terminator of its own, so that both read only what the string holds.
    message.push_back('\0');
    return message;
}

void send_request(const int code, const std::string &fields, const std::filesystem::path &path,
                  const std::string &target) {
    START_LOG(gettid(), "call(code=%d, fields=%s, path=%s, target=%s)", code, fields.c_str(),
              path.c_str(), target.c_str());
    const std::string message = request_message(code, fields, path);
    backend->send_request(message.c_str(), static_cast<int>(message.size()), target);
}

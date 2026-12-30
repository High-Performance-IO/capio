/**
 * @file none_backend.cpp
 * @brief Single-node no-op `NoneBackend` implementation.
 */
#include <thread>

#include "remote/backend/none.hpp"

#include "calf/StdOutLogger.h"
#include "calf/StlLogger.h"
#include "common/platform.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/server_state.hpp"

void NoneBackend::make(int argc, char **argv) { backend = new NoneBackend(argc, argv); }

NoneBackend::NoneBackend(int argc, char **argv) : Backend(HOST_NAME_MAX) {
    START_LOG(gettid(), "call()");
    CALF_PRINT_COLOR(CALF_CLI_LEVEL_STATUS, "initialization completed.");
}

RemoteRequest NoneBackend::read_next_request() {
    START_LOG(gettid(), "call()");
    return {std::string{}, std::string{}};
}

void NoneBackend::send_file(const char *message, const int message_len, char *shm,
                            const long int nbytes, const std::string &target) {
    START_LOG(gettid(), "call(%s, %d, %.50s, %ld, %s)", message, message_len, shm, nbytes,
              target.c_str());
}

void NoneBackend::handshake_servers() {}

void NoneBackend::send_request(const char *message, const int message_len,
                               const std::string &target) {
    START_LOG(gettid(), "call(message=%s, message_len=%d, target=%s)", message, message_len,
              target.c_str());
}

void NoneBackend::recv_file(char *shm, const long int bytes_expected, const std::string &source) {
    START_LOG(gettid(), "call(shm=%ld, source=%s, bytes_expected=%ld)", shm, source.c_str(),
              bytes_expected);
}
void NoneBackend::connect_to(const std::string &target) { return; }

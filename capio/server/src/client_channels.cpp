/**
 * @file client_channels.cpp
 * @brief Implementation of ClientChannels shared-memory request, response, and SPSC data queues.
 */
#include "client-manager/channel.hpp"

#include <charconv>
#include <cstring>
#include <system_error>

#include "calf/StdOutLogger.h"
#include "calf/StlLogger.h"
#include "capiocl/engine.h"
#include "common/constants.hpp"
#include "utils/runtime_configuration.hpp"

ClientChannels::ClientDataBuffers::ClientDataBuffers(const RuntimeConfiguration &configuration,
                                                     const std::string &clientToServerName,
                                                     const std::string &serverToClientName,
                                                     const std::string &workflow_name)
    : _clientToServer(clientToServerName, configuration.getCacheLines(),
                      configuration.getCacheLineSize(), workflow_name),
      _serverToClient(serverToClientName, configuration.getCacheLines(),
                      configuration.getCacheLineSize(), workflow_name) {}

ClientChannels::ClientChannels(const capiocl::engine::Engine &engine)
    : _requests{SHM_COMM_CHAN_NAME, CAPIO_REQ_BUFF_CNT, CAPIO_REQ_MAX_SIZE,
                engine.getWorkflowName()} {}

void ClientChannels::openDataBuffers(const pid_t tid, const RuntimeConfiguration &configuration,
                                     const capiocl::engine::Engine &engine) {
    _data_buffers.try_emplace(tid, configuration, SHM_SPSC_PREFIX_WRITE + std::to_string(tid),
                              SHM_SPSC_PREFIX_READ + std::to_string(tid), engine.getWorkflowName());
}

void ClientChannels::openReplies(const pid_t tid, const capiocl::engine::Engine &engine) {
    const std::unique_lock lock(_responses_mutex);
    _responses.try_emplace(tid, SHM_COMM_CHAN_NAME_RESP + std::to_string(tid), CAPIO_REQ_BUFF_CNT,
                           sizeof(off_t), engine.getWorkflowName());
}

void ClientChannels::closeDataBuffers(const pid_t tid) {
    if (const auto buffer = _data_buffers.find(tid); buffer != _data_buffers.end()) {
        _data_buffers.erase(buffer);
    }
}

void ClientChannels::closeReplies(const pid_t tid) {
    const std::unique_lock lock(_responses_mutex);
    if (const auto response = _responses.find(tid); response != _responses.end()) {
        _responses.erase(response);
    }
}

bool ClientChannels::replyToClient(const pid_t tid, const void *reply, const size_t size) {
    START_LOG(gettid(), "call(tid=%d, size=%zu)", tid, size);
    const std::shared_lock lock(_responses_mutex);
    const auto response = _responses.find(tid);
    if (response == _responses.end()) {
        LOG("Client %d is gone: reply dropped", tid);
        return false;
    }
    response->second.write(static_cast<const off64_t *>(reply), size);
    return true;
}

void ClientChannels::replyToClientWithData(const pid_t tid, const off64_t end_offset,
                                           const char *data, const off64_t size) {
    START_LOG(gettid(), "call(tid=%d, end_offset=%ld, size=%ld)", tid, end_offset, size);
    const auto out = _data_buffers.find(tid);
    if (out == _data_buffers.end() || !replyToClient(tid, &end_offset, sizeof(end_offset))) {
        LOG("Client %d is gone: reply dropped", tid);
        return;
    }
    if (size > 0) {
        out->second._serverToClient.write(data, size);
    }
}

SPSCQueue &ClientChannels::clientToServerDataBuffers(const pid_t tid) {
    return _data_buffers.at(tid)._clientToServer;
}

int ClientChannels::readNextRequest(char *str) {
    char req[CAPIO_REQ_MAX_SIZE];
    _requests.read(req);
    START_LOG(gettid(), "call(req=%s)", req);
    int code       = -1;
    auto [ptr, ec] = std::from_chars(req, req + 4, code);
    if (ec == std::errc()) {
        strcpy(str, ptr + 1);
    } else {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR, "Received invalid request: %s", req);
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR, "Code: %d is not mapped to a valid request handler",
                         code);
        return -1;
    }
    return code;
}

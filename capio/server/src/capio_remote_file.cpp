#include <algorithm>

#include "calf/StlLogger.h"
#include "common/requests.hpp"
#include "remote/backend.hpp"
#include "remote/requests.hpp"
#include "storage/capio_file.hpp"
#include "storage/capio_remote_file.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/server_state.hpp"

CapioRemoteFile::CapioRemoteFile(const std::filesystem::path &path, std::string home)
    : _path(path), _home(std::move(home)) {}

void CapioRemoteFile::forwardData(const CapioFile &file, off64_t offset, const off64_t end) const {
    START_LOG(gettid(), "call(path=%s, offset=%ld, end=%ld)", _path.c_str(), offset, end);
    if (offset >= end) {
        const std::string message = server_request(CAPIO_SERVER_REQUEST_WRITE, _path, offset, 0);
        backend->send_request(message.c_str(), static_cast<int>(message.size()), _home);
        return;
    }
    while (offset < end) {
        const off64_t nbytes = std::min<off64_t>(end - offset, backend->max_file_transfer_size());
        const std::string message =
            server_request(CAPIO_SERVER_REQUEST_WRITE, _path, offset, nbytes);
        backend->send_file(message.c_str(), static_cast<int>(message.size()),
                           file.getBuffer() + offset, nbytes, _home);
        offset += nbytes;
    }
}

void CapioRemoteFile::forwardClose() const {
    const std::string message = server_request(CAPIO_SERVER_REQUEST_CLOSE, _path);
    backend->send_request(message.c_str(), static_cast<int>(message.size()), _home);
}

void CapioRemoteFile::publishCommit() const { CapioCLEngine::get().setCommitted(_path); }

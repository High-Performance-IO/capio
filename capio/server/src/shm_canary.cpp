#include "utils/shm_canary.hpp"

#include <csignal>

#include "calf/StdOutLogger.h"
#include "calf/StlLogger.h"

#include "common/constants.hpp"
#include "common/shm.hpp"
#include "common/syscall.hpp"
#include "utils/common.hpp"

CapioShmCanary::CapioShmCanary(const std::string &capio_workflow_name)
    : _canary_name(capio_workflow_name) {
    START_LOG(capio_syscall(SYS_gettid), "call(capio_workflow_name: %s)", _canary_name.data());
    // The canary is named after the workflow resolved from the configuration, which must therefore
    // be loaded before the canary is created
    if (_canary_name.empty()) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR,
                         "Error: shm canary created before the workflow name was resolved");
        ERR_EXIT("ERR: empty workflow name for shm canary");
    }
    const std::string ipc_name = PosixIpc::name(_canary_name);
    _shm_id                    = shm_open(ipc_name.c_str(), O_CREAT | O_EXCL, S_IRUSR | S_IWUSR);
    // On macOS there is no /dev/shm from which a user can remove the canary of a killed server: the
    // canary holds the pid of its server, and is replaced once that server is gone
    if (HostPlatform::isMacOS && _shm_id == -1 && errno == EEXIST) {
        const auto *const owner = static_cast<pid_t *>(get_shm_if_exist(_canary_name));
        if (owner != nullptr && kill(*owner, 0) == -1 && errno == ESRCH) {
            CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "Replacing the canary %s of the ended pid %d",
                             _canary_name.c_str(), *owner);
            shm_unlink(ipc_name.c_str());
            _shm_id = shm_open(ipc_name.c_str(), O_CREAT | O_EXCL, S_IRUSR | S_IWUSR);
        }
    }
    if (_shm_id == -1) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR, "Error: canary variable %s already exists!",
                         _canary_name.c_str());
        LOG(CAPIO_SHM_CANARY_ERROR, _canary_name.data());
        ERR_EXIT("ERR: shm canary flag already exists");
    }
    if (HostPlatform::isMacOS) {
        *static_cast<pid_t *>(create_shm(_canary_name, sizeof(pid_t))) = getpid();
    }
    CALF_PRINT_COLOR(CALF_CLI_LEVEL_STATUS, "Shared memory canary created: %s",
                     _canary_name.c_str());
}

CapioShmCanary::~CapioShmCanary() {
    START_LOG(capio_syscall(SYS_gettid), "call()");
    CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "Removing shared memory canary flag");
    close(_shm_id);
    SHM_DESTROY_CHECK(_canary_name.c_str());
    CALF_PRINT_COLOR(CALF_CLI_LEVEL_INFO, "Shared memory canary destroyed: %s",
                     _canary_name.c_str());
}

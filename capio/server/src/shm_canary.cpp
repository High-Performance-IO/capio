#include "utils/shm_canary.hpp"

#include "calf/StdOutLogger.h"
#include "calf/StlLogger.h"

#include "common/constants.hpp"
#include "common/shm.hpp"
#include "common/syscall.hpp"
#include "utils/common.hpp"

#include <csignal>
#include <unistd.h>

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
    // The canary holds the pid of its server: one left by a dead server is stale and replaced
    // shortcut: a reused pid keeps a stale canary alive, and pids of other containers look dead
    _shm_id = shm_open(_canary_name.data(), O_CREAT | O_EXCL | O_RDWR, S_IRUSR | S_IWUSR);
    if (_shm_id == -1 && errno == EEXIST) {
        const int old = shm_open(_canary_name.data(), O_RDONLY, 0);
        pid_t owner   = 0;
        if (old != -1) {
            // an empty canary is being written by a starting server: it counts as alive
            const bool dead = pread(old, &owner, sizeof(owner), 0) == sizeof(owner) &&
                              kill(owner, 0) == -1 && errno == ESRCH;
            close(old);
            if (dead) {
                CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "Replacing stale canary %s of pid %d",
                                 _canary_name.c_str(), static_cast<int>(owner));
                shm_unlink(_canary_name.data());
                _shm_id = shm_open(_canary_name.data(), O_CREAT | O_EXCL | O_RDWR, S_IRUSR | S_IWUSR);
            }
        }
    }
    if (_shm_id == -1) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR, "Error: canary variable %s already exists!",
                         _canary_name.c_str());
        LOG(CAPIO_SHM_CANARY_ERROR, _canary_name.data());
        ERR_EXIT("ERR: shm canary flag already exists");
    }
    const pid_t self = getpid();
    if (ftruncate(_shm_id, sizeof(self)) == -1 || pwrite(_shm_id, &self, sizeof(self), 0) == -1) {
        ERR_EXIT("ERR: cannot write the shm canary");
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

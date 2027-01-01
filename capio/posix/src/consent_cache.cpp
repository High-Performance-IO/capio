/**
 * @file consent_cache.cpp
 * @brief Implementation of `ConsentCache`.
 */
#include "utils/consent_cache.hpp"

#include <fcntl.h>
#include <sys/stat.h>

#include "calf/SyscallLogger.h"
#include "common/syscall.hpp"
#include "utils/client_requests.hpp"
#include "utils/kernel.hpp"
#include "utils/thread_context.hpp"

void ConsentCache::consent_request(const std::filesystem::path &path,
                                   const std::string &source_func) {
    START_LOG(ThreadContext::currentTid(), "call(path=%s, source=%s)", path.c_str(),
              source_func.c_str());

    if (received_consents.find(path) != received_consents.end()) {
        return;
    }
    // 0 holds only now: the path may be created or committed later
    if (client_requests->consentToProceed(path, source_func) != 0) {
#ifdef SYS_statx
        // NFS may still have the size from before the wait cached
        struct statx fresh{};
        Kernel::statx(AT_FDCWD, path.c_str(), AT_STATX_FORCE_SYNC, STATX_SIZE, &fresh);
#endif
        received_consents.emplace(path);
    }
}

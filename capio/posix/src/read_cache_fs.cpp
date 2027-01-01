/**
 * @file read_cache_fs.cpp
 * @brief Implementation of `ReadCacheFS`.
 */
#include "utils/read_cache_fs.hpp"

#include <fcntl.h>
#include <sys/stat.h>

#include "calf/SyscallLogger.h"
#include "common/syscall.hpp"
#include "utils/client_requests.hpp"
#include "utils/kernel.hpp"
#include "utils/process_state.hpp"
#include "utils/thread_context.hpp"

void ReadCacheFS::read(const int fd, const off64_t end_of_read) {
    const std::string &path = fd_table->path(fd);
    START_LOG(ThreadContext::currentTid(), "call(path=%s, end_of_read=%ld)", path.c_str(),
              end_of_read);

    if (covers(fd, end_of_read)) {
        return;
    }
    available_read_cache[path] = client_requests->readFs(fd, end_of_read);
#ifdef SYS_statx
    // NFS may still have the old size cached, and would answer end of file
    struct statx fresh{};
    Kernel::statx(fd, "", AT_EMPTY_PATH | AT_STATX_FORCE_SYNC, STATX_SIZE, &fresh);
#endif
}

bool ReadCacheFS::covers(const int fd, const off64_t end_of_read) const {
    const auto known = available_read_cache.find(fd_table->path(fd));
    return known != available_read_cache.end() &&
           (known->second == -1 || end_of_read <= known->second);
}

bool ReadCacheFS::isListedByKernel(const int fd) const {
    const auto known = available_read_cache.find(fd_table->path(fd));
    return known != available_read_cache.end() && known->second == -1;
}

void ReadCacheFS::setListedByKernel(const int fd) { available_read_cache[fd_table->path(fd)] = -1; }

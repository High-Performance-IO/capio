#ifndef CAPIO_POSIX_UTILS_DATA_HPP
#define CAPIO_POSIX_UTILS_DATA_HPP

#include "cache.hpp"
#include "handlers/data_cache.hpp"

/**
 * Create the data caches of thread @p tid
 * @param tid
 */
inline void initialize_data_queues(const long tid) {
    data_cache = new DataCache(tid);
    FS_MODE({
        consent_request_cache = new ConsentRequestCache();
        read_request_cache    = new ReadCacheFS();
    })
}

#endif // CAPIO_POSIX_UTILS_DATA_HPP

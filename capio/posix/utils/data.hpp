#ifndef CAPIO_POSIX_UTILS_DATA_HPP
#define CAPIO_POSIX_UTILS_DATA_HPP

#include "handlers/cache.hpp"

/**
 * Create the caches of thread @p tid
 * @param tid
 */
inline void initialize_data_queues(const long tid) { cache = new Cache(tid); }

#endif // CAPIO_POSIX_UTILS_DATA_HPP

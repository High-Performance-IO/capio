#ifndef CAPIO_TEST_UNIT_POSIX_TEST_DATA_CACHE_HPP
#define CAPIO_TEST_UNIT_POSIX_TEST_DATA_CACHE_HPP

#include "handlers/data_cache.hpp"

/// @brief The tests look into the read cache of the calling thread
class TestDataCache : public DataCache {
  public:
    static ReadCache &reads() { return data_cache->*(&TestDataCache::_reads); }

    /// @brief Destroy the data cache of the calling thread, which removes its shared memory
    static void close() {
        delete data_cache;
        data_cache = nullptr;
    }
};

#endif // CAPIO_TEST_UNIT_POSIX_TEST_DATA_CACHE_HPP

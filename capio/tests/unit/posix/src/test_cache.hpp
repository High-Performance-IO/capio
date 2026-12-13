#ifndef CAPIO_TEST_UNIT_POSIX_TEST_CACHE_HPP
#define CAPIO_TEST_UNIT_POSIX_TEST_CACHE_HPP

#include "handlers/cache.hpp"

/// @brief The tests look into the read cache of the calling thread
class TestCache : public Cache {
  public:
    static ReadCache &reads() { return cache->*(&TestCache::_reads); }

    /// @brief Destroy the caches of the calling thread, which removes its shared memory
    static void close() {
        delete cache;
        cache = nullptr;
    }
};

#endif // CAPIO_TEST_UNIT_POSIX_TEST_CACHE_HPP

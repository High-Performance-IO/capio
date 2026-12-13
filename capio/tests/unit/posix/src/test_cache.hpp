#ifndef CAPIO_TEST_UNIT_POSIX_TEST_CACHE_HPP
#define CAPIO_TEST_UNIT_POSIX_TEST_CACHE_HPP

#include "utils/cache.hpp"

/// @brief The tests look into the read cache of the calling thread
class TestCache : public Cache {
  public:
    static ReadCache &reads() { return cache->*(&TestCache::_reads); }
};

#endif // CAPIO_TEST_UNIT_POSIX_TEST_CACHE_HPP

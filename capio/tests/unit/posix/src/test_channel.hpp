#ifndef CAPIO_TEST_UNIT_POSIX_TEST_CHANNEL_HPP
#define CAPIO_TEST_UNIT_POSIX_TEST_CHANNEL_HPP

#include "handlers/capio_server_channel.hpp"

/**
 * There is no server in the unit tests: they reach the queues of the channel of the calling thread,
 * to read the requests the client sent and to write the answers it waits for.
 */
class TestChannel : public CapioServerChannel {
  public:
    static CircularBuffer<char> &requests() { return current->*(&TestChannel::_requests); }

    static CircularBuffer<off_t> &responses() { return current->*(&TestChannel::_responses); }

    /// @brief Destroy the channel of the calling thread, which removes its shared memory
    static void close() {
        delete current;
        current = nullptr;
    }
};

#endif // CAPIO_TEST_UNIT_POSIX_TEST_CHANNEL_HPP

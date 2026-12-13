#ifndef CAPIO_TEST_UNIT_POSIX_TEST_CLIENT_REQUESTS_HPP
#define CAPIO_TEST_UNIT_POSIX_TEST_CLIENT_REQUESTS_HPP

#include "handlers/client_requests.hpp"

/**
 * There is no server in the unit tests: they reach the queues of the requests of the calling
 * thread, to read the requests the client sent and to write the answers it waits for.
 */
class TestClientRequests : public ClientRequests {
  public:
    static CircularBuffer<char> &requests() {
        return client_requests->*(&TestClientRequests::_requests);
    }

    static CircularBuffer<off_t> &responses() {
        return client_requests->*(&TestClientRequests::_responses);
    }

    /// @brief Destroy the requests of the calling thread, which removes its shared memory
    static void close() {
        delete client_requests;
        client_requests = nullptr;
    }
};

#endif // CAPIO_TEST_UNIT_POSIX_TEST_CLIENT_REQUESTS_HPP

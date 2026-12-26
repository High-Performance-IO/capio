#ifndef CAPIO_TEST_UNIT_POSIX_TEST_CLIENT_REQUESTS_HPP
#define CAPIO_TEST_UNIT_POSIX_TEST_CLIENT_REQUESTS_HPP

#include <string>

#include <semaphore.h>
#include <sys/mman.h>

#include "common/constants.hpp"
#include "common/env.hpp"
#include "utils/client_requests.hpp"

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

    /// @brief Unlink the shared request queue and its semaphores between unit tests
    static void unlinkRequests() {
        const auto workflow = get_capio_workflow_name();
        const auto base     = std::string(SHM_COMM_CHAN_NAME);
        shm_unlink((workflow + "_" + base).c_str());
        shm_unlink((workflow + SHM_FIRST_ELEM + base).c_str());
        shm_unlink((workflow + SHM_LAST_ELEM + base).c_str());
        sem_unlink((workflow + SHM_MUTEX_PREFIX + base).c_str());
        sem_unlink((workflow + SHM_SEM_ELEMS + base).c_str());
        sem_unlink((workflow + SHM_SEM_EMPTY + base).c_str());
    }
};

#endif // CAPIO_TEST_UNIT_POSIX_TEST_CLIENT_REQUESTS_HPP

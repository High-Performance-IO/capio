#ifndef CAPIO_SERVER_TESTS_SEMAPHORE_VALUE_HPP
#define CAPIO_SERVER_TESTS_SEMAPHORE_VALUE_HPP

#include <semaphore.h>

/// @brief The value of @p semaphore, which only the caller takes from meanwhile. It stands for
/// sem_getvalue, that macOS does not implement.
inline int semaphore_value(sem_t *semaphore) {
    int value = 0;
    while (sem_trywait(semaphore) == 0) {
        ++value;
    }
    for (int i = 0; i < value; ++i) {
        sem_post(semaphore);
    }
    return value;
}

#endif // CAPIO_SERVER_TESTS_SEMAPHORE_VALUE_HPP

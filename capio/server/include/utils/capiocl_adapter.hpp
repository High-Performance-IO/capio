/**
 * @file capiocl_adapter.hpp
 * @brief Read-only accessor for the server's CAPIO-CL workflow engine.
 */
#ifndef CAPIO_CAPIOCL_ADAPTER_HPP
#define CAPIO_CAPIOCL_ADAPTER_HPP

#include "capiocl.hpp"
#include "capiocl/engine.h"

/**
 * @brief Read-only accessor for the process-wide `capiocl::engine::Engine` instance.
 *
 * The underlying `capio_cl_engine` pointer is defined in `capio_server.cpp` (and server unit-test
 * mains). Exposing it through a `const` reference ensures regular server components only query
 * workflow rules, producers, and commit state, while startup and explicit commit-mutation sites
 * handle the writable pointer separately.
 */
class CapioCLEngine final {
  public:
    /**
     * @brief Get a read-only reference to the active CAPIO-CL engine.
     * @return Immutable reference to `*capio_cl_engine`.
     */
    const static capiocl::engine::Engine &get();
};

#endif // CAPIO_CAPIOCL_ADAPTER_HPP
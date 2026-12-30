/**
 * @file remote/backend/include.hpp
 * @brief Umbrella header including all compiled `Backend` implementations.
 *
 * Always includes `NoneBackend` and `MTCLBackend`, and conditionally includes `MPIBackend` /
 * `MPISYNCBackend` (when `CAPIO_HAS_MPI` is defined) and `TailnetBackend` (when
 * `CAPIO_HAS_TAILNET` is defined).
 */
#ifndef CAPIO_SERVER_REMOTE_BACKEND_INCLUDE_HPP
#define CAPIO_SERVER_REMOTE_BACKEND_INCLUDE_HPP

#ifdef CAPIO_HAS_MPI
#include "mpi.hpp"
#endif
#include "mtcl.hpp"
#include "none.hpp"
#ifdef CAPIO_HAS_TAILNET
#include "tailnet.hpp"
#endif

#endif // CAPIO_SERVER_REMOTE_BACKEND_INCLUDE_HPP

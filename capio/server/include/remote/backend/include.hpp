#ifndef CAPIO_SERVER_REMOTE_BACKEND_INCLUDE_HPP
#define CAPIO_SERVER_REMOTE_BACKEND_INCLUDE_HPP
/*
 * Include here all backend classes
 */

#ifdef CAPIO_HAS_MPI
#include "mpi.hpp"
#endif
#include "mtcl.hpp"
#include "none.hpp"
#ifdef CAPIO_HAS_TAILNET
#include "tailnet.hpp"
#endif

#endif // CAPIO_SERVER_REMOTE_BACKEND_INCLUDE_HPP

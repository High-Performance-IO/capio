/**
 * @file remote/discovery/include.hpp
 * @brief Umbrella header including all compiled `DiscoveryInterface` implementations.
 *
 * Always includes `FSDiscoveryInterface` and `MulticastDiscoveryInterface`, and conditionally
 * includes `HeadscaleDiscoveryInterface` when `CAPIO_HAS_TAILNET` is defined.
 */
#ifndef CAPIO_DISCOVERY_INCLUDE_HPP
#define CAPIO_DISCOVERY_INCLUDE_HPP

#include "fs.hpp"
#ifdef CAPIO_HAS_TAILNET
#include "headscale.hpp"
#endif
#include "multicast.hpp"

#endif // CAPIO_DISCOVERY_INCLUDE_HPP

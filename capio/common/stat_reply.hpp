#ifndef CAPIO_COMMON_STAT_REPLY_HPP
#define CAPIO_COMMON_STAT_REPLY_HPP

#include <array>
#include <sys/stat.h>
#include <sys/types.h>

/**
 * The server answers a stat with a struct stat, of which it sets st_size, st_mode, st_uid and
 * st_gid. A st_size of -1 (no such file) or CAPIO_REPLY_EXCLUDED means the rest is not set. The
 * reply queue carries off64_t values, so the struct travels as several of them.
 */
using StatReply = std::array<off64_t, sizeof(struct stat) / sizeof(off64_t)>;

static_assert(sizeof(StatReply) == sizeof(struct stat));

#endif // CAPIO_COMMON_STAT_REPLY_HPP

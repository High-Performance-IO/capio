#ifndef CAPIO_COMMON_KERNEL_COMPAT_HPP
#define CAPIO_COMMON_KERNEL_COMPAT_HPP

/*
 * Constants that older kernel headers and C libraries (e.g. those of RHEL 8) do not have
 */
#include <fcntl.h>

#if __has_include(<linux/close_range.h>)
#include <linux/close_range.h>
#endif
#ifndef CLOSE_RANGE_CLOEXEC
#define CLOSE_RANGE_CLOEXEC (1U << 2)
#endif

// glibc before 2.34 names it RWF_WRITE_LIFE_NOT_SET
#ifndef RWH_WRITE_LIFE_NOT_SET
#define RWH_WRITE_LIFE_NOT_SET 0
#endif

#endif // CAPIO_COMMON_KERNEL_COMPAT_HPP

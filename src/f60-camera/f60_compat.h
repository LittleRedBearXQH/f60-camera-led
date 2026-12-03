/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef F60_COMPAT_H
#define F60_COMPAT_H
#include <linux/timekeeping.h>
#include <linux/vmalloc.h>
#include <linux/timer.h>
#include <linux/math64.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/pm_wakeup.h>
#include <uapi/linux/time_types.h>
static inline struct __kernel_old_timeval f60_ktime_to_timeval(ktime_t value)
{
    struct __kernel_old_timeval result;
    s32 rem;
    result.tv_sec = div_s64_rem(ktime_to_ns(value), NSEC_PER_SEC, &rem);
    result.tv_usec = rem / NSEC_PER_USEC;
    return result;
}
#endif

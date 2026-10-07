/*
 * so2_clock.h
 * INE5424
 *
 * The two calls of the clock driver, shared by the module and by the library
 * that calls it, so both sides agree on the numbers. Both carry a signed count
 * of nanoseconds.
 *
 *   SO2_CLOCK_GET     the vehicle's synchronised time
 *   SO2_CLOCK_ADJUST  adds a correction to it, which is what the PTP does
 */

#ifndef SO2_CLOCK_H_
#define SO2_CLOCK_H_

#include <linux/ioctl.h>
#include <linux/types.h>

#define SO2_CLOCK_DEVICE "/dev/so2_clock"

#define SO2_CLOCK_GET _IOR('k', 1, __s64)
#define SO2_CLOCK_ADJUST _IOW('k', 2, __s64)

#endif /* SO2_CLOCK_H_ */

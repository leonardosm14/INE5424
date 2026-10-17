/*
 * kernell_clock.h
 * INE5424
 *
 * The two calls of the clock driver, shared by the module and by the library
 * that calls it, so both sides agree on the numbers. Both carry a signed count
 * of nanoseconds.
 *
 *   KERNELL_CLOCK_GET     the vehicle's synchronised time
 *   KERNELL_CLOCK_ADJUST  adds a correction to it, which is what the PTP does
 */

#ifndef KERNELL_CLOCK_H_
#define KERNELL_CLOCK_H_

#include <linux/ioctl.h>
#include <linux/types.h>

#define KERNELL_CLOCK_DEVICE "/dev/kernell_clock"

#define KERNELL_CLOCK_GET _IOR('k', 1, __s64)
#define KERNELL_CLOCK_ADJUST _IOW('k', 2, __s64)

#endif /* KERNELL_CLOCK_H_ */

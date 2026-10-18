/*
 * kernell_gps.h
 * INE5424
 *
 * The two calls of the gps driver, shared by the module and by the library
 * that calls it, so both sides agree on the numbers. Both carry a signed count
 * of nanoseconds.
 *
 *   KERNELL_GPS_GET     the vehicle's synchronised quadrant
 *   KERNELL_GPS_ADJUST  adds a correction to it, which is what the PTP does
 */

#ifndef KERNELL_GPS_H_
#define KERNELL_GPS_H_

#include <linux/ioctl.h>
#include <linux/types.h>

#define KERNELL_GPS_DEVICE "/dev/kernell_gps"

#define KERNELL_GPS_GET _IOR('k', 1, short)

#endif /* KERNELL_GPS_H_ */

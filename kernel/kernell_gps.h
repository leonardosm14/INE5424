/*
 * kernell_gps.h
 * INE5424
 *
 * The call of the gps driver, shared by the module and by the library that
 * calls it, so both sides agree on the number.
 *
 *   KERNELL_GPS_GET     the quadrant, 1 to 4, the vehicle is in
 */

#ifndef KERNELL_GPS_H_
#define KERNELL_GPS_H_

#include <linux/ioctl.h>
#include <linux/types.h>

#define KERNELL_GPS_DEVICE "/dev/kernell_gps"

#define KERNELL_GPS_GET _IOR('k', 1, short)

#endif /* KERNELL_GPS_H_ */

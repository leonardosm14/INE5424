/*
 * kernell_gps.h
 * INE5424
 *
 * The call of the gps driver, shared by the module and by the library that
 * calls it, so both sides agree on the number and on the layout it fills.
 *
 *   KERNELL_GPS_GET     the cell of the grid the vehicle is on, x then y, in metres
 *
 * The grid is KERNELL_GPS_GRID metres on each side, 0 to KERNELL_GPS_GRID - 1.
 * Which quadrant of the grid a position falls in is for the library to say.
 */

#ifndef KERNELL_GPS_H_
#define KERNELL_GPS_H_

#include <linux/ioctl.h>
#include <linux/types.h>

#define KERNELL_GPS_DEVICE "/dev/kernell_gps"

#define KERNELL_GPS_GRID 1000

struct kernell_gps_position {
	__s16 x;
	__s16 y;
};

#define KERNELL_GPS_GET _IOR('k', 1, struct kernell_gps_position)

#endif /* KERNELL_GPS_H_ */

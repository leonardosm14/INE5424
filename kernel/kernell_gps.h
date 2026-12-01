/*
 * kernell_gps.h
 * INE5424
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
#define KERNELL_GPS_SET _IOW('k', 2, struct kernell_gps_position)

#endif /* KERNELL_GPS_H_ */

// SPDX-License-Identifier: GPL-2.0
/*
 * kernell_gps.c
 * INE5424
 *
 * The vehicle's simulated position on a 50 x 50 grid, read through
 * /dev/kernell_gps as the quadrant it falls in:
 *
 *   q1: x 0..24,  y 0..24     q2: x 25..49, y 0..24
 *   q4: x 0..24,  y 25..49    q3: x 25..49, y 25..49
 *
 * The vehicle drives straight toward a random destination at a random speed.
 * On arrival it sets off from there toward a new one. Every process of the VM
 * opens the same device, so they all read one position.
 *
 * Loaded with quadrant=N (1 to 4), the vehicle stays where it is instead of
 * driving: that is how an RSU, which never moves, and a reproducible test
 * place a machine.
 */

#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/mutex.h>
#include <linux/random.h>
#include <linux/timekeeping.h>
#include <linux/uaccess.h>

#include "kernell_gps.h"

#define GRID 50
#define QUADRANT_SIZE 25
#define MAX_SPEED 5

static short kernell_gps_fixed;
module_param_named(quadrant, kernell_gps_fixed, short, 0444);
MODULE_PARM_DESC(quadrant, "stay in this quadrant (1 to 4) instead of driving");

static DEFINE_MUTEX(kernell_gps_lock);
static bool kernell_gps_started;
static time64_t kernell_gps_departure;
static short kernell_gps_start_x;
static short kernell_gps_start_y;
static short kernell_gps_end_x;
static short kernell_gps_end_y;
/* Cells per second, never zero, so every trip ends. */
static short kernell_gps_speed;

static void kernell_gps_new_trip(void) {
	if (!kernell_gps_started) {
		kernell_gps_start_x = get_random_u32_below(GRID);
		kernell_gps_start_y = get_random_u32_below(GRID);
		kernell_gps_started = true;
	} else {
		kernell_gps_start_x = kernell_gps_end_x;
		kernell_gps_start_y = kernell_gps_end_y;
	}
	kernell_gps_end_x = get_random_u32_below(GRID);
	kernell_gps_end_y = get_random_u32_below(GRID);
	kernell_gps_speed = 1 + get_random_u32_below(MAX_SPEED);
	kernell_gps_departure = ktime_get_seconds();
}

/* One axis of the straight line, stopping at the destination. */
static short kernell_gps_axis(short from, short to, time64_t elapsed) {
	s64 travelled = (s64)kernell_gps_speed * elapsed;

	if (from < to) {
		if (travelled >= to - from)
			return to;
		return from + travelled;
	}
	if (travelled >= from - to)
		return to;
	return from - travelled;
}

static long kernell_gps_ioctl(struct file *file, unsigned int cmd, unsigned long arg) {
	short x, y, quadrant;
	time64_t elapsed;

	if (cmd != KERNELL_GPS_GET)
		return -ENOTTY;

	if (kernell_gps_fixed >= 1 && kernell_gps_fixed <= 4)
		return put_user(kernell_gps_fixed, (short __user *)arg);

	mutex_lock(&kernell_gps_lock);
	if (!kernell_gps_started)
		kernell_gps_new_trip();
	elapsed = ktime_get_seconds() - kernell_gps_departure;
	x = kernell_gps_axis(kernell_gps_start_x, kernell_gps_end_x, elapsed);
	y = kernell_gps_axis(kernell_gps_start_y, kernell_gps_end_y, elapsed);
	if (x == kernell_gps_end_x && y == kernell_gps_end_y) {
		kernell_gps_new_trip();
		x = kernell_gps_start_x;
		y = kernell_gps_start_y;
	}
	mutex_unlock(&kernell_gps_lock);

	if (x < QUADRANT_SIZE) {
		if (y < QUADRANT_SIZE)
			quadrant = 1;
		else
			quadrant = 4;
	} else {
		if (y < QUADRANT_SIZE)
			quadrant = 2;
		else
			quadrant = 3;
	}
	return put_user(quadrant, (short __user *)arg);
}

static const struct file_operations kernell_gps_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = kernell_gps_ioctl,
};

static struct miscdevice kernell_gps_device = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "kernell_gps",
	.fops = &kernell_gps_fops,
};

module_misc_device(kernell_gps_device);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("INE5424 simulated gps");

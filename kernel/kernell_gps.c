// SPDX-License-Identifier: GPL-2.0
/*
 * kernell_gps.c
 * INE5424
 *
 * /dev/kernell_gps: the VM's position on the grid. The vehicle drives straight
 * to random destinations, accelerating from rest to halfway and braking to a
 * stop. quadrant=N pins it to that quadrant's centre; route=x0,y0,x1,y1,accel
 * drives one fixed trip and parks.
 */

#include <linux/fs.h>
#include <linux/math.h>
#include <linux/math64.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/mutex.h>
#include <linux/random.h>
#include <linux/timekeeping.h>
#include <linux/uaccess.h>

#include "kernell_gps.h"

#define GRID KERNELL_GPS_GRID
#define QUADRANT_CENTER (GRID / 4)
#define MIN_TRIP 200
/* Millimetres per second squared: from 2 to 5 m/s^2, a road car. */
#define MIN_ACCEL 2000
#define MAX_ACCEL 5000

static short kernell_gps_fixed;
module_param_named(quadrant, kernell_gps_fixed, short, 0444);
MODULE_PARM_DESC(quadrant, "stay in this quadrant (1 to 4) instead of driving");

/* x0,y0,x1,y1,accel: one trip, the same on every boot, then parked at x1,y1. */
static short kernell_gps_route[5];
static int kernell_gps_route_count;
module_param_array_named(route, kernell_gps_route, short, &kernell_gps_route_count, 0444);
MODULE_PARM_DESC(route, "drive once from x0,y0 to x1,y1 at accel mm/s^2, then stop");

/* Estado inicial opcional vindo do CSV: x0, y0, speed0 (mm/s), heading_urad, accel0 (mm/s^2) */
static int kernell_gps_init_state[5];
static int kernell_gps_init_state_count;
module_param_array_named(init_state, kernell_gps_init_state, int, &kernell_gps_init_state_count, 0444);
MODULE_PARM_DESC(init_state, "x0,y0,speed0_mm_s,heading_urad,accel0_mm_s2");

static DEFINE_MUTEX(kernell_gps_lock);
static bool kernell_gps_started;
static bool kernell_gps_arrived;
static bool kernell_gps_kinematic_mode;
static u32 kernell_gps_accel;
static u64 kernell_gps_departure;
/* Time to the halfway point, where the vehicle stops accelerating and brakes. */
static u64 kernell_gps_half;
/* The length of the trip, in millimetres. */
static u64 kernell_gps_trip;
static short kernell_gps_start_x;
static short kernell_gps_start_y;
static short kernell_gps_end_x;
static short kernell_gps_end_y;/* Estado cinemático interno (em mm, mm/s, mm/s^2 e microrradianos) */
static s64 kin_x_mm;
static s64 kin_y_mm;
static s64 kin_speed_mm_s;
static s64 kin_heading_urad;
static s64 kin_accel_mm_s2;
static u64 kin_last_ms;

/* Aproximação trigonométrica inteira em ponto fixo (escala 1e6) para heading em urad */
static s64 kin_cos_scaled(s64 angle_urad) {
	const s64 two_pi = 6283185LL;
	const s64 pi = 3141593LL;
	const s64 half_pi = 1570796LL;
	s64 a = angle_urad % two_pi;
	s64 sign = 1;
	s64 x2;

	if (a < 0)
		a += two_pi;
	if (a > pi)
		a = two_pi - a;
	if (a > half_pi) {
		a = pi - a;
		sign = -1;
	}
	/* cos(a) ≈ 1 - a^2/2 + a^4/24 (a em radianos * 1e6) */
	x2 = div64_s64(a * a, 1000000LL);
	return sign * (1000000LL - div64_s64(x2, 2LL) + div64_s64(div64_s64(x2 * x2, 1000000LL), 24LL));
}

static s64 kin_sin_scaled(s64 angle_urad) {
	const s64 half_pi = 1570796LL;
	return kin_cos_scaled(half_pi - angle_urad);
}

static void kin_step_to(u64 now_ms) {
	s64 dt_ms, ds_mm;

	if (now_ms <= kin_last_ms)
		return;
	dt_ms = (s64)(now_ms - kin_last_ms);
	/* ds = v0*dt + 0.5*a*dt^2 (dt em ms -> dividir por 1e3 e 1e6 respectivamente) */
	ds_mm = div64_s64(kin_speed_mm_s * dt_ms, 1000LL) +
		div64_s64(kin_accel_mm_s2 * dt_ms * dt_ms, 2000000LL);

	kin_x_mm += div64_s64(ds_mm * kin_cos_scaled(kin_heading_urad), 1000000LL);
	kin_y_mm += div64_s64(ds_mm * kin_sin_scaled(kin_heading_urad), 1000000LL);
	kin_speed_mm_s += div64_s64(kin_accel_mm_s2 * dt_ms, 1000LL);
	if (kin_speed_mm_s < 0)
		kin_speed_mm_s = 0;
	kin_last_ms = now_ms;
}

static u64 kernell_gps_now_ms(void) {
	return div_u64(ktime_get_ns(), NSEC_PER_MSEC);
}

static bool kernell_gps_routed(void) {
	return kernell_gps_route_count == 5;
}

static bool kernell_gps_has_init_state(void) {
	return kernell_gps_init_state_count == 5;
}

static short kernell_gps_on_grid(short value) {
	return clamp_t(short, value, 0, GRID - 1);
}

/* Starts from where the last trip ended, or from anywhere the first time. */
static void kernell_gps_new_trip(void) {
	s64 dx, dy;

	if (kernell_gps_routed()) {
		kernell_gps_start_x = kernell_gps_on_grid(kernell_gps_route[0]);
		kernell_gps_start_y = kernell_gps_on_grid(kernell_gps_route[1]);
		kernell_gps_end_x = kernell_gps_on_grid(kernell_gps_route[2]);
		kernell_gps_end_y = kernell_gps_on_grid(kernell_gps_route[3]);
		kernell_gps_accel = clamp_t(u32, kernell_gps_route[4], MIN_ACCEL, MAX_ACCEL);
		kernell_gps_started = true;
		dx = kernell_gps_end_x - kernell_gps_start_x;
		dy = kernell_gps_end_y - kernell_gps_start_y;
		goto timed;
	}

	if (!kernell_gps_started) {
		kernell_gps_start_x = get_random_u32_below(GRID);
		kernell_gps_start_y = get_random_u32_below(GRID);
		kernell_gps_accel = MIN_ACCEL + get_random_u32_below(MAX_ACCEL - MIN_ACCEL + 1);
		kernell_gps_started = true;
	} else {
		kernell_gps_start_x = kernell_gps_end_x;
		kernell_gps_start_y = kernell_gps_end_y;
	}
	do {
		kernell_gps_end_x = get_random_u32_below(GRID);
		kernell_gps_end_y = get_random_u32_below(GRID);
		dx = kernell_gps_end_x - kernell_gps_start_x;
		dy = kernell_gps_end_y - kernell_gps_start_y;
	} while (dx * dx + dy * dy < (s64)MIN_TRIP * MIN_TRIP);

timed:
	kernell_gps_trip = int_sqrt((unsigned long)(dx * dx + dy * dy) * 1000000UL);
	/* Half the way at a constant acceleration: d / 2 = a * T^2 / 2. */
	kernell_gps_half = int_sqrt(div64_u64(kernell_gps_trip * 1000000ULL, kernell_gps_accel));
}

/* How far along the straight line, in millimetres, after this many milliseconds. */
static u64 kernell_gps_travelled(u64 elapsed) {
	u64 left;

	if (elapsed <= kernell_gps_half)
		return div64_u64((u64)kernell_gps_accel * elapsed * elapsed, 2000000ULL);
	left = 2 * kernell_gps_half - elapsed;
	return kernell_gps_trip - div64_u64((u64)kernell_gps_accel * left * left, 2000000ULL);
}

static short kernell_gps_axis(short from, short to, u64 travelled) {
	return from + div64_s64((s64)(to - from) * travelled, kernell_gps_trip);
}

/* The centre of a quadrant, numbered as in the header comment. */
static void kernell_gps_centre(short quadrant, struct kernell_gps_position *position) {
	position->x = QUADRANT_CENTER;
	position->y = QUADRANT_CENTER;
	if (quadrant == 2 || quadrant == 3)
		position->x += GRID / 2;
	if (quadrant == 3 || quadrant == 4)
		position->y += GRID / 2;
}

static long kernell_gps_ioctl(struct file *file, unsigned int cmd, unsigned long arg) {
	struct kernell_gps_position position;
	u64 now, elapsed, travelled;

	if (cmd != KERNELL_GPS_GET)
		return -ENOTTY;

	if (kernell_gps_fixed >= 1 && kernell_gps_fixed <= 4) {
		kernell_gps_centre(kernell_gps_fixed, &position);
		if (copy_to_user((void __user *)arg, &position, sizeof(position)))
			return -EFAULT;
		return 0;
	}

	mutex_lock(&kernell_gps_lock);
	now = kernell_gps_now_ms();
	
	if (kernell_gps_has_init_state()) {
		if (!kernell_gps_started) {
			kin_x_mm = (s64)kernell_gps_init_state[0] * 1000LL;
			kin_y_mm = (s64)kernell_gps_init_state[1] * 1000LL;
			kin_speed_mm_s = kernell_gps_init_state[2];
			kin_heading_urad = kernell_gps_init_state[3];
			kin_accel_mm_s2 = kernell_gps_init_state[4];
			kin_last_ms = now;
			kernell_gps_kinematic_mode = true;
			kernell_gps_started = true;
		} else {
			kin_step_to(now);
		}
		position.x = kernell_gps_on_grid((short)div64_s64(kin_x_mm, 1000LL));
		position.y = kernell_gps_on_grid((short)div64_s64(kin_y_mm, 1000LL));
		mutex_unlock(&kernell_gps_lock);

		if (copy_to_user((void __user *)arg, &position, sizeof(position)))
			return -EFAULT;
		return 0;
	}
	
	if (!kernell_gps_started) {
		kernell_gps_new_trip();
		kernell_gps_departure = now;
	}
	/* Each trip leaves the instant the last one arrived, whenever it is asked. */
	while (!kernell_gps_arrived && now - kernell_gps_departure >= 2 * kernell_gps_half) {
		if (kernell_gps_routed()) {
			kernell_gps_arrived = true;
			break;
		}
		kernell_gps_departure += 2 * kernell_gps_half;
		kernell_gps_new_trip();
	}
	if (kernell_gps_arrived) {
		position.x = kernell_gps_end_x;
		position.y = kernell_gps_end_y;
	} else {
		elapsed = now - kernell_gps_departure;
		travelled = kernell_gps_travelled(elapsed);
		position.x = kernell_gps_axis(kernell_gps_start_x, kernell_gps_end_x, travelled);
		position.y = kernell_gps_axis(kernell_gps_start_y, kernell_gps_end_y, travelled);
	}
	mutex_unlock(&kernell_gps_lock);

	if (copy_to_user((void __user *)arg, &position, sizeof(position)))
		return -EFAULT;
	return 0;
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

// SPDX-License-Identifier: GPL-2.0
/*
 * kernell_gps.c
 * INE5424
 *
 * The vehicle's logical position, the one the PTP adjusts. It is based in the kernel's own
 * time, ktime_get_ns(), plus an offset kept here, and it is read and corrected
 * through /dev/kernell_gps. The kernel's gps is never set: stepping it back
 * would show every other service on the machine time going backwards, while an
 * offset added on top only ever changes what this driver answers.
 *
 * Every process of the VM opens the same device, so they all read one time.
 *
 * The answer never goes back nor repeats, for the whole VM: it is the corrected
 * time or the last answer plus one nanosecond, whichever is later. A backward
 * correction therefore holds the gps until the kernel's time catches up, and
 * no message stamped after another can carry an earlier or equal time.
 */

#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/timekeeping.h>
#include <linux/uaccess.h>
#include <linux/random.h> 
// quadrantes: q1(x:0 a 24, y: 0, 24); q2(x:25 a 49, y: 0, 24); 
//             q4(x:0 a 24, y: 25, 49); q3(x:25 a 49, y: 25, 49); 
#include "kernell_gps.h"

static DEFINE_MUTEX(kernell_gps_lock);
static current_quadrant = -1;
static s64 kernell_gps_start_x;
static s64 kernell_gps_start_y;
static s64 kernell_gps_end_x;
static s64 kernell_gps_end_y;
static s64 kernell_gps_speed;

// sorteia os elementos para a primeira partida ou apos chegar no destino
static void first_quadrant() {
    kernell_gps_start_x = get_random_u32() % 50;
    kernell_gps_start_y = get_random_u32() % 50;
    kernell_gps_end_x = get_random_u32() % 50;
    kernell_gps_end_y = get_random_u32() % 50;
    kernell_gps_speed = get_random_u32() % 6;
}

// calcula o deslocamento
static void first_quadrant() {
    kernell_gps_start_x = get_random_u32() % 50;
    kernell_gps_start_y = get_random_u32() % 50;
    kernell_gps_end_x = get_random_u32() % 50;
    kernell_gps_end_y = get_random_u32() % 50;
    kernell_gps_speed = get_random_u32() % 6;
}

static long kernell_gps_ioctl(struct file *file, unsigned int cmd, unsigned long arg) {
	if (cmd != GPS_GET_LOCATION)
        return -ENOTTY;

    mutex_lock(&gps_lock);
    s64 quad, x, y;
    s64 time = (s64)ktime_get_ns() * 1e9;
    if (kernell_gps_start_x < kernell_gps_end_x) {
        x = kernell_gps_start_x + kernell_gps_speed * time;
    } else {
        x = kernell_gps_start_x - kernell_gps_speed * time;
    }
    if (kernell_gps_start_y < kernell_gps_end_y) {
        x = kernell_gps_start_y + kernell_gps_speed * time;
    } else {
        x = kernell_gps_start_y - kernell_gps_speed * time;
    }
    if (current_quadrant < 0 || ( // não iniciou OU alcançou/ultrapassou o destino
    ((kernell_gps_start_x < kernell_gps_end_x && x >= kernell_gps_end_x) ||
    (kernell_gps_start_x >= kernell_gps_end_x && x <= kernell_gps_end_x)) 
    && 
    ((kernell_gps_start_y < kernell_gps_end_y && y >= kernell_gps_end_y) ||
    (kernell_gps_start_y >= kernell_gps_end_y && y <= kernell_gps_end_y))
    )) { 
        first_quadrant();
        x = kernell_gps_start_x;
        y = kernell_gps_start_y;
    } 
    
    if (x > 24 && y > 24) {
        current_quadrant = 3;
    } else if (x > 24 && y < 25) {
        current_quadrant = 2;
    } else if (x < 25 && y > 24) {
        current_quadrant = 4;
    } else if (x < 25 && y < 25) {
        current_quadrant = 1;
    }
    
    quad = current_quadrant;
    mutex_unlock(&gps_lock);
    return put_user(value, (s64 __user *)arg);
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
MODULE_DESCRIPTION("INE5424 logical gps adjusted by the PTP");

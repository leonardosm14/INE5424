// SPDX-License-Identifier: GPL-2.0
/*
 * kernell_clock.c
 * INE5424
 *
 * /dev/kernell_clock: ktime_get_ns() plus an offset the PTP adjusts. It never
 * goes back nor repeats: after a backward correction it holds until the
 * kernel's time catches up.
 */

#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/timekeeping.h>
#include <linux/uaccess.h>

#include "kernell_clock.h"

static DEFINE_MUTEX(kernell_clock_lock);
static s64 kernell_clock_offset;
static s64 kernell_clock_last;

static long kernell_clock_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	s64 value;

	switch (cmd) {
	case KERNELL_CLOCK_GET:
		mutex_lock(&kernell_clock_lock);
		value = (s64)ktime_get_ns() + kernell_clock_offset;
		if (value <= kernell_clock_last)
			value = kernell_clock_last + 1;
		kernell_clock_last = value;
		mutex_unlock(&kernell_clock_lock);
		return put_user(value, (s64 __user *)arg);
	case KERNELL_CLOCK_ADJUST:
		if (get_user(value, (s64 __user *)arg))
			return -EFAULT;
		mutex_lock(&kernell_clock_lock);
		kernell_clock_offset += value;
		mutex_unlock(&kernell_clock_lock);
		return 0;
	default:
		return -ENOTTY;
	}
}

static const struct file_operations kernell_clock_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = kernell_clock_ioctl,
};

static struct miscdevice kernell_clock_device = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "kernell_clock",
	.fops = &kernell_clock_fops,
};

module_misc_device(kernell_clock_device);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("INE5424 logical clock adjusted by the PTP");

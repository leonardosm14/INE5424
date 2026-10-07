// SPDX-License-Identifier: GPL-2.0
/*
 * so2_clock.c
 * INE5424
 *
 * The vehicle's logical clock, the one the PTP adjusts. It is the kernel's own
 * time, ktime_get_ns(), plus an offset kept here, and it is read and corrected
 * through /dev/so2_clock. The kernel's clock is never set: stepping it back
 * would show every other service on the machine time going backwards, while an
 * offset added on top only ever changes what this driver answers.
 *
 * Every process of the VM opens the same device, so they all read one time.
 *
 * The answer never goes back nor repeats, for the whole VM: it is the corrected
 * time or the last answer plus one nanosecond, whichever is later. A backward
 * correction therefore holds the clock until the kernel's time catches up, and
 * no message stamped after another can carry an earlier or equal time.
 */

#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/timekeeping.h>
#include <linux/uaccess.h>

#include "so2_clock.h"

static DEFINE_MUTEX(so2_clock_lock);
static s64 so2_clock_offset;
static s64 so2_clock_last;

static long so2_clock_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	s64 value;

	switch (cmd) {
	case SO2_CLOCK_GET:
		mutex_lock(&so2_clock_lock);
		value = (s64)ktime_get_ns() + so2_clock_offset;
		if (value <= so2_clock_last)
			value = so2_clock_last + 1;
		so2_clock_last = value;
		mutex_unlock(&so2_clock_lock);
		return put_user(value, (s64 __user *)arg);
	case SO2_CLOCK_ADJUST:
		if (get_user(value, (s64 __user *)arg))
			return -EFAULT;
		mutex_lock(&so2_clock_lock);
		so2_clock_offset += value;
		mutex_unlock(&so2_clock_lock);
		return 0;
	default:
		return -ENOTTY;
	}
}

static const struct file_operations so2_clock_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = so2_clock_ioctl,
};

static struct miscdevice so2_clock_device = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "so2_clock",
	.fops = &so2_clock_fops,
};

module_misc_device(so2_clock_device);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("INE5424 logical clock adjusted by the PTP");

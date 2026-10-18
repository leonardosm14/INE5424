// SPDX-License-Identifier: GPL-2.0
/*
 * kernell_clock.c
 * INE5424
 *
 * The vehicle's logical clock, the one the PTP adjusts. It is the kernel's own
 * time, ktime_get_ns(), plus an offset kept here, and it is read and corrected
 * through /dev/kernell_clock. The kernel's clock is never set: stepping it back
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

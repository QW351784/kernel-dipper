// SPDX-License-Identifier: GPL-2.0-only
/*
 * Minimal SSC (SLPI sensor core) userspace interface for Xiaomi Mi 8.
 *
 * The vendor driver mainly exposes /dev/sensors for the sensor HAL's
 * 32 kHz timestamp query.  The sensor data path itself is QMI, handled by
 * qmi_interface.c; SLPI firmware is loaded by the qcom_q6v5_pas node
 * (&slpi_pas).  This driver deliberately does not load or restart SLPI
 * again, so it cannot race the PAS driver.
 */

#include <linux/fs.h>
#include <linux/ioctl.h>
#include <linux/miscdevice.h>
#include <linux/math.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <asm/arch_timer.h>

#define DSPS_IOCTL_MAGIC 'd'
#define DSPS_IOCTL_ON			_IO(DSPS_IOCTL_MAGIC, 1)
#define DSPS_IOCTL_OFF			_IO(DSPS_IOCTL_MAGIC, 2)
#define DSPS_IOCTL_READ_SLOW_TIMER	_IOR(DSPS_IOCTL_MAGIC, 3, unsigned int *)
#define DSPS_IOCTL_READ_FAST_TIMER	_IOR(DSPS_IOCTL_MAGIC, 4, unsigned int *)
#define DSPS_IOCTL_RESET		_IO(DSPS_IOCTL_MAGIC, 5)

#define QTICK_DIV_FACTOR 0x249F

static u32 ssc_read_qtimer(void)
{
	u64 val = __arch_counter_get_cntvct();

	/* 19.2 MHz QTimer -> 32 kHz DSPS clock, without 64-bit overflow. */
	val <<= 4;
	do_div(val, QTICK_DIV_FACTOR);

	return (u32)val;
}

static long ssc_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	switch (cmd) {
	case DSPS_IOCTL_ON:
	case DSPS_IOCTL_OFF:
	case DSPS_IOCTL_RESET:
		return 0;
	case DSPS_IOCTL_READ_SLOW_TIMER:
	case DSPS_IOCTL_READ_FAST_TIMER:
		return put_user(ssc_read_qtimer(), (u32 __user *)arg);
	default:
		return -EINVAL;
	}
}

static const struct file_operations ssc_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = ssc_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl = ssc_ioctl,
#endif
};

static struct miscdevice ssc_sensors_dev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "sensors",
	.fops = &ssc_fops,
};

static struct miscdevice ssc_dev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "ssc",
	.fops = &ssc_fops,
};

static int ssc_probe(struct platform_device *pdev)
{
	int ret;

	ret = misc_register(&ssc_sensors_dev);
	if (ret)
		return ret;

	ret = misc_register(&ssc_dev);
	if (ret) {
		misc_deregister(&ssc_sensors_dev);
		return ret;
	}

	dev_info(&pdev->dev, "SSC userspace interface ready (/dev/sensors, /dev/ssc)\n");
	return 0;
}

static void ssc_remove(struct platform_device *pdev)
{
	misc_deregister(&ssc_dev);
	misc_deregister(&ssc_sensors_dev);
}

static const struct of_device_id ssc_of_match[] = {
	{ .compatible = "qcom,msm-ssc-sensors" },
	{ }
};
MODULE_DEVICE_TABLE(of, ssc_of_match);

static struct platform_driver ssc_driver = {
	.probe = ssc_probe,
	.remove = ssc_remove,
	.driver = {
		.name = "qcom-msm-ssc-sensors",
		.of_match_table = ssc_of_match,
	},
};
module_platform_driver(ssc_driver);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Qualcomm SSC sensor timer interface");

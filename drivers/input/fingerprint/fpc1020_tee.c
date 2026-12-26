/*
 * FPC1020 Fingerprint sensor device driver
 *
 * Ported from LineageOS android_kernel_xiaomi_sdm845
 * drivers/input/fingerprint/fpc_tee/fpc1020_tee.c for mainline Linux 7.4.
 *
 * This driver controls the platform resources that the FPC fingerprint
 * sensor needs to operate: regulators, reset/IRQ GPIOs and pinctrl states.
 * Sensor traffic itself is handled by the FPC TEE/TA on the secure side.
 *
 * Copyright (c) 2015 Fingerprint Cards AB <tech@fingerprints.com>
 * Copyright (C) 2018 XiaoMi, Inc.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License Version 2
 * as published by the Free Software Foundation.
 */

#include <linux/atomic.h>
#include <linux/delay.h>
#include <linux/fb.h>
#include <linux/gpio/consumer.h>
#include <linux/interrupt.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_wakeup.h>
#include <linux/pinctrl/consumer.h>
#include <linux/regulator/consumer.h>
#include <linux/sysfs.h>

#define FPC_SCREEN_HOLD_TIME 2000
#define FPC_TTW_HOLD_TIME 2000

#define RESET_LOW_SLEEP_MIN_US 5000
#define RESET_LOW_SLEEP_MAX_US (RESET_LOW_SLEEP_MIN_US + 100)
#define RESET_HIGH_SLEEP1_MIN_US 100
#define RESET_HIGH_SLEEP1_MAX_US (RESET_HIGH_SLEEP1_MIN_US + 100)
#define RESET_HIGH_SLEEP2_MIN_US 5000
#define RESET_HIGH_SLEEP2_MAX_US (RESET_HIGH_SLEEP2_MIN_US + 100)
#define PWR_ON_SLEEP_MIN_US 100
#define PWR_ON_SLEEP_MAX_US (PWR_ON_SLEEP_MIN_US + 900)

/* 6.x 起 fb.h 移除了 FB_EVENT_BLANK，只保留 REGISTERED/UNREGISTERED；
 * 与 Goodix 驱动相同，保留旧值兜底，避免编译失败。
 */
#ifndef FB_EVENT_BLANK
#define FB_EVENT_BLANK 0x0a
#endif

static const char * const pctl_names[] = {
	"fpc1020_reset_reset",
	"fpc1020_reset_active",
};

struct vreg_config {
	const char *name;
	unsigned long vmin;
	unsigned long vmax;
	int ua_load;
};

static const struct vreg_config vreg_conf[] = {
	{ "vdd_ana", 1800000UL, 1800000UL, 6000, },
	{ "fp_vdd_vreg", 3000000UL, 3000000UL, 6000, },
};

struct fpc1020_data {
	struct device *dev;

	struct pinctrl *fingerprint_pinctrl;
	struct pinctrl_state *pinctrl_state[ARRAY_SIZE(pctl_names)];
	struct regulator *vreg[ARRAY_SIZE(vreg_conf)];

	struct wakeup_source *ttw_wl;
	struct wakeup_source *screen_wl;
	struct gpio_desc *irq_gpio;
	struct mutex lock; /* protects exported values and power state */
	bool prepared;
	atomic_t wakeup_enabled;
	int irqf;
	struct notifier_block fb_notifier;
	bool fb_black;
	bool wait_finger_down;
};

static irqreturn_t fpc1020_irq_handler(int irq, void *handle);

static int vreg_setup(struct fpc1020_data *fpc1020, const char *name,
		      bool enable)
{
	struct device *dev = fpc1020->dev;
	struct regulator *vreg;
	size_t i;
	int rc;

	for (i = 0; i < ARRAY_SIZE(fpc1020->vreg); i++) {
		if (!strncmp(vreg_conf[i].name, name, strlen(vreg_conf[i].name)))
			goto found;
	}

	dev_err(dev, "Regulator %s not found\n", name);
	return -EINVAL;

found:
	vreg = fpc1020->vreg[i];
	if (enable) {
		if (!vreg) {
			vreg = regulator_get(dev, name);
			if (IS_ERR(vreg)) {
				dev_err(dev, "Unable to get %s\n", name);
				return PTR_ERR(vreg);
			}
		}
		rc = regulator_enable(vreg);
		if (rc) {
			dev_err(dev, "error enabling %s: %d\n", name, rc);
			regulator_put(vreg);
			vreg = NULL;
		}
		fpc1020->vreg[i] = vreg;
	} else {
		if (vreg) {
			if (regulator_is_enabled(vreg)) {
				regulator_disable(vreg);
				dev_dbg(dev, "disabled %s\n", name);
			}
			regulator_put(vreg);
			fpc1020->vreg[i] = NULL;
		}
		rc = 0;
	}

	return rc;
}

static int select_pin_ctl(struct fpc1020_data *fpc1020, const char *name)
{
	struct device *dev = fpc1020->dev;
	size_t i;
	int rc;

	for (i = 0; i < ARRAY_SIZE(fpc1020->pinctrl_state); i++) {
		if (strcmp(pctl_names[i], name))
			continue;

		rc = pinctrl_select_state(fpc1020->fingerprint_pinctrl,
					  fpc1020->pinctrl_state[i]);
		if (rc)
			dev_err(dev, "cannot select '%s'\n", name);
		return rc;
	}

	dev_err(dev, "%s:'%s' not found\n", __func__, name);
	return -EINVAL;
}

static int hw_reset(struct fpc1020_data *fpc1020)
{
	struct device *dev = fpc1020->dev;
	int rc;

	rc = select_pin_ctl(fpc1020, "fpc1020_reset_active");
	if (rc)
		return rc;

	usleep_range(RESET_HIGH_SLEEP1_MIN_US, RESET_HIGH_SLEEP1_MAX_US);

	rc = select_pin_ctl(fpc1020, "fpc1020_reset_reset");
	if (rc)
		return rc;

	usleep_range(RESET_LOW_SLEEP_MIN_US, RESET_LOW_SLEEP_MAX_US);

	rc = select_pin_ctl(fpc1020, "fpc1020_reset_active");
	if (rc)
		return rc;

	usleep_range(RESET_HIGH_SLEEP2_MIN_US, RESET_HIGH_SLEEP2_MAX_US);

	dev_info(dev, "IRQ after reset %d\n",
		 fpc1020->irq_gpio ? gpiod_get_value(fpc1020->irq_gpio) : -1);
	return 0;
}

static ssize_t hw_reset_set(struct device *dev, struct device_attribute *attr,
			    const char *buf, size_t count)
{
	struct fpc1020_data *fpc1020 = dev_get_drvdata(dev);
	int rc;

	if (strncmp(buf, "reset", strlen("reset")))
		return -EINVAL;

	mutex_lock(&fpc1020->lock);
	rc = hw_reset(fpc1020);
	mutex_unlock(&fpc1020->lock);

	return rc ? rc : count;
}
static DEVICE_ATTR(hw_reset, S_IWUSR, NULL, hw_reset_set);

static int device_prepare(struct fpc1020_data *fpc1020, bool enable)
{
	struct device *dev = fpc1020->dev;
	int rc = 0;
	int irq;

	mutex_lock(&fpc1020->lock);
	if (enable && !fpc1020->prepared) {
		fpc1020->irq_gpio = devm_gpiod_get(dev, "fpc,gpio-irq",
						   GPIOD_IN);
		if (IS_ERR(fpc1020->irq_gpio)) {
			rc = PTR_ERR(fpc1020->irq_gpio);
			fpc1020->irq_gpio = NULL;
			dev_err(dev, "failed to get fpc,gpio-irq: %d\n", rc);
			goto exit;
		}

		irq = gpiod_to_irq(fpc1020->irq_gpio);
		if (irq < 0) {
			rc = irq;
			dev_err(dev, "failed to map fpc irq: %d\n", rc);
			goto err_gpio;
		}

		rc = devm_request_threaded_irq(dev, irq, NULL,
					       fpc1020_irq_handler, fpc1020->irqf,
					       dev_name(dev), fpc1020);
		if (rc) {
			dev_err(dev, "could not request irq %d: %d\n", irq, rc);
			goto err_gpio;
		}
		enable_irq_wake(irq);

		select_pin_ctl(fpc1020, "fpc1020_reset_reset");

		rc = vreg_setup(fpc1020, "vdd_ana", true);
		if (rc)
			goto err_irq;

		usleep_range(PWR_ON_SLEEP_MIN_US, PWR_ON_SLEEP_MAX_US);
		hw_reset(fpc1020);
		fpc1020->prepared = true;
	} else if (!enable && fpc1020->prepared) {
		select_pin_ctl(fpc1020, "fpc1020_reset_reset");
		usleep_range(PWR_ON_SLEEP_MIN_US, PWR_ON_SLEEP_MAX_US);
		vreg_setup(fpc1020, "vdd_ana", false);

		irq = gpiod_to_irq(fpc1020->irq_gpio);
		if (irq >= 0)
			devm_free_irq(dev, irq, fpc1020);
		devm_gpiod_put(dev, fpc1020->irq_gpio);
		fpc1020->irq_gpio = NULL;
		fpc1020->prepared = false;
	}
	goto exit;

err_irq:
	irq = gpiod_to_irq(fpc1020->irq_gpio);
	if (irq >= 0)
		devm_free_irq(dev, irq, fpc1020);
err_gpio:
	devm_gpiod_put(dev, fpc1020->irq_gpio);
	fpc1020->irq_gpio = NULL;
exit:
	mutex_unlock(&fpc1020->lock);
	return rc;
}

static ssize_t device_prepare_set(struct device *dev,
				  struct device_attribute *attr, const char *buf,
				  size_t count)
{
	struct fpc1020_data *fpc1020 = dev_get_drvdata(dev);
	int rc;

	if (!strncmp(buf, "enable", strlen("enable")))
		rc = device_prepare(fpc1020, true);
	else if (!strncmp(buf, "disable", strlen("disable")))
		rc = device_prepare(fpc1020, false);
	else
		return -EINVAL;

	return rc ? rc : count;
}
static DEVICE_ATTR(device_prepare, S_IWUSR, NULL, device_prepare_set);

static ssize_t regulator_enable_set(struct device *dev,
				    struct device_attribute *attr,
				    const char *buf, size_t count)
{
	struct fpc1020_data *fpc1020 = dev_get_drvdata(dev);
	int rc;

	if (!strncmp(buf, "e", strlen("e"))) {
		mutex_lock(&fpc1020->lock);
		rc = vreg_setup(fpc1020, "fp_vdd_vreg", true);
		mutex_unlock(&fpc1020->lock);
	} else if (!strncmp(buf, "d", strlen("d"))) {
		mutex_lock(&fpc1020->lock);
		rc = vreg_setup(fpc1020, "fp_vdd_vreg", false);
		mutex_unlock(&fpc1020->lock);
	} else {
		rc = -EINVAL;
	}

	return rc ? rc : count;
}
static DEVICE_ATTR(regulator_enable, S_IWUSR, NULL, regulator_enable_set);

static ssize_t pinctl_set(struct device *dev, struct device_attribute *attr,
			  const char *buf, size_t count)
{
	struct fpc1020_data *fpc1020 = dev_get_drvdata(dev);
	int rc;

	mutex_lock(&fpc1020->lock);
	rc = select_pin_ctl(fpc1020, buf);
	mutex_unlock(&fpc1020->lock);

	return rc ? rc : count;
}
static DEVICE_ATTR(pinctl_set, S_IWUSR, NULL, pinctl_set);

static ssize_t clk_enable_set(struct device *dev, struct device_attribute *attr,
			      const char *buf, size_t count)
{
	dev_dbg(dev, "clk_enable sysfs node not enabled in platform driver\n");
	return count;
}
static DEVICE_ATTR(clk_enable, S_IWUSR, NULL, clk_enable_set);

static ssize_t wakeup_enable_set(struct device *dev,
				 struct device_attribute *attr,
				 const char *buf, size_t count)
{
	struct fpc1020_data *fpc1020 = dev_get_drvdata(dev);

	mutex_lock(&fpc1020->lock);
	if (!strncmp(buf, "enable", strlen("enable")))
		atomic_set(&fpc1020->wakeup_enabled, 1);
	else if (!strncmp(buf, "disable", strlen("disable")))
		atomic_set(&fpc1020->wakeup_enabled, 0);
	mutex_unlock(&fpc1020->lock);

	return count;
}
static DEVICE_ATTR(wakeup_enable, S_IWUSR, NULL, wakeup_enable_set);

static ssize_t irq_get(struct device *dev, struct device_attribute *attr,
		       char *buf)
{
	struct fpc1020_data *fpc1020 = dev_get_drvdata(dev);
	int irq = fpc1020->irq_gpio ? gpiod_get_value(fpc1020->irq_gpio) : 0;

	return scnprintf(buf, PAGE_SIZE, "%i\n", irq);
}

static ssize_t irq_ack(struct device *dev, struct device_attribute *attr,
		       const char *buf, size_t count)
{
	return count;
}
static DEVICE_ATTR(irq, S_IRUSR | S_IWUSR, irq_get, irq_ack);

static ssize_t fingerdown_wait_set(struct device *dev,
				   struct device_attribute *attr,
				   const char *buf, size_t count)
{
	struct fpc1020_data *fpc1020 = dev_get_drvdata(dev);

	if (!strncmp(buf, "enable", strlen("enable")) && fpc1020->prepared)
		fpc1020->wait_finger_down = true;
	else if (!strncmp(buf, "disable", strlen("disable")) &&
		 fpc1020->prepared)
		fpc1020->wait_finger_down = false;
	else
		return -EINVAL;

	return count;
}
static DEVICE_ATTR(fingerdown_wait, S_IWUSR, NULL, fingerdown_wait_set);

static ssize_t irq_enable_set(struct device *dev, struct device_attribute *attr,
			      const char *buf, size_t count)
{
	struct fpc1020_data *fpc1020 = dev_get_drvdata(dev);
	int irq;

	if (!fpc1020->irq_gpio)
		return -ENODEV;

	irq = gpiod_to_irq(fpc1020->irq_gpio);
	if (irq < 0)
		return irq;

	mutex_lock(&fpc1020->lock);
	if (!strncmp(buf, "1", strlen("1")))
		enable_irq(irq);
	else if (!strncmp(buf, "0", strlen("0")))
		disable_irq(irq);
	mutex_unlock(&fpc1020->lock);

	return count;
}
static DEVICE_ATTR(irq_enable, S_IWUSR | S_IRUSR | S_IRGRP | S_IWGRP,
		   NULL, irq_enable_set);

static ssize_t screen_status_get(struct device *dev,
				 struct device_attribute *attr, char *buf)
{
	struct fpc1020_data *fpc1020 = dev_get_drvdata(dev);

	return scnprintf(buf, PAGE_SIZE, "%d\n", fpc1020->fb_black ? 0 : 1);
}
static DEVICE_ATTR(screen_status, S_IRUSR | S_IRGRP, screen_status_get, NULL);

static struct attribute *attributes[] = {
	&dev_attr_pinctl_set.attr,
	&dev_attr_device_prepare.attr,
	&dev_attr_regulator_enable.attr,
	&dev_attr_hw_reset.attr,
	&dev_attr_wakeup_enable.attr,
	&dev_attr_clk_enable.attr,
	&dev_attr_irq_enable.attr,
	&dev_attr_irq.attr,
	&dev_attr_screen_status.attr,
	&dev_attr_fingerdown_wait.attr,
	NULL
};

static const struct attribute_group attribute_group = {
	.attrs = attributes,
};

static irqreturn_t fpc1020_irq_handler(int irq, void *handle)
{
	struct fpc1020_data *fpc1020 = handle;

	dev_dbg(fpc1020->dev, "%s\n", __func__);

	if (atomic_read(&fpc1020->wakeup_enabled) && fpc1020->ttw_wl)
		__pm_wakeup_event(fpc1020->ttw_wl, FPC_TTW_HOLD_TIME);

	sysfs_notify(&fpc1020->dev->kobj, NULL, dev_attr_irq.attr.name);
	if (fpc1020->wait_finger_down && fpc1020->fb_black &&
	    fpc1020->prepared) {
		fpc1020->wait_finger_down = false;
		pr_debug("%s: finger down while screen off\n", __func__);
	}

	return IRQ_HANDLED;
}

static int fpc_fb_notif_callback(struct notifier_block *nb,
				 unsigned long val, void *data)
{
	struct fpc1020_data *fpc1020 = container_of(nb, struct fpc1020_data,
						   fb_notifier);
	struct fb_event *evdata = data;
	unsigned int blank;

	if (!fpc1020 || fpc1020->prepared == false)
		return 0;

	if (evdata && evdata->data && val == FB_EVENT_BLANK) {
		blank = *(int *)evdata->data;
		switch (blank) {
		case FB_BLANK_POWERDOWN:
			fpc1020->fb_black = true;
			if (fpc1020->screen_wl)
				__pm_wakeup_event(fpc1020->screen_wl,
						  FPC_SCREEN_HOLD_TIME);
			sysfs_notify(&fpc1020->dev->kobj, NULL,
				     dev_attr_screen_status.attr.name);
			break;
		case FB_BLANK_UNBLANK:
			fpc1020->fb_black = false;
			if (fpc1020->screen_wl)
				__pm_wakeup_event(fpc1020->screen_wl,
						  FPC_SCREEN_HOLD_TIME);
			sysfs_notify(&fpc1020->dev->kobj, NULL,
				     dev_attr_screen_status.attr.name);
			break;
		default:
			break;
		}
	}

	return NOTIFY_OK;
}

static int fpc1020_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct fpc1020_data *fpc1020;
	struct device_node *np = dev->of_node;
	size_t i;
	int rc;

	fpc1020 = devm_kzalloc(dev, sizeof(*fpc1020), GFP_KERNEL);
	if (!fpc1020)
		return -ENOMEM;

	fpc1020->dev = dev;
	platform_set_drvdata(pdev, fpc1020);

	if (!np) {
		dev_err(dev, "no of node found\n");
		return -EINVAL;
	}

	fpc1020->fingerprint_pinctrl = devm_pinctrl_get(dev);
	if (IS_ERR(fpc1020->fingerprint_pinctrl)) {
		rc = PTR_ERR(fpc1020->fingerprint_pinctrl);
		if (rc == -EPROBE_DEFER)
			return rc;
		dev_err(dev, "Target does not use pinctrl\n");
		return rc;
	}

	for (i = 0; i < ARRAY_SIZE(fpc1020->pinctrl_state); i++) {
		const char *n = pctl_names[i];
		struct pinctrl_state *state;

		state = pinctrl_lookup_state(fpc1020->fingerprint_pinctrl, n);
		if (IS_ERR(state)) {
			dev_err(dev, "cannot find '%s'\n", n);
			return -EINVAL;
		}
		dev_info(dev, "found pin control %s\n", n);
		fpc1020->pinctrl_state[i] = state;
	}

	atomic_set(&fpc1020->wakeup_enabled, 1);
	fpc1020->irqf = IRQF_TRIGGER_RISING | IRQF_ONESHOT | IRQF_NO_SUSPEND;
	mutex_init(&fpc1020->lock);

	fpc1020->ttw_wl = wakeup_source_register(dev, "fpc_ttw_wl");
	fpc1020->screen_wl = wakeup_source_register(dev, "fpc_screen_wl");

	rc = sysfs_create_group(&dev->kobj, &attribute_group);
	if (rc) {
		dev_err(dev, "could not create sysfs\n");
		goto err_wl;
	}

	if (of_property_read_bool(np, "fpc,enable-on-boot")) {
		dev_info(dev, "Enabling hardware\n");
		device_prepare(fpc1020, true);
	}

	fpc1020->fb_black = false;
	fpc1020->wait_finger_down = false;
	fpc1020->fb_notifier.notifier_call = fpc_fb_notif_callback;
	fb_register_client(&fpc1020->fb_notifier);

	dev_info(dev, "%s: ok\n", __func__);
	return 0;

err_wl:
	wakeup_source_unregister(fpc1020->ttw_wl);
	wakeup_source_unregister(fpc1020->screen_wl);
	return rc;
}

static void fpc1020_remove(struct platform_device *pdev)
{
	struct fpc1020_data *fpc1020 = platform_get_drvdata(pdev);

	fb_unregister_client(&fpc1020->fb_notifier);
	sysfs_remove_group(&pdev->dev.kobj, &attribute_group);
	device_prepare(fpc1020, false);
	mutex_destroy(&fpc1020->lock);
	wakeup_source_unregister(fpc1020->ttw_wl);
	wakeup_source_unregister(fpc1020->screen_wl);
	dev_info(&pdev->dev, "%s\n", __func__);
}

static const struct of_device_id fpc1020_of_match[] = {
	{ .compatible = "fpc,fpc1020", },
	{}
};
MODULE_DEVICE_TABLE(of, fpc1020_of_match);

static struct platform_driver fpc1020_driver = {
	.driver = {
		.name = "fpc1020",
		.of_match_table = fpc1020_of_match,
	},
	.probe = fpc1020_probe,
	.remove = fpc1020_remove,
};
module_platform_driver(fpc1020_driver);

MODULE_LICENSE("GPL v2");
MODULE_AUTHOR("Aleksej Makarov");
MODULE_AUTHOR("Henrik Tillman <henrik.tillman@fingerprints.com>");
MODULE_DESCRIPTION("FPC1020 Fingerprint sensor device driver.");
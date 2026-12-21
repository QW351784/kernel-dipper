/*
 * platform indepent driver interface
 *
 * Coypritht (c) 2017 Goodix
 */
#include <linux/delay.h>
#include <linux/workqueue.h>
#include <linux/gpio/consumer.h>
#include <linux/gpio.h>
#include <linux/regulator/consumer.h>
#include <linux/timer.h>
#include <linux/err.h>

#include "gf_spi.h"

#if defined(USE_SPI_BUS)
#include <linux/spi/spi.h>
#include <linux/spi/spidev.h>
#elif defined(USE_PLATFORM_BUS)
#include <linux/platform_device.h>
#endif

int gf_parse_dts(struct gf_dev *gf_dev)
{
	struct device *dev = &gf_dev->spi->dev;

#ifdef GF_PW_CTL
	/* get pwr resource */
	gf_dev->pwr_gpio = devm_gpiod_get_optional(dev, "fp-gpio-pwr",
						  GPIOD_OUT_HIGH);
	if (IS_ERR(gf_dev->pwr_gpio)) {
		pr_info("PWR GPIO is invalid.\n");
		return PTR_ERR(gf_dev->pwr_gpio);
	}
#endif

	/* get reset resource */
	gf_dev->reset_gpio = devm_gpiod_get(dev, "gooidx,gpio-reset",
					     GPIOD_OUT_HIGH);
	if (IS_ERR(gf_dev->reset_gpio)) {
		pr_info("RESET GPIO is invalid.\n");
		return PTR_ERR(gf_dev->reset_gpio);
	}

	/* get irq resource */
	gf_dev->irq_gpio = devm_gpiod_get(dev, "goodix,gpio-irq", GPIOD_IN);
	if (IS_ERR(gf_dev->irq_gpio)) {
		pr_info("IRQ GPIO is invalid.\n");
		return PTR_ERR(gf_dev->irq_gpio);
	}
	return 0;
}

void gf_cleanup(struct gf_dev *gf_dev)
{
	/* GPIOs are devm-managed; nothing to free here. */
	pr_info("[info] %s\n", __func__);
}

int gf_power_on(struct gf_dev *gf_dev)
{
#ifdef GF_PW_CTL
	if (gf_dev->pwr_gpio)
		gpiod_set_value(gf_dev->pwr_gpio, 1);
#endif
	msleep(10);
	pr_info("---- power on ok ----\n");
	return 0;
}

int gf_power_off(struct gf_dev *gf_dev)
{
#ifdef GF_PW_CTL
	if (gf_dev->pwr_gpio)
		gpiod_set_value(gf_dev->pwr_gpio, 0);
#endif
	pr_info("---- power off ----\n");
	return 0;
}

int gf_hw_reset(struct gf_dev *gf_dev, unsigned int delay_ms)
{
	if (gf_dev == NULL) {
		pr_info("Input buff is NULL.\n");
		return -EPERM;
	}
	gpiod_set_value(gf_dev->reset_gpio, 0);
	mdelay(3);
	gpiod_set_value(gf_dev->reset_gpio, 1);
	mdelay(delay_ms);
	return 0;
}

int gf_irq_num(struct gf_dev *gf_dev)
{
	if (gf_dev == NULL) {
		pr_info("Input buff is NULL.\n");
		return -EPERM;
	}
	return gpiod_to_irq(gf_dev->irq_gpio);
}

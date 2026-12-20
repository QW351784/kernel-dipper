// SPDX-License-Identifier: GPL-2.0-only
/*
 * Texas Instruments LM3644 / LM3644TT dual-channel LED flash controller.
 *
 * Minimal mainline driver for the Xiaomi Mi 8 (dipper): exposes the torch
 * LED through the LED class so userspace can control it via sysfs, e.g.
 *   echo 64 > /sys/class/leds/white:flash/brightness
 *   echo 0  > /sys/class/leds/white:flash/brightness
 *
 * Register map and mode bits follow the vendor LM3644 driver used by Mi 8
 * (dipper-q-oss drivers/leds/leds-lm3644.c).
 */
#include <linux/bits.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/leds.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/regmap.h>

#define LM3644_REG_ENABLE		0x01
#define LM3644_REG_LED1_FLASH		0x03
#define LM3644_REG_LED2_FLASH		0x04
#define LM3644_REG_LED1_TORCH		0x05
#define LM3644_REG_LED2_TORCH		0x06
#define LM3644_REG_FLAG1		0x0a
#define LM3644_REG_FLAG2		0x0b
#define LM3644_REG_DEVICE_ID		0x0c

#define LM3644_ID			0x02
#define LM3644TT_ID			0x04

#define LM3644_LED2_CURRENT_EQUAL	BIT(7)
#define LM3644_MODE_TORCH		2
#define LM3644_MODE_SHIFT		2
#define LM3644_LED2_ENABLE		BIT(1)
#define LM3644_LED1_ENABLE		BIT(0)
#define LM3644_MAX_BRIGHTNESS		0x7f

struct lm3644 {
	struct device *dev;
	struct regmap *regmap;
	struct mutex lock;
	struct led_classdev led;
	struct gpio_desc *hwen;
	struct gpio_desc *tx;
	struct gpio_desc *torch;
};

static const struct regmap_config lm3644_regmap_config = {
	.reg_bits = 8,
	.val_bits = 8,
	.max_register = LM3644_REG_DEVICE_ID,
	.cache_type = REGCACHE_MAPLE,
};

static int lm3644_torch_set(struct lm3644 *chip, u8 brightness)
{
	int ret;

	if (!brightness) {
		ret = regmap_write(chip->regmap, LM3644_REG_ENABLE, 0);
		if (ret)
			return ret;
		regmap_write(chip->regmap, LM3644_REG_LED1_TORCH, 0);
		regmap_write(chip->regmap, LM3644_REG_LED2_TORCH, 0);
		return 0;
	}

	ret = regmap_write(chip->regmap, LM3644_REG_LED1_TORCH,
			   brightness | LM3644_LED2_CURRENT_EQUAL);
	if (ret)
		return ret;

	ret = regmap_write(chip->regmap, LM3644_REG_LED2_TORCH, brightness);
	if (ret)
		return ret;

	return regmap_write(chip->regmap, LM3644_REG_ENABLE,
			    (LM3644_MODE_TORCH << LM3644_MODE_SHIFT) |
			    LM3644_LED2_ENABLE | LM3644_LED1_ENABLE);
}

static int lm3644_brightness_set(struct led_classdev *led_cdev,
				 enum led_brightness brightness)
{
	struct lm3644 *chip = container_of(led_cdev, struct lm3644, led);
	int ret;

	if (brightness > LM3644_MAX_BRIGHTNESS)
		brightness = LM3644_MAX_BRIGHTNESS;

	mutex_lock(&chip->lock);
	ret = lm3644_torch_set(chip, brightness);
	mutex_unlock(&chip->lock);

	if (ret)
		dev_err(chip->dev, "failed to set torch brightness %u: %d\n",
			brightness, ret);

	return ret;
}

static void lm3644_power_off(void *data)
{
	struct lm3644 *chip = data;

	mutex_lock(&chip->lock);
	lm3644_torch_set(chip, 0);
	mutex_unlock(&chip->lock);

	if (chip->hwen)
		gpiod_set_value_cansleep(chip->hwen, 0);
}

static int lm3644_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct lm3644 *chip;
	unsigned int id, flag;
	int ret;

	chip = devm_kzalloc(dev, sizeof(*chip), GFP_KERNEL);
	if (!chip)
		return -ENOMEM;

	chip->dev = dev;
	mutex_init(&chip->lock);
	i2c_set_clientdata(client, chip);

	chip->regmap = devm_regmap_init_i2c(client, &lm3644_regmap_config);
	if (IS_ERR(chip->regmap))
		return dev_err_probe(dev, PTR_ERR(chip->regmap),
				     "failed to init regmap\n");

	chip->hwen = devm_gpiod_get_optional(dev, "hwen", GPIOD_OUT_LOW);
	if (IS_ERR(chip->hwen))
		return dev_err_probe(dev, PTR_ERR(chip->hwen),
				     "failed to get HWEN GPIO\n");

	chip->tx = devm_gpiod_get_optional(dev, "tx", GPIOD_OUT_LOW);
	if (IS_ERR(chip->tx))
		return dev_err_probe(dev, PTR_ERR(chip->tx),
				     "failed to get TX GPIO\n");

	chip->torch = devm_gpiod_get_optional(dev, "torch", GPIOD_OUT_LOW);
	if (IS_ERR(chip->torch))
		return dev_err_probe(dev, PTR_ERR(chip->torch),
				     "failed to get TORCH GPIO\n");

	if (chip->hwen) {
		gpiod_set_value_cansleep(chip->hwen, 1);
		msleep(10);
	}

	ret = regmap_read(chip->regmap, LM3644_REG_DEVICE_ID, &id);
	if (ret)
		return dev_err_probe(dev, ret, "failed to read device ID\n");

	if (id != LM3644_ID && id != LM3644TT_ID)
		return dev_err_probe(dev, -ENODEV, "unknown device ID 0x%02x\n", id);

	/* Make sure the controller starts in standby. */
	ret = regmap_write(chip->regmap, LM3644_REG_ENABLE, 0);
	if (ret)
		return dev_err_probe(dev, ret, "failed to put chip in standby\n");

	/* Clear any stale fault flags. */
	regmap_read(chip->regmap, LM3644_REG_FLAG1, &flag);
	regmap_read(chip->regmap, LM3644_REG_FLAG2, &flag);

	chip->led.name = "white:flash";
	chip->led.max_brightness = LM3644_MAX_BRIGHTNESS;
	chip->led.brightness_set_blocking = lm3644_brightness_set;

	ret = devm_add_action_or_reset(dev, lm3644_power_off, chip);
	if (ret)
		return ret;

	ret = devm_led_classdev_register(dev, &chip->led);
	if (ret)
		return dev_err_probe(dev, ret, "failed to register LED\n");

	dev_info(dev, "LM3644 LED controller registered (ID 0x%02x)\n", id);
	return 0;
}

static const struct of_device_id lm3644_of_match[] = {
	{ .compatible = "ti,lm3644" },
	{ }
};
MODULE_DEVICE_TABLE(of, lm3644_of_match);

static const struct i2c_device_id lm3644_id[] = {
	{ "lm3644", 0 },
	{ }
};
MODULE_DEVICE_TABLE(i2c, lm3644_id);

static struct i2c_driver lm3644_driver = {
	.driver = {
		.name = "leds-lm3644",
		.of_match_table = lm3644_of_match,
	},
	.probe = lm3644_probe,
	.id_table = lm3644_id,
};
module_i2c_driver(lm3644_driver);

MODULE_AUTHOR("QW351784");
MODULE_DESCRIPTION("Texas Instruments LM3644 LED flash controller");
MODULE_LICENSE("GPL");
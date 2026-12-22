// SPDX-License-Identifier: GPL-2.0-only
/*
 * Texas Instruments LM3644 / LM3644TT dual-channel LED flash controller.
 *
 * Mainline LED flash class driver for the Xiaomi Mi 8 (dipper):
 *   - torch:   /sys/class/leds/white:flash/brightness        (0..127)
 *   - flash:   /sys/class/leds/white:flash/flash_brightness  (uA)
 *              /sys/class/leds/white:flash/flash_timeout     (us)
 *              /sys/class/leds/white:flash/flash_strobe      (1/0)
 *
 * Register map, mode bits and timeout table follow the TI LM3644 datasheet
 * (SNVSA52) and the vendor driver used by Mi 8 (dipper-q-oss
 * drivers/leds/leds-lm3644.c).
 */
#include <linux/bits.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/kernel.h>
#include <linux/led-class-flash.h>
#include <linux/leds.h>
#include <linux/limits.h>
#include <linux/math.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/regmap.h>

#define LM3644_REG_ENABLE		0x01
#define LM3644_REG_LED1_FLASH		0x03
#define LM3644_REG_LED2_FLASH		0x04
#define LM3644_REG_LED1_TORCH		0x05
#define LM3644_REG_LED2_TORCH		0x06
#define LM3644_REG_TIMING		0x08
#define LM3644_REG_FLAG1		0x0a
#define LM3644_REG_FLAG2		0x0b
#define LM3644_REG_DEVICE_ID		0x0c

#define LM3644_ID			0x02
#define LM3644TT_ID			0x04

#define LM3644_LED2_CURRENT_EQUAL	BIT(7)
#define LM3644_TORCH_PIN_ENABLE		BIT(4)
#define LM3644_MODE_TORCH		2
#define LM3644_MODE_FLASH		3
#define LM3644_MODE_SHIFT		2
#define LM3644_LED2_ENABLE		BIT(1)
#define LM3644_LED1_ENABLE		BIT(0)
#define LM3644_TIMING_TIMEOUT_MASK	0x0f
#define LM3644_MAX_BRIGHTNESS		0x7f

#define LM3644_FLASH_MIN_UA		10900
#define LM3644_FLASH_MAX_UA		1500000
#define LM3644_FLASH_DEFAULT_UA		380000

/*
 * Flash timeout code table from datasheet register 0x08 bits [3:0].
 * LM3644TT uses 4x these durations.
 */
static const unsigned int lm3644_timeout_us[] = {
	10000, 20000, 30000, 40000, 50000, 60000, 70000, 80000,
	90000, 100000, 150000, 200000, 250000, 300000, 350000, 400000,
};

struct lm3644 {
	struct device *dev;
	struct regmap *regmap;
	struct mutex lock;
	struct led_classdev_flash fled;
	struct gpio_desc *hwen;
	struct gpio_desc *tx;
	struct gpio_desc *torch;
	unsigned int chip_id;
	u8 torch_code;
	u8 flash_code;
	u8 timeout_code;
	bool flash_active;
};

static const struct regmap_config lm3644_regmap_config = {
	.reg_bits = 8,
	.val_bits = 8,
	.max_register = LM3644_REG_DEVICE_ID,
	.cache_type = REGCACHE_MAPLE,
};

static u32 lm3644_code_to_ua(u8 code)
{
	return LM3644_FLASH_MIN_UA +
	       DIV_ROUND_CLOSEST((u64)code *
				 (LM3644_FLASH_MAX_UA - LM3644_FLASH_MIN_UA),
				 LM3644_MAX_BRIGHTNESS);
}

static u8 lm3644_ua_to_code(u32 ua)
{
	if (ua <= LM3644_FLASH_MIN_UA)
		return 0;
	if (ua >= LM3644_FLASH_MAX_UA)
		return LM3644_MAX_BRIGHTNESS;
	return DIV_ROUND_CLOSEST((ua - LM3644_FLASH_MIN_UA) *
				 LM3644_MAX_BRIGHTNESS,
				 LM3644_FLASH_MAX_UA - LM3644_FLASH_MIN_UA);
}

static unsigned int lm3644_timeout_mult(struct lm3644 *chip)
{
	return chip->chip_id == LM3644TT_ID ? 4 : 1;
}

static int lm3644_timeout_to_code(struct lm3644 *chip, u32 timeout_us)
{
	unsigned int mult = lm3644_timeout_mult(chip);
	unsigned int best = 0, best_diff = UINT_MAX;
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(lm3644_timeout_us); i++) {
		unsigned int t = lm3644_timeout_us[i] * mult;
		unsigned int diff = t > timeout_us ? t - timeout_us :
						    timeout_us - t;

		if (diff < best_diff) {
			best_diff = diff;
			best = i;
		}
	}
	return best;
}

static int lm3644_torch_mode(struct lm3644 *chip, u8 brightness)
{
	unsigned int val;
	int ret;

	if (!brightness) {
		ret = regmap_write(chip->regmap, LM3644_REG_ENABLE, 0);
		if (ret)
			return ret;
		regmap_write(chip->regmap, LM3644_REG_LED1_TORCH, 0);
		regmap_write(chip->regmap, LM3644_REG_LED2_TORCH, 0);
		return 0;
	}

	/*
	 * 官方驱动顺序：先写 ENABLE（含 TORCH_PIN_ENABLE bit4，如果硬件接了
	 * TORCH 引脚），再写两路 TORCH 电流寄存器。
	 */
	val = (LM3644_MODE_TORCH << LM3644_MODE_SHIFT) |
	      LM3644_LED2_ENABLE | LM3644_LED1_ENABLE;
	if (chip->torch)
		val |= LM3644_TORCH_PIN_ENABLE;

	ret = regmap_write(chip->regmap, LM3644_REG_ENABLE, val);
	if (ret)
		return ret;

	ret = regmap_write(chip->regmap, LM3644_REG_LED1_TORCH,
			   brightness | LM3644_LED2_CURRENT_EQUAL);
	if (ret)
		return ret;

	return regmap_write(chip->regmap, LM3644_REG_LED2_TORCH, brightness);
}

static int lm3644_flash_mode(struct lm3644 *chip)
{
	unsigned int timing, flag;
	int ret;

	/* Clear latched fault flags so the controller accepts a new strobe. */
	regmap_read(chip->regmap, LM3644_REG_FLAG1, &flag);
	regmap_read(chip->regmap, LM3644_REG_FLAG2, &flag);

	ret = regmap_read(chip->regmap, LM3644_REG_TIMING, &timing);
	if (ret)
		return ret;
	timing = (timing & ~LM3644_TIMING_TIMEOUT_MASK) | chip->timeout_code;
	ret = regmap_write(chip->regmap, LM3644_REG_TIMING, timing);
	if (ret)
		return ret;

	ret = regmap_write(chip->regmap, LM3644_REG_LED1_FLASH,
			   chip->flash_code | LM3644_LED2_CURRENT_EQUAL);
	if (ret)
		return ret;

	ret = regmap_write(chip->regmap, LM3644_REG_LED2_FLASH,
			   chip->flash_code);
	if (ret)
		return ret;

	/* Internal Flash mode: MODE=11, enable both LED current sources. */
	return regmap_write(chip->regmap, LM3644_REG_ENABLE,
			    (LM3644_MODE_FLASH << LM3644_MODE_SHIFT) |
			    LM3644_LED2_ENABLE | LM3644_LED1_ENABLE);
}

static int lm3644_brightness_set(struct led_classdev *led_cdev,
				 enum led_brightness brightness)
{
	struct led_classdev_flash *fled =
		container_of(led_cdev, struct led_classdev_flash, led_cdev);
	struct lm3644 *chip =
		container_of(fled, struct lm3644, fled);
	int ret = 0;

	if (brightness > LM3644_MAX_BRIGHTNESS)
		brightness = LM3644_MAX_BRIGHTNESS;

	mutex_lock(&chip->lock);
	chip->torch_code = brightness;
	if (!chip->flash_active)
		ret = lm3644_torch_mode(chip, brightness);
	mutex_unlock(&chip->lock);

	if (ret)
		dev_err(chip->dev, "failed to set torch brightness %u: %d\n",
			brightness, ret);
	return ret;
}

static int lm3644_flash_brightness_set(struct led_classdev_flash *fled,
				       u32 brightness)
{
	struct lm3644 *chip = container_of(fled, struct lm3644, fled);
	int ret = 0;

	mutex_lock(&chip->lock);
	chip->flash_code = lm3644_ua_to_code(brightness);
	if (chip->flash_active)
		ret = lm3644_flash_mode(chip);
	mutex_unlock(&chip->lock);
	return ret;
}

static int lm3644_flash_brightness_get(struct led_classdev_flash *fled,
				       u32 *brightness)
{
	struct lm3644 *chip = container_of(fled, struct lm3644, fled);

	mutex_lock(&chip->lock);
	*brightness = lm3644_code_to_ua(chip->flash_code);
	mutex_unlock(&chip->lock);
	return 0;
}

static int lm3644_timeout_set(struct led_classdev_flash *fled, u32 timeout)
{
	struct lm3644 *chip = container_of(fled, struct lm3644, fled);
	unsigned int timing;
	int ret = 0;

	mutex_lock(&chip->lock);
	chip->timeout_code = lm3644_timeout_to_code(chip, timeout);
	if (chip->flash_active) {
		ret = regmap_read(chip->regmap, LM3644_REG_TIMING, &timing);
		if (!ret) {
			timing = (timing & ~LM3644_TIMING_TIMEOUT_MASK) |
				 chip->timeout_code;
			ret = regmap_write(chip->regmap, LM3644_REG_TIMING,
					   timing);
		}
	}
	mutex_unlock(&chip->lock);
	return ret;
}

static int lm3644_strobe_set(struct led_classdev_flash *fled, bool state)
{
	struct lm3644 *chip = container_of(fled, struct lm3644, fled);
	int ret;

	mutex_lock(&chip->lock);
	if (state) {
		ret = lm3644_flash_mode(chip);
		if (!ret)
			chip->flash_active = true;
	} else {
		chip->flash_active = false;
		ret = lm3644_torch_mode(chip, chip->torch_code);
	}
	mutex_unlock(&chip->lock);
	return ret;
}

static int lm3644_strobe_get(struct led_classdev_flash *fled, bool *state)
{
	struct lm3644 *chip = container_of(fled, struct lm3644, fled);
	unsigned int enable;
	int ret;

	ret = regmap_read(chip->regmap, LM3644_REG_ENABLE, &enable);
	if (ret)
		return ret;
	*state = ((enable >> LM3644_MODE_SHIFT) & 0x3) == LM3644_MODE_FLASH;
	return 0;
}

static const struct led_flash_ops lm3644_flash_ops = {
	.flash_brightness_set = lm3644_flash_brightness_set,
	.flash_brightness_get = lm3644_flash_brightness_get,
	.strobe_set = lm3644_strobe_set,
	.strobe_get = lm3644_strobe_get,
	.timeout_set = lm3644_timeout_set,
};

static void lm3644_power_off(void *data)
{
	struct lm3644 *chip = data;

	mutex_lock(&chip->lock);
	chip->flash_active = false;
	chip->torch_code = 0;
	lm3644_torch_mode(chip, 0);
	mutex_unlock(&chip->lock);

	if (chip->hwen)
		gpiod_set_value_cansleep(chip->hwen, 0);
}

static int lm3644_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct lm3644 *chip;
	struct led_classdev *led_cdev;
	struct led_flash_setting *setting;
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
	chip->chip_id = id;

	/* Make sure the controller starts in standby and clear fault flags. */
	ret = regmap_write(chip->regmap, LM3644_REG_ENABLE, 0);
	if (ret)
		return dev_err_probe(dev, ret, "failed to put chip in standby\n");
	regmap_read(chip->regmap, LM3644_REG_FLAG1, &flag);
	regmap_read(chip->regmap, LM3644_REG_FLAG2, &flag);

	chip->flash_code = lm3644_ua_to_code(LM3644_FLASH_DEFAULT_UA);
	chip->timeout_code = lm3644_timeout_to_code(chip, 150000);

	chip->fled.ops = &lm3644_flash_ops;
	setting = &chip->fled.brightness;
	setting->min = LM3644_FLASH_MIN_UA;
	setting->max = LM3644_FLASH_MAX_UA;
	setting->step = 1000;
	setting->val = LM3644_FLASH_DEFAULT_UA;

	setting = &chip->fled.timeout;
	setting->min = lm3644_timeout_us[0] * lm3644_timeout_mult(chip);
	setting->max = lm3644_timeout_us[ARRAY_SIZE(lm3644_timeout_us) - 1] *
		       lm3644_timeout_mult(chip);
	setting->step = 10000 * lm3644_timeout_mult(chip);
	setting->val = 150000 * lm3644_timeout_mult(chip);

	led_cdev = &chip->fled.led_cdev;
	led_cdev->name = "white:flash";
	led_cdev->max_brightness = LM3644_MAX_BRIGHTNESS;
	led_cdev->brightness_set_blocking = lm3644_brightness_set;
	led_cdev->flags |= LED_DEV_CAP_FLASH;

	ret = devm_add_action_or_reset(dev, lm3644_power_off, chip);
	if (ret)
		return ret;

	ret = devm_led_classdev_flash_register(dev, &chip->fled);
	if (ret)
		return dev_err_probe(dev, ret, "failed to register flash LED\n");

	dev_info(dev, "LM3644 flash LED registered (ID 0x%02x)\n", chip->chip_id);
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
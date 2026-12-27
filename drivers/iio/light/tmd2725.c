// SPDX-License-Identifier: GPL-2.0-only
/*
 * AMS TMD2725 ambient light and small-aperture proximity sensor driver
 *
 * The TMD2725 is the ALS/proximity module fitted to Xiaomi Mi 8 (dipper),
 * I2C address 0x39.  This driver exposes:
 *   - IIO_LIGHT processed illuminance (lux)
 *   - IIO_INTENSITY raw photopic / IR channels (for calibration/debug)
 *   - IIO_PROXIMITY raw 8-bit proximity count plus "nearlevel" attribute,
 *     matching the sysfs convention used by iio-sensor-proxy and stk3310.
 *
 * The lux coefficients below are the TMD2725 open-air EVM defaults
 * (DGF=41, CoefB=0.26, CoefC=0.8, CoefD=0.27).  They are a reasonable
 * starting point for the Mi 8; tuning against the phone's cover glass can
 * be done in userspace if more accurate absolute lux is required.
 */

#include <linux/bits.h>
#include <linux/delay.h>
#include <linux/i2c.h>
#include <linux/minmax.h>
#include <linux/module.h>
#include <linux/pm.h>
#include <linux/property.h>
#include <linux/regmap.h>
#include <linux/sysfs.h>
#include <linux/types.h>

#include <linux/iio/iio.h>
#include <linux/iio/sysfs.h>

#define TMD2725_DRIVER_NAME	"tmd2725"

#define TMD2725_REG_ENABLE	0x80
#define TMD2725_REG_ATIME	0x81
#define TMD2725_REG_PTIME	0x82
#define TMD2725_REG_WTIME	0x83
#define TMD2725_REG_PERS	0x8c
#define TMD2725_REG_CFG0	0x8d
#define TMD2725_REG_PCFG0	0x8e
#define TMD2725_REG_PCFG1	0x8f
#define TMD2725_REG_CFG1	0x90
#define TMD2725_REG_ID		0x92
#define TMD2725_REG_STATUS	0x93
#define TMD2725_REG_PHOTOPIC_L	0x94
#define TMD2725_REG_ALS_IR_L	0x96
#define TMD2725_REG_PDATA	0x9c
#define TMD2725_REG_CFG2	0x9f

#define TMD2725_ENABLE_PON	BIT(0)
#define TMD2725_ENABLE_AEN	BIT(1)
#define TMD2725_ENABLE_PEN	BIT(2)

#define TMD2725_ID_MASK		0xfc
#define TMD2725_ID_VALUE	0xe4

/* ALS: 32 integration cycles * 2.78 ms = 88.96 ms; AGAIN = 1x. */
#define TMD2725_ATIME_VALUE	0x1f
#define TMD2725_ATIME_CYCLES	32

/* Proximity: 8 us pulses, 16 pulses, 4x PGAIN, 102 mA IR LED drive. */
#define TMD2725_PCFG0_VALUE	0x4f
#define TMD2725_PCFG1_VALUE	0x90

/* Keep the sensor enabled and free-running; userspace polls IIO sysfs. */
#define TMD2725_ENABLE_VALUE	(TMD2725_ENABLE_PON | \
				 TMD2725_ENABLE_AEN | \
				 TMD2725_ENABLE_PEN)

/* Mi 8 Android sensor config: near threshold 80, release 50. */
#define TMD2725_DEFAULT_NEAR_LEVEL	80

struct tmd2725_data {
	struct regmap *regmap;
	u32 near_level;
};

static const struct regmap_config tmd2725_regmap_config = {
	.reg_bits = 8,
	.val_bits = 8,
	.max_register = 0xfe,
};

static int tmd2725_read_als(struct tmd2725_data *data,
			    u16 *photopic, u16 *ir)
{
	u8 buf[2];
	int ret;

	ret = regmap_bulk_read(data->regmap, TMD2725_REG_PHOTOPIC_L, buf, 2);
	if (ret)
		return ret;
	*photopic = (u16)buf[1] << 8 | buf[0];

	ret = regmap_bulk_read(data->regmap, TMD2725_REG_ALS_IR_L, buf, 2);
	if (ret)
		return ret;
	*ir = (u16)buf[1] << 8 | buf[0];

	return 0;
}

static int tmd2725_calc_lux(u16 photopic, u16 ir)
{
	/*
	 * CPL = ATIME_ms * AGAIN / DGF, DGF = 41, AGAIN = 1x,
	 * ATIME_ms = 32 * 2.78 = 88.96 ms.
	 *
	 * Lux1 = (photopic - 0.26 * ir) / CPL
	 * Lux2 = (0.8 * photopic - 0.27 * ir) / CPL
	 * Lux  = max(Lux1, Lux2, 0)
	 *
	 * Scaled by 1000 to keep the arithmetic in integer form:
	 * Lux = ((photopic * 1000 - coef * ir) * 41) / 88960
	 */
	s64 lux1, lux2;

	lux1 = (((s64)photopic * 1000 - (s64)ir * 260) * 41) / 88960;
	lux2 = (((s64)photopic * 800 - (s64)ir * 270) * 41) / 88960;

	if (lux1 < 0)
		lux1 = 0;
	if (lux2 < 0)
		lux2 = 0;

	return (int)max(lux1, lux2);
}

static ssize_t tmd2725_read_near_level(struct iio_dev *indio_dev,
				       uintptr_t private,
				       const struct iio_chan_spec *chan,
				       char *buf)
{
	struct tmd2725_data *data = iio_priv(indio_dev);

	return sysfs_emit(buf, "%u\n", data->near_level);
}

static const struct iio_chan_spec_ext_info tmd2725_prox_ext_info[] = {
	{
		.name = "nearlevel",
		.shared = IIO_SEPARATE,
		.read = tmd2725_read_near_level,
	},
	{ }
};

static const struct iio_chan_spec tmd2725_channels[] = {
	{
		.type = IIO_LIGHT,
		.info_mask_separate = BIT(IIO_CHAN_INFO_PROCESSED),
	},
	{
		.type = IIO_INTENSITY,
		.indexed = 1,
		.channel = 0,
		.info_mask_separate = BIT(IIO_CHAN_INFO_RAW),
	},
	{
		.type = IIO_INTENSITY,
		.indexed = 1,
		.channel = 1,
		.info_mask_separate = BIT(IIO_CHAN_INFO_RAW),
	},
	{
		.type = IIO_PROXIMITY,
		.info_mask_separate = BIT(IIO_CHAN_INFO_RAW),
		.ext_info = tmd2725_prox_ext_info,
	},
};

static int tmd2725_read_raw(struct iio_dev *indio_dev,
			    struct iio_chan_spec const *chan,
			    int *val, int *val2, long mask)
{
	struct tmd2725_data *data = iio_priv(indio_dev);
	u16 photopic, ir;
	unsigned int pdata;
	int ret;

	switch (mask) {
	case IIO_CHAN_INFO_PROCESSED:
		if (chan->type != IIO_LIGHT)
			return -EINVAL;
		ret = tmd2725_read_als(data, &photopic, &ir);
		if (ret)
			return ret;
		*val = tmd2725_calc_lux(photopic, ir);
		return IIO_VAL_INT;

	case IIO_CHAN_INFO_RAW:
		switch (chan->type) {
		case IIO_INTENSITY:
			ret = tmd2725_read_als(data, &photopic, &ir);
			if (ret)
				return ret;
			*val = chan->channel == 0 ? photopic : ir;
			return IIO_VAL_INT;
		case IIO_PROXIMITY:
			ret = regmap_read(data->regmap, TMD2725_REG_PDATA,
					  &pdata);
			if (ret)
				return ret;
			*val = pdata;
			return IIO_VAL_INT;
		default:
			return -EINVAL;
		}
	default:
		return -EINVAL;
	}
}

static const struct iio_info tmd2725_info = {
	.read_raw = tmd2725_read_raw,
};

static int tmd2725_chip_init(struct tmd2725_data *data)
{
	int ret;

	/* Program all mode registers while PON is clear. */
	ret = regmap_write(data->regmap, TMD2725_REG_ENABLE, 0);
	if (ret)
		return ret;

	ret = regmap_write(data->regmap, TMD2725_REG_CFG0, 0x80);
	if (ret)
		return ret;
	ret = regmap_write(data->regmap, TMD2725_REG_ATIME, TMD2725_ATIME_VALUE);
	if (ret)
		return ret;
	ret = regmap_write(data->regmap, TMD2725_REG_PTIME, 0x1f);
	if (ret)
		return ret;
	ret = regmap_write(data->regmap, TMD2725_REG_WTIME, 0x00);
	if (ret)
		return ret;
	ret = regmap_write(data->regmap, TMD2725_REG_PERS, 0x00);
	if (ret)
		return ret;
	ret = regmap_write(data->regmap, TMD2725_REG_PCFG0, TMD2725_PCFG0_VALUE);
	if (ret)
		return ret;
	ret = regmap_write(data->regmap, TMD2725_REG_PCFG1, TMD2725_PCFG1_VALUE);
	if (ret)
		return ret;
	ret = regmap_write(data->regmap, TMD2725_REG_CFG1, 0x00);
	if (ret)
		return ret;

	/* AEN and PON must be set in the same write to run auto-zero first. */
	ret = regmap_write(data->regmap, TMD2725_REG_ENABLE,
			   TMD2725_ENABLE_VALUE);
	if (ret)
		return ret;

	/* Let the first ALS + proximity conversion complete. */
	msleep(200);

	return 0;
}

static int tmd2725_suspend(struct device *dev)
{
	struct i2c_client *client = to_i2c_client(dev);
	struct iio_dev *indio_dev = i2c_get_clientdata(client);
	struct tmd2725_data *data = iio_priv(indio_dev);

	return regmap_write(data->regmap, TMD2725_REG_ENABLE, 0);
}

static int tmd2725_resume(struct device *dev)
{
	struct i2c_client *client = to_i2c_client(dev);
	struct iio_dev *indio_dev = i2c_get_clientdata(client);
	struct tmd2725_data *data = iio_priv(indio_dev);

	return regmap_write(data->regmap, TMD2725_REG_ENABLE,
			    TMD2725_ENABLE_VALUE);
}

static DEFINE_SIMPLE_DEV_PM_OPS(tmd2725_pm_ops,
				tmd2725_suspend, tmd2725_resume);

static int tmd2725_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct tmd2725_data *data;
	struct iio_dev *indio_dev;
	u32 id;
	int ret;

	indio_dev = devm_iio_device_alloc(dev, sizeof(*data));
	if (!indio_dev)
		return -ENOMEM;

	data = iio_priv(indio_dev);
	data->regmap = devm_regmap_init_i2c(client, &tmd2725_regmap_config);
	if (IS_ERR(data->regmap))
		return dev_err_probe(dev, PTR_ERR(data->regmap),
				     "failed to allocate regmap\n");

	ret = regmap_read(data->regmap, TMD2725_REG_ID, &id);
	if (ret)
		return dev_err_probe(dev, ret, "failed to read chip ID\n");
	if ((id & TMD2725_ID_MASK) != TMD2725_ID_VALUE)
		return dev_err_probe(dev, -ENODEV,
				     "unexpected chip ID 0x%02x (expected 0x%02x)\n",
				     id, TMD2725_ID_VALUE);

	if (device_property_read_u32(dev, "proximity-near-level",
				     &data->near_level))
		data->near_level = TMD2725_DEFAULT_NEAR_LEVEL;

	ret = tmd2725_chip_init(data);
	if (ret)
		return dev_err_probe(dev, ret, "failed to initialize sensor\n");

	indio_dev->name = TMD2725_DRIVER_NAME;
	indio_dev->info = &tmd2725_info;
	indio_dev->modes = INDIO_DIRECT_MODE;
	indio_dev->channels = tmd2725_channels;
	indio_dev->num_channels = ARRAY_SIZE(tmd2725_channels);

	i2c_set_clientdata(client, indio_dev);

	return devm_iio_device_register(dev, indio_dev);
}

static const struct of_device_id tmd2725_of_match[] = {
	{ .compatible = "amstaos,tmd2725" },
	{ }
};
MODULE_DEVICE_TABLE(of, tmd2725_of_match);

static const struct i2c_device_id tmd2725_id[] = {
	{ TMD2725_DRIVER_NAME, 0 },
	{ }
};
MODULE_DEVICE_TABLE(i2c, tmd2725_id);

static struct i2c_driver tmd2725_driver = {
	.driver = {
		.name = TMD2725_DRIVER_NAME,
		.of_match_table = tmd2725_of_match,
		.pm = pm_sleep_ptr(&tmd2725_pm_ops),
	},
	.probe = tmd2725_probe,
	.id_table = tmd2725_id,
};
module_i2c_driver(tmd2725_driver);

MODULE_AUTHOR("kernel-dipper");
MODULE_DESCRIPTION("AMS TMD2725 ambient light and proximity sensor driver");
MODULE_LICENSE("GPL");
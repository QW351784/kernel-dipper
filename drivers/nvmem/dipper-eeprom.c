// SPDX-License-Identifier: GPL-2.0-only
/*
 * Xiaomi Mi 8 (dipper) camera EEPROM nvmem provider
 *
 * The 8 KiB camera module EEPROMs (rear on CCI0/0x50, front on CCI1/0x2d,
 * IR on CCI0/0x60) use a 16-bit word address.  The mainline qcom-cci I2C
 * adapter limits a single read message to 12 bytes, so the generic at24
 * driver cannot fetch the 60-byte LITEON BU64753 calibration blob in one
 * transfer.  This provider reads the EEPROM in 12-byte chunks and exports
 * it through the nvmem framework; fixed-layout children in DTS describe
 * the calibration and module-vendor cells.
 */

#include <linux/delay.h>
#include <linux/i2c.h>
#include <linux/minmax.h>
#include <linux/module.h>
#include <linux/nvmem-provider.h>
#include <linux/of.h>
#include <linux/property.h>
#include <linux/regulator/consumer.h>
#include <linux/slab.h>

#define DIPPER_EEPROM_SIZE		8192
#define DIPPER_EEPROM_CHUNK		12	/* qcom-cci max_read_len */

struct dipper_eeprom {
	struct i2c_client *client;
	struct regulator *vcc;
	u32 size;
};

static int dipper_eeprom_read(void *priv, unsigned int off, void *val,
			      size_t count)
{
	struct dipper_eeprom *ee = priv;
	struct i2c_client *client = ee->client;
	u8 *dst = val;
	int ret;

	if (off > ee->size || count > ee->size - off)
		return -EINVAL;
	if (!count)
		return 0;

	ret = regulator_enable(ee->vcc);
	if (ret)
		return ret;

	/* Fixed VIO LDO ramp delay is 1 ms. */
	usleep_range(1000, 1500);

	while (count) {
		size_t chunk = min_t(size_t, count, DIPPER_EEPROM_CHUNK);
		u8 addr[2] = { off >> 8, off & 0xff };
		struct i2c_msg msgs[2] = {
			{
				.addr = client->addr,
				.flags = 0,
				.len = sizeof(addr),
				.buf = addr,
			},
			{
				.addr = client->addr,
				.flags = I2C_M_RD,
				.len = chunk,
				.buf = dst,
			},
		};

		ret = i2c_transfer(client->adapter, msgs,
				   ARRAY_SIZE(msgs));
		if (ret != ARRAY_SIZE(msgs)) {
			if (ret >= 0)
				ret = -EIO;
			break;
		}

		off += chunk;
		dst += chunk;
		count -= chunk;
	}

	regulator_disable(ee->vcc);
	return ret < 0 ? ret : 0;
}

static int dipper_eeprom_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct dipper_eeprom *ee;
	struct nvmem_device *nvmem;
	struct nvmem_config cfg = { };

	ee = devm_kzalloc(dev, sizeof(*ee), GFP_KERNEL);
	if (!ee)
		return -ENOMEM;

	ee->client = client;
	ee->size = DIPPER_EEPROM_SIZE;
	device_property_read_u32(dev, "size", &ee->size);

	ee->vcc = devm_regulator_get(dev, "vcc");
	if (IS_ERR(ee->vcc))
		return dev_err_probe(dev, PTR_ERR(ee->vcc),
				     "failed to get camera EEPROM vcc\n");

	i2c_set_clientdata(client, ee);

	cfg.dev = dev;
	cfg.name = "dipper-camera-eeprom";
	cfg.id = NVMEM_DEVID_AUTO;
	cfg.owner = THIS_MODULE;
	cfg.type = NVMEM_TYPE_EEPROM;
	cfg.read_only = true;
	cfg.reg_read = dipper_eeprom_read;
	cfg.priv = ee;
	cfg.stride = 1;
	cfg.word_size = 1;
	cfg.size = ee->size;

	nvmem = devm_nvmem_register(dev, &cfg);
	if (IS_ERR(nvmem))
		return dev_err_probe(dev, PTR_ERR(nvmem),
				     "failed to register nvmem device\n");

	dev_info(dev, "camera EEPROM ready (%u bytes)\n", ee->size);
	return 0;
}

static const struct of_device_id dipper_eeprom_of_match[] = {
	{ .compatible = "xiaomi,dipper-rear-eeprom" },
	{ .compatible = "xiaomi,dipper-camera-eeprom" },
	{ }
};
MODULE_DEVICE_TABLE(of, dipper_eeprom_of_match);

static struct i2c_driver dipper_eeprom_driver = {
	.driver = {
		.name = "dipper-camera-eeprom",
		.of_match_table = dipper_eeprom_of_match,
	},
	.probe = dipper_eeprom_probe,
};

module_i2c_driver(dipper_eeprom_driver);

MODULE_DESCRIPTION("Xiaomi Mi 8 camera EEPROM nvmem provider");
MODULE_LICENSE("GPL");
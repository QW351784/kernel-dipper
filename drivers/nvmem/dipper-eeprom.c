// SPDX-License-Identifier: GPL-2.0-only
/*
 * Xiaomi Mi 8 (dipper) camera EEPROM nvmem provider
 *
 * The 8 KiB camera module EEPROMs use a 16-bit word address.  The mainline
 * qcom-cci I2C adapter limits a single read message to 12 bytes, so the
 * generic at24 driver cannot fetch the 60-byte LITEON BU64753 calibration
 * blob in one transfer.  This provider reads the EEPROM in 12-byte chunks
 * and exports it through the nvmem framework.
 *
 * There are two transport modes:
 *  - I2C driver (xiaomi,dipper-rear-eeprom): rear main EEPROM at CCI0/0x50,
 *    where no other device shares the address.
 *  - Platform driver (xiaomi,dipper-shared-eeprom): front/IR EEPROMs that
 *    share a 7-bit I2C address with their sensor (front: CCI0/0x2d with
 *    S5K3T1; IR: CCI1/0x60 with OV7251).  A second i2c_client at the same
 *    address would clash in the I2C core, so this driver talks to the parent
 *    CCI adapter directly.  Reads are refused with -EBUSY while the sensor is
 *    runtime-active; when the sensor is suspended its reset/XSHUTDOWN line is
 *    asserted, so the EEPROM owns the shared address.
 */

#include <linux/delay.h>
#include <linux/i2c.h>
#include <linux/minmax.h>
#include <linux/module.h>
#include <linux/nvmem-provider.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/property.h>
#include <linux/regulator/consumer.h>
#include <linux/slab.h>

#define DIPPER_EEPROM_SIZE		8192
#define DIPPER_EEPROM_CHUNK		12	/* qcom-cci max_read_len */

struct dipper_eeprom {
	struct device *dev;
	struct i2c_adapter *adap;
	u16 addr;
	struct regulator *vcc;
	struct device *sensor;	/* optional, shared-address platform mode */
	u32 size;
};

static int dipper_eeprom_read(void *priv, unsigned int off, void *val,
			      size_t count)
{
	struct dipper_eeprom *ee = priv;
	u8 *dst = val;
	int ret;

	if (off > ee->size || count > ee->size - off)
		return -EINVAL;
	if (!count)
		return 0;

	/*
	 * With a shared sensor address, only read while the sensor is
	 * runtime-suspended (reset/XSHUTDOWN asserted).  pm_runtime_active()
	 * also returns true when runtime PM is disabled, which is the safe
	 * default for a device we cannot prove is powered down.
	 */
	if (ee->sensor && pm_runtime_active(ee->sensor))
		return -EBUSY;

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
				.addr = ee->addr,
				.flags = 0,
				.len = sizeof(addr),
				.buf = addr,
			},
			{
				.addr = ee->addr,
				.flags = I2C_M_RD,
				.len = chunk,
				.buf = dst,
			},
		};

		ret = i2c_transfer(ee->adap, msgs, ARRAY_SIZE(msgs));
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

static int dipper_eeprom_register(struct device *dev, struct i2c_adapter *adap,
				  u16 addr, struct device *sensor)
{
	struct dipper_eeprom *ee;
	struct nvmem_config cfg = { };
	struct nvmem_device *nvmem;

	ee = devm_kzalloc(dev, sizeof(*ee), GFP_KERNEL);
	if (!ee)
		return -ENOMEM;

	ee->dev = dev;
	ee->adap = adap;
	ee->addr = addr;
	ee->sensor = sensor;
	ee->size = DIPPER_EEPROM_SIZE;
	device_property_read_u32(dev, "size", &ee->size);

	ee->vcc = devm_regulator_get(dev, "vcc");
	if (IS_ERR(ee->vcc))
		return dev_err_probe(dev, PTR_ERR(ee->vcc),
				     "failed to get camera EEPROM vcc\n");

	dev_set_drvdata(dev, ee);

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

	dev_info(dev, "camera EEPROM ready (%u bytes, addr 0x%02x%s)\n",
		 ee->size, ee->addr, sensor ? ", shared" : "");
	return 0;
}

static int dipper_eeprom_probe(struct i2c_client *client)
{
	return dipper_eeprom_register(&client->dev, client->adapter,
				      client->addr, NULL);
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

static void dipper_eeprom_put_adapter(void *data)
{
	i2c_put_adapter(data);
}

static void dipper_eeprom_put_device(void *data)
{
	put_device(data);
}

static int dipper_shared_eeprom_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct device_node *np;
	struct device *sensor = NULL;
	struct i2c_adapter *adap;
	u32 addr;
	int ret;

	np = of_parse_phandle(dev->of_node, "i2c-parent", 0);
	if (!np)
		return dev_err_probe(dev, -EINVAL, "missing i2c-parent\n");

	adap = of_get_i2c_adapter_by_node(np);
	of_node_put(np);
	if (!adap)
		return -EPROBE_DEFER;

	ret = devm_add_action_or_reset(dev, dipper_eeprom_put_adapter, adap);
	if (ret)
		return ret;

	ret = device_property_read_u32(dev, "i2c-address", &addr);
	if (ret)
		return dev_err_probe(dev, ret, "missing i2c-address\n");
	if (addr > 0x7f)
		return dev_err_probe(dev, -EINVAL, "invalid 7-bit i2c-address %#x\n",
				     addr);

	np = of_parse_phandle(dev->of_node, "sensor", 0);
	if (np) {
		struct i2c_client *sensor_client;

		sensor_client = of_find_i2c_device_by_node(np);
		of_node_put(np);
		if (!sensor_client)
			return -EPROBE_DEFER;

		sensor = &sensor_client->dev;
		ret = devm_add_action_or_reset(dev, dipper_eeprom_put_device,
					       sensor);
		if (ret)
			return ret;
	}

	return dipper_eeprom_register(dev, adap, addr, sensor);
}

static const struct of_device_id dipper_shared_eeprom_of_match[] = {
	{ .compatible = "xiaomi,dipper-shared-eeprom" },
	{ }
};
MODULE_DEVICE_TABLE(of, dipper_shared_eeprom_of_match);

static struct platform_driver dipper_shared_eeprom_driver = {
	.driver = {
		.name = "dipper-shared-camera-eeprom",
		.of_match_table = dipper_shared_eeprom_of_match,
	},
	.probe = dipper_shared_eeprom_probe,
};

static int __init dipper_eeprom_init(void)
{
	int ret;

	ret = i2c_add_driver(&dipper_eeprom_driver);
	if (ret)
		return ret;

	ret = platform_driver_register(&dipper_shared_eeprom_driver);
	if (ret)
		i2c_del_driver(&dipper_eeprom_driver);

	return ret;
}

static void __exit dipper_eeprom_exit(void)
{
	platform_driver_unregister(&dipper_shared_eeprom_driver);
	i2c_del_driver(&dipper_eeprom_driver);
}

module_init(dipper_eeprom_init);
module_exit(dipper_eeprom_exit);

MODULE_DESCRIPTION("Xiaomi Mi 8 camera EEPROM nvmem provider");
MODULE_LICENSE("GPL");
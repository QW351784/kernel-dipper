// SPDX-License-Identifier: GPL-2.0-only
/*
 * ROHM BU63164 OIS controller driver for Xiaomi Mi 8 (dipper)
 *
 * The BU63164 sits on CCI master 0 at 7-bit address 0x0e and is powered by
 * the camera_ois_regulator (TLMM50, 2.8 V from PMI8998 BOB).  It has no
 * register-level probe ID; the firmware must first be downloaded over CCI:
 *
 *   VCOSET0 -> program download (0x80, 10-byte blocks)
 *           -> poll OIS_STS bit 2
 *           -> coefficient download (0x88, 10-byte blocks)
 *           -> VCOSET1 -> official Mi 8 init table
 *
 * Firmware files dipper_ois.prog / dipper_ois.coeff are shipped in the
 * vendor partition (/vendor/firmware); copy them to /lib/firmware (or
 * /lib/firmware/updates) on the target.  LITEON camera modules can override
 * the firmware basename with the DT "firmware-name" property.
 *
 * Because mainline has no camera OIS pipeline consumer yet, the chip stays
 * powered down until userspace writes 1 to the "enable" sysfs attribute.
 * Writing 0 disables OIS and powers the chip off again; firmware is reloaded
 * on the next enable because the BU63164 loses it on power-down.
 *
 * Reference: Qualcomm msm_ois.c, ROHM bu63164.c, and Xiaomi's
 * com.qti.sensormodule.imx363.bin register tables for dipper.
 */

#include <linux/bits.h>
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/firmware.h>
#include <linux/i2c.h>
#include <linux/kernel.h>
#include <linux/minmax.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/nvmem-consumer.h>
#include <linux/pm.h>
#include <linux/property.h>
#include <linux/regmap.h>
#include <linux/regulator/consumer.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/sysfs.h>
#include <linux/types.h>

#include <media/v4l2-cci.h>

#define BU63164_DRIVER_NAME	"bu63164"

/* Packet opcodes, sent as the first byte on the CCI bus */
#define BU63164_OP_FIRM_DOWNLOAD	0x80
#define BU63164_OP_PERIPH_RW		0x82
#define BU63164_OP_MEMORY_RW		0x84
#define BU63164_OP_COEF_DOWNLOAD	0x88
#define BU63164_OP_SPECIAL_CMD		0x8c

/* Special command: enable DSP */
#define BU63164_SPECIAL_EI		0x0001

/* Memory-mapped registers (0x84xx on the wire) */
#define BU63164_MEM_OIS_STS		0xf7
#define BU63164_MEM_FIRMVER		0xf6
#define BU63164_MEM_CEFTYP		0x76
#define BU63164_MEM_EQCTL		0x7f

/* OIS_STS bit 2: firmware program download completed */
#define BU63164_OIS_STS_FW_READY	BIT(2)

/* EQCTL: position servo on / OIS off, and OIS on */
#define BU63164_EQCTL_SERVO_ONLY	0x0c0c
#define BU63164_EQCTL_OIS_ON		0x0d0d

/* Official msm_ois_download() uses 10-byte firmware chunks */
#define BU63164_XFER_SIZE		10

/* MCLK0 on Mi 8 is 24 MHz. */
#define BU63164_CLOCK_HZ		24000000

struct bu63164 {
	struct i2c_client *client;
	struct regmap *regmap;
	struct regulator *vdd;
	struct clk *clk;
	struct mutex lock;		/* protects power/firmware state and I2C */
	char firmware_name[64];
	bool firmware_explicit;
	bool module_detected;
	u32 clock_frequency;
	bool powered;
	bool firmware_loaded;
	bool enabled;
	bool restore_on_resume;
	u16 firmware_version;
	u16 coeff_version;
};

/*
 * Peripheral register write: 16-bit CCI address 0x82xx, little-endian data.
 */
static int bu63164_per_write(struct bu63164 *ois, u8 reg, u16 val)
{
	u8 data[2] = { val & 0xff, val >> 8 };

	return regmap_bulk_write(ois->regmap,
				 (BU63164_OP_PERIPH_RW << 8) | reg,
				 data, sizeof(data));
}

/*
 * Memory register write: 16-bit CCI address 0x84xx, little-endian data.
 */
static int bu63164_mem_write(struct bu63164 *ois, u8 reg, u16 val)
{
	u8 data[2] = { val & 0xff, val >> 8 };

	return regmap_bulk_write(ois->regmap,
				 (BU63164_OP_MEMORY_RW << 8) | reg,
				 data, sizeof(data));
}

/*
 * Memory register read.  The BU63164 returns memory reads big-endian even
 * though writes are little-endian; this matches the downstream bu63164.c
 * and msm_ois userspace implementations.
 */
static int bu63164_mem_read(struct bu63164 *ois, u8 reg, u16 *val)
{
	u8 data[2];
	int ret;

	ret = regmap_bulk_read(ois->regmap,
			       (BU63164_OP_MEMORY_RW << 8) | reg,
			       data, sizeof(data));
	if (ret)
		return ret;

	*val = (data[0] << 8) | data[1];
	return 0;
}

static int bu63164_special_cmd(struct bu63164 *ois, u16 cmd)
{
	u8 buf[2] = { BU63164_OP_SPECIAL_CMD, cmd & 0xff };
	int ret;

	ret = i2c_master_send(ois->client, buf, sizeof(buf));
	if (ret < 0)
		return ret;

	return ret == sizeof(buf) ? 0 : -EIO;
}

/*
 * Generic register write used by the official dipper register sequence.
 * The sequence mixes peripheral registers (0x82xx), memory registers
 * (0x84xx) and special commands (0x008c).
 */
static int bu63164_reg_write(struct bu63164 *ois, u16 reg, u16 val)
{
	if (reg == BU63164_OP_SPECIAL_CMD)
		return bu63164_special_cmd(ois, val);

	if ((reg & 0xff00) == (BU63164_OP_PERIPH_RW << 8))
		return bu63164_per_write(ois, reg & 0xff, val);

	if ((reg & 0xff00) == (BU63164_OP_MEMORY_RW << 8))
		return bu63164_mem_write(ois, reg & 0xff, val);

	dev_err(&ois->client->dev, "unsupported register address %#06x\n", reg);
	return -EINVAL;
}

static int bu63164_download_file(struct bu63164 *ois, const char *suffix,
				 u8 opcode)
{
	struct device *dev = &ois->client->dev;
	const struct firmware *fw;
	char name[96];
	size_t offset;
	int ret;

	snprintf(name, sizeof(name), "%s.%s", ois->firmware_name, suffix);

	ret = request_firmware(&fw, name, dev);
	if (ret) {
		dev_err(dev, "failed to load firmware %s: %d\n", name, ret);
		return ret;
	}
	if (!fw->size) {
		dev_err(dev, "firmware %s is empty\n", name);
		release_firmware(fw);
		return -EINVAL;
	}

	for (offset = 0; offset < fw->size; offset += BU63164_XFER_SIZE) {
		u8 buf[1 + BU63164_XFER_SIZE];
		size_t len = min_t(size_t, BU63164_XFER_SIZE,
				   fw->size - offset);

		buf[0] = opcode;
		memcpy(&buf[1], fw->data + offset, len);

		ret = i2c_master_send(ois->client, buf, len + 1);
		if (ret < 0) {
			dev_err(dev, "firmware %s write failed at %zu: %d\n",
				name, offset, ret);
			break;
		}
		if (ret != len + 1) {
			dev_err(dev, "firmware %s short write at %zu: %d\n",
				name, offset, ret);
			ret = -EIO;
			break;
		}
	}

	release_firmware(fw);
	return ret < 0 ? ret : 0;
}

static int bu63164_wait_fw_ready(struct bu63164 *ois)
{
	int ret = 0, i;
	u16 sts = 0;

	for (i = 0; i < 50; i++) {
		ret = bu63164_mem_read(ois, BU63164_MEM_OIS_STS, &sts);
		if (!ret && (sts & BU63164_OIS_STS_FW_READY))
			return 0;
		usleep_range(2000, 3000);
	}

	dev_err(&ois->client->dev,
		"firmware download did not complete (OIS_STS=%#06x, ret=%d)\n",
		sts, ret);
	return -ETIMEDOUT;
}

static int bu63164_vco0(struct bu63164 *ois)
{
	int ret;

	/* 24 MHz input, 36 MHz FVCO, 25 kHz reference */
	ret = bu63164_per_write(ois, 0x62, 24000 / 25 - 1);
	if (ret)
		return ret;
	ret = bu63164_per_write(ois, 0x63, 36000 / 25 - 1);
	if (ret)
		return ret;
	ret = bu63164_per_write(ois, 0x64, 0x4060);
	if (ret)
		return ret;
	ret = bu63164_per_write(ois, 0x60, 0x3011);
	if (ret)
		return ret;
	ret = bu63164_per_write(ois, 0x65, 0x0080);
	if (ret)
		return ret;
	ret = bu63164_per_write(ois, 0x61, 0x8002);
	if (ret)
		return ret;
	ret = bu63164_per_write(ois, 0x61, 0x8003);
	if (ret)
		return ret;
	ret = bu63164_per_write(ois, 0x61, 0x8809);
	if (ret)
		return ret;

	/* Wait for the internal PLL to lock. */
	usleep_range(30000, 35000);
	return 0;
}

static int bu63164_vco1(struct bu63164 *ois)
{
	int ret;

	ret = bu63164_per_write(ois, 0x05, 0x000c);
	if (ret)
		return ret;
	return bu63164_per_write(ois, 0x05, 0x000d);
}

/*
 * Official Mi 8 OIS init sequence taken from com.qti.sensormodule.imx363.bin
 * (OISDriver: regSetting 0x84b + 0x855).  It starts with the PLL clock switch
 * and DSP wake-up, programs the gyro/filter/limiter registers for the rear
 * camera, and ends with EQCTL=0x0d0d (OIS on).  The caller clears OIS again
 * so the chip stays in position-servo-only mode until enabled.
 */
static const u16 bu63164_init_table[][2] = {
	{ 0x8205, 0x0c00 },
	{ 0x8205, 0x0d00 },
	{ 0x008c, BU63164_SPECIAL_EI },

	{ 0x847f, 0x0c0c },
	{ 0x8436, 0x7ffd },
	{ 0x8440, 0x3fff },
	{ 0x8443, 0x28f0 },
	{ 0x841b, 0x0080 },
	{ 0x84b6, 0x7ffd },
	{ 0x84c0, 0x3fff },
	{ 0x84c3, 0x28f0 },
	{ 0x849b, 0x0080 },
	{ 0x8438, 0x143a },
	{ 0x84b8, 0x143a },
	{ 0x8447, 0x0d38 },
	{ 0x84c7, 0x0d38 },
	{ 0x8290, 0x7ffd },
	{ 0x8296, 0x0180 },
	{ 0x8291, 0x0005 },
	{ 0x8292, 0x0002 },
	{ 0x8299, 0x0480 },
	{ 0x843a, 0x005a },
	{ 0x84ba, 0x005a },
	{ 0x843b, 0x00c6 },
	{ 0x84bb, 0x00c6 },
	{ 0x847f, 0x0d0d },
};

static int bu63164_apply_init_table(struct bu63164 *ois)
{
	int ret, i;

	for (i = 0; i < ARRAY_SIZE(bu63164_init_table); i++) {
		ret = bu63164_reg_write(ois, bu63164_init_table[i][0],
					bu63164_init_table[i][1]);
		if (ret)
			return ret;
	}

	/* Leave OIS off until userspace enables it. */
	return bu63164_mem_write(ois, BU63164_MEM_EQCTL,
				 BU63164_EQCTL_SERVO_ONLY);
}

/*
 * Mi 8 uses two rear camera module vendors: SEMCO (0x14/other) with
 * dipper_ois firmware and LITEON (EEPROM vendor ID 0x15) with
 * dipper_ois_liteon firmware.  Read the vendor byte from the rear camera
 * EEPROM (dipper-rear-eeprom nvmem provider) on first enable unless the DT
 * pinned a firmware-name explicitly.  Returns -EPROBE_DEFER when the EEPROM
 * provider or fixed-layout cells are not ready yet, so the caller retries
 * instead of silently loading the SEMCO firmware on a LITEON module.
 */
static int bu63164_detect_module(struct bu63164 *ois)
{
	struct device *dev = &ois->client->dev;
	struct nvmem_cell *cell;
	size_t len = 0;
	u8 *id;

	if (ois->firmware_explicit || ois->module_detected)
		return 0;

	cell = devm_nvmem_cell_get(dev, "module-vendor");
	if (IS_ERR(cell)) {
		int err = PTR_ERR(cell);

		if (err == -EPROBE_DEFER)
			return err;
		ois->module_detected = true;
		if (err != -ENOENT && err != -ENODEV)
			dev_dbg(dev, "module vendor nvmem unavailable: %d\n", err);
		return 0;
	}

	id = nvmem_cell_read(cell, &len);
	if (IS_ERR(id)) {
		int err = PTR_ERR(id);

		if (err == -EPROBE_DEFER)
			return err;
		dev_dbg(dev, "failed to read module vendor ID: %d\n", err);
		ois->module_detected = true;
		return 0;
	}

	ois->module_detected = true;
	if (len == 1 && id[0] == 0x15) {
		strscpy(ois->firmware_name, "dipper_ois_liteon",
			sizeof(ois->firmware_name));
		dev_info(dev, "LITEON module detected (vendor 0x%02x), using %s firmware\n",
			 id[0], ois->firmware_name);
	}
	kfree(id);
	return 0;
}

static int bu63164_load_firmware(struct bu63164 *ois)
{
	struct device *dev = &ois->client->dev;
	int ret;

	if (ois->firmware_loaded)
		return 0;

	ret = bu63164_detect_module(ois);
	if (ret)
		return ret;

	ret = bu63164_vco0(ois);
	if (ret) {
		dev_err(dev, "VCOSET0 failed: %d\n", ret);
		return ret;
	}

	ret = bu63164_download_file(ois, "prog", BU63164_OP_FIRM_DOWNLOAD);
	if (ret)
		return ret;

	ret = bu63164_wait_fw_ready(ois);
	if (ret)
		return ret;

	ret = bu63164_download_file(ois, "coeff", BU63164_OP_COEF_DOWNLOAD);
	if (ret)
		return ret;

	ret = bu63164_mem_read(ois, BU63164_MEM_FIRMVER, &ois->firmware_version);
	if (ret)
		return ret;
	ret = bu63164_mem_read(ois, BU63164_MEM_CEFTYP, &ois->coeff_version);
	if (ret)
		return ret;

	ret = bu63164_vco1(ois);
	if (ret) {
		dev_err(dev, "VCOSET1 failed: %d\n", ret);
		return ret;
	}

	ret = bu63164_apply_init_table(ois);
	if (ret) {
		dev_err(dev, "init table failed: %d\n", ret);
		return ret;
	}

	ois->firmware_loaded = true;
	dev_info(dev, "firmware %s loaded (fw=%#06x coeff=%#06x)\n",
		 ois->firmware_name, ois->firmware_version, ois->coeff_version);
	return 0;
}

static int bu63164_power_on(struct bu63164 *ois)
{
	struct device *dev = &ois->client->dev;
	int ret;

	if (ois->powered)
		return 0;

	ret = regulator_enable(ois->vdd);
	if (ret) {
		dev_err(dev, "failed to enable OIS regulator: %d\n", ret);
		return ret;
	}

	usleep_range(1000, 2000);

	if (ois->clk) {
		ret = clk_set_rate(ois->clk, ois->clock_frequency);
		if (ret) {
			dev_err(dev, "failed to set OIS clock rate: %d\n", ret);
			goto err_reg;
		}

		ret = clk_prepare_enable(ois->clk);
		if (ret) {
			dev_err(dev, "failed to enable OIS clock: %d\n", ret);
			goto err_reg;
		}
	}

	usleep_range(1000, 2000);
	ois->powered = true;
	return 0;

err_reg:
	regulator_disable(ois->vdd);
	return ret;
}

static void bu63164_power_off(struct bu63164 *ois)
{
	if (!ois->powered)
		return;

	if (ois->clk)
		clk_disable_unprepare(ois->clk);

	regulator_disable(ois->vdd);
	ois->powered = false;
	ois->firmware_loaded = false;
	ois->enabled = false;
}

static int bu63164_suspend(struct device *dev)
{
	struct bu63164 *ois = dev_get_drvdata(dev);

	mutex_lock(&ois->lock);
	ois->restore_on_resume = ois->enabled;
	if (ois->powered) {
		if (ois->firmware_loaded &&
		    bu63164_mem_write(ois, BU63164_MEM_EQCTL,
				      BU63164_EQCTL_SERVO_ONLY))
			dev_warn(dev, "failed to park OIS before suspend\n");
		bu63164_power_off(ois);
	}
	mutex_unlock(&ois->lock);

	return 0;
}

static int bu63164_resume(struct device *dev)
{
	struct bu63164 *ois = dev_get_drvdata(dev);
	bool restore;
	int ret = 0;

	mutex_lock(&ois->lock);
	restore = ois->restore_on_resume;
	ois->restore_on_resume = false;

	if (restore) {
		ret = bu63164_power_on(ois);
		if (!ret)
			ret = bu63164_load_firmware(ois);
		if (!ret)
			ret = bu63164_mem_write(ois, BU63164_MEM_EQCTL,
						BU63164_EQCTL_OIS_ON);
		if (!ret) {
			ois->enabled = true;
			usleep_range(10000, 15000);
			dev_info(dev, "OIS restored after resume\n");
		} else {
			dev_err(dev, "failed to restore OIS after resume: %d\n",
				ret);
			bu63164_power_off(ois);
		}
	}
	mutex_unlock(&ois->lock);

	return 0;
}

static DEFINE_SIMPLE_DEV_PM_OPS(bu63164_pm_ops, bu63164_suspend,
				bu63164_resume);

static ssize_t enable_store(struct device *dev, struct device_attribute *attr,
			    const char *buf, size_t count)
{
	struct bu63164 *ois = dev_get_drvdata(dev);
	bool enable;
	int ret;

	ret = kstrtobool(buf, &enable);
	if (ret)
		return ret;

	mutex_lock(&ois->lock);

	if (enable) {
		ret = bu63164_power_on(ois);
		if (!ret)
			ret = bu63164_load_firmware(ois);
		if (!ret)
			ret = bu63164_mem_write(ois, BU63164_MEM_EQCTL,
						BU63164_EQCTL_OIS_ON);
		if (!ret) {
			ois->enabled = true;
			usleep_range(10000, 15000);
		} else {
			bu63164_power_off(ois);
		}
	} else {
		if (ois->powered) {
			if (ois->firmware_loaded)
				bu63164_mem_write(ois, BU63164_MEM_EQCTL,
						  BU63164_EQCTL_SERVO_ONLY);
			bu63164_power_off(ois);
		}
		ret = 0;
	}

	mutex_unlock(&ois->lock);
	return ret ? ret : count;
}

static ssize_t enable_show(struct device *dev, struct device_attribute *attr,
			   char *buf)
{
	struct bu63164 *ois = dev_get_drvdata(dev);
	bool enabled;

	mutex_lock(&ois->lock);
	enabled = ois->enabled;
	mutex_unlock(&ois->lock);

	return sysfs_emit(buf, "%u\n", enabled);
}
static DEVICE_ATTR_RW(enable);

static ssize_t status_show(struct device *dev, struct device_attribute *attr,
			   char *buf)
{
	struct bu63164 *ois = dev_get_drvdata(dev);
	u16 sts;
	int ret;

	mutex_lock(&ois->lock);
	if (!ois->powered) {
		mutex_unlock(&ois->lock);
		return sysfs_emit(buf, "powered-off\n");
	}

	ret = bu63164_mem_read(ois, BU63164_MEM_OIS_STS, &sts);
	mutex_unlock(&ois->lock);
	if (ret)
		return ret;

	return sysfs_emit(buf, "%#06x\n", sts);
}
static DEVICE_ATTR_RO(status);

static ssize_t firmware_version_show(struct device *dev,
				     struct device_attribute *attr, char *buf)
{
	struct bu63164 *ois = dev_get_drvdata(dev);
	u16 version;

	mutex_lock(&ois->lock);
	if (!ois->firmware_loaded) {
		mutex_unlock(&ois->lock);
		return sysfs_emit(buf, "unloaded\n");
	}
	version = ois->firmware_version;
	mutex_unlock(&ois->lock);

	return sysfs_emit(buf, "%#06x\n", version);
}
static DEVICE_ATTR_RO(firmware_version);

static ssize_t coeff_version_show(struct device *dev,
				  struct device_attribute *attr, char *buf)
{
	struct bu63164 *ois = dev_get_drvdata(dev);
	u16 version;

	mutex_lock(&ois->lock);
	if (!ois->firmware_loaded) {
		mutex_unlock(&ois->lock);
		return sysfs_emit(buf, "unloaded\n");
	}
	version = ois->coeff_version;
	mutex_unlock(&ois->lock);

	return sysfs_emit(buf, "%#06x\n", version);
}
static DEVICE_ATTR_RO(coeff_version);

static struct attribute *bu63164_attrs[] = {
	&dev_attr_enable.attr,
	&dev_attr_status.attr,
	&dev_attr_firmware_version.attr,
	&dev_attr_coeff_version.attr,
	NULL,
};

static const struct attribute_group bu63164_group = {
	.attrs = bu63164_attrs,
};

static int bu63164_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	const char *firmware_name = NULL;
	struct bu63164 *ois;
	int ret;

	ois = devm_kzalloc(dev, sizeof(*ois), GFP_KERNEL);
	if (!ois)
		return -ENOMEM;

	ois->client = client;
	mutex_init(&ois->lock);

	ois->regmap = devm_cci_regmap_init_i2c(client, 16);
	if (IS_ERR_OR_NULL(ois->regmap))
		return ois->regmap ? PTR_ERR(ois->regmap) : -ENODEV;

	ois->vdd = devm_regulator_get(dev, "vdd");
	if (IS_ERR(ois->vdd))
		return dev_err_probe(dev, PTR_ERR(ois->vdd),
				     "failed to get vdd supply\n");

	ois->clk = devm_clk_get_optional(dev, NULL);
	if (IS_ERR(ois->clk))
		return dev_err_probe(dev, PTR_ERR(ois->clk),
				     "failed to get OIS clock\n");

	ois->clock_frequency = BU63164_CLOCK_HZ;
	ret = device_property_read_u32(dev, "clock-frequency",
				       &ois->clock_frequency);
	if (ret && ret != -EINVAL)
		return ret;

	ois->firmware_explicit = device_property_present(dev, "firmware-name");
	ret = device_property_read_string(dev, "firmware-name", &firmware_name);
	if (ret && ret != -EINVAL)
		return ret;
	if (ret || !firmware_name || !firmware_name[0])
		firmware_name = "dipper_ois";

	strscpy(ois->firmware_name, firmware_name, sizeof(ois->firmware_name));
	i2c_set_clientdata(client, ois);

	ret = devm_device_add_group(dev, &bu63164_group);
	if (ret) {
		dev_err(dev, "failed to add sysfs attributes: %d\n", ret);
		return ret;
	}

	dev_info(dev, "ROHM BU63164 OIS ready (firmware=%s, clock=%u Hz)\n",
		 ois->firmware_name, ois->clock_frequency);
	return 0;
}

static void bu63164_remove(struct i2c_client *client)
{
	struct bu63164 *ois = i2c_get_clientdata(client);

	mutex_lock(&ois->lock);
	bu63164_power_off(ois);
	mutex_unlock(&ois->lock);
}

static const struct of_device_id bu63164_of_match[] = {
	{ .compatible = "rohm,bu63164" },
	{ }
};
MODULE_DEVICE_TABLE(of, bu63164_of_match);

static const struct i2c_device_id bu63164_id[] = {
	{ BU63164_DRIVER_NAME, 0 },
	{ }
};
MODULE_DEVICE_TABLE(i2c, bu63164_id);

static struct i2c_driver bu63164_driver = {
	.driver = {
		.name = BU63164_DRIVER_NAME,
		.of_match_table = bu63164_of_match,
		.pm = pm_sleep_ptr(&bu63164_pm_ops),
	},
	.probe = bu63164_probe,
	.remove = bu63164_remove,
	.id_table = bu63164_id,
};

module_i2c_driver(bu63164_driver);

MODULE_DESCRIPTION("ROHM BU63164 OIS controller driver (Xiaomi Mi 8)");
MODULE_LICENSE("GPL");
MODULE_FIRMWARE("dipper_ois.prog");
MODULE_FIRMWARE("dipper_ois.coeff");
MODULE_FIRMWARE("dipper_ois_liteon.prog");
MODULE_FIRMWARE("dipper_ois_liteon.coeff");
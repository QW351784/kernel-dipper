// SPDX-License-Identifier: GPL-2.0-only
/*
 * ROHM BU64753 autofocus VCM driver for Xiaomi Mi 8 (dipper)
 *
 * Mi 8 rear camera modules come in two variants:
 *   - SEMCO: IMX363 + AK7372 VCM (handled by the mainline ak7375 driver)
 *   - LITEON: IMX363 + ROHM BU64753 VCM on CCI master 0, 7-bit address 0x76
 *
 * The BU64753 is a Hall-sensor closed-loop autofocus driver.  It uses
 * 8-bit register addresses with 16-bit big-endian data on CCI.  At power-on
 * the chip is reset through register 0x07 and reports 0x0004 in the 16-bit
 * status register 0xf7 once its internal defaults are ready.  If the status
 * differs, the 60-byte per-module calibration blob must be loaded from the
 * rear camera EEPROM (offset 7856..7915, exposed as the "calibration" nvmem
 * cell).  Afterwards the official init table is written and the lens is
 * positioned through register 0x45.
 *
 * Reference: LineageOS msm camera cam_actuator/cam_eeprom (CONFIG_USE_ROHM_BU64753)
 * and Xiaomi's com.qti.sensormodule.liteon_imx363.bin on dipper.
 */

#include <linux/delay.h>
#include <linux/i2c.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/nvmem-consumer.h>
#include <linux/pm_runtime.h>
#include <linux/regmap.h>
#include <linux/regulator/consumer.h>
#include <linux/slab.h>

#include <media/v4l2-cci.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-device.h>
#include <media/v4l2-event.h>

#define BU64753_DRIVER_NAME	"bu64753"

#define BU64753_REG_MODE	CCI_REG16(0x07)
#define BU64753_MODE_STANDBY	0x0000
#define BU64753_MODE_ACTIVE	0x0080

#define BU64753_REG_STATUS	CCI_REG16(0xf7)
#define BU64753_STATUS_READY	0x0004

#define BU64753_REG_CS_HI	CCI_REG16(0x52)
#define BU64753_REG_CAL_ADDR	CCI_REG16(0x50)
#define BU64753_REG_CAL_DATA	CCI_REG16(0x51)
#define BU64753_CS_MAGIC	0x8000

#define BU64753_REG_FOCUS	CCI_REG16(0x45)
#define BU64753_FOCUS_MAX	1023
#define BU64753_FOCUS_STEP	1

#define BU64753_CAL_LEN		60
#define BU64753_CAL_WORDS	(BU64753_CAL_LEN / 2)

#define BU64753_POWER_ON_DELAY_US	1000

/* Official Mi 8 LITEON module init table (actuator_driver_init6). */
static const struct cci_reg_sequence bu64753_init_regs[] = {
	{ CCI_REG16(0xf1), 0xfd00 },
	{ CCI_REG16(0xf2), 0x1878 },
	{ CCI_REG16(0xf3), 0x0400 },
	{ CCI_REG16(0xf5), 0xfcc0 },
	{ CCI_REG16(0xf8), 0x0000 },
	{ CCI_REG16(0xde), 0x0aaa },
	{ CCI_REG16(0xdf), 0x6000 },
	{ CCI_REG16(0xbe), 0x5800 },
	{ CCI_REG16(0xce), 0x8500 },
	{ CCI_REG16(0xb0), 0x1999 },
	{ CCI_REG16(0xb1), 0x7fff },
	{ CCI_REG16(0xb2), 0x7fff },
	{ CCI_REG16(0xb3), 0x8400 },
	{ CCI_REG16(0xd0), 0x0298 },
	{ CCI_REG16(0xd1), 0x63c7 },
	{ CCI_REG16(0xd2), 0xae14 },
	{ CCI_REG16(0xd3), 0x7fff },
	{ CCI_REG16(0xd4), 0x7fff },
	{ CCI_REG16(0xd9), 0x0404 },
};

struct bu64753 {
	struct v4l2_subdev sd;
	struct v4l2_ctrl_handler ctrls;
	struct v4l2_ctrl *focus;
	struct device *dev;
	struct regmap *map;
	struct regulator_bulk_data supplies[2];
	struct nvmem_cell *calibration;
	bool powered;
};

static inline struct bu64753 *to_bu64753(struct v4l2_ctrl *ctrl)
{
	return container_of(ctrl->handler, struct bu64753, ctrls);
}

static inline struct bu64753 *sd_to_bu64753(struct v4l2_subdev *sd)
{
	return container_of(sd, struct bu64753, sd);
}

static inline struct bu64753 *dev_to_bu64753(struct device *dev)
{
	return sd_to_bu64753(dev_get_drvdata(dev));
}

static int bu64753_write(struct bu64753 *lens, u32 reg, u64 val)
{
	return cci_write(lens->map, reg, val, NULL);
}

static int bu64753_read_calibration(struct bu64753 *lens, u8 *cal)
{
	size_t len = 0;
	void *data;
	bool all_same = true;
	int i;

	if (!lens->calibration)
		return -ENOENT;

	data = nvmem_cell_read(lens->calibration, &len);
	if (IS_ERR(data))
		return PTR_ERR(data);

	if (len != BU64753_CAL_LEN) {
		kfree(data);
		return -EINVAL;
	}

	memcpy(cal, data, BU64753_CAL_LEN);
	kfree(data);

	/* Reject blank EEPROM cells (all 0x00 or all 0xff) */
	for (i = 1; i < BU64753_CAL_LEN; i++) {
		if (cal[i] != cal[0]) {
			all_same = false;
			break;
		}
	}
	if (all_same && (cal[0] == 0x00 || cal[0] == 0xff))
		return -ENODATA;

	return 0;
}

static int bu64753_load_calibration(struct bu64753 *lens, const u8 *cal)
{
	u16 words[BU64753_CAL_WORDS];
	int i, ret;

	for (i = 0; i < BU64753_CAL_WORDS; i++)
		words[i] = (cal[i * 2] << 8) | cal[i * 2 + 1];

	ret = bu64753_write(lens, BU64753_REG_CS_HI, BU64753_CS_MAGIC);
	if (ret)
		return ret;

	/* Calibration slots 0..14 live at 0x50 index 0..14. */
	for (i = 0; i < 15; i++) {
		ret = bu64753_write(lens, BU64753_REG_CAL_ADDR, i);
		if (ret)
			return ret;
		ret = bu64753_write(lens, BU64753_REG_CAL_DATA, words[i]);
		if (ret)
			return ret;
	}

	/* Slots 15..29 live at 0x50 index 0x21..0x2f. */
	for (i = 0; i < 15; i++) {
		ret = bu64753_write(lens, BU64753_REG_CAL_ADDR, 0x21 + i);
		if (ret)
			return ret;
		ret = bu64753_write(lens, BU64753_REG_CAL_DATA, words[15 + i]);
		if (ret)
			return ret;
	}

	return 0;
}

static int bu64753_activate(struct bu64753 *lens)
{
	int ret;

	ret = bu64753_write(lens, BU64753_REG_MODE, BU64753_MODE_STANDBY);
	if (ret)
		return ret;
	usleep_range(BU64753_POWER_ON_DELAY_US,
		     BU64753_POWER_ON_DELAY_US + 500);

	ret = bu64753_write(lens, BU64753_REG_MODE, BU64753_MODE_ACTIVE);
	if (ret)
		return ret;
	usleep_range(BU64753_POWER_ON_DELAY_US,
		     BU64753_POWER_ON_DELAY_US + 500);

	return 0;
}

static int bu64753_resume(struct device *dev)
{
	struct bu64753 *lens = dev_to_bu64753(dev);
	u8 cal[BU64753_CAL_LEN];
	u64 status = 0;
	int ret;

	ret = regulator_bulk_enable(ARRAY_SIZE(lens->supplies),
				    lens->supplies);
	if (ret)
		return ret;

	usleep_range(BU64753_POWER_ON_DELAY_US,
		     BU64753_POWER_ON_DELAY_US + 500);

	ret = bu64753_activate(lens);
	if (ret)
		goto err_power_off;

	ret = cci_read(lens->map, BU64753_REG_STATUS, &status, NULL);
	if (ret)
		goto err_power_off;

	if (status != BU64753_STATUS_READY) {
		ret = bu64753_read_calibration(lens, cal);
		if (!ret) {
			ret = bu64753_load_calibration(lens, cal);
			if (ret)
				goto err_power_off;

			ret = bu64753_activate(lens);
			if (ret)
				goto err_power_off;

			ret = cci_read(lens->map, BU64753_REG_STATUS,
				       &status, NULL);
			if (ret)
				goto err_power_off;
			if (status != BU64753_STATUS_READY)
				dev_warn(dev,
					 "BU64753 still reports status %#llx after calibration\n",
					 status);
		} else if (ret != -ENOENT && ret != -ENODATA) {
			dev_warn(dev,
				 "rear camera EEPROM calibration unavailable: %d\n",
				 ret);
		}
	}

	ret = cci_multi_reg_write(lens->map, bu64753_init_regs,
				  ARRAY_SIZE(bu64753_init_regs), NULL);
	if (ret)
		goto err_power_off;

	ret = bu64753_write(lens, BU64753_REG_FOCUS, lens->focus->val);
	if (ret)
		goto err_power_off;

	lens->powered = true;
	return 0;

err_power_off:
	regulator_bulk_disable(ARRAY_SIZE(lens->supplies), lens->supplies);
	return ret;
}

static int bu64753_suspend(struct device *dev)
{
	struct bu64753 *lens = dev_to_bu64753(dev);
	int ret = 0;

	if (!lens->powered)
		return 0;

	ret = bu64753_write(lens, BU64753_REG_MODE, BU64753_MODE_STANDBY);
	if (ret)
		dev_warn(dev, "failed to standby BU64753: %d\n", ret);

	regulator_bulk_disable(ARRAY_SIZE(lens->supplies), lens->supplies);
	lens->powered = false;

	return ret;
}

static int bu64753_set_ctrl(struct v4l2_ctrl *ctrl)
{
	struct bu64753 *lens = to_bu64753(ctrl);
	int ret;

	if (ctrl->id != V4L2_CID_FOCUS_ABSOLUTE)
		return -EINVAL;

	ret = pm_runtime_get_if_in_use(lens->dev);
	if (ret <= 0)
		return ret < 0 ? ret : 0;

	ret = bu64753_write(lens, BU64753_REG_FOCUS, ctrl->val);
	pm_runtime_mark_last_busy(lens->dev);
	pm_runtime_put_autosuspend(lens->dev);

	return ret;
}

static const struct v4l2_ctrl_ops bu64753_ctrl_ops = {
	.s_ctrl = bu64753_set_ctrl,
};

static int bu64753_open(struct v4l2_subdev *sd, struct v4l2_subdev_fh *fh)
{
	return pm_runtime_resume_and_get(sd->dev);
}

static int bu64753_close(struct v4l2_subdev *sd, struct v4l2_subdev_fh *fh)
{
	pm_runtime_mark_last_busy(sd->dev);
	pm_runtime_put_autosuspend(sd->dev);

	return 0;
}

static const struct v4l2_subdev_internal_ops bu64753_internal_ops = {
	.open = bu64753_open,
	.close = bu64753_close,
};

static const struct v4l2_subdev_core_ops bu64753_core_ops = {
	.log_status = v4l2_ctrl_subdev_log_status,
	.subscribe_event = v4l2_ctrl_subdev_subscribe_event,
	.unsubscribe_event = v4l2_event_subdev_unsubscribe,
};

static const struct v4l2_subdev_ops bu64753_subdev_ops = {
	.core = &bu64753_core_ops,
};

static int bu64753_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct bu64753 *lens;
	int ret;

	lens = devm_kzalloc(dev, sizeof(*lens), GFP_KERNEL);
	if (!lens)
		return -ENOMEM;

	lens->dev = dev;
	lens->map = devm_cci_regmap_init_i2c(client, 8);
	if (IS_ERR_OR_NULL(lens->map))
		return lens->map ? PTR_ERR(lens->map) : -ENODEV;

	lens->supplies[0].supply = "vcc";
	lens->supplies[1].supply = "vio";
	ret = devm_regulator_bulk_get(dev, ARRAY_SIZE(lens->supplies),
				      lens->supplies);
	if (ret)
		return dev_err_probe(dev, ret,
				     "failed to get BU64753 supplies\n");

	lens->calibration = devm_nvmem_cell_get(dev, "calibration");
	if (IS_ERR(lens->calibration)) {
		ret = PTR_ERR(lens->calibration);
		if (ret == -EPROBE_DEFER)
			return ret;
		if (ret != -ENOENT && ret != -ENODEV)
			dev_warn(dev, "no calibration nvmem cell: %d\n", ret);
		lens->calibration = NULL;
	}

	v4l2_i2c_subdev_init(&lens->sd, client, &bu64753_subdev_ops);
	lens->sd.flags |= V4L2_SUBDEV_FL_HAS_DEVNODE |
			  V4L2_SUBDEV_FL_HAS_EVENTS;
	lens->sd.internal_ops = &bu64753_internal_ops;
	lens->sd.entity.function = MEDIA_ENT_F_LENS;

	v4l2_ctrl_handler_init(&lens->ctrls, 1);
	lens->focus = v4l2_ctrl_new_std(&lens->ctrls, &bu64753_ctrl_ops,
					V4L2_CID_FOCUS_ABSOLUTE, 0,
					BU64753_FOCUS_MAX, BU64753_FOCUS_STEP,
					0);
	if (lens->ctrls.error) {
		ret = lens->ctrls.error;
		dev_err_probe(dev, ret, "failed to create focus control\n");
		goto err_ctrl_free;
	}
	lens->sd.ctrl_handler = &lens->ctrls;

	ret = media_entity_pads_init(&lens->sd.entity, 0, NULL);
	if (ret)
		goto err_ctrl_free;

	pm_runtime_set_autosuspend_delay(dev, 500);
	pm_runtime_use_autosuspend(dev);
	pm_runtime_set_suspended(dev);
	pm_runtime_enable(dev);

	ret = pm_runtime_resume_and_get(dev);
	if (ret < 0)
		goto err_pm_disable;

	ret = v4l2_async_register_subdev(&lens->sd);
	pm_runtime_mark_last_busy(dev);
	pm_runtime_put_autosuspend(dev);
	if (ret)
		goto err_pm_disable;

	dev_info(dev, "ROHM BU64753 VCM ready\n");
	return 0;

err_pm_disable:
	pm_runtime_disable(dev);
	if (!pm_runtime_status_suspended(dev))
		bu64753_suspend(dev);
	media_entity_cleanup(&lens->sd.entity);
err_ctrl_free:
	v4l2_ctrl_handler_free(&lens->ctrls);
	return ret;
}

static void bu64753_remove(struct i2c_client *client)
{
	struct bu64753 *lens = sd_to_bu64753(i2c_get_clientdata(client));

	v4l2_async_unregister_subdev(&lens->sd);
	pm_runtime_disable(&client->dev);
	if (!pm_runtime_status_suspended(&client->dev))
		bu64753_suspend(&client->dev);
	media_entity_cleanup(&lens->sd.entity);
	v4l2_ctrl_handler_free(&lens->ctrls);
}

static const struct dev_pm_ops bu64753_pm_ops = {
	SET_RUNTIME_PM_OPS(bu64753_suspend, bu64753_resume, NULL)
};

static const struct of_device_id bu64753_of_match[] = {
	{ .compatible = "rohm,bu64753" },
	{ }
};
MODULE_DEVICE_TABLE(of, bu64753_of_match);

static struct i2c_driver bu64753_driver = {
	.driver = {
		.name = BU64753_DRIVER_NAME,
		.pm = &bu64753_pm_ops,
		.of_match_table = bu64753_of_match,
	},
	.probe = bu64753_probe,
	.remove = bu64753_remove,
};

module_i2c_driver(bu64753_driver);

MODULE_DESCRIPTION("ROHM BU64753 autofocus VCM driver (Xiaomi Mi 8 LITEON module)");
MODULE_LICENSE("GPL");
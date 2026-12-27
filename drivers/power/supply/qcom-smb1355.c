// SPDX-License-Identifier: GPL-2.0-only
/*
 * Qualcomm SMB1355 / SMB1354 parallel charger driver.
 *
 * The SMB1355 and SMB1354 are I2C parallel chargers used on several
 * SDM845 boards (Xiaomi Mi 8 uses one of each on i2c10 at addresses
 * 0x08 and 0x0c).  The register layout and init sequence follow the
 * downstream Qualcomm driver and the standalone AuxiliaryOS port.
 *
 * Charging is intentionally left disabled after probe.  Mainline does
 * not have Qualcomm's parallel-charger / pmic-voter coordination layer,
 * so the SMB1355 must not autonomously push current in parallel with the
 * PMI8998 charger: without the main charger's CV/termination/thermal
 * votes that could overcharge the pack.  Userspace can opt in through
 * the standard power_supply charge_behaviour / constant_charge_current
 * sysfs controls once the board configuration has been validated.
 */

#include <linux/bits.h>
#include <linux/device.h>
#include <linux/i2c.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/power_supply.h>
#include <linux/property.h>
#include <linux/regmap.h>
#include <linux/workqueue.h>

#define SMB1355_REVID_MFG_ID_SPARE_REG		0x01ff
#define SMB1355_CHGR_CHARGING_ENABLE_CMD_REG	0x1042
#define SMB1355_CHARGING_ENABLE_CMD_BIT		BIT(0)
#define SMB1355_BATTERY_STATUS_3_REG		0x100c
#define SMB1355_BATTERY_STATUS_3_CHARGING_BIT	BIT(3)
#define SMB1355_CHGR_CFG2_REG			0x1051
#define SMB1355_CHG_EN_SRC_BIT			BIT(7)
#define SMB1355_CHG_EN_POLARITY_BIT		BIT(6)
#define SMB1355_CFG_REG				0x1053
#define SMB1355_FAST_CHARGE_CURRENT_CFG_REG	0x1061
#define SMB1355_CHGR_BATTOV_CFG_REG		0x1070
#define SMB1355_CHGR_PRE_TO_FAST_THRESHOLD_CFG_REG 0x1074
#define SMB1355_BATIF_ENG_SMISC_CFG_REG		0x1272
#define SMB1355_BATIF_CFG_SMISC_BATID_REG	0x1273
#define SMB1355_BATIF_ENG_SMISC_DIETEMP_REG	0x12c0
#define SMB1355_BATIF_ENG_SCMISC_CFG_REG	0x12c1
#define SMB1355_BATIF_ENG_SCMISC_SPARE1_REG	0x12c2
#define SMB1355_BATIF_ENG_SCMISC_SEC_ACCESS_REG	0x12d0
#define SMB1355_ANA2_TR_SBQ_ICL_1X_REF_OFFSET_REG 0x11f5
#define SMB1355_USBIN_CURRENT_LIMIT_CFG_REG	0x1370
#define SMB1355_USB_TR_SCPATH_ICL_1X_GAIN_REG	0x13f2
#define SMB1355_ANA1_ENG_SREFGEN_CFG2_REG	0x14c1
#define SMB1355_MISC_STATUS_REG			0x160b
#define SMB1355_BANDGAP_ENABLE_REG		0x1642
#define SMB1355_BANDGAP_ENABLE_CMD_BIT		BIT(0)
#define SMB1355_BARK_BITE_WDOG_PET_REG		0x1643
#define SMB1355_BARK_BITE_WDOG_PET_BIT		BIT(0)
#define SMB1355_CLOCK_REQUEST_REG		0x1644
#define SMB1355_CLOCK_REQUEST_CMD_BIT		BIT(0)
#define SMB1355_WD_CFG_REG			0x1651
#define SMB1355_WDOG_TIMER_EN_BIT		BIT(0)
#define SMB1355_WDOG_TIMER_EN_ON_PLUGIN_BIT	BIT(1)
#define SMB1355_BITE_WDOG_INT_EN_BIT		BIT(5)
#define SMB1355_BARK_WDOG_INT_EN_BIT		BIT(6)
#define SMB1355_SNARL_BARK_BITE_WD_CFG_REG	0x1653
#define SMB1355_BITE_WDOG_DISABLE_CHARGING_BIT	BIT(7)
#define SMB1355_BITE_WDOG_TIMEOUT_MASK		GENMASK(1, 0)
#define SMB1355_BITE_WDOG_TIMEOUT_8S		3
#define SMB1355_MISC_CHGR_TRIM_OPTIONS_REG	0x1655
#define SMB1355_MISC_THERMREG_SRC_CFG_REG	0x1670
#define SMB1355_MISC_CUST_SDCDC_CLK_CFG_REG	0x16a0
#define SMB1355_MISC_CUST_SDCDC_ILIMIT_CFG_REG	0x16a1
#define SMB1355_MISC_ENG_SDCDC_INPUT_CURRENT_CFG1_REG 0x16c8
#define SMB1355_MISC_ENG_SDCDC_INPUT_CURRENT_CFG2_REG 0x16c9
#define SMB1355_MISC_ENG_SDCDC_RESERVE3_REG	0x16cb

#define SMB1355_SEC_ACCESS_OFFSET		0xd0
#define SMB1355_SEC_ACCESS_KEY			0xa5
#define SMB1355_FCC_STEP_UA			25000
#define SMB1355_FCC_MAX_UA			6000000
#define SMB1354_FCC_MAX_UA			2500000
#define SMB1355_ICL_MIN_UA			100000
#define SMB1355_ICL_STEP_UA			30000
#define SMB1355_ICL_MAX_UA			5000000
#define SMB1355_BATTOV_MIN_UV			2450000
#define SMB1355_BATTOV_MAX_UV			4900000
#define SMB1355_BATTOV_STEP_UV			10000
#define SMB1355_WATCHDOG_PET_MS			4000
#define SMB1355_MONITOR_INTERVAL_MS		2000
#define SMB1355_AUTO_CV_MARGIN_UV		60000
#define SMB1355_AUTO_TEMP_MIN_DECIC		0
#define SMB1355_AUTO_TEMP_MAX_DECIC		450

#define SMB1355_PL_USBIN_MODE(mode)		((mode) == 1 || (mode) == 2)

static const struct regmap_config smb1355_regmap_config = {
	.reg_bits = 16,
	.val_bits = 8,
	.max_register = 0x16ff,
};

struct smb1355_chip {
	struct device *dev;
	struct regmap *map;
	struct power_supply *psy;
	struct power_supply_desc psy_desc;
	struct power_supply *main_psy;
	struct power_supply *batt_psy;
	char *psy_name;
	const char *model;
	struct mutex lock;
	struct delayed_work watchdog;
	struct delayed_work monitor;

	int fcc_max_ua;
	int fcc_ua;
	int icl_max_ua;
	int fv_max_uv;
	int auto_fcc_ua;
	unsigned int die_temp_degc;

	bool usb_input;
	bool monitor_enabled;
	bool auto_owned;
	bool enable_ctm;
	bool enabled;
	bool available;
	bool stopping;
};

static bool smb1355_is_secure(unsigned int reg)
{
	return (reg & 0xff) >= 0xa0 || reg == SMB1355_CLOCK_REQUEST_REG;
}

static int smb1355_secure_write(struct smb1355_chip *chip,
				unsigned int reg, unsigned int val)
{
	int ret;

	if (smb1355_is_secure(reg)) {
		ret = regmap_write(chip->map,
				   (reg & 0xff00) | SMB1355_SEC_ACCESS_OFFSET,
				   SMB1355_SEC_ACCESS_KEY);
		if (ret)
			return ret;
	}

	return regmap_write(chip->map, reg, val);
}

static int smb1355_update(struct smb1355_chip *chip, unsigned int reg,
			  unsigned int mask, unsigned int val)
{
	int ret;

	if (smb1355_is_secure(reg)) {
		ret = regmap_write(chip->map,
				   (reg & 0xff00) | SMB1355_SEC_ACCESS_OFFSET,
				   SMB1355_SEC_ACCESS_KEY);
		if (ret)
			return ret;
	}

	return regmap_update_bits(chip->map, reg, mask, val);
}

static void smb1355_disable_locked(struct smb1355_chip *chip)
{
	int ret;

	ret = smb1355_secure_write(chip, SMB1355_CHGR_CHARGING_ENABLE_CMD_REG, 0);
	if (ret)
		dev_warn(chip->dev, "failed to clear charge enable: %d\n", ret);
	chip->enabled = false;

	ret = smb1355_update(chip, SMB1355_WD_CFG_REG,
			     SMB1355_WDOG_TIMER_EN_BIT, 0);
	if (ret)
		dev_warn(chip->dev, "failed to stop watchdog: %d\n", ret);

	ret = smb1355_update(chip, SMB1355_BANDGAP_ENABLE_REG,
			     SMB1355_BANDGAP_ENABLE_CMD_BIT, 0);
	if (ret)
		dev_warn(chip->dev, "failed to disable bandgap: %d\n", ret);
}

static int smb1355_enable_locked(struct smb1355_chip *chip)
{
	unsigned int fcc;
	int ret;

	if (chip->stopping || !chip->available)
		return -ENODEV;

	ret = regmap_read(chip->map, SMB1355_FAST_CHARGE_CURRENT_CFG_REG, &fcc);
	if (ret)
		return ret;
	if (!(fcc & 0xff))
		return -EINVAL;

	ret = smb1355_update(chip, SMB1355_BANDGAP_ENABLE_REG,
			     SMB1355_BANDGAP_ENABLE_CMD_BIT,
			     SMB1355_BANDGAP_ENABLE_CMD_BIT);
	if (ret)
		goto fail;

	ret = regmap_write(chip->map, SMB1355_BARK_BITE_WDOG_PET_REG,
			   SMB1355_BARK_BITE_WDOG_PET_BIT);
	if (ret)
		goto fail;

	ret = smb1355_update(chip, SMB1355_WD_CFG_REG,
			     SMB1355_WDOG_TIMER_EN_BIT,
			     SMB1355_WDOG_TIMER_EN_BIT);
	if (ret)
		goto fail;

	ret = smb1355_secure_write(chip, SMB1355_CHGR_CHARGING_ENABLE_CMD_REG,
				   SMB1355_CHARGING_ENABLE_CMD_BIT);
	if (ret)
		goto fail;

	chip->enabled = true;
	schedule_delayed_work(&chip->watchdog,
			      msecs_to_jiffies(SMB1355_WATCHDOG_PET_MS));
	return 0;

fail:
	smb1355_disable_locked(chip);
	return ret;
}

static int smb1355_program_fcc_locked(struct smb1355_chip *chip, int ua)
{
	unsigned int code;
	int ret;

	if (ua < 0 || ua > chip->fcc_max_ua)
		return -ERANGE;

	code = ua / SMB1355_FCC_STEP_UA;
	if (code > 0xff)
		code = 0xff;

	if (!code && chip->enabled)
		smb1355_disable_locked(chip);

	ret = smb1355_secure_write(chip,
				   SMB1355_FAST_CHARGE_CURRENT_CFG_REG,
				   code & 0xff);
	if (!ret)
		chip->fcc_ua = code * SMB1355_FCC_STEP_UA;

	return ret;
}

static bool smb1355_auto_conditions_ok(struct smb1355_chip *chip)
{
	union power_supply_propval val;
	int ret;

	if (!chip->monitor_enabled || chip->stopping || !chip->available)
		return false;

	if (!chip->main_psy)
		chip->main_psy = power_supply_get_by_name("pmi8998_charger");
	if (!chip->batt_psy)
		chip->batt_psy = power_supply_get_by_name("qcom-battery");
	if (!chip->main_psy || !chip->batt_psy)
		return false;

	ret = power_supply_get_property(chip->main_psy,
					POWER_SUPPLY_PROP_STATUS, &val);
	if (ret || val.intval != POWER_SUPPLY_STATUS_CHARGING)
		return false;

	ret = power_supply_get_property(chip->batt_psy,
					POWER_SUPPLY_PROP_VOLTAGE_NOW, &val);
	if (ret || val.intval <= 0 ||
	    val.intval > chip->fv_max_uv - SMB1355_AUTO_CV_MARGIN_UV)
		return false;

	ret = power_supply_get_property(chip->batt_psy,
					POWER_SUPPLY_PROP_TEMP, &val);
	if (ret || val.intval < SMB1355_AUTO_TEMP_MIN_DECIC ||
	    val.intval > SMB1355_AUTO_TEMP_MAX_DECIC)
		return false;

	return true;
}

static void smb1355_monitor_work(struct work_struct *work)
{
	struct smb1355_chip *chip = container_of(work, struct smb1355_chip,
						 monitor.work);
	bool enable;
	int ret;

	mutex_lock(&chip->lock);
	if (!chip->monitor_enabled || chip->stopping)
		goto out_unlock;

	enable = smb1355_auto_conditions_ok(chip);
	if (enable && !chip->enabled) {
		ret = smb1355_program_fcc_locked(chip, chip->auto_fcc_ua);
		if (!ret)
			ret = smb1355_enable_locked(chip);
		if (ret) {
			dev_warn_ratelimited(chip->dev,
					     "auto parallel enable failed: %d\n",
					     ret);
			smb1355_disable_locked(chip);
		} else {
			chip->auto_owned = true;
		}
	} else if (!enable && chip->enabled && chip->auto_owned) {
		smb1355_disable_locked(chip);
		chip->auto_owned = false;
	}

	schedule_delayed_work(&chip->monitor,
			      msecs_to_jiffies(SMB1355_MONITOR_INTERVAL_MS));
out_unlock:
	mutex_unlock(&chip->lock);
	if (chip->psy)
		power_supply_changed(chip->psy);
}

static void smb1355_watchdog_work(struct work_struct *work)
{
	struct smb1355_chip *chip = container_of(to_delayed_work(work),
						 struct smb1355_chip,
						 watchdog);
	unsigned int status;
	int ret;

	mutex_lock(&chip->lock);
	if (!chip->enabled || chip->stopping)
		goto out_unlock;

	ret = regmap_read(chip->map, SMB1355_MISC_STATUS_REG, &status);
	if (ret || (status & 3) != 3) {
		dev_warn_ratelimited(chip->dev,
				     "input/watchdog status %#x (ret %d), disabling\n",
				     status, ret);
		smb1355_disable_locked(chip);
		goto out_unlock;
	}

	ret = regmap_write(chip->map, SMB1355_BARK_BITE_WDOG_PET_REG,
			   SMB1355_BARK_BITE_WDOG_PET_BIT);
	if (ret) {
		dev_warn_ratelimited(chip->dev,
				     "failed to pet watchdog: %d, disabling\n", ret);
		smb1355_disable_locked(chip);
		goto out_unlock;
	}

	schedule_delayed_work(&chip->watchdog,
			      msecs_to_jiffies(SMB1355_WATCHDOG_PET_MS));

out_unlock:
	mutex_unlock(&chip->lock);
	if (chip->psy)
		power_supply_changed(chip->psy);
}

static int smb1355_hw_init(struct smb1355_chip *chip)
{
	const struct {
		unsigned int reg, mask, val;
	} sequence[] = {
		{ SMB1355_CLOCK_REQUEST_REG,
		  SMB1355_CLOCK_REQUEST_CMD_BIT, SMB1355_CLOCK_REQUEST_CMD_BIT },
		{ SMB1355_WD_CFG_REG,
		  SMB1355_WDOG_TIMER_EN_BIT | SMB1355_WDOG_TIMER_EN_ON_PLUGIN_BIT |
		  SMB1355_BITE_WDOG_INT_EN_BIT | SMB1355_BARK_WDOG_INT_EN_BIT,
		  SMB1355_BITE_WDOG_INT_EN_BIT | SMB1355_BARK_WDOG_INT_EN_BIT },
		{ SMB1355_SNARL_BARK_BITE_WD_CFG_REG,
		  SMB1355_BITE_WDOG_DISABLE_CHARGING_BIT |
		  SMB1355_BITE_WDOG_TIMEOUT_MASK,
		  SMB1355_BITE_WDOG_DISABLE_CHARGING_BIT |
		  SMB1355_BITE_WDOG_TIMEOUT_8S },
		{ SMB1355_CHGR_CFG2_REG,
		  SMB1355_CHG_EN_SRC_BIT | SMB1355_CHG_EN_POLARITY_BIT, 0 },
		{ SMB1355_FAST_CHARGE_CURRENT_CFG_REG, 0xff, 0 },
		{ SMB1355_BATIF_ENG_SMISC_CFG_REG, 0x3f, 0 },
		{ SMB1355_CFG_REG, 1, 1 },
		{ SMB1355_CHGR_PRE_TO_FAST_THRESHOLD_CFG_REG, 7, 0 },
		{ SMB1355_BATIF_ENG_SMISC_DIETEMP_REG, 0x3f,
		  chip->die_temp_degc - 34 },
		{ SMB1355_MISC_THERMREG_SRC_CFG_REG, 7,
		  1 | (chip->enable_ctm ? 2 : 0) },
		{ SMB1355_BATIF_ENG_SCMISC_SPARE1_REG, 6,
		  2 | (chip->enable_ctm ? 4 : 0) },
		{ SMB1355_BATIF_CFG_SMISC_BATID_REG, 4, 0 },
		{ SMB1355_MISC_CHGR_TRIM_OPTIONS_REG, 4,
		  chip->enable_ctm ? 4 : 0 },
		{ SMB1355_ANA1_ENG_SREFGEN_CFG2_REG, 1, 1 },
		{ SMB1355_MISC_CUST_SDCDC_ILIMIT_CFG_REG, 8, 8 },
	};
	size_t i;
	int ret;

	/* Make sure the parallel path is off before touching configuration. */
	smb1355_disable_locked(chip);

	ret = smb1355_update(chip, SMB1355_CLOCK_REQUEST_REG,
			     SMB1355_CLOCK_REQUEST_CMD_BIT,
			     SMB1355_CLOCK_REQUEST_CMD_BIT);
	if (ret)
		return ret;

	/* 硬件电池过压上限：与电量计恒压值一致，防止并联芯片绕过主充 CV 过充 */
	if (chip->fv_max_uv >= SMB1355_BATTOV_MIN_UV &&
	    chip->fv_max_uv <= SMB1355_BATTOV_MAX_UV) {
		unsigned int ov = (chip->fv_max_uv - SMB1355_BATTOV_MIN_UV) /
				  SMB1355_BATTOV_STEP_UV;

		ret = smb1355_update(chip, SMB1355_CHGR_BATTOV_CFG_REG,
				     0xff, min(ov, 0xffU));
		if (ret)
			return ret;
	}

	for (i = 1; i < ARRAY_SIZE(sequence); i++) {
		ret = smb1355_update(chip, sequence[i].reg,
				     sequence[i].mask, sequence[i].val);
		if (ret)
			return ret;
	}

	if (chip->enable_ctm) {
		ret = regmap_write(chip->map,
				   SMB1355_BATIF_ENG_SCMISC_SEC_ACCESS_REG,
				   SMB1355_SEC_ACCESS_KEY);
		if (ret)
			return ret;
		ret = regmap_write(chip->map,
				   SMB1355_BATIF_ENG_SCMISC_CFG_REG, 0);
		if (ret)
			return ret;
	}

	if (chip->usb_input) {
		static const struct {
			unsigned int reg, mask, val;
		} usb[] = {
			{ SMB1355_MISC_CUST_SDCDC_CLK_CFG_REG, 15, 3 },
			{ SMB1355_MISC_ENG_SDCDC_RESERVE3_REG, 31, 16 },
			{ SMB1355_MISC_ENG_SDCDC_INPUT_CURRENT_CFG1_REG, 0xfc, 0x30 },
			{ SMB1355_MISC_ENG_SDCDC_INPUT_CURRENT_CFG2_REG, 0x8f, 0x8c },
			{ SMB1355_ANA2_TR_SBQ_ICL_1X_REF_OFFSET_REG, 31, 0 },
			{ SMB1355_USB_TR_SCPATH_ICL_1X_GAIN_REG, 63, 0x22 },
			{ SMB1355_USBIN_CURRENT_LIMIT_CFG_REG, 0xff, 0 },
		};

		for (i = 0; i < ARRAY_SIZE(usb); i++) {
			ret = smb1355_update(chip, usb[i].reg,
					     usb[i].mask, usb[i].val);
			if (ret)
				return ret;
		}
	}

	return 0;
}

static enum power_supply_property smb1355_props[] = {
	POWER_SUPPLY_PROP_MODEL_NAME,
	POWER_SUPPLY_PROP_ONLINE,
	POWER_SUPPLY_PROP_STATUS,
	POWER_SUPPLY_PROP_CHARGE_BEHAVIOUR,
	POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT,
	POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT_MAX,
	POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE,
	POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT,
};

static int smb1355_get_property(struct power_supply *psy,
				enum power_supply_property prop,
				union power_supply_propval *val)
{
	struct smb1355_chip *chip = power_supply_get_drvdata(psy);
	unsigned int raw;
	int ret = 0;

	mutex_lock(&chip->lock);

	switch (prop) {
	case POWER_SUPPLY_PROP_MODEL_NAME:
		val->strval = chip->model;
		break;
	case POWER_SUPPLY_PROP_ONLINE:
		ret = regmap_read(chip->map, SMB1355_MISC_STATUS_REG, &raw);
		if (!ret)
			val->intval = (raw & 3) == 3;
		break;
	case POWER_SUPPLY_PROP_STATUS:
		ret = regmap_read(chip->map, SMB1355_MISC_STATUS_REG, &raw);
		if (ret)
			break;
		if ((raw & 3) != 3) {
			val->intval = POWER_SUPPLY_STATUS_NOT_CHARGING;
			break;
		}
		ret = regmap_read(chip->map, SMB1355_BATTERY_STATUS_3_REG, &raw);
		if (ret)
			break;
		val->intval = (raw & SMB1355_BATTERY_STATUS_3_CHARGING_BIT) ?
			      POWER_SUPPLY_STATUS_CHARGING :
			      POWER_SUPPLY_STATUS_NOT_CHARGING;
		break;
	case POWER_SUPPLY_PROP_CHARGE_BEHAVIOUR:
		ret = regmap_read(chip->map,
				  SMB1355_CHGR_CHARGING_ENABLE_CMD_REG, &raw);
		if (!ret)
			val->intval = (raw & SMB1355_CHARGING_ENABLE_CMD_BIT) ?
				      POWER_SUPPLY_CHARGE_BEHAVIOUR_AUTO :
				      POWER_SUPPLY_CHARGE_BEHAVIOUR_INHIBIT_CHARGE;
		break;
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT:
		ret = regmap_read(chip->map,
				  SMB1355_FAST_CHARGE_CURRENT_CFG_REG, &raw);
		if (!ret)
			val->intval = (raw & 0xff) * SMB1355_FCC_STEP_UA;
		break;
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT_MAX:
		val->intval = chip->fcc_max_ua;
		break;
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE:
		val->intval = chip->fv_max_uv;
		break;
	case POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT:
		if (!chip->usb_input) {
			val->intval = 0;
			break;
		}
		ret = regmap_read(chip->map,
				  SMB1355_USBIN_CURRENT_LIMIT_CFG_REG, &raw);
		if (!ret)
			val->intval = SMB1355_ICL_MIN_UA +
				      (raw & 0xff) * SMB1355_ICL_STEP_UA;
		break;
	default:
		ret = -EINVAL;
		break;
	}

	mutex_unlock(&chip->lock);
	return ret;
}

static int smb1355_set_property(struct power_supply *psy,
				enum power_supply_property prop,
				const union power_supply_propval *val)
{
	struct smb1355_chip *chip = power_supply_get_drvdata(psy);
	bool kick_monitor = false;
	int ret = 0;
	unsigned int code;

	mutex_lock(&chip->lock);

	if (chip->stopping) {
		ret = -ENODEV;
		goto out_unlock;
	}

	switch (prop) {
	case POWER_SUPPLY_PROP_CHARGE_BEHAVIOUR:
		if (val->intval == POWER_SUPPLY_CHARGE_BEHAVIOUR_AUTO) {
			chip->monitor_enabled = true;
			chip->auto_owned = chip->enabled;
			kick_monitor = true;
		} else if (val->intval ==
			   POWER_SUPPLY_CHARGE_BEHAVIOUR_INHIBIT_CHARGE) {
			chip->monitor_enabled = false;
			chip->auto_owned = false;
			smb1355_disable_locked(chip);
		} else {
			ret = -EINVAL;
		}
		break;
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT:
		if (!chip->available) {
			ret = -ENODEV;
			break;
		}
		if (val->intval < 0 || val->intval > chip->fcc_max_ua) {
			ret = -ERANGE;
			break;
		}
		if (!val->intval) {
			chip->monitor_enabled = false;
			chip->auto_owned = false;
		}
		ret = smb1355_program_fcc_locked(chip, val->intval);
		break;
	case POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT:
		if (!chip->usb_input) {
			ret = -EOPNOTSUPP;
			break;
		}
		if (!chip->available) {
			ret = -ENODEV;
			break;
		}
		if (val->intval < 0 || val->intval > chip->icl_max_ua) {
			ret = -ERANGE;
			break;
		}
		if (val->intval < SMB1355_ICL_MIN_UA) {
			if (chip->enabled)
				smb1355_disable_locked(chip);
			ret = smb1355_update(chip,
					     SMB1355_USBIN_CURRENT_LIMIT_CFG_REG,
					     0xff, 0);
			break;
		}
		code = (val->intval - SMB1355_ICL_MIN_UA) /
		       SMB1355_ICL_STEP_UA;
		ret = smb1355_update(chip, SMB1355_USBIN_CURRENT_LIMIT_CFG_REG,
				     0xff, code);
		break;
	default:
		ret = -EINVAL;
		break;
	}

out_unlock:
	mutex_unlock(&chip->lock);
	if (!ret) {
		if (kick_monitor)
			mod_delayed_work(system_wq, &chip->monitor, 0);
		power_supply_changed(psy);
	}
	return ret;
}

static int smb1355_property_is_writeable(struct power_supply *psy,
					 enum power_supply_property prop)
{
	struct smb1355_chip *chip = power_supply_get_drvdata(psy);

	switch (prop) {
	case POWER_SUPPLY_PROP_CHARGE_BEHAVIOUR:
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT:
		return 1;
	case POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT:
		return chip->usb_input;
	default:
		return 0;
	}
}

static const struct power_supply_desc smb1355_psy_desc_template = {
	.type			= POWER_SUPPLY_TYPE_USB,
	.properties		= smb1355_props,
	.num_properties		= ARRAY_SIZE(smb1355_props),
	.get_property		= smb1355_get_property,
	.set_property		= smb1355_set_property,
	.property_is_writeable	= smb1355_property_is_writeable,
	.charge_behaviours	= BIT(POWER_SUPPLY_CHARGE_BEHAVIOUR_AUTO) |
				  BIT(POWER_SUPPLY_CHARGE_BEHAVIOUR_INHIBIT_CHARGE),
};

static void smb1355_shutdown_action(void *data)
{
	struct smb1355_chip *chip = data;

	mutex_lock(&chip->lock);
	chip->stopping = true;
	chip->monitor_enabled = false;
	chip->auto_owned = false;
	if (chip->enabled)
		smb1355_disable_locked(chip);
	mutex_unlock(&chip->lock);
	cancel_delayed_work_sync(&chip->watchdog);
	cancel_delayed_work_sync(&chip->monitor);
	if (chip->main_psy) {
		power_supply_put(chip->main_psy);
		chip->main_psy = NULL;
	}
	if (chip->batt_psy) {
		power_supply_put(chip->batt_psy);
		chip->batt_psy = NULL;
	}
}

static int smb1355_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct smb1355_chip *chip;
	struct power_supply_config psy_cfg = {};
	struct power_supply_battery_info *info = NULL;
	unsigned int mfg_id, val = 0;
	u32 u32val;
	int ret;

	chip = devm_kzalloc(dev, sizeof(*chip), GFP_KERNEL);
	if (!chip)
		return -ENOMEM;

	chip->dev = dev;
	chip->model = "SMB1355";
	chip->die_temp_degc = 90;
	chip->usb_input = false;
	mutex_init(&chip->lock);
	INIT_DELAYED_WORK(&chip->watchdog, smb1355_watchdog_work);
	INIT_DELAYED_WORK(&chip->monitor, smb1355_monitor_work);

	chip->map = devm_regmap_init_i2c(client, &smb1355_regmap_config);
	if (IS_ERR(chip->map))
		return dev_err_probe(dev, PTR_ERR(chip->map),
				     "failed to allocate regmap\n");

	ret = regmap_read(chip->map, SMB1355_REVID_MFG_ID_SPARE_REG, &mfg_id);
	if (ret)
		return dev_err_probe(dev, ret, "failed to read chip ID\n");

	mfg_id &= 0xff;
	switch (mfg_id) {
	case 0xff:
		chip->model = "SMB1355";
		chip->fcc_max_ua = SMB1355_FCC_MAX_UA;
		break;
	case 0x01:
		chip->model = "SMB1354";
		chip->fcc_max_ua = SMB1354_FCC_MAX_UA;
		break;
	default:
		return dev_err_probe(dev, -ENODEV,
				     "unexpected chip ID %#x\n", mfg_id);
	}

	if (!of_property_read_u32(dev->of_node, "qcom,parallel-mode", &u32val)) {
		if (u32val < 1 || u32val > 3)
			return dev_err_probe(dev, -EINVAL,
					     "invalid qcom,parallel-mode %u\n",
					     u32val);
		chip->usb_input = SMB1355_PL_USBIN_MODE(u32val);
	}

	chip->enable_ctm = of_property_read_bool(dev->of_node,
						 "qcom,enable-ctm");

	if (!of_property_read_u32(dev->of_node,
				  "qcom,die-temp-threshold-degc", &u32val)) {
		if (u32val < 34 || u32val > 97)
			return dev_err_probe(dev, -ERANGE,
					     "invalid die temp threshold %u\n",
					     u32val);
		chip->die_temp_degc = u32val;
	}

	if (!of_property_read_u32(dev->of_node, "qcom,fcc-max-ua", &u32val)) {
		unsigned int fcc_limit = chip->fcc_max_ua;

		if (u32val > fcc_limit)
			u32val = fcc_limit;
		/* round down to the 25 mA register step */
		chip->fcc_max_ua = (u32val / SMB1355_FCC_STEP_UA) *
				   SMB1355_FCC_STEP_UA;
	} else {
		/* no board current limit: keep the parallel path unusable */
		chip->fcc_max_ua = 0;
	}

	chip->icl_max_ua = SMB1355_ICL_MAX_UA;
	if (!of_property_read_u32(dev->of_node, "qcom,usb-icl-ua", &u32val)) {
		u32 raw_max = SMB1355_ICL_MIN_UA +
			      255 * SMB1355_ICL_STEP_UA;

		if (u32val > (unsigned int)chip->icl_max_ua)
			u32val = chip->icl_max_ua;
		if (u32val > raw_max)
			u32val = raw_max;
		if (u32val < SMB1355_ICL_MIN_UA)
			u32val = 0;
		chip->icl_max_ua = u32val;
	}

	chip->auto_fcc_ua = chip->fcc_max_ua;

	chip->psy_desc = smb1355_psy_desc_template;
	chip->psy_name = devm_kasprintf(dev, GFP_KERNEL, "smb1355-%x",
					client->addr);
	if (!chip->psy_name)
		return -ENOMEM;
	chip->psy_desc.name = chip->psy_name;

	psy_cfg.fwnode = dev_fwnode(dev);
	psy_cfg.drv_data = chip;
	chip->psy = devm_power_supply_register(dev, &chip->psy_desc, &psy_cfg);
	if (IS_ERR(chip->psy))
		return dev_err_probe(dev, PTR_ERR(chip->psy),
				     "failed to register power supply\n");

	ret = power_supply_get_battery_info(chip->psy, &info);
	if (!ret) {
		if (info->constant_charge_voltage_max_uv >= SMB1355_BATTOV_MIN_UV &&
		    info->constant_charge_voltage_max_uv <= SMB1355_BATTOV_MAX_UV)
			chip->fv_max_uv = info->constant_charge_voltage_max_uv;
		power_supply_put_battery_info(chip->psy, info);
	} else {
		dev_warn(dev, "no battery info (%d), charging stays unavailable\n",
			 ret);
	}

	if (chip->fcc_max_ua > 0 && chip->fv_max_uv > 0) {
		chip->available = true;
	} else {
		dev_warn(dev,
			 "missing qcom,fcc-max-ua or battery constant-charge-voltage-max; charging disabled\n");
	}

	ret = smb1355_hw_init(chip);
	if (ret)
		return dev_err_probe(dev, ret, "hardware init failed\n");

	ret = devm_add_action_or_reset(dev, smb1355_shutdown_action, chip);
	if (ret)
		return ret;

	if (of_property_read_bool(dev->of_node, "qcom,auto-parallel-charge") &&
	    chip->available) {
		chip->monitor_enabled = true;
		schedule_delayed_work(&chip->monitor, 0);
	}

	ret = regmap_read(chip->map, SMB1355_MISC_STATUS_REG, &val);
	dev_info(dev, "%s at 0x%02x probed, input/status=%#x, parallel=%s, ctm=%s, fv=%d uV, fcc_max=%u uA%s%s\n",
		 chip->model, client->addr, ret ? 0 : val,
		 chip->usb_input ? "USBIN" : "USBMID",
		 chip->enable_ctm ? "on" : "off", chip->fv_max_uv,
		 chip->fcc_max_ua,
		 chip->monitor_enabled ? ", auto parallel supervisor" : "",
		 chip->available ? "" : " (manual charging disabled)");

	return 0;
}

static const struct of_device_id smb1355_of_match[] = {
	{ .compatible = "qcom,smb1355" },
	{ }
};
MODULE_DEVICE_TABLE(of, smb1355_of_match);

static const struct i2c_device_id smb1355_i2c_id[] = {
	{ "smb1355", 0 },
	{ }
};
MODULE_DEVICE_TABLE(i2c, smb1355_i2c_id);

static struct i2c_driver smb1355_driver = {
	.driver = {
		.name = "qcom-smb1355",
		.of_match_table = smb1355_of_match,
	},
	.probe = smb1355_probe,
	.id_table = smb1355_i2c_id,
};
module_i2c_driver(smb1355_driver);

MODULE_DESCRIPTION("Qualcomm SMB1355/SMB1354 parallel charger");
MODULE_LICENSE("GPL");
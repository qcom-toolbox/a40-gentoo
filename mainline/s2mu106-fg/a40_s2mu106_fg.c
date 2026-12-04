// SPDX-License-Identifier: GPL-2.0
/*
 * Read-only battery fuel gauge driver for the Samsung S2MU106 (Galaxy A40).
 *
 * The S2MU106 fuel gauge (I2C 0x3b on the A40's i2c_0) uses the same
 * registers and scaling as the S2MU005 one in mainline
 * (drivers/power/supply/s2mu005-battery.c, by Yassine Oudjana and Kaustabh
 * Chakraborty), checked against live register dumps:
 *   RVBAT 0x8488 -> 4.14 V, RSOC 0x382c -> 87.8 %, RCURCC signed current.
 *
 * Differences from the S2MU005 driver:
 *  - never writes to the chip: the averaged readings need a MONOUTSEL write
 *    whose S2MU106 values are not verified, so only the instant values are
 *    reported;
 *  - the interrupt is optional (UPower polls anyway);
 *  - binds by I2C id too, so it can be instantiated from userspace:
 *      echo s2mu106-fuel-gauge 0x3b > /sys/bus/i2c/devices/i2c-2/new_device
 *    (no device-tree change needed on a kernel built without it).
 *
 * It also registers a "usb" power supply (type USB) so UPower/Plasma see the
 * charger as plugged in. Its online state comes from userspace: a40-charger
 * (mainline/charger/), which reads the S2MU106 charger's input status, writes
 * it to /sys/module/a40_s2mu106_fg/parameters/online.
 *
 * The battery temperature comes from userspace the same way: a40-charger reads
 * the battery thermistor (ADC channel 1) and writes it in tenths of a degree C
 * to parameters/temp; the battery then reports TEMP and HEALTH (overheat at
 * 50 C, cold below 0 C, Samsung's temp_high/low_threshold_normal).
 */

#include <linux/i2c.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/power_supply.h>
#include <linux/regmap.h>
#include <linux/units.h>

#define FG_REG_RVBAT	0x04	/* battery voltage, mV * 2^13 / 1000 */
#define FG_REG_RCURCC	0x06	/* battery current, signed, mA * 2^12 / 1000 */
#define FG_REG_RSOC	0x08	/* state of charge, % * 2^14 / 100 */

struct a40_fg {
	struct device *dev;
	struct regmap *regmap;
	struct power_supply *psy;
	struct power_supply *usb;
};

/* charger input present, set by a40-charger; -1 = unknown (no charger service) */
static int a40_online = -1;
static struct a40_fg *a40_fg_dev;
/* battery temperature in 0.1 C, set by a40-charger; INT_MIN = unknown */
static int a40_temp = INT_MIN;

static int a40_online_set(const char *val, const struct kernel_param *kp)
{
	int ret = param_set_int(val, kp);

	if (!ret && a40_fg_dev) {
		power_supply_changed(a40_fg_dev->usb);
		power_supply_changed(a40_fg_dev->psy);
	}
	return ret;
}

static const struct kernel_param_ops a40_online_ops = {
	.set = a40_online_set,
	.get = param_get_int,
};
module_param_cb(online, &a40_online_ops, &a40_online, 0644);
MODULE_PARM_DESC(online, "charger input present (written by a40-charger)");

static int a40_temp_set(const char *val, const struct kernel_param *kp)
{
	int old = a40_temp, ret = param_set_int(val, kp);

	/* notify only on a health change (or the first reading), not every 10 s */
	if (!ret && a40_fg_dev && (old == INT_MIN || (old >= 500) != (a40_temp >= 500) ||
				   (old < 0) != (a40_temp < 0)))
		power_supply_changed(a40_fg_dev->psy);
	return ret;
}

static const struct kernel_param_ops a40_temp_ops = {
	.set = a40_temp_set,
	.get = param_get_int,
};
module_param_cb(temp, &a40_temp_ops, &a40_temp, 0644);
MODULE_PARM_DESC(temp, "battery temperature in 0.1 C (written by a40-charger)");

static const struct regmap_config a40_fg_regmap_config = {
	.reg_bits = 8,
	.val_bits = 16,
	.val_format_endian = REGMAP_ENDIAN_LITTLE,
	.max_register = 0x7f,
	.cache_type = REGCACHE_NONE,
};

static int a40_fg_read(struct a40_fg *fg, unsigned int reg, u32 *val)
{
	int ret = regmap_read(fg->regmap, reg, val);

	if (ret < 0)
		dev_err(fg->dev, "failed to read register 0x%02x (%d)\n", reg, ret);
	return ret;
}

static int a40_fg_voltage_now(struct a40_fg *fg, int *uv)
{
	u32 val;
	int ret = a40_fg_read(fg, FG_REG_RVBAT, &val);

	if (!ret)
		*uv = ((u64)val * MICRO) >> 13;
	return ret;
}

static int a40_fg_current_now(struct a40_fg *fg, int *ua)
{
	u32 val;
	int ret = a40_fg_read(fg, FG_REG_RCURCC, &val);

	/* positive while charging, negative while discharging */
	if (!ret)
		*ua = -(((s64)(s16)val * MICRO) >> 12);
	return ret;
}

static int a40_fg_capacity(struct a40_fg *fg, int *pct)
{
	u32 val;
	int ret = a40_fg_read(fg, FG_REG_RSOC, &val);

	if (!ret)
		*pct = clamp_t(int, ((u64)val * CENTI) >> 14, 0, 100);
	return ret;
}

static int a40_fg_status(struct a40_fg *fg, int *status)
{
	int ua, pct, ret;

	ret = a40_fg_current_now(fg, &ua);
	if (ret)
		return ret;
	ret = a40_fg_capacity(fg, &pct);
	if (ret)
		return ret;

	/* +-20 mA dead band: the gauge reads a few mA of noise at rest */
	if (a40_online == 0)
		*status = POWER_SUPPLY_STATUS_DISCHARGING;
	else if (ua > 20000)
		*status = pct >= 99 ? POWER_SUPPLY_STATUS_FULL : POWER_SUPPLY_STATUS_CHARGING;
	else if (ua < -20000 && a40_online < 0)
		*status = POWER_SUPPLY_STATUS_DISCHARGING;
	else
		*status = pct >= 99 ? POWER_SUPPLY_STATUS_FULL : POWER_SUPPLY_STATUS_NOT_CHARGING;
	return 0;
}

static const enum power_supply_property a40_fg_props[] = {
	POWER_SUPPLY_PROP_STATUS,
	POWER_SUPPLY_PROP_PRESENT,
	POWER_SUPPLY_PROP_TECHNOLOGY,
	POWER_SUPPLY_PROP_VOLTAGE_NOW,
	POWER_SUPPLY_PROP_CURRENT_NOW,
	POWER_SUPPLY_PROP_CAPACITY,
	POWER_SUPPLY_PROP_TEMP,
	POWER_SUPPLY_PROP_HEALTH,
};

static int a40_fg_get_property(struct power_supply *psy,
			       enum power_supply_property psp,
			       union power_supply_propval *val)
{
	struct a40_fg *fg = power_supply_get_drvdata(psy);

	switch (psp) {
	case POWER_SUPPLY_PROP_STATUS:
		return a40_fg_status(fg, &val->intval);
	case POWER_SUPPLY_PROP_PRESENT:
		val->intval = 1;
		return 0;
	case POWER_SUPPLY_PROP_TECHNOLOGY:
		val->intval = POWER_SUPPLY_TECHNOLOGY_LION;
		return 0;
	case POWER_SUPPLY_PROP_VOLTAGE_NOW:
		return a40_fg_voltage_now(fg, &val->intval);
	case POWER_SUPPLY_PROP_CURRENT_NOW:
		return a40_fg_current_now(fg, &val->intval);
	case POWER_SUPPLY_PROP_CAPACITY:
		return a40_fg_capacity(fg, &val->intval);
	case POWER_SUPPLY_PROP_TEMP:
		if (a40_temp == INT_MIN)
			return -ENODATA;
		val->intval = a40_temp;
		return 0;
	case POWER_SUPPLY_PROP_HEALTH:
		if (a40_temp == INT_MIN)
			val->intval = POWER_SUPPLY_HEALTH_UNKNOWN;
		else if (a40_temp >= 500)
			val->intval = POWER_SUPPLY_HEALTH_OVERHEAT;
		else if (a40_temp < 0)
			val->intval = POWER_SUPPLY_HEALTH_COLD;
		else
			val->intval = POWER_SUPPLY_HEALTH_GOOD;
		return 0;
	default:
		return -EINVAL;
	}
}

static const struct power_supply_desc a40_fg_desc = {
	.name = "battery",
	.type = POWER_SUPPLY_TYPE_BATTERY,
	.properties = a40_fg_props,
	.num_properties = ARRAY_SIZE(a40_fg_props),
	.get_property = a40_fg_get_property,
};

static const enum power_supply_property a40_usb_props[] = {
	POWER_SUPPLY_PROP_ONLINE,
};

static int a40_usb_get_property(struct power_supply *psy,
				enum power_supply_property psp,
				union power_supply_propval *val)
{
	if (psp != POWER_SUPPLY_PROP_ONLINE)
		return -EINVAL;
	val->intval = a40_online > 0;
	return 0;
}

static const struct power_supply_desc a40_usb_desc = {
	.name = "usb",
	.type = POWER_SUPPLY_TYPE_USB,
	.properties = a40_usb_props,
	.num_properties = ARRAY_SIZE(a40_usb_props),
	.get_property = a40_usb_get_property,
};

static char *a40_usb_supplied_to[] = { "battery" };

static irqreturn_t a40_fg_irq(int irq, void *data)
{
	struct a40_fg *fg = data;

	power_supply_changed(fg->psy);
	return IRQ_HANDLED;
}

static int a40_fg_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct power_supply_config cfg = {};
	struct a40_fg *fg;
	u32 val;
	int ret;

	fg = devm_kzalloc(dev, sizeof(*fg), GFP_KERNEL);
	if (!fg)
		return -ENOMEM;
	fg->dev = dev;

	fg->regmap = devm_regmap_init_i2c(client, &a40_fg_regmap_config);
	if (IS_ERR(fg->regmap))
		return dev_err_probe(dev, PTR_ERR(fg->regmap), "regmap init failed\n");

	/* make sure something answers at this address before registering */
	ret = a40_fg_read(fg, FG_REG_RVBAT, &val);
	if (ret)
		return dev_err_probe(dev, ret, "fuel gauge not responding\n");

	cfg.drv_data = fg;
	cfg.fwnode = dev_fwnode(dev);
	fg->psy = devm_power_supply_register(dev, &a40_fg_desc, &cfg);
	if (IS_ERR(fg->psy))
		return dev_err_probe(dev, PTR_ERR(fg->psy), "power supply register failed\n");

	{
		struct power_supply_config ucfg = {
			.drv_data = fg,
			.supplied_to = a40_usb_supplied_to,
			.num_supplicants = ARRAY_SIZE(a40_usb_supplied_to),
		};

		fg->usb = devm_power_supply_register(dev, &a40_usb_desc, &ucfg);
		if (IS_ERR(fg->usb))
			return dev_err_probe(dev, PTR_ERR(fg->usb), "usb power supply register failed\n");
	}
	a40_fg_dev = fg;

	if (client->irq > 0) {
		ret = devm_request_threaded_irq(dev, client->irq, NULL, a40_fg_irq,
						IRQF_ONESHOT, "s2mu106-fg", fg);
		if (ret)
			dev_warn(dev, "no IRQ (%d), polling only\n", ret);
	}

	dev_info(dev, "S2MU106 fuel gauge: %u mV\n", (u32)(((u64)val * 1000) >> 13));
	return 0;
}

static void a40_fg_remove(struct i2c_client *client)
{
	a40_fg_dev = NULL;
}

static const struct i2c_device_id a40_fg_id[] = {
	{ "s2mu106-fuel-gauge" },
	{ }
};
MODULE_DEVICE_TABLE(i2c, a40_fg_id);

static const struct of_device_id a40_fg_of_match[] = {
	{ .compatible = "samsung,s2mu106-fuel-gauge" },
	{ }
};
MODULE_DEVICE_TABLE(of, a40_fg_of_match);

static struct i2c_driver a40_fg_driver = {
	.probe = a40_fg_probe,
	.remove = a40_fg_remove,
	.id_table = a40_fg_id,
	.driver = {
		.name = "a40-s2mu106-fg",
		.of_match_table = a40_fg_of_match,
	},
};
module_i2c_driver(a40_fg_driver);

MODULE_DESCRIPTION("Samsung S2MU106 fuel gauge (read-only) for the Galaxy A40");
MODULE_LICENSE("GPL");

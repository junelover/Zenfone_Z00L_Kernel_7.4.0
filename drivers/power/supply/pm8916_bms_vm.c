// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2023, Nikita Travkin <nikita@trvn.ru>
 */

#include <linux/errno.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/power_supply.h>
#include <linux/property.h>
#include <linux/regmap.h>
#include <linux/slab.h>
#include <linux/delay.h>
#include <linux/interrupt.h>
#include <linux/iio/consumer.h>
#include <linux/math64.h>
#include <linux/timekeeping.h>

#define PM8916_PERPH_TYPE 0x04
#define PM8916_BMS_VM_TYPE 0x020D

#define PM8916_SEC_ACCESS 0xD0
#define PM8916_SEC_MAGIC 0xA5

#define PM8916_BMS_VM_STATUS1 0x08

#define PM8916_BMS_VM_MODE_CTL 0x40
#define PM8916_BMS_VM_MODE_FORCE_S3 (BIT(0) | BIT(1))
#define PM8916_BMS_VM_MODE_NORMAL (BIT(1) | BIT(3))

#define PM8916_BMS_VM_EN_CTL 0x46
#define PM8916_BMS_ENABLED BIT(7)

#define PM8916_BMS_VM_FIFO_LENGTH_CTL 0x47
#define PM8916_BMS_VM_S1_SAMPLE_INTERVAL_CTL 0x55
#define PM8916_BMS_VM_S2_SAMPLE_INTERVAL_CTL 0x56
#define PM8916_BMS_VM_S3_S7_OCV_DATA0 0x6A
#define PM8916_BMS_VM_BMS_FIFO_REG_0_LSB 0xC0

/* Using only 1 fifo is broken in hardware */
#define PM8916_BMS_VM_FIFO_COUNT 2 /* 2 .. 8 */

#define PM8916_BMS_VM_S1_SAMPLE_INTERVAL 10
#define PM8916_BMS_VM_S2_SAMPLE_INTERVAL 10

struct pm8916_bms_vm_battery {
	struct device *dev;
	struct power_supply *battery;
	struct power_supply_battery_info *info;
	struct regmap *regmap;
	unsigned int reg;
	unsigned int last_ocv;
	time64_t last_ocv_time;
	unsigned int vbat_now;
	struct iio_channel *ref_625;	/* VADC references for the voltage calibration, optional */
	struct iio_channel *ref_1250;
	int cal_625_uv;			/* what the VADC makes of 625 mV and 1250 mV */
	int cal_1250_uv;
	u16 ocv_raw;
	int charge;			/* 0.001 % */
	int rbatt_mohm;
	time64_t last_update;		/* boot time: counts suspend */
	time64_t suspended_at;
	int slept_s;
	struct iio_channel *therm;	/* MPOS: battery NTC on the PMIC VADC, optional */
};

/*
 * MPOS: battery thermistor (100 kOhm pull-up to the 1.8 V VADC reference, ratiometric
 * reading on VADC_LR_MUX1_BAT_THERM). Voltage -> temperature table from the downstream
 * qpnp-adc-common adcmap_btm_threshold, as used by the stock Z00L kernel ("batt_therm",
 * scale function 1). Entries: { mV, deci-degC }, voltage falling as temperature rises.
 */
static const int pm8916_batt_therm_map[][2] = {
	{1561, -200}, {1541, -180}, {1521, -160}, {1499, -140}, {1476, -120}, {1452, -100},
	{1427, -80}, {1401, -60}, {1374, -40}, {1345, -20}, {1316, 0}, {1286, 20}, {1254, 40},
	{1222, 60}, {1189, 80}, {1156, 100}, {1122, 120}, {1088, 140}, {1054, 160}, {1020, 180},
	{985, 200}, {951, 220}, {917, 240}, {883, 260}, {850, 280}, {817, 300}, {785, 320},
	{753, 340}, {722, 360}, {692, 380}, {662, 400}, {634, 420}, {606, 440}, {580, 460},
	{554, 480}, {529, 500}, {505, 520}, {482, 540}, {459, 560}, {438, 580}, {418, 600},
	{398, 620}, {379, 640}, {361, 660}, {344, 680}, {328, 700}, {312, 720}, {297, 740},
	{283, 760}, {270, 780}, {257, 800}, {245, 820}, {234, 840}, {223, 860}, {212, 880},
	{203, 900},
};

static int pm8916_bms_vm_read_temp(struct pm8916_bms_vm_battery *bat, int *decidegc)
{
	const int n = ARRAY_SIZE(pm8916_batt_therm_map);
	int uv, mv, i, ret;

	if (!bat->therm)
		return -ENODATA;
	ret = iio_read_channel_processed(bat->therm, &uv);
	if (ret < 0)
		return ret;
	/*
	 * MPOS: the VADC reports ratiometric channels (this NTC, against the 1.8 V
	 * reference) in mV but absolute ones in uV; accept either.
	 */
	mv = uv > 2000 ? uv / 1000 : uv;
	/*
	 * MPOS: an open (no battery NTC, ~1.8 V) or shorted thermistor, or a channel without
	 * conversion, must not read as an extreme temperature: Android shuts the phone down
	 * when the battery reports 68 C or more.
	 */
	if (mv < 100 || mv > 1750) {
		dev_warn_ratelimited(bat->dev, "battery thermistor reads %d mV, ignoring\n", mv);
		return -ENODATA;
	}

	if (mv >= pm8916_batt_therm_map[0][0]) {
		*decidegc = pm8916_batt_therm_map[0][1];
		return 0;
	}
	for (i = 1; i < n; i++) {
		if (mv >= pm8916_batt_therm_map[i][0]) {
			int v0 = pm8916_batt_therm_map[i - 1][0], t0 = pm8916_batt_therm_map[i - 1][1];
			int v1 = pm8916_batt_therm_map[i][0], t1 = pm8916_batt_therm_map[i][1];

			*decidegc = t0 + (t1 - t0) * (v0 - mv) / (v0 - v1);
			return 0;
		}
	}
	*decidegc = pm8916_batt_therm_map[n - 1][1];
	return 0;
}

#define PM8916_VADC_OFFSET 0x6000
#define PM8916_VADC_NV_PER_BIT 97656
#define PM8916_VBAT_DIV 3
#define PM8916_FULL 100000	/* 100 % */
#define PM8916_MAX_DISCHARGE_MA 1500
#define PM8916_MAX_CHARGE_MA 2000
#define PM8916_SLEEP_MA 15
#define PM8916_EMPTY_MARGIN_UV 150000

static void pm8916_bms_vm_calibrate(struct pm8916_bms_vm_battery *bat)
{
	int lo, hi;

	if (!bat->ref_625 || !bat->ref_1250)
		return;
	if (iio_read_channel_raw(bat->ref_625, &lo) < 0 ||
	    iio_read_channel_raw(bat->ref_1250, &hi) < 0)
		return;
	lo = div_s64((s64)(lo - PM8916_VADC_OFFSET) * PM8916_VADC_NV_PER_BIT, 1000);
	hi = div_s64((s64)(hi - PM8916_VADC_OFFSET) * PM8916_VADC_NV_PER_BIT, 1000);
	/* Gain and offset are a few percent at most; anything else is a failed reading. */
	if (abs(lo - 625000) > 40000 || abs(hi - lo - 625000) > 40000)
		return;
	bat->cal_625_uv = lo;
	bat->cal_1250_uv = hi;
}

/* The OCV and FIFO registers hold the same kind of reading, so both need the calibration. */
static int pm8916_bms_vm_raw_to_uv(struct pm8916_bms_vm_battery *bat, u16 raw)
{
	s64 uv = div_s64((s64)raw * PM8916_VADC_NV_PER_BIT, 1000);

	uv = 625000 + div_s64((uv - bat->cal_625_uv) * 625000,
			      bat->cal_1250_uv - bat->cal_625_uv);
	return uv * PM8916_VBAT_DIV;
}

/* The table is sorted from full to empty. */
static int pm8916_bms_vm_ocv_to_charge(const struct power_supply_battery_ocv_table *t, int len,
				       int ocv)
{
	int i;

	if (ocv >= t[0].ocv)
		return t[0].capacity * 1000;
	for (i = 1; i < len; i++)
		if (ocv >= t[i].ocv)
			return t[i].capacity * 1000 +
			       div_s64((s64)(ocv - t[i].ocv) *
				       (t[i - 1].capacity - t[i].capacity) * 1000,
				       t[i - 1].ocv - t[i].ocv);
	return t[len - 1].capacity * 1000;
}

static int pm8916_bms_vm_charge_to_ocv(const struct power_supply_battery_ocv_table *t, int len,
				       int charge)
{
	int i;

	if (charge >= t[0].capacity * 1000)
		return t[0].ocv;
	for (i = 1; i < len; i++)
		if (charge >= t[i].capacity * 1000)
			return t[i].ocv +
			       div_s64((s64)(charge - t[i].capacity * 1000) *
				       (t[i - 1].ocv - t[i].ocv),
				       (t[i - 1].capacity - t[i].capacity) * 1000);
	return t[len - 1].ocv;
}

/*
 * There is no current sensor. The gap between the open-circuit voltage that belongs to the
 * estimated charge and the measured voltage gives the current through the battery's resistance;
 * the charge follows from it. An estimate that is too high sees too much current and comes down,
 * one that is too low goes up, so it settles by itself. Whether a charger is plugged in does not
 * matter: a weak port may supply less than the phone uses.
 */
static void pm8916_bms_vm_advance(struct pm8916_bms_vm_battery *bat, int vbat, int seconds)
{
	const struct power_supply_battery_ocv_table *t;
	int len, step, ma, slept;

	t = power_supply_find_ocv2cap_table(bat->info, 25, &len);
	if (!t || len < 2)
		return;

	/* Awake readings say nothing about the current while suspended, unless it charged. */
	slept = min(bat->slept_s, seconds);
	bat->slept_s = 0;
	if (vbat <= pm8916_bms_vm_charge_to_ocv(t, len, bat->charge)) {
		bat->charge -= div_s64((s64)slept * PM8916_SLEEP_MA * PM8916_FULL,
				       bat->info->charge_full_design_uah / 1000 * 3600);
		seconds -= slept;
	}

	for (; seconds > 0; seconds -= step) {
		step = min(seconds, 60);
		ma = (pm8916_bms_vm_charge_to_ocv(t, len, bat->charge) - vbat) / bat->rbatt_mohm;
		ma = clamp(ma, -PM8916_MAX_CHARGE_MA, PM8916_MAX_DISCHARGE_MA);
		bat->charge -= div_s64((s64)ma * step * PM8916_FULL,
				       bat->info->charge_full_design_uah / 1000 * 3600);
		bat->charge = clamp(bat->charge, 0, PM8916_FULL);
	}

	/*
	 * Nearly empty whatever the estimate says: let Android shut down in time. Well below the
	 * design minimum, which a half full battery can touch under a heavy load.
	 */
	if (vbat < bat->info->voltage_min_design_uv - PM8916_EMPTY_MARGIN_UV)
		bat->charge = max(min(bat->charge, 5000) - 1000, 0);
}

/*
 * Takes over the voltage the hardware measured at rest. It keeps the old value when it could not
 * measure, which is the rule for a short suspend, so only a changed one is news. After a short
 * rest the battery has not settled yet: count it by the time it had.
 */
static void pm8916_bms_vm_take_ocv(struct pm8916_bms_vm_battery *bat, u16 raw, int rested_s)
{
	const struct power_supply_battery_ocv_table *t;
	int len, charge;

	if (raw == bat->ocv_raw)
		return;
	bat->ocv_raw = raw;
	bat->last_ocv = pm8916_bms_vm_raw_to_uv(bat, raw);
	bat->last_ocv_time = ktime_get_seconds();

	t = power_supply_find_ocv2cap_table(bat->info, 25, &len);
	if (!t || len < 2)
		return;
	charge = pm8916_bms_vm_ocv_to_charge(t, len, bat->last_ocv);
	rested_s = clamp(rested_s, 0, 600);
	bat->charge += div_s64((s64)(charge - bat->charge) * rested_s, 600);
}

static int pm8916_bms_vm_battery_get_property(struct power_supply *psy,
					      enum power_supply_property psp,
					      union power_supply_propval *val)
{
	struct pm8916_bms_vm_battery *bat = power_supply_get_drvdata(psy);
	struct power_supply_battery_info *info = bat->info;
	int supplied, temp;

	switch (psp) {
	case POWER_SUPPLY_PROP_STATUS:
		supplied = power_supply_am_i_supplied(psy);

		if (supplied < 0 && supplied != -ENODEV)
			return supplied;
		/* The charger knows when it is done, or paused for the temperature. */
		else if (supplied > 0 && !power_supply_get_property_from_supplier(psy, psp, val) &&
			 (val->intval == POWER_SUPPLY_STATUS_FULL ||
			  val->intval == POWER_SUPPLY_STATUS_NOT_CHARGING))
			return 0;
		else if (supplied && supplied != -ENODEV)
			val->intval = POWER_SUPPLY_STATUS_CHARGING;
		else
			val->intval = POWER_SUPPLY_STATUS_DISCHARGING;
		return 0;

	case POWER_SUPPLY_PROP_TEMP:
		return pm8916_bms_vm_read_temp(bat, &val->intval);

	case POWER_SUPPLY_PROP_HEALTH:
		/* MPOS: report heat/cold so Android warns and the framework limits charging. */
		if (!pm8916_bms_vm_read_temp(bat, &temp)) {
			if (temp >= 600) {
				val->intval = POWER_SUPPLY_HEALTH_OVERHEAT;
				return 0;
			}
			if (temp <= -100) {
				val->intval = POWER_SUPPLY_HEALTH_COLD;
				return 0;
			}
		}
		if (bat->vbat_now < info->voltage_min_design_uv)
			val->intval = POWER_SUPPLY_HEALTH_DEAD;
		/*
		 * MPOS: 50 mV tolerance. At full charge the cell sits at the charger's
		 * 4.40 V target and the VM-BMS reads ~4.43 V; Android then showed the
		 * battery health as "Over voltage".
		 */
		else if (bat->vbat_now > info->voltage_max_design_uv + 50000)
			val->intval = POWER_SUPPLY_HEALTH_OVERVOLTAGE;
		else
			val->intval = POWER_SUPPLY_HEALTH_GOOD;
		return 0;

	case POWER_SUPPLY_PROP_CAPACITY:
		val->intval = DIV_ROUND_CLOSEST(bat->charge, 1000);
		return 0;

	case POWER_SUPPLY_PROP_VOLTAGE_NOW:
		val->intval = bat->vbat_now;
		return 0;

	case POWER_SUPPLY_PROP_VOLTAGE_OCV:
		/*
		 * Hardware only reliably measures OCV when the system is off or suspended.
		 * We expose the last known OCV value on boot, invalidating it after 180 seconds.
		 */
		if (ktime_get_seconds() - bat->last_ocv_time > 180)
			return -ENODATA;

		val->intval = bat->last_ocv;
		return 0;

	default:
		return -EINVAL;
	}
}

static enum power_supply_property pm8916_bms_vm_battery_properties[] = {
	POWER_SUPPLY_PROP_STATUS,
	POWER_SUPPLY_PROP_VOLTAGE_NOW,
	POWER_SUPPLY_PROP_VOLTAGE_OCV,
	POWER_SUPPLY_PROP_HEALTH,
	POWER_SUPPLY_PROP_CAPACITY,
	POWER_SUPPLY_PROP_TEMP,
};

static irqreturn_t pm8916_bms_vm_fifo_update_done_irq(int irq, void *data)
{
	struct pm8916_bms_vm_battery *bat = data;
	union power_supply_propval val;
	u16 vbat_data[PM8916_BMS_VM_FIFO_COUNT];
	time64_t now = ktime_get_boottime_seconds();
	int i, ret, sum = 0;

	ret = regmap_bulk_read(bat->regmap, bat->reg + PM8916_BMS_VM_BMS_FIFO_REG_0_LSB,
			       &vbat_data, PM8916_BMS_VM_FIFO_COUNT * 2);
	if (ret)
		return IRQ_HANDLED;

	for (i = 0; i < PM8916_BMS_VM_FIFO_COUNT; i++)
		sum += pm8916_bms_vm_raw_to_uv(bat, vbat_data[i]);
	bat->vbat_now = sum / PM8916_BMS_VM_FIFO_COUNT;

	pm8916_bms_vm_advance(bat, bat->vbat_now, now - bat->last_update);
	if (!power_supply_get_property_from_supplier(bat->battery, POWER_SUPPLY_PROP_STATUS, &val) &&
	    val.intval == POWER_SUPPLY_STATUS_FULL)
		bat->charge = PM8916_FULL;
	bat->last_update = now;

	regmap_write(bat->regmap, bat->reg + PM8916_BMS_VM_STATUS1, 0);

	power_supply_changed(bat->battery);

	return IRQ_HANDLED;
}

static const struct power_supply_desc pm8916_bms_vm_battery_psy_desc = {
	.name = "pm8916-bms-vm",
	.type = POWER_SUPPLY_TYPE_BATTERY,
	.properties = pm8916_bms_vm_battery_properties,
	.num_properties = ARRAY_SIZE(pm8916_bms_vm_battery_properties),
	.get_property = pm8916_bms_vm_battery_get_property,
};

static int pm8916_bms_vm_battery_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct pm8916_bms_vm_battery *bat;
	struct power_supply_config psy_cfg = {};
	int ret, irq;
	unsigned int tmp = 0;
	u16 boot_ocv;

	bat = devm_kzalloc_obj(dev, *bat);
	if (!bat)
		return -ENOMEM;

	bat->dev = dev;

	bat->regmap = dev_get_regmap(pdev->dev.parent, NULL);
	if (!bat->regmap)
		return -ENODEV;

	ret = device_property_read_u32(dev, "reg", &bat->reg);
	if (ret < 0)
		return -EINVAL;

	ret = regmap_bulk_read(bat->regmap, bat->reg + PM8916_PERPH_TYPE, &tmp, 2);
	if (ret)
		goto comm_error;

	if (tmp != PM8916_BMS_VM_TYPE)
		return dev_err_probe(dev, -ENODEV, "Device reported wrong type: 0x%X\n", tmp);

	ret = regmap_write(bat->regmap, bat->reg + PM8916_BMS_VM_S1_SAMPLE_INTERVAL_CTL,
			   PM8916_BMS_VM_S1_SAMPLE_INTERVAL);
	if (ret)
		goto comm_error;
	ret = regmap_write(bat->regmap, bat->reg + PM8916_BMS_VM_S2_SAMPLE_INTERVAL_CTL,
			   PM8916_BMS_VM_S2_SAMPLE_INTERVAL);
	if (ret)
		goto comm_error;
	ret = regmap_write(bat->regmap, bat->reg + PM8916_BMS_VM_FIFO_LENGTH_CTL,
			   PM8916_BMS_VM_FIFO_COUNT << 4 | PM8916_BMS_VM_FIFO_COUNT);
	if (ret)
		goto comm_error;
	ret = regmap_write(bat->regmap,
			   bat->reg + PM8916_BMS_VM_EN_CTL, PM8916_BMS_ENABLED);
	if (ret)
		goto comm_error;

	ret = regmap_bulk_read(bat->regmap,
			       bat->reg + PM8916_BMS_VM_S3_S7_OCV_DATA0, &tmp, 2);
	if (ret)
		goto comm_error;

	boot_ocv = tmp;

	bat->therm = devm_iio_channel_get(dev, "batt_therm");
	if (IS_ERR(bat->therm)) {
		if (PTR_ERR(bat->therm) == -EPROBE_DEFER)
			return -EPROBE_DEFER;
		dev_warn(dev, "no battery thermistor channel (%ld)\n", PTR_ERR(bat->therm));
		bat->therm = NULL;
	}

	/* Uncalibrated until the references are read: nominal gain, the usual offset. */
	bat->cal_625_uv = 636000;
	bat->cal_1250_uv = 1259000;
	bat->ref_625 = devm_iio_channel_get(dev, "ref_625mv");
	if (IS_ERR(bat->ref_625))
		bat->ref_625 = NULL;
	bat->ref_1250 = devm_iio_channel_get(dev, "ref_1250mv");
	if (IS_ERR(bat->ref_1250))
		bat->ref_1250 = NULL;
	pm8916_bms_vm_calibrate(bat);

	psy_cfg.drv_data = bat;
	psy_cfg.fwnode = dev_fwnode(dev);

	bat->battery = devm_power_supply_register(dev, &pm8916_bms_vm_battery_psy_desc, &psy_cfg);
	if (IS_ERR(bat->battery))
		return dev_err_probe(dev, PTR_ERR(bat->battery), "Unable to register battery\n");

	ret = power_supply_get_battery_info(bat->battery, &bat->info);
	if (ret)
		return dev_err_probe(dev, ret, "Unable to get battery info\n");

	bat->rbatt_mohm = bat->info->factory_internal_resistance_uohm / 1000;
	if (bat->rbatt_mohm <= 0)
		bat->rbatt_mohm = 250;
	if (bat->info->charge_full_design_uah < 100000)
		return dev_err_probe(dev, -EINVAL, "No battery capacity given\n");

	/* Measured by the hardware at power-on, before the load of the boot. */
	pm8916_bms_vm_take_ocv(bat, boot_ocv, 600);
	bat->vbat_now = bat->last_ocv;
	bat->last_update = ktime_get_boottime_seconds();

	irq = platform_get_irq_byname(pdev, "fifo");
	if (irq < 0)
		return irq;

	ret = devm_request_threaded_irq(dev, irq, NULL, pm8916_bms_vm_fifo_update_done_irq,
					IRQF_ONESHOT, "pm8916_vm_bms", bat);
	if (ret)
		return ret;

	platform_set_drvdata(pdev, bat);

	return 0;

comm_error:
	return dev_err_probe(dev, ret, "Unable to communicate with device\n");
}

static int pm8916_bms_vm_battery_suspend(struct platform_device *pdev, pm_message_t state)
{
	struct pm8916_bms_vm_battery *bat = platform_get_drvdata(pdev);
	int ret;

	bat->suspended_at = ktime_get_boottime_seconds();

	/*
	 * Due to a hardware quirk the FSM doesn't switch states normally.
	 * Instead we unlock the debug registers and force S3 (Measure OCV/Sleep)
	 * mode every time we suspend.
	 */

	ret = regmap_write(bat->regmap,
			   bat->reg + PM8916_SEC_ACCESS, PM8916_SEC_MAGIC);
	if (ret)
		goto error;
	ret = regmap_write(bat->regmap,
			   bat->reg + PM8916_BMS_VM_MODE_CTL, PM8916_BMS_VM_MODE_FORCE_S3);
	if (ret)
		goto error;

	return 0;

error:
	dev_err(bat->dev, "Failed to force S3 mode: %pe\n", ERR_PTR(ret));
	return ret;
}

static int pm8916_bms_vm_battery_resume(struct platform_device *pdev)
{
	struct pm8916_bms_vm_battery *bat = platform_get_drvdata(pdev);
	int ret;
	int slept = ktime_get_boottime_seconds() - bat->suspended_at;
	u16 raw;

	bat->slept_s += slept;
	ret = regmap_bulk_read(bat->regmap,
			       bat->reg + PM8916_BMS_VM_S3_S7_OCV_DATA0, &raw, 2);
	if (!ret)
		pm8916_bms_vm_take_ocv(bat, raw, slept);

	ret = regmap_write(bat->regmap,
			   bat->reg + PM8916_SEC_ACCESS, PM8916_SEC_MAGIC);
	if (ret)
		goto error;
	ret = regmap_write(bat->regmap,
			   bat->reg + PM8916_BMS_VM_MODE_CTL, PM8916_BMS_VM_MODE_NORMAL);
	if (ret)
		goto error;

	return 0;

error:
	dev_err(bat->dev, "Failed to return normal mode: %pe\n", ERR_PTR(ret));
	return ret;
}

static const struct of_device_id pm8916_bms_vm_battery_of_match[] = {
	{ .compatible = "qcom,pm8916-bms-vm", },
	{}
};
MODULE_DEVICE_TABLE(of, pm8916_bms_vm_battery_of_match);

static struct platform_driver pm8916_bms_vm_battery_driver = {
	.driver = {
		.name = "pm8916-bms-vm",
		.of_match_table = pm8916_bms_vm_battery_of_match,
	},
	.probe = pm8916_bms_vm_battery_probe,
	.suspend = pm8916_bms_vm_battery_suspend,
	.resume = pm8916_bms_vm_battery_resume,
};
module_platform_driver(pm8916_bms_vm_battery_driver);

MODULE_DESCRIPTION("pm8916 BMS-VM driver");
MODULE_AUTHOR("Nikita Travkin <nikita@trvn.ru>");
MODULE_LICENSE("GPL");

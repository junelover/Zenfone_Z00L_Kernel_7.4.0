// SPDX-License-Identifier: GPL-2.0-only
/*
 * ON Semiconductor NCP6335D buck converter, as used for the application
 * processors of the MSM8939.
 *
 * On that SoC two more things have to follow the processor voltage: the
 * memory rail (MX), which must never be below it, and the timing of the
 * cache memories (MEM ACC, in the TCSR block), which has to be switched to
 * its fast setting for the highest voltage corner only. The interconnect
 * between the two clusters (CCI) may run undivided in that corner only.
 */

#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/math.h>
#include <linux/mfd/syscon.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/pm_domain.h>
#include <linux/pm_runtime.h>
#include <linux/regmap.h>
#include <linux/regulator/driver.h>
#include <linux/regulator/of_regulator.h>

#define NCP6335D_PID			0x03
#define NCP6335D_PROGVSEL1		0x10
#define NCP6335D_PROGVSEL0		0x11
#define NCP6335D_PGOOD			0x12
#define NCP6335D_TIMING			0x13
#define NCP6335D_COMMAND		0x14

#define NCP6335D_VSEL_MASK		0x7f
#define NCP6335D_ENABLE			BIT(7)
#define NCP6335D_PGOOD_DISCHG		BIT(4)
#define NCP6335D_SLEW_MASK		GENMASK(4, 3)
#define NCP6335D_SLEW_SLOWEST		(3 << 3)

#define NCP6335D_MIN_UV			600000
#define NCP6335D_STEP_UV		6250
#define NCP6335D_STEPS			128
#define NCP6335D_STEP_NS		3333

/* Highest voltage of the nominal corner, above it the turbo corner starts */
#define MSM8939_NOMINAL_MAX_UV		1150000
#define MSM8939_MX_NOMINAL		4
#define MSM8939_MX_SUPER_TURBO		6

#define TCSR_L2_ACC			0xb124
#define TCSR_L2_ACC_TURBO		0x3000
#define TCSR_L1_ACC_SEL			0xb130
#define TCSR_L1_ACC_TURBO		BIT(0)

#define APCS_CCI_CMD_RCGR		0x50
#define APCS_CCI_CMD_UPDATE		BIT(0)
#define APCS_CCI_CFG_RCGR		0x54
#define APCS_CCI_DIV_MASK		GENMASK(4, 0)
#define APCS_CCI_DIV_1			1
#define APCS_CCI_DIV_2			3

struct ncp6335d {
	struct device *dev;
	struct regmap *regmap;
	struct regmap *tcsr;
	struct regmap *cci;
	bool has_mx;
};

static int ncp6335d_set_acc(struct ncp6335d *ncp, bool turbo)
{
	int ret;

	if (!ncp->tcsr)
		return 0;

	ret = regmap_update_bits(ncp->tcsr, TCSR_L1_ACC_SEL, TCSR_L1_ACC_TURBO,
				 turbo ? TCSR_L1_ACC_TURBO : 0);
	if (ret)
		return ret;

	return regmap_write(ncp->tcsr, TCSR_L2_ACC,
			    turbo ? TCSR_L2_ACC_TURBO : 0);
}

static int ncp6335d_set_cci(struct ncp6335d *ncp, bool turbo)
{
	unsigned int val;
	int ret;

	if (!ncp->cci)
		return 0;

	ret = regmap_update_bits(ncp->cci, APCS_CCI_CFG_RCGR, APCS_CCI_DIV_MASK,
				 turbo ? APCS_CCI_DIV_1 : APCS_CCI_DIV_2);
	if (ret)
		return ret;

	ret = regmap_set_bits(ncp->cci, APCS_CCI_CMD_RCGR, APCS_CCI_CMD_UPDATE);
	if (ret)
		return ret;

	return regmap_read_poll_timeout(ncp->cci, APCS_CCI_CMD_RCGR, val,
					!(val & APCS_CCI_CMD_UPDATE), 1, 500);
}

static int ncp6335d_set_mx(struct ncp6335d *ncp, bool turbo)
{
	if (!ncp->has_mx)
		return 0;

	return dev_pm_genpd_set_performance_state(ncp->dev,
			turbo ? MSM8939_MX_SUPER_TURBO : MSM8939_MX_NOMINAL);
}

static int ncp6335d_set_voltage_sel(struct regulator_dev *rdev, unsigned int sel)
{
	struct ncp6335d *ncp = rdev_get_drvdata(rdev);
	bool turbo = NCP6335D_MIN_UV + sel * NCP6335D_STEP_UV > MSM8939_NOMINAL_MAX_UV;
	int old, ret;

	old = regulator_get_voltage_sel_regmap(rdev);
	if (old < 0)
		return old;

	if (turbo)
		ret = ncp6335d_set_mx(ncp, true);
	else
		ret = ncp6335d_set_cci(ncp, false) ?: ncp6335d_set_acc(ncp, false);
	if (ret)
		return ret;

	ret = regulator_set_voltage_sel_regmap(rdev, sel);
	if (ret)
		return ret;

	fsleep(DIV_ROUND_UP(abs((int)sel - old) * NCP6335D_STEP_NS, 1000) + 1);

	if (turbo)
		return ncp6335d_set_acc(ncp, true) ?: ncp6335d_set_cci(ncp, true);

	return ncp6335d_set_mx(ncp, false);
}

static const struct regulator_ops ncp6335d_ops = {
	.list_voltage = regulator_list_voltage_linear,
	.map_voltage = regulator_map_voltage_linear,
	.get_voltage_sel = regulator_get_voltage_sel_regmap,
	.set_voltage_sel = ncp6335d_set_voltage_sel,
	.is_enabled = regulator_is_enabled_regmap,
};

static const struct regulator_desc ncp6335d_desc = {
	.name = "ncp6335d",
	.type = REGULATOR_VOLTAGE,
	.owner = THIS_MODULE,
	.ops = &ncp6335d_ops,
	.min_uV = NCP6335D_MIN_UV,
	.uV_step = NCP6335D_STEP_UV,
	.n_voltages = NCP6335D_STEPS,
	.vsel_reg = NCP6335D_PROGVSEL0,
	.vsel_mask = NCP6335D_VSEL_MASK,
	.enable_reg = NCP6335D_PROGVSEL0,
	.enable_mask = NCP6335D_ENABLE,
};

static const struct regmap_config ncp6335d_regmap_config = {
	.reg_bits = 8,
	.val_bits = 8,
	.max_register = NCP6335D_COMMAND,
};

static int ncp6335d_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct regulator_config config = { };
	struct regulator_dev *rdev;
	struct gpio_desc *vsel;
	struct ncp6335d *ncp;
	unsigned int pid, sel;
	int pin, ret;

	ncp = devm_kzalloc(dev, sizeof(*ncp), GFP_KERNEL);
	if (!ncp)
		return -ENOMEM;

	ncp->dev = dev;
	ncp->regmap = devm_regmap_init_i2c(client, &ncp6335d_regmap_config);
	if (IS_ERR(ncp->regmap))
		return PTR_ERR(ncp->regmap);

	if (of_property_present(dev->of_node, "qcom,tcsr")) {
		ncp->tcsr = syscon_regmap_lookup_by_phandle(dev->of_node, "qcom,tcsr");
		if (IS_ERR(ncp->tcsr))
			return dev_err_probe(dev, PTR_ERR(ncp->tcsr), "no TCSR\n");
	}

	if (of_property_present(dev->of_node, "qcom,cci")) {
		ncp->cci = syscon_regmap_lookup_by_phandle(dev->of_node, "qcom,cci");
		if (IS_ERR(ncp->cci))
			return dev_err_probe(dev, PTR_ERR(ncp->cci), "no CCI\n");
	}

	ret = regmap_read(ncp->regmap, NCP6335D_PID, &pid);
	if (ret)
		return dev_err_probe(dev, ret, "no answer\n");

	/*
	 * The pin selects PROGVSEL0 (low) or PROGVSEL1 (high). Boot loaders
	 * may leave it high: take the voltage over before switching.
	 */
	vsel = devm_gpiod_get_optional(dev, "vsel", GPIOD_ASIS);
	if (IS_ERR(vsel))
		return dev_err_probe(dev, PTR_ERR(vsel), "no vsel GPIO\n");

	pin = vsel ? gpiod_get_raw_value_cansleep(vsel) : 0;
	if (pin < 0)
		return pin;

	ret = regmap_read(ncp->regmap, pin ? NCP6335D_PROGVSEL1 : NCP6335D_PROGVSEL0, &sel);
	if (ret)
		return ret;

	if (pin) {
		ret = regmap_write(ncp->regmap, NCP6335D_PROGVSEL0, sel);
		if (ret)
			return ret;
	}

	if (vsel) {
		ret = gpiod_direction_output_raw(vsel, 0);
		if (ret)
			return ret;
	}

	ret = regmap_set_bits(ncp->regmap, NCP6335D_PGOOD, NCP6335D_PGOOD_DISCHG);
	if (ret)
		return ret;

	ret = regmap_update_bits(ncp->regmap, NCP6335D_TIMING,
				 NCP6335D_SLEW_MASK, NCP6335D_SLEW_SLOWEST);
	if (ret)
		return ret;

	if (dev->pm_domain) {
		pm_runtime_get_noresume(dev);
		pm_runtime_set_active(dev);
		ret = devm_pm_runtime_enable(dev);
		if (ret)
			return ret;
		ncp->has_mx = true;
		ret = ncp6335d_set_mx(ncp, false);
		if (ret)
			return dev_err_probe(dev, ret, "no MX vote\n");
	}

	config.dev = dev;
	config.regmap = ncp->regmap;
	config.driver_data = ncp;
	config.of_node = dev->of_node;
	config.init_data = of_get_regulator_init_data(dev, dev->of_node, &ncp6335d_desc);
	if (!config.init_data)
		return -ENOMEM;

	rdev = devm_regulator_register(dev, &ncp6335d_desc, &config);
	if (IS_ERR(rdev))
		return dev_err_probe(dev, PTR_ERR(rdev), "not registered\n");

	dev_info(dev, "id %#x, %u mV, vsel pin was %d\n", pid,
		 (NCP6335D_MIN_UV + (sel & NCP6335D_VSEL_MASK) * NCP6335D_STEP_UV) / 1000,
		 pin);

	return 0;
}

static const struct of_device_id ncp6335d_of_match[] = {
	{ .compatible = "onnn,ncp6335d" },
	{ }
};
MODULE_DEVICE_TABLE(of, ncp6335d_of_match);

static struct i2c_driver ncp6335d_driver = {
	.driver = {
		.name = "ncp6335d",
		.of_match_table = ncp6335d_of_match,
		.suppress_bind_attrs = true,
	},
	.probe = ncp6335d_probe,
};
module_i2c_driver(ncp6335d_driver);

MODULE_DESCRIPTION("ON Semiconductor NCP6335D regulator driver");
MODULE_LICENSE("GPL");

// SPDX-License-Identifier: GPL-2.0-only
/*
 * Samsung S2MPS27 PMIC regulators, accessed through the ACPM firmware.
 *
 * Copyright (c) 2026 Nitescu Ion Laurentiu <me@nyl.ro>
 */

#include <linux/array_size.h>
#include <linux/bits.h>
#include <linux/err.h>
#include <linux/firmware/samsung/exynos-acpm-protocol.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/reboot.h>
#include <linux/regmap.h>
#include <linux/regulator/driver.h>
#include <linux/regulator/of_regulator.h>

/* Address of the ACPM channel and of the SPMI slave the firmware talks to. */
#define S2MPS27_ACPM_CHAN_ID		2
#define S2MPS27_SPMI_SID		0xd
/* The regulators are in the PM1 block; WTSR/SMPL is in the RTC block. */
#define S2MPS27_BASE_RTC		0x04
#define S2MPS27_BASE_PM1		0x05

#define S2MPS27_REG_RTC_WTSR_SMPL	0x01
#define S2MPS27_WTSR_SMPL_MASK		GENMASK(7, 6)
#define S2MPS27_REG_PM1_INST_ACOK	0x1f
#define S2MPS27_INST_ACOK_MASK		BIT(2)
#define S2MPS27_REG_PM1_INST_JIGON	0x20
#define S2MPS27_INST_JIGON_MASK		BIT(7)

#define S2MPS27_REG_BUCK_SR1_CTRL	0x21
#define S2MPS27_REG_BUCK_SR1_OUT1	0x22
#define S2MPS27_REG_BB_CTRL		0x26
#define S2MPS27_REG_BB_OUT1		0x27
#define S2MPS27_REG_LDO_CTRL(n)		(0x2b + (n))
#define S2MPS27_BUCK_VSEL_MASK		GENMASK(7, 0)
#define S2MPS27_BB_VSEL_MASK		GENMASK(6, 0)
#define S2MPS27_LDO_VSEL_MASK		GENMASK(5, 0)
#define S2MPS27_ENABLE_MASK		GENMASK(7, 6)
#define S2MPS27_ENABLE_ON		(0x3 << 6)
#define S2MPS27_ENABLE_TIME_US		120

#define S2MPS27_BUCK_MIN_UV		700000
#define S2MPS27_BUCK_STEP_UV		6250
#define S2MPS27_BB_MIN_UV		2600000
#define S2MPS27_BB_STEP_UV		12500

/* LDOs fall in three groups, with different ranges. */
#define S2MPS27_LDO_G1_MIN_UV		1500000
#define S2MPS27_LDO_G1_STEP_UV		12500
#define S2MPS27_LDO_G2_MIN_UV		700000
#define S2MPS27_LDO_G2_STEP_UV		25000
#define S2MPS27_LDO_G3_MIN_UV		1800000
#define S2MPS27_LDO_G3_STEP_UV		25000

struct s2mps27 {
	struct device *dev;
	struct acpm_handle *acpm;
};

static int s2mps27_reg_read(void *context, unsigned int reg, unsigned int *val)
{
	struct s2mps27 *pmic = context;
	u8 v;
	int ret;

	ret = pmic->acpm->ops->pmic.read_reg(pmic->acpm, S2MPS27_ACPM_CHAN_ID,
					     S2MPS27_BASE_PM1, reg,
					     S2MPS27_SPMI_SID, &v);
	if (ret)
		return ret;

	*val = v;

	return 0;
}

static int s2mps27_reg_write(void *context, unsigned int reg, unsigned int val)
{
	struct s2mps27 *pmic = context;

	return pmic->acpm->ops->pmic.write_reg(pmic->acpm, S2MPS27_ACPM_CHAN_ID,
					       S2MPS27_BASE_PM1, reg,
					       S2MPS27_SPMI_SID, val);
}

static int s2mps27_reg_update_bits(void *context, unsigned int reg,
				   unsigned int mask, unsigned int val)
{
	struct s2mps27 *pmic = context;

	return pmic->acpm->ops->pmic.update_reg(pmic->acpm, S2MPS27_ACPM_CHAN_ID,
						S2MPS27_BASE_PM1, reg,
						S2MPS27_SPMI_SID, val, mask);
}

static const struct regmap_config s2mps27_regmap_config = {
	.reg_bits = 8,
	.val_bits = 8,
	.max_register = 0xff,
	.reg_read = s2mps27_reg_read,
	.reg_write = s2mps27_reg_write,
	.reg_update_bits = s2mps27_reg_update_bits,
	.disable_locking = true,
};

static const struct regulator_ops s2mps27_ldo_ops = {
	.list_voltage = regulator_list_voltage_linear,
	.map_voltage = regulator_map_voltage_linear,
	.is_enabled = regulator_is_enabled_regmap,
	.enable = regulator_enable_regmap,
	.disable = regulator_disable_regmap,
	.get_voltage_sel = regulator_get_voltage_sel_regmap,
	.set_voltage_sel = regulator_set_voltage_sel_regmap,
};

#define S2MPS27_LDO(_n, _grp)						\
	{								\
		.name = "ldo" #_n,					\
		.of_match = of_match_ptr("ldo" #_n),			\
		.regulators_node = of_match_ptr("regulators"),		\
		.id = _n,						\
		.ops = &s2mps27_ldo_ops,				\
		.type = REGULATOR_VOLTAGE,				\
		.owner = THIS_MODULE,					\
		.min_uV = S2MPS27_LDO_G##_grp##_MIN_UV,			\
		.uV_step = S2MPS27_LDO_G##_grp##_STEP_UV,		\
		.n_voltages = S2MPS27_LDO_VSEL_MASK + 1,		\
		.vsel_reg = S2MPS27_REG_LDO_CTRL(_n),			\
		.vsel_mask = S2MPS27_LDO_VSEL_MASK,			\
		.enable_reg = S2MPS27_REG_LDO_CTRL(_n),			\
		.enable_mask = S2MPS27_ENABLE_MASK,			\
		.enable_val = S2MPS27_ENABLE_ON,			\
		.enable_time = S2MPS27_ENABLE_TIME_US,		\
	}

#define S2MPS27_BUCK(_name, _id, _prefix, _vsel_mask, _min, _step)	\
	{								\
		.name = _name,						\
		.of_match = of_match_ptr(_name),			\
		.regulators_node = of_match_ptr("regulators"),		\
		.id = _id,						\
		.ops = &s2mps27_ldo_ops,				\
		.type = REGULATOR_VOLTAGE,				\
		.owner = THIS_MODULE,					\
		.min_uV = _min,						\
		.uV_step = _step,					\
		.n_voltages = (_vsel_mask) + 1,				\
		.vsel_reg = S2MPS27_REG_##_prefix##_OUT1,		\
		.vsel_mask = _vsel_mask,				\
		.enable_reg = S2MPS27_REG_##_prefix##_CTRL,		\
		.enable_mask = S2MPS27_ENABLE_MASK,			\
		.enable_val = S2MPS27_ENABLE_ON,			\
		.enable_time = S2MPS27_ENABLE_TIME_US,			\
	}

static const struct regulator_desc s2mps27_regulators[] = {
	S2MPS27_BUCK("buck_sr1", 100, BUCK_SR1, S2MPS27_BUCK_VSEL_MASK,
		     S2MPS27_BUCK_MIN_UV, S2MPS27_BUCK_STEP_UV),
	S2MPS27_BUCK("buckb", 101, BB, S2MPS27_BB_VSEL_MASK,
		     S2MPS27_BB_MIN_UV, S2MPS27_BB_STEP_UV),
	S2MPS27_LDO(1, 1),
	S2MPS27_LDO(2, 1),
	S2MPS27_LDO(3, 1),
	S2MPS27_LDO(4, 1),
	S2MPS27_LDO(5, 1),
	S2MPS27_LDO(6, 2),
	S2MPS27_LDO(7, 1),
	S2MPS27_LDO(8, 3),
	S2MPS27_LDO(9, 3),
	S2MPS27_LDO(10, 3),
	S2MPS27_LDO(11, 3),
	S2MPS27_LDO(12, 1),
	S2MPS27_LDO(13, 1),
	S2MPS27_LDO(14, 1),
	S2MPS27_LDO(15, 1),
	S2MPS27_LDO(16, 1),
	S2MPS27_LDO(17, 1),
	S2MPS27_LDO(18, 1),
};

static int s2mps27_power_off_prepare(struct sys_off_data *data)
{
	struct s2mps27 *pmic = data->cb_data;
	int ret;

	ret = pmic->acpm->ops->pmic.update_reg(pmic->acpm, S2MPS27_ACPM_CHAN_ID,
					       S2MPS27_BASE_RTC,
					       S2MPS27_REG_RTC_WTSR_SMPL,
					       S2MPS27_SPMI_SID, 0,
					       S2MPS27_WTSR_SMPL_MASK);
	if (ret)
		dev_warn(pmic->dev, "Failed to clear WTSR/SMPL: %d\n", ret);

	ret = pmic->acpm->ops->pmic.update_reg(pmic->acpm, S2MPS27_ACPM_CHAN_ID,
					       S2MPS27_BASE_PM1,
					       S2MPS27_REG_PM1_INST_ACOK,
					       S2MPS27_SPMI_SID,
					       S2MPS27_INST_ACOK_MASK,
					       S2MPS27_INST_ACOK_MASK);
	if (ret)
		dev_warn(pmic->dev, "Failed to set INST_ACOK: %d\n", ret);

	ret = pmic->acpm->ops->pmic.update_reg(pmic->acpm, S2MPS27_ACPM_CHAN_ID,
					       S2MPS27_BASE_PM1,
					       S2MPS27_REG_PM1_INST_JIGON,
					       S2MPS27_SPMI_SID,
					       S2MPS27_INST_JIGON_MASK,
					       S2MPS27_INST_JIGON_MASK);
	if (ret)
		dev_warn(pmic->dev, "Failed to set INST_JIGON: %d\n", ret);

	return NOTIFY_DONE;
}

static int s2mps27_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct regulator_config config = { };
	struct s2mps27 *pmic;
	struct device_node *regulators;
	struct regmap *regmap;
	int i;

	pmic = devm_kzalloc(dev, sizeof(*pmic), GFP_KERNEL);
	if (!pmic)
		return -ENOMEM;

	pmic->dev = dev;
	pmic->acpm = devm_acpm_get_by_node(dev, dev->parent->of_node);
	if (IS_ERR(pmic->acpm))
		return dev_err_probe(dev, PTR_ERR(pmic->acpm),
				     "Failed to get the ACPM handle\n");

	regmap = devm_regmap_init(dev, NULL, pmic, &s2mps27_regmap_config);
	if (IS_ERR(regmap))
		return dev_err_probe(dev, PTR_ERR(regmap),
				     "Failed to init the regmap\n");

	config.dev = dev;
	config.regmap = regmap;

	regulators = of_get_child_by_name(dev->of_node, "regulators");
	if (!regulators)
		return dev_err_probe(dev, -EINVAL, "No regulators node\n");

	/* Only the regulators described in the DT are registered. */
	for (i = 0; i < ARRAY_SIZE(s2mps27_regulators); i++) {
		const struct regulator_desc *desc = &s2mps27_regulators[i];
		struct regulator_dev *rdev;
		struct device_node *np;

		np = of_get_child_by_name(regulators, desc->name);
		if (!np)
			continue;
		of_node_put(np);

		rdev = devm_regulator_register(dev, desc, &config);
		if (IS_ERR(rdev)) {
			of_node_put(regulators);
			return dev_err_probe(dev, PTR_ERR(rdev),
					     "Failed to register %s\n", desc->name);
		}
	}

	of_node_put(regulators);

	/* Run before exynos-acpm stops firmware at SYS_OFF_PRIO_DEFAULT. */
	return devm_register_sys_off_handler(dev,
					     SYS_OFF_MODE_POWER_OFF_PREPARE,
					     SYS_OFF_PRIO_HIGH,
					     s2mps27_power_off_prepare, pmic);
}

static const struct of_device_id s2mps27_of_match[] = {
	{ .compatible = "samsung,s2mps27-pmic" },
	{ }
};
MODULE_DEVICE_TABLE(of, s2mps27_of_match);

static struct platform_driver s2mps27_driver = {
	.driver = {
		.name = "s2mps27-regulator",
		.of_match_table = s2mps27_of_match,
		.probe_type = PROBE_PREFER_ASYNCHRONOUS,
	},
	.probe = s2mps27_probe,
};
module_platform_driver(s2mps27_driver);

MODULE_AUTHOR("Nitescu Ion Laurentiu <me@nyl.ro>");
MODULE_DESCRIPTION("Samsung S2MPS27 regulator driver, over ACPM");
MODULE_LICENSE("GPL");

// SPDX-License-Identifier: GPL-2.0-only
/*
 * Samsung S2MPS28 and S2MPM07 sub PMIC regulators, accessed through the ACPM
 * firmware.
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
#include <linux/regmap.h>
#include <linux/regulator/driver.h>
#include <linux/regulator/of_regulator.h>

/* The ACPM channel the firmware talks to all the PMICs on. */
#define S2MPS28_ACPM_CHAN_ID		2
/* The regulators are in the PM1 block of the S2MPS28, PMIC1 of the S2MPM07. */
#define S2MPS28_BASE_PM1		0x05

#define S2MPS28_REG_BUCK_SR1_CTRL	0x66
#define S2MPS28_REG_BUCK_SR1_OUT2	0x68
#define S2MPM07_REG_BUCK1_CTRL		0x1f
#define S2MPM07_REG_BUCK1_OUT1		0x20

#define S2MPS28_BUCK_VSEL_MASK		GENMASK(7, 0)
#define S2MPS28_ENABLE_MASK		GENMASK(7, 6)
#define S2MPS28_ENABLE_ON		(0x3 << 6)
#define S2MPS28_ENABLE_TIME_US		130

#define S2MPS28_BUCK_MIN_UV		300000
#define S2MPS28_BUCK_STEP_UV		6250

struct s2mps28 {
	struct acpm_handle *acpm;
	u8 sid;
};

struct s2mps28_chip {
	const struct regulator_desc *regulators;
	unsigned int num_regulators;
};

static int s2mps28_reg_read(void *context, unsigned int reg, unsigned int *val)
{
	struct s2mps28 *pmic = context;
	u8 v;
	int ret;

	ret = pmic->acpm->ops->pmic.read_reg(pmic->acpm, S2MPS28_ACPM_CHAN_ID,
					     S2MPS28_BASE_PM1, reg, pmic->sid,
					     &v);
	if (ret)
		return ret;

	*val = v;

	return 0;
}

static int s2mps28_reg_write(void *context, unsigned int reg, unsigned int val)
{
	struct s2mps28 *pmic = context;

	return pmic->acpm->ops->pmic.write_reg(pmic->acpm, S2MPS28_ACPM_CHAN_ID,
					       S2MPS28_BASE_PM1, reg,
					       pmic->sid, val);
}

static int s2mps28_reg_update_bits(void *context, unsigned int reg,
				   unsigned int mask, unsigned int val)
{
	struct s2mps28 *pmic = context;

	return pmic->acpm->ops->pmic.update_reg(pmic->acpm, S2MPS28_ACPM_CHAN_ID,
						S2MPS28_BASE_PM1, reg,
						pmic->sid, val, mask);
}

static const struct regmap_config s2mps28_regmap_config = {
	.reg_bits = 8,
	.val_bits = 8,
	.max_register = 0xff,
	.reg_read = s2mps28_reg_read,
	.reg_write = s2mps28_reg_write,
	.reg_update_bits = s2mps28_reg_update_bits,
	.disable_locking = true,
};

static const struct regulator_ops s2mps28_buck_ops = {
	.list_voltage = regulator_list_voltage_linear,
	.map_voltage = regulator_map_voltage_linear,
	.is_enabled = regulator_is_enabled_regmap,
	.enable = regulator_enable_regmap,
	.disable = regulator_disable_regmap,
	.get_voltage_sel = regulator_get_voltage_sel_regmap,
	.set_voltage_sel = regulator_set_voltage_sel_regmap,
};

#define S2MPS28_BUCK(_name, _id, _vsel, _ctrl)				\
	{								\
		.name = _name,						\
		.of_match = of_match_ptr(_name),			\
		.regulators_node = of_match_ptr("regulators"),		\
		.id = _id,						\
		.ops = &s2mps28_buck_ops,				\
		.type = REGULATOR_VOLTAGE,				\
		.owner = THIS_MODULE,					\
		.min_uV = S2MPS28_BUCK_MIN_UV,				\
		.uV_step = S2MPS28_BUCK_STEP_UV,			\
		.n_voltages = S2MPS28_BUCK_VSEL_MASK + 1,		\
		.vsel_reg = _vsel,					\
		.vsel_mask = S2MPS28_BUCK_VSEL_MASK,			\
		.enable_reg = _ctrl,					\
		.enable_mask = S2MPS28_ENABLE_MASK,			\
		.enable_val = S2MPS28_ENABLE_ON,			\
		.enable_time = S2MPS28_ENABLE_TIME_US,			\
	}

static const struct regulator_desc s2mps28_regulators[] = {
	S2MPS28_BUCK("buck_sr1", 0, S2MPS28_REG_BUCK_SR1_OUT2,
		     S2MPS28_REG_BUCK_SR1_CTRL),
};

static const struct regulator_desc s2mpm07_regulators[] = {
	S2MPS28_BUCK("buck1", 0, S2MPM07_REG_BUCK1_OUT1,
		     S2MPM07_REG_BUCK1_CTRL),
};

static const struct s2mps28_chip s2mps28_chip = {
	.regulators = s2mps28_regulators,
	.num_regulators = ARRAY_SIZE(s2mps28_regulators),
};

static const struct s2mps28_chip s2mpm07_chip = {
	.regulators = s2mpm07_regulators,
	.num_regulators = ARRAY_SIZE(s2mpm07_regulators),
};

static int s2mps28_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	const struct s2mps28_chip *chip = device_get_match_data(dev);
	struct regulator_config config = { };
	struct s2mps28 *pmic;
	struct device_node *regulators;
	struct regmap *regmap;
	u32 sid;
	int ret, i;

	ret = of_property_read_u32(dev->of_node, "reg", &sid);
	if (ret)
		return dev_err_probe(dev, ret, "Failed to read the slave ID\n");

	pmic = devm_kzalloc(dev, sizeof(*pmic), GFP_KERNEL);
	if (!pmic)
		return -ENOMEM;

	pmic->sid = sid;
	pmic->acpm = devm_acpm_get_by_node(dev, dev->parent->of_node);
	if (IS_ERR(pmic->acpm))
		return dev_err_probe(dev, PTR_ERR(pmic->acpm),
				     "Failed to get the ACPM handle\n");

	regmap = devm_regmap_init(dev, NULL, pmic, &s2mps28_regmap_config);
	if (IS_ERR(regmap))
		return dev_err_probe(dev, PTR_ERR(regmap),
				     "Failed to init the regmap\n");

	config.dev = dev;
	config.regmap = regmap;

	regulators = of_get_child_by_name(dev->of_node, "regulators");
	if (!regulators)
		return dev_err_probe(dev, -EINVAL, "No regulators node\n");

	/* Only the regulators described in the DT are registered. */
	for (i = 0; i < chip->num_regulators; i++) {
		const struct regulator_desc *desc = &chip->regulators[i];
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

	return 0;
}

static const struct of_device_id s2mps28_of_match[] = {
	{ .compatible = "samsung,s2mps28-pmic", .data = &s2mps28_chip },
	{ .compatible = "samsung,s2mpm07-pmic", .data = &s2mpm07_chip },
	{ }
};
MODULE_DEVICE_TABLE(of, s2mps28_of_match);

static struct platform_driver s2mps28_driver = {
	.driver = {
		.name = "s2mps28-regulator",
		.of_match_table = s2mps28_of_match,
		.probe_type = PROBE_PREFER_ASYNCHRONOUS,
	},
	.probe = s2mps28_probe,
};
module_platform_driver(s2mps28_driver);

MODULE_AUTHOR("Nitescu Ion Laurentiu <me@nyl.ro>");
MODULE_DESCRIPTION("Samsung S2MPS28 and S2MPM07 regulator driver, over ACPM");
MODULE_LICENSE("GPL");

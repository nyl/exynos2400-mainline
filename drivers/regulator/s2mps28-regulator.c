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
#include <linux/gpio/driver.h>
#include <linux/mfd/syscon.h>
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
#define S2MPS28_BASE_GPIO		0x0b

#define S2MPS28_GPIO_STATUS1		0x04
#define S2MPS28_GPIO_SET(n)		(0x05 + (n))
#define S2MPS28_GPIO_OEN		BIT(6)
#define S2MPS28_GPIO_OUT		BIT(5)
#define S2MPS28_GPIO_COUNT		6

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
	struct regmap *vgpio;
	struct gpio_chip gpio;
	u32 vgpio_off;
	u32 vgpio_idx;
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

static int s2mps28_gpio_get_direction(struct gpio_chip *gc, unsigned int offset)
{
	struct s2mps28 *pmic = gpiochip_get_data(gc);
	u8 val;
	int ret;

	ret = pmic->acpm->ops->pmic.read_reg(pmic->acpm, S2MPS28_ACPM_CHAN_ID,
					     S2MPS28_BASE_GPIO,
					     S2MPS28_GPIO_SET(offset),
					     pmic->sid, &val);
	if (ret)
		return ret;

	return (val & S2MPS28_GPIO_OEN) ? GPIO_LINE_DIRECTION_OUT :
					  GPIO_LINE_DIRECTION_IN;
}

static int s2mps28_gpio_direction_input(struct gpio_chip *gc,
					unsigned int offset)
{
	struct s2mps28 *pmic = gpiochip_get_data(gc);

	return pmic->acpm->ops->pmic.update_reg(pmic->acpm, S2MPS28_ACPM_CHAN_ID,
						S2MPS28_BASE_GPIO,
						S2MPS28_GPIO_SET(offset),
						pmic->sid, 0, S2MPS28_GPIO_OEN);
}

static int s2mps28_gpio_set(struct gpio_chip *gc, unsigned int offset,
			    int value)
{
	struct s2mps28 *pmic = gpiochip_get_data(gc);
	int ret;

	if (offset > 0 && pmic->vgpio) {
		u32 vpin = (offset == 5) ? (20 + pmic->vgpio_idx) :
					   (pmic->vgpio_idx * 4 + offset - 1);
		u32 reg = pmic->vgpio_off + (vpin / 4) * 4;
		u32 bit = vpin % 4;
		u32 mask = BIT(bit) | BIT(bit + 4);
		u32 val = BIT(bit + 4) | (value ? BIT(bit) : 0);

		ret = regmap_update_bits(pmic->vgpio, reg, mask, val);
	} else {
		ret = pmic->acpm->ops->pmic.update_reg(pmic->acpm,
						       S2MPS28_ACPM_CHAN_ID,
						       S2MPS28_BASE_GPIO,
						       S2MPS28_GPIO_SET(offset),
						       pmic->sid,
						       value ? S2MPS28_GPIO_OUT : 0,
						       S2MPS28_GPIO_OUT);
	}

	return ret;
}

static int s2mps28_gpio_direction_output(struct gpio_chip *gc,
					 unsigned int offset, int value)
{
	struct s2mps28 *pmic = gpiochip_get_data(gc);
	u8 val = S2MPS28_GPIO_OEN | (value ? S2MPS28_GPIO_OUT : 0);
	int ret;

	if (offset > 0 && pmic->vgpio) {
		ret = s2mps28_gpio_set(gc, offset, value);
		if (ret)
			return ret;
		val = S2MPS28_GPIO_OEN;
	}

	return pmic->acpm->ops->pmic.update_reg(pmic->acpm, S2MPS28_ACPM_CHAN_ID,
						S2MPS28_BASE_GPIO,
						S2MPS28_GPIO_SET(offset),
						pmic->sid, val,
						S2MPS28_GPIO_OEN |
						(offset == 0 ? S2MPS28_GPIO_OUT : 0));
}

static int s2mps28_gpio_get(struct gpio_chip *gc, unsigned int offset)
{
	struct s2mps28 *pmic = gpiochip_get_data(gc);
	u8 val;
	int ret;

	ret = pmic->acpm->ops->pmic.read_reg(pmic->acpm, S2MPS28_ACPM_CHAN_ID,
					     S2MPS28_BASE_GPIO,
					     S2MPS28_GPIO_SET(offset),
					     pmic->sid, &val);
	if (ret)
		return ret;

	if (offset == 0 && (val & S2MPS28_GPIO_OEN))
		return !!(val & S2MPS28_GPIO_OUT);

	ret = pmic->acpm->ops->pmic.read_reg(pmic->acpm, S2MPS28_ACPM_CHAN_ID,
					     S2MPS28_BASE_GPIO,
					     S2MPS28_GPIO_STATUS1,
					     pmic->sid, &val);
	if (ret)
		return ret;

	return !!(val & BIT(offset));
}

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
	if (regulators) {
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
						     "Failed to register %s\n",
						     desc->name);
			}
		}

		of_node_put(regulators);
	}

	if (of_property_read_bool(dev->of_node, "gpio-controller")) {
		struct of_phandle_args args;

		if (!of_parse_phandle_with_fixed_args(dev->of_node,
						      "samsung,vgpio-syscon",
						      2, 0, &args)) {
			pmic->vgpio = syscon_node_to_regmap(args.np);
			of_node_put(args.np);
			if (IS_ERR(pmic->vgpio))
				return dev_err_probe(dev, PTR_ERR(pmic->vgpio),
						     "Failed to get vgpio syscon\n");
			pmic->vgpio_off = args.args[0];
			pmic->vgpio_idx = args.args[1];
		}

		pmic->gpio.label = dev_name(dev);
		pmic->gpio.parent = dev;
		pmic->gpio.owner = THIS_MODULE;
		pmic->gpio.get_direction = s2mps28_gpio_get_direction;
		pmic->gpio.direction_input = s2mps28_gpio_direction_input;
		pmic->gpio.direction_output = s2mps28_gpio_direction_output;
		pmic->gpio.get = s2mps28_gpio_get;
		pmic->gpio.set = s2mps28_gpio_set;
		pmic->gpio.base = -1;
		pmic->gpio.ngpio = S2MPS28_GPIO_COUNT;
		pmic->gpio.can_sleep = true;

		ret = devm_gpiochip_add_data(dev, &pmic->gpio, pmic);
		if (ret)
			return dev_err_probe(dev, ret,
					     "Failed to register GPIO chip\n");
	}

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

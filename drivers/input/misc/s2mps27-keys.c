// SPDX-License-Identifier: GPL-2.0-only
/*
 * Power and volume down keys of the Samsung S2MPS27 PMIC, reached through
 * the ACPM firmware.
 *
 * The interrupt of the PMIC reaches the AP through the interrupt combiner of
 * the virtual GPIOs of the SPMI master. The PMIC latches an interrupt for
 * each press and each release of a key, which are read when it fires.
 *
 * Copyright (c) 2026 Nitescu Ion Laurentiu <me@nyl.ro>
 */

#include <linux/bits.h>
#include <linux/err.h>
#include <linux/firmware/samsung/exynos-acpm-protocol.h>
#include <linux/input.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/pm_wakeup.h>
#include <linux/property.h>

/* Address of the ACPM channel and of the SPMI slave the firmware talks to. */
#define S2MPS27_ACPM_CHAN_ID		2
#define S2MPS27_SPMI_SID		0xd
#define S2MPS27_BASE_PM1		0x05

#define S2MPS27_REG_INT1		0x00
#define S2MPS27_NUM_INT_REGS		5
#define S2MPS27_REG_INT1M		0x05

#define S2MPS27_INT1_PWRON_RELEASE	BIT(0)
#define S2MPS27_INT1_PWRON_PRESS	BIT(1)
#define S2MPS27_INT3_VOLDN_RELEASE	BIT(6)
#define S2MPS27_INT3_VOLDN_PRESS	BIT(7)

/* Pending interrupt bits of the combiners, at the same offset in both. */
#define S2MPS27_COMBINER_IPEND		0x290

struct s2mps27_key {
	unsigned int code;
	u8 int_reg;
	u8 press;
	u8 release;
};

struct s2mps27_keys {
	struct device *dev;
	struct input_dev *input;
	struct acpm_handle *acpm;
	void __iomem *to_ap;
	void __iomem *to_pmu;
	struct s2mps27_key keys[2];
};

static int s2mps27_keys_read(struct s2mps27_keys *k, u8 reg, u8 *val)
{
	return k->acpm->ops->pmic.read_reg(k->acpm, S2MPS27_ACPM_CHAN_ID,
					   S2MPS27_BASE_PM1, reg,
					   S2MPS27_SPMI_SID, val);
}

static int s2mps27_keys_write(struct s2mps27_keys *k, u8 reg, u8 val)
{
	return k->acpm->ops->pmic.write_reg(k->acpm, S2MPS27_ACPM_CHAN_ID,
					    S2MPS27_BASE_PM1, reg,
					    S2MPS27_SPMI_SID, val);
}

/* Acknowledge the combiners, then the PMIC by reading its interrupts. */
static int s2mps27_keys_read_ints(struct s2mps27_keys *k,
				  u8 ints[S2MPS27_NUM_INT_REGS])
{
	int i, ret;

	writel(readl(k->to_ap), k->to_ap);
	writel(readl(k->to_pmu), k->to_pmu);

	for (i = 0; i < S2MPS27_NUM_INT_REGS; i++) {
		ret = s2mps27_keys_read(k, S2MPS27_REG_INT1 + i, &ints[i]);
		if (ret)
			return ret;
	}

	return 0;
}

static int s2mps27_keys_ack(struct s2mps27_keys *k)
{
	u8 ints[S2MPS27_NUM_INT_REGS];

	return s2mps27_keys_read_ints(k, ints);
}

static irqreturn_t s2mps27_keys_irq(int irq, void *data)
{
	struct s2mps27_keys *k = data;
	u8 ints[S2MPS27_NUM_INT_REGS] = { };
	bool changed = false;
	int i, ret;

	ret = s2mps27_keys_read_ints(k, ints);
	if (ret) {
		dev_err_ratelimited(k->dev, "Failed to read the PMIC: %d\n", ret);
		return IRQ_HANDLED;
	}

	dev_dbg(k->dev, "interrupts %02x %02x %02x %02x %02x\n",
		 ints[0], ints[1], ints[2], ints[3], ints[4]);

	/* The edges are latched, so they do not depend on the current level. */
	for (i = 0; i < ARRAY_SIZE(k->keys); i++) {
		struct s2mps27_key *key = &k->keys[i];
		u8 pending = ints[key->int_reg];

		if (pending & key->press) {
			input_report_key(k->input, key->code, 1);
			changed = true;
		}

		if (pending & key->release) {
			/* Both in one go: a quick tap */
			if (pending & key->press)
				input_sync(k->input);
			input_report_key(k->input, key->code, 0);
			changed = true;
		}
	}

	if (changed)
		input_sync(k->input);

	return IRQ_HANDLED;
}

static int s2mps27_keys_unmask(struct s2mps27_keys *k)
{
	int i, ret;

	/* Mask everything but the keys. */
	for (i = 0; i < S2MPS27_NUM_INT_REGS; i++) {
		u8 mask = 0xff;

		if (i == 0)
			mask &= ~(S2MPS27_INT1_PWRON_PRESS |
				  S2MPS27_INT1_PWRON_RELEASE);
		else if (i == 2)
			mask &= ~(S2MPS27_INT3_VOLDN_PRESS |
				  S2MPS27_INT3_VOLDN_RELEASE);

		ret = s2mps27_keys_write(k, S2MPS27_REG_INT1M + i, mask);
		if (ret)
			return ret;
	}

	return 0;
}

static int s2mps27_keys_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct s2mps27_keys *k;
	void __iomem *base;
	int irq, ret;

	k = devm_kzalloc(dev, sizeof(*k), GFP_KERNEL);
	if (!k)
		return -ENOMEM;

	k->dev = dev;

	k->acpm = devm_acpm_get_by_phandle(dev);
	if (IS_ERR(k->acpm))
		return dev_err_probe(dev, PTR_ERR(k->acpm),
				     "Failed to get the ACPM handle\n");

	base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(base))
		return PTR_ERR(base);
	k->to_ap = base + S2MPS27_COMBINER_IPEND;

	base = devm_platform_ioremap_resource(pdev, 1);
	if (IS_ERR(base))
		return PTR_ERR(base);
	k->to_pmu = base + S2MPS27_COMBINER_IPEND;

	irq = platform_get_irq(pdev, 0);
	if (irq < 0)
		return irq;

	k->keys[0] = (struct s2mps27_key) {
		.code = KEY_POWER,
		.int_reg = 0,
		.press = S2MPS27_INT1_PWRON_PRESS,
		.release = S2MPS27_INT1_PWRON_RELEASE,
	};
	k->keys[1] = (struct s2mps27_key) {
		.code = KEY_VOLUMEDOWN,
		.int_reg = 2,
		.press = S2MPS27_INT3_VOLDN_PRESS,
		.release = S2MPS27_INT3_VOLDN_RELEASE,
	};

	k->input = devm_input_allocate_device(dev);
	if (!k->input)
		return -ENOMEM;

	k->input->name = "S2MPS27 PMIC keys";
	k->input->id.bustype = BUS_HOST;
	input_set_capability(k->input, EV_KEY, KEY_POWER);
	input_set_capability(k->input, EV_KEY, KEY_VOLUMEDOWN);

	ret = s2mps27_keys_unmask(k);
	if (ret)
		return dev_err_probe(dev, ret, "Failed to unmask the keys\n");

	/*
	 * The press that powered the device on is still pending, which would
	 * be reported as a key press and shut it down again.
	 */
	ret = s2mps27_keys_ack(k);
	if (ret)
		return dev_err_probe(dev, ret, "Failed to clear the interrupts\n");

	ret = devm_request_threaded_irq(dev, irq, NULL, s2mps27_keys_irq,
					IRQF_ONESHOT, dev_name(dev), k);
	if (ret)
		return dev_err_probe(dev, ret, "Failed to request the interrupt\n");

	ret = input_register_device(k->input);
	if (ret)
		return ret;

	if (device_property_read_bool(dev, "wakeup-source"))
		device_init_wakeup(dev, true);

	return 0;
}

static const struct of_device_id s2mps27_keys_of_match[] = {
	{ .compatible = "samsung,s2mps27-keys" },
	{ }
};
MODULE_DEVICE_TABLE(of, s2mps27_keys_of_match);

static struct platform_driver s2mps27_keys_driver = {
	.driver = {
		.name = "s2mps27-keys",
		.of_match_table = s2mps27_keys_of_match,
	},
	.probe = s2mps27_keys_probe,
};
module_platform_driver(s2mps27_keys_driver);

MODULE_AUTHOR("Nitescu Ion Laurentiu <me@nyl.ro>");
MODULE_DESCRIPTION("Samsung S2MPS27 PMIC keys driver, over ACPM");
MODULE_LICENSE("GPL");

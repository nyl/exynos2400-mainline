// SPDX-License-Identifier: GPL-2.0
/*
 * HACK: Exynos2400 DECON command-mode refresher
 *
 * The bootloader leaves DECON in command mode, so the panel only gets a frame
 * when DECON is triggered. Trigger it periodically until a real display driver
 * exists, so that the simple-framebuffer set up by the bootloader is visible.
 */

#include <linux/bits.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/workqueue.h>

#define DECON_GLOBAL_CON	0x20
#define DECON_TRIG_CON		0x30
#define DECON_SHD_REG_UP_REQ	0x50

#define GLOBAL_CON_DECON_EN	BIT(0)
#define TRIG_CON_SW_TRIG	BIT(0)
#define TRIG_CON_HW_TRIG_EN	BIT(4)
#define SHD_REG_UP_REQ		BIT(31)

#define KICK_PERIOD_MS		30

struct decon_kick {
	void __iomem *base;
	struct delayed_work work;
};

static void decon_kick_work(struct work_struct *work)
{
	struct decon_kick *kick = container_of(work, struct decon_kick,
					       work.work);
	void __iomem *base = kick->base;
	u32 val;

	val = readl(base + DECON_GLOBAL_CON);
	writel(val | GLOBAL_CON_DECON_EN, base + DECON_GLOBAL_CON);

	val = readl(base + DECON_SHD_REG_UP_REQ);
	writel(val | SHD_REG_UP_REQ, base + DECON_SHD_REG_UP_REQ);

	val = readl(base + DECON_TRIG_CON);
	writel((val | TRIG_CON_SW_TRIG) & ~TRIG_CON_HW_TRIG_EN,
	       base + DECON_TRIG_CON);

	schedule_delayed_work(&kick->work, msecs_to_jiffies(KICK_PERIOD_MS));
}

static void decon_kick_stop(void *data)
{
	struct decon_kick *kick = data;

	cancel_delayed_work_sync(&kick->work);
}

static int decon_kick_probe(struct platform_device *pdev)
{
	struct decon_kick *kick;

	kick = devm_kzalloc(&pdev->dev, sizeof(*kick), GFP_KERNEL);
	if (!kick)
		return -ENOMEM;

	kick->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(kick->base))
		return PTR_ERR(kick->base);

	INIT_DELAYED_WORK(&kick->work, decon_kick_work);
	schedule_delayed_work(&kick->work, 0);

	return devm_add_action_or_reset(&pdev->dev, decon_kick_stop, kick);
}

static const struct of_device_id decon_kick_of_match[] = {
	{ .compatible = "samsung,exynos2400-decon-kick" },
	{ }
};
MODULE_DEVICE_TABLE(of, decon_kick_of_match);

static struct platform_driver decon_kick_driver = {
	.probe = decon_kick_probe,
	.driver = {
		.name = "exynos2400-decon-kick",
		.of_match_table = decon_kick_of_match,
	},
};
module_platform_driver(decon_kick_driver);

MODULE_DESCRIPTION("HACK: Exynos2400 DECON command-mode refresher");
MODULE_LICENSE("GPL");

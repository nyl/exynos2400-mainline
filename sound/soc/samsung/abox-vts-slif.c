// SPDX-License-Identifier: GPL-2.0
/*
 * VTS Serial-LIF DMIC capture DAI driver for Samsung Exynos2400.
 *
 * Drives the VTS DMIC pads, Serial-LIF bridge (0x12350000), and AUD SYSREG
 * mux (offset 0x520) so ABOX UAIF6 / WDMA can capture from the onboard DMICs
 * without requiring Cortex-M4 VTS firmware.
 */

#include <linux/clk.h>
#include <linux/io.h>
#include <linux/mfd/syscon.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/pinctrl/consumer.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/regmap.h>
#include <linux/regulator/consumer.h>
#include <linux/workqueue.h>
#include <sound/pcm.h>
#include <sound/pcm_params.h>
#include <sound/soc.h>

#define VTS_PMU_PAD_RETENTION		0x25a0

#define VTS_SEL_PDM			0x940
#define VTS_SEL_PDM_REQ			0x944

#define SLIF_CTRL			0x100
#define SLIF_CONFIG_MASTER		0x104
#define SLIF_CONFIG_SLAVE		0x108
#define SLIF_CONFIG_DONE		0x10c
#define SLIF_INPUT_EN			0x114
#define SLIF_CHANNEL_MAP		0x138

static unsigned int dmic_ctrl0 = 0xa0030000;
module_param(dmic_ctrl0, uint, 0644);

static unsigned int vts_dmic_if0_ctrl = 0xa003c000;
module_param(vts_dmic_if0_ctrl, uint, 0644);

static unsigned int slif_ctrl_val = 0x101;
module_param(slif_ctrl_val, uint, 0644);

static int uaif6_mux = -1;
module_param(uaif6_mux, int, 0644);

static unsigned int sysreg_val = 7;
module_param(sysreg_val, uint, 0644);

struct exynos_vts_slif {
	struct device *dev;
	void __iomem *slif;
	void __iomem *vts_sfr;
	void __iomem *vts_dmic_if[2];
	void __iomem *dmic[3];
	void __iomem *sysreg_aud;
	void __iomem *cmu_uaif6_mux;
	void __iomem *cmu_uaif6_div;
	void __iomem *uaif6_dbg;
	struct regmap *pmu;
	struct regulator *micbias;
	struct clk_bulk_data *clks;
	int num_clks;
	struct clk *slif_bclk;
	struct clk *dmic_if_clk;
	struct clk *dmic_if_div2;
	unsigned int tdm_slots;
	unsigned int tdm_slot_width;
	struct delayed_work tele_work;
};

static void vts_slif_tele_work(struct work_struct *work)
{
	struct exynos_vts_slif *priv =
		container_of(work, struct exynos_vts_slif, tele_work.work);

	dev_info(priv->dev,
		 "SLIF: 100=%08x 104=%08x 108=%08x 10c=%08x 114=%08x 138=%08x\n",
		 readl(priv->slif + SLIF_CTRL),
		 readl(priv->slif + SLIF_CONFIG_MASTER),
		 readl(priv->slif + SLIF_CONFIG_SLAVE),
		 readl(priv->slif + SLIF_CONFIG_DONE),
		 readl(priv->slif + SLIF_INPUT_EN),
		 readl(priv->slif + SLIF_CHANNEL_MAP));
	if (priv->dmic[0])
		dev_info(priv->dev,
			 "DMIC0: 00=%08x 04=%08x 08=%08x 10=%08x\n",
			 readl(priv->dmic[0]),
			 readl(priv->dmic[0] + 4),
			 readl(priv->dmic[0] + 8),
			 readl(priv->dmic[0] + 0x10));
	if (priv->vts_dmic_if[0])
		dev_info(priv->dev,
			 "VTS_DMIC_IF0: 00=%08x 04=%08x SEL_PDM=%08x REQ=%08x\n",
			 readl(priv->vts_dmic_if[0]),
			 readl(priv->vts_dmic_if[0] + 4),
			 readl(priv->vts_sfr + VTS_SEL_PDM),
			 readl(priv->vts_sfr + VTS_SEL_PDM_REQ));
	if (priv->uaif6_dbg) {
		u32 c0 = readl(priv->uaif6_dbg);
		u32 st = readl(priv->uaif6_dbg + 0xc);

		dev_info(priv->dev, "UAIF6 before: ctrl0=%08x status=%08x\n", c0, st);
		writel(c0 & ~BIT(1), priv->uaif6_dbg);
		readl(priv->uaif6_dbg);
		writel(c0 | BIT(1), priv->uaif6_dbg);
		dev_info(priv->dev, "UAIF6 after:  ctrl0=%08x status=%08x\n",
			 readl(priv->uaif6_dbg), readl(priv->uaif6_dbg + 0xc));
	}
}

static int vts_slif_startup(struct snd_pcm_substream *substream,
			    struct snd_soc_dai *dai)
{
	struct exynos_vts_slif *priv = snd_soc_dai_get_drvdata(dai);
	int ret;

	ret = clk_bulk_prepare_enable(priv->num_clks, priv->clks);
	if (ret)
		return ret;

	if (priv->micbias) {
		ret = regulator_enable(priv->micbias);
		if (ret) {
			clk_bulk_disable_unprepare(priv->num_clks, priv->clks);
			return ret;
		}
	}

	if (priv->slif_bclk)
		clk_set_rate(priv->slif_bclk, 4800000);
	if (priv->dmic_if_clk)
		clk_set_rate(priv->dmic_if_clk, 6144000);
	if (priv->dmic_if_div2)
		clk_set_rate(priv->dmic_if_div2, 3072000);

	if (priv->sysreg_aud)
		writel(sysreg_val, priv->sysreg_aud);

	if (!IS_ERR_OR_NULL(priv->pmu))
		regmap_update_bits(priv->pmu, VTS_PMU_PAD_RETENTION,
				   BIT(11), BIT(11));

	writel(0x17, priv->vts_sfr + VTS_SEL_PDM_REQ);
	readl(priv->vts_sfr + VTS_SEL_PDM_REQ);
	writel(0, priv->vts_sfr + VTS_SEL_PDM);
	writel(0, priv->vts_sfr + 0x434);

	for (int i = 0; i < ARRAY_SIZE(priv->vts_dmic_if); i++) {
		if (priv->vts_dmic_if[i]) {
			u32 val = readl(priv->vts_dmic_if[i] + 4);

			val = (val & 0xbfef8fffU) | (4U << 12) | 0x40100000U;
			writel(val, priv->vts_dmic_if[i] + 4);
			writel(vts_dmic_if0_ctrl, priv->vts_dmic_if[i]);
		}
	}

	writel(0x76543210, priv->slif + SLIF_CHANNEL_MAP);

	pinctrl_pm_select_idle_state(priv->dev);
	pinctrl_pm_select_default_state(priv->dev);

	return 0;
}

static void vts_slif_shutdown(struct snd_pcm_substream *substream,
			      struct snd_soc_dai *dai)
{
	struct exynos_vts_slif *priv = snd_soc_dai_get_drvdata(dai);

	pinctrl_pm_select_idle_state(priv->dev);
	writel(0, priv->vts_sfr + VTS_SEL_PDM_REQ);
	if (priv->micbias)
		regulator_disable(priv->micbias);
	clk_bulk_disable_unprepare(priv->num_clks, priv->clks);
}

static int vts_slif_set_fmt(struct snd_soc_dai *dai, unsigned int fmt)
{
	struct exynos_vts_slif *priv = snd_soc_dai_get_drvdata(dai);
	u32 master, slave;

	master = readl(priv->slif + SLIF_CONFIG_MASTER);
	slave = readl(priv->slif + SLIF_CONFIG_SLAVE);

	switch (fmt & SND_SOC_DAIFMT_FORMAT_MASK) {
	case SND_SOC_DAIFMT_DSP_A:
	case SND_SOC_DAIFMT_DSP_B:
	case SND_SOC_DAIFMT_I2S:
		break;
	default:
		return -EINVAL;
	}

	switch (fmt & SND_SOC_DAIFMT_INV_MASK) {
	case SND_SOC_DAIFMT_NB_NF:
	case SND_SOC_DAIFMT_IB_NF:
		master &= ~0x01000100;
		slave &= ~0x01000100;
		break;
	case SND_SOC_DAIFMT_NB_IF:
	case SND_SOC_DAIFMT_IB_IF:
		master |= 0x01000100;
		slave |= 0x01000100;
		break;
	default:
		return -EINVAL;
	}

	writel(master, priv->slif + SLIF_CONFIG_MASTER);
	writel(slave, priv->slif + SLIF_CONFIG_SLAVE);
	return 0;
}

static int vts_slif_set_tdm_slot(struct snd_soc_dai *dai, unsigned int tx_mask,
				  unsigned int rx_mask, int slots,
				  int slot_width)
{
	struct exynos_vts_slif *priv = snd_soc_dai_get_drvdata(dai);

	priv->tdm_slots = slots;
	priv->tdm_slot_width = slot_width;
	return 0;
}

static int vts_slif_hw_params(struct snd_pcm_substream *substream,
			      struct snd_pcm_hw_params *params,
			      struct snd_soc_dai *dai)
{
	struct exynos_vts_slif *priv = snd_soc_dai_get_drvdata(dai);
	unsigned int channels = params_channels(params);
	unsigned int width = params_physical_width(params);
	unsigned int slots = priv->tdm_slots ? priv->tdm_slots : channels;
	unsigned int slot_width = priv->tdm_slot_width ? priv->tdm_slot_width : width;
	u32 master, slave, fmt_bits;

	if (priv->slif_bclk)
		clk_set_rate(priv->slif_bclk,
			     (unsigned long)params_rate(params) * slots * slot_width);

	fmt_bits = (slots - 1) & 0x7;
	if (width == 16)
		fmt_bits |= BIT(3);

	master = readl(priv->slif + SLIF_CONFIG_MASTER);
	slave = readl(priv->slif + SLIF_CONFIG_SLAVE);
	master = (master & ~0x1fU) | fmt_bits;
	slave = (slave & ~0x1fU) | fmt_bits;
	writel(master, priv->slif + SLIF_CONFIG_MASTER);
	writel(slave, priv->slif + SLIF_CONFIG_SLAVE);

	return 0;
}

static int vts_slif_trigger(struct snd_pcm_substream *substream, int cmd,
			    struct snd_soc_dai *dai)
{
	struct exynos_vts_slif *priv = snd_soc_dai_get_drvdata(dai);
	int i;

	switch (cmd) {
	case SNDRV_PCM_TRIGGER_START:
	case SNDRV_PCM_TRIGGER_RESUME:
	case SNDRV_PCM_TRIGGER_PAUSE_RELEASE:
		writel(0x111, priv->slif + SLIF_CONFIG_DONE);
		for (i = 0; i < ARRAY_SIZE(priv->dmic); i++) {
			if (priv->dmic[i]) {
				writel(dmic_ctrl0, priv->dmic[i]);
				writel(0x8c6340cc, priv->dmic[i] + 4);
				writel(0x1717, priv->dmic[i] + 8);
				writel(0x85, priv->dmic[i] + 0x10);
			}
		}
		writel(0x7, priv->slif + SLIF_INPUT_EN);
		writel(slif_ctrl_val, priv->slif + SLIF_CTRL);
		if (uaif6_mux >= 0 && priv->cmu_uaif6_mux && priv->cmu_uaif6_div) {
			writel(uaif6_mux & 0x7, priv->cmu_uaif6_mux);
			writel(0, priv->cmu_uaif6_div);
		}
		schedule_delayed_work(&priv->tele_work, msecs_to_jiffies(150));
		return 0;
	case SNDRV_PCM_TRIGGER_STOP:
	case SNDRV_PCM_TRIGGER_SUSPEND:
	case SNDRV_PCM_TRIGGER_PAUSE_PUSH:
		cancel_delayed_work(&priv->tele_work);
		writel(0, priv->slif + SLIF_CTRL);
		writel(0, priv->slif + SLIF_INPUT_EN);
		writel(0, priv->slif + SLIF_CONFIG_DONE);
		return 0;
	default:
		return -EINVAL;
	}
}

static const struct snd_soc_dai_ops vts_slif_dai_ops = {
	.startup = vts_slif_startup,
	.shutdown = vts_slif_shutdown,
	.set_fmt = vts_slif_set_fmt,
	.set_tdm_slot = vts_slif_set_tdm_slot,
	.hw_params = vts_slif_hw_params,
	.trigger = vts_slif_trigger,
};

static struct snd_soc_dai_driver vts_slif_dai = {
	.name = "vts-slif-hifi",
	.capture = {
		.stream_name = "DMIC Capture",
		.channels_min = 1,
		.channels_max = 4,
		.rates = SNDRV_PCM_RATE_48000,
		.formats = SNDRV_PCM_FMTBIT_S16_LE,
	},
	.ops = &vts_slif_dai_ops,
};

static const struct snd_soc_component_driver vts_slif_component = {
	.name = "exynos-vts-slif",
};

static int exynos_vts_slif_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct exynos_vts_slif *priv;
	static const char * const dmic_names[] = {
		"dmic_aud0", "dmic_aud1", "dmic_aud2"
	};
	int i, ret;

	priv = devm_kzalloc(dev, sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;

	priv->dev = dev;
	priv->slif = devm_platform_ioremap_resource_byname(pdev, "slif");
	if (IS_ERR(priv->slif))
		return PTR_ERR(priv->slif);

	priv->vts_sfr = devm_platform_ioremap_resource_byname(pdev, "vts_sfr");
	if (IS_ERR(priv->vts_sfr))
		return PTR_ERR(priv->vts_sfr);

	for (i = 0; i < ARRAY_SIZE(dmic_names); i++) {
		struct resource *res;

		res = platform_get_resource_byname(pdev, IORESOURCE_MEM,
						 dmic_names[i]);
		if (res) {
			priv->dmic[i] = devm_ioremap_resource(dev, res);
			if (IS_ERR(priv->dmic[i]))
				return PTR_ERR(priv->dmic[i]);
		}
	}

	{
		static const char * const dmic_if_names[] = {
			"vts_dmic_if0", "vts_dmic_if1"
		};

		for (i = 0; i < ARRAY_SIZE(dmic_if_names); i++) {
			struct resource *res =
				platform_get_resource_byname(pdev, IORESOURCE_MEM,
							     dmic_if_names[i]);
			if (res) {
				priv->vts_dmic_if[i] = devm_ioremap_resource(dev, res);
				if (IS_ERR(priv->vts_dmic_if[i]))
					return PTR_ERR(priv->vts_dmic_if[i]);
			}
		}
	}

	{
		struct resource *res;

		res = platform_get_resource_byname(pdev, IORESOURCE_MEM,
						 "sysreg_aud");
		if (res)
			priv->sysreg_aud = devm_ioremap(dev, res->start,
							resource_size(res));
	}

	priv->pmu = syscon_regmap_lookup_by_phandle(dev->of_node,
						    "samsung,pmu-syscon");
	if (IS_ERR(priv->pmu))
		priv->pmu = NULL;

	priv->micbias = devm_regulator_get_optional(dev, "micbias");
	if (IS_ERR(priv->micbias)) {
		if (PTR_ERR(priv->micbias) == -ENODEV)
			priv->micbias = NULL;
		else
			return dev_err_probe(dev, PTR_ERR(priv->micbias),
					     "failed to get micbias regulator\n");
	}

	priv->num_clks = devm_clk_bulk_get_all(dev, &priv->clks);
	if (priv->num_clks < 0)
		return dev_err_probe(dev, priv->num_clks,
				     "failed to get clocks\n");

	priv->slif_bclk = devm_clk_get_optional(dev, "slif_bclk");
	if (IS_ERR(priv->slif_bclk))
		return PTR_ERR(priv->slif_bclk);
	priv->dmic_if_clk = devm_clk_get_optional(dev, "vts_dmic_if0");
	if (IS_ERR(priv->dmic_if_clk))
		return PTR_ERR(priv->dmic_if_clk);
	priv->dmic_if_div2 = devm_clk_get_optional(dev, "vts_dmic_if0_div2");
	if (IS_ERR(priv->dmic_if_div2))
		return PTR_ERR(priv->dmic_if_div2);

	priv->cmu_uaif6_mux = devm_ioremap(dev, 0x12001038, 4);
	priv->cmu_uaif6_div = devm_ioremap(dev, 0x1200184c, 4);
	priv->uaif6_dbg = devm_ioremap(dev, 0x12050cc0, 0x10);

	platform_set_drvdata(pdev, priv);
	INIT_DELAYED_WORK(&priv->tele_work, vts_slif_tele_work);
	pm_runtime_enable(dev);
	pm_runtime_get_sync(dev);

	ret = devm_snd_soc_register_component(dev, &vts_slif_component,
					      &vts_slif_dai, 1);
	if (ret) {
		pm_runtime_put_sync(dev);
		pm_runtime_disable(dev);
	}

	return ret;
}

static void exynos_vts_slif_remove(struct platform_device *pdev)
{
	pm_runtime_put_sync(&pdev->dev);
	pm_runtime_disable(&pdev->dev);
}

static const struct of_device_id exynos_vts_slif_of_match[] = {
	{ .compatible = "samsung,exynos2400-vts-slif" },
	{ }
};
MODULE_DEVICE_TABLE(of, exynos_vts_slif_of_match);

static struct platform_driver exynos_vts_slif_driver = {
	.probe = exynos_vts_slif_probe,
	.remove = exynos_vts_slif_remove,
	.driver = {
		.name = "exynos-vts-slif",
		.of_match_table = exynos_vts_slif_of_match,
	},
};
module_platform_driver(exynos_vts_slif_driver);

MODULE_DESCRIPTION("Samsung Exynos2400 VTS Serial-LIF DMIC capture driver");
MODULE_LICENSE("GPL");

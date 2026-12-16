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
#include <linux/spinlock.h>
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

#define SLIF_CTRL_MASTER_ON		0x101
#define SLIF_CHANNEL_MAP_STOCK		0x73516420
#define SLIF_INIT_MUTE_MS		150

#define DMIC_AUD_ENABLE_ON		0xa0030000
#define DMIC_AUD_CTRL_BASE		0x080300ccU
#define DMIC_AUD_HPF_EN_BIT		BIT(31)
#define DMIC_AUD_GAIN_SHIFT		21
#define DMIC_AUD_GAIN_MASK		0x3f
#define DMIC_AUD_GAIN_MAX		38
#define DMIC_AUD_GAIN_DEFAULT		38
#define DMIC_AUD_GAIN_MODE_DEFAULT	0x0000
#define DMIC_AUD_MAX_SCALE_DEFAULT	0x85

#define VTS_DMIC_IF_ENABLE_ON		0xa003c000

struct exynos_vts_slif {
	struct device *dev;
	void __iomem *slif;
	void __iomem *vts_sfr;
	void __iomem *vts_dmic_if[2];
	void __iomem *dmic[3];
	void __iomem *sysreg_aud;
	struct regmap *pmu;
	struct regulator *micbias;
	struct clk_bulk_data *clks;
	int num_clks;
	struct clk *slif_bclk;
	struct clk *dmic_if_clk;
	struct clk *dmic_if_div2;
	spinlock_t lock;
	struct delayed_work unmute_work;
	bool running;
	u32 dmic_gain;
	u32 dmic_gain_mode;
	bool hpf_en;
	unsigned int tdm_slots;
	unsigned int tdm_slot_width;
};

static u32 vts_slif_dmic_ctrl_val(const struct exynos_vts_slif *priv)
{
	return DMIC_AUD_CTRL_BASE |
	       (priv->hpf_en ? DMIC_AUD_HPF_EN_BIT : 0) |
	       ((priv->dmic_gain & DMIC_AUD_GAIN_MASK) << DMIC_AUD_GAIN_SHIFT);
}

static void vts_slif_write_dmic_reg(struct exynos_vts_slif *priv,
				    unsigned int off, u32 val)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(priv->dmic); i++) {
		if (priv->dmic[i])
			writel(val, priv->dmic[i] + off);
	}
}

static void vts_slif_write_dmic_cfg(struct exynos_vts_slif *priv)
{
	vts_slif_write_dmic_reg(priv, 4, vts_slif_dmic_ctrl_val(priv));
	vts_slif_write_dmic_reg(priv, 8, priv->dmic_gain_mode);
	vts_slif_write_dmic_reg(priv, 0x10, DMIC_AUD_MAX_SCALE_DEFAULT);
}

static void vts_slif_unmute_work(struct work_struct *work)
{
	struct exynos_vts_slif *priv =
		container_of(work, struct exynos_vts_slif, unmute_work.work);
	unsigned long flags;

	spin_lock_irqsave(&priv->lock, flags);
	if (priv->running)
		writel(0x7, priv->slif + SLIF_INPUT_EN);
	spin_unlock_irqrestore(&priv->lock, flags);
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
		writel(7, priv->sysreg_aud);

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
			writel(VTS_DMIC_IF_ENABLE_ON, priv->vts_dmic_if[i]);
		}
	}

	writel(SLIF_CHANNEL_MAP_STOCK, priv->slif + SLIF_CHANNEL_MAP);

	pinctrl_pm_select_idle_state(priv->dev);
	pinctrl_pm_select_default_state(priv->dev);

	/* Enable DMIC_AUD early so micbias, PDM decimators, and HPF settle. */
	vts_slif_write_dmic_cfg(priv);
	vts_slif_write_dmic_reg(priv, 0, DMIC_AUD_ENABLE_ON);

	return 0;
}

static void vts_slif_shutdown(struct snd_pcm_substream *substream,
			      struct snd_soc_dai *dai)
{
	struct exynos_vts_slif *priv = snd_soc_dai_get_drvdata(dai);

	cancel_delayed_work_sync(&priv->unmute_work);
	vts_slif_write_dmic_reg(priv, 0, 0);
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
	unsigned long flags;

	switch (cmd) {
	case SNDRV_PCM_TRIGGER_START:
	case SNDRV_PCM_TRIGGER_RESUME:
	case SNDRV_PCM_TRIGGER_PAUSE_RELEASE:
		spin_lock_irqsave(&priv->lock, flags);
		writel(0x111, priv->slif + SLIF_CONFIG_DONE);
		vts_slif_write_dmic_cfg(priv);
		vts_slif_write_dmic_reg(priv, 0, DMIC_AUD_ENABLE_ON);
		writel(0, priv->slif + SLIF_INPUT_EN);
		writel(SLIF_CTRL_MASTER_ON, priv->slif + SLIF_CTRL);
		priv->running = true;
		spin_unlock_irqrestore(&priv->lock, flags);
		schedule_delayed_work(&priv->unmute_work,
				      msecs_to_jiffies(SLIF_INIT_MUTE_MS));
		return 0;
	case SNDRV_PCM_TRIGGER_STOP:
	case SNDRV_PCM_TRIGGER_SUSPEND:
	case SNDRV_PCM_TRIGGER_PAUSE_PUSH:
		spin_lock_irqsave(&priv->lock, flags);
		priv->running = false;
		writel(0, priv->slif + SLIF_CTRL);
		writel(0, priv->slif + SLIF_INPUT_EN);
		writel(0, priv->slif + SLIF_CONFIG_DONE);
		spin_unlock_irqrestore(&priv->lock, flags);
		cancel_delayed_work(&priv->unmute_work);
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

static struct exynos_vts_slif *
vts_slif_from_kcontrol(struct snd_kcontrol *kcontrol)
{
	struct snd_soc_component *comp = snd_kcontrol_chip(kcontrol);

	return snd_soc_component_get_drvdata(comp);
}

static int vts_slif_dmic_gain_get(struct snd_kcontrol *kcontrol,
				  struct snd_ctl_elem_value *ucontrol)
{
	struct exynos_vts_slif *priv = vts_slif_from_kcontrol(kcontrol);

	ucontrol->value.integer.value[0] = priv->dmic_gain;
	return 0;
}

static int vts_slif_dmic_gain_put(struct snd_kcontrol *kcontrol,
				  struct snd_ctl_elem_value *ucontrol)
{
	struct exynos_vts_slif *priv = vts_slif_from_kcontrol(kcontrol);
	unsigned long flags;
	u32 val = min_t(u32, ucontrol->value.integer.value[0], DMIC_AUD_GAIN_MAX);

	if (priv->dmic_gain == val)
		return 0;

	spin_lock_irqsave(&priv->lock, flags);
	priv->dmic_gain = val;
	if (priv->running)
		vts_slif_write_dmic_reg(priv, 4, vts_slif_dmic_ctrl_val(priv));
	spin_unlock_irqrestore(&priv->lock, flags);
	return 1;
}

static int vts_slif_dmic_gain_mode_get(struct snd_kcontrol *kcontrol,
				       struct snd_ctl_elem_value *ucontrol)
{
	struct exynos_vts_slif *priv = vts_slif_from_kcontrol(kcontrol);

	ucontrol->value.integer.value[0] = priv->dmic_gain_mode;
	return 0;
}

static int vts_slif_dmic_gain_mode_put(struct snd_kcontrol *kcontrol,
				       struct snd_ctl_elem_value *ucontrol)
{
	struct exynos_vts_slif *priv = vts_slif_from_kcontrol(kcontrol);
	unsigned long flags;
	u32 val = min_t(u32, ucontrol->value.integer.value[0], 0xffff);

	if (priv->dmic_gain_mode == val)
		return 0;

	spin_lock_irqsave(&priv->lock, flags);
	priv->dmic_gain_mode = val;
	if (priv->running)
		vts_slif_write_dmic_reg(priv, 8, priv->dmic_gain_mode);
	spin_unlock_irqrestore(&priv->lock, flags);
	return 1;
}

static int vts_slif_hpf_en_get(struct snd_kcontrol *kcontrol,
			       struct snd_ctl_elem_value *ucontrol)
{
	struct exynos_vts_slif *priv = vts_slif_from_kcontrol(kcontrol);

	ucontrol->value.integer.value[0] = priv->hpf_en;
	return 0;
}

static int vts_slif_hpf_en_put(struct snd_kcontrol *kcontrol,
			       struct snd_ctl_elem_value *ucontrol)
{
	struct exynos_vts_slif *priv = vts_slif_from_kcontrol(kcontrol);
	unsigned long flags;
	bool val = !!ucontrol->value.integer.value[0];

	if (priv->hpf_en == val)
		return 0;

	spin_lock_irqsave(&priv->lock, flags);
	priv->hpf_en = val;
	if (priv->running)
		vts_slif_write_dmic_reg(priv, 4, vts_slif_dmic_ctrl_val(priv));
	spin_unlock_irqrestore(&priv->lock, flags);
	return 1;
}

static const struct snd_kcontrol_new vts_slif_controls[] = {
	SOC_SINGLE_EXT("VTS DMIC Gain", 0, 0, DMIC_AUD_GAIN_MAX, 0,
		       vts_slif_dmic_gain_get, vts_slif_dmic_gain_put),
	SOC_SINGLE_EXT("VTS DMIC Gain Mode", 0, 0, 0xffff, 0,
		       vts_slif_dmic_gain_mode_get, vts_slif_dmic_gain_mode_put),
	SOC_SINGLE_EXT("VTS DMIC HPF Enable", 0, 0, 1, 0,
		       vts_slif_hpf_en_get, vts_slif_hpf_en_put),
};

static const struct snd_soc_component_driver vts_slif_component = {
	.name		= "exynos-vts-slif",
	.controls	= vts_slif_controls,
	.num_controls	= ARRAY_SIZE(vts_slif_controls),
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

	spin_lock_init(&priv->lock);
	INIT_DELAYED_WORK(&priv->unmute_work, vts_slif_unmute_work);
	priv->dmic_gain = DMIC_AUD_GAIN_DEFAULT;
	priv->dmic_gain_mode = DMIC_AUD_GAIN_MODE_DEFAULT;
	priv->hpf_en = true;

	platform_set_drvdata(pdev, priv);
	pm_runtime_enable(dev);
	pm_runtime_get_sync(dev);

	ret = devm_snd_soc_register_component(dev, &vts_slif_component,
					      &vts_slif_dai, 1);
	if (ret) {
		cancel_delayed_work_sync(&priv->unmute_work);
		pm_runtime_put_sync(dev);
		pm_runtime_disable(dev);
	}

	return ret;
}

static void exynos_vts_slif_remove(struct platform_device *pdev)
{
	struct exynos_vts_slif *priv = platform_get_drvdata(pdev);

	cancel_delayed_work_sync(&priv->unmute_work);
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

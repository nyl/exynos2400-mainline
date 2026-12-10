// SPDX-License-Identifier: GPL-2.0
/*
 * ASoC PCM and UAIF driver for the Samsung Exynos2400 ABOX audio DSP.
 *
 * Copyright (c) 2026 Nitescu Ion Laurentiu <me@nyl.ro>
 */

#include <linux/clk.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/remoteproc.h>
#include <linux/remoteproc/exynos_abox.h>
#include <linux/spinlock.h>
#include <sound/pcm.h>
#include <sound/pcm_params.h>
#include <sound/soc.h>

#define ABOX_UAIF_CTRL0		0x00
#define ABOX_UAIF_CTRL1		0x04
#define ABOX_UAIF_SPK_VOL	0x0c

#define ABOX_UAIF_SPK_EN	BIT(0)
#define ABOX_UAIF_MODE_DSPA	BIT(22)

struct exynos_abox_audio {
	struct device *dev;
	struct rproc *rproc;
	struct clk *bclk;
	void __iomem *uaif_base;

	void __iomem *buf_virt;
	u32 buf_iova;
	size_t buf_size;

	struct snd_pcm_substream *substream;
	u32 hw_ptr;
	bool rproc_booted;

	spinlock_t lock;
	struct abox_ipc_msg tx_msg;
};

static const struct snd_pcm_hardware abox_pcm_hardware = {
	.info			= SNDRV_PCM_INFO_INTERLEAVED |
				  SNDRV_PCM_INFO_BLOCK_TRANSFER |
				  SNDRV_PCM_INFO_MMAP |
				  SNDRV_PCM_INFO_MMAP_VALID,
	.formats		= SNDRV_PCM_FMTBIT_S16_LE |
				  SNDRV_PCM_FMTBIT_S24_LE |
				  SNDRV_PCM_FMTBIT_S32_LE,
	.rates			= SNDRV_PCM_RATE_48000 | SNDRV_PCM_RATE_44100,
	.rate_min		= 44100,
	.rate_max		= 48000,
	.channels_min		= 2,
	.channels_max		= 2,
	.buffer_bytes_max	= SZ_1M,
	.period_bytes_min	= 128,
	.period_bytes_max	= SZ_256K,
	.periods_min		= 2,
	.periods_max		= 128,
};

static int abox_send_pcm_msg(struct exynos_abox_audio *priv,
			     enum abox_pcm_msg msgtype,
			     u32 p1, u32 p2, u32 p3, u32 p4)
{
	unsigned long flags;
	int ret;

	spin_lock_irqsave(&priv->lock, flags);
	memset(&priv->tx_msg, 0, sizeof(priv->tx_msg));
	priv->tx_msg.ipcid = ABOX_IPC_PCMPLAYBACK;
	priv->tx_msg.task_id = 0;
	priv->tx_msg.pcm.msgtype = msgtype;
	priv->tx_msg.pcm.pcm_id = 0;
	priv->tx_msg.pcm.param1 = p1;
	priv->tx_msg.pcm.param2 = p2;
	priv->tx_msg.pcm.param3 = p3;
	priv->tx_msg.pcm.param4 = p4;
	ret = abox_ipc_send(priv->rproc, &priv->tx_msg, sizeof(priv->tx_msg));
	spin_unlock_irqrestore(&priv->lock, flags);

	return ret;
}

static void abox_pcm_ipc_handler(void *data, const struct abox_ipc_msg *msg,
				 size_t size)
{
	struct exynos_abox_audio *priv = data;

	if (msg->task_id != 0)
		return;

	if (msg->pcm.msgtype == ABOX_PCM_POINTER && priv->substream) {
		priv->hw_ptr = msg->pcm.param1;
		snd_pcm_period_elapsed(priv->substream);
	}
}

static int abox_pcm_open(struct snd_soc_component *component,
			 struct snd_pcm_substream *substream)
{
	struct exynos_abox_audio *priv = snd_soc_component_get_drvdata(component);
	struct snd_pcm_runtime *runtime = substream->runtime;
	int ret;

	if (!priv->rproc_booted) {
		ret = rproc_boot(priv->rproc);
		if (ret)
			return ret;
		priv->rproc_booted = true;
	}

	priv->buf_virt = abox_get_dram_buf(priv->rproc, &priv->buf_iova,
					   &priv->buf_size);
	if (!priv->buf_virt)
		return -ENOMEM;

	snd_soc_set_runtime_hwparams(substream, &abox_pcm_hardware);
	runtime->dma_area = (void __force *)priv->buf_virt;
	runtime->dma_addr = priv->buf_iova;
	runtime->dma_bytes = priv->buf_size;

	priv->substream = substream;
	priv->hw_ptr = 0;

	return abox_send_pcm_msg(priv, ABOX_PCM_OPEN, 0, 0, 0, 0);
}

static int abox_pcm_close(struct snd_soc_component *component,
			  struct snd_pcm_substream *substream)
{
	struct exynos_abox_audio *priv = snd_soc_component_get_drvdata(component);

	abox_send_pcm_msg(priv, ABOX_PCM_CLOSE, 0, 0, 0, 0);
	priv->substream = NULL;

	return 0;
}

static int abox_pcm_hw_params(struct snd_soc_component *component,
			      struct snd_pcm_substream *substream,
			      struct snd_pcm_hw_params *params)
{
	struct exynos_abox_audio *priv = snd_soc_component_get_drvdata(component);
	u32 width = snd_pcm_format_width(params_format(params));
	u32 channels = params_channels(params);
	u32 rate = params_rate(params);
	int ret;

	ret = abox_send_pcm_msg(priv, ABOX_PCM_CONFIG, priv->buf_iova,
				params_buffer_bytes(params),
				params_period_bytes(params), 0);
	if (ret)
		return ret;

	return abox_send_pcm_msg(priv, ABOX_PCM_HW_PARAMS, rate, width,
				 channels, width == 32 ? 1 : 0);
}

static int abox_pcm_prepare(struct snd_soc_component *component,
			    struct snd_pcm_substream *substream)
{
	struct exynos_abox_audio *priv = snd_soc_component_get_drvdata(component);

	priv->hw_ptr = 0;
	return abox_send_pcm_msg(priv, ABOX_PCM_PREPARE, 0, 0, 0, 0);
}

static int abox_pcm_trigger(struct snd_soc_component *component,
			    struct snd_pcm_substream *substream, int cmd)
{
	struct exynos_abox_audio *priv = snd_soc_component_get_drvdata(component);

	switch (cmd) {
	case SNDRV_PCM_TRIGGER_START:
	case SNDRV_PCM_TRIGGER_RESUME:
	case SNDRV_PCM_TRIGGER_PAUSE_RELEASE:
		return abox_send_pcm_msg(priv, ABOX_PCM_TRIGGER, 1, 0, 0, 0);
	case SNDRV_PCM_TRIGGER_STOP:
	case SNDRV_PCM_TRIGGER_SUSPEND:
	case SNDRV_PCM_TRIGGER_PAUSE_PUSH:
		return abox_send_pcm_msg(priv, ABOX_PCM_TRIGGER, 0, 0, 0, 0);
	default:
		return -EINVAL;
	}
}

static snd_pcm_uframes_t abox_pcm_pointer(struct snd_soc_component *component,
					  struct snd_pcm_substream *substream)
{
	struct exynos_abox_audio *priv = snd_soc_component_get_drvdata(component);

	return bytes_to_frames(substream->runtime, priv->hw_ptr);
}

static int abox_uaif_set_fmt(struct snd_soc_dai *dai, unsigned int fmt)
{
	struct exynos_abox_audio *priv = snd_soc_dai_get_drvdata(dai);
	u32 val = readl(priv->uaif_base + ABOX_UAIF_CTRL1);

	switch (fmt & SND_SOC_DAIFMT_FORMAT_MASK) {
	case SND_SOC_DAIFMT_I2S:
		val &= ~ABOX_UAIF_MODE_DSPA;
		break;
	case SND_SOC_DAIFMT_DSP_A:
		val |= ABOX_UAIF_MODE_DSPA;
		break;
	default:
		return -EINVAL;
	}

	writel(val, priv->uaif_base + ABOX_UAIF_CTRL1);
	return 0;
}

static int abox_uaif_hw_params(struct snd_pcm_substream *substream,
			       struct snd_pcm_hw_params *params,
			       struct snd_soc_dai *dai)
{
	struct exynos_abox_audio *priv = snd_soc_dai_get_drvdata(dai);
	u32 width = snd_pcm_format_width(params_format(params));
	u32 channels = params_channels(params);
	u32 rate = params_rate(params);
	u32 val, sbit_max;
	int ret;

	ret = clk_prepare_enable(priv->bclk);
	if (ret)
		return ret;

	ret = clk_set_rate(priv->bclk, (unsigned long)rate * channels * width);
	if (ret)
		dev_warn(priv->dev, "failed to set bclk rate: %d\n", ret);

	sbit_max = width - 1;
	val = readl(priv->uaif_base + ABOX_UAIF_CTRL1);
	val &= 0xe0e3ffff;
	val &= ~GENMASK(17, 0);
	val |= (sbit_max & 0x3f);
	val |= ((sbit_max & 0x3f) << 6);
	val |= ((sbit_max & 0x3f) << 12);
	val |= (((channels - 1) & 0x7) << 18);
	val |= (((width / 8 - 1) & 0x3) << 27);
	val |= (((channels - 1) & 0x7) << 24);
	writel(val, priv->uaif_base + ABOX_UAIF_CTRL1);

	return 0;
}

static int abox_uaif_mute_stream(struct snd_soc_dai *dai, int mute, int direction)
{
	struct exynos_abox_audio *priv = snd_soc_dai_get_drvdata(dai);
	u32 val = readl(priv->uaif_base + ABOX_UAIF_CTRL0);

	if (mute) {
		val &= ~ABOX_UAIF_SPK_EN;
	} else {
		writel(0x800000, priv->uaif_base + ABOX_UAIF_SPK_VOL);
		val |= ABOX_UAIF_SPK_EN;
	}
	writel(val, priv->uaif_base + ABOX_UAIF_CTRL0);

	return 0;
}

static const struct snd_soc_dai_ops abox_uaif_dai_ops = {
	.set_fmt	= abox_uaif_set_fmt,
	.hw_params	= abox_uaif_hw_params,
	.mute_stream	= abox_uaif_mute_stream,
};

static struct snd_soc_dai_driver abox_uaif_dai = {
	.name = "abox-uaif3",
	.playback = {
		.stream_name	= "Playback",
		.channels_min	= 2,
		.channels_max	= 2,
		.rates		= SNDRV_PCM_RATE_48000 | SNDRV_PCM_RATE_44100,
		.formats	= SNDRV_PCM_FMTBIT_S16_LE |
				  SNDRV_PCM_FMTBIT_S24_LE |
				  SNDRV_PCM_FMTBIT_S32_LE,
	},
	.ops = &abox_uaif_dai_ops,
};

static const struct snd_soc_component_driver abox_component = {
	.name		= "exynos-abox-audio",
	.open		= abox_pcm_open,
	.close		= abox_pcm_close,
	.hw_params	= abox_pcm_hw_params,
	.prepare	= abox_pcm_prepare,
	.trigger	= abox_pcm_trigger,
	.pointer	= abox_pcm_pointer,
};

static int exynos_abox_audio_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct device_node *rproc_np;
	struct exynos_abox_audio *priv;
	int ret;

	priv = devm_kzalloc(dev, sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;

	priv->dev = dev;
	spin_lock_init(&priv->lock);

	rproc_np = of_parse_phandle(dev->of_node, "samsung,rproc", 0);
	if (!rproc_np)
		return -EINVAL;
	priv->rproc = rproc_get_by_phandle(rproc_np->phandle);
	of_node_put(rproc_np);
	if (!priv->rproc)
		return -EPROBE_DEFER;

	priv->uaif_base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(priv->uaif_base)) {
		rproc_put(priv->rproc);
		return PTR_ERR(priv->uaif_base);
	}

	priv->bclk = devm_clk_get(dev, "bclk");
	if (IS_ERR(priv->bclk)) {
		rproc_put(priv->rproc);
		return PTR_ERR(priv->bclk);
	}

	ret = abox_ipc_register_handler(priv->rproc, ABOX_IPC_PCMPLAYBACK,
					abox_pcm_ipc_handler, priv);
	if (ret) {
		rproc_put(priv->rproc);
		return ret;
	}

	platform_set_drvdata(pdev, priv);

	ret = devm_snd_soc_register_component(dev, &abox_component,
					      &abox_uaif_dai, 1);
	if (ret) {
		abox_ipc_unregister_handler(priv->rproc, ABOX_IPC_PCMPLAYBACK,
					    abox_pcm_ipc_handler);
		rproc_put(priv->rproc);
		return ret;
	}

	return 0;
}

static void exynos_abox_audio_remove(struct platform_device *pdev)
{
	struct exynos_abox_audio *priv = platform_get_drvdata(pdev);

	abox_ipc_unregister_handler(priv->rproc, ABOX_IPC_PCMPLAYBACK,
				    abox_pcm_ipc_handler);
	if (priv->rproc_booted)
		rproc_shutdown(priv->rproc);
	rproc_put(priv->rproc);
}

static const struct of_device_id exynos_abox_audio_of_match[] = {
	{ .compatible = "samsung,exynos2400-abox-uaif" },
	{ }
};
MODULE_DEVICE_TABLE(of, exynos_abox_audio_of_match);

static struct platform_driver exynos_abox_audio_driver = {
	.probe = exynos_abox_audio_probe,
	.remove = exynos_abox_audio_remove,
	.driver = {
		.name = "exynos-abox-audio",
		.of_match_table = exynos_abox_audio_of_match,
	},
};
module_platform_driver(exynos_abox_audio_driver);

MODULE_AUTHOR("Nitescu Ion Laurentiu <me@nyl.ro>");
MODULE_DESCRIPTION("Samsung Exynos2400 ABOX ASoC PCM/UAIF driver");
MODULE_LICENSE("GPL");

// SPDX-License-Identifier: GPL-2.0
/*
 * Digital audio interface (UAIF) of the Samsung Exynos2400 ABOX audio block.
 *
 * Copyright (c) 2026 Nitescu Ion Laurentiu <me@nyl.ro>
 */

#include <linux/bitfield.h>
#include <linux/regmap.h>
#include <sound/pcm.h>
#include <sound/pcm_params.h>
#include <sound/soc.h>

#include "abox.h"
#include "abox-reg.h"

/* Format of the samples that the mixers of the SPUS work with */
static unsigned int abox_sample_format(unsigned int width, unsigned int channels)
{
	return ((width / 8 - 1) << 3) | (channels - 1);
}

static int abox_uaif_set_fmt(struct snd_soc_dai *dai, unsigned int fmt)
{
	struct abox *abox = snd_soc_dai_get_drvdata(dai);
	unsigned int uaif = ABOX_UAIF_BASE(dai->driver->id);
	u32 ctrl0 = 0, ctrl1 = 0;

	switch (fmt & SND_SOC_DAIFMT_CLOCK_PROVIDER_MASK) {
	case SND_SOC_DAIFMT_BP_FP:
		ctrl0 |= ABOX_UAIF_CTRL0_MODE;
		break;
	case SND_SOC_DAIFMT_BC_FC:
		break;
	default:
		return -EINVAL;
	}

	switch (fmt & SND_SOC_DAIFMT_FORMAT_MASK) {
	case SND_SOC_DAIFMT_I2S:
		break;
	case SND_SOC_DAIFMT_DSP_A:
		ctrl1 |= ABOX_UAIF_CTRL1_WS_MODE;
		break;
	default:
		return -EINVAL;
	}

	/* The polarity of the bit clock is inverted in the register */
	switch (fmt & SND_SOC_DAIFMT_INV_MASK) {
	case SND_SOC_DAIFMT_NB_NF:
		ctrl1 |= ABOX_UAIF_CTRL1_BCLK_POLARITY;
		break;
	case SND_SOC_DAIFMT_NB_IF:
		ctrl1 |= ABOX_UAIF_CTRL1_BCLK_POLARITY | ABOX_UAIF_CTRL1_WS_POLAR;
		break;
	case SND_SOC_DAIFMT_IB_NF:
		break;
	case SND_SOC_DAIFMT_IB_IF:
		ctrl1 |= ABOX_UAIF_CTRL1_WS_POLAR;
		break;
	default:
		return -EINVAL;
	}

	regmap_update_bits(abox->regmap, uaif + ABOX_UAIF_CTRL0,
			   ABOX_UAIF_CTRL0_MODE, ctrl0);
	regmap_update_bits(abox->regmap, uaif + ABOX_UAIF_CTRL1,
			   ABOX_UAIF_CTRL1_WS_MODE | ABOX_UAIF_CTRL1_BCLK_POLARITY |
			   ABOX_UAIF_CTRL1_WS_POLAR, ctrl1);
	if (dai->driver->id == 6)
		regmap_update_bits(abox->regmap, uaif + ABOX_UAIF_CTRL2,
				   ABOX_UAIF_CTRL2_REAL_I2S,
				   ABOX_UAIF_CTRL2_REAL_I2S);

	return 0;
}

static struct clk *abox_uaif_bclk(struct abox *abox, int stream)
{
	if (stream == SNDRV_PCM_STREAM_CAPTURE && abox->bclk_cap)
		return abox->bclk_cap;
	return abox->bclk;
}

static int abox_uaif_startup(struct snd_pcm_substream *substream,
			     struct snd_soc_dai *dai)
{
	struct abox *abox = snd_soc_dai_get_drvdata(dai);

	return clk_prepare_enable(abox_uaif_bclk(abox, substream->stream));
}

static void abox_uaif_shutdown(struct snd_pcm_substream *substream,
			       struct snd_soc_dai *dai)
{
	struct abox *abox = snd_soc_dai_get_drvdata(dai);

	clk_disable_unprepare(abox_uaif_bclk(abox, substream->stream));
}

static int abox_uaif_set_tdm_slot(struct snd_soc_dai *dai, unsigned int tx_mask,
				  unsigned int rx_mask, int slots,
				  int slot_width)
{
	struct abox *abox = snd_soc_dai_get_drvdata(dai);

	if (dai->driver->id < ARRAY_SIZE(abox->tdm_slots)) {
		abox->tdm_slots[dai->driver->id] = slots;
		abox->tdm_slot_width[dai->driver->id] = slot_width;
	}
	return 0;
}

static int abox_uaif_hw_params(struct snd_pcm_substream *substream,
			       struct snd_pcm_hw_params *params,
			       struct snd_soc_dai *dai)
{
	struct abox *abox = snd_soc_dai_get_drvdata(dai);
	const struct abox_path *path = abox->path;
	unsigned int id = dai->driver->id;
	unsigned int uaif = ABOX_UAIF_BASE(id);
	unsigned int width = params_physical_width(params);
	unsigned int channels = params_channels(params);
	unsigned int slots = (id < ARRAY_SIZE(abox->tdm_slots) && abox->tdm_slots[id]) ?
			     abox->tdm_slots[id] : channels;
	unsigned int slot_width = (id < ARRAY_SIZE(abox->tdm_slot_width) && abox->tdm_slot_width[id]) ?
				  abox->tdm_slot_width[id] : width;
	unsigned int format = abox_sample_format(width, channels);
	u32 ctrl1;
	int ret;

	ret = clk_set_rate(abox_uaif_bclk(abox, substream->stream),
			   (unsigned long)params_rate(params) * slots * slot_width);
	if (ret)
		return ret;

	ctrl1 = FIELD_PREP(ABOX_UAIF_CTRL1_FORMAT, format) |
		FIELD_PREP(ABOX_UAIF_CTRL1_SLOT_MAX, slots - 1) |
		FIELD_PREP(ABOX_UAIF_CTRL1_SBIT_MAX, slot_width - 1) |
		FIELD_PREP(ABOX_UAIF_CTRL1_VALID_STR, width - 1) |
		FIELD_PREP(ABOX_UAIF_CTRL1_VALID_END, width - 1);
	regmap_update_bits(abox->regmap, uaif + ABOX_UAIF_CTRL1,
			   ABOX_UAIF_CTRL1_FORMAT | ABOX_UAIF_CTRL1_SLOT_MAX |
			   ABOX_UAIF_CTRL1_SBIT_MAX | ABOX_UAIF_CTRL1_VALID_STR |
			   ABOX_UAIF_CTRL1_VALID_END, ctrl1);

	if (substream->stream == SNDRV_PCM_STREAM_CAPTURE) {
		regmap_update_bits(abox->regmap, ABOX_SPUM_CTRL_SIFM_CH_SEL0,
				   0xff << (8 * path->nsrc),
				   GENMASK(channels - 1, 0) << (8 * path->nsrc));
		regmap_update_bits(abox->regmap, ABOX_SPUM_CTRL_SIFM_CH_CTRL0,
				   ABOX_SIFM_CH_NUM_MASK(path->nsrc) |
				   ABOX_SIFM_CH_EN(path->nsrc),
				   ((channels - 1) << (8 * path->nsrc)) |
				   ABOX_SIFM_CH_EN(path->nsrc));

		ret = abox_send_config(abox, ABOX_CONFIG_NSRC_RATE(path->nsrc),
				       params_rate(params), 0);
		if (ret)
			return ret;

		ret = abox_send_config(abox, ABOX_CONFIG_SIFM_FORMAT(path->nsrc),
				       params_width(params), channels);
		if (ret)
			return ret;

		return abox_send_config(abox, ABOX_CONFIG_NSRC(path->nsrc), 15, 0);
	}

	/* Both the mixers of the SPUS work with this format */
	regmap_update_bits(abox->regmap, ABOX_SPUS_CTRL_MIXP_FORMAT,
			   ABOX_MIXP_FORMAT | ABOX_STMIX_FORMAT,
			   FIELD_PREP(ABOX_MIXP_FORMAT, format) |
			   FIELD_PREP(ABOX_STMIX_FORMAT, format));

	regmap_write(abox->regmap, ABOX_SPUS_CTRL_SIFS_CH_SEL0, GENMASK(channels - 1, 0));
	regmap_update_bits(abox->regmap, ABOX_SPUS_CTRL_SIFS_CH_CTRL0,
			   ABOX_SIFS_CH_NUM_MASK(path->sifs) | ABOX_SIFS_CH_EN(path->sifs),
			   ((channels - 1) << (8 * path->sifs)) |
			   ABOX_SIFS_CH_EN(path->sifs));

	ret = abox_send_config(abox, ABOX_CONFIG_SIFS_RATE(path->sifs),
			       params_rate(params), 0);
	if (ret)
		return ret;

	return abox_send_config(abox, ABOX_CONFIG_SIFS_FORMAT(path->sifs),
				params_width(params), channels);
}

static int abox_uaif_mute_stream(struct snd_soc_dai *dai, int mute, int direction)
{
	struct abox *abox = snd_soc_dai_get_drvdata(dai);
	unsigned int uaif = ABOX_UAIF_BASE(dai->driver->id);
	u32 bit = direction == SNDRV_PCM_STREAM_CAPTURE ?
		  ABOX_UAIF_CTRL0_MIC_ENABLE : ABOX_UAIF_CTRL0_SPK_ENABLE;

	if (!mute && direction == SNDRV_PCM_STREAM_PLAYBACK)
		regmap_write(abox->regmap, uaif + ABOX_UAIF_SPK_VOL_FACTOR,
			     ABOX_UAIF_SPK_VOL_UNITY);

	return regmap_update_bits(abox->regmap, uaif + ABOX_UAIF_CTRL0,
				  bit, mute ? 0 : bit);
}

const struct snd_soc_dai_ops abox_uaif_dai_ops = {
	.startup = abox_uaif_startup,
	.shutdown = abox_uaif_shutdown,
	.set_fmt = abox_uaif_set_fmt,
	.set_tdm_slot = abox_uaif_set_tdm_slot,
	.hw_params = abox_uaif_hw_params,
	.mute_stream = abox_uaif_mute_stream,
};

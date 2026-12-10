// SPDX-License-Identifier: GPL-2.0
/*
 * cs35l43.c - Cirrus Logic CS35L43 boosted Class D amplifier driver
 *
 * Playback over an I2S/TDM link, without the DSP.
 *
 * Copyright (c) 2026 Nitescu Ion Laurentiu <me@nyl.ro>
 */

#include <linux/bitfield.h>
#include <linux/bits.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/property.h>
#include <linux/regmap.h>
#include <linux/regulator/consumer.h>
#include <sound/pcm.h>
#include <sound/pcm_params.h>
#include <sound/soc.h>
#include <sound/soc-dapm.h>
#include <sound/tlv.h>

#define CS35L43_DEVID			0x00000000
#define CS35L43_REVID			0x00000004
#define CS35L43_TEST_KEY_CTRL		0x00000040
#define CS35L43_GLOBAL_ENABLES		0x00002014
#define CS35L43_BLOCK_ENABLES		0x00002018
#define CS35L43_REFCLK_INPUT		0x00002C04
#define CS35L43_GLOBAL_SAMPLE_RATE	0x00002C0C
#define CS35L43_FS_MON_0		0x00002D10
#define CS35L43_BST_IPK_CTL		0x00003808
#define CS35L43_BST_RSVD_1		0x00003850
#define CS35L43_ASP_ENABLES1		0x00004800
#define CS35L43_ASP_CONTROL1		0x00004804
#define CS35L43_ASP_CONTROL2		0x00004808
#define CS35L43_ASP_CONTROL3		0x0000480C
#define CS35L43_ASP_FRAME_CONTROL5	0x00004820
#define CS35L43_ASP_DATA_CONTROL5	0x00004840
#define CS35L43_DACPCM1_INPUT		0x00004C00
#define CS35L43_AMP_CTRL		0x00006000
#define CS35L43_AMP_GAIN		0x00006C04
#define CS35L43_TST_DAC_MSM_CONFIG	0x00007404

#define CS35L43_CHIP_ID			0x00035A42

#define CS35L43_TEST_KEY_UNLOCK1	0x00000055
#define CS35L43_TEST_KEY_UNLOCK2	0x000000AA
#define CS35L43_TEST_KEY_LOCK1		0x000000CC
#define CS35L43_TEST_KEY_LOCK2		0x00000033

#define CS35L43_GLOBAL_EN		BIT(0)
#define CS35L43_AMP_EN			BIT(0)

#define CS35L43_PLL_REFCLK_SEL		GENMASK(2, 0)
#define CS35L43_PLL_REFCLK_EN		BIT(4)
#define CS35L43_PLL_REFCLK_FREQ		GENMASK(10, 5)
#define CS35L43_PLL_OPEN_LOOP		BIT(11)
#define CS35L43_PLL_REFCLK_SEL_BCLK	0

#define CS35L43_GLOBAL_FS		GENMASK(4, 0)
#define CS35L43_FS1_START_WINDOW	GENMASK(11, 0)
#define CS35L43_FS2_START_WINDOW	GENMASK(23, 12)

#define CS35L43_BST_IPK			GENMASK(6, 0)

#define CS35L43_ASP_RX1_EN		BIT(16)
#define CS35L43_ASP_RX2_EN		BIT(17)
#define CS35L43_ASP_BCLK_FREQ		GENMASK(5, 0)
#define CS35L43_ASP_FSYNC_INV		BIT(2)
#define CS35L43_ASP_BCLK_INV		BIT(6)
#define CS35L43_ASP_FMT			GENMASK(10, 8)
#define CS35L43_ASP_TX_WIDTH		GENMASK(23, 16)
#define CS35L43_ASP_RX_WIDTH		GENMASK(31, 24)
#define CS35L43_ASP_FMT_DSP_A		0
#define CS35L43_ASP_FMT_I2S		2
#define CS35L43_ASP_DOUT_HIZ		GENMASK(1, 0)
#define CS35L43_ASP_RX1_SLOT		GENMASK(5, 0)
#define CS35L43_ASP_RX2_SLOT		GENMASK(13, 8)
#define CS35L43_ASP_RX_WL		GENMASK(5, 0)

#define CS35L43_INPUT_SRC_ASPRX1	0x08
#define CS35L43_INPUT_SRC_ASPRX2	0x09
#define CS35L43_INPUT_SRC_MASK		GENMASK(6, 0)

#define CS35L43_AMP_VOL_PCM		GENMASK(13, 3)
#define CS35L43_AMP_VOL_PCM_SHIFT	3
#define CS35L43_AMP_VOL_PCM_MUTE	0x4CF
#define CS35L43_AMP_GAIN_PCM_SHIFT	5

#define CS35L43_NUM_SUPPLIES		2

struct cs35l43 {
	struct device *dev;
	struct regmap *regmap;
	struct regulator_bulk_data supplies[CS35L43_NUM_SUPPLIES];
	struct gpio_desc *reset_gpio;
	unsigned int slot_width;
	unsigned int slot_count;
	unsigned int pcm_vol;
	bool muted;
};

static const char * const cs35l43_supply_names[CS35L43_NUM_SUPPLIES] = {
	"VA",
	"VP",
};

/* Register value of the PLL and ASP clock selection for each frequency. */
static const unsigned int cs35l43_clk_freqs[] = {
	32768, 8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000,
	88200, 96000, 128000, 176400, 192000, 256000, 352800, 384000, 512000,
	705600, 750000, 768000, 1000000, 1024000, 1200000, 1411200, 1500000,
	1536000, 2000000, 2048000, 2400000, 2822400, 3000000, 3072000, 3200000,
	4000000, 4096000, 4800000, 5644800, 6000000, 6144000, 6250000, 6400000,
	6500000, 6750000, 7526400, 8000000, 8192000, 9600000, 11289600,
	12000000, 12288000, 12500000, 12800000, 13000000, 13500000, 19200000,
	22579200, 24000000, 24576000, 25000000, 25600000, 26000000, 27000000,
};

struct cs35l43_fs_mon {
	unsigned int freq;
	unsigned int fs1;
	unsigned int fs2;
};

static const struct cs35l43_fs_mon cs35l43_fs_mon[] = {
	{ 705600, 154, 244 },
	{ 768000, 141, 224 },
	{ 1411200, 77, 125 },
	{ 1536000, 71, 115 },
	{ 2822400, 39, 65 },
	{ 3072000, 36, 60 },
	{ 5644800, 20, 35 },
};

struct cs35l43_fs {
	unsigned int rate;
	unsigned int cfg;
};

static const struct cs35l43_fs cs35l43_fs_rates[] = {
	{ 12000, 0x01 }, { 24000, 0x02 }, { 48000, 0x03 }, { 96000, 0x04 },
	{ 192000, 0x05 }, { 11025, 0x09 }, { 22050, 0x0A }, { 44100, 0x0B },
	{ 88200, 0x0C }, { 176400, 0x0D }, { 8000, 0x11 }, { 16000, 0x12 },
	{ 32000, 0x13 },
};

static const unsigned int cs35l43_rates[] = {
	8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000, 88200,
	96000, 176400, 192000,
};

static const struct snd_pcm_hw_constraint_list cs35l43_rate_constraints = {
	.count = ARRAY_SIZE(cs35l43_rates),
	.list = cs35l43_rates,
};

static const struct reg_sequence cs35l43_pup_patch[] = {
	{ CS35L43_TEST_KEY_CTRL, CS35L43_TEST_KEY_UNLOCK1 },
	{ CS35L43_TEST_KEY_CTRL, CS35L43_TEST_KEY_UNLOCK2 },
	{ 0x00002084, 0x000F1AA0 },
	{ CS35L43_TEST_KEY_CTRL, CS35L43_TEST_KEY_LOCK1 },
	{ CS35L43_TEST_KEY_CTRL, CS35L43_TEST_KEY_LOCK2 },
};

static const struct reg_sequence cs35l43_pdn_patch[] = {
	{ CS35L43_TEST_KEY_CTRL, CS35L43_TEST_KEY_UNLOCK1 },
	{ CS35L43_TEST_KEY_CTRL, CS35L43_TEST_KEY_UNLOCK2 },
	{ 0x00002084, 0x000F1AA3 },
	{ CS35L43_TEST_KEY_CTRL, CS35L43_TEST_KEY_LOCK1 },
	{ CS35L43_TEST_KEY_CTRL, CS35L43_TEST_KEY_LOCK2 },
};

static const struct reg_sequence cs35l43_errata_patch[] = {
	{ CS35L43_TEST_KEY_CTRL, CS35L43_TEST_KEY_UNLOCK1 },
	{ CS35L43_TEST_KEY_CTRL, CS35L43_TEST_KEY_UNLOCK2 },
	{ CS35L43_TST_DAC_MSM_CONFIG, 0x11330000 },
	{ CS35L43_BST_RSVD_1, 0x50000802 },
	{ CS35L43_TEST_KEY_CTRL, CS35L43_TEST_KEY_LOCK1 },
	{ CS35L43_TEST_KEY_CTRL, CS35L43_TEST_KEY_LOCK2 },
};

static int cs35l43_get_clk_cfg(unsigned int freq)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(cs35l43_clk_freqs); i++) {
		if (cs35l43_clk_freqs[i] == freq)
			return i;
	}

	return -EINVAL;
}

static int cs35l43_set_pll(struct cs35l43 *cs35l43, unsigned int bclk)
{
	unsigned int fs1 = 18, fs2 = 33;
	int cfg, i, ret;

	cfg = cs35l43_get_clk_cfg(bclk);
	if (cfg < 0)
		return dev_err_probe(cs35l43->dev, cfg, "Unsupported BCLK %u Hz\n", bclk);

	if (bclk <= 6000000) {
		for (i = 0; i < ARRAY_SIZE(cs35l43_fs_mon); i++) {
			if (cs35l43_fs_mon[i].freq == bclk) {
				fs1 = cs35l43_fs_mon[i].fs1;
				fs2 = cs35l43_fs_mon[i].fs2;
				break;
			}
		}
		if (i == ARRAY_SIZE(cs35l43_fs_mon))
			return dev_err_probe(cs35l43->dev, -EINVAL,
					     "No FS monitor window for %u Hz\n", bclk);
	}

	/* Reference clock change sequence of the datasheet. */
	ret = regmap_update_bits(cs35l43->regmap, CS35L43_REFCLK_INPUT,
				 CS35L43_PLL_OPEN_LOOP, CS35L43_PLL_OPEN_LOOP);
	if (ret)
		return ret;
	ret = regmap_update_bits(cs35l43->regmap, CS35L43_REFCLK_INPUT,
				 CS35L43_PLL_REFCLK_FREQ | CS35L43_PLL_REFCLK_EN |
				 CS35L43_PLL_REFCLK_SEL,
				 FIELD_PREP(CS35L43_PLL_REFCLK_FREQ, cfg) |
				 FIELD_PREP(CS35L43_PLL_REFCLK_SEL, CS35L43_PLL_REFCLK_SEL_BCLK));
	if (ret)
		return ret;
	ret = regmap_update_bits(cs35l43->regmap, CS35L43_REFCLK_INPUT,
				 CS35L43_PLL_OPEN_LOOP, 0);
	if (ret)
		return ret;
	ret = regmap_update_bits(cs35l43->regmap, CS35L43_REFCLK_INPUT,
				 CS35L43_PLL_REFCLK_EN, CS35L43_PLL_REFCLK_EN);
	if (ret)
		return ret;

	return regmap_write(cs35l43->regmap, CS35L43_FS_MON_0,
			    FIELD_PREP(CS35L43_FS1_START_WINDOW, fs1) |
			    FIELD_PREP(CS35L43_FS2_START_WINDOW, fs2));
}

static int cs35l43_main_amp_event(struct snd_soc_dapm_widget *w,
				  struct snd_kcontrol *kcontrol, int event)
{
	struct snd_soc_component *component = snd_soc_dapm_to_component(w->dapm);
	struct cs35l43 *cs35l43 = snd_soc_component_get_drvdata(component);
	int ret;

	switch (event) {
	case SND_SOC_DAPM_POST_PMU:
		ret = regmap_multi_reg_write(cs35l43->regmap, cs35l43_pup_patch,
					     ARRAY_SIZE(cs35l43_pup_patch));
		if (ret)
			return ret;
		ret = regmap_write(cs35l43->regmap, CS35L43_GLOBAL_ENABLES, CS35L43_GLOBAL_EN);
		if (ret)
			return ret;
		return regmap_update_bits(cs35l43->regmap, CS35L43_BLOCK_ENABLES,
					  CS35L43_AMP_EN, CS35L43_AMP_EN);
	case SND_SOC_DAPM_POST_PMD:
		ret = regmap_update_bits(cs35l43->regmap, CS35L43_BLOCK_ENABLES,
					 CS35L43_AMP_EN, 0);
		if (ret)
			return ret;
		ret = regmap_multi_reg_write(cs35l43->regmap, cs35l43_pdn_patch,
					     ARRAY_SIZE(cs35l43_pdn_patch));
		if (ret)
			return ret;
		usleep_range(1000, 1100);
		return regmap_write(cs35l43->regmap, CS35L43_GLOBAL_ENABLES, 0);
	default:
		return -EINVAL;
	}
}

static const char * const cs35l43_pcm_src_texts[] = { "ASPRX1", "ASPRX2" };
static const unsigned int cs35l43_pcm_src_values[] = {
	CS35L43_INPUT_SRC_ASPRX1, CS35L43_INPUT_SRC_ASPRX2,
};

static SOC_VALUE_ENUM_SINGLE_DECL(cs35l43_pcm_src_enum, CS35L43_DACPCM1_INPUT, 0,
				  CS35L43_INPUT_SRC_MASK, cs35l43_pcm_src_texts,
				  cs35l43_pcm_src_values);
static const struct snd_kcontrol_new cs35l43_pcm_src_mux =
	SOC_DAPM_ENUM("PCM Source", cs35l43_pcm_src_enum);

static const struct snd_soc_dapm_widget cs35l43_dapm_widgets[] = {
	SND_SOC_DAPM_OUTPUT("SPK"),

	SND_SOC_DAPM_AIF_IN("ASPRX1", NULL, 0, CS35L43_ASP_ENABLES1, 16, 0),
	SND_SOC_DAPM_AIF_IN("ASPRX2", NULL, 0, CS35L43_ASP_ENABLES1, 17, 0),

	SND_SOC_DAPM_MUX("PCM Source", SND_SOC_NOPM, 0, 0, &cs35l43_pcm_src_mux),
	SND_SOC_DAPM_OUT_DRV_E("Main AMP", SND_SOC_NOPM, 0, 0, NULL, 0,
			       cs35l43_main_amp_event,
			       SND_SOC_DAPM_POST_PMU | SND_SOC_DAPM_POST_PMD),
};

static const struct snd_soc_dapm_route cs35l43_audio_map[] = {
	{ "ASPRX1", NULL, "AMP Playback" },
	{ "ASPRX2", NULL, "AMP Playback" },

	{ "PCM Source", "ASPRX1", "ASPRX1" },
	{ "PCM Source", "ASPRX2", "ASPRX2" },

	{ "Main AMP", NULL, "PCM Source" },
	{ "SPK", NULL, "Main AMP" },
};

static const DECLARE_TLV_DB_SCALE(cs35l43_dig_vol_tlv, -10200, 25, 0);
static const DECLARE_TLV_DB_SCALE(cs35l43_amp_gain_tlv, 50, 100, 0);

static const struct snd_kcontrol_new cs35l43_controls[] = {
	SOC_SINGLE_SX_TLV("Digital PCM Volume", CS35L43_AMP_CTRL,
			  CS35L43_AMP_VOL_PCM_SHIFT, CS35L43_AMP_VOL_PCM_MUTE,
			  0x391, cs35l43_dig_vol_tlv),
	SOC_SINGLE_TLV("AMP PCM Gain", CS35L43_AMP_GAIN, CS35L43_AMP_GAIN_PCM_SHIFT,
		       20, 0, cs35l43_amp_gain_tlv),
};

static int cs35l43_set_dai_fmt(struct snd_soc_dai *dai, unsigned int fmt)
{
	struct cs35l43 *cs35l43 = snd_soc_component_get_drvdata(dai->component);
	unsigned int asp_fmt, val;

	if ((fmt & SND_SOC_DAIFMT_CLOCK_PROVIDER_MASK) != SND_SOC_DAIFMT_CBC_CFC)
		return -EINVAL;

	switch (fmt & SND_SOC_DAIFMT_FORMAT_MASK) {
	case SND_SOC_DAIFMT_DSP_A:
		asp_fmt = CS35L43_ASP_FMT_DSP_A;
		break;
	case SND_SOC_DAIFMT_I2S:
		asp_fmt = CS35L43_ASP_FMT_I2S;
		break;
	default:
		return -EINVAL;
	}

	val = FIELD_PREP(CS35L43_ASP_FMT, asp_fmt);

	switch (fmt & SND_SOC_DAIFMT_INV_MASK) {
	case SND_SOC_DAIFMT_NB_NF:
		break;
	case SND_SOC_DAIFMT_NB_IF:
		val |= CS35L43_ASP_FSYNC_INV;
		break;
	case SND_SOC_DAIFMT_IB_NF:
		val |= CS35L43_ASP_BCLK_INV;
		break;
	case SND_SOC_DAIFMT_IB_IF:
		val |= CS35L43_ASP_FSYNC_INV | CS35L43_ASP_BCLK_INV;
		break;
	default:
		return -EINVAL;
	}

	return regmap_update_bits(cs35l43->regmap, CS35L43_ASP_CONTROL2,
				  CS35L43_ASP_FMT | CS35L43_ASP_FSYNC_INV |
				  CS35L43_ASP_BCLK_INV, val);
}

static int cs35l43_set_tdm_slot(struct snd_soc_dai *dai, unsigned int tx_mask,
				unsigned int rx_mask, int slots, int slot_width)
{
	struct cs35l43 *cs35l43 = snd_soc_component_get_drvdata(dai->component);
	unsigned int slot1 = 0, slot2 = 1;

	cs35l43->slot_width = slot_width;
	cs35l43->slot_count = slots;

	if (rx_mask) {
		slot1 = __ffs(rx_mask);
		rx_mask &= ~BIT(slot1);
		/* A single slot feeds both inputs. */
		slot2 = rx_mask ? __ffs(rx_mask) : slot1;
	}

	return regmap_update_bits(cs35l43->regmap, CS35L43_ASP_FRAME_CONTROL5,
				  CS35L43_ASP_RX1_SLOT | CS35L43_ASP_RX2_SLOT,
				  FIELD_PREP(CS35L43_ASP_RX1_SLOT, slot1) |
				  FIELD_PREP(CS35L43_ASP_RX2_SLOT, slot2));
}

static int cs35l43_startup(struct snd_pcm_substream *substream, struct snd_soc_dai *dai)
{
	return snd_pcm_hw_constraint_list(substream->runtime, 0,
					  SNDRV_PCM_HW_PARAM_RATE,
					  &cs35l43_rate_constraints);
}

static int cs35l43_hw_params(struct snd_pcm_substream *substream,
			     struct snd_pcm_hw_params *params, struct snd_soc_dai *dai)
{
	struct cs35l43 *cs35l43 = snd_soc_component_get_drvdata(dai->component);
	unsigned int rate = params_rate(params);
	unsigned int width, bclk;
	int i, ret;

	for (i = 0; i < ARRAY_SIZE(cs35l43_fs_rates); i++) {
		if (cs35l43_fs_rates[i].rate == rate)
			break;
	}
	if (i == ARRAY_SIZE(cs35l43_fs_rates))
		return -EINVAL;

	width = cs35l43->slot_width ?: params_physical_width(params);
	bclk = snd_soc_tdm_params_to_bclk(params, cs35l43->slot_width,
					  cs35l43->slot_count, 2);

	ret = cs35l43_set_pll(cs35l43, bclk);
	if (ret)
		return ret;

	ret = regmap_update_bits(cs35l43->regmap, CS35L43_ASP_CONTROL1,
				 CS35L43_ASP_BCLK_FREQ,
				 FIELD_PREP(CS35L43_ASP_BCLK_FREQ, cs35l43_get_clk_cfg(bclk)));
	if (ret)
		return ret;

	ret = regmap_update_bits(cs35l43->regmap, CS35L43_GLOBAL_SAMPLE_RATE,
				 CS35L43_GLOBAL_FS, cs35l43_fs_rates[i].cfg);
	if (ret)
		return ret;

	ret = regmap_update_bits(cs35l43->regmap, CS35L43_ASP_CONTROL2,
				 CS35L43_ASP_RX_WIDTH, FIELD_PREP(CS35L43_ASP_RX_WIDTH, width));
	if (ret)
		return ret;

	return regmap_update_bits(cs35l43->regmap, CS35L43_ASP_DATA_CONTROL5,
				  CS35L43_ASP_RX_WL,
				  FIELD_PREP(CS35L43_ASP_RX_WL, params_width(params)));
}

static int cs35l43_mute_stream(struct snd_soc_dai *dai, int mute, int stream)
{
	struct cs35l43 *cs35l43 = snd_soc_component_get_drvdata(dai->component);
	unsigned int val;
	int ret;

	if (mute == cs35l43->muted)
		return 0;

	if (mute) {
		ret = regmap_read(cs35l43->regmap, CS35L43_AMP_CTRL, &val);
		if (ret)
			return ret;
		cs35l43->pcm_vol = FIELD_GET(CS35L43_AMP_VOL_PCM, val);
		val = CS35L43_AMP_VOL_PCM_MUTE;
	} else {
		val = cs35l43->pcm_vol;
	}

	ret = regmap_update_bits(cs35l43->regmap, CS35L43_AMP_CTRL, CS35L43_AMP_VOL_PCM,
				 FIELD_PREP(CS35L43_AMP_VOL_PCM, val));
	if (ret)
		return ret;

	cs35l43->muted = mute;

	return 0;
}

static const struct snd_soc_dai_ops cs35l43_dai_ops = {
	.startup = cs35l43_startup,
	.set_fmt = cs35l43_set_dai_fmt,
	.set_tdm_slot = cs35l43_set_tdm_slot,
	.hw_params = cs35l43_hw_params,
	.mute_stream = cs35l43_mute_stream,
	.no_capture_mute = 1,
};

static struct snd_soc_dai_driver cs35l43_dai = {
	.name = "cs35l43-pcm",
	.playback = {
		.stream_name = "AMP Playback",
		.channels_min = 1,
		.channels_max = 2,
		.rates = SNDRV_PCM_RATE_KNOT,
		.formats = SNDRV_PCM_FMTBIT_S16_LE | SNDRV_PCM_FMTBIT_S24_LE |
			   SNDRV_PCM_FMTBIT_S32_LE,
	},
	.ops = &cs35l43_dai_ops,
	.symmetric_rate = 1,
};

static const struct snd_soc_component_driver cs35l43_component = {
	.name = "cs35l43-codec",
	.dapm_widgets = cs35l43_dapm_widgets,
	.num_dapm_widgets = ARRAY_SIZE(cs35l43_dapm_widgets),
	.dapm_routes = cs35l43_audio_map,
	.num_dapm_routes = ARRAY_SIZE(cs35l43_audio_map),
	.controls = cs35l43_controls,
	.num_controls = ARRAY_SIZE(cs35l43_controls),
	.idle_bias_on = 0,
};

static const struct regmap_config cs35l43_regmap_config = {
	.reg_bits = 32,
	.val_bits = 32,
	.reg_format_endian = REGMAP_ENDIAN_BIG,
	.val_format_endian = REGMAP_ENDIAN_BIG,
	.max_register = 0x02BC1000,
	.cache_type = REGCACHE_NONE,
};

static int cs35l43_apply_properties(struct cs35l43 *cs35l43)
{
	u32 val;
	int ret;

	if (!device_property_read_u32(cs35l43->dev, "cirrus,boost-peak-milliamp", &val)) {
		if (val < 1600 || val > 4500)
			return dev_err_probe(cs35l43->dev, -EINVAL,
					     "Invalid boost peak current %u mA\n", val);

		ret = regmap_update_bits(cs35l43->regmap, CS35L43_BST_IPK_CTL, CS35L43_BST_IPK,
					 (val - 1600) / 50 + 0x10);
		if (ret)
			return ret;
	}

	if (!device_property_read_u32(cs35l43->dev, "cirrus,asp-sdout-hiz-ctrl", &val)) {
		if (val > 3)
			return dev_err_probe(cs35l43->dev, -EINVAL,
					     "Invalid SDOUT Hi-Z control %u\n", val);

		ret = regmap_update_bits(cs35l43->regmap, CS35L43_ASP_CONTROL3,
					 CS35L43_ASP_DOUT_HIZ,
					 FIELD_PREP(CS35L43_ASP_DOUT_HIZ, val));
		if (ret)
			return ret;
	}

	return 0;
}

static void cs35l43_disable_supplies(void *data)
{
	struct cs35l43 *cs35l43 = data;

	regulator_bulk_disable(ARRAY_SIZE(cs35l43->supplies), cs35l43->supplies);
}

static int cs35l43_i2c_probe(struct i2c_client *i2c)
{
	struct device *dev = &i2c->dev;
	struct cs35l43 *cs35l43;
	unsigned int devid, revid;
	int i, ret;

	cs35l43 = devm_kzalloc(dev, sizeof(*cs35l43), GFP_KERNEL);
	if (!cs35l43)
		return -ENOMEM;

	cs35l43->dev = dev;
	cs35l43->muted = true;
	i2c_set_clientdata(i2c, cs35l43);

	cs35l43->regmap = devm_regmap_init_i2c(i2c, &cs35l43_regmap_config);
	if (IS_ERR(cs35l43->regmap))
		return dev_err_probe(dev, PTR_ERR(cs35l43->regmap), "Failed to init regmap\n");

	for (i = 0; i < ARRAY_SIZE(cs35l43->supplies); i++)
		cs35l43->supplies[i].supply = cs35l43_supply_names[i];

	ret = devm_regulator_bulk_get(dev, ARRAY_SIZE(cs35l43->supplies), cs35l43->supplies);
	if (ret)
		return dev_err_probe(dev, ret, "Failed to get the supplies\n");

	ret = regulator_bulk_enable(ARRAY_SIZE(cs35l43->supplies), cs35l43->supplies);
	if (ret)
		return dev_err_probe(dev, ret, "Failed to enable the supplies\n");

	ret = devm_add_action_or_reset(dev, cs35l43_disable_supplies, cs35l43);
	if (ret)
		return ret;

	cs35l43->reset_gpio = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(cs35l43->reset_gpio))
		return dev_err_probe(dev, PTR_ERR(cs35l43->reset_gpio),
				     "Failed to get the reset GPIO\n");

	/* Minimum reset pulse width, then the chip boots. */
	usleep_range(2000, 2100);
	gpiod_set_value_cansleep(cs35l43->reset_gpio, 0);
	usleep_range(2000, 2100);

	for (i = 0; i < 10; i++) {
		ret = regmap_read(cs35l43->regmap, CS35L43_DEVID, &devid);
		if (!ret)
			break;
		usleep_range(2000, 2100);
	}
	if (ret)
		return dev_err_probe(dev, ret, "Failed to read the device ID\n");

	if (devid != CS35L43_CHIP_ID)
		return dev_err_probe(dev, -ENODEV, "Unexpected device ID 0x%x\n", devid);

	ret = regmap_read(cs35l43->regmap, CS35L43_REVID, &revid);
	if (ret)
		return dev_err_probe(dev, ret, "Failed to read the revision ID\n");

	ret = regmap_multi_reg_write(cs35l43->regmap, cs35l43_errata_patch,
				     ARRAY_SIZE(cs35l43_errata_patch));
	if (ret)
		return dev_err_probe(dev, ret, "Failed to apply the errata patch\n");

	ret = cs35l43_apply_properties(cs35l43);
	if (ret)
		return ret;

	/* Take the PCM input from the first slot by default. */
	ret = regmap_update_bits(cs35l43->regmap, CS35L43_DACPCM1_INPUT,
				 CS35L43_INPUT_SRC_MASK, CS35L43_INPUT_SRC_ASPRX1);
	if (ret)
		return ret;

	ret = devm_snd_soc_register_component(dev, &cs35l43_component, &cs35l43_dai, 1);
	if (ret)
		return dev_err_probe(dev, ret, "Failed to register the component\n");

	dev_info(dev, "CS35L43 revision %02X\n", revid & 0xff);

	return 0;
}

static const struct of_device_id cs35l43_of_match[] = {
	{ .compatible = "cirrus,cs35l43" },
	{ }
};
MODULE_DEVICE_TABLE(of, cs35l43_of_match);

static const struct i2c_device_id cs35l43_i2c_id[] = {
	{ "cs35l43" },
	{ }
};
MODULE_DEVICE_TABLE(i2c, cs35l43_i2c_id);

static struct i2c_driver cs35l43_i2c_driver = {
	.driver = {
		.name = "cs35l43",
		.of_match_table = cs35l43_of_match,
	},
	.probe = cs35l43_i2c_probe,
	.id_table = cs35l43_i2c_id,
};
module_i2c_driver(cs35l43_i2c_driver);

MODULE_DESCRIPTION("ASoC CS35L43 driver");
MODULE_AUTHOR("Nitescu Ion Laurentiu <me@nyl.ro>");
MODULE_LICENSE("GPL");

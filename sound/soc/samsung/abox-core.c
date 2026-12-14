// SPDX-License-Identifier: GPL-2.0
/*
 * Core of the ASoC driver of the Samsung Exynos2400 ABOX audio block.
 *
 * The block mixes and routes the audio streams under the control of a
 * firmware that runs on a DSP, which is a remoteproc. The registers of the
 * block set up the units that the firmware does not drive on its own: the
 * clock gating, the banks of the SRAM of the units, the routing and the
 * digital audio interfaces.
 *
 * Copyright (c) 2026 Nitescu Ion Laurentiu <me@nyl.ro>
 */

#include <linux/bitfield.h>
#include <linux/clk.h>
#include <linux/dma-mapping.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/remoteproc.h>

#include "abox.h"
#include "abox-reg.h"

/* The amplifiers of the speakers are on UAIF3, the only path that is supported */
static const struct abox_path exynos2400_path = {
	.uaif = 3,
	.rdma = 5,
	.sifs = 0,
	.capture_uaif = 6,
	.wdma = 1,
	.nsrc = 1,
};

/* Banks of the SRAM of the units of the SPUS, in units of 16 words */
static const struct abox_sbank exynos2400_sbanks[] = {
	{ ABOX_SPUS_SBANK_MIXP, 0x008, 0x270 },
	{ ABOX_SPUS_SBANK_SIDETONE, 0x010, 0x278 },
	{ ABOX_SPUS_SBANK_STMIX, 0x008, 0x280 },
	{ ABOX_SPUS_SBANK_USG, 0x008, 0x290 },
	{ ABOX_SPUS_SBANK_BQF, 0x008, 0x298 },
	{ ABOX_SPUS_SBANK_DRC, 0x008, 0x2a0 },
	{ ABOX_SPUS_SBANK_DSG, 0x008, 0x2a8 },
};

static struct snd_soc_dai_driver exynos2400_dais[] = {
	{
		.name = "abox-uaif3",
		.id = 3,
		.playback = {
			.stream_name = "Playback",
			.channels_min = 2,
			.channels_max = 2,
			.rates = SNDRV_PCM_RATE_48000,
			.formats = SNDRV_PCM_FMTBIT_S16_LE,
		},
		.ops = &abox_uaif_dai_ops,
	},
	{
		.name = "abox-uaif6",
		.id = 6,
		.capture = {
			.stream_name = "Capture",
			.channels_min = 1,
			.channels_max = 4,
			.rates = SNDRV_PCM_RATE_48000,
			.formats = SNDRV_PCM_FMTBIT_S16_LE,
		},
		.ops = &abox_uaif_dai_ops,
	},
};

static const struct abox_variant exynos2400_variant = {
	.path = &exynos2400_path,
	.dai = exynos2400_dais,
	.num_dais = ARRAY_SIZE(exynos2400_dais),
	.uaif_clk = "uaif3",
	.sbanks = exynos2400_sbanks,
	.num_sbanks = ARRAY_SIZE(exynos2400_sbanks),
	.dyn_clock_off = { 0x6, 0x10000000, 0 },
	.qchannel_disable = GENMASK(25, 0),
};

static const struct regmap_range abox_regmap_ranges[] = {
	regmap_reg_range(0x0000, 0x0054),
	regmap_reg_range(ABOX_ROUTE_CTRL0, ABOX_ROUTE_CTRL_NSRC0),
	regmap_reg_range(0x0200, ABOX_SPUS_SBANK_DSG),
	regmap_reg_range(ABOX_SPUM_CTRL_FC(0), ABOX_SPUM_CTRL_SIFM_CH_SEL0),
	regmap_reg_range(ABOX_SPUM_SBANK_WDMA(0), 0x05d0),
	regmap_reg_range(ABOX_UAIF_BASE(0), ABOX_UAIF_BASE(6) + 0x1f),
	regmap_reg_range(ABOX_RDMA_BASE(0),
			 ABOX_RDMA_BASE(12) + ABOX_RDMA_STATUS_ADD),
	regmap_reg_range(ABOX_WDMA_BASE(0),
			 ABOX_WDMA_BASE(11) + ABOX_RDMA_STATUS_ADD),
	regmap_reg_range(ABOX_SIFSM_BASE, ABOX_SIFSM_BASE + ABOX_SIFSM_CTRL),
};

static const struct regmap_access_table abox_regmap_table = {
	.yes_ranges = abox_regmap_ranges,
	.n_yes_ranges = ARRAY_SIZE(abox_regmap_ranges),
};

static const struct regmap_config abox_regmap_config = {
	.reg_bits = 32,
	.val_bits = 32,
	.reg_stride = 4,
	.max_register = ABOX_MAX_REGISTER,
	.rd_table = &abox_regmap_table,
	.wr_table = &abox_regmap_table,
	.volatile_table = &abox_regmap_table,
	.cache_type = REGCACHE_NONE,
	.fast_io = true,
};

int abox_send_config(struct abox *abox, u32 msgtype, u32 param1, u32 param2)
{
	struct abox_ipc_msg msg = {
		.ipcid = ABOX_IPC_ABOX_CONFIG,
	};

	if (!abox->rproc || abox->use_direct_rdma)
		return 0;

	msg.system.msgtype = msgtype;
	msg.system.param1 = param1;
	msg.system.param2 = param2;

	return abox_ipc_send(abox->rproc, &msg, sizeof(msg));
}

void abox_init_hw(struct abox *abox)
{
	const struct abox_variant *variant = abox->variant;
	const struct abox_path *path = abox->path;
	int i;

	if (abox->hw_init)
		return;

	regmap_write(abox->regmap, ABOX_DYN_CLOCK_OFF0,
		     variant->dyn_clock_off[0]);
	regmap_write(abox->regmap, ABOX_DYN_CLOCK_OFF1,
		     variant->dyn_clock_off[1]);
	regmap_write(abox->regmap, ABOX_DYN_CLOCK_OFF2,
		     variant->dyn_clock_off[2]);
	regmap_write(abox->regmap, ABOX_QCHANNEL_DISABLE,
		     variant->qchannel_disable);

	regmap_write(abox->regmap, ABOX_SPUS_SBANK_RDMA(path->rdma),
		     FIELD_PREP(ABOX_SBANK_SIZE, 0x010) |
			     FIELD_PREP(ABOX_SBANK_STR, 0x050));
	for (i = 0; i < variant->num_sbanks; i++)
		regmap_write(abox->regmap, variant->sbanks[i].reg,
			     FIELD_PREP(ABOX_SBANK_SIZE,
					variant->sbanks[i].size) |
				     FIELD_PREP(ABOX_SBANK_STR,
						variant->sbanks[i].start));

	/* RDMA -> SIFS -> UAIF */
	regmap_update_bits(abox->regmap, ABOX_SPUS_CTRL_FC(path->rdma),
			   ABOX_FC_CHAIN_MASK(path->rdma),
			   ABOX_FC_OUT_SIFS(path->rdma, path->sifs));
	regmap_update_bits(abox->regmap, ABOX_ROUTE_CTRL0,
			   ABOX_ROUTE_UAIF_SPK_MASK(path->uaif),
			   ABOX_ROUTE_UAIF_SPK_SIFS(path->sifs)
				   << (8 * path->uaif));

	/* UAIF6 -> NSRC1 -> SIFM1 -> WDMA1 (SPUM_CTRL_FC bit 19 = 0 selects WDMA) */
	regmap_update_bits(abox->regmap, ABOX_ROUTE_CTRL_NSRC0,
			   ABOX_ROUTE_NSRC_MASK(path->nsrc),
			   15 << (8 * path->nsrc));
	regmap_write(abox->regmap, ABOX_SPUM_SBANK_WDMA(path->wdma),
		     FIELD_PREP(ABOX_SBANK_SIZE, 0x010) |
		     FIELD_PREP(ABOX_SBANK_STR, 0x010 * path->wdma));
	regmap_update_bits(abox->regmap, ABOX_SPUM_CTRL_FC(path->wdma),
			   ABOX_SPUM_FC_WDMA(path->wdma) | BIT(17), 0);

	regmap_write(abox->regmap, ABOX_SPUS_CTRL_SIFS_CNT0, 0);
	abox->hw_init = true;
}

int abox_start_dsp(struct abox *abox)
{
	int ret;

	if (abox->booted)
		return 0;

	ret = rproc_boot(abox->rproc);
	if (ret)
		return ret;

	abox->booted = true;
	abox_init_hw(abox);

	/* Meaning of the message as in the downstream driver, the effect is not known */
	return abox_ipc_send(
		abox->rproc,
		&(struct abox_ipc_msg){
			.ipcid = ABOX_IPC_SYSTEM,
			.system = { .msgtype = ABOX_SYSTEM_RECOVERY_ACTIVE,
				    .param1 = 1 },
		},
		sizeof(struct abox_ipc_msg));
}

static void abox_put_rproc(void *data)
{
	struct abox *abox = data;

	if (!abox->rproc)
		return;
	abox_pcm_unregister_ipc(abox);
	if (abox->booted)
		rproc_shutdown(abox->rproc);
	rproc_put(abox->rproc);
}

static int abox_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct device_node *rproc_np;
	struct abox *abox;
	void __iomem *base;
	int ret;

	abox = devm_kzalloc(dev, sizeof(*abox), GFP_KERNEL);
	if (!abox)
		return -ENOMEM;

	abox->dev = dev;
	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		return ret;

	abox->variant = of_device_get_match_data(dev);
	abox->path = abox->variant->path;
	spin_lock_init(&abox->lock);

	base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(base))
		return PTR_ERR(base);

	abox->regmap = devm_regmap_init_mmio(dev, base, &abox_regmap_config);
	if (IS_ERR(abox->regmap))
		return PTR_ERR(abox->regmap);

	abox->cnt = devm_clk_get_enabled(dev, "cnt");
	if (IS_ERR(abox->cnt))
		return dev_err_probe(dev, PTR_ERR(abox->cnt),
				     "failed to get the counter clock\n");

	abox->bclk = devm_clk_get(dev, abox->variant->uaif_clk);
	if (IS_ERR(abox->bclk))
		return dev_err_probe(dev, PTR_ERR(abox->bclk),
				     "failed to get the UAIF clock\n");

	abox->bclk_cap = devm_clk_get_optional(dev, "uaif6");
	if (IS_ERR(abox->bclk_cap))
		return dev_err_probe(dev, PTR_ERR(abox->bclk_cap),
				     "failed to get the UAIF6 clock\n");

	rproc_np = of_parse_phandle(dev->of_node, "samsung,rproc", 0);
	if (rproc_np) {
		abox->rproc = rproc_get_by_phandle(rproc_np->phandle);
		of_node_put(rproc_np);
		if (!abox->rproc)
			return dev_err_probe(dev, -EPROBE_DEFER,
					     "the DSP is not ready\n");
	}

	platform_set_drvdata(pdev, abox);

	if (abox->rproc) {
		ret = abox_pcm_register_ipc(abox);
		if (ret) {
			rproc_put(abox->rproc);
			return ret;
		}

		ret = devm_add_action_or_reset(dev, abox_put_rproc, abox);
		if (ret)
			return ret;
	}

	return devm_snd_soc_register_component(dev, &abox_pcm_component,
					       abox->variant->dai,
					       abox->variant->num_dais);
}

static const struct of_device_id abox_of_match[] = {
	{ .compatible = "samsung,exynos2400-abox-audio",
	  .data = &exynos2400_variant },
	{}
};
MODULE_DEVICE_TABLE(of, abox_of_match);

static struct platform_driver abox_driver = {
	.probe = abox_probe,
	.driver = {
		.name = "exynos-abox",
		.of_match_table = abox_of_match,
	},
};
module_platform_driver(abox_driver);

MODULE_AUTHOR("Nitescu Ion Laurentiu <me@nyl.ro>");
MODULE_DESCRIPTION("Samsung Exynos2400 ABOX audio driver");
MODULE_LICENSE("GPL");

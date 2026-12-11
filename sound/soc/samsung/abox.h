/* SPDX-License-Identifier: GPL-2.0 */
/*
 * ASoC driver for the Samsung Exynos2400 ABOX audio block.
 *
 * Copyright (c) 2026 Nitescu Ion Laurentiu <me@nyl.ro>
 */

#ifndef __SND_SOC_EXYNOS_ABOX_H
#define __SND_SOC_EXYNOS_ABOX_H

#include <linux/clk.h>
#include <linux/regmap.h>
#include <linux/remoteproc/exynos_abox.h>
#include <linux/spinlock.h>
#include <sound/soc.h>

/**
 * struct abox_path - hardware that a DAI plays through
 * @uaif: digital audio interface, the output of the DAI
 * @rdma: DMA that reads the stream from the DRAM
 * @sifs: input of the mixer of the playback streams that the RDMA feeds
 */
struct abox_path {
	unsigned int uaif;
	unsigned int rdma;
	unsigned int sifs;
};

/**
 * struct abox - state of the ABOX audio block
 * @dev: the device
 * @regmap: registers of the block
 * @rproc: DSP that runs the firmware of the block
 * @cnt: clock of the counters of the block
 * @bclk: bit clock of the UAIF of the DAI
 * @path: hardware that the DAI plays through
 * @lock: protects @tx_msg
 * @tx_msg: message that is sent to the firmware
 * @buf: buffer of the stream, in the memory of the firmware
 * @buf_pa: physical address of @buf
 * @buf_iova: address of @buf for the DSP
 * @buf_size: size of @buf
 * @substream: playback stream that is running, if any
 * @hw_ptr: position in the buffer that the firmware last reported
 * @booted: whether the DSP was started
 */
struct abox {
	struct device *dev;
	struct regmap *regmap;
	struct rproc *rproc;
	struct clk *cnt;
	struct clk *bclk;
	const struct abox_path *path;

	spinlock_t lock;	/* protects tx_msg */
	struct abox_ipc_msg tx_msg;

	void __iomem *buf;
	phys_addr_t buf_pa;
	u32 buf_iova;
	size_t buf_size;

	struct snd_pcm_substream *substream;
	u32 hw_ptr;
	bool booted;
};

extern const struct snd_soc_component_driver abox_pcm_component;
extern const struct snd_soc_dai_ops abox_uaif_dai_ops;

int abox_pcm_register_ipc(struct abox *abox);
void abox_pcm_unregister_ipc(struct abox *abox);
int abox_send_config(struct abox *abox, u32 msgtype, u32 param1, u32 param2);
int abox_start_dsp(struct abox *abox);

#endif /* __SND_SOC_EXYNOS_ABOX_H */

/* SPDX-License-Identifier: GPL-2.0 */
/*
 * ASoC driver for the Samsung Exynos2400 ABOX audio block.
 *
 * Copyright (c) 2026 Nitescu Ion Laurentiu <me@nyl.ro>
 */

#ifndef __SND_SOC_EXYNOS_ABOX_H
#define __SND_SOC_EXYNOS_ABOX_H

#include <linux/clk.h>
#include <linux/hrtimer.h>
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
	unsigned int capture_uaif;
	unsigned int wdma;
	unsigned int nsrc;
};

/**
 * struct abox_sbank - bank of the SRAM of a unit of the mixer
 * @reg: register of the unit
 * @size: size of the bank
 * @start: first word of the bank
 */
struct abox_sbank {
	unsigned int reg;
	u32 size;
	u32 start;
};

/**
 * struct abox_variant - what differs between the SoCs with an ABOX
 * @path: hardware that the DAI plays through
 * @dai: DAI of the block
 * @uaif_clk: name of the bit clock of the UAIF of the DAI
 * @sbanks: banks of the SRAM of the units of the mixer
 * @num_sbanks: number of @sbanks
 * @dyn_clock_off: values of the registers of the clock gating
 * @qchannel_disable: value of the register that disables the Q channels
 */
struct abox_variant {
	const struct abox_path *path;
	struct snd_soc_dai_driver *dai;
	unsigned int num_dais;
	const char *uaif_clk;
	const struct abox_sbank *sbanks;
	unsigned int num_sbanks;
	u32 dyn_clock_off[3];
	u32 qchannel_disable;
};

/**
 * struct abox - state of the ABOX audio block
 * @dev: the device
 * @regmap: registers of the block
 * @rproc: DSP that runs the firmware of the block
 * @cnt: clock of the counters of the block
 * @bclk: bit clock of the UAIF of the DAI
 * @variant: what is specific to the SoC
 * @path: hardware that the DAI plays through
 * @lock: protects @tx_msg
 * @tx_msg: message that is sent to the firmware
 * @buf_iova: address of the buffer of the stream for the DSP
 * @substream: playback stream that is running, if any
 * @hw_ptr: position in the buffer that the firmware last reported
 * @booted: whether the DSP was started
 */
struct abox_stream {
	struct abox *abox;
	struct snd_pcm_substream *substream;
	u32 buf_iova;
	u32 hw_ptr;
	u32 flushed_ptr;
	bool use_direct_rdma;
	struct hrtimer period_timer;
	ktime_t period_ns;
};

struct abox {
	struct device *dev;
	struct regmap *regmap;
	struct rproc *rproc;
	struct clk *cnt;
	struct clk *bclk;
	struct clk *bclk_cap;
	const struct abox_variant *variant;
	const struct abox_path *path;

	spinlock_t lock;	/* protects tx_msg */
	struct abox_ipc_msg tx_msg;

	struct abox_stream streams[2];
	unsigned int tdm_slots[8];
	unsigned int tdm_slot_width[8];
	bool booted;
	bool hw_init;
	bool use_direct_rdma;
};

extern const struct snd_soc_component_driver abox_pcm_component;
extern const struct snd_soc_dai_ops abox_uaif_dai_ops;

int abox_pcm_register_ipc(struct abox *abox);
void abox_pcm_unregister_ipc(struct abox *abox);
int abox_send_config(struct abox *abox, u32 msgtype, u32 param1, u32 param2);
void abox_init_hw(struct abox *abox);
int abox_start_dsp(struct abox *abox);

#endif /* __SND_SOC_EXYNOS_ABOX_H */

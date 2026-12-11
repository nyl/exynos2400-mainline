// SPDX-License-Identifier: GPL-2.0
/*
 * PCM of the Samsung Exynos2400 ABOX audio block.
 *
 * The streams are read from the DRAM of the firmware by a RDMA of the block.
 * The firmware owns the RDMA and is driven with messages, the block only
 * reports where the RDMA is reading from.
 *
 * Copyright (c) 2026 Nitescu Ion Laurentiu <me@nyl.ro>
 */

#include <linux/bitfield.h>
#include <linux/io.h>
#include <linux/regmap.h>
#include <linux/remoteproc.h>
#include <linux/remoteproc/exynos_abox.h>
#include <sound/pcm.h>
#include <sound/pcm_params.h>
#include <sound/soc.h>

#include "abox.h"
#include "abox-reg.h"

static const struct snd_pcm_hardware abox_pcm_hardware = {
	.info = SNDRV_PCM_INFO_INTERLEAVED | SNDRV_PCM_INFO_BLOCK_TRANSFER |
		SNDRV_PCM_INFO_MMAP | SNDRV_PCM_INFO_MMAP_VALID,
	.formats = SNDRV_PCM_FMTBIT_S16_LE,
	.rates = SNDRV_PCM_RATE_48000,
	.rate_min = 48000,
	.rate_max = 48000,
	.channels_min = 2,
	.channels_max = 2,
	.buffer_bytes_max = SZ_1M,
	.period_bytes_min = 128,
	.period_bytes_max = SZ_256K,
	.periods_min = 2,
	.periods_max = 128,
};

static int abox_pcm_send(struct abox *abox, enum abox_pcm_msg type,
			 u32 param1, u32 param2, u32 param3, u32 param4)
{
	struct abox_ipc_msg *msg = &abox->tx_msg;
	unsigned long flags;
	int ret;

	spin_lock_irqsave(&abox->lock, flags);
	memset(msg, 0, sizeof(*msg));
	msg->ipcid = ABOX_IPC_PCMPLAYBACK;
	msg->task_id = abox->path->rdma;
	msg->pcm.msgtype = type;
	msg->pcm.pcm_id = abox->path->rdma;
	msg->pcm.param1 = param1;
	msg->pcm.param2 = param2;
	msg->pcm.param3 = param3;
	msg->pcm.param4 = param4;
	ret = abox_ipc_send(abox->rproc, msg, sizeof(*msg));
	spin_unlock_irqrestore(&abox->lock, flags);

	return ret;
}

static void abox_pcm_ipc_handler(void *data, const struct abox_ipc_msg *msg,
				 size_t size)
{
	struct abox *abox = data;
	u32 ptr;

	if (msg->task_id != abox->path->rdma ||
	    msg->pcm.msgtype != ABOX_PCM_POINTER || !abox->substream)
		return;

	ptr = msg->pcm.param1;
	if (ptr >= abox->buf_iova)
		ptr -= abox->buf_iova;
	abox->hw_ptr = ptr;
	snd_pcm_period_elapsed(abox->substream);
}

int abox_pcm_register_ipc(struct abox *abox)
{
	return abox_ipc_register_handler(abox->rproc, ABOX_IPC_PCMPLAYBACK,
					 abox_pcm_ipc_handler, abox);
}

void abox_pcm_unregister_ipc(struct abox *abox)
{
	abox_ipc_unregister_handler(abox->rproc, ABOX_IPC_PCMPLAYBACK,
				    abox_pcm_ipc_handler);
}

static int abox_pcm_open(struct snd_soc_component *component,
			 struct snd_pcm_substream *substream)
{
	struct abox *abox = snd_soc_component_get_drvdata(component);
	struct snd_pcm_runtime *runtime = substream->runtime;
	int ret;

	ret = abox_start_dsp(abox);
	if (ret)
		return ret;

	abox->buf = abox_get_dram_buf(abox->rproc, &abox->buf_iova,
				      &abox->buf_pa, &abox->buf_size);
	if (!abox->buf)
		return -ENOMEM;

	snd_soc_set_runtime_hwparams(substream, &abox_pcm_hardware);
	runtime->dma_area = (void __force *)abox->buf;
	runtime->dma_addr = abox->buf_iova;
	runtime->dma_bytes = abox->buf_size;

	abox->substream = substream;
	abox->hw_ptr = 0;

	return abox_pcm_send(abox, ABOX_PCM_OPEN, 0, 0, 0, 0);
}

static int abox_pcm_close(struct snd_soc_component *component,
			  struct snd_pcm_substream *substream)
{
	struct abox *abox = snd_soc_component_get_drvdata(component);

	abox_pcm_send(abox, ABOX_PCM_CLOSE, 0, 0, 0, 0);
	abox->substream = NULL;

	return 0;
}

static int abox_pcm_hw_params(struct snd_soc_component *component,
			      struct snd_pcm_substream *substream,
			      struct snd_pcm_hw_params *params)
{
	struct abox *abox = snd_soc_component_get_drvdata(component);
	unsigned int rdma = ABOX_RDMA_BASE(abox->path->rdma);
	unsigned int bytes = params_physical_width(params) / 8;
	int ret;

	regmap_update_bits(abox->regmap, rdma + ABOX_RDMA_CTRL,
			   ABOX_RDMA_CTRL_BURST_LEN,
			   FIELD_PREP(ABOX_RDMA_CTRL_BURST_LEN, bytes == 4 ? 4 : 1));
	regmap_write(abox->regmap, rdma + ABOX_RDMA_VOL_FACTOR, ABOX_RDMA_VOL_UNITY);
	regmap_update_bits(abox->regmap, rdma + ABOX_RDMA_BIT_CTRL,
			   ABOX_RDMA_BIT_CTRL_DST_BIT_WIDTH,
			   FIELD_PREP(ABOX_RDMA_BIT_CTRL_DST_BIT_WIDTH, bytes - 1));

	ret = abox_pcm_send(abox, ABOX_PCM_CONFIG, abox->buf_iova,
			    params_period_bytes(params), params_periods(params), 0);
	if (ret)
		return ret;

	return abox_pcm_send(abox, ABOX_PCM_HW_PARAMS, params_rate(params),
			     params_width(params), params_channels(params),
			     bytes == 4);
}

static int abox_pcm_prepare(struct snd_soc_component *component,
			    struct snd_pcm_substream *substream)
{
	struct abox *abox = snd_soc_component_get_drvdata(component);
	unsigned int uaif = ABOX_UAIF_BASE(abox->path->uaif);
	unsigned int format;

	/* The mixer of the UAIF gets the format that the UAIF sends */
	regmap_read(abox->regmap, uaif + ABOX_UAIF_CTRL1, &format);
	regmap_update_bits(abox->regmap, ABOX_SIFSM_BASE + ABOX_SIFSM_CTRL,
			   ABOX_SIFSM_CTRL_FORMAT | ABOX_SIFSM_CTRL_ENABLE,
			   FIELD_PREP(ABOX_SIFSM_CTRL_FORMAT,
				      FIELD_GET(ABOX_UAIF_CTRL1_FORMAT, format)) |
			   ABOX_SIFSM_CTRL_ENABLE);

	abox->hw_ptr = 0;
	return abox_pcm_send(abox, ABOX_PCM_PREPARE, 0, 0, 0, 0);
}

static int abox_pcm_trigger(struct snd_soc_component *component,
			    struct snd_pcm_substream *substream, int cmd)
{
	struct abox *abox = snd_soc_component_get_drvdata(component);

	switch (cmd) {
	case SNDRV_PCM_TRIGGER_START:
	case SNDRV_PCM_TRIGGER_RESUME:
	case SNDRV_PCM_TRIGGER_PAUSE_RELEASE:
		return abox_pcm_send(abox, ABOX_PCM_TRIGGER, 1, 0, 0, 0);
	case SNDRV_PCM_TRIGGER_STOP:
	case SNDRV_PCM_TRIGGER_SUSPEND:
	case SNDRV_PCM_TRIGGER_PAUSE_PUSH:
		return abox_pcm_send(abox, ABOX_PCM_TRIGGER, 0, 0, 0, 0);
	default:
		return -EINVAL;
	}
}

static snd_pcm_uframes_t abox_pcm_pointer(struct snd_soc_component *component,
					  struct snd_pcm_substream *substream)
{
	struct abox *abox = snd_soc_component_get_drvdata(component);
	unsigned int rdma = ABOX_RDMA_BASE(abox->path->rdma);
	u32 ptr = abox->hw_ptr;
	unsigned int status, addr;

	/*
	 * The firmware reports its position once per period, the RDMA knows
	 * where it reads from at any time while it runs.
	 */
	regmap_read(abox->regmap, rdma + ABOX_RDMA_STATUS, &status);
	if (status & ABOX_RDMA_STATUS_PROGRESS) {
		u64 cur;

		regmap_read(abox->regmap, rdma + ABOX_RDMA_STATUS_ADD, &addr);
		cur = (u64)FIELD_GET(ABOX_RDMA_STATUS_ADD_ADDR, addr) << 4;
		if (cur >= abox->buf_iova && cur - abox->buf_iova < abox->buf_size)
			ptr = cur - abox->buf_iova;
	}

	return bytes_to_frames(substream->runtime, ptr);
}

static int abox_pcm_mmap(struct snd_soc_component *component,
			 struct snd_pcm_substream *substream,
			 struct vm_area_struct *vma)
{
	struct abox *abox = snd_soc_component_get_drvdata(component);
	unsigned long offset = vma->vm_pgoff << PAGE_SHIFT;
	unsigned long size = vma->vm_end - vma->vm_start;

	if (offset > abox->buf_size || size > abox->buf_size - offset)
		return -EINVAL;

	vma->vm_page_prot = pgprot_writecombine(vma->vm_page_prot);
	return io_remap_pfn_range(vma, vma->vm_start,
				  (abox->buf_pa + offset) >> PAGE_SHIFT,
				  size, vma->vm_page_prot);
}

/* The cell of the DAIs is the number of the UAIF */
static int abox_of_xlate_dai_name(struct snd_soc_component *component,
				  const struct of_phandle_args *args,
				  const char **dai_name)
{
	struct snd_soc_dai *dai;

	for_each_component_dais(component, dai) {
		if (dai->driver->id == args->args[0]) {
			*dai_name = dai->driver->name;
			return 0;
		}
	}

	return -EINVAL;
}

const struct snd_soc_component_driver abox_pcm_component = {
	.name = "exynos-abox-pcm",
	.open = abox_pcm_open,
	.close = abox_pcm_close,
	.hw_params = abox_pcm_hw_params,
	.prepare = abox_pcm_prepare,
	.trigger = abox_pcm_trigger,
	.pointer = abox_pcm_pointer,
	.mmap = abox_pcm_mmap,
	.of_xlate_dai_name = abox_of_xlate_dai_name,
};

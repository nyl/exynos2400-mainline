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
#include <linux/moduleparam.h>
#include <linux/regmap.h>
#include <linux/remoteproc.h>
#include <linux/remoteproc/exynos_abox.h>
#include <sound/pcm.h>
#include <sound/pcm_params.h>
#include <sound/soc.h>

#include "abox.h"
#include "abox-reg.h"

static bool direct_rdma;
module_param(direct_rdma, bool, 0644);
MODULE_PARM_DESC(direct_rdma, "Drive ABOX RDMA directly without Calliope DSP");

static unsigned int nsrc1_sel = 15;
module_param(nsrc1_sel, uint, 0644);
MODULE_PARM_DESC(nsrc1_sel, "NSRC1 source mux override (15=UAIF6, 1=SIFS0)");

/* The DSP maps the buffer in sections of this size and needs it aligned to it */
#define ABOX_PCM_BUFFER_SIZE	SZ_1M

static const struct snd_pcm_hardware abox_pcm_hardware = {
	.info = SNDRV_PCM_INFO_INTERLEAVED | SNDRV_PCM_INFO_BLOCK_TRANSFER |
		SNDRV_PCM_INFO_MMAP | SNDRV_PCM_INFO_MMAP_VALID,
	.formats = SNDRV_PCM_FMTBIT_S16_LE,
	.rates = SNDRV_PCM_RATE_48000,
	.rate_min = 48000,
	.rate_max = 48000,
	.channels_min = 2,
	.channels_max = 2,
	.buffer_bytes_max = ABOX_PCM_BUFFER_SIZE,
	.period_bytes_min = 128,
	.period_bytes_max = SZ_256K,
	.periods_min = 2,
	.periods_max = 128,
};

static unsigned int abox_dma_id(const struct abox *abox, int stream)
{
	return stream == SNDRV_PCM_STREAM_CAPTURE ?
	       abox->path->wdma : abox->path->rdma;
}

static unsigned int abox_dma_base(const struct abox *abox, int stream)
{
	return stream == SNDRV_PCM_STREAM_CAPTURE ?
	       ABOX_WDMA_BASE(abox->path->wdma) :
	       ABOX_RDMA_BASE(abox->path->rdma);
}

static u32 abox_dma_iova(const struct abox *abox, int stream)
{
	return stream == SNDRV_PCM_STREAM_CAPTURE ?
	       ABOX_IOVA_WDMA_BUFFER(abox->path->wdma) :
	       ABOX_IOVA_RDMA_BUFFER(abox->path->rdma);
}

static int abox_pcm_send(struct abox *abox, int stream, enum abox_pcm_msg type,
			 u32 param1, u32 param2, u32 param3, u32 param4)
{
	struct abox_ipc_msg *msg = &abox->tx_msg;
	unsigned int id = abox_dma_id(abox, stream);
	unsigned long flags;
	int ret;

	spin_lock_irqsave(&abox->lock, flags);
	memset(msg, 0, sizeof(*msg));
	msg->ipcid = stream == SNDRV_PCM_STREAM_CAPTURE ?
		     ABOX_IPC_PCMCAPTURE : ABOX_IPC_PCMPLAYBACK;
	msg->task_id = id;
	msg->pcm.msgtype = type;
	msg->pcm.pcm_id = id;
	msg->pcm.param1 = param1;
	msg->pcm.param2 = param2;
	msg->pcm.param3 = param3;
	msg->pcm.param4 = param4;
	ret = abox_ipc_send(abox->rproc, msg, sizeof(*msg));
	spin_unlock_irqrestore(&abox->lock, flags);

	return ret;
}

static void abox_pcm_fixup_axcache(struct abox *abox, unsigned int dma)
{
	regmap_update_bits(abox->regmap, dma + ABOX_RDMA_CTRL,
			   ABOX_RDMA_CTRL_AXCACHE,
			   FIELD_PREP(ABOX_RDMA_CTRL_AXCACHE, 0xb));
}

static void abox_pcm_ipc_stream(struct abox *abox, int stream,
				const struct abox_ipc_msg *msg)
{
	struct abox_stream *s = &abox->streams[stream];
	u32 ptr;

	if (msg->task_id != abox_dma_id(abox, stream) ||
	    msg->pcm.msgtype != ABOX_PCM_POINTER || !s->substream)
		return;

	if (!s->use_direct_rdma && stream == SNDRV_PCM_STREAM_PLAYBACK)
		abox_pcm_fixup_axcache(abox, abox_dma_base(abox, stream));

	ptr = msg->pcm.param1;
	if (ptr >= s->buf_iova)
		ptr -= s->buf_iova;
	s->hw_ptr = ptr;
	snd_pcm_period_elapsed(s->substream);
}

static void abox_pcm_ipc_handler(void *data, const struct abox_ipc_msg *msg,
				 size_t size)
{
	abox_pcm_ipc_stream(data, SNDRV_PCM_STREAM_PLAYBACK, msg);
}

static void abox_pcm_cap_ipc_handler(void *data, const struct abox_ipc_msg *msg,
				     size_t size)
{
	abox_pcm_ipc_stream(data, SNDRV_PCM_STREAM_CAPTURE, msg);
}

int abox_pcm_register_ipc(struct abox *abox)
{
	int ret;

	ret = abox_ipc_register_handler(abox->rproc, ABOX_IPC_PCMPLAYBACK,
					abox_pcm_ipc_handler, abox);
	if (ret)
		return ret;

	ret = abox_ipc_register_handler(abox->rproc, ABOX_IPC_PCMCAPTURE,
					abox_pcm_cap_ipc_handler, abox);
	if (ret)
		abox_ipc_unregister_handler(abox->rproc, ABOX_IPC_PCMPLAYBACK,
					    abox_pcm_ipc_handler);
	return ret;
}

void abox_pcm_unregister_ipc(struct abox *abox)
{
	abox_ipc_unregister_handler(abox->rproc, ABOX_IPC_PCMCAPTURE,
				    abox_pcm_cap_ipc_handler);
	abox_ipc_unregister_handler(abox->rproc, ABOX_IPC_PCMPLAYBACK,
				    abox_pcm_ipc_handler);
}

static enum hrtimer_restart abox_pcm_period_timer(struct hrtimer *timer)
{
	struct abox_stream *s = container_of(timer, struct abox_stream, period_timer);
	struct snd_pcm_substream *substream = READ_ONCE(s->substream);
	struct abox *abox = s->abox;
	unsigned int dma, status, addr;

	if (!substream)
		return HRTIMER_NORESTART;

	dma = abox_dma_base(abox, substream->stream);

	regmap_read(abox->regmap, dma + ABOX_RDMA_STATUS, &status);
	if (status & ABOX_RDMA_STATUS_PROGRESS) {
		u64 cur;

		regmap_read(abox->regmap, dma + ABOX_RDMA_STATUS_ADD, &addr);
		cur = (u64)FIELD_GET(ABOX_RDMA_STATUS_ADD_ADDR, addr) << 4;
		if (cur >= s->buf_iova &&
		    cur - s->buf_iova < snd_pcm_lib_buffer_bytes(substream))
			s->hw_ptr = cur - s->buf_iova;
		else
			s->hw_ptr = 0;
	}

	snd_pcm_period_elapsed(substream);
	hrtimer_forward_now(timer, s->period_ns);

	return HRTIMER_RESTART;
}

static int abox_pcm_new(struct snd_soc_component *component,
			struct snd_soc_pcm_runtime *rtd)
{
	return snd_pcm_set_fixed_buffer_all(rtd->pcm, SNDRV_DMA_TYPE_DEV,
					    component->dev, ABOX_PCM_BUFFER_SIZE);
}

static int abox_pcm_open(struct snd_soc_component *component,
			 struct snd_pcm_substream *substream)
{
	struct abox *abox = snd_soc_component_get_drvdata(component);
	struct abox_stream *s = &abox->streams[substream->stream];
	struct snd_dma_buffer *dmab = &substream->dma_buffer;
	int ret;

	if (!dmab->area || dmab->bytes < ABOX_PCM_BUFFER_SIZE ||
	    !IS_ALIGNED(dmab->addr, SZ_1M))
		return -ENOMEM;

	s->use_direct_rdma = direct_rdma || !abox->rproc;

	if (abox->rproc) {
		ret = abox_start_dsp(abox);
		if (ret)
			return ret;

		s->buf_iova = abox_dma_iova(abox, substream->stream);
		ret = abox_map_buffer(abox->rproc, s->buf_iova, dmab->addr,
				      ABOX_PCM_BUFFER_SIZE);
		if (ret)
			return ret;
	} else {
		if (dmab->addr > U32_MAX)
			return -ENOMEM;
		abox_init_hw(abox);
		s->buf_iova = (u32)dmab->addr;
	}

	if (s->use_direct_rdma)
		hrtimer_setup(&s->period_timer, abox_pcm_period_timer,
			      CLOCK_MONOTONIC, HRTIMER_MODE_REL);

	snd_soc_set_runtime_hwparams(substream, &abox_pcm_hardware);
	if (substream->stream == SNDRV_PCM_STREAM_PLAYBACK &&
	    abox->tdm_slot_width[abox->path->uaif] == 16)
		snd_pcm_hw_constraint_mask64(substream->runtime,
					     SNDRV_PCM_HW_PARAM_FORMAT,
					     SNDRV_PCM_FMTBIT_S16_LE);

	s->abox = abox;
	s->substream = substream;
	s->hw_ptr = 0;

	if (s->use_direct_rdma)
		return 0;

	ret = abox_pcm_send(abox, substream->stream, ABOX_PCM_OPEN, 0, 0, 0, 0);
	if (ret)
		abox_unmap_buffer(abox->rproc, s->buf_iova, ABOX_PCM_BUFFER_SIZE);

	return ret;
}

static int abox_pcm_close(struct snd_soc_component *component,
			  struct snd_pcm_substream *substream)
{
	struct abox *abox = snd_soc_component_get_drvdata(component);
	struct abox_stream *s = &abox->streams[substream->stream];

	if (s->use_direct_rdma) {
		s->substream = NULL;
		hrtimer_cancel(&s->period_timer);
		if (abox->rproc)
			abox_unmap_buffer(abox->rproc, s->buf_iova,
					  ABOX_PCM_BUFFER_SIZE);
		return 0;
	}

	abox_pcm_send(abox, substream->stream, ABOX_PCM_CLOSE, 0, 0, 0, 0);
	abox_unmap_buffer(abox->rproc, s->buf_iova, ABOX_PCM_BUFFER_SIZE);
	s->substream = NULL;

	return 0;
}

static int abox_pcm_hw_params(struct snd_soc_component *component,
			      struct snd_pcm_substream *substream,
			      struct snd_pcm_hw_params *params)
{
	struct abox *abox = snd_soc_component_get_drvdata(component);
	struct abox_stream *s = &abox->streams[substream->stream];
	unsigned int dma = abox_dma_base(abox, substream->stream);
	unsigned int bytes = params_physical_width(params) / 8;
	int ret;

	snd_pcm_set_runtime_buffer(substream, &substream->dma_buffer);

	regmap_update_bits(abox->regmap, dma + ABOX_RDMA_CTRL,
			   ABOX_RDMA_CTRL_BURST_LEN,
			   FIELD_PREP(ABOX_RDMA_CTRL_BURST_LEN, bytes == 4 ? 4 : 1));
	regmap_write(abox->regmap, dma + ABOX_RDMA_VOL_FACTOR, ABOX_RDMA_VOL_UNITY);
	regmap_update_bits(abox->regmap, dma + ABOX_RDMA_BIT_CTRL,
			   ABOX_RDMA_BIT_CTRL_DST_BIT_WIDTH,
			   FIELD_PREP(ABOX_RDMA_BIT_CTRL_DST_BIT_WIDTH, bytes - 1));

	if (s->use_direct_rdma) {
		regmap_update_bits(abox->regmap, dma + ABOX_RDMA_CTRL,
				   ABOX_RDMA_CTRL_AXCACHE |
				   ABOX_RDMA_CTRL_FORMAT,
				   FIELD_PREP(ABOX_RDMA_CTRL_AXCACHE, 0xb) |
				   FIELD_PREP(ABOX_RDMA_CTRL_FORMAT, 0x9));
		regmap_write(abox->regmap, dma + ABOX_RDMA_BUF_STR, s->buf_iova);
		regmap_write(abox->regmap, dma + ABOX_RDMA_BUF_END,
			     s->buf_iova + params_buffer_bytes(params));
		regmap_write(abox->regmap, dma + ABOX_RDMA_BUF_OFFSET,
			     params_period_bytes(params));
		regmap_write(abox->regmap, dma + ABOX_RDMA_STR_POINT, s->buf_iova);
		if (substream->stream == SNDRV_PCM_STREAM_PLAYBACK) {
			regmap_write(abox->regmap, ABOX_SPUS_CTRL_MIXP_FORMAT, 0x00090009);
			regmap_write(abox->regmap, ABOX_SPUS_CTRL_SIFS_CH_CTRL0,
				     ABOX_SIFS_CH_EN(abox->path->sifs) |
				     (params_channels(params) - 1));
			regmap_write(abox->regmap, ABOX_SPUS_CTRL_SIFS_CH_SEL0, 0x3);
		}
		s->period_ns = ns_to_ktime(div_u64((u64)params_period_size(params) *
						   NSEC_PER_SEC,
						   params_rate(params)));
		return 0;
	}

	ret = abox_pcm_send(abox, substream->stream, ABOX_PCM_CONFIG, s->buf_iova,
			    params_period_bytes(params), params_periods(params), 0);
	if (ret)
		return ret;

	return abox_pcm_send(abox, substream->stream, ABOX_PCM_HW_PARAMS,
			     params_rate(params), params_width(params),
			     params_channels(params), bytes == 4);
}

static int abox_pcm_prepare(struct snd_soc_component *component,
			    struct snd_pcm_substream *substream)
{
	struct abox *abox = snd_soc_component_get_drvdata(component);
	struct abox_stream *s = &abox->streams[substream->stream];

	if (substream->stream == SNDRV_PCM_STREAM_PLAYBACK) {
		unsigned int uaif = ABOX_UAIF_BASE(abox->path->uaif);
		unsigned int format;

		/* The mixer of the UAIF gets the format that the UAIF sends */
		regmap_read(abox->regmap, uaif + ABOX_UAIF_CTRL1, &format);
		regmap_update_bits(abox->regmap, ABOX_SIFSM_BASE + ABOX_SIFSM_CTRL,
				   ABOX_SIFSM_CTRL_FORMAT | ABOX_SIFSM_CTRL_ENABLE,
				   FIELD_PREP(ABOX_SIFSM_CTRL_FORMAT,
					      FIELD_GET(ABOX_UAIF_CTRL1_FORMAT, format)) |
				   ABOX_SIFSM_CTRL_ENABLE);
	}

	s->hw_ptr = 0;
	if (s->use_direct_rdma)
		return 0;

	{
		int ret = abox_pcm_send(abox, substream->stream,
					ABOX_PCM_PREPARE, 0, 0, 0, 0);
		if (!ret && substream->stream == SNDRV_PCM_STREAM_PLAYBACK)
			abox_pcm_fixup_axcache(abox,
					       abox_dma_base(abox,
							     substream->stream));
		if (!ret && substream->stream == SNDRV_PCM_STREAM_CAPTURE &&
		    nsrc1_sel != 15)
			regmap_update_bits(abox->regmap, ABOX_ROUTE_CTRL_NSRC0,
					   ABOX_ROUTE_NSRC_MASK(abox->path->nsrc),
					   nsrc1_sel << (8 * abox->path->nsrc));
		return ret;
	}
}

static int abox_pcm_trigger(struct snd_soc_component *component,
			    struct snd_pcm_substream *substream, int cmd)
{
	struct abox *abox = snd_soc_component_get_drvdata(component);
	struct abox_stream *s = &abox->streams[substream->stream];
	unsigned int dma = abox_dma_base(abox, substream->stream);

	if (s->use_direct_rdma) {
		switch (cmd) {
		case SNDRV_PCM_TRIGGER_START:
		case SNDRV_PCM_TRIGGER_RESUME:
		case SNDRV_PCM_TRIGGER_PAUSE_RELEASE:
			regmap_update_bits(abox->regmap, dma + ABOX_RDMA_CTRL,
					   ABOX_RDMA_CTRL_ENABLE,
					   ABOX_RDMA_CTRL_ENABLE);
			hrtimer_start(&s->period_timer, s->period_ns,
				      HRTIMER_MODE_REL);
			return 0;
		case SNDRV_PCM_TRIGGER_STOP:
		case SNDRV_PCM_TRIGGER_SUSPEND:
		case SNDRV_PCM_TRIGGER_PAUSE_PUSH:
			hrtimer_try_to_cancel(&s->period_timer);
			regmap_update_bits(abox->regmap, dma + ABOX_RDMA_CTRL,
					   ABOX_RDMA_CTRL_ENABLE, 0);
			return 0;
		default:
			return -EINVAL;
		}
	}

	switch (cmd) {
	case SNDRV_PCM_TRIGGER_START:
	case SNDRV_PCM_TRIGGER_RESUME:
	case SNDRV_PCM_TRIGGER_PAUSE_RELEASE: {
		int ret = abox_pcm_send(abox, substream->stream,
					ABOX_PCM_TRIGGER, 1, 0, 0, 0);
		if (!ret && substream->stream == SNDRV_PCM_STREAM_PLAYBACK)
			abox_pcm_fixup_axcache(abox, dma);
		return ret;
	}
	case SNDRV_PCM_TRIGGER_STOP:
	case SNDRV_PCM_TRIGGER_SUSPEND:
	case SNDRV_PCM_TRIGGER_PAUSE_PUSH:
		return abox_pcm_send(abox, substream->stream, ABOX_PCM_TRIGGER,
				     0, 0, 0, 0);
	default:
		return -EINVAL;
	}
}

static snd_pcm_uframes_t abox_pcm_pointer(struct snd_soc_component *component,
					  struct snd_pcm_substream *substream)
{
	struct abox *abox = snd_soc_component_get_drvdata(component);
	struct abox_stream *s = &abox->streams[substream->stream];
	unsigned int dma = abox_dma_base(abox, substream->stream);
	u32 ptr = s->hw_ptr;
	unsigned int status, addr;

	/*
	 * The firmware reports its position once per period, the DMA knows
	 * where it reads/writes at any time while it runs.
	 */
	regmap_read(abox->regmap, dma + ABOX_RDMA_STATUS, &status);
	if (status & ABOX_RDMA_STATUS_PROGRESS) {
		u64 cur;

		regmap_read(abox->regmap, dma + ABOX_RDMA_STATUS_ADD, &addr);
		cur = (u64)FIELD_GET(ABOX_RDMA_STATUS_ADD_ADDR, addr) << 4;
		if (cur >= s->buf_iova &&
		    cur - s->buf_iova < snd_pcm_lib_buffer_bytes(substream))
			ptr = cur - s->buf_iova;
		else
			ptr = 0;
	}

	return bytes_to_frames(substream->runtime, ptr);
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
	.pcm_new = abox_pcm_new,
	.open = abox_pcm_open,
	.close = abox_pcm_close,
	.hw_params = abox_pcm_hw_params,
	.prepare = abox_pcm_prepare,
	.trigger = abox_pcm_trigger,
	.pointer = abox_pcm_pointer,
	.of_xlate_dai_name = abox_of_xlate_dai_name,
};

/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Registers of the Samsung Exynos2400 ABOX audio block.
 *
 * All the offsets are relative to the start of the SFR region of the block.
 *
 * Copyright (c) 2026 Nitescu Ion Laurentiu <me@nyl.ro>
 */

#ifndef __SND_SOC_EXYNOS_ABOX_REG_H
#define __SND_SOC_EXYNOS_ABOX_REG_H

#include <linux/bits.h>

/* Clock gating of the block */
#define ABOX_DYN_CLOCK_OFF0		0x0030
#define ABOX_DYN_CLOCK_OFF1		0x0034
#define ABOX_DYN_CLOCK_OFF2		0x0038
#define ABOX_QCHANNEL_DISABLE		0x0048

/* Routing of the mixers to the interfaces */
#define ABOX_ROUTE_CTRL0		0x0060
#define ABOX_ROUTE_UAIF_SPK_MASK(n)	GENMASK(8 * (n) + 3, 8 * (n))
/* Source of the speaker path of a UAIF: the SIFS n is selected with n + 1 */
#define ABOX_ROUTE_UAIF_SPK_SIFS(n)	((n) + 1)
#define ABOX_ROUTE_CTRL_NSRC0		0x0070
#define ABOX_ROUTE_NSRC_MASK(n)		GENMASK(8 * (n) + 4, 8 * (n))

/*
 * SPUS, the mixer of the playback streams. The function chain of two RDMA is
 * in each ABOX_SPUS_CTRL_FC register, 16 bits for each.
 */
#define ABOX_SPUS_CTRL_FC(rdma)		(0x0200 + 4 * ((rdma) / 2))
#define ABOX_FC_SHIFT(rdma)		(16 * ((rdma) % 2))
/* Units of the chain, the output selects the SIFS that the RDMA feeds */
#define ABOX_FC_CHAIN_MASK(rdma)	(GENMASK(6, 1) << ABOX_FC_SHIFT(rdma))
/* The SIFS n is selected with n * 2, or 1 for n = 0 */
#define ABOX_FC_OUT_SIFS(rdma, n)	(((n) ? (n) << 1 : 1) << (1 + ABOX_FC_SHIFT(rdma)))
#define ABOX_SPUS_CTRL_MIXP_FORMAT	0x0260
/* Format of the samples that the mixers of the SPUS work with */
#define ABOX_MIXP_FORMAT		GENMASK(4, 0)
#define ABOX_STMIX_FORMAT		GENMASK(20, 16)
#define ABOX_SPUS_CTRL_SIFS_CH_CTRL0	0x0264
#define ABOX_SIFS_CH_NUM_MASK(n)	GENMASK(8 * (n) + 2, 8 * (n))
#define ABOX_SIFS_CH_EN(n)		BIT(8 * (n) + 3)
#define ABOX_SPUS_CTRL_SIFS_CH_SEL0	0x0290
#define ABOX_SPUS_CTRL_SIFS_CNT0	0x02a0

/* Banks of the SRAM of the block that are used by the units of the SPUS */
#define ABOX_SPUS_SBANK_RDMA(rdma)	(0x0300 + 4 * (rdma))
#define ABOX_SPUS_SBANK_MIXP		0x0380
#define ABOX_SPUS_SBANK_SIDETONE	0x0390
#define ABOX_SPUS_SBANK_STMIX		0x0394
#define ABOX_SPUS_SBANK_USG		0x03a0
#define ABOX_SPUS_SBANK_BQF		0x03b0
#define ABOX_SPUS_SBANK_DRC		0x03c0
#define ABOX_SPUS_SBANK_DSG		0x03d0
#define ABOX_SBANK_SIZE			GENMASK(29, 20)
#define ABOX_SBANK_STR			GENMASK(13, 4)

/* SPUM, the mixer of the capture streams */
#define ABOX_SPUM_CTRL_FC(wdma)		(0x0400 + 4 * ((wdma) / 2))
#define ABOX_SPUM_FC_WDMA(wdma)		BIT(3 + 16 * ((wdma) % 2))
#define ABOX_SPUM_CTRL_SIFM_CH_CTRL0	0x0464
#define ABOX_SIFM_CH_NUM_MASK(n)	GENMASK(8 * (n) + 2, 8 * (n))
#define ABOX_SIFM_CH_EN(n)		BIT(8 * (n) + 3)
#define ABOX_SPUM_CTRL_SIFM_CH_SEL0	0x0490
#define ABOX_SPUM_SBANK_WDMA(wdma)	(0x0500 + 4 * (wdma))

/* UAIF, the digital audio interfaces */
#define ABOX_UAIF_BASE(n)		(0x0c00 + 0x20 * (n))
#define ABOX_UAIF_CTRL0		0x00
#define ABOX_UAIF_CTRL0_START_FIFO_DIFF_SPK	GENMASK(27, 24)
#define ABOX_UAIF_CTRL0_START_FIFO_SIZE_SPK	GENMASK(19, 16)
#define ABOX_UAIF_CTRL0_SPK_FUNC		GENMASK(11, 9)
#define ABOX_UAIF_CTRL0_MODE			BIT(2)	/* 1: provides the clocks */
#define ABOX_UAIF_CTRL0_MIC_ENABLE		BIT(1)
#define ABOX_UAIF_CTRL0_SPK_ENABLE		BIT(0)
#define ABOX_UAIF_CTRL1		0x04
#define ABOX_UAIF_CTRL1_FORMAT			GENMASK(28, 24)
#define ABOX_UAIF_CTRL1_BCLK_POLARITY		BIT(23)
#define ABOX_UAIF_CTRL1_WS_MODE			BIT(22)	/* 1: DSP_A */
#define ABOX_UAIF_CTRL1_WS_POLAR		BIT(21)
#define ABOX_UAIF_CTRL1_SLOT_MAX		GENMASK(20, 18)
#define ABOX_UAIF_CTRL1_SBIT_MAX		GENMASK(17, 12)
#define ABOX_UAIF_CTRL1_VALID_STR		GENMASK(11, 6)
#define ABOX_UAIF_CTRL1_VALID_END		GENMASK(5, 0)
#define ABOX_UAIF_CTRL2				0x08
#define ABOX_UAIF_CTRL2_REAL_I2S		BIT(28)
#define ABOX_UAIF_SPK_VOL_FACTOR		0x0c
#define ABOX_UAIF_SPK_VOL_UNITY		0x800000

/* RDMA/WDMA, the DMAs that read playback / write capture streams */
#define ABOX_RDMA_BASE(n)		(0x1000 + 0x100 * (n))
#define ABOX_WDMA_BASE(n)		(0x3000 + 0x100 * (n))
#define ABOX_RDMA_CTRL			0x00
#define ABOX_RDMA_CTRL_AXCACHE		GENMASK(31, 28)
#define ABOX_RDMA_CTRL_BURST_LEN	GENMASK(22, 19)
#define ABOX_RDMA_CTRL_FORMAT		GENMASK(12, 8)
#define ABOX_RDMA_CTRL_ENABLE		BIT(0)
#define ABOX_RDMA_BUF_STR		0x08
#define ABOX_RDMA_BUF_END		0x0c
#define ABOX_RDMA_BUF_OFFSET		0x10
#define ABOX_RDMA_STR_POINT		0x14
#define ABOX_RDMA_VOL_FACTOR		0x18
#define ABOX_RDMA_VOL_UNITY		0x800000
#define ABOX_RDMA_BIT_CTRL		0x24
#define ABOX_RDMA_BIT_CTRL_DST_BIT_WIDTH	GENMASK(17, 16)
#define ABOX_RDMA_STATUS		0x30
#define ABOX_RDMA_STATUS_PROGRESS		BIT(31)
/* Address the RDMA reads from now, shifted by 4 */
#define ABOX_RDMA_STATUS_ADD		0x38
#define ABOX_RDMA_STATUS_ADD_ADDR		GENMASK(30, 0)

/* Format of the samples of the SIFSM, the mixer that feeds the UAIF */
#define ABOX_SIFSM_BASE		0xb000
#define ABOX_SIFSM_CTRL		0x00
#define ABOX_SIFSM_CTRL_FORMAT			GENMASK(4, 0)
#define ABOX_SIFSM_CTRL_ENABLE			BIT(24)

#define ABOX_MAX_REGISTER		0xb003

#endif /* __SND_SOC_EXYNOS_ABOX_REG_H */

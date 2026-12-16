// SPDX-License-Identifier: GPL-2.0
/*
 * Remote processor driver for the Samsung Exynos2400 ABOX audio DSP.
 *
 * Copyright (c) 2026 Nitescu Ion Laurentiu <me@nyl.ro>
 */

#include <linux/arm-smccc.h>
#include <linux/completion.h>
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/firmware.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/list.h>
#include <linux/mfd/syscon.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_reserved_mem.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/regmap.h>
#include <linux/remoteproc.h>
#include <linux/remoteproc/exynos_abox.h>
#include <linux/slab.h>
#include <linux/spinlock.h>

#include "remoteproc_internal.h"

#define ABOX_SRAM_SIZE		0x40000
#define ABOX_DRAM_MAP_SIZE	0x2800000
#define ABOX_DRAM_ZERO_SIZE	0x1000000
#define ABOX_IOVA_DRAM		0x80000000UL
#define ABOX_IOVA_VSS		0xA0000000UL
#define ABOX_VSS_SIZE		SZ_8M

#define ABOX_PGT_SIZE		0x40000
#define ABOX_SYSMMU_VM_COUNT	2
#define ABOX_SYSMMU_VM_BASE	0x8000
#define ABOX_SYSMMU_VM_STRIDE	0x1000
#define ABOX_SYSMMU_CTRL	0x000
#define ABOX_SYSMMU_CFG		0x010
#define ABOX_SYSMMU_FLPT_BASE	0x404

#define ABOX_SYSREG_ACP_CTRL	0x404
#define ABOX_SYSREG_ACP_DIS	BIT(16)

#define ABOX_GICD_CTLR		0x000
#define ABOX_GICD_TYPER		0x004
#define ABOX_GICD_IGROUPR0	0x080
#define ABOX_GICD_ISENABLER0	0x100
#define ABOX_GICD_ISPENDR0	0x200
#define ABOX_GICD_SGIR		0xf00
#define ABOX_GICC_CTLR		0x000
#define ABOX_GICC_PMR		0x004
#define ABOX_GICC_IAR		0x00c
#define ABOX_GICC_EOIR		0x010
#define ABOX_GICC_HPPIR		0x018
#define ABOX_GIC_SPURIOUS_ID	1020

#define SMC_CMD_REG		((unsigned long)-101)
#define SMC_REG_ID_SFR_W(pa)	(0x40000000U | ((u32)(pa) >> 2))
#define SMC_REG_ID_SFR_R(pa)	(0xffffffffc0000000UL | ((u32)(pa) >> 2))
#define ABOX_SGI_FLUSH		7
#define ABOX_SGI_IPC		15

#define ABOX_PMU_SILENT_RESET	0x194c
#define ABOX_PMU_PAD_RETENTION	0x1960
#define ABOX_PMU_PAD_RET_REL	BIT(11)
#define ABOX_PMU_CORE0_CTRL0	0x3600
#define ABOX_PMU_CORE0_CTRL1	0x3640
#define ABOX_PMU_CORE0_CTRL2	0x3800

#define ABOX_TX_RING_OFF	0x400000
#define ABOX_RX_RING_OFF	0x418000
#define ABOX_RING_CMDS		128
#define ABOX_RING_TOTAL_SIZE	98304

#define ABOX_BOOT_TIMEOUT_MS	2000
#define ABOX_DEFAULT_GEAR_KHZ	664000

struct abox_amsg_cmd {
	s32 id;
	s32 cmd;
	s32 arg[3];
	u32 data_idx;
	u64 send;
	u64 recv;
	u64 time_put;
	u64 time_get;
} __packed;

struct abox_amsg_cq {
	s32 idx_s;
	s32 idx_e;
	struct abox_amsg_cmd elem[ABOX_RING_CMDS];
} __packed;

struct abox_amsg_dq {
	s32 idx_s;
	s32 idx_e;
	u32 len;
	s8 elem[];
} __packed;

struct abox_ipc_cb {
	struct list_head node;
	u32 ipcid;
	abox_ipc_handler_t handler;
	void *priv;
};

struct exynos_abox {
	struct device *dev;
	struct rproc *rproc;
	struct regmap *pmu;

	void __iomem *sram;
	void __iomem *sysreg;
	void __iomem *gicd;
	void __iomem *gicc;
	void __iomem *sysmmu;
	void __iomem *dram;

	phys_addr_t gicd_pa;
	phys_addr_t gicc_pa;
	phys_addr_t dram_pa;
	resource_size_t dram_size;
	const char *fw_dram_name;

	u32 *pgt;
	dma_addr_t pgt_dma;

	int irq;
	struct completion boot_done;
	spinlock_t tx_lock;
	spinlock_t cb_lock;
	struct list_head callbacks;
};

static int abox_gic_smc_read(phys_addr_t pa, u32 *val)
{
	struct arm_smccc_res res;

	arm_smccc_smc(SMC_CMD_REG, SMC_REG_ID_SFR_R(pa), 0, 0, 0, 0, 0, 0, &res);
	if ((s32)res.a0 < 0)
		return (s32)res.a0;
	*val = (u32)res.a2;
	return 0;
}

static int abox_gic_smc_write(phys_addr_t pa, u32 val)
{
	struct arm_smccc_res res;

	arm_smccc_smc(SMC_CMD_REG, SMC_REG_ID_SFR_W(pa), val, 0, 0, 0, 0, 0, &res);
	return (s32)res.a0 < 0 ? (s32)res.a0 : 0;
}

static void abox_raise_sgi(struct exynos_abox *abox, unsigned int sgi)
{
	abox_gic_smc_write(abox->gicd_pa + ABOX_GICD_SGIR,
			   (1 << 16) | (sgi & 0xf));
}

void abox_flush_cache(struct rproc *rproc)
{
	struct exynos_abox *abox = rproc ? rproc->priv : NULL;

	if (!abox)
		return;
	abox_raise_sgi(abox, ABOX_SGI_FLUSH);
}
EXPORT_SYMBOL_GPL(abox_flush_cache);

int abox_ipc_send(struct rproc *rproc, const struct abox_ipc_msg *msg, size_t size)
{
	struct exynos_abox *abox;
	void __iomem *q, *cq, *dq;
	struct abox_amsg_cmd cmd = {};
	u32 cidx_e, didx_e, dlen, dsize;
	unsigned long flags;

	if (!rproc || !msg || size < sizeof(u32) * 2 || size > sizeof(*msg))
		return -EINVAL;

	abox = rproc->priv;
	if (!abox || !abox->dram)
		return -ENODEV;

	if (msg->ipcid == ABOX_IPC_PCMPLAYBACK)
		size = min_t(size_t, size, 0x60);

	q = abox->dram + ABOX_TX_RING_OFF;
	cq = q;
	dq = q + sizeof(struct abox_amsg_cq);
	dsize = sizeof(u32) + size;

	spin_lock_irqsave(&abox->tx_lock, flags);

	cidx_e = readl(cq + offsetof(struct abox_amsg_cq, idx_e));
	didx_e = readl(dq + offsetof(struct abox_amsg_dq, idx_e));
	dlen = readl(dq + offsetof(struct abox_amsg_dq, len));
	if (!dlen)
		dlen = ABOX_RING_TOTAL_SIZE - sizeof(struct abox_amsg_cq) -
		       offsetof(struct abox_amsg_dq, elem);

	if (cidx_e >= ABOX_RING_CMDS)
		cidx_e = 0;
	if (didx_e + dsize > dlen)
		didx_e = 0;

	writel(size, dq + offsetof(struct abox_amsg_dq, elem) + didx_e);
	memcpy_toio(dq + offsetof(struct abox_amsg_dq, elem) + didx_e + sizeof(u32),
		    msg, size);

	cmd.id = msg->ipcid;
	if (msg->ipcid == ABOX_IPC_SYSTEM ||
	    msg->ipcid == ABOX_IPC_ABOX_CONFIG) {
		cmd.cmd = msg->system.msgtype;
		cmd.arg[0] = msg->system.param1;
		cmd.arg[1] = msg->system.param2;
		cmd.arg[2] = msg->system.param3;
	} else if (msg->ipcid == ABOX_IPC_PCMPLAYBACK) {
		cmd.cmd = msg->pcm.msgtype;
		cmd.arg[0] = msg->pcm.pcm_id;
	}
	cmd.data_idx = didx_e;
	cmd.time_put = ktime_get_ns();

	memcpy_toio(cq + offsetof(struct abox_amsg_cq, elem) + cidx_e * sizeof(cmd),
		    &cmd, sizeof(cmd));

	writel((didx_e + dsize) % dlen, dq + offsetof(struct abox_amsg_dq, idx_e));
	wmb();
	writel((cidx_e + 1) % ABOX_RING_CMDS, cq + offsetof(struct abox_amsg_cq, idx_e));
	wmb();

	abox_raise_sgi(abox, ABOX_SGI_IPC);

	spin_unlock_irqrestore(&abox->tx_lock, flags);

	return 0;
}
EXPORT_SYMBOL_GPL(abox_ipc_send);

int abox_ipc_register_handler(struct rproc *rproc, u32 ipcid,
			      abox_ipc_handler_t handler, void *priv)
{
	struct exynos_abox *abox;
	struct abox_ipc_cb *cb;
	unsigned long flags;

	if (!rproc || !handler)
		return -EINVAL;

	abox = rproc->priv;
	cb = kzalloc(sizeof(*cb), GFP_KERNEL);
	if (!cb)
		return -ENOMEM;

	cb->ipcid = ipcid;
	cb->handler = handler;
	cb->priv = priv;

	spin_lock_irqsave(&abox->cb_lock, flags);
	list_add_tail(&cb->node, &abox->callbacks);
	spin_unlock_irqrestore(&abox->cb_lock, flags);

	return 0;
}
EXPORT_SYMBOL_GPL(abox_ipc_register_handler);

void abox_ipc_unregister_handler(struct rproc *rproc, u32 ipcid,
				 abox_ipc_handler_t handler)
{
	struct exynos_abox *abox;
	struct abox_ipc_cb *cb, *tmp;
	unsigned long flags;

	if (!rproc || !handler)
		return;

	abox = rproc->priv;
	spin_lock_irqsave(&abox->cb_lock, flags);
	list_for_each_entry_safe(cb, tmp, &abox->callbacks, node) {
		if (cb->ipcid == ipcid && cb->handler == handler) {
			list_del(&cb->node);
			kfree(cb);
		}
	}
	spin_unlock_irqrestore(&abox->cb_lock, flags);
}
EXPORT_SYMBOL_GPL(abox_ipc_unregister_handler);

static void abox_sysmmu_invalidate(struct exynos_abox *abox)
{
	unsigned int i;

	for (i = 0; i < ABOX_SYSMMU_VM_COUNT; i++)
		writel(1, abox->sysmmu + ABOX_SYSMMU_VM_BASE +
			  i * ABOX_SYSMMU_VM_STRIDE + ABOX_SYSMMU_CFG);
}

/**
 * abox_map_buffer() - make memory of the host visible to the DSP
 * @rproc: the DSP
 * @iova: address for the DSP, aligned to 1 MiB
 * @pa: physical address of the memory, aligned to 1 MiB
 * @size: size of the mapping, a multiple of 1 MiB
 *
 * The mapping is lost when the DSP stops. The DSP has to be running.
 */
int abox_map_buffer(struct rproc *rproc, u32 iova, phys_addr_t pa, size_t size)
{
	struct exynos_abox *abox = rproc->priv;
	unsigned int i;

	if (!abox->pgt)
		return -ENODEV;
	if (!IS_ALIGNED(iova | pa | size, SZ_1M) || !size ||
	    (u64)iova + size > (u64)ABOX_PGT_SIZE / sizeof(u32) * SZ_1M)
		return -EINVAL;

	for (i = 0; i < size / SZ_1M; i++)
		abox->pgt[(iova >> 20) + i] = ((pa + (u64)i * SZ_1M) >> 4) | 2;

	/* The page table has to be written before the SysMMU is told to reload it */
	wmb();
	abox_sysmmu_invalidate(abox);

	return 0;
}
EXPORT_SYMBOL_GPL(abox_map_buffer);

void abox_unmap_buffer(struct rproc *rproc, u32 iova, size_t size)
{
	struct exynos_abox *abox = rproc->priv;
	unsigned int i;

	if (!abox->pgt)
		return;

	for (i = 0; i < size / SZ_1M; i++)
		abox->pgt[(iova >> 20) + i] = 0;

	/* The page table has to be written before the SysMMU is told to reload it */
	wmb();
	abox_sysmmu_invalidate(abox);
}
EXPORT_SYMBOL_GPL(abox_unmap_buffer);

void abox_debug_dump(struct rproc *rproc)
{
	struct exynos_abox *abox = rproc ? rproc->priv : NULL;
	void __iomem *d;

	if (!abox || !abox->dram)
		return;
	d = abox->dram;
	dev_info(abox->dev, "dbg logmask: %08x %08x %08x %08x\n",
		 readl(d + 0x820160), readl(d + 0x820164),
		 readl(d + 0x820168), readl(d + 0x82016c));
	dev_info(abox->dev, "dbg q1: %08x %08x %08x %08x %08x %08x\n",
		 readl(d + 0x0df0d0), readl(d + 0x0df0d4),
		 readl(d + 0x0df0d8), readl(d + 0x0df0dc),
		 readl(d + 0x0df0e0), readl(d + 0x0df0e4));
	dev_info(abox->dev, "dbg tx: cq=%x/%x dq=%x/%x sol=%x,%x,%x,%x,%x tun=%x\n",
		 readl(d + 0x400000), readl(d + 0x400004),
		 readl(d + 0x401c08), readl(d + 0x401c0c),
		 readl(d + 0x81ef98), readl(d + 0x81ef9c),
		 readl(d + 0x81efa0), readl(d + 0x81efa4),
		 readl(d + 0x81efa8), readl(d + 0x0d00ac));
	dev_info(abox->dev, "dbg ipcid: %x:%x %x:%x %x:%x %x:%x %x:%x q1e0: %x %x %x %x\n",
		 readl(d + 0x81ee04), readl(d + 0x81ee08),
		 readl(d + 0x81ee10), readl(d + 0x81ee14),
		 readl(d + 0x81ee1c), readl(d + 0x81ee20),
		 readl(d + 0x81ee28), readl(d + 0x81ee2c),
		 readl(d + 0x81ee34), readl(d + 0x81ee38),
		 readl(d + 0x0df0e8), readl(d + 0x0df0ec),
		 readl(d + 0x0df0f0), readl(d + 0x0df0f4));
	dev_info(abox->dev, "dbg rdma5_cfg: en=%x buf=%x trig=%x rdma5: type=%x id=%x st=%x cnt=%x sz=%x dma=%x err=%x cb=%x ent_fl=%x\n",
		 readl(d + 0x602f08 + 5 * 116 + 0x00),
		 readl(d + 0x602f08 + 5 * 116 + 0x04),
		 readl(d + 0x602f08 + 5 * 116 + 0x10),
		 readl(d + 0x600280 + 0x00),
		 readl(d + 0x600280 + 0x04),
		 readl(d + 0x600280 + 0x18),
		 readl(d + 0x600280 + 0x20),
		 readl(d + 0x600280 + 0x24),
		 readl(d + 0x600280 + 0x28),
		 readl(d + 0x600280 + 0x50),
		 readl(d + 0x600280 + 0x74),
		 readl(d + 0x79a810 + 5 * 392 + 0xa8));
	{
		u32 wr = readl(d + 0x300000);
		u32 rd = readl(d + 0x300004);
		u32 sz = readl(d + 0x300008);
		u32 start = wr > 32768 ? wr - 32768 : 0;
		char buf[256];
		u32 p = 0;

		dev_info(abox->dev, "dbg loghdr: wr=%u rd=%u sz=%u\n", wr, rd, sz);
		if (sz > 0 && sz <= 0x100000 && wr <= sz) {
			u32 i;

			for (i = start; i < wr; i++) {
				char c = readb(d + 0x300010 + i);

				if (c == '\n' || c == '\0' || p >= sizeof(buf) - 1) {
					if (p > 0) {
						buf[p] = '\0';
						if (!strstr(buf, "Magic Code") &&
						    !strstr(buf, "heartbeat") &&
						    !strstr(buf, "[I: OS]"))
							dev_info(abox->dev, "dsp: %s\n", buf);
						p = 0;
					}
				} else if (c >= 0x20 && c < 0x7f) {
					buf[p++] = c;
				}
			}
			if (p > 0) {
				buf[p] = '\0';
				dev_info(abox->dev, "dsp: %s\n", buf);
			}
		}
	}
}
EXPORT_SYMBOL_GPL(abox_debug_dump);

static int abox_send_system_msg(struct exynos_abox *abox, enum abox_system_msg type,
				s32 p1, s32 p2, s32 p3, u64 b0, u64 b1)
{
	struct abox_ipc_msg *msg;
	int ret;

	msg = kzalloc(sizeof(*msg), GFP_KERNEL);
	if (!msg)
		return -ENOMEM;

	msg->ipcid = ABOX_IPC_SYSTEM;
	msg->task_id = 0;
	msg->system.msgtype = type;
	msg->system.param1 = p1;
	msg->system.param2 = p2;
	msg->system.param3 = p3;
	memcpy(&msg->system.bundle[0], &b0, sizeof(b0));
	memcpy(&msg->system.bundle[8], &b1, sizeof(b1));

	ret = abox_ipc_send(abox->rproc, msg, sizeof(*msg));
	kfree(msg);

	return ret;
}

static void abox_dispatch_rx(struct exynos_abox *abox, const struct abox_ipc_msg *msg,
			     size_t size)
{
	struct abox_ipc_cb *cb;
	unsigned long flags;

	if (msg->ipcid == ABOX_IPC_SYSTEM) {
		dev_info(abox->dev, "rx sys msg=%u p=(%d,%d,%d)\n",
			 msg->system.msgtype, msg->system.param1,
			 msg->system.param2, msg->system.param3);
		switch (msg->system.msgtype) {
		case ABOX_SYSTEM_BOOT_DONE:
			complete(&abox->boot_done);
			break;
		case ABOX_SYSTEM_CHANGE_GEAR:
			abox_send_system_msg(abox, ABOX_SYSTEM_CHANGED_GEAR,
					     msg->system.param1, 0, 0, 0, 0);
			break;
		case ABOX_SYSTEM_REPORT_FAULT:
			dev_err(abox->dev, "DSP reported fault (%d, %d, %d)\n",
				msg->system.param1, msg->system.param2,
				msg->system.param3);
			break;
		default:
			break;
		}
	}

	spin_lock_irqsave(&abox->cb_lock, flags);
	list_for_each_entry(cb, &abox->callbacks, node) {
		if (cb->ipcid == msg->ipcid)
			cb->handler(cb->priv, msg, size);
	}
	spin_unlock_irqrestore(&abox->cb_lock, flags);
}

static irqreturn_t abox_irq_thread(int irq, void *data)
{
	struct exynos_abox *abox = data;
	void __iomem *q = abox->dram + ABOX_RX_RING_OFF;
	void __iomem *cq = q;
	void __iomem *dq = q + sizeof(struct abox_amsg_cq);
	struct abox_ipc_msg *msg;
	u32 idx_s, idx_e, dlen;

	if (!abox->dram)
		return IRQ_NONE;

	if (irq) {
		u32 iar = 0;

		while (!abox_gic_smc_read(abox->gicc_pa + ABOX_GICC_IAR, &iar) &&
		       (iar & 0x3ff) < ABOX_GIC_SPURIOUS_ID) {
			abox_gic_smc_write(abox->gicc_pa + ABOX_GICC_EOIR, iar);
		}
	}

	msg = kzalloc(sizeof(*msg), GFP_KERNEL);
	if (!msg)
		return IRQ_HANDLED;

	idx_s = readl(cq + offsetof(struct abox_amsg_cq, idx_s));
	idx_e = readl(cq + offsetof(struct abox_amsg_cq, idx_e));
	dlen = readl(dq + offsetof(struct abox_amsg_dq, len));
	if (!dlen)
		dlen = ABOX_RING_TOTAL_SIZE - sizeof(struct abox_amsg_cq) -
		       offsetof(struct abox_amsg_dq, elem);

	if (idx_s >= ABOX_RING_CMDS || idx_e >= ABOX_RING_CMDS) {
		dev_warn(abox->dev, "invalid RX ring indices: %u %u\n", idx_s, idx_e);
		kfree(msg);
		return IRQ_HANDLED;
	}

	while (idx_s != idx_e) {
		struct abox_amsg_cmd cmd;
		void __iomem *d;
		u32 size;

		rmb();
		memcpy_fromio(&cmd, cq + offsetof(struct abox_amsg_cq, elem) +
			      idx_s * sizeof(cmd), sizeof(cmd));

		d = dq + offsetof(struct abox_amsg_dq, elem) + cmd.data_idx;
		size = readl(d);
		if (size > sizeof(*msg))
			size = sizeof(*msg);

		memset(msg, 0, sizeof(*msg));
		memcpy_fromio(msg, d + sizeof(u32), size);

		abox_dispatch_rx(abox, msg, size);

		idx_s = (idx_s + 1) % ABOX_RING_CMDS;
		writel((cmd.data_idx + sizeof(u32) + size) % dlen,
		       dq + offsetof(struct abox_amsg_dq, idx_s));
		wmb();
		writel(idx_s, cq + offsetof(struct abox_amsg_cq, idx_s));
	}

	kfree(msg);
	return IRQ_HANDLED;
}

static int abox_sysmmu_setup(struct exynos_abox *abox)
{
	resource_size_t map_size = min_t(resource_size_t, abox->dram_size,
					 ABOX_DRAM_MAP_SIZE);
	phys_addr_t vss_pa;
	unsigned int i;

	if (abox->dram_size < 0x2000000 + ABOX_VSS_SIZE)
		return -ENOMEM;

	abox->pgt = dma_alloc_coherent(abox->dev, ABOX_PGT_SIZE, &abox->pgt_dma,
				       GFP_KERNEL);
	if (!abox->pgt)
		return -ENOMEM;

	vss_pa = abox->dram_pa + 0x2000000;
	memset_io(abox->dram + 0x2000000, 0, ABOX_VSS_SIZE);

	for (i = 0; i < map_size / SZ_1M; i++)
		abox->pgt[(ABOX_IOVA_DRAM >> 20) + i] =
			((abox->dram_pa + (u64)i * SZ_1M) >> 4) | 2;

	for (i = 0; i < ABOX_VSS_SIZE / SZ_1M; i++)
		abox->pgt[(ABOX_IOVA_VSS >> 20) + i] =
			((vss_pa + (u64)i * SZ_1M) >> 4) | 2;

	wmb();

	for (i = 0; i < ABOX_SYSMMU_VM_COUNT; i++) {
		void __iomem *vm = abox->sysmmu + ABOX_SYSMMU_VM_BASE +
				   i * ABOX_SYSMMU_VM_STRIDE;

		writel(abox->pgt_dma >> 12, vm + ABOX_SYSMMU_FLPT_BASE);
		writel(1, vm + ABOX_SYSMMU_CFG);
		writel(BIT(5) | BIT(0), vm + ABOX_SYSMMU_CTRL);
	}

	return 0;
}

static void abox_sysmmu_teardown(struct exynos_abox *abox)
{
	unsigned int i;

	for (i = 0; i < ABOX_SYSMMU_VM_COUNT; i++) {
		void __iomem *vm = abox->sysmmu + ABOX_SYSMMU_VM_BASE +
				   i * ABOX_SYSMMU_VM_STRIDE;

		writel(0, vm + ABOX_SYSMMU_CTRL);
	}

	if (abox->pgt) {
		dma_free_coherent(abox->dev, ABOX_PGT_SIZE, abox->pgt, abox->pgt_dma);
		abox->pgt = NULL;
	}
}

static int abox_rproc_prepare(struct rproc *rproc)
{
	struct exynos_abox *abox = rproc->priv;
	int ret;

	ret = pm_runtime_resume_and_get(abox->dev);
	if (ret < 0)
		return ret;

	ret = abox_sysmmu_setup(abox);
	if (ret < 0) {
		pm_runtime_put_sync(abox->dev);
		return ret;
	}

	return 0;
}

static int abox_rproc_unprepare(struct rproc *rproc)
{
	struct exynos_abox *abox = rproc->priv;

	abox_sysmmu_teardown(abox);
	pm_runtime_put_sync(abox->dev);

	return 0;
}

static int abox_rproc_load(struct rproc *rproc, const struct firmware *fw)
{
	struct exynos_abox *abox = rproc->priv;
	const struct firmware *dram_fw;
	resource_size_t map_size = min_t(resource_size_t, abox->dram_size,
					 ABOX_DRAM_MAP_SIZE);
	int ret;

	if (fw->size > ABOX_SRAM_SIZE) {
		dev_err(abox->dev, "SRAM firmware too large: %zu\n", fw->size);
		return -EINVAL;
	}

	ret = request_firmware(&dram_fw, abox->fw_dram_name, abox->dev);
	if (ret) {
		dev_err(abox->dev, "failed to load %s: %d\n",
			abox->fw_dram_name, ret);
		return ret;
	}

	if (dram_fw->size > map_size) {
		dev_err(abox->dev, "DRAM firmware too large: %zu\n", dram_fw->size);
		release_firmware(dram_fw);
		return -EINVAL;
	}

	memset_io(abox->dram, 0, min_t(resource_size_t, map_size, ABOX_DRAM_ZERO_SIZE));
	memcpy_toio(abox->dram, dram_fw->data, dram_fw->size);
	release_firmware(dram_fw);

	memset_io(abox->sram, 0, ABOX_SRAM_SIZE);
	memcpy_toio(abox->sram, fw->data, fw->size);

	return 0;
}

static int abox_rproc_parse_fw(struct rproc *rproc, const struct firmware *fw)
{
	return 0;
}

static int abox_rproc_sanity_check(struct rproc *rproc, const struct firmware *fw)
{
	return 0;
}

static u64 abox_rproc_get_boot_addr(struct rproc *rproc, const struct firmware *fw)
{
	return ABOX_IOVA_DRAM;
}

static int abox_rproc_start(struct rproc *rproc)
{
	struct exynos_abox *abox = rproc->priv;
	unsigned long timeout;
	u32 val;

	reinit_completion(&abox->boot_done);

	regmap_write(abox->pmu, ABOX_PMU_SILENT_RESET, 0);
	regmap_update_bits(abox->pmu, ABOX_PMU_PAD_RETENTION,
			   ABOX_PMU_PAD_RET_REL, ABOX_PMU_PAD_RET_REL);

	val = readl(abox->sysreg + ABOX_SYSREG_ACP_CTRL);
	writel(val & ~ABOX_SYSREG_ACP_DIS, abox->sysreg + ABOX_SYSREG_ACP_CTRL);

	abox_gic_smc_write(abox->gicc_pa + ABOX_GICC_PMR, 0xff);
	abox_gic_smc_write(abox->gicd_pa + ABOX_GICD_CTLR, 3);
	abox_gic_smc_write(abox->gicc_pa + ABOX_GICC_CTLR, 3);

	regmap_update_bits(abox->pmu, ABOX_PMU_CORE0_CTRL0, BIT(0), BIT(0));
	regmap_update_bits(abox->pmu, ABOX_PMU_CORE0_CTRL1, BIT(0), BIT(0));
	regmap_update_bits(abox->pmu, ABOX_PMU_CORE0_CTRL2, BIT(0), BIT(0));

	timeout = wait_for_completion_timeout(&abox->boot_done,
						msecs_to_jiffies(ABOX_BOOT_TIMEOUT_MS));
	if (!timeout) {
		u32 rx_idx_e = readl(abox->dram + ABOX_RX_RING_OFF +
				     offsetof(struct abox_amsg_cq, idx_e));

		dev_err(abox->dev,
			"timed out waiting for DSP boot-done (rx_idx_e=%u gicd=%08x igrp0=%08x ispend0=%08x gicc=%08x hppir=%08x)\n",
			rx_idx_e,
			readl(abox->gicd + ABOX_GICD_CTLR),
			readl(abox->gicd + ABOX_GICD_IGROUPR0),
			readl(abox->gicd + ABOX_GICD_ISPENDR0),
			readl(abox->gicc + ABOX_GICC_CTLR),
			readl(abox->gicc + ABOX_GICC_HPPIR));
		if (rx_idx_e) {
			dev_warn(abox->dev,
				 "DSP wrote RX ring without IRQ; draining manually\n");
			abox_irq_thread(0, abox);
			if (completion_done(&abox->boot_done))
				goto booted;
		}
		regmap_update_bits(abox->pmu, ABOX_PMU_CORE0_CTRL0, BIT(0), 0);
		regmap_update_bits(abox->pmu, ABOX_PMU_CORE0_CTRL1, BIT(0), 0);
		regmap_update_bits(abox->pmu, ABOX_PMU_CORE0_CTRL2, BIT(0), 0);
		return -ETIMEDOUT;
	}

booted:
	abox_send_system_msg(abox, ABOX_SYSTEM_RESUME, 0, 0, 0, ktime_get_ns(), 0);
	abox_send_system_msg(abox, ABOX_SYSTEM_CHANGED_GEAR,
			     ABOX_DEFAULT_GEAR_KHZ, 0, 0, 0, 0);

	return 0;
}

static int abox_rproc_stop(struct rproc *rproc)
{
	struct exynos_abox *abox = rproc->priv;

	abox_send_system_msg(abox, ABOX_SYSTEM_SUSPEND, 0, 0, 0, 0, 0);
	abox_raise_sgi(abox, ABOX_SGI_FLUSH);
	usleep_range(5000, 6000);

	abox_gic_smc_write(abox->gicc_pa + ABOX_GICC_CTLR, 0);
	abox_gic_smc_write(abox->gicd_pa + ABOX_GICD_CTLR, 0);

	regmap_update_bits(abox->pmu, ABOX_PMU_CORE0_CTRL0, BIT(0), 0);
	regmap_update_bits(abox->pmu, ABOX_PMU_CORE0_CTRL1, BIT(0), 0);
	regmap_update_bits(abox->pmu, ABOX_PMU_CORE0_CTRL2, BIT(0), 0);

	return 0;
}

static const struct rproc_ops abox_rproc_ops = {
	.prepare	= abox_rproc_prepare,
	.unprepare	= abox_rproc_unprepare,
	.start		= abox_rproc_start,
	.stop		= abox_rproc_stop,
	.load		= abox_rproc_load,
	.parse_fw	= abox_rproc_parse_fw,
	.sanity_check	= abox_rproc_sanity_check,
	.get_boot_addr	= abox_rproc_get_boot_addr,
};

#define ABOX_LOG_OFF		0x200000
#define ABOX_LOG_SIZE		0x200000

static ssize_t log_read(struct file *f, struct kobject *kobj,
			const struct bin_attribute *attr, char *buf,
			loff_t off, size_t count)
{
	struct device *dev = kobj_to_dev(kobj);
	struct rproc *rproc = dev_get_drvdata(dev);
	struct exynos_abox *abox = rproc->priv;

	if (!abox || !abox->dram || off >= ABOX_LOG_SIZE)
		return 0;
	if (off == 0) {
		abox_raise_sgi(abox, ABOX_SGI_FLUSH);
		usleep_range(2000, 3000);
	}
	if (off + count > ABOX_LOG_SIZE)
		count = ABOX_LOG_SIZE - off;
	memcpy_fromio(buf, abox->dram + ABOX_LOG_OFF + off, count);
	return count;
}
static const BIN_ATTR_RO(log, ABOX_LOG_SIZE);

static int exynos_abox_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct device_node *np = dev->of_node;
	struct device_node *mem_np;
	struct reserved_mem *rmem;
	struct exynos_abox *abox;
	struct rproc *rproc;
	const char *fw_sram_name, *fw_dram_name;
	struct resource *res;
	int ret;

	ret = of_property_read_string_index(np, "firmware-name", 0, &fw_sram_name);
	if (ret)
		return dev_err_probe(dev, ret, "missing SRAM firmware-name\n");

	ret = of_property_read_string_index(np, "firmware-name", 1, &fw_dram_name);
	if (ret)
		return dev_err_probe(dev, ret, "missing DRAM firmware-name\n");

	mem_np = of_parse_phandle(np, "memory-region", 0);
	if (!mem_np)
		return dev_err_probe(dev, -EINVAL, "missing memory-region\n");
	rmem = of_reserved_mem_lookup(mem_np);
	of_node_put(mem_np);
	if (!rmem)
		return dev_err_probe(dev, -EINVAL, "failed to look up memory-region\n");

	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(40));
	if (ret)
		return ret;

	rproc = devm_rproc_alloc(dev, dev_name(dev), &abox_rproc_ops,
				 fw_sram_name, sizeof(*abox));
	if (!rproc)
		return -ENOMEM;

	rproc->auto_boot = false;
	abox = rproc->priv;
	abox->dev = dev;
	abox->rproc = rproc;
	abox->fw_dram_name = fw_dram_name;
	abox->dram_pa = rmem->base;
	abox->dram_size = rmem->size;
	init_completion(&abox->boot_done);
	spin_lock_init(&abox->tx_lock);
	spin_lock_init(&abox->cb_lock);
	INIT_LIST_HEAD(&abox->callbacks);

	abox->pmu = syscon_regmap_lookup_by_phandle(np, "samsung,pmu-syscon");
	if (IS_ERR(abox->pmu))
		return dev_err_probe(dev, PTR_ERR(abox->pmu),
				     "failed to look up PMU syscon\n");

	abox->sram = devm_platform_ioremap_resource_byname(pdev, "sram");
	if (IS_ERR(abox->sram))
		return PTR_ERR(abox->sram);

	abox->sysreg = devm_platform_ioremap_resource_byname(pdev, "sysreg");
	if (IS_ERR(abox->sysreg))
		return PTR_ERR(abox->sysreg);

	res = platform_get_resource_byname(pdev, IORESOURCE_MEM, "gicd");
	if (!res)
		return -EINVAL;
	abox->gicd_pa = res->start;
	abox->gicd = devm_ioremap_resource(dev, res);
	if (IS_ERR(abox->gicd))
		return PTR_ERR(abox->gicd);

	res = platform_get_resource_byname(pdev, IORESOURCE_MEM, "gicc");
	if (!res)
		return -EINVAL;
	abox->gicc_pa = res->start;
	abox->gicc = devm_ioremap_resource(dev, res);
	if (IS_ERR(abox->gicc))
		return PTR_ERR(abox->gicc);

	abox->sysmmu = devm_platform_ioremap_resource_byname(pdev, "sysmmu");
	if (IS_ERR(abox->sysmmu))
		return PTR_ERR(abox->sysmmu);

	abox->dram = devm_ioremap_wc(dev, abox->dram_pa,
				     min_t(resource_size_t, abox->dram_size,
					   ABOX_DRAM_MAP_SIZE));
	if (!abox->dram)
		return -ENOMEM;

	abox->irq = platform_get_irq(pdev, 0);
	if (abox->irq < 0)
		return abox->irq;

	ret = devm_request_threaded_irq(dev, abox->irq, NULL, abox_irq_thread,
					IRQF_ONESHOT, dev_name(dev), abox);
	if (ret)
		return dev_err_probe(dev, ret, "failed to request IRQ\n");

	pm_runtime_enable(dev);
	platform_set_drvdata(pdev, rproc);

	if (device_create_bin_file(dev, &bin_attr_log))
		dev_warn(dev, "failed to create log sysfs file\n");

	ret = devm_rproc_add(dev, rproc);
	if (ret) {
		device_remove_bin_file(dev, &bin_attr_log);
		pm_runtime_disable(dev);
		return dev_err_probe(dev, ret, "failed to register remoteproc\n");
	}

	return 0;
}

static void exynos_abox_remove(struct platform_device *pdev)
{
	device_remove_bin_file(&pdev->dev, &bin_attr_log);
	pm_runtime_disable(&pdev->dev);
}

static const struct of_device_id exynos_abox_of_match[] = {
	{ .compatible = "samsung,exynos2400-abox" },
	{ }
};
MODULE_DEVICE_TABLE(of, exynos_abox_of_match);

static struct platform_driver exynos_abox_driver = {
	.probe = exynos_abox_probe,
	.remove = exynos_abox_remove,
	.driver = {
		.name = "exynos-abox-rproc",
		.of_match_table = exynos_abox_of_match,
	},
};
module_platform_driver(exynos_abox_driver);

MODULE_AUTHOR("Nitescu Ion Laurentiu <me@nyl.ro>");
MODULE_DESCRIPTION("Samsung Exynos2400 ABOX audio DSP remoteproc driver");
MODULE_LICENSE("GPL");

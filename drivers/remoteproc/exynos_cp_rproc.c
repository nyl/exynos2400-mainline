// SPDX-License-Identifier: GPL-2.0-only
/*
 * Remote processor driver for Samsung Exynos 2400 integrated Shannon CP (s5153ap).
 */

#include <linux/arm-smccc.h>
#include <linux/auxiliary_bus.h>
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/firmware.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/mailbox_client.h>
#include <linux/mfd/syscon.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/of_reserved_mem.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/remoteproc.h>
#include <linux/sched.h>
#include <linux/sizes.h>
#include <linux/slab.h>
#include <linux/soc/samsung/exynos-cp.h>
#include <linux/spinlock.h>
#include <linux/workqueue.h>

#include "remoteproc_internal.h"

#define EXYNOS_CP_SMC_BOOT 0x82000700
#define EXYNOS_CP_SMC_CLK 0x82001011
#define EXYNOS_CP_SSS_CLK_EN 0
#define EXYNOS_CP_SSS_CLK_DIS 1

#define EXYNOS_CP_MODE_NORMAL 0
#define EXYNOS_CP_MODE_RE_INIT 2
#define EXYNOS_CP_MODE_RAM_LOG 5
#define EXYNOS_CP_MODE_TOC_CHECK 7
#define EXYNOS_CP_MODE_CHECK_CONT 8
#define EXYNOS_CP_MODE_SET_BAAW 0x0b
#define EXYNOS_CP_PKTPROC_CP_BASE 0x0a90800000ULL
#define EXYNOS_CP_PKTPROC_IOVA_BASE 0x0a90000000ULL
#define EXYNOS_CP_PKTPROC_BAAW_SIZE 0x08000000ULL
#define EXYNOS_CP_SYSMMU_PHYS 0x22ad0000ULL
#define EXYNOS_CP_SYSMMU_SIZE 0x10000
#define EXYNOS_CP_SYSMMU_DEFAULT_STREAM 0x06060008U
#define EXYNOS_CP_SYSMMU_QOS 0xfU
#define EXYNOS_CP_RET_CHECKING 0x100
#define EXYNOS_CP_RET_ALREADY_ON 0x10

#define EXYNOS_CP_PMU_CONFIG 0x3900
#define EXYNOS_CP_PMU_STATUS 0x3904
#define EXYNOS_CP_PMU_STATES 0x3908
#define EXYNOS_CP_PMU_OPTION 0x390c
#define EXYNOS_CP_PMU_CTRL_S 0x3914
#define EXYNOS_CP_PMU_OUT 0x3920
#define EXYNOS_CP_PMU_IN 0x3924
#define EXYNOS_CP_PMU_INT_EN 0x3934
#define EXYNOS_CP_PMU_V_PWREN 0x3d78
#define EXYNOS_CP_PMU_VGPIO_TX_MON 0x3d84
#define EXYNOS_CP_PMU_ATOMIC_WR_OFF 0xc000

#define EXYNOS_CP_LOAD_BASE 0x40000000U
#define EXYNOS_CP_IPC_LOG_OFF 0x7ff000
#define EXYNOS_CP_MAX_TOC_ENTRIES 16
#define EXYNOS_CP_CHECK_MAX_POLLS 4096

struct exynos_cp_toc_entry {
	char name[12];
	__le32 bin_off;
	__le32 load_addr;
	__le32 size;
	__le32 crc;
	__le32 entry_id;
} __packed;

struct exynos_cp_rproc {
	struct device *dev;
	struct rproc *rproc;
	struct regmap *pmu;
	void __iomem *ap2cp_cfg;
	void __iomem *sysmmu;
	u32 *sysmmu_pt;
	dma_addr_t sysmmu_pt_dma;
	bool sysmmu_enabled;
	void *cp_mem;
	phys_addr_t cp_phys;
	size_t cp_size;
	void *ipc_mem;
	phys_addr_t ipc_phys;
	size_t ipc_size;
	struct mbox_client mbox_cl;
	struct mbox_chan *mbox_msg;
	struct exynos_cp_aux_dev *aux;
	struct work_struct aux_work;
	spinlock_t aux_lock;
	u32 boot_size;
	u32 main_off;
	u32 main_size;
	u32 vss_off;
	u32 vss_size;
	u32 nv_off;
	u32 nv_size;
	int reset_req_irq;
	bool reset_req_irq_disabled;
};

static unsigned long exynos_cp_smc(u64 a0, u64 a1, u64 a2, u64 a3, u64 a4)
{
	struct arm_smccc_res res;

	arm_smccc_smc(a0, a1, a2, a3, a4, 0, 0, 0, &res);
	return res.a0;
}

static unsigned long exynos_cp_smc_boot_call(struct exynos_cp_rproc *cp,
					     u64 mode, u64 p2, u64 p3)
{
	unsigned long ret;

	exynos_cp_smc(EXYNOS_CP_SMC_CLK, EXYNOS_CP_SSS_CLK_EN, 0, 0, 0);
	ret = exynos_cp_smc(EXYNOS_CP_SMC_BOOT, mode, p2, p3, 0);
	exynos_cp_smc(EXYNOS_CP_SMC_CLK, EXYNOS_CP_SSS_CLK_DIS, 0, 0, 0);

	dev_info(cp->dev, "SMC mode=0x%llx p2=0x%llx p3=0x%llx -> 0x%lx\n",
		 mode, p2, p3, ret);
	return ret;
}

static void exynos_cp_aux_release(struct device *dev)
{
	struct auxiliary_device *adev = to_auxiliary_dev(dev);
	struct exynos_cp_aux_dev *aux = to_exynos_cp_aux_dev(adev);

	kfree(aux);
}

static int exynos_cp_aux_add(struct exynos_cp_rproc *cp)
{
	struct exynos_cp_aux_dev *aux;
	unsigned long flags;
	int ret;

	if (cp->aux)
		return 0;

	aux = kzalloc(sizeof(*aux), GFP_KERNEL);
	if (!aux)
		return -ENOMEM;

	aux->adev.name = "wwan";
	aux->adev.id = 0;
	aux->adev.dev.parent = cp->dev;
	aux->adev.dev.release = exynos_cp_aux_release;
	aux->ipc_mem = cp->ipc_mem;
	aux->ipc_phys = cp->ipc_phys;
	aux->ipc_size = cp->ipc_size;
	aux->mbox_msg = cp->mbox_msg;

	ret = auxiliary_device_init(&aux->adev);
	if (ret) {
		kfree(aux);
		return ret;
	}

	spin_lock_irqsave(&cp->aux_lock, flags);
	cp->aux = aux;
	spin_unlock_irqrestore(&cp->aux_lock, flags);

	ret = auxiliary_device_add(&aux->adev);
	if (ret) {
		spin_lock_irqsave(&cp->aux_lock, flags);
		cp->aux = NULL;
		spin_unlock_irqrestore(&cp->aux_lock, flags);
		auxiliary_device_uninit(&aux->adev);
		return ret;
	}

	return 0;
}

static void exynos_cp_aux_work(struct work_struct *work)
{
	struct exynos_cp_rproc *cp =
		container_of(work, struct exynos_cp_rproc, aux_work);
	int ret;

	ret = exynos_cp_aux_add(cp);
	if (ret)
		dev_err(cp->dev, "failed to add auxiliary wwan device: %d\n",
			ret);
}

static void exynos_cp_aux_del(struct exynos_cp_rproc *cp)
{
	struct exynos_cp_aux_dev *aux;
	unsigned long flags;

	spin_lock_irqsave(&cp->aux_lock, flags);
	aux = cp->aux;
	cp->aux = NULL;
	spin_unlock_irqrestore(&cp->aux_lock, flags);

	if (aux) {
		auxiliary_device_delete(&aux->adev);
		auxiliary_device_uninit(&aux->adev);
	}
}

static void exynos_cp_mbox_rx(struct mbox_client *cl, void *msg)
{
	struct exynos_cp_rproc *cp =
		container_of(cl, struct exynos_cp_rproc, mbox_cl);
	void (*cb)(void *priv, u32 val) = NULL;
	void *priv = NULL;
	unsigned long flags;

	spin_lock_irqsave(&cp->aux_lock, flags);
	if (cp->aux && cp->aux->rx_cb) {
		cb = cp->aux->rx_cb;
		priv = cp->aux->rx_priv;
	}
	spin_unlock_irqrestore(&cp->aux_lock, flags);

	if (cb)
		cb(priv, readl(cp->ipc_mem + 0xc4));
	else
		dev_info(cp->dev, "CP2AP mailbox doorbell IRQ received (cmsg=0x%x)\n",
			 readl(cp->ipc_mem + 0xc4));
}

static irqreturn_t exynos_cp_reset_req_irq(int irq, void *data)
{
	struct exynos_cp_rproc *cp = data;

	disable_irq_nosync(irq);
	cp->reset_req_irq_disabled = true;
	dev_warn(cp->dev,
		 "CP RESET_REQ interrupt received (disabling IRQ %d until next boot)\n",
		 irq);
	return IRQ_HANDLED;
}

static int exynos_cp_parse_fw(struct rproc *rproc, const struct firmware *fw)
{
	struct exynos_cp_rproc *cp = rproc->priv;
	const struct exynos_cp_toc_entry *toc;
	unsigned int i;

	if (fw->size < sizeof(*toc) * 6)
		return -EINVAL;

	toc = (const struct exynos_cp_toc_entry *)fw->data;
	cp->boot_size = 0;
	cp->main_off = 0;
	cp->main_size = 0;
	cp->vss_off = 0;
	cp->vss_size = 0;
	cp->nv_off = 0;
	cp->nv_size = 0;

	for (i = 0; i < EXYNOS_CP_MAX_TOC_ENTRIES; i++) {
		u32 off = le32_to_cpu(toc[i].bin_off);
		u32 load = le32_to_cpu(toc[i].load_addr);
		u32 size = le32_to_cpu(toc[i].size);

		if (!toc[i].name[0])
			break;

		dev_info(cp->dev,
			 "TOC[%u] %.12s off=0x%x load=0x%x size=0x%x\n", i,
			 toc[i].name, off, load, size);

		if (!strncmp(toc[i].name, "BOOT", 4)) {
			cp->boot_size = size;
		} else if (!strncmp(toc[i].name, "MAIN", 4)) {
			cp->main_off = load - EXYNOS_CP_LOAD_BASE;
			cp->main_size = size;
		} else if (!strncmp(toc[i].name, "VSS", 3)) {
			cp->vss_off = load - EXYNOS_CP_LOAD_BASE;
			cp->vss_size = size;
		}

		if (!strcmp(toc[i].name, "NV")) {
			if (load >= EXYNOS_CP_LOAD_BASE &&
			    (load - EXYNOS_CP_LOAD_BASE) + size <= cp->cp_size) {
				cp->nv_off = load - EXYNOS_CP_LOAD_BASE;
				cp->nv_size = size;
			}
			continue;
		}
		if (!strcmp(toc[i].name, "OFFSET"))
			continue;

		if (off + size > fw->size || load < EXYNOS_CP_LOAD_BASE ||
		    (load - EXYNOS_CP_LOAD_BASE) + size > cp->cp_size) {
			dev_err(cp->dev, "TOC[%u] %.12s out of bounds\n", i,
				toc[i].name);
			return -EINVAL;
		}
	}

	if (!cp->boot_size || !cp->main_size)
		return -EINVAL;

	return 0;
}

static int exynos_cp_load(struct rproc *rproc, const struct firmware *fw)
{
	struct exynos_cp_rproc *cp = rproc->priv;
	const struct exynos_cp_toc_entry *toc =
		(const struct exynos_cp_toc_entry *)fw->data;
	unsigned int i;

	memset_io(cp->ipc_mem, 0, min_t(size_t, cp->ipc_size, SZ_1M));
	/* Initialize S24 IPC shared-memory header and offset table from dtbo_2.dts. */
	writel(0x424f4f54, cp->ipc_mem + 0x00); /* "BOOT" */
	writel(0xc0, cp->ipc_mem + 0x60); /* cmsg_offset */
	writel(0xf800, cp->ipc_mem + 0x64); /* srinfo_offset */
	writel(0x200, cp->ipc_mem + 0x68); /* clk_table_offset */
	writel(0x800, cp->ipc_mem + 0x6c); /* buff_desc_offset */
	writel(0xa0, cp->ipc_mem + 0x70); /* capability_offset */

	/* Clear CP bootloader log ring count so CP writes boot messages. */
	if (cp->ipc_size >= EXYNOS_CP_IPC_LOG_OFF + SZ_4K)
		writel(0, cp->ipc_mem + EXYNOS_CP_IPC_LOG_OFF);

	for (i = 0; i < EXYNOS_CP_MAX_TOC_ENTRIES; i++) {
		u32 off = le32_to_cpu(toc[i].bin_off);
		u32 load = le32_to_cpu(toc[i].load_addr);
		u32 size = le32_to_cpu(toc[i].size);

		if (!toc[i].name[0])
			break;
		if (!strcmp(toc[i].name, "NV") ||
		    !strcmp(toc[i].name, "OFFSET"))
			continue;

		memcpy(cp->cp_mem + (load - EXYNOS_CP_LOAD_BASE),
		       fw->data + off, size);
	}

	if (cp->nv_size) {
		const struct firmware *nv_fw;
		int ret;

		ret = firmware_request_nowarn(&nv_fw,
					      "samsung/exynos2400/e1s/nv_data.bin",
					      cp->dev);
		if (!ret) {
			size_t copy_len = min_t(size_t, nv_fw->size, cp->nv_size);

			memcpy(cp->cp_mem + cp->nv_off, nv_fw->data, copy_len);
			dev_info(cp->dev,
				 "loaded NV (%zu bytes) into cp_rmem+0x%x\n",
				 copy_len, cp->nv_off);
			release_firmware(nv_fw);
		} else {
			dev_warn(cp->dev,
				 "NV image not found (%d); CP may abort if NV is empty\n",
				 ret);
		}
	}

	/* Ensure all firmware bytes reach DRAM before EL3 checks signatures. */
	wmb();
	dev_info(cp->dev, "loaded TOC/BOOT/MAIN/VSS into cp_rmem\n");
	return 0;
}

static void exynos_cp_dump_pmu(struct exynos_cp_rproc *cp, const char *tag)
{
	u32 cfg = 0, status = 0, states = 0, opt = 0;
	u32 out = 0, in = 0, inten = 0, vpwren = 0, vgpio = 0;

	regmap_read(cp->pmu, EXYNOS_CP_PMU_CONFIG, &cfg);
	regmap_read(cp->pmu, EXYNOS_CP_PMU_STATUS, &status);
	regmap_read(cp->pmu, EXYNOS_CP_PMU_STATES, &states);
	regmap_read(cp->pmu, EXYNOS_CP_PMU_OPTION, &opt);
	regmap_read(cp->pmu, EXYNOS_CP_PMU_OUT, &out);
	regmap_read(cp->pmu, EXYNOS_CP_PMU_IN, &in);
	regmap_read(cp->pmu, EXYNOS_CP_PMU_INT_EN, &inten);
	regmap_read(cp->pmu, EXYNOS_CP_PMU_V_PWREN, &vpwren);
	regmap_read(cp->pmu, EXYNOS_CP_PMU_VGPIO_TX_MON, &vgpio);

	dev_info(
		cp->dev,
		"PMU(%s): cfg=0x%x stat=0x%x states=0x%x opt=0x%x out=0x%x in=0x%x inten=0x%x vpwren=0x%x vgpio=0x%x\n",
		tag, cfg, status, states, opt, out, in, inten, vpwren, vgpio);
}

static int exynos_cp_pmu_poll(struct exynos_cp_rproc *cp, u32 off, u32 mask,
			      u32 expected, unsigned int timeout_ms,
			      const char *name)
{
	u32 val = 0;
	int ret;

	ret = regmap_read_poll_timeout(cp->pmu, off, val,
				       (val & mask) == expected, 100,
				       timeout_ms * 1000);
	if (ret)
		dev_err(cp->dev,
			"PMU timeout waiting for %s (off=0x%x mask=0x%x exp=0x%x got=0x%x)\n",
			name, off, mask, expected, val);
	return ret;
}

static int exynos_cp_pmu_power_on(struct exynos_cp_rproc *cp)
{
	static const struct {
		u32 pwren_val;
		u32 mon_bit;
		const char *name;
	} pwren_seq[] = {
		{ 0x11, BIT(18), "VGPIO_TX_MON[18]" },
		{ 0x12, BIT(19), "VGPIO_TX_MON[19]" },
		{ 0x13, BIT(20), "VGPIO_TX_MON[20]" },
	};
	u32 stat = 0;
	int i, ret;

	regmap_read(cp->pmu, EXYNOS_CP_PMU_STATUS, &stat);
	if (stat & BIT(0))
		return 0;

	/* Match cal_cp_disable_dump_pc_no_pg followed by pmucal_cp_list.init. */
	regmap_update_bits(cp->pmu, EXYNOS_CP_PMU_OUT, BIT(16), 0);

	ret = regmap_update_bits(cp->pmu, EXYNOS_CP_PMU_CTRL_S, BIT(3), BIT(3));
	if (ret) {
		dev_err(cp->dev, "PMU write CP_CTRL_S failed: %d\n", ret);
		return ret;
	}

	for (i = 0; i < ARRAY_SIZE(pwren_seq); i++) {
		regmap_write(cp->pmu,
			     EXYNOS_CP_PMU_V_PWREN |
				     EXYNOS_CP_PMU_ATOMIC_WR_OFF,
			     pwren_seq[i].pwren_val);
		ret = exynos_cp_pmu_poll(cp, EXYNOS_CP_PMU_VGPIO_TX_MON,
					 pwren_seq[i].mon_bit,
					 pwren_seq[i].mon_bit, 100,
					 pwren_seq[i].name);
		if (ret)
			return ret;
		usleep_range(1000, 1200);
	}

	regmap_write(cp->pmu, EXYNOS_CP_PMU_CONFIG, 1);

	ret = exynos_cp_pmu_poll(cp, EXYNOS_CP_PMU_STATUS, BIT(0), BIT(0), 200,
				 "CP_STATUS[0]");
	if (ret)
		return ret;

	ret = exynos_cp_pmu_poll(cp, EXYNOS_CP_PMU_IN, BIT(4), BIT(4), 200,
				 "CP_IN[4]");
	if (ret)
		dev_warn(cp->dev, "CP_IN[4] did not assert (continuing)\n");

	return 0;
}

static int exynos_cp_sysmmu_enable(struct exynos_cp_rproc *cp)
{
	static const struct {
		u32 id;
		u32 scfg;
		u32 mcfg;
		u32 msid;
		u32 mmask;
	} streams[] = {
		{ 1, 0x0000001bU, 0x201U, 0x00U, 0x2aU },
		{ 2, 0x0201000bU, 0x301U, 0x20U, 0x2aU },
		{ 3, 0x0102001bU, 0x101U, 0x08U, 0x3eU },
		{ 4, 0x0303000bU, 0x301U, 0x28U, 0x3eU },
		{ 5, 0x0404000bU, 0x301U, 0x0cU, 0x3eU },
		{ 6, 0x0505000bU, 0x301U, 0x02U, 0x3eU },
		{ 7, 0x0505000bU, 0x301U, 0x06U, 0x3eU },
		{ 8, 0x0505000bU, 0x301U, 0x0aU, 0x3eU },
	};
	void __iomem *base;
	u32 ctrl, cfg;
	size_t n_mb, m;
	unsigned int i;
	int ret;

	if (!cp->sysmmu) {
		cp->sysmmu = devm_ioremap(cp->dev, EXYNOS_CP_SYSMMU_PHYS,
					  EXYNOS_CP_SYSMMU_SIZE);
		if (!cp->sysmmu)
			return -ENOMEM;
	}

	if (!cp->sysmmu_pt) {
		ret = dma_set_mask_and_coherent(cp->dev, DMA_BIT_MASK(36));
		if (ret) {
			dev_err(cp->dev, "failed to set 36-bit DMA mask: %d\n",
				ret);
			return ret;
		}
		cp->sysmmu_pt = dma_alloc_coherent(cp->dev, SZ_256K,
						   &cp->sysmmu_pt_dma,
						   GFP_KERNEL);
		if (!cp->sysmmu_pt)
			return -ENOMEM;
	}

	n_mb = cp->ipc_size >> 20;
	for (m = 0; m < n_mb; m++) {
		u64 iova = EXYNOS_CP_PKTPROC_IOVA_BASE + ((u64)m << 20);
		u64 pa = (u64)cp->ipc_phys + ((u64)m << 20);

		cp->sysmmu_pt[iova >> 20] = (u32)(pa >> 4) | 0x2U;
	}
	wmb();

	/* Access only NS SYSMMU_MODEM_S1 banks (+0x2000/+0x8000), never +0x0000. */
	base = cp->sysmmu;
	ctrl = readl_relaxed(base + 0x8000);
	cfg = readl_relaxed(base + 0x8408);
	cfg = (cfg & 0xfffff07fU) | (EXYNOS_CP_SYSMMU_QOS << 7) | 0x800U |
	      0x8000000U;
	writel_relaxed(cfg, base + 0x8408);
	writel_relaxed(0, base + 0x2ffc);
	writel_relaxed((readl_relaxed(base + 0x2000) & 0x100U) |
		       (EXYNOS_CP_SYSMMU_DEFAULT_STREAM & 0xffff007fU),
		       base + 0x2000);

	for (i = 0; i < ARRAY_SIZE(streams); i++) {
		u32 off = 0x2000 + (streams[i].id << 4);

		writel_relaxed((readl_relaxed(base + off) & 0x100U) |
			       (streams[i].scfg & 0xffff007fU),
			       base + off);
		writel_relaxed(streams[i].mcfg & 0x301U, base + off + 0x4);
		writel_relaxed(streams[i].msid, base + off + 0x8);
		writel_relaxed(streams[i].mmask, base + off + 0xc);
	}

	writel_relaxed((u32)(cp->sysmmu_pt_dma >> 12), base + 0x8404);
	writel(1, base + 0x8010);
	writel(ctrl | 0x5U, base + 0x8000);
	writel(ctrl | 0xdU, base + 0x8000);
	cp->sysmmu_enabled = true;

	dev_info(cp->dev,
		 "SYSMMU_MODEM_S1 enabled: pt=%pad iova=0x%llx -> pa=%pa size=%#zx ctrl=0x%x\n",
		 &cp->sysmmu_pt_dma, EXYNOS_CP_PKTPROC_IOVA_BASE,
		 &cp->ipc_phys, cp->ipc_size, readl(base + 0x8000));
	return 0;
}

static int exynos_cp_prepare(struct rproc *rproc)
{
	struct exynos_cp_rproc *cp = rproc->priv;
	unsigned long ret;
	int pmu_ret;

	pmu_ret = exynos_cp_pmu_power_on(cp);
	if (pmu_ret) {
		exynos_cp_dump_pmu(cp, "pmu-on-failed");
		return -EIO;
	}

	ret = exynos_cp_smc_boot_call(cp, EXYNOS_CP_MODE_RAM_LOG, 0, 0);
	if (ret && ret != EXYNOS_CP_RET_ALREADY_ON) {
		dev_err(cp->dev, "EL3 RAM_LOG check failed: 0x%lx\n", ret);
		return -EIO;
	}

	ret = exynos_cp_smc_boot_call(cp, EXYNOS_CP_MODE_RE_INIT, 0, 0);
	if (ret)
		dev_info(cp->dev, "EL3 RE_INIT returned 0x%lx (continuing)\n",
			 ret);

	ret = exynos_cp_smc_boot_call(cp, EXYNOS_CP_MODE_SET_BAAW,
				      EXYNOS_CP_PKTPROC_CP_BASE,
				      EXYNOS_CP_PKTPROC_BAAW_SIZE);
	if (ret)
		dev_warn(cp->dev, "EL3 SET_BAAW (0xb) returned 0x%lx (continuing)\n",
			 ret);

	pmu_ret = exynos_cp_sysmmu_enable(cp);
	if (pmu_ret)
		dev_warn(cp->dev, "SYSMMU_MODEM_S1 enable failed: %d\n",
			 pmu_ret);

	return 0;
}

static int exynos_cp_start(struct rproc *rproc)
{
	struct exynos_cp_rproc *cp = rproc->priv;
	unsigned long ret;
	int i;

	if (cp->reset_req_irq_disabled) {
		cp->reset_req_irq_disabled = false;
		enable_irq(cp->reset_req_irq);
	}

	ret = exynos_cp_smc_boot_call(cp, EXYNOS_CP_MODE_TOC_CHECK, cp->cp_phys,
				      cp->boot_size);
	if (ret) {
		dev_err(cp->dev, "EL3 BOOT verify failed: 0x%lx\n", ret);
		return -EIO;
	}

	ret = exynos_cp_smc_boot_call(cp, EXYNOS_CP_MODE_TOC_CHECK,
				      cp->cp_phys + cp->main_off,
				      cp->main_size);
	if (ret) {
		dev_err(cp->dev, "EL3 MAIN verify failed: 0x%lx\n", ret);
		return -EIO;
	}

	if (cp->vss_size) {
		ret = exynos_cp_smc_boot_call(cp, EXYNOS_CP_MODE_TOC_CHECK,
					      cp->cp_phys + cp->vss_off,
					      cp->vss_size);
		if (ret) {
			dev_err(cp->dev, "EL3 VSS verify failed: 0x%lx\n", ret);
			return -EIO;
		}
	}

	/* Keep SSS clock enabled across mode 0 + mode 8 polling like stock cpif. */
	exynos_cp_smc(EXYNOS_CP_SMC_CLK, EXYNOS_CP_SSS_CLK_EN, 0, 0, 0);
	ret = exynos_cp_smc(EXYNOS_CP_SMC_BOOT,
			    EXYNOS_CP_MODE_NORMAL | cp->cp_phys, cp->boot_size,
			    cp->main_size, 0);
	dev_info(cp->dev, "SMC mode=0x%llx p2=0x%x p3=0x%x -> 0x%lx\n",
		 (u64)(EXYNOS_CP_MODE_NORMAL | cp->cp_phys), cp->boot_size,
		 cp->main_size, ret);
	for (i = 0;
	     i < EXYNOS_CP_CHECK_MAX_POLLS && ret == EXYNOS_CP_RET_CHECKING;
	     i++) {
		cond_resched();
		ret = exynos_cp_smc(EXYNOS_CP_SMC_BOOT,
				    EXYNOS_CP_MODE_CHECK_CONT, 0, 0, 0);
	}
	exynos_cp_smc(EXYNOS_CP_SMC_CLK, EXYNOS_CP_SSS_CLK_DIS, 0, 0, 0);
	dev_info(cp->dev, "SMC mode8 final ret=0x%lx (polls=%d)\n", ret, i);

	if (ret) {
		exynos_cp_dump_pmu(cp, "after-mode0-fail");
		dev_err(cp->dev, "EL3 NORMAL boot failed: 0x%lx\n", ret);
		return -EIO;
	}

	/* Match stock cpif start_normal_boot(): set_ap2cp_cfg() runs after mode0/mode8. */
	regmap_update_bits(cp->pmu, EXYNOS_CP_PMU_INT_EN, BIT(3) | BIT(5),
			   BIT(3) | BIT(5));
	writel(0x77, cp->ap2cp_cfg + 0x14);
	writel(0x1, cp->ap2cp_cfg);
	dev_info(cp->dev, "ap2cp_cfg: +0x0=0x%x +0x14=0x%x\n",
		 readl(cp->ap2cp_cfg), readl(cp->ap2cp_cfg + 0x14));

	exynos_cp_dump_pmu(cp, "after-start");

	msleep(200);
	dev_info(cp->dev, "IPC cmsg: %08x %08x %08x %08x\n",
		 readl(cp->ipc_mem + 0xc0), readl(cp->ipc_mem + 0xc4),
		 readl(cp->ipc_mem + 0xc8), readl(cp->ipc_mem + 0xcc));
	if (cp->ipc_size >= EXYNOS_CP_IPC_LOG_OFF + SZ_4K) {
		u32 cnt = readl(cp->ipc_mem + EXYNOS_CP_IPC_LOG_OFF);

		dev_info(cp->dev, "CP boot log count=%u\n", cnt);
		if (cnt && cnt < 1024)
			dev_info(cp->dev, "CP boot log: %.*s\n", (int)cnt,
				 (char *)(cp->ipc_mem + EXYNOS_CP_IPC_LOG_OFF +
					  4));
	}

	schedule_work(&cp->aux_work);
	return 0;
}

static int exynos_cp_stop(struct rproc *rproc)
{
	struct exynos_cp_rproc *cp = rproc->priv;

	cancel_work_sync(&cp->aux_work);
	exynos_cp_aux_del(cp);
	exynos_cp_dump_pmu(cp, "before-stop");
	exynos_cp_smc_boot_call(cp, EXYNOS_CP_MODE_RE_INIT, 0, 0);
	return 0;
}

static const struct rproc_ops exynos_cp_rproc_ops = {
	.prepare = exynos_cp_prepare,
	.start = exynos_cp_start,
	.stop = exynos_cp_stop,
	.parse_fw = exynos_cp_parse_fw,
	.load = exynos_cp_load,
};

static int exynos_cp_map_rmem(struct device *dev, const char *name,
			      phys_addr_t *phys, size_t *size, void **va)
{
	struct reserved_mem *rmem;
	struct device_node *np;
	int idx;

	idx = of_property_match_string(dev->of_node, "memory-region-names",
				       name);
	if (idx < 0)
		return idx;

	np = of_parse_phandle(dev->of_node, "memory-region", idx);
	if (!np)
		return -ENODEV;

	rmem = of_reserved_mem_lookup(np);
	of_node_put(np);
	if (!rmem)
		return -ENODEV;

	*phys = rmem->base;
	*size = rmem->size;
	*va = devm_memremap(dev, rmem->base, rmem->size, MEMREMAP_WC);
	if (IS_ERR(*va))
		return PTR_ERR(*va);

	return 0;
}

static int exynos_cp_rproc_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct exynos_cp_rproc *cp;
	struct rproc *rproc;
	const char *fw_name = "samsung/exynos2400/e1s/modem.bin";
	int ret;

	of_property_read_string(dev->of_node, "firmware-name", &fw_name);

	rproc = devm_rproc_alloc(dev, dev_name(dev), &exynos_cp_rproc_ops,
				 fw_name, sizeof(*cp));
	if (!rproc)
		return -ENOMEM;

	rproc->auto_boot = false;
	cp = rproc->priv;
	cp->dev = dev;
	cp->rproc = rproc;
	spin_lock_init(&cp->aux_lock);
	INIT_WORK(&cp->aux_work, exynos_cp_aux_work);
	platform_set_drvdata(pdev, rproc);

	cp->ap2cp_cfg = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(cp->ap2cp_cfg))
		return PTR_ERR(cp->ap2cp_cfg);

	cp->pmu = syscon_regmap_lookup_by_phandle(dev->of_node,
						  "samsung,pmu-syscon");
	if (IS_ERR(cp->pmu))
		return dev_err_probe(dev, PTR_ERR(cp->pmu),
				     "failed to lookup PMU syscon\n");

	ret = exynos_cp_map_rmem(dev, "cp", &cp->cp_phys, &cp->cp_size,
				 &cp->cp_mem);
	if (ret)
		return dev_err_probe(dev, ret,
				     "failed to map cp reserved memory\n");

	ret = exynos_cp_map_rmem(dev, "ipc", &cp->ipc_phys, &cp->ipc_size,
				 &cp->ipc_mem);
	if (ret)
		return dev_err_probe(dev, ret,
				     "failed to map ipc reserved memory\n");

	cp->reset_req_irq = platform_get_irq_byname_optional(pdev, "reset-req");
	if (cp->reset_req_irq > 0) {
		ret = devm_request_irq(dev, cp->reset_req_irq,
				       exynos_cp_reset_req_irq, 0,
				       dev_name(dev), cp);
		if (ret)
			return ret;
	}

	cp->mbox_cl.dev = dev;
	cp->mbox_cl.rx_callback = exynos_cp_mbox_rx;
	cp->mbox_cl.knows_txdone = true;
	cp->mbox_msg = mbox_request_channel_byname(&cp->mbox_cl, "msg");
	if (IS_ERR(cp->mbox_msg))
		return dev_err_probe(dev, PTR_ERR(cp->mbox_msg),
				     "failed to request cp mailbox channel\n");

	ret = devm_rproc_add(dev, rproc);
	if (ret) {
		mbox_free_channel(cp->mbox_msg);
		return dev_err_probe(dev, ret,
				     "failed to register remoteproc\n");
	}

	dev_info(
		dev,
		"registered Exynos 2400 CP remoteproc (cp=%pa+%#zx ipc=%pa+%#zx fw=%s)\n",
		&cp->cp_phys, cp->cp_size, &cp->ipc_phys, cp->ipc_size,
		fw_name);
	return 0;
}

static void exynos_cp_rproc_remove(struct platform_device *pdev)
{
	struct rproc *rproc = platform_get_drvdata(pdev);
	struct exynos_cp_rproc *cp = rproc->priv;

	cancel_work_sync(&cp->aux_work);
	exynos_cp_aux_del(cp);
	if (cp->sysmmu_pt)
		dma_free_coherent(cp->dev, SZ_256K, cp->sysmmu_pt,
				  cp->sysmmu_pt_dma);
	mbox_free_channel(cp->mbox_msg);
}

static const struct of_device_id exynos_cp_rproc_of_match[] = {
	{ .compatible = "samsung,exynos2400-modem" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, exynos_cp_rproc_of_match);

static struct platform_driver exynos_cp_rproc_driver = {
	.probe = exynos_cp_rproc_probe,
	.remove = exynos_cp_rproc_remove,
	.driver = {
		.name = "exynos-cp-rproc",
		.of_match_table = exynos_cp_rproc_of_match,
	},
};
module_platform_driver(exynos_cp_rproc_driver);

MODULE_DESCRIPTION("Samsung Exynos 2400 Shannon CP remoteproc driver");
MODULE_LICENSE("GPL");

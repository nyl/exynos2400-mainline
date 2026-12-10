// SPDX-License-Identifier: GPL-2.0
/* TEMPORARY ABOX firmware boot experiment, not for commit. */
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/firmware.h>
#include <linux/io.h>
#include <linux/kernel_read_file.h>
#include <linux/vmalloc.h>
#include <linux/mfd/syscon.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/regmap.h>

#define DRAM_PA		0x88d800000ULL
#define DRAM_MAP	0x2800000
#define DRAM_ZERO	0x1000000
#define IOVA_DRAM	0x80000000UL
#define SM_BASE		0x12150000

static void __iomem *g_dram;

struct amsg_cmd {
	s32 id, cmd, arg[3];
	u32 data_idx;
	u64 send, recv, time_put, time_get;
} __packed;
struct amsg_cq {
	s32 idx_s, idx_e;
	struct amsg_cmd elem[128];
} __packed;
struct amsg_dq {
	s32 idx_s, idx_e;
	u32 len;
	s8 elem[];
} __packed;

#define RX_OFF	0x418000
#define TX_OFF	0x400000

static void step(struct device *dev, const char *s)
{
	dev_info(dev, "TMPDBG STEP %s\n", s);
	msleep(1500);
}


static void __iomem *g_gicd;

/* Send an IPC_SYSTEM message to the DSP over the TX ring (DSP IOVA 0x80400000). */
static void send_sys(struct device *dev, int msgtype, int p1, int p2, int p3, u64 b0, u64 b1)
{
	void __iomem *q = g_dram + TX_OFF;
	void __iomem *cq = q;
	void __iomem *dq = q + sizeof(struct amsg_cq);
	struct amsg_cmd cmd = { };
	u8 *msg = kzalloc(764, GFP_KERNEL);
	s32 *w = (s32 *)msg;
	u32 cidx_e = readl(cq + 4);
	u32 didx_e = readl(dq + 4);
	u32 dlen = readl(dq + 8);
	u32 dsize = 4 + 764;

	if (!msg)
		return;
	if (!dlen)
		dlen = 98304 - sizeof(struct amsg_cq) - 12;
	w[0] = 1;	/* IPC_SYSTEM */
	w[1] = 0;
	w[2] = msgtype;
	w[3] = p1;
	w[4] = p2;
	w[5] = p3;
	memcpy(&w[6], &b0, 8);
	memcpy(&w[8], &b1, 8);
	writel(764, dq + 12 + didx_e);
	memcpy_toio(dq + 12 + didx_e + 4, msg, 764);
	cmd.id = 1;
	cmd.cmd = msgtype;
	cmd.arg[0] = p1;
	cmd.arg[1] = p2;
	cmd.arg[2] = p3;
	cmd.data_idx = didx_e;
	cmd.time_put = ktime_get_ns();
	memcpy_toio(cq + 8 + cidx_e * sizeof(cmd), &cmd, sizeof(cmd));
	writel((didx_e + dsize) % dlen, dq + 4);
	wmb();
	writel((cidx_e + 1) % 128, cq + 4);
	wmb();
	writel((1 << 16) | 15, g_gicd + 0xf00);
	dev_info(dev, "TMPDBG sent sys msg %d p=%d,%d,%d cidx=%u didx=%u\n", msgtype, p1, p2, p3, cidx_e, didx_e);
	kfree(msg);
}

static ssize_t go_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count)
{
	void *fs_data, *fd_data;
	size_t fs_size, fd_size;
	struct regmap *pmu;
	void __iomem *sram, *dram, *sm, *sysreg, *gicd, *gicc, *gpr;
	u32 *pgt, v;
	dma_addr_t pgt_dma;
	int i, ret;

	step(dev, "read firmware");
	ret = kernel_read_file_from_path("/lib/firmware/calliope_sram.bin", 0, &fs_data, INT_MAX, &fs_size, READING_FIRMWARE);
	if (ret < 0) {
		dev_info(dev, "TMPDBG sram fw failed %d\n", ret);
		return count;
	}
	fs_size = ret;
	ret = kernel_read_file_from_path("/lib/firmware/calliope_dram.bin", 0, &fd_data, INT_MAX, NULL, READING_FIRMWARE);
	if (ret < 0) {
		dev_info(dev, "TMPDBG dram fw failed %d\n", ret);
		return count;
	}
	fd_size = ret;
	dev_info(dev, "TMPDBG fw sizes %zu %zu\n", fs_size, fd_size);

	pmu = syscon_regmap_lookup_by_compatible("samsung,exynos2400-pmu");

	step(dev, "map dram carveout, load dram fw");
	dram = ioremap_wc(DRAM_PA, DRAM_MAP);
	g_dram = dram;
	memset_io(dram, 0, DRAM_ZERO);
	memcpy_toio(dram, fd_data, fd_size);

	step(dev, "sysmmu page table");
	pgt = dma_alloc_coherent(dev, 0x40000, &pgt_dma, GFP_KERNEL);
	if (!pgt) {
		dev_info(dev, "TMPDBG pgt alloc failed\n");
		return count;
	}
	for (i = 0; i < DRAM_MAP / SZ_1M; i++)
		pgt[(IOVA_DRAM >> 20) + i] = ((DRAM_PA + (u64)i * SZ_1M) >> 4) | 2;
	dev_info(dev, "TMPDBG pgt_dma=%pad\n", &pgt_dma);
	{
		dma_addr_t vss_dma;
		void *vss = dma_alloc_coherent(dev, SZ_8M, &vss_dma, GFP_KERNEL);

		if (!vss) {
			dev_info(dev, "TMPDBG vss alloc failed\n");
			return count;
		}
		memset(vss, 0, SZ_8M);
		for (i = 0; i < SZ_8M / SZ_1M; i++)
			pgt[(0xA0000000UL >> 20) + i] = ((vss_dma + (u64)i * SZ_1M) >> 4) | 2;
		dev_info(dev, "TMPDBG vss_dma=%pad\n", &vss_dma);
	}

	step(dev, "sysmmu program");
	sm = ioremap(SM_BASE, 0xa000);
	for (i = 0; i < 2; i++) {
		writel(pgt_dma / 4096, sm + 0x8404 + i * 0x1000);
		writel(1, sm + 0x8010 + i * 0x1000);
	}
	dev_info(dev, "TMPDBG flpt vm0=%08x vm1=%08x\n", readl(sm + 0x8404), readl(sm + 0x9404));
	for (i = 0; i < 2; i++)
		writel(BIT(5) | BIT(0), sm + 0x8000 + i * 0x1000);
	dev_info(dev, "TMPDBG sysmmu ctrl vm0=%08x\n", readl(sm + 0x8000));

	step(dev, "load sram fw");
	sram = ioremap(0x12600000, 0x40000);
	memset_io(sram, 0, 0x40000);
	memcpy_toio(sram, fs_data, fs_size);

	step(dev, "silent reset release, pad retention, acp");
	regmap_write(pmu, 0x194c, 0);
	regmap_update_bits(pmu, 0x1960, 0x800, 0x800);
	sysreg = ioremap(0x12010000, 0x1000);
	v = readl(sysreg + 0x404);
	dev_info(dev, "TMPDBG sysreg+404 = %08x\n", v);
	writel(v & ~0x10000, sysreg + 0x404);

	step(dev, "abox gic init");
	gicd = ioremap(0x120f1000, 0x1000);
	g_gicd = gicd;
	gicc = ioremap(0x120f2000, 0x1004);
	writel(0xff, gicc + 4);
	writel(3, gicd);
	writel(3, gicc);

	step(dev, "release core0");
	regmap_update_bits(pmu, 0x3600, 1, 1);
	regmap_update_bits(pmu, 0x3640, 1, 1);
	regmap_update_bits(pmu, 0x3800, 1, 1);

	gpr = ioremap(0x12055000, 0x80);
	/* wait for the DSP's first message (boot done), then answer like the AP does */
	for (i = 0; i < 1000 && !readl(dram + RX_OFF + 4); i++)
		usleep_range(1000, 1500);
	dev_info(dev, "TMPDBG boot-done seen after %d ms, rx idx_e=%d\n", i, readl(dram + RX_OFF + 4));
	send_sys(dev, 2, 0, 0, 0, ktime_get_ns(), 0);	/* ABOX_RESUME, bundle: ktime, atime */
	send_sys(dev, 9, 664000, 0, 0, 0, 0);		/* ABOX_CHANGED_GEAR */
	{
		/* answer every gear request like the downstream does, for ~12 s */
		int last = 2, t;
		void __iomem *q = g_dram + RX_OFF;

		for (t = 0; t < 6000; t++) {
			int e = readl(q + 4);

			while (last != e) {
				struct amsg_cmd c;

				memcpy_fromio(&c, q + 8 + last * sizeof(c), sizeof(c));
				if (c.id == 1 && c.cmd == 4)
					send_sys(dev, 9, c.arg[0], 0, 0, 0, 0);
				last = (last + 1) % 128;
			}
			if (!(t % 50))
				writel((1 << 16) | 7, g_gicd + 0xf00);
			usleep_range(2000, 2500);
		}
		writel((1 << 16) | 7, g_gicd + 0xf00);	/* SGI_FLUSH: DSP writes its caches back */
		usleep_range(5000, 6000);
		dev_info(dev, "TMPDBG responder done, rx idx_e=%d\n", readl(q + 4));
	}
	for (i = 0; i < 25; i++) {
		msleep(200);
		dev_info(dev, "TMPDBG t=%d hs=%08x %08x %08x %08x gpr15=%08x gpr0=%08x\n", i,
			 readl(sram + 0x292e0), readl(sram + 0x292e4), readl(sram + 0x292e8),
			 readl(sram + 0x292ec), readl(gpr + 0x3c), readl(gpr));
	}
	(void)0;
	for (i = 0; i < 8; i++)
		dev_info(dev, "TMPDBG dram+300000[%d]=%08x  dram+200000[%d]=%08x\n", i, readl(dram + 0x300000 + i * 4), i, readl(dram + 0x200000 + i * 4));
	dev_info(dev, "TMPDBG done\n");

	return count;
}
static DEVICE_ATTR_WO(go);

static ssize_t rx_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct amsg_cq *cq;
	void __iomem *q = g_dram + RX_OFF;
	int idx_s, idx_e, i, n = 0;
	u32 w[8];

	if (!g_dram)
		return sysfs_emit(buf, "not booted\n");

	cq = kmalloc(sizeof(*cq), GFP_KERNEL);
	if (!cq)
		return -ENOMEM;
	memcpy_fromio(cq, q, sizeof(*cq));
	idx_s = cq->idx_s;
	idx_e = cq->idx_e;
	n += sysfs_emit_at(buf, n, "rx idx_s=%d idx_e=%d (tx idx_s=%d idx_e=%d)\n", idx_s, idx_e,
			   readl(g_dram + TX_OFF), readl(g_dram + TX_OFF + 4));
	for (i = idx_s; i != idx_e && n < PAGE_SIZE - 200; i = (i + 1) % 128) {
		struct amsg_cmd *c = &cq->elem[i];
		void __iomem *d = q + sizeof(*cq) + 12 + c->data_idx;
		int size = readl(d);

		memcpy_fromio(w, d + 4, sizeof(w));
		n += sysfs_emit_at(buf, n, "[%d] id=%d cmd=%d arg=%d,%d,%d didx=%u size=%d t=%llu data=%08x %08x %08x %08x %08x %08x %08x %08x\n",
				   i, c->id, c->cmd, c->arg[0], c->arg[1], c->arg[2], c->data_idx, size,
				   c->time_put, w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7]);
	}
	kfree(cq);
	return n;
}
static DEVICE_ATTR_RO(rx);

/* file offset 0 = major log area (dram+0x200000), 0x100000 = log area (dram+0x300000) */
static ssize_t log_read(struct file *f, struct kobject *k, const struct bin_attribute *a,
			char *buf, loff_t off, size_t count)
{
	if (!g_dram || off >= 0x200000)
		return 0;
	if (off + count > 0x200000)
		count = 0x200000 - off;
	memcpy_fromio(buf, g_dram + 0x200000 + off, count);
	return count;
}
static const BIN_ATTR_RO(log, 0x200000);

static int abox_tmp_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;

	pm_runtime_enable(dev);
	pm_runtime_get_sync(dev);
	dma_set_mask_and_coherent(dev, DMA_BIT_MASK(40));

	device_create_bin_file(dev, &bin_attr_log);
	device_create_file(dev, &dev_attr_rx);
	return device_create_file(dev, &dev_attr_go);
}

static const struct of_device_id abox_tmp_of_match[] = {
	{ .compatible = "samsung,exynos2400-abox-tmp" },
	{ }
};

static struct platform_driver abox_tmp_driver = {
	.driver = {
		.name = "abox-tmp",
		.of_match_table = abox_tmp_of_match,
		.probe_type = PROBE_PREFER_ASYNCHRONOUS,
	},
	.probe = abox_tmp_probe,
};
builtin_platform_driver(abox_tmp_driver);

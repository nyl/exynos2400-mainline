// SPDX-License-Identifier: GPL-2.0
/* TMPDBG: bring-up test of the GPU firmware hand-over to TrustZone. Not for upstream. */

#include <linux/arm-smccc.h>
#include <linux/clk.h>
#include <linux/device.h>
#include <linux/firmware.h>
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>

struct fwt {
	struct device *dev;
	phys_addr_t pa;
	size_t size;
	void *va;
	unsigned long last;
	struct clk *clk;
	void __iomem *pwrctl;
	void __iomem *cmu;
	void __iomem *pmust;
	void __iomem *gpu;
};

static unsigned long fwt_smc(unsigned long a0, unsigned long a1, unsigned long a2, unsigned long a3)
{
	struct arm_smccc_res res;

	arm_smccc_smc(a0, a1, a2, a3, 0, 0, 0, 0, &res);
	return res.a0;
}

static ssize_t load_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count)
{
	struct fwt *t = dev_get_drvdata(dev);
	const struct firmware *fw;
	int ret;

	ret = request_firmware(&fw, "sgpu/vangogh_lite_unified_evt1.bin", dev);
	if (ret)
		return ret;
	if (fw->size > t->size) {
		release_firmware(fw);
		return -EFBIG;
	}
	memset(t->va, 0, t->size);
	memcpy(t->va, fw->data, fw->size);
	dev_info(dev, "TMPDBG firmware %zu bytes copied to %pa\n", fw->size, &t->pa);
	release_firmware(fw);
	wmb();
	return count;
}
static DEVICE_ATTR_WO(load);

static ssize_t smc_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count)
{
	struct fwt *t = dev_get_drvdata(dev);
	unsigned long a[4] = {};

	if (sscanf(buf, "%lx %lx %lx %lx", &a[0], &a[1], &a[2], &a[3]) < 1)
		return -EINVAL;
	dev_info(dev, "TMPDBG smc %lx %lx %lx %lx ...\n", a[0], a[1], a[2], a[3]);
	t->last = fwt_smc(a[0], a[1], a[2], a[3]);
	dev_info(dev, "TMPDBG smc returned %#lx\n", t->last);
	return count;
}

static ssize_t smc_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct fwt *t = dev_get_drvdata(dev);

	return sysfs_emit(buf, "last=%#lx base=%pa size=%#zx\n", t->last, &t->pa, t->size);
}
static DEVICE_ATTR_RW(smc);

static ssize_t rate_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count)
{
	struct fwt *t = dev_get_drvdata(dev);
	unsigned long hz;
	int ret;

	if (kstrtoul(buf, 0, &hz))
		return -EINVAL;
	ret = clk_set_rate(t->clk, hz);
	dev_info(dev, "TMPDBG g3d set_rate(%lu) = %d, now %lu\n", hz, ret, clk_get_rate(t->clk));
	return ret ? ret : count;
}

static ssize_t rate_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct fwt *t = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%lu\n", clk_get_rate(t->clk));
}
static DEVICE_ATTR_RW(rate);

static ssize_t pwrctl_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct fwt *t = dev_get_drvdata(dev);

	return sysfs_emit(buf, "CTL2=%08x STATUS=%08x LOCK=%08x PMU_STATUS=%08x CMU_DIV1800=%08x CMU_844=%08x\n",
			  readl(t->pwrctl + 0x4), readl(t->pwrctl + 0x8), readl(t->pwrctl + 0xc),
			  readl(t->pmust), readl(t->cmu + 0x1800), readl(t->cmu + 0x844));
}
static DEVICE_ATTR_RO(pwrctl);

/* Replay of the downstream pmucal sequence g3dcore_cmu_init + g3dcore_on */
static ssize_t poweron_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count)
{
	struct fwt *t = dev_get_drvdata(dev);
	u32 v;
	int n;

	v = readl(t->cmu + 0x1800);
	writel((v & ~0x1f) | 0x2, t->cmu + 0x1800);
	dev_info(dev, "TMPDBG cmu_init done\n");

	v = readl(t->pwrctl + 0x4);
	dev_info(dev, "TMPDBG CTL2 before %#x\n", v);
	if (((v >> 7) & 3) == 0)
		writel((v & ~0x1ff) | 0x12, t->pwrctl + 0x4);
	else if (((v >> 7) & 3) == 1)
		writel((v & ~0x1ff) | 0x8a, t->pwrctl + 0x4);

	for (n = 0; n < 2000 && !(readl(t->pwrctl + 0x8) & BIT(1)); n++)
		udelay(1);
	dev_info(dev, "TMPDBG STATUS wait n=%d status=%#x\n", n, readl(t->pwrctl + 0x8));

	for (n = 0; n < 2000 && !(readl(t->pmust) & BIT(0)); n++)
		udelay(1);
	dev_info(dev, "TMPDBG PMU status wait n=%d val=%#x\n", n, readl(t->pmust));

	writel(readl(t->cmu + 0x844) | BIT(0), t->cmu + 0x844);
	dev_info(dev, "TMPDBG poweron sequence done, CTL2 %#x STATUS %#x\n", readl(t->pwrctl + 0x4),
		 readl(t->pwrctl + 0x8));
	return count;
}
static DEVICE_ATTR_WO(poweron);

/* The registers that the downstream driver reads after the RLC self-load, nothing else */
static ssize_t gpureg_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct fwt *t = dev_get_drvdata(dev);

	return sysfs_emit(buf, "GRBM_STATUS=%08x CP_STAT=%08x RLCS_BOOTLOAD_STATUS=%08x\n",
			  readl(t->gpu + 0x8010), readl(t->gpu + 0x8680), readl(t->gpu + 0x3ba34));
}
static DEVICE_ATTR_RO(gpureg);

static struct attribute *fwt_attrs[] = {
	&dev_attr_gpureg.attr,
	&dev_attr_pwrctl.attr,
	&dev_attr_poweron.attr,
	&dev_attr_rate.attr,
	&dev_attr_load.attr,
	&dev_attr_smc.attr,
	NULL,
};
ATTRIBUTE_GROUPS(fwt);

static int fwt_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct device_node *np;
	struct resource res;
	struct fwt *t;
	int ret;

	t = devm_kzalloc(dev, sizeof(*t), GFP_KERNEL);
	if (!t)
		return -ENOMEM;
	t->dev = dev;

	np = of_parse_phandle(dev->of_node, "memory-region", 0);
	if (!np || of_address_to_resource(np, 0, &res))
		return -EINVAL;
	of_node_put(np);
	t->pa = res.start;
	t->size = resource_size(&res);
	t->va = devm_memremap(dev, t->pa, t->size, MEMREMAP_WC);
	if (IS_ERR(t->va))
		return PTR_ERR(t->va);

	t->pwrctl = devm_ioremap(dev, 0x220d0000, 0x10);
	t->cmu = devm_ioremap(dev, 0x22030000, 0x2000);
	t->pmust = devm_ioremap(dev, 0x12861e44, 4);
	t->gpu = devm_ioremap(dev, 0x22200000, 0x100000);
	if (!t->gpu || !t->pwrctl || !t->cmu || !t->pmust)
		return -ENOMEM;

	t->clk = devm_clk_get(dev, NULL);
	if (IS_ERR(t->clk))
		return PTR_ERR(t->clk);

	platform_set_drvdata(pdev, t);
	pm_runtime_enable(dev);
	ret = pm_runtime_resume_and_get(dev);
	if (ret)
		return ret;

	dev_info(dev, "TMPDBG G3D domain on, buffer %pa size %#zx\n", &t->pa, t->size);
	return 0;
}

static const struct of_device_id fwt_of_match[] = {
	{ .compatible = "samsung,sgpu-fwtest" },
	{ }
};

static struct platform_driver fwt_driver = {
	.probe = fwt_probe,
	.driver = {
		.name = "sgpu-fwtest",
		.of_match_table = fwt_of_match,
		.dev_groups = fwt_groups,
	},
};
builtin_platform_driver(fwt_driver);

// SPDX-License-Identifier: MIT
/*
 * Copyright (C) 2026 Samsung Electronics / Exynos Mainline Contributors
 *
 * Platform glue for AMD Xclipse (RDNA) GPUs on Samsung Exynos SoCs.
 */

#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/devfreq.h>
#include <linux/devfreq_cooling.h>
#include <linux/io.h>
#include <linux/mod_devicetable.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_opp.h>
#include <linux/pm_runtime.h>
#include <linux/thermal.h>

#include <drm/drm_drv.h>

#include "amdgpu.h"
#include "amdgpu_drv.h"
#include "nbio_v2_3.h"
#include "nv.h"
#include "vangogh_lite_ih.h"
#include "vangogh_lite_reg.h"

extern const struct amdgpu_ip_block_version gmc_v10_0_ip_block;
extern const struct amdgpu_ip_block_version gfx_v10_0_ip_block;
extern const struct drm_driver amdgpu_partition_driver;

struct amdgpu_exynos_soc_data {
	enum amd_asic_type asic_type;
	unsigned long flags;
	u32 cmu_g3dcore_base;
	bool has_bg3d_pwrctl;
};

struct amdgpu_exynos_priv {
	void __iomem *sysreg_mmio;
	void __iomem *pwrctl_mmio;
	struct clk *clk_g3d;
	struct devfreq *devfreq;
	struct devfreq_dev_profile devfreq_profile;
	struct thermal_cooling_device *cdev;
	const struct amdgpu_exynos_soc_data *soc_data;
};

static const struct amdgpu_exynos_soc_data exynos2400_soc_data = {
	.asic_type = CHIP_VANGOGH_LITE,
	.flags = CHIP_VANGOGH_LITE | AMD_IS_APU | AMD_EXP_HW_SUPPORT,
	.cmu_g3dcore_base = 0x22030000,
	.has_bg3d_pwrctl = true,
};

static int amdgpu_exynos_bg3d_power_on(struct device *dev,
				       struct amdgpu_exynos_priv *priv)
{
	void __iomem *cmu_g3dcore;
	void __iomem *pwrctl = priv->pwrctl_mmio;
	u32 val, ctl2, status = 0;
	int i;

	if (!priv->soc_data->has_bg3d_pwrctl || !pwrctl)
		return 0;

	cmu_g3dcore = ioremap(priv->soc_data->cmu_g3dcore_base, 0x2000);
	if (!cmu_g3dcore)
		return -ENOMEM;

	val = readl(cmu_g3dcore + 0x1800);
	val = (val & ~0x1f) | 0x2;
	writel(val, cmu_g3dcore + 0x1800);

	ctl2 = readl(pwrctl + BG3D_PWRCTL_CTL2_OFFSET);
	if (((ctl2 >> 7) & 0x3) == 0)
		ctl2 = (ctl2 & ~0x1ff) | 0x12;
	else if (((ctl2 >> 7) & 0x3) == 1)
		ctl2 = (ctl2 & ~0x1ff) | 0x8a;
	writel(ctl2, pwrctl + BG3D_PWRCTL_CTL2_OFFSET);

	for (i = 0; i < 10000; i++) {
		status = readl(pwrctl + BG3D_PWRCTL_STATUS_OFFSET);
		if (status & BG3D_PWRCTL_STATUS_GPUPWRACK_MASK)
			break;
		udelay(1);
	}

	val = readl(cmu_g3dcore + 0x844);
	val |= BIT(0);
	writel(val, cmu_g3dcore + 0x844);

	for (i = 0; i < 10000; i++) {
		status = readl(pwrctl + BG3D_PWRCTL_STATUS_OFFSET);
		if (status & BG3D_PWRCTL_STATUS_GPU_READY_MASK)
			break;
		udelay(1);
	}

	iounmap(cmu_g3dcore);
	dev_info(dev, "bg3d_power_on: ctl2=0x%x status=0x%x lock=0x%x\n",
		 readl(pwrctl + BG3D_PWRCTL_CTL2_OFFSET),
		 status, readl(pwrctl + BG3D_PWRCTL_LOCK_OFFSET));
	return (status & BG3D_PWRCTL_STATUS_GPU_READY_MASK) ? 0 : -ETIMEDOUT;
}

static int amdgpu_exynos_set_ip_blocks(struct amdgpu_device *adev)
{
	adev->nbio.funcs = &nbio_v2_3_funcs;
	adev->nbio.hdp_flush_reg = &nbio_v2_3_hdp_flush_reg;

	vangogh_lite_reg_base_init(adev);

	amdgpu_device_ip_block_add(adev, &nv_common_ip_block);
	amdgpu_device_ip_block_add(adev, &gmc_v10_0_ip_block);
	amdgpu_device_ip_block_add(adev, &vangogh_lite_ih_ip_block);
	amdgpu_device_ip_block_add(adev, &gfx_v10_0_ip_block);

	return 0;
}

static int amdgpu_exynos_devfreq_target(struct device *dev, unsigned long *freq,
				       u32 flags)
{
	struct amdgpu_exynos_priv *priv =
		container_of(dev_get_platdata(dev), struct amdgpu_exynos_priv,
			     devfreq_profile);
	struct dev_pm_opp *opp;
	unsigned long target_freq;
	int ret;

	opp = devfreq_recommended_opp(dev, freq, flags);
	if (IS_ERR(opp))
		return PTR_ERR(opp);

	target_freq = dev_pm_opp_get_freq(opp);
	dev_pm_opp_put(opp);

	ret = clk_set_rate(priv->clk_g3d, target_freq);
	if (!ret)
		*freq = target_freq;

	return ret;
}

static int amdgpu_exynos_devfreq_get_cur_freq(struct device *dev,
					     unsigned long *freq)
{
	struct amdgpu_exynos_priv *priv =
		container_of(dev_get_platdata(dev), struct amdgpu_exynos_priv,
			     devfreq_profile);

	*freq = clk_get_rate(priv->clk_g3d);
	return 0;
}

static int amdgpu_exynos_devfreq_init(struct device *dev,
				      struct amdgpu_exynos_priv *priv)
{
	int count, i, ret;
	u32 *freqs;

	if (!IS_ENABLED(CONFIG_PM_DEVFREQ) || !priv->clk_g3d)
		return 0;

	count = of_property_count_u32_elems(dev->of_node, "freq_table");
	if (count > 0) {
		freqs = kcalloc(count, sizeof(*freqs), GFP_KERNEL);
		if (!freqs)
			return -ENOMEM;

		ret = of_property_read_u32_array(dev->of_node, "freq_table",
						  freqs, count);
		if (!ret) {
			for (i = 0; i < count; i++)
				dev_pm_opp_add(dev, (unsigned long)freqs[i] * 1000, 0);
		}
		kfree(freqs);
	} else {
		ret = devm_pm_opp_of_add_table(dev);
		if (ret)
			return 0;
	}

	priv->devfreq_profile.initial_freq = clk_get_rate(priv->clk_g3d);
	priv->devfreq_profile.polling_ms = 0;
	priv->devfreq_profile.target = amdgpu_exynos_devfreq_target;
	priv->devfreq_profile.get_cur_freq = amdgpu_exynos_devfreq_get_cur_freq;

	dev->platform_data = &priv->devfreq_profile;
	priv->devfreq = devm_devfreq_add_device(dev, &priv->devfreq_profile,
						DEVFREQ_GOV_SIMPLE_ONDEMAND,
						NULL);
	if (IS_ERR(priv->devfreq)) {
		dev_warn(dev, "Failed to register devfreq: %ld\n",
			 PTR_ERR(priv->devfreq));
		priv->devfreq = NULL;
		return 0;
	}

	if (IS_ENABLED(CONFIG_DEVFREQ_THERMAL)) {
		priv->cdev = devfreq_cooling_register(priv->devfreq);
		if (IS_ERR(priv->cdev)) {
			dev_warn(dev, "Failed to register cooling device: %ld\n",
				 PTR_ERR(priv->cdev));
			priv->cdev = NULL;
		}
	}

	return 0;
}

static int amdgpu_exynos_probe(struct platform_device *pdev)
{
	const struct amdgpu_exynos_soc_data *soc_data;
	struct amdgpu_exynos_priv *priv;
	struct amdgpu_device *adev;
	struct drm_device *ddev;
	struct resource *res, *db_res;
	int irq, ret;

	soc_data = of_device_get_match_data(&pdev->dev);
	if (!soc_data)
		return -ENODEV;

	priv = devm_kzalloc(&pdev->dev, sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;
	priv->soc_data = soc_data;

	priv->clk_g3d = devm_clk_get_optional(&pdev->dev, "g3d");
	if (IS_ERR(priv->clk_g3d))
		return PTR_ERR(priv->clk_g3d);

	res = platform_get_resource_byname(pdev, IORESOURCE_MEM, "gpu");
	if (!res)
		res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (!res)
		return -ENODEV;

	db_res = platform_get_resource_byname(pdev, IORESOURCE_MEM, "doorbell");

	priv->pwrctl_mmio = devm_platform_ioremap_resource_byname(pdev, "pwrctl");
	if (IS_ERR(priv->pwrctl_mmio))
		priv->pwrctl_mmio = NULL;

	priv->sysreg_mmio = devm_platform_ioremap_resource_byname(pdev, "sysreg");
	if (IS_ERR(priv->sysreg_mmio))
		priv->sysreg_mmio = NULL;

	irq = platform_get_irq_byname_optional(pdev, "SGPU");
	if (irq < 0)
		irq = platform_get_irq(pdev, 0);
	if (irq < 0)
		return irq;

	dev_info(&pdev->dev, "amdgpu_exynos: pm_runtime + clk_g3d\n");
	pm_runtime_enable(&pdev->dev);
	ret = pm_runtime_resume_and_get(&pdev->dev);
	if (ret < 0) {
		pm_runtime_disable(&pdev->dev);
		return ret;
	}

	ret = clk_prepare_enable(priv->clk_g3d);
	if (ret)
		goto err_pm;

	dev_info(&pdev->dev, "amdgpu_exynos: bg3d_power_on\n");
	ret = amdgpu_exynos_bg3d_power_on(&pdev->dev, priv);
	if (ret)
		goto err_clk;

	if (priv->sysreg_mmio)
		writel(0x6, priv->sysreg_mmio + 0x8);

	dev_info(&pdev->dev, "amdgpu_exynos: load_kms\n");

	adev = devm_drm_dev_alloc(&pdev->dev, &amdgpu_partition_driver,
				  struct amdgpu_device, ddev);
	if (IS_ERR(adev)) {
		ret = PTR_ERR(adev);
		goto err_clk;
	}

	adev->dev = &pdev->dev;
	adev->pdev = NULL;
	adev->asic_type = soc_data->asic_type;
	adev->ip_versions[GC_HWIP][0] = IP_VERSION(10, 4, 0);
	adev->rmmio_base = res->start;
	adev->rmmio_size = resource_size(res);
	if (db_res) {
		adev->doorbell.base = db_res->start;
		adev->doorbell.size = resource_size(db_res);
	}
	adev->irq.irq = irq;

	ddev = adev_to_drm(adev);
	platform_set_drvdata(pdev, ddev);

	ret = amdgpu_exynos_set_ip_blocks(adev);
	if (ret)
		goto err_clk;

	ret = amdgpu_driver_load_kms(adev, soc_data->flags);
	if (ret)
		goto err_clk;

	ret = drm_dev_register(ddev, soc_data->flags);
	if (ret)
		goto err_unload;

	amdgpu_exynos_devfreq_init(&pdev->dev, priv);

	return 0;

err_unload:
	amdgpu_driver_unload_kms(ddev);
err_clk:
	clk_disable_unprepare(priv->clk_g3d);
err_pm:
	pm_runtime_put_sync(&pdev->dev);
	pm_runtime_disable(&pdev->dev);
	return ret;
}

static void amdgpu_exynos_remove(struct platform_device *pdev)
{
	struct drm_device *ddev = platform_get_drvdata(pdev);
	struct amdgpu_exynos_priv *priv =
		container_of(dev_get_platdata(&pdev->dev),
			     struct amdgpu_exynos_priv, devfreq_profile);

	if (IS_ENABLED(CONFIG_DEVFREQ_THERMAL) && priv->cdev)
		devfreq_cooling_unregister(priv->cdev);
	dev_pm_opp_remove_all_dynamic(&pdev->dev);

	drm_dev_unregister(ddev);
	amdgpu_driver_unload_kms(ddev);
	pm_runtime_put_sync(&pdev->dev);
	pm_runtime_disable(&pdev->dev);
}

static const struct of_device_id amdgpu_exynos_of_match[] = {
	{ .compatible = "samsung,exynos2400-gpu", .data = &exynos2400_soc_data },
	{ .compatible = "samsung-sgpu,samsung-sgpu", .data = &exynos2400_soc_data },
	{ }
};
MODULE_DEVICE_TABLE(of, amdgpu_exynos_of_match);

static struct platform_driver amdgpu_exynos_driver = {
	.probe = amdgpu_exynos_probe,
	.remove = amdgpu_exynos_remove,
	.driver = {
		.name = "amdgpu-exynos",
		.of_match_table = amdgpu_exynos_of_match,
	},
};

int __init amdgpu_exynos_register(void)
{
	return platform_driver_register(&amdgpu_exynos_driver);
}

void __exit amdgpu_exynos_unregister(void)
{
	platform_driver_unregister(&amdgpu_exynos_driver);
}

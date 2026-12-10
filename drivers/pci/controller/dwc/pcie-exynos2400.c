// SPDX-License-Identifier: GPL-2.0-only
/*
 * PCIe host controller driver for Samsung Exynos 2400 SoCs
 *
 * Copyright (C) 2026 Samsung Electronics Co., Ltd.
 */

#include <linux/bitfield.h>
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/mfd/syscon.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/pci.h>
#include <linux/pci-pwrctrl.h>
#include <linux/phy/phy.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/regmap.h>

#include "pcie-designware.h"

/* PMU registers */
#define EXYNOS2400_PMU_PCIE_GPIO_RETENTION	0x3b20
#define EXYNOS2400_PMU_PCIE_GPIO_RETENTION_EN	BIT(17)

/* SYSREG PCIe registers */
#define PCIE_SYSREG_HSI1_SHARABLE		0x1100
#define PCIE_SYSREG_HSI1_SHARABLE_MASK		GENMASK(1, 0)
#define PCIE_SYSREG_HSI1_SHARABLE_EN		0x3

/* SSC registers */
#define PCIE_SSC_APB_CLKREQ_TOUT		0x0004
#define SSC_CFG_APB_TIMER_DIS			BIT(10)

#define PCIE_SSC_GEN_CTRL_3			0x1058
#define SSC_GEN_CTRL_3_LTSSM_EN			BIT(0)

#define PCIE_SSC_GEN_CTRL_4			0x105c
#define SSC_GEN_CTRL_4_LTSSM_EN_CLR		BIT(30)

#define PCIE_SSC_LINK_DBG_2			0x10b4
#define SSC_LINK_DBG_2_LTSSM_STATE		GENMASK(5, 0)
#define SSC_LTSSM_L0				0x11

/* CTRL registers */
#define PCIE_CTRL_LINK_CTRL			0x800c
#define CTRL_LINK_CTRL_PERSTN_IN_SEL		BIT(2)

#define PCIE_CTRL_QCH_CTRL			0x8010
#define CTRL_QCH_CTRL_ENABLE_VAL		0x101077
#define CTRL_QCH_CTRL_DISABLE_VAL		0x101000

#define PCIE_CTRL_SS_RW_9			0xb024
#define CTRL_SS_RW_9_DEV_TYPE_MASK		GENMASK(12, 9)
#define CTRL_SS_RW_9_DEV_TYPE_RC		(0x4 << 9)

/* DBI Port Logic registers */
#define PCIE_PORT_AUX_CLK_FREQ			0x0b40
#define PORT_AUX_CLK_FREQ_MASK			GENMASK(9, 0)
#define PORT_AUX_CLK_FREQ_76MHZ			0x4c

struct exynos2400_pcie {
	struct dw_pcie pci;
	struct clk_bulk_data *clks;
	int num_clks;
	struct phy *phy;
	struct regmap *pmu;
	struct regmap *sysreg;
	struct regmap *ssc;
	struct regmap *ctrl;
	struct gpio_desc *perst_gpiod;
};

#define to_exynos2400_pcie(x)	dev_get_drvdata((x)->dev)

static int exynos2400_pcie_start_link(struct dw_pcie *pci)
{
	struct exynos2400_pcie *ep = to_exynos2400_pcie(pci);
	u32 val;

	dw_pcie_dbi_ro_wr_en(pci);
	val = dw_pcie_readl_dbi(pci, PCIE_PORT_AUX_CLK_FREQ);
	val &= ~PORT_AUX_CLK_FREQ_MASK;
	val |= PORT_AUX_CLK_FREQ_76MHZ;
	dw_pcie_writel_dbi(pci, PCIE_PORT_AUX_CLK_FREQ, val);
	dw_pcie_dbi_ro_wr_dis(pci);

	regmap_set_bits(ep->ssc, PCIE_SSC_GEN_CTRL_4,
			SSC_GEN_CTRL_4_LTSSM_EN_CLR);
	regmap_set_bits(ep->ctrl, PCIE_CTRL_LINK_CTRL,
			CTRL_LINK_CTRL_PERSTN_IN_SEL);
	regmap_set_bits(ep->ssc, PCIE_SSC_APB_CLKREQ_TOUT,
			SSC_CFG_APB_TIMER_DIS);

	regmap_set_bits(ep->ssc, PCIE_SSC_GEN_CTRL_3,
			SSC_GEN_CTRL_3_LTSSM_EN);

	return 0;
}

static bool exynos2400_pcie_link_up(struct dw_pcie *pci)
{
	struct exynos2400_pcie *ep = to_exynos2400_pcie(pci);
	u32 val = 0;

	regmap_read(ep->ssc, PCIE_SSC_LINK_DBG_2, &val);
	return FIELD_GET(SSC_LINK_DBG_2_LTSSM_STATE, val) == SSC_LTSSM_L0;
}

static int exynos2400_pcie_host_init(struct dw_pcie_rp *pp)
{
	struct dw_pcie *pci = to_dw_pcie_from_pp(pp);
	struct exynos2400_pcie *ep = to_exynos2400_pcie(pci);
	int ret;

	regmap_set_bits(ep->pmu, EXYNOS2400_PMU_PCIE_GPIO_RETENTION,
			EXYNOS2400_PMU_PCIE_GPIO_RETENTION_EN);

	if (of_dma_is_coherent(pci->dev->of_node))
		regmap_update_bits(ep->sysreg, PCIE_SYSREG_HSI1_SHARABLE,
				   PCIE_SYSREG_HSI1_SHARABLE_MASK,
				   PCIE_SYSREG_HSI1_SHARABLE_EN);

	gpiod_set_value_cansleep(ep->perst_gpiod, 1);

	ret = phy_init(ep->phy);
	if (ret)
		return ret;

	ret = phy_power_on(ep->phy);
	if (ret) {
		phy_exit(ep->phy);
		return ret;
	}

	ret = pci_pwrctrl_create_devices(pci->dev);
	if (ret) {
		phy_power_off(ep->phy);
		phy_exit(ep->phy);
		return ret;
	}

	ret = pci_pwrctrl_power_on_devices(pci->dev);
	if (ret) {
		if (ret != -EPROBE_DEFER)
			pci_pwrctrl_destroy_devices(pci->dev);
		phy_power_off(ep->phy);
		phy_exit(ep->phy);
		return ret;
	}

	regmap_write(ep->ctrl, PCIE_CTRL_QCH_CTRL, CTRL_QCH_CTRL_DISABLE_VAL);

	gpiod_set_value_cansleep(ep->perst_gpiod, 0);
	usleep_range(18000, 20000);

	regmap_update_bits(ep->ctrl, PCIE_CTRL_SS_RW_9,
			   CTRL_SS_RW_9_DEV_TYPE_MASK,
			   CTRL_SS_RW_9_DEV_TYPE_RC);

	return 0;
}

static void exynos2400_pcie_host_deinit(struct dw_pcie_rp *pp)
{
	struct dw_pcie *pci = to_dw_pcie_from_pp(pp);
	struct exynos2400_pcie *ep = to_exynos2400_pcie(pci);

	gpiod_set_value_cansleep(ep->perst_gpiod, 1);
	pci_pwrctrl_power_off_devices(pci->dev);
	pci_pwrctrl_destroy_devices(pci->dev);
	phy_power_off(ep->phy);
	phy_exit(ep->phy);
}

static const struct dw_pcie_host_ops exynos2400_pcie_host_ops = {
	.init = exynos2400_pcie_host_init,
	.deinit = exynos2400_pcie_host_deinit,
};

static const struct dw_pcie_ops exynos2400_dw_pcie_ops = {
	.link_up = exynos2400_pcie_link_up,
	.start_link = exynos2400_pcie_start_link,
};

static int exynos2400_pcie_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct exynos2400_pcie *ep;
	int ret;

	ep = devm_kzalloc(dev, sizeof(*ep), GFP_KERNEL);
	if (!ep)
		return -ENOMEM;

	ep->pci.dev = dev;
	ep->pci.ops = &exynos2400_dw_pcie_ops;

	ep->phy = devm_phy_get(dev, "pcie-phy");
	if (IS_ERR(ep->phy))
		return dev_err_probe(dev, PTR_ERR(ep->phy),
				     "failed to get pcie-phy\n");

	ep->num_clks = devm_clk_bulk_get_all_enabled(dev, &ep->clks);
	if (ep->num_clks < 0)
		return dev_err_probe(dev, ep->num_clks,
				     "failed to get clocks\n");

	ep->pmu = syscon_regmap_lookup_by_phandle(dev->of_node,
						  "samsung,pmu-syscon");
	if (IS_ERR(ep->pmu))
		return PTR_ERR(ep->pmu);

	ep->sysreg = syscon_regmap_lookup_by_phandle(dev->of_node,
						     "samsung,sysreg-pcie");
	if (IS_ERR(ep->sysreg))
		return PTR_ERR(ep->sysreg);

	ep->ssc = syscon_regmap_lookup_by_phandle(dev->of_node,
						  "samsung,ssc-syscon");
	if (IS_ERR(ep->ssc))
		return PTR_ERR(ep->ssc);

	ep->ctrl = syscon_regmap_lookup_by_phandle(dev->of_node,
						   "samsung,ctrl-syscon");
	if (IS_ERR(ep->ctrl))
		return PTR_ERR(ep->ctrl);

	ep->perst_gpiod = devm_gpiod_get_optional(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(ep->perst_gpiod))
		return dev_err_probe(dev, PTR_ERR(ep->perst_gpiod),
				     "failed to get reset gpio\n");

	platform_set_drvdata(pdev, ep);

	pm_runtime_set_active(dev);
	pm_runtime_no_callbacks(dev);
	devm_pm_runtime_enable(dev);

	ep->pci.pp.ops = &exynos2400_pcie_host_ops;

	ret = dw_pcie_host_init(&ep->pci.pp);
	if (ret)
		return dev_err_probe(dev, ret, "failed to initialize host\n");

	return 0;
}

static void exynos2400_pcie_remove(struct platform_device *pdev)
{
	struct exynos2400_pcie *ep = platform_get_drvdata(pdev);

	dw_pcie_host_deinit(&ep->pci.pp);
}

static const struct of_device_id exynos2400_pcie_of_match[] = {
	{ .compatible = "samsung,exynos2400-pcie" },
	{ }
};
MODULE_DEVICE_TABLE(of, exynos2400_pcie_of_match);

static struct platform_driver exynos2400_pcie_driver = {
	.probe = exynos2400_pcie_probe,
	.remove = exynos2400_pcie_remove,
	.driver = {
		.name = "exynos2400-pcie",
		.of_match_table = exynos2400_pcie_of_match,
	},
};
module_platform_driver(exynos2400_pcie_driver);

MODULE_DESCRIPTION("Samsung Exynos 2400 PCIe Host Controller driver");
MODULE_LICENSE("GPL");

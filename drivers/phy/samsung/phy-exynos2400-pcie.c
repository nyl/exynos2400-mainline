// SPDX-License-Identifier: GPL-2.0-only
/*
 * Samsung Exynos 2400 PCIe Synopsys DW-PHY driver
 *
 * Copyright (C) 2026 Samsung Electronics Co., Ltd.
 */

#include <linux/bitfield.h>
#include <linux/delay.h>
#include <linux/firmware.h>
#include <linux/io.h>
#include <linux/mfd/syscon.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/phy/phy.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/regmap.h>

#define EXYNOS2400_PCIE_PHY_FW_NAME		"exynos2400-pcie-phy.bin"

/* SSC registers */
#define PCIE_SSC_RST_CTRL			0x0048
#define SSC_RST_CTRL_COLD_RESET			BIT(0)
#define SSC_RST_CTRL_WARM_RESET			BIT(1)
#define SSC_RST_CTRL_PHY_RESET			BIT(2)

#define PCIE_SSC_PHY_COMMON_CTRL		0x2000
#define SSC_PHY_COMMON_CTRL_BIT28		BIT(28)

#define PCIE_SSC_PHY_REFCLK_CTRL		0x2014
#define SSC_REFCLK_CTRL_REF_USE_PAD		BIT(1)

#define PCIE_SSC_PHY_SRAM_CTRL			0x2018
#define SSC_PHY_SRAM_BYPASS_MODE		GENMASK(1, 0)
#define SSC_PHY_SRAM_BL_BYPASS_MODE		GENMASK(3, 2)
#define SSC_PHY_SRAM_EXT_LD_DONE		BIT(4)
#define SSC_PHY_SRAM_INIT_DONE			BIT(7)

/* CTRL registers */
#define PCIE_CTRL_POWER_OSC_CTRL		0x801c
#define PCIE_CTRL_REFCLK_OPT0			0xa200
#define CTRL_REFCLK_OPT0_PLL_EN			BIT(0)
#define PCIE_CTRL_REFCLK_OPT1			0xa204
#define PCIE_CTRL_REFCLK_OPT2			0xa208
#define PCIE_CTRL_REFCLK_OPT3			0xa20c
#define PCIE_CTRL_REFCLK_OPT6			0xa218
#define PCIE_CTRL_REFCLK_OPT7			0xa21c
#define PCIE_CTRL_SS_RW_9			0xb024
#define CTRL_SS_RW_9_DEV_TYPE_MASK		GENMASK(12, 9)
#define CTRL_SS_RW_9_DEV_TYPE_RC		(0x4 << 9)
#define PCIE_CTRL_SS_RW_15			0xb03c
#define CTRL_SS_RW_15_BIT11			BIT(11)

/* DW-PHY registers */
#define DWPHY_SRAM_OFFSET			0x20000

#define PCIE_DWPHY_MPLLB_VCO_OVRD_IN_0		0x0054
#define DWPHY_VCO_OVRD_CP_INT_GS		GENMASK(6, 0)
#define DWPHY_VCO_OVRD_CP_INT_GS_OVEN		BIT(7)
#define DWPHY_VCO_OVRD_CP_INT_MASK		GENMASK(14, 8)
#define DWPHY_VCO_OVRD_CP_INT_OVEN		BIT(15)
#define DWPHY_VCO_OVRD_CP_INT_GS_VAL		0x42
#define DWPHY_VCO_OVRD_CP_INT_VAL		(0x28 << 8)

#define PCIE_DWPHY_MPLLB_VCO_OVRD_IN_1		0x0058
#define DWPHY_VCO_OVRD_CP_PROP_GS		GENMASK(6, 0)
#define DWPHY_VCO_OVRD_CP_PROP_GS_OVEN		BIT(7)
#define DWPHY_VCO_OVRD_CP_PROP_MASK		GENMASK(14, 8)
#define DWPHY_VCO_OVRD_CP_PROP_OVEN		BIT(15)
#define DWPHY_VCO_OVRD_CP_PROP_GS_VAL		0x1d
#define DWPHY_VCO_OVRD_CP_PROP_VAL		(0x3c << 8)

#define PCIE_DWPHY_MPLLB_ANA_CREG00		0x0378
#define DWPHY_MPLLB_ANA_SPO			BIT(13)

#define PCIE_DWPHY_RX_VCO_CAL_TIME0_LN0		0x42b4
#define PCIE_DWPHY_RX_VCO_CAL_TIME0_LN1		0x4ab4
#define DWPHY_RX_VCO_CNTR_PWRUP_MASK		GENMASK(11, 4)
#define DWPHY_RX_VCO_CNTR_PWRUP_TIME		(0x5f << 4)
#define DWPHY_RX_VCO_UPDATE_MASK		GENMASK(3, 0)
#define DWPHY_RX_VCO_UPDATE_TIME		0xc

#define PCIE_DWPHY_RX_VCO_CAL_TIME1_LN0		0x42b8
#define PCIE_DWPHY_RX_VCO_CAL_TIME1_LN1		0x4ab8
#define DWPHY_RX_VCO_STARTUP_TIME_MASK		GENMASK(9, 3)
#define DWPHY_RX_VCO_STARTUP_TIME		(0x7f << 3)
#define DWPHY_RX_VCO_CNTR_SETTLE_MASK		GENMASK(2, 0)
#define DWPHY_RX_VCO_CNTR_SETTLE_TIME		0x7

#define PCIE_DWPHY_LANE1_OVRD_2			0x4908
#define DWPHY_LANE1_RXDET_OVRD_VAL		BIT(6)
#define DWPHY_LANE1_RXDET_OVRD_EN		BIT(7)

#define PCIE_DWPHY_RAWLANEON1_OVRD_IN_0		0xcf04
#define DWPHY_RX_TERM_OVRD_VAL			BIT(2)
#define DWPHY_RX_TERM_OVRD_EN			BIT(3)

#define PCIE_DWPHY_RAWMEM_CMN24_B0_R1		0x2c004
#define PCIE_DWPHY_RAWMEM_CMN24_B0_R2		0x2c008
#define PCIE_DWPHY_RAWMEM_CMN24_B0_R3		0x2c00c
#define PCIE_DWPHY_RAWMEM_CMN24_B0_R4		0x2c010
#define PCIE_DWPHY_RAWMEM_CMN24_B0_R5		0x2c014
#define PCIE_DWPHY_RAWMEM_CMN24_B2_R1		0x2c104
#define PCIE_DWPHY_RAWMEM_CMN24_B2_R2		0x2c108
#define PCIE_DWPHY_RAWMEM_CMN24_B2_R3		0x2c10c
#define PCIE_DWPHY_RAWMEM_CMN24_B2_R4		0x2c110
#define PCIE_DWPHY_RAWMEM_CMN24_B2_R5		0x2c114

#define PCIE_DWPHY_MEM_CMN24_B8_R1		0x2c404
#define PCIE_DWPHY_MEM_CMN24_B8_R2		0x2c408
#define PCIE_DWPHY_MEM_CMN24_B8_R3		0x2c40c
#define PCIE_DWPHY_MEM_CMN24_B8_R4		0x2c410
#define PCIE_DWPHY_MEM_CMN24_B8_R5		0x2c414
#define PCIE_DWPHY_MEM_CMN24_B8_R6		0x2c418
#define PCIE_DWPHY_MEM_CMN24_B8_R7		0x2c41c

#define PCIE_DWPHY_RAWMEM_CMN39_B9_R20		0x33cd0
#define DWPHY_GEN1_DCC_BYPASS			BIT(10)

struct exynos2400_pcie_phy {
	struct device *dev;
	void __iomem *base;
	struct regmap *ssc;
	struct regmap *ctrl;
	u32 num_lanes;
};

static void exynos2400_pcie_phy_rmw(void __iomem *base, u32 reg,
				    u32 mask, u32 val)
{
	u32 v = readl(base + reg);

	v = (v & ~mask) | (val & mask);
	writel(v, base + reg);
}

static void exynos2400_pcie_phy_tune(struct exynos2400_pcie_phy *ep)
{
	void __iomem *b = ep->base;

	if (ep->num_lanes == 1) {
		exynos2400_pcie_phy_rmw(b, PCIE_DWPHY_LANE1_OVRD_2,
					DWPHY_LANE1_RXDET_OVRD_VAL |
					DWPHY_LANE1_RXDET_OVRD_EN,
					DWPHY_LANE1_RXDET_OVRD_EN);
		exynos2400_pcie_phy_rmw(b, PCIE_DWPHY_RAWLANEON1_OVRD_IN_0,
					DWPHY_RX_TERM_OVRD_VAL |
					DWPHY_RX_TERM_OVRD_EN,
					DWPHY_RX_TERM_OVRD_EN);
	}

	exynos2400_pcie_phy_rmw(b, PCIE_DWPHY_RX_VCO_CAL_TIME0_LN0,
				DWPHY_RX_VCO_CNTR_PWRUP_MASK |
				DWPHY_RX_VCO_UPDATE_MASK,
				DWPHY_RX_VCO_CNTR_PWRUP_TIME |
				DWPHY_RX_VCO_UPDATE_TIME);
	exynos2400_pcie_phy_rmw(b, PCIE_DWPHY_RX_VCO_CAL_TIME0_LN1,
				DWPHY_RX_VCO_CNTR_PWRUP_MASK |
				DWPHY_RX_VCO_UPDATE_MASK,
				DWPHY_RX_VCO_CNTR_PWRUP_TIME |
				DWPHY_RX_VCO_UPDATE_TIME);
	exynos2400_pcie_phy_rmw(b, PCIE_DWPHY_RX_VCO_CAL_TIME1_LN0,
				DWPHY_RX_VCO_STARTUP_TIME_MASK |
				DWPHY_RX_VCO_CNTR_SETTLE_MASK,
				DWPHY_RX_VCO_STARTUP_TIME |
				DWPHY_RX_VCO_CNTR_SETTLE_TIME);
	exynos2400_pcie_phy_rmw(b, PCIE_DWPHY_RX_VCO_CAL_TIME1_LN1,
				DWPHY_RX_VCO_STARTUP_TIME_MASK |
				DWPHY_RX_VCO_CNTR_SETTLE_MASK,
				DWPHY_RX_VCO_STARTUP_TIME |
				DWPHY_RX_VCO_CNTR_SETTLE_TIME);

	writel(0x02ae, b + PCIE_DWPHY_RAWMEM_CMN24_B0_R1);
	writel(0x03ff, b + PCIE_DWPHY_RAWMEM_CMN24_B0_R2);
	writel(0x02ad, b + PCIE_DWPHY_RAWMEM_CMN24_B0_R3);
	writel(0x05fc, b + PCIE_DWPHY_RAWMEM_CMN24_B0_R4);
	writel(0x9016, b + PCIE_DWPHY_RAWMEM_CMN24_B0_R5);

	writel(0x02ae, b + PCIE_DWPHY_RAWMEM_CMN24_B2_R1);
	writel(0x03ff, b + PCIE_DWPHY_RAWMEM_CMN24_B2_R2);
	writel(0x02ad, b + PCIE_DWPHY_RAWMEM_CMN24_B2_R3);
	writel(0x05fc, b + PCIE_DWPHY_RAWMEM_CMN24_B2_R4);
	writel(0x9016, b + PCIE_DWPHY_RAWMEM_CMN24_B2_R5);

	exynos2400_pcie_phy_rmw(b, PCIE_DWPHY_MPLLB_ANA_CREG00,
				DWPHY_MPLLB_ANA_SPO, 0);
	exynos2400_pcie_phy_rmw(b, PCIE_DWPHY_MPLLB_VCO_OVRD_IN_0,
				DWPHY_VCO_OVRD_CP_INT_MASK |
				DWPHY_VCO_OVRD_CP_INT_GS |
				DWPHY_VCO_OVRD_CP_INT_GS_OVEN |
				DWPHY_VCO_OVRD_CP_INT_OVEN,
				DWPHY_VCO_OVRD_CP_INT_GS_OVEN |
				DWPHY_VCO_OVRD_CP_INT_GS_VAL |
				DWPHY_VCO_OVRD_CP_INT_OVEN |
				DWPHY_VCO_OVRD_CP_INT_VAL);
	exynos2400_pcie_phy_rmw(b, PCIE_DWPHY_MPLLB_VCO_OVRD_IN_1,
				DWPHY_VCO_OVRD_CP_PROP_MASK |
				DWPHY_VCO_OVRD_CP_PROP_GS |
				DWPHY_VCO_OVRD_CP_PROP_GS_OVEN |
				DWPHY_VCO_OVRD_CP_PROP_OVEN,
				DWPHY_VCO_OVRD_CP_PROP_GS_OVEN |
				DWPHY_VCO_OVRD_CP_PROP_GS_VAL |
				DWPHY_VCO_OVRD_CP_PROP_OVEN |
				DWPHY_VCO_OVRD_CP_PROP_VAL);

	writel(0x00de, b + PCIE_DWPHY_MEM_CMN24_B8_R1);
	writel(0x1019, b + PCIE_DWPHY_MEM_CMN24_B8_R2);
	writel(0x0015, b + PCIE_DWPHY_MEM_CMN24_B8_R3);
	writel(0xa8c2, b + PCIE_DWPHY_MEM_CMN24_B8_R4);
	writel(0x0016, b + PCIE_DWPHY_MEM_CMN24_B8_R5);
	writel(0xbc9d, b + PCIE_DWPHY_MEM_CMN24_B8_R6);
	writel(0x9016, b + PCIE_DWPHY_MEM_CMN24_B8_R7);

	exynos2400_pcie_phy_rmw(b, PCIE_DWPHY_RAWMEM_CMN39_B9_R20,
				DWPHY_GEN1_DCC_BYPASS, DWPHY_GEN1_DCC_BYPASS);
}

static int exynos2400_pcie_phy_init(struct phy *phy)
{
	struct exynos2400_pcie_phy *ep = phy_get_drvdata(phy);
	const struct firmware *fw;
	u32 val;
	int ret;

	ret = request_firmware(&fw, EXYNOS2400_PCIE_PHY_FW_NAME, ep->dev);
	if (ret) {
		dev_err(ep->dev, "failed to load %s: %d\n",
			EXYNOS2400_PCIE_PHY_FW_NAME, ret);
		return ret;
	}

	/* Cold reset */
	regmap_set_bits(ep->ssc, PCIE_SSC_RST_CTRL, SSC_RST_CTRL_COLD_RESET);
	usleep_range(15, 25);
	regmap_clear_bits(ep->ssc, PCIE_SSC_RST_CTRL, SSC_RST_CTRL_COLD_RESET);

	/* Pre-SRAM refclk and controller configuration */
	regmap_write(ep->ctrl, PCIE_CTRL_POWER_OSC_CTRL, 0);
	regmap_set_bits(ep->ctrl, PCIE_CTRL_REFCLK_OPT1,
			(0x3 << 16) | (0x3 << 14));
	regmap_set_bits(ep->ctrl, PCIE_CTRL_REFCLK_OPT0,
			CTRL_REFCLK_OPT0_PLL_EN);
	regmap_set_bits(ep->ctrl, PCIE_CTRL_REFCLK_OPT2, BIT(26));
	regmap_set_bits(ep->ctrl, PCIE_CTRL_REFCLK_OPT3, BIT(26));
	regmap_write(ep->ctrl, PCIE_CTRL_REFCLK_OPT6, 1);
	regmap_write(ep->ctrl, PCIE_CTRL_REFCLK_OPT7, 1);
	regmap_update_bits(ep->ctrl, PCIE_CTRL_SS_RW_9,
			   CTRL_SS_RW_9_DEV_TYPE_MASK,
			   CTRL_SS_RW_9_DEV_TYPE_RC);

	regmap_set_bits(ep->ssc, PCIE_SSC_RST_CTRL, SSC_RST_CTRL_COLD_RESET);
	usleep_range(10, 20);
	regmap_clear_bits(ep->ssc, PCIE_SSC_RST_CTRL, SSC_RST_CTRL_COLD_RESET);

	regmap_clear_bits(ep->ssc, PCIE_SSC_PHY_REFCLK_CTRL,
			  SSC_REFCLK_CTRL_REF_USE_PAD);
	regmap_set_bits(ep->ssc, PCIE_SSC_PHY_COMMON_CTRL,
			SSC_PHY_COMMON_CTRL_BIT28);
	regmap_clear_bits(ep->ssc, PCIE_SSC_PHY_SRAM_CTRL,
			  SSC_PHY_SRAM_EXT_LD_DONE);
	regmap_set_bits(ep->ssc, PCIE_SSC_RST_CTRL,
			SSC_RST_CTRL_WARM_RESET | SSC_RST_CTRL_PHY_RESET);
	usleep_range(1, 5);

	regmap_clear_bits(ep->ctrl, PCIE_CTRL_SS_RW_15, CTRL_SS_RW_15_BIT11);
	usleep_range(15, 25);

	regmap_update_bits(ep->ssc, PCIE_SSC_PHY_SRAM_CTRL,
			   SSC_PHY_SRAM_BYPASS_MODE |
			   SSC_PHY_SRAM_BL_BYPASS_MODE,
			   SSC_PHY_SRAM_BL_BYPASS_MODE);
	regmap_clear_bits(ep->ssc, PCIE_SSC_RST_CTRL, SSC_RST_CTRL_PHY_RESET);

	ret = regmap_read_poll_timeout(ep->ssc, PCIE_SSC_PHY_SRAM_CTRL, val,
				       val & SSC_PHY_SRAM_INIT_DONE,
				       1000, 1000000);
	if (ret) {
		dev_err(ep->dev, "DW-PHY SRAM init timed out\n");
		release_firmware(fw);
		return ret;
	}

	if (fw->size % sizeof(u32)) {
		dev_err(ep->dev, "invalid firmware size %zu\n", fw->size);
		release_firmware(fw);
		return -EINVAL;
	}

	__iowrite32_copy(ep->base + DWPHY_SRAM_OFFSET, fw->data,
			 fw->size / sizeof(u32));
	release_firmware(fw);

	exynos2400_pcie_phy_tune(ep);

	regmap_set_bits(ep->ssc, PCIE_SSC_PHY_SRAM_CTRL,
			SSC_PHY_SRAM_EXT_LD_DONE);
	regmap_clear_bits(ep->ssc, PCIE_SSC_RST_CTRL, SSC_RST_CTRL_WARM_RESET);

	return 0;
}

static int exynos2400_pcie_phy_exit(struct phy *phy)
{
	struct exynos2400_pcie_phy *ep = phy_get_drvdata(phy);

	regmap_clear_bits(ep->ctrl, PCIE_CTRL_REFCLK_OPT0,
			  CTRL_REFCLK_OPT0_PLL_EN);
	regmap_set_bits(ep->ctrl, PCIE_CTRL_SS_RW_15, CTRL_SS_RW_15_BIT11);

	return 0;
}

static const struct phy_ops exynos2400_pcie_phy_ops = {
	.init = exynos2400_pcie_phy_init,
	.exit = exynos2400_pcie_phy_exit,
	.owner = THIS_MODULE,
};

static int exynos2400_pcie_phy_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct exynos2400_pcie_phy *ep;
	struct phy_provider *provider;
	struct phy *phy;

	ep = devm_kzalloc(dev, sizeof(*ep), GFP_KERNEL);
	if (!ep)
		return -ENOMEM;

	ep->dev = dev;
	ep->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(ep->base))
		return PTR_ERR(ep->base);

	ep->ssc = syscon_regmap_lookup_by_phandle(dev->of_node,
						  "samsung,ssc-syscon");
	if (IS_ERR(ep->ssc))
		return PTR_ERR(ep->ssc);

	ep->ctrl = syscon_regmap_lookup_by_phandle(dev->of_node,
						   "samsung,ctrl-syscon");
	if (IS_ERR(ep->ctrl))
		return PTR_ERR(ep->ctrl);

	ep->num_lanes = 1;
	of_property_read_u32(dev->of_node, "num-lanes", &ep->num_lanes);

	phy = devm_phy_create(dev, NULL, &exynos2400_pcie_phy_ops);
	if (IS_ERR(phy))
		return PTR_ERR(phy);

	phy_set_drvdata(phy, ep);

	pm_runtime_enable(dev);
	provider = devm_of_phy_provider_register(dev, of_phy_simple_xlate);
	return PTR_ERR_OR_ZERO(provider);
}

static const struct of_device_id exynos2400_pcie_phy_of_match[] = {
	{ .compatible = "samsung,exynos2400-pcie-phy" },
	{ }
};
MODULE_DEVICE_TABLE(of, exynos2400_pcie_phy_of_match);

static struct platform_driver exynos2400_pcie_phy_driver = {
	.probe = exynos2400_pcie_phy_probe,
	.driver = {
		.name = "exynos2400-pcie-phy",
		.of_match_table = exynos2400_pcie_phy_of_match,
	},
};
module_platform_driver(exynos2400_pcie_phy_driver);

MODULE_DESCRIPTION("Samsung Exynos 2400 PCIe DW-PHY driver");
MODULE_LICENSE("GPL");

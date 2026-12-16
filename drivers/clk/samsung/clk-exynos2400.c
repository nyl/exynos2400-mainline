// SPDX-License-Identifier: GPL-2.0-only
/*
 * Common Clock Framework support for Exynos2400 SoC.
 *
 * Based on clk-exynos2200.c, Copyright (C) 2025 Ivaylo Ivanov
 * <ivo.ivanov.ivanov1@gmail.com>
 */

#include <linux/clk-provider.h>
#include <linux/of.h>
#include <linux/platform_device.h>

#include <dt-bindings/clock/samsung,exynos2400-cmu.h>

#include "clk.h"
#include "clk-exynos-arm64.h"

/* NOTE: Must be equal to the last clock ID increased by one */
#define CLKS_NR_PERIC0			(CLK_DOUT_PERIC0_USI04 + 1)
#define CLKS_NR_PERIC1			(CLK_GOUT_PERIC1_BT_UART_IPCLK + 1)
#define CLKS_NR_HSI1			(CLK_MOUT_HSI1_NOC_PCIE_USER + 1)
#define CLKS_NR_G3DCORE			(CLK_MOUT_G3DCORE_SWITCH_USER + 1)
#define CLKS_NR_G3D			(CLK_MOUT_G3D_NOCP_USER + 1)
#define CLKS_NR_AUD			(CLK_MOUT_AUD_VTS_DMIC_USER + 1)
#define CLKS_NR_VTS			(CLK_MOUT_VTS_DMIC_USER + 1)

/* ---- CMU_PERIC0 --------------------------------------------------------- */

/* Register Offset definitions for CMU_PERIC0 (0x10800000) */
#define PLL_CON0_MUX_CLKCMU_PERIC0_IP0_USER			0x600
#define PLL_CON1_MUX_CLKCMU_PERIC0_IP0_USER			0x604
#define PLL_CON0_MUX_CLKCMU_PERIC0_IP1_USER			0x610
#define PLL_CON1_MUX_CLKCMU_PERIC0_IP1_USER			0x614
#define PLL_CON0_MUX_CLKCMU_PERIC0_NOC_USER			0x620
#define PLL_CON1_MUX_CLKCMU_PERIC0_NOC_USER			0x624
#define CLK_CON_MUX_MUX_CLK_PERIC0_DBG_UART			0x1000
#define CLK_CON_MUX_MUX_CLK_PERIC0_I2C				0x1004
#define CLK_CON_MUX_MUX_CLK_PERIC0_USI04			0x1008
#define CLK_CON_DIV_DIV_CLK_PERIC0_DBG_UART			0x1800
#define CLK_CON_DIV_DIV_CLK_PERIC0_I2C				0x1804
#define CLK_CON_DIV_DIV_CLK_PERIC0_USI04			0x1808

static const unsigned long peric0_clk_regs[] __initconst = {
	PLL_CON0_MUX_CLKCMU_PERIC0_IP0_USER,
	PLL_CON1_MUX_CLKCMU_PERIC0_IP0_USER,
	PLL_CON0_MUX_CLKCMU_PERIC0_IP1_USER,
	PLL_CON1_MUX_CLKCMU_PERIC0_IP1_USER,
	PLL_CON0_MUX_CLKCMU_PERIC0_NOC_USER,
	PLL_CON1_MUX_CLKCMU_PERIC0_NOC_USER,
	CLK_CON_MUX_MUX_CLK_PERIC0_DBG_UART,
	CLK_CON_MUX_MUX_CLK_PERIC0_I2C,
	CLK_CON_MUX_MUX_CLK_PERIC0_USI04,
	CLK_CON_DIV_DIV_CLK_PERIC0_DBG_UART,
	CLK_CON_DIV_DIV_CLK_PERIC0_I2C,
	CLK_CON_DIV_DIV_CLK_PERIC0_USI04,
};

PNAME(mout_peric0_ip0_user_p)		= { "oscclk", "dout_cmu_peric0_ip0" };
PNAME(mout_peric0_ip1_user_p)		= { "oscclk", "dout_cmu_peric0_ip1" };
PNAME(mout_peric0_noc_user_p)		= { "oscclk", "dout_cmu_peric0_noc" };
PNAME(mout_peric0_dbg_uart_p)		= { "oscclk", "mout_peric0_ip0_user",
					    "mout_peric0_ip1_user", "oscclk" };
PNAME(mout_peric0_i2c_p)		= { "oscclk", "mout_peric0_ip0_user",
					    "mout_peric0_ip1_user", "oscclk" };
PNAME(mout_peric0_usi04_p)		= { "oscclk", "mout_peric0_ip0_user",
					    "mout_peric0_ip1_user", "oscclk" };

static const struct samsung_mux_clock peric0_mux_clks[] __initconst = {
	MUX(CLK_MOUT_PERIC0_IP0_USER, "mout_peric0_ip0_user",
	    mout_peric0_ip0_user_p, PLL_CON0_MUX_CLKCMU_PERIC0_IP0_USER, 4, 1),
	MUX(CLK_MOUT_PERIC0_IP1_USER, "mout_peric0_ip1_user",
	    mout_peric0_ip1_user_p, PLL_CON0_MUX_CLKCMU_PERIC0_IP1_USER, 4, 1),
	MUX(CLK_MOUT_PERIC0_NOC_USER, "mout_peric0_noc_user",
	    mout_peric0_noc_user_p, PLL_CON0_MUX_CLKCMU_PERIC0_NOC_USER, 4, 1),
	MUX(CLK_MOUT_PERIC0_DBG_UART, "mout_peric0_dbg_uart",
	    mout_peric0_dbg_uart_p, CLK_CON_MUX_MUX_CLK_PERIC0_DBG_UART, 0, 2),
	MUX(CLK_MOUT_PERIC0_I2C, "mout_peric0_i2c", mout_peric0_i2c_p,
	    CLK_CON_MUX_MUX_CLK_PERIC0_I2C, 0, 2),
	MUX(CLK_MOUT_PERIC0_USI04, "mout_peric0_usi04", mout_peric0_usi04_p,
	    CLK_CON_MUX_MUX_CLK_PERIC0_USI04, 0, 2),
};

static const struct samsung_div_clock peric0_div_clks[] __initconst = {
	DIV(CLK_DOUT_PERIC0_DBG_UART, "dout_peric0_dbg_uart",
	    "mout_peric0_dbg_uart", CLK_CON_DIV_DIV_CLK_PERIC0_DBG_UART, 0, 4),
	DIV(CLK_DOUT_PERIC0_I2C, "dout_peric0_i2c", "mout_peric0_i2c",
	    CLK_CON_DIV_DIV_CLK_PERIC0_I2C, 0, 4),
	DIV(CLK_DOUT_PERIC0_USI04, "dout_peric0_usi04", "mout_peric0_usi04",
	    CLK_CON_DIV_DIV_CLK_PERIC0_USI04, 0, 7),
};

static const struct samsung_cmu_info peric0_cmu_info __initconst = {
	.mux_clks		= peric0_mux_clks,
	.nr_mux_clks		= ARRAY_SIZE(peric0_mux_clks),
	.div_clks		= peric0_div_clks,
	.nr_div_clks		= ARRAY_SIZE(peric0_div_clks),
	.nr_clk_ids		= CLKS_NR_PERIC0,
	.clk_regs		= peric0_clk_regs,
	.nr_clk_regs		= ARRAY_SIZE(peric0_clk_regs),
	.clk_name		= "noc",
};

/* ---- CMU_PERIC1 --------------------------------------------------------- */

/* Register Offset definitions for CMU_PERIC1 (0x11000000) */
#define PLL_CON0_MUX_CLKCMU_PERIC1_IP0_USER							0x600
#define PLL_CON1_MUX_CLKCMU_PERIC1_IP0_USER							0x604
#define PLL_CON0_MUX_CLKCMU_PERIC1_IP1_USER							0x610
#define PLL_CON1_MUX_CLKCMU_PERIC1_IP1_USER							0x614
#define PLL_CON0_MUX_CLKCMU_PERIC1_NOC_USER							0x620
#define PLL_CON1_MUX_CLKCMU_PERIC1_NOC_USER							0x624
#define CLK_CON_MUX_MUX_CLK_PERIC1_I2C								0x1000
#define CLK_CON_MUX_MUX_CLK_PERIC1_SPI_MS_CTRL							0x1004
#define CLK_CON_MUX_MUX_CLK_PERIC1_UART_BT							0x1008
#define CLK_CON_MUX_MUX_CLK_PERIC1_USI07							0x100c
#define CLK_CON_MUX_MUX_CLK_PERIC1_USI07_SPI_I2C						0x1010
#define CLK_CON_MUX_MUX_CLK_PERIC1_USI08							0x1014
#define CLK_CON_MUX_MUX_CLK_PERIC1_USI08_SPI_I2C						0x1018
#define CLK_CON_MUX_MUX_CLK_PERIC1_USI09							0x101c
#define CLK_CON_MUX_MUX_CLK_PERIC1_USI10							0x1020
#define CLK_CON_DIV_DIV_CLK_PERIC1_I2C								0x1800
#define CLK_CON_DIV_DIV_CLK_PERIC1_SPI_MS_CTRL							0x1804
#define CLK_CON_DIV_DIV_CLK_PERIC1_UART_BT							0x1808
#define CLK_CON_DIV_DIV_CLK_PERIC1_USI07							0x180c
#define CLK_CON_DIV_DIV_CLK_PERIC1_USI07_SPI_I2C						0x1810
#define CLK_CON_DIV_DIV_CLK_PERIC1_USI08							0x1814
#define CLK_CON_DIV_DIV_CLK_PERIC1_USI08_SPI_I2C						0x1818
#define CLK_CON_DIV_DIV_CLK_PERIC1_USI09							0x181c
#define CLK_CON_DIV_DIV_CLK_PERIC1_USI10							0x1820
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_I3C02_IPCLKPORT_I_SCLK                                   0x2000
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_I3C04_IPCLKPORT_I_SCLK                                   0x2004
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_I3C05_IPCLKPORT_I_SCLK                                   0x2008
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_PERIC1_I2C_IPCLKPORT_IPCLK                               0x200c
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_RSTNSYNC_CLK_PERIC1_I2C_IPCLKPORT_CLK                    0x2010
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_RSTNSYNC_SR_CLK_PERIC1_I2C_IPCLKPORT_CLK                 0x2014
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI09_I2C_IPCLKPORT_IPCLK                                0x2018
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI10_I2C_IPCLKPORT_IPCLK                                0x201c
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI14_I2C_IPCLKPORT_IPCLK                                0x2020
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI15_I2C_IPCLKPORT_IPCLK                                0x2024
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI16_I2C_IPCLKPORT_IPCLK                                0x2028
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_BT_UART_IPCLKPORT_PCLK                                   0x202c
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_CMU_PERIC1_IPCLKPORT_PCLK                                0x2030
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_D_TZPC_PERIC1_IPCLKPORT_PCLK                             0x2034
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_GPIO_PERIC1_IPCLKPORT_PCLK                               0x2038
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_I3C02_IPCLKPORT_I_PCLK                                   0x203c
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_I3C04_IPCLKPORT_I_PCLK                                   0x2040
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_I3C05_IPCLKPORT_I_PCLK                                   0x2044
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_PERIC1_I2C_IPCLKPORT_PCLK                                0x2048
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_RSTNSYNC_CLK_PERIC1_NOCP_IPCLKPORT_CLK                   0x204c
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_RSTNSYNC_SR_CLK_PERIC1_NOCP_IPCLKPORT_CLK                0x2050
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_SLH_AXI_MI_P_PERIC1_IPCLKPORT_I_CLK                      0x2054
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_SYSREG_PERIC1_IPCLKPORT_PCLK                             0x2058
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI07_SPI_I2C_IPCLKPORT_PCLK                             0x205c
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI07_USI_IPCLKPORT_PCLK                                 0x2060
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI08_SPI_I2C_IPCLKPORT_PCLK                             0x2064
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI08_USI_IPCLKPORT_PCLK                                 0x2068
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI09_I2C_IPCLKPORT_PCLK                                 0x206c
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI09_USI_IPCLKPORT_PCLK                                 0x2070
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI10_I2C_IPCLKPORT_PCLK                                 0x2074
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI10_USI_IPCLKPORT_PCLK                                 0x2078
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI14_I2C_IPCLKPORT_PCLK                                 0x207c
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI15_I2C_IPCLKPORT_PCLK                                 0x2080
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI16_I2C_IPCLKPORT_PCLK                                 0x2084
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_RSTNSYNC_CLK_PERIC1_OSCCLK_IPCLKPORT_CLK                 0x2088
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_RSTNSYNC_SR_CLK_PERIC1_SPI_MS_CTRL_IPCLKPORT_CLK         0x208c
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_SPI_MULTI_SLV_Q_CTRL_PERIC1_IPCLKPORT_CLK                0x2090
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_BT_UART_IPCLKPORT_IPCLK                                  0x2094
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_RSTNSYNC_SR_CLK_PERIC1_UART_BT_IPCLKPORT_CLK             0x2098
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_RSTNSYNC_SR_CLK_PERIC1_USI07_IPCLKPORT_CLK               0x209c
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI07_USI_IPCLKPORT_IPCLK                                0x20a0
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_RSTNSYNC_SR_CLK_PERIC1_USI07_SPI_I2C_IPCLKPORT_CLK       0x20a4
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI07_SPI_I2C_IPCLKPORT_IPCLK                            0x20a8
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_RSTNSYNC_SR_CLK_PERIC1_USI08_IPCLKPORT_CLK               0x20ac
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI08_USI_IPCLKPORT_IPCLK                                0x20b0
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_RSTNSYNC_SR_CLK_PERIC1_USI08_SPI_I2C_IPCLKPORT_CLK       0x20b4
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI08_SPI_I2C_IPCLKPORT_IPCLK                            0x20b8
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_RSTNSYNC_SR_CLK_PERIC1_USI09_IPCLKPORT_CLK               0x20bc
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI09_USI_IPCLKPORT_IPCLK                                0x20c0
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_RSTNSYNC_SR_CLK_PERIC1_USI10_IPCLKPORT_CLK               0x20c4
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI10_USI_IPCLKPORT_IPCLK                                0x20c8
#define CLK_CON_GAT_CLK_BLK_PERIC1_UID_LH_INT_COMB_PERIC1_IPCLKPORT_PCLK                        0x20cc

static const unsigned long peric1_clk_regs[] __initconst = {
	PLL_CON0_MUX_CLKCMU_PERIC1_IP0_USER,
	PLL_CON1_MUX_CLKCMU_PERIC1_IP0_USER,
	PLL_CON0_MUX_CLKCMU_PERIC1_IP1_USER,
	PLL_CON1_MUX_CLKCMU_PERIC1_IP1_USER,
	PLL_CON0_MUX_CLKCMU_PERIC1_NOC_USER,
	PLL_CON1_MUX_CLKCMU_PERIC1_NOC_USER,
	CLK_CON_MUX_MUX_CLK_PERIC1_I2C,
	CLK_CON_MUX_MUX_CLK_PERIC1_SPI_MS_CTRL,
	CLK_CON_MUX_MUX_CLK_PERIC1_UART_BT,
	CLK_CON_MUX_MUX_CLK_PERIC1_USI07,
	CLK_CON_MUX_MUX_CLK_PERIC1_USI07_SPI_I2C,
	CLK_CON_MUX_MUX_CLK_PERIC1_USI08,
	CLK_CON_MUX_MUX_CLK_PERIC1_USI08_SPI_I2C,
	CLK_CON_MUX_MUX_CLK_PERIC1_USI09,
	CLK_CON_MUX_MUX_CLK_PERIC1_USI10,
	CLK_CON_DIV_DIV_CLK_PERIC1_I2C,
	CLK_CON_DIV_DIV_CLK_PERIC1_SPI_MS_CTRL,
	CLK_CON_DIV_DIV_CLK_PERIC1_UART_BT,
	CLK_CON_DIV_DIV_CLK_PERIC1_USI07,
	CLK_CON_DIV_DIV_CLK_PERIC1_USI07_SPI_I2C,
	CLK_CON_DIV_DIV_CLK_PERIC1_USI08,
	CLK_CON_DIV_DIV_CLK_PERIC1_USI08_SPI_I2C,
	CLK_CON_DIV_DIV_CLK_PERIC1_USI09,
	CLK_CON_DIV_DIV_CLK_PERIC1_USI10,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_I3C02_IPCLKPORT_I_SCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_I3C04_IPCLKPORT_I_SCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_I3C05_IPCLKPORT_I_SCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_PERIC1_I2C_IPCLKPORT_IPCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_RSTNSYNC_CLK_PERIC1_I2C_IPCLKPORT_CLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_RSTNSYNC_SR_CLK_PERIC1_I2C_IPCLKPORT_CLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI09_I2C_IPCLKPORT_IPCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI10_I2C_IPCLKPORT_IPCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI14_I2C_IPCLKPORT_IPCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI15_I2C_IPCLKPORT_IPCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI16_I2C_IPCLKPORT_IPCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_BT_UART_IPCLKPORT_PCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_CMU_PERIC1_IPCLKPORT_PCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_D_TZPC_PERIC1_IPCLKPORT_PCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_GPIO_PERIC1_IPCLKPORT_PCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_I3C02_IPCLKPORT_I_PCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_I3C04_IPCLKPORT_I_PCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_I3C05_IPCLKPORT_I_PCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_PERIC1_I2C_IPCLKPORT_PCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_RSTNSYNC_CLK_PERIC1_NOCP_IPCLKPORT_CLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_RSTNSYNC_SR_CLK_PERIC1_NOCP_IPCLKPORT_CLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_SLH_AXI_MI_P_PERIC1_IPCLKPORT_I_CLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_SYSREG_PERIC1_IPCLKPORT_PCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI07_SPI_I2C_IPCLKPORT_PCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI07_USI_IPCLKPORT_PCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI08_SPI_I2C_IPCLKPORT_PCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI08_USI_IPCLKPORT_PCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI09_I2C_IPCLKPORT_PCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI09_USI_IPCLKPORT_PCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI10_I2C_IPCLKPORT_PCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI10_USI_IPCLKPORT_PCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI14_I2C_IPCLKPORT_PCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI15_I2C_IPCLKPORT_PCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI16_I2C_IPCLKPORT_PCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_RSTNSYNC_CLK_PERIC1_OSCCLK_IPCLKPORT_CLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_RSTNSYNC_SR_CLK_PERIC1_SPI_MS_CTRL_IPCLKPORT_CLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_SPI_MULTI_SLV_Q_CTRL_PERIC1_IPCLKPORT_CLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_BT_UART_IPCLKPORT_IPCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_RSTNSYNC_SR_CLK_PERIC1_UART_BT_IPCLKPORT_CLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_RSTNSYNC_SR_CLK_PERIC1_USI07_IPCLKPORT_CLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI07_USI_IPCLKPORT_IPCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_RSTNSYNC_SR_CLK_PERIC1_USI07_SPI_I2C_IPCLKPORT_CLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI07_SPI_I2C_IPCLKPORT_IPCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_RSTNSYNC_SR_CLK_PERIC1_USI08_IPCLKPORT_CLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI08_USI_IPCLKPORT_IPCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_RSTNSYNC_SR_CLK_PERIC1_USI08_SPI_I2C_IPCLKPORT_CLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI08_SPI_I2C_IPCLKPORT_IPCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_RSTNSYNC_SR_CLK_PERIC1_USI09_IPCLKPORT_CLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI09_USI_IPCLKPORT_IPCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_RSTNSYNC_SR_CLK_PERIC1_USI10_IPCLKPORT_CLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_USI10_USI_IPCLKPORT_IPCLK,
	CLK_CON_GAT_CLK_BLK_PERIC1_UID_LH_INT_COMB_PERIC1_IPCLKPORT_PCLK,
};

PNAME(mout_peric1_ip0_user_p)		= { "oscclk", "dout_cmu_peric1_ip0" };
PNAME(mout_peric1_ip1_user_p)		= { "oscclk", "dout_cmu_peric1_ip1" };
PNAME(mout_peric1_noc_user_p)		= { "oscclk", "dout_cmu_peric1_noc" };
PNAME(mout_peric1_i2c_p)		= { "oscclk", "mout_peric1_ip0_user",
					    "mout_peric1_ip1_user", "oscclk" };
PNAME(mout_peric1_spi_ms_ctrl_p)	= { "oscclk", "mout_peric1_ip0_user",
					    "mout_peric1_ip1_user", "oscclk" };
PNAME(mout_peric1_uart_bt_p)		= { "oscclk", "mout_peric1_ip0_user",
					    "mout_peric1_ip1_user", "oscclk" };
PNAME(mout_peric1_usi07_p)		= { "oscclk", "mout_peric1_ip0_user",
					    "mout_peric1_ip1_user", "oscclk" };
PNAME(mout_peric1_usi07_spi_i2c_p)	= { "oscclk", "mout_peric1_ip0_user",
					    "mout_peric1_ip1_user", "oscclk" };
PNAME(mout_peric1_usi08_p)		= { "oscclk", "mout_peric1_ip0_user",
					    "mout_peric1_ip1_user", "oscclk" };
PNAME(mout_peric1_usi08_spi_i2c_p)	= { "oscclk", "mout_peric1_ip0_user",
					    "mout_peric1_ip1_user", "oscclk" };
PNAME(mout_peric1_usi09_p)		= { "oscclk", "mout_peric1_ip0_user",
					    "mout_peric1_ip1_user", "oscclk" };
PNAME(mout_peric1_usi10_p)		= { "oscclk", "mout_peric1_ip0_user",
					    "mout_peric1_ip1_user", "oscclk" };

static const struct samsung_mux_clock peric1_mux_clks[] __initconst = {
	MUX(CLK_MOUT_PERIC1_IP0_USER, "mout_peric1_ip0_user",
	    mout_peric1_ip0_user_p, PLL_CON0_MUX_CLKCMU_PERIC1_IP0_USER, 4, 1),
	MUX(CLK_MOUT_PERIC1_IP1_USER, "mout_peric1_ip1_user",
	    mout_peric1_ip1_user_p, PLL_CON0_MUX_CLKCMU_PERIC1_IP1_USER, 4, 1),
	MUX(CLK_MOUT_PERIC1_NOC_USER, "mout_peric1_noc_user",
	    mout_peric1_noc_user_p, PLL_CON0_MUX_CLKCMU_PERIC1_NOC_USER, 4, 1),
	MUX(CLK_MOUT_PERIC1_I2C, "mout_peric1_i2c", mout_peric1_i2c_p,
	    CLK_CON_MUX_MUX_CLK_PERIC1_I2C, 0, 2),
	MUX(CLK_MOUT_PERIC1_SPI_MS_CTRL, "mout_peric1_spi_ms_ctrl",
	    mout_peric1_spi_ms_ctrl_p, CLK_CON_MUX_MUX_CLK_PERIC1_SPI_MS_CTRL,
	    0, 2),
	MUX(CLK_MOUT_PERIC1_UART_BT, "mout_peric1_uart_bt",
	    mout_peric1_uart_bt_p, CLK_CON_MUX_MUX_CLK_PERIC1_UART_BT, 0, 2),
	MUX(CLK_MOUT_PERIC1_USI07, "mout_peric1_usi07", mout_peric1_usi07_p,
	    CLK_CON_MUX_MUX_CLK_PERIC1_USI07, 0, 2),
	MUX(CLK_MOUT_PERIC1_USI07_SPI_I2C, "mout_peric1_usi07_spi_i2c",
	    mout_peric1_usi07_spi_i2c_p,
	    CLK_CON_MUX_MUX_CLK_PERIC1_USI07_SPI_I2C, 0, 2),
	MUX(CLK_MOUT_PERIC1_USI08, "mout_peric1_usi08", mout_peric1_usi08_p,
	    CLK_CON_MUX_MUX_CLK_PERIC1_USI08, 0, 2),
	MUX(CLK_MOUT_PERIC1_USI08_SPI_I2C, "mout_peric1_usi08_spi_i2c",
	    mout_peric1_usi08_spi_i2c_p,
	    CLK_CON_MUX_MUX_CLK_PERIC1_USI08_SPI_I2C, 0, 2),
	MUX(CLK_MOUT_PERIC1_USI09, "mout_peric1_usi09", mout_peric1_usi09_p,
	    CLK_CON_MUX_MUX_CLK_PERIC1_USI09, 0, 2),
	MUX(CLK_MOUT_PERIC1_USI10, "mout_peric1_usi10", mout_peric1_usi10_p,
	    CLK_CON_MUX_MUX_CLK_PERIC1_USI10, 0, 2),
};

static const struct samsung_div_clock peric1_div_clks[] __initconst = {
	DIV(CLK_DOUT_PERIC1_I2C, "dout_peric1_i2c", "mout_peric1_i2c",
	    CLK_CON_DIV_DIV_CLK_PERIC1_I2C, 0, 4),
	DIV(CLK_DOUT_PERIC1_SPI_MS_CTRL, "dout_peric1_spi_ms_ctrl",
	    "mout_peric1_spi_ms_ctrl", CLK_CON_DIV_DIV_CLK_PERIC1_SPI_MS_CTRL,
	    0, 7),
	DIV(CLK_DOUT_PERIC1_UART_BT, "dout_peric1_uart_bt",
	    "mout_peric1_uart_bt", CLK_CON_DIV_DIV_CLK_PERIC1_UART_BT, 0, 4),
	DIV(CLK_DOUT_PERIC1_USI07, "dout_peric1_usi07", "mout_peric1_usi07",
	    CLK_CON_DIV_DIV_CLK_PERIC1_USI07, 0, 7),
	DIV(CLK_DOUT_PERIC1_USI07_SPI_I2C, "dout_peric1_usi07_spi_i2c",
	    "mout_peric1_usi07_spi_i2c",
	    CLK_CON_DIV_DIV_CLK_PERIC1_USI07_SPI_I2C, 0, 4),
	DIV(CLK_DOUT_PERIC1_USI08, "dout_peric1_usi08", "mout_peric1_usi08",
	    CLK_CON_DIV_DIV_CLK_PERIC1_USI08, 0, 7),
	DIV(CLK_DOUT_PERIC1_USI08_SPI_I2C, "dout_peric1_usi08_spi_i2c",
	    "mout_peric1_usi08_spi_i2c",
	    CLK_CON_DIV_DIV_CLK_PERIC1_USI08_SPI_I2C, 0, 4),
	DIV(CLK_DOUT_PERIC1_USI09, "dout_peric1_usi09", "mout_peric1_usi09",
	    CLK_CON_DIV_DIV_CLK_PERIC1_USI09, 0, 7),
	DIV(CLK_DOUT_PERIC1_USI10, "dout_peric1_usi10", "mout_peric1_usi10",
	    CLK_CON_DIV_DIV_CLK_PERIC1_USI10, 0, 7),
};

static const struct samsung_gate_clock peric1_gate_clks[] __initconst = {
	GATE(CLK_GOUT_PERIC1_BT_UART_PCLK, "gout_peric1_bt_uart_pclk",
	     "mout_peric1_noc_user",
	     CLK_CON_GAT_CLK_BLK_PERIC1_UID_BT_UART_IPCLKPORT_PCLK, 21, 0, 0),
	GATE(CLK_GOUT_PERIC1_BT_UART_IPCLK, "gout_peric1_bt_uart_ipclk",
	     "dout_peric1_uart_bt",
	     CLK_CON_GAT_CLK_BLK_PERIC1_UID_RSTNSYNC_SR_CLK_PERIC1_UART_BT_IPCLKPORT_CLK,
	     21, CLK_SET_RATE_PARENT, 0),
};

static const struct samsung_cmu_info peric1_cmu_info __initconst = {
	.mux_clks		= peric1_mux_clks,
	.nr_mux_clks		= ARRAY_SIZE(peric1_mux_clks),
	.div_clks		= peric1_div_clks,
	.nr_div_clks		= ARRAY_SIZE(peric1_div_clks),
	.gate_clks		= peric1_gate_clks,
	.nr_gate_clks		= ARRAY_SIZE(peric1_gate_clks),
	.nr_clk_ids		= CLKS_NR_PERIC1,
	.clk_regs		= peric1_clk_regs,
	.nr_clk_regs		= ARRAY_SIZE(peric1_clk_regs),
	.clk_name		= "noc",
};

/* ---- CMU_G3DCORE -------------------------------------------------------- */

/* Register Offset definitions for CMU_G3DCORE (0x22030000) */
#define PLL_CON0_MUX_CLKCMU_G3DCORE_SWITCH_USER			0x600
#define PLL_CON1_MUX_CLKCMU_G3DCORE_SWITCH_USER			0x604

static const unsigned long g3dcore_clk_regs[] __initconst = {
	PLL_CON0_MUX_CLKCMU_G3DCORE_SWITCH_USER,
	PLL_CON1_MUX_CLKCMU_G3DCORE_SWITCH_USER,
};

PNAME(mout_g3dcore_switch_user_p)	= { "oscclk", "dout_cmu_g3dcore_switch" };

static const struct samsung_mux_clock g3dcore_mux_clks[] __initconst = {
	MUX(CLK_MOUT_G3DCORE_SWITCH_USER, "mout_g3dcore_switch_user",
	    mout_g3dcore_switch_user_p, PLL_CON0_MUX_CLKCMU_G3DCORE_SWITCH_USER,
	    4, 1),
};

static const struct samsung_cmu_info g3dcore_cmu_info __initconst = {
	.mux_clks		= g3dcore_mux_clks,
	.nr_mux_clks		= ARRAY_SIZE(g3dcore_mux_clks),
	.nr_clk_ids		= CLKS_NR_G3DCORE,
	.clk_regs		= g3dcore_clk_regs,
	.nr_clk_regs		= ARRAY_SIZE(g3dcore_clk_regs),
	.clk_name		= "switch",
};

/* ---- CMU_G3D ------------------------------------------------------------ */

/* Register Offset definitions for CMU_G3D (0x22020000) */
#define PLL_CON0_MUX_CLKCMU_G3D_NOCP_USER			0x600
#define PLL_CON1_MUX_CLKCMU_G3D_NOCP_USER			0x604

static const unsigned long g3d_clk_regs[] __initconst = {
	PLL_CON0_MUX_CLKCMU_G3D_NOCP_USER,
	PLL_CON1_MUX_CLKCMU_G3D_NOCP_USER,
};

PNAME(mout_g3d_nocp_user_p)		= { "oscclk", "dout_cmu_g3d_nocp" };

static const struct samsung_mux_clock g3d_mux_clks[] __initconst = {
	MUX(CLK_MOUT_G3D_NOCP_USER, "mout_g3d_nocp_user",
	    mout_g3d_nocp_user_p, PLL_CON0_MUX_CLKCMU_G3D_NOCP_USER, 4, 1),
};

static const struct samsung_cmu_info g3d_cmu_info __initconst = {
	.mux_clks		= g3d_mux_clks,
	.nr_mux_clks		= ARRAY_SIZE(g3d_mux_clks),
	.nr_clk_ids		= CLKS_NR_G3D,
	.clk_regs		= g3d_clk_regs,
	.nr_clk_regs		= ARRAY_SIZE(g3d_clk_regs),
	.clk_name		= "nocp",
};

/* ---- CMU_HSI1 ----------------------------------------------------------- */

/* Register Offset definitions for CMU_HSI1 (0x18000000) */
#define PLL_CON0_MUX_CLKCMU_HSI1_NOC_PCIE_USER			0x600
#define PLL_CON1_MUX_CLKCMU_HSI1_NOC_PCIE_USER			0x604
#define PLL_CON0_MUX_CLKCMU_HSI1_NOC_USER			0x610
#define PLL_CON1_MUX_CLKCMU_HSI1_NOC_USER			0x614

static const unsigned long hsi1_clk_regs[] __initconst = {
	PLL_CON0_MUX_CLKCMU_HSI1_NOC_PCIE_USER,
	PLL_CON1_MUX_CLKCMU_HSI1_NOC_PCIE_USER,
	PLL_CON0_MUX_CLKCMU_HSI1_NOC_USER,
	PLL_CON1_MUX_CLKCMU_HSI1_NOC_USER,
};

PNAME(mout_hsi1_noc_user_p)		= { "oscclk", "dout_cmu_hsi1_noc" };
PNAME(mout_hsi1_noc_pcie_user_p)	= { "oscclk", "dout_cmu_hsi1_noc_pcie" };

static const struct samsung_mux_clock hsi1_mux_clks[] __initconst = {
	MUX(CLK_MOUT_HSI1_NOC_USER, "mout_hsi1_noc_user",
	    mout_hsi1_noc_user_p, PLL_CON0_MUX_CLKCMU_HSI1_NOC_USER, 4, 1),
	MUX(CLK_MOUT_HSI1_NOC_PCIE_USER, "mout_hsi1_noc_pcie_user",
	    mout_hsi1_noc_pcie_user_p, PLL_CON0_MUX_CLKCMU_HSI1_NOC_PCIE_USER,
	    4, 1),
};

static const struct samsung_cmu_info hsi1_cmu_info __initconst = {
	.mux_clks		= hsi1_mux_clks,
	.nr_mux_clks		= ARRAY_SIZE(hsi1_mux_clks),
	.nr_clk_ids		= CLKS_NR_HSI1,
	.clk_regs		= hsi1_clk_regs,
	.nr_clk_regs		= ARRAY_SIZE(hsi1_clk_regs),
	.clk_name		= "noc",
};

/* ---- CMU_AUD ------------------------------------------------------------ */

/* Register Offset definitions for CMU_AUD (0x12000000) */
#define PLL_CON0_MUX_CLKCMU_AUD_AUDIF0_USER			0x600
#define PLL_CON0_MUX_CLKCMU_AUD_AUDIF1_USER			0x610
#define PLL_CON0_MUX_CLKCMU_AUD_CPU_USER			0x620
#define PLL_CON0_MUX_CLKCMU_AUD_NOC_USER			0x630
#define PLL_CON0_MUX_CLKVTS_AUD_DMIC_USER			0x640

#define CLK_CON_MUX_MUX_CLK_AUD_AUDIF				0x1000
#define CLK_CON_MUX_MUX_CLK_AUD_CPU				0x1004
#define CLK_CON_MUX_MUX_CLK_AUD_NOC				0x100c
#define CLK_CON_MUX_MUX_CLK_AUD_SERIAL_LIF			0x1018
#define CLK_CON_MUX_MUX_CLK_AUD_SERIAL_LIF_CORE			0x101c
#define CLK_CON_MUX_MUX_CLK_AUD_UAIF0				0x1020
#define CLK_CON_MUX_MUX_CLK_AUD_UAIF1				0x1024
#define CLK_CON_MUX_MUX_CLK_AUD_UAIF2				0x1028
#define CLK_CON_MUX_MUX_CLK_AUD_UAIF3				0x102c
#define CLK_CON_MUX_MUX_CLK_AUD_UAIF4				0x1030
#define CLK_CON_MUX_MUX_CLK_AUD_UAIF5				0x1034
#define CLK_CON_MUX_MUX_CLK_AUD_UAIF6				0x1038

#define CLK_CON_DIV_DIV_CLK_AUD_AUDIF				0x1804
#define CLK_CON_DIV_DIV_CLK_AUD_CNT				0x1808
#define CLK_CON_DIV_DIV_CLK_AUD_NOC				0x1820
#define CLK_CON_DIV_DIV_CLK_AUD_SERIAL_LIF			0x182c
#define CLK_CON_DIV_DIV_CLK_AUD_SERIAL_LIF_CORE			0x1830
#define CLK_CON_DIV_DIV_CLK_AUD_UAIF0				0x1834
#define CLK_CON_DIV_DIV_CLK_AUD_UAIF1				0x1838
#define CLK_CON_DIV_DIV_CLK_AUD_UAIF2				0x183c
#define CLK_CON_DIV_DIV_CLK_AUD_UAIF3				0x1840
#define CLK_CON_DIV_DIV_CLK_AUD_UAIF4				0x1844
#define CLK_CON_DIV_DIV_CLK_AUD_UAIF5				0x1848
#define CLK_CON_DIV_DIV_CLK_AUD_UAIF6				0x184c

#define CLK_CON_GAT_CLK_BLK_AUD_UID_ABOX_IPCLKPORT_BCLK_CNT	0x2004
#define CLK_CON_GAT_CLK_BLK_AUD_UID_DMIC_AUD0_CLK		0x2048
#define CLK_CON_GAT_CLK_BLK_AUD_UID_DMIC_AUD1_CLK		0x204c
#define CLK_CON_GAT_CLK_BLK_AUD_UID_DMIC_AUD2_CLK		0x2050
#define CLK_CON_GAT_CLK_BLK_AUD_UID_DMIC_AUD0_PCLK		0x20b4
#define CLK_CON_GAT_CLK_BLK_AUD_UID_DMIC_AUD1_PCLK		0x20b8
#define CLK_CON_GAT_CLK_BLK_AUD_UID_DMIC_AUD2_PCLK		0x20bc
#define CLK_CON_GAT_CLK_BLK_AUD_UID_SERIAL_LIF_ACLK		0x20e8
#define CLK_CON_GAT_CLK_BLK_AUD_UID_SERIAL_LIF_PCLK		0x20ec
#define CLK_CON_GAT_CLK_BLK_AUD_UID_SERIAL_LIF_BCLK		0x2148
#define CLK_CON_GAT_CLK_BLK_AUD_UID_SERIAL_LIF_CCLK		0x2154
#define CLK_CON_GAT_CLK_BLK_AUD_UID_ABOX_IPCLKPORT_BCLK_UAIF0	0x2158
#define CLK_CON_GAT_CLK_BLK_AUD_UID_ABOX_IPCLKPORT_BCLK_UAIF1	0x2164
#define CLK_CON_GAT_CLK_BLK_AUD_UID_ABOX_IPCLKPORT_BCLK_UAIF2	0x2170
#define CLK_CON_GAT_CLK_BLK_AUD_UID_ABOX_IPCLKPORT_BCLK_UAIF3	0x217c
#define CLK_CON_GAT_CLK_BLK_AUD_UID_ABOX_IPCLKPORT_BCLK_UAIF4	0x2188
#define CLK_CON_GAT_CLK_BLK_AUD_UID_ABOX_IPCLKPORT_BCLK_UAIF5	0x2194
#define CLK_CON_GAT_CLK_BLK_AUD_UID_ABOX_IPCLKPORT_BCLK_UAIF6	0x21a0

static const unsigned long aud_clk_regs[] __initconst = {
	PLL_CON0_MUX_CLKCMU_AUD_AUDIF0_USER,
	PLL_CON0_MUX_CLKCMU_AUD_AUDIF1_USER,
	PLL_CON0_MUX_CLKCMU_AUD_CPU_USER,
	PLL_CON0_MUX_CLKCMU_AUD_NOC_USER,
	PLL_CON0_MUX_CLKVTS_AUD_DMIC_USER,
	CLK_CON_MUX_MUX_CLK_AUD_AUDIF,
	CLK_CON_MUX_MUX_CLK_AUD_CPU,
	CLK_CON_MUX_MUX_CLK_AUD_NOC,
	CLK_CON_MUX_MUX_CLK_AUD_SERIAL_LIF,
	CLK_CON_MUX_MUX_CLK_AUD_SERIAL_LIF_CORE,
	CLK_CON_MUX_MUX_CLK_AUD_UAIF0,
	CLK_CON_MUX_MUX_CLK_AUD_UAIF1,
	CLK_CON_MUX_MUX_CLK_AUD_UAIF2,
	CLK_CON_MUX_MUX_CLK_AUD_UAIF3,
	CLK_CON_MUX_MUX_CLK_AUD_UAIF4,
	CLK_CON_MUX_MUX_CLK_AUD_UAIF5,
	CLK_CON_MUX_MUX_CLK_AUD_UAIF6,
	CLK_CON_DIV_DIV_CLK_AUD_AUDIF,
	CLK_CON_DIV_DIV_CLK_AUD_CNT,
	CLK_CON_DIV_DIV_CLK_AUD_NOC,
	CLK_CON_DIV_DIV_CLK_AUD_SERIAL_LIF,
	CLK_CON_DIV_DIV_CLK_AUD_SERIAL_LIF_CORE,
	CLK_CON_DIV_DIV_CLK_AUD_UAIF0,
	CLK_CON_DIV_DIV_CLK_AUD_UAIF1,
	CLK_CON_DIV_DIV_CLK_AUD_UAIF2,
	CLK_CON_DIV_DIV_CLK_AUD_UAIF3,
	CLK_CON_DIV_DIV_CLK_AUD_UAIF4,
	CLK_CON_DIV_DIV_CLK_AUD_UAIF5,
	CLK_CON_DIV_DIV_CLK_AUD_UAIF6,
	CLK_CON_GAT_CLK_BLK_AUD_UID_ABOX_IPCLKPORT_BCLK_CNT,
	CLK_CON_GAT_CLK_BLK_AUD_UID_DMIC_AUD0_CLK,
	CLK_CON_GAT_CLK_BLK_AUD_UID_DMIC_AUD1_CLK,
	CLK_CON_GAT_CLK_BLK_AUD_UID_DMIC_AUD2_CLK,
	CLK_CON_GAT_CLK_BLK_AUD_UID_DMIC_AUD0_PCLK,
	CLK_CON_GAT_CLK_BLK_AUD_UID_DMIC_AUD1_PCLK,
	CLK_CON_GAT_CLK_BLK_AUD_UID_DMIC_AUD2_PCLK,
	CLK_CON_GAT_CLK_BLK_AUD_UID_SERIAL_LIF_ACLK,
	CLK_CON_GAT_CLK_BLK_AUD_UID_SERIAL_LIF_PCLK,
	CLK_CON_GAT_CLK_BLK_AUD_UID_SERIAL_LIF_BCLK,
	CLK_CON_GAT_CLK_BLK_AUD_UID_SERIAL_LIF_CCLK,
	CLK_CON_GAT_CLK_BLK_AUD_UID_ABOX_IPCLKPORT_BCLK_UAIF0,
	CLK_CON_GAT_CLK_BLK_AUD_UID_ABOX_IPCLKPORT_BCLK_UAIF1,
	CLK_CON_GAT_CLK_BLK_AUD_UID_ABOX_IPCLKPORT_BCLK_UAIF2,
	CLK_CON_GAT_CLK_BLK_AUD_UID_ABOX_IPCLKPORT_BCLK_UAIF3,
	CLK_CON_GAT_CLK_BLK_AUD_UID_ABOX_IPCLKPORT_BCLK_UAIF4,
	CLK_CON_GAT_CLK_BLK_AUD_UID_ABOX_IPCLKPORT_BCLK_UAIF5,
	CLK_CON_GAT_CLK_BLK_AUD_UID_ABOX_IPCLKPORT_BCLK_UAIF6,
};

PNAME(mout_aud_audif0_user_p)	= { "oscclk", "dout_cmu_aud_audif0" };
PNAME(mout_aud_audif1_user_p)	= { "oscclk", "dout_cmu_aud_audif1" };
PNAME(mout_aud_cpu_user_p)	= { "oscclk", "dout_cmu_aud_cpu" };
PNAME(mout_aud_noc_user_p)	= { "oscclk", "dout_cmu_aud_noc" };
PNAME(mout_aud_vts_dmic_user_p) = { "xtcxo", "dout_vts_aud_dmic" };
PNAME(mout_aud_audif_p)		= { "oscclk", "oscclk", "oscclk", "mout_aud_cpu_user" };
PNAME(mout_aud_cpu_p)		= { "oscclk", "mout_aud_cpu_user" };
PNAME(mout_aud_noc_p)		= { "oscclk", "mout_aud_noc_user", "mout_aud_cpu_user" };
PNAME(mout_aud_uaif_p)		= { "xtcxo", "mout_aud_audif0_user",
				    "mout_aud_audif1_user", "dout_aud_audif" };

static const struct samsung_mux_clock aud_mux_clks[] __initconst = {
	MUX(CLK_MOUT_AUD_AUDIF0_USER, "mout_aud_audif0_user",
	    mout_aud_audif0_user_p, PLL_CON0_MUX_CLKCMU_AUD_AUDIF0_USER, 4, 1),
	MUX(CLK_MOUT_AUD_AUDIF1_USER, "mout_aud_audif1_user",
	    mout_aud_audif1_user_p, PLL_CON0_MUX_CLKCMU_AUD_AUDIF1_USER, 4, 1),
	MUX(CLK_MOUT_AUD_CPU_USER, "mout_aud_cpu_user",
	    mout_aud_cpu_user_p, PLL_CON0_MUX_CLKCMU_AUD_CPU_USER, 4, 1),
	MUX(CLK_MOUT_AUD_NOC_USER, "mout_aud_noc_user",
	    mout_aud_noc_user_p, PLL_CON0_MUX_CLKCMU_AUD_NOC_USER, 4, 1),
	MUX(CLK_MOUT_AUD_VTS_DMIC_USER, "mout_aud_vts_dmic_user",
	    mout_aud_vts_dmic_user_p, PLL_CON0_MUX_CLKVTS_AUD_DMIC_USER, 4, 1),
	MUX(CLK_MOUT_AUD_AUDIF, "mout_aud_audif", mout_aud_audif_p,
	    CLK_CON_MUX_MUX_CLK_AUD_AUDIF, 0, 1),
	MUX(CLK_MOUT_AUD_CPU, "mout_aud_cpu", mout_aud_cpu_p,
	    CLK_CON_MUX_MUX_CLK_AUD_CPU, 0, 2),
	MUX(CLK_MOUT_AUD_NOC, "mout_aud_noc", mout_aud_noc_p,
	    CLK_CON_MUX_MUX_CLK_AUD_NOC, 0, 2),
	MUX(CLK_MOUT_AUD_UAIF0, "mout_aud_uaif0", mout_aud_uaif_p,
	    CLK_CON_MUX_MUX_CLK_AUD_UAIF0, 0, 3),
	MUX(CLK_MOUT_AUD_UAIF1, "mout_aud_uaif1", mout_aud_uaif_p,
	    CLK_CON_MUX_MUX_CLK_AUD_UAIF1, 0, 3),
	MUX(CLK_MOUT_AUD_UAIF2, "mout_aud_uaif2", mout_aud_uaif_p,
	    CLK_CON_MUX_MUX_CLK_AUD_UAIF2, 0, 3),
	MUX(CLK_MOUT_AUD_UAIF3, "mout_aud_uaif3", mout_aud_uaif_p,
	    CLK_CON_MUX_MUX_CLK_AUD_UAIF3, 0, 3),
	MUX(CLK_MOUT_AUD_UAIF4, "mout_aud_uaif4", mout_aud_uaif_p,
	    CLK_CON_MUX_MUX_CLK_AUD_UAIF4, 0, 2),
	MUX(CLK_MOUT_AUD_UAIF5, "mout_aud_uaif5", mout_aud_uaif_p,
	    CLK_CON_MUX_MUX_CLK_AUD_UAIF5, 0, 2),
	MUX(CLK_MOUT_AUD_UAIF6, "mout_aud_uaif6", mout_aud_uaif_p,
	    CLK_CON_MUX_MUX_CLK_AUD_UAIF6, 0, 3),
	MUX(CLK_MOUT_AUD_SERIAL_LIF, "mout_aud_serial_lif", mout_aud_uaif_p,
	    CLK_CON_MUX_MUX_CLK_AUD_SERIAL_LIF, 0, 2),
	MUX(CLK_MOUT_AUD_SERIAL_LIF_CORE, "mout_aud_serial_lif_core", mout_aud_uaif_p,
	    CLK_CON_MUX_MUX_CLK_AUD_SERIAL_LIF_CORE, 0, 1),
};

static const struct samsung_div_clock aud_div_clks[] __initconst = {
	DIV(CLK_DOUT_AUD_AUDIF, "dout_aud_audif", "mout_aud_audif",
	    CLK_CON_DIV_DIV_CLK_AUD_AUDIF, 0, 9),
	DIV(CLK_DOUT_AUD_CNT, "dout_aud_cnt", "xtcxo",
	    CLK_CON_DIV_DIV_CLK_AUD_CNT, 0, 4),
	DIV(CLK_DOUT_AUD_NOC, "dout_aud_noc", "mout_aud_noc",
	    CLK_CON_DIV_DIV_CLK_AUD_NOC, 0, 4),
	DIV(CLK_DOUT_AUD_UAIF0, "dout_aud_uaif0", "mout_aud_uaif0",
	    CLK_CON_DIV_DIV_CLK_AUD_UAIF0, 0, 9),
	DIV(CLK_DOUT_AUD_UAIF1, "dout_aud_uaif1", "mout_aud_uaif1",
	    CLK_CON_DIV_DIV_CLK_AUD_UAIF1, 0, 9),
	DIV(CLK_DOUT_AUD_UAIF2, "dout_aud_uaif2", "mout_aud_uaif2",
	    CLK_CON_DIV_DIV_CLK_AUD_UAIF2, 0, 9),
	DIV(CLK_DOUT_AUD_UAIF3, "dout_aud_uaif3", "mout_aud_uaif3",
	    CLK_CON_DIV_DIV_CLK_AUD_UAIF3, 0, 9),
	DIV(CLK_DOUT_AUD_UAIF4, "dout_aud_uaif4", "mout_aud_uaif4",
	    CLK_CON_DIV_DIV_CLK_AUD_UAIF4, 0, 9),
	DIV(CLK_DOUT_AUD_UAIF5, "dout_aud_uaif5", "mout_aud_uaif5",
	    CLK_CON_DIV_DIV_CLK_AUD_UAIF5, 0, 9),
	DIV(CLK_DOUT_AUD_UAIF6, "dout_aud_uaif6", "mout_aud_uaif6",
	    CLK_CON_DIV_DIV_CLK_AUD_UAIF6, 0, 9),
	DIV(CLK_DOUT_AUD_SERIAL_LIF, "dout_aud_serial_lif", "mout_aud_serial_lif",
	    CLK_CON_DIV_DIV_CLK_AUD_SERIAL_LIF, 0, 9),
	DIV(CLK_DOUT_AUD_SERIAL_LIF_CORE, "dout_aud_serial_lif_core",
	    "mout_aud_serial_lif_core",
	    CLK_CON_DIV_DIV_CLK_AUD_SERIAL_LIF_CORE, 0, 4),
};

static const struct samsung_gate_clock aud_gate_clks[] __initconst = {
	GATE(CLK_GOUT_AUD_ABOX_BCLK_CNT, "gout_aud_abox_bclk_cnt", "dout_aud_cnt",
	     CLK_CON_GAT_CLK_BLK_AUD_UID_ABOX_IPCLKPORT_BCLK_CNT, 21,
	     CLK_SET_RATE_PARENT, 0),
	GATE(CLK_GOUT_AUD_ABOX_BCLK_UAIF0, "gout_aud_abox_bclk_uaif0", "dout_aud_uaif0",
	     CLK_CON_GAT_CLK_BLK_AUD_UID_ABOX_IPCLKPORT_BCLK_UAIF0, 21,
	     CLK_SET_RATE_PARENT, 0),
	GATE(CLK_GOUT_AUD_ABOX_BCLK_UAIF1, "gout_aud_abox_bclk_uaif1", "dout_aud_uaif1",
	     CLK_CON_GAT_CLK_BLK_AUD_UID_ABOX_IPCLKPORT_BCLK_UAIF1, 21,
	     CLK_SET_RATE_PARENT, 0),
	GATE(CLK_GOUT_AUD_ABOX_BCLK_UAIF2, "gout_aud_abox_bclk_uaif2", "dout_aud_uaif2",
	     CLK_CON_GAT_CLK_BLK_AUD_UID_ABOX_IPCLKPORT_BCLK_UAIF2, 21,
	     CLK_SET_RATE_PARENT, 0),
	GATE(CLK_GOUT_AUD_ABOX_BCLK_UAIF3, "gout_aud_abox_bclk_uaif3", "dout_aud_uaif3",
	     CLK_CON_GAT_CLK_BLK_AUD_UID_ABOX_IPCLKPORT_BCLK_UAIF3, 21,
	     CLK_SET_RATE_PARENT, 0),
	GATE(CLK_GOUT_AUD_ABOX_BCLK_UAIF4, "gout_aud_abox_bclk_uaif4", "dout_aud_uaif4",
	     CLK_CON_GAT_CLK_BLK_AUD_UID_ABOX_IPCLKPORT_BCLK_UAIF4, 21,
	     CLK_SET_RATE_PARENT, 0),
	GATE(CLK_GOUT_AUD_ABOX_BCLK_UAIF5, "gout_aud_abox_bclk_uaif5", "dout_aud_uaif5",
	     CLK_CON_GAT_CLK_BLK_AUD_UID_ABOX_IPCLKPORT_BCLK_UAIF5, 21,
	     CLK_SET_RATE_PARENT, 0),
	GATE(CLK_GOUT_AUD_ABOX_BCLK_UAIF6, "gout_aud_abox_bclk_uaif6", "dout_aud_uaif6",
	     CLK_CON_GAT_CLK_BLK_AUD_UID_ABOX_IPCLKPORT_BCLK_UAIF6, 21,
	     CLK_SET_RATE_PARENT, 0),
	GATE(CLK_GOUT_AUD_SERIAL_LIF_ACLK, "gout_aud_serial_lif_aclk", "dout_aud_noc",
	     CLK_CON_GAT_CLK_BLK_AUD_UID_SERIAL_LIF_ACLK, 21, 0, 0),
	GATE(CLK_GOUT_AUD_SERIAL_LIF_PCLK, "gout_aud_serial_lif_pclk", "dout_aud_noc",
	     CLK_CON_GAT_CLK_BLK_AUD_UID_SERIAL_LIF_PCLK, 21, 0, 0),
	GATE(CLK_GOUT_AUD_SERIAL_LIF_BCLK, "gout_aud_serial_lif_bclk", "dout_aud_serial_lif",
	     CLK_CON_GAT_CLK_BLK_AUD_UID_SERIAL_LIF_BCLK, 21,
	     CLK_SET_RATE_PARENT, 0),
	GATE(CLK_GOUT_AUD_SERIAL_LIF_CCLK, "gout_aud_serial_lif_cclk",
	     "dout_aud_serial_lif_core",
	     CLK_CON_GAT_CLK_BLK_AUD_UID_SERIAL_LIF_CCLK, 21,
	     CLK_SET_RATE_PARENT, 0),
	GATE(CLK_GOUT_AUD_DMIC_AUD0_CLK, "gout_aud_dmic_aud0_clk", "mout_aud_vts_dmic_user",
	     CLK_CON_GAT_CLK_BLK_AUD_UID_DMIC_AUD0_CLK, 21, 0, 0),
	GATE(CLK_GOUT_AUD_DMIC_AUD1_CLK, "gout_aud_dmic_aud1_clk", "mout_aud_vts_dmic_user",
	     CLK_CON_GAT_CLK_BLK_AUD_UID_DMIC_AUD1_CLK, 21, 0, 0),
	GATE(CLK_GOUT_AUD_DMIC_AUD2_CLK, "gout_aud_dmic_aud2_clk", "mout_aud_vts_dmic_user",
	     CLK_CON_GAT_CLK_BLK_AUD_UID_DMIC_AUD2_CLK, 21, 0, 0),
	GATE(CLK_GOUT_AUD_DMIC_AUD0_PCLK, "gout_aud_dmic_aud0_pclk", "dout_aud_noc",
	     CLK_CON_GAT_CLK_BLK_AUD_UID_DMIC_AUD0_PCLK, 21, 0, 0),
	GATE(CLK_GOUT_AUD_DMIC_AUD1_PCLK, "gout_aud_dmic_aud1_pclk", "dout_aud_noc",
	     CLK_CON_GAT_CLK_BLK_AUD_UID_DMIC_AUD1_PCLK, 21, 0, 0),
	GATE(CLK_GOUT_AUD_DMIC_AUD2_PCLK, "gout_aud_dmic_aud2_pclk", "dout_aud_noc",
	     CLK_CON_GAT_CLK_BLK_AUD_UID_DMIC_AUD2_PCLK, 21, 0, 0),
};

static const struct samsung_cmu_info aud_cmu_info __initconst = {
	.mux_clks		= aud_mux_clks,
	.nr_mux_clks		= ARRAY_SIZE(aud_mux_clks),
	.div_clks		= aud_div_clks,
	.nr_div_clks		= ARRAY_SIZE(aud_div_clks),
	.gate_clks		= aud_gate_clks,
	.nr_gate_clks		= ARRAY_SIZE(aud_gate_clks),
	.nr_clk_ids		= CLKS_NR_AUD,
	.clk_regs		= aud_clk_regs,
	.nr_clk_regs		= ARRAY_SIZE(aud_clk_regs),
	.clk_name		= "noc",
};

/* ---- CMU_VTS ------------------------------------------------------------ */

#define PLL_CON0_MUX_CLKCMU_VTS_DMIC_USER			0x0620
#define CLK_CON_MUX_MUX_CLK_VTS_DMIC				0x1000
#define CLK_CON_DIV_DIV_CLK_VTS_AUD_DMIC			0x1800
#define CLK_CON_DIV_DIV_CLK_VTS_DMIC_IF				0x1808
#define CLK_CON_DIV_DIV_CLK_VTS_DMIC_IF_DIV2			0x180c
#define CLK_CON_DIV_DIV_CLK_VTS_SERIAL_LIF			0x1814
#define CLK_CON_GAT_CLK_BLK_VTS_UID_DMIC_IF0_CLK		0x2008
#define CLK_CON_GAT_CLK_BLK_VTS_UID_DMIC_IF1_CLK		0x200c
#define CLK_CON_GAT_CLK_BLK_VTS_UID_DMIC_IF2_CLK		0x2010
#define CLK_CON_GAT_CLK_BLK_VTS_UID_DMIC_IF0_DIV2_CLK		0x2018
#define CLK_CON_GAT_CLK_BLK_VTS_UID_DMIC_IF1_DIV2_CLK		0x201c
#define CLK_CON_GAT_CLK_BLK_VTS_UID_DMIC_IF2_DIV2_CLK		0x2020
#define CLK_CON_GAT_CLK_BLK_VTS_UID_DMIC_IF0_PCLK		0x203c
#define CLK_CON_GAT_CLK_BLK_VTS_UID_DMIC_IF1_PCLK		0x2040
#define CLK_CON_GAT_CLK_BLK_VTS_UID_DMIC_IF2_PCLK		0x2044

static const unsigned long vts_clk_regs[] __initconst = {
	PLL_CON0_MUX_CLKCMU_VTS_DMIC_USER,
	CLK_CON_MUX_MUX_CLK_VTS_DMIC,
	CLK_CON_DIV_DIV_CLK_VTS_AUD_DMIC,
	CLK_CON_DIV_DIV_CLK_VTS_DMIC_IF,
	CLK_CON_DIV_DIV_CLK_VTS_DMIC_IF_DIV2,
	CLK_CON_DIV_DIV_CLK_VTS_SERIAL_LIF,
	CLK_CON_GAT_CLK_BLK_VTS_UID_DMIC_IF0_CLK,
	CLK_CON_GAT_CLK_BLK_VTS_UID_DMIC_IF1_CLK,
	CLK_CON_GAT_CLK_BLK_VTS_UID_DMIC_IF2_CLK,
	CLK_CON_GAT_CLK_BLK_VTS_UID_DMIC_IF0_DIV2_CLK,
	CLK_CON_GAT_CLK_BLK_VTS_UID_DMIC_IF1_DIV2_CLK,
	CLK_CON_GAT_CLK_BLK_VTS_UID_DMIC_IF2_DIV2_CLK,
	CLK_CON_GAT_CLK_BLK_VTS_UID_DMIC_IF0_PCLK,
	CLK_CON_GAT_CLK_BLK_VTS_UID_DMIC_IF1_PCLK,
	CLK_CON_GAT_CLK_BLK_VTS_UID_DMIC_IF2_PCLK,
};

PNAME(mout_vts_dmic_user_p) = { "xtcxo", "dout_cmu_vts_dmic" };
PNAME(mout_vts_dmic_p) = { "xtcxo", "mout_vts_dmic_user" };

static const struct samsung_mux_clock vts_mux_clks[] __initconst = {
	MUX(CLK_MOUT_VTS_DMIC_USER, "mout_vts_dmic_user", mout_vts_dmic_user_p,
	    PLL_CON0_MUX_CLKCMU_VTS_DMIC_USER, 4, 1),
	MUX(CLK_MOUT_VTS_DMIC, "mout_vts_dmic", mout_vts_dmic_p,
	    CLK_CON_MUX_MUX_CLK_VTS_DMIC, 0, 1),
};

static const struct samsung_div_clock vts_div_clks[] __initconst = {
	DIV(CLK_DOUT_VTS_AUD_DMIC, "dout_vts_aud_dmic", "mout_vts_dmic",
	    CLK_CON_DIV_DIV_CLK_VTS_AUD_DMIC, 0, 5),
	DIV(CLK_DOUT_VTS_DMIC_IF, "dout_vts_dmic_if", "dout_vts_aud_dmic",
	    CLK_CON_DIV_DIV_CLK_VTS_DMIC_IF, 0, 7),
	DIV(CLK_DOUT_VTS_DMIC_IF_DIV2, "dout_vts_dmic_if_div2",
	    "dout_vts_dmic_if", CLK_CON_DIV_DIV_CLK_VTS_DMIC_IF_DIV2, 0, 4),
	DIV(CLK_DOUT_VTS_SERIAL_LIF, "dout_vts_serial_lif", "mout_vts_dmic",
	    CLK_CON_DIV_DIV_CLK_VTS_SERIAL_LIF, 0, 8),
};

static const struct samsung_gate_clock vts_gate_clks[] __initconst = {
	GATE(CLK_GOUT_VTS_DMIC_IF0_CLK, "gout_vts_dmic_if0_clk",
	     "dout_vts_dmic_if", CLK_CON_GAT_CLK_BLK_VTS_UID_DMIC_IF0_CLK,
	     21, CLK_SET_RATE_PARENT, 0),
	GATE(CLK_GOUT_VTS_DMIC_IF1_CLK, "gout_vts_dmic_if1_clk",
	     "dout_vts_dmic_if", CLK_CON_GAT_CLK_BLK_VTS_UID_DMIC_IF1_CLK,
	     21, CLK_SET_RATE_PARENT, 0),
	GATE(CLK_GOUT_VTS_DMIC_IF2_CLK, "gout_vts_dmic_if2_clk",
	     "dout_vts_dmic_if", CLK_CON_GAT_CLK_BLK_VTS_UID_DMIC_IF2_CLK,
	     21, CLK_SET_RATE_PARENT, 0),
	GATE(CLK_GOUT_VTS_DMIC_IF0_DIV2_CLK, "gout_vts_dmic_if0_div2_clk",
	     "dout_vts_dmic_if_div2",
	     CLK_CON_GAT_CLK_BLK_VTS_UID_DMIC_IF0_DIV2_CLK,
	     21, CLK_SET_RATE_PARENT, 0),
	GATE(CLK_GOUT_VTS_DMIC_IF1_DIV2_CLK, "gout_vts_dmic_if1_div2_clk",
	     "dout_vts_dmic_if_div2",
	     CLK_CON_GAT_CLK_BLK_VTS_UID_DMIC_IF1_DIV2_CLK,
	     21, CLK_SET_RATE_PARENT, 0),
	GATE(CLK_GOUT_VTS_DMIC_IF2_DIV2_CLK, "gout_vts_dmic_if2_div2_clk",
	     "dout_vts_dmic_if_div2",
	     CLK_CON_GAT_CLK_BLK_VTS_UID_DMIC_IF2_DIV2_CLK,
	     21, CLK_SET_RATE_PARENT, 0),
	GATE(CLK_GOUT_VTS_DMIC_IF0_PCLK, "gout_vts_dmic_if0_pclk",
	     "mout_vts_dmic", CLK_CON_GAT_CLK_BLK_VTS_UID_DMIC_IF0_PCLK,
	     21, 0, 0),
	GATE(CLK_GOUT_VTS_DMIC_IF1_PCLK, "gout_vts_dmic_if1_pclk",
	     "mout_vts_dmic", CLK_CON_GAT_CLK_BLK_VTS_UID_DMIC_IF1_PCLK,
	     21, 0, 0),
	GATE(CLK_GOUT_VTS_DMIC_IF2_PCLK, "gout_vts_dmic_if2_pclk",
	     "mout_vts_dmic", CLK_CON_GAT_CLK_BLK_VTS_UID_DMIC_IF2_PCLK,
	     21, 0, 0),
};

static const struct samsung_cmu_info vts_cmu_info __initconst = {
	.mux_clks		= vts_mux_clks,
	.nr_mux_clks		= ARRAY_SIZE(vts_mux_clks),
	.div_clks		= vts_div_clks,
	.nr_div_clks		= ARRAY_SIZE(vts_div_clks),
	.gate_clks		= vts_gate_clks,
	.nr_gate_clks		= ARRAY_SIZE(vts_gate_clks),
	.nr_clk_ids		= CLKS_NR_VTS,
	.clk_regs		= vts_clk_regs,
	.nr_clk_regs		= ARRAY_SIZE(vts_clk_regs),
};

static int __init exynos2400_cmu_probe(struct platform_device *pdev)
{
	const struct samsung_cmu_info *info;
	struct device *dev = &pdev->dev;

	info = of_device_get_match_data(dev);
	exynos_arm64_register_cmu(dev, dev->of_node, info);

	return 0;
}

static const struct of_device_id exynos2400_cmu_of_match[] = {
	{
		.compatible = "samsung,exynos2400-cmu-peric0",
		.data = &peric0_cmu_info,
	}, {
		.compatible = "samsung,exynos2400-cmu-peric1",
		.data = &peric1_cmu_info,
	}, {
		.compatible = "samsung,exynos2400-cmu-aud",
		.data = &aud_cmu_info,
	}, {
		.compatible = "samsung,exynos2400-cmu-vts",
		.data = &vts_cmu_info,
	}, {
		.compatible = "samsung,exynos2400-cmu-g3dcore",
		.data = &g3dcore_cmu_info,
	}, {
		.compatible = "samsung,exynos2400-cmu-g3d",
		.data = &g3d_cmu_info,
	}, {
		.compatible = "samsung,exynos2400-cmu-hsi1",
		.data = &hsi1_cmu_info,
	}, { }
};

static struct platform_driver exynos2400_cmu_driver __refdata = {
	.driver = {
		.name = "exynos2400-cmu",
		.of_match_table = exynos2400_cmu_of_match,
		.suppress_bind_attrs = true,
	},
	.probe = exynos2400_cmu_probe,
};

static int __init exynos2400_cmu_init(void)
{
	return platform_driver_register(&exynos2400_cmu_driver);
}
core_initcall(exynos2400_cmu_init);

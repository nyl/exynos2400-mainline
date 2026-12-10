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

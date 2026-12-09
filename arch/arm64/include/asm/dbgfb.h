/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Kernel log on the Exynos2400 (Galaxy S24) bootloader framebuffer, see
 * arch/arm64/kernel/dbgfb.c.
 */
#ifndef __ASM_DBGFB_H
#define __ASM_DBGFB_H

#define DBGFB_PHYS		0xfa200000
#define DBGFB_WIDTH		1080
#define DBGFB_HEIGHT		2340
#define DBGFB_STRIDE		(DBGFB_WIDTH * 4)
#define DBGFB_TEXT_LINES	(DBGFB_HEIGHT / 16)

#define DBGFB_WHITE		0x00ffffff

/* Generic timer frequency of the Exynos2400 (CNTFRQ_EL0 is not programmed). */
#define DBGFB_CNT_HZ		25600000

/*
 * DECON0 (command-mode panel): a frame is only sent to the panel when software
 * enables one, requests a shadow update and unmasks the HW trigger.
 */
#define DBGFB_DECON_PHYS		0x19100000
#define DBGFB_DECON_GLOBAL_CON		0x20
#define DBGFB_DECON_TRIG_CON		0x30
#define DBGFB_DECON_SHD_REG_UP_REQ	0x50

#include <linux/init.h>

#ifdef CONFIG_ARM64_DEBUG_BOOT_FB
void __init dbgfb_init(void);
#else
static inline void dbgfb_init(void) { }
#endif

#endif /* __ASM_DBGFB_H */

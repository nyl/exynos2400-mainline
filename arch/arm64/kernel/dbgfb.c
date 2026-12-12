// SPDX-License-Identifier: GPL-2.0-only
/*
 * Exynos2400 bring-up aid: kernel log on the bootloader framebuffer.
 *
 * The panel is a command-mode panel, so writing to the framebuffer changes
 * nothing on screen until DECON is told to send a frame. This provides a
 * minimal text boot console that does that after every write, and a thread
 * that keeps frames flowing (and the watchdogs fed) once fbcon has taken over.
 *
 * The boot console goes through the single FIX_EARLYCON_MEM_BASE fixmap slot,
 * so it needs no allocations and also works in panic. The text area is a ring:
 * when the last line is full the output wraps to the first one; the line being
 * written is always cleared first.
 */
#include <linux/console.h>
#include <linux/font.h>
#include <linux/init.h>
#include <linux/io.h>
#include <linux/kthread.h>
#include <linux/moduleparam.h>
#include <linux/notifier.h>
#include <linux/panic_notifier.h>
#include <linux/sched.h>
#include <linux/string.h>

#include <asm/dbgfb.h>
#include <asm/fixmap.h>
#include <asm/processor.h>
#include <asm/sysreg.h>

#define FONT_W		8
#define FONT_H		16
#define TEXT_COLS	(DBGFB_WIDTH / FONT_W)

static phys_addr_t mapped_page = ~0ULL;
static unsigned int cur_col, cur_line;

static void __iomem *dbgfb_map(phys_addr_t pa)
{
	phys_addr_t page = pa & PAGE_MASK;

	if (page != mapped_page) {
		set_fixmap_io(FIX_EARLYCON_MEM_BASE, page);
		mapped_page = page;
	}
	return (void __iomem *)__fix_to_virt(FIX_EARLYCON_MEM_BASE) + (pa - page);
}

static void dbgfb_unmap(void)
{
	clear_fixmap(FIX_EARLYCON_MEM_BASE);
	mapped_page = ~0ULL;
}

static void dbgfb_wait_ms(unsigned int ms)
{
	u64 end = read_sysreg(cntpct_el0) + (u64)ms * (DBGFB_CNT_HZ / 1000);

	while (read_sysreg(cntpct_el0) < end)
		cpu_relax();
}

static void dbgfb_decon_kick(void __iomem *p)
{
	u32 v;

	v = __raw_readl(p + DBGFB_DECON_GLOBAL_CON);
	__raw_writel(v | BIT(0), p + DBGFB_DECON_GLOBAL_CON);
	v = __raw_readl(p + DBGFB_DECON_SHD_REG_UP_REQ);
	__raw_writel(v | BIT(31), p + DBGFB_DECON_SHD_REG_UP_REQ);
	v = __raw_readl(p + DBGFB_DECON_TRIG_CON);
	__raw_writel((v | BIT(0)) & ~BIT(4), p + DBGFB_DECON_TRIG_CON);
	dsb(sy);
}

/* Ask DECON to send the framebuffer to the panel. */
static void dbgfb_flush(void)
{
	dbgfb_decon_kick(dbgfb_map(DBGFB_DECON_PHYS));
	/* about one frame, so the next flush does not hit one in flight */
	dbgfb_wait_ms(20);
}

/*
 * A glyph row is 8 pixels = 32 bytes and both the framebuffer base and the
 * stride are multiples of 32, so a row never straddles a page.
 */
static void dbgfb_glyph_row(unsigned int x, unsigned int y, u8 bits)
{
	void __iomem *p = dbgfb_map(DBGFB_PHYS + (phys_addr_t)y * DBGFB_STRIDE + x * 4);
	unsigned int i;

	for (i = 0; i < FONT_W; i++)
		__raw_writel((bits & (0x80 >> i)) ? DBGFB_WHITE : 0, p + i * 4);
}

static void dbgfb_clear_line(unsigned int line)
{
	unsigned int y0 = line * FONT_H;
	unsigned int col, row;

	for (row = 0; row < FONT_H; row++)
		for (col = 0; col < TEXT_COLS; col++)
			dbgfb_glyph_row(col * FONT_W, y0 + row, 0);
}

static void dbgfb_newline(void)
{
	cur_col = 0;
	if (++cur_line >= DBGFB_TEXT_LINES)
		cur_line = 0;
	dbgfb_clear_line(cur_line);
}

static void dbgfb_putc(char c)
{
	const unsigned char *glyph;
	unsigned int row;

	if (c == '\n') {
		dbgfb_newline();
		return;
	}
	if (c == '\r')
		return;
	if (cur_col >= TEXT_COLS)
		dbgfb_newline();

	glyph = font_vga_8x16.data + (unsigned char)c * FONT_H;
	for (row = 0; row < FONT_H; row++)
		dbgfb_glyph_row(cur_col * FONT_W, cur_line * FONT_H + row, glyph[row]);
	cur_col++;
}

static void dbgfb_console_write(struct console *con, const char *s, unsigned int n)
{
	while (n--)
		dbgfb_putc(*s++);
	dbgfb_flush();
	dbgfb_unmap();
}

static struct console dbgfb_console = {
	.name	= "dbgfb",
	.write	= dbgfb_console_write,
	.flags	= CON_PRINTBUFFER | CON_BOOT,
	.index	= -1,
};

/* Make sure the last lines reach the panel before the machine stops. */
static int dbgfb_panic_event(struct notifier_block *nb, unsigned long ev,
			     void *data)
{
	unsigned int i;

	for (i = 0; i < 5; i++)
		dbgfb_flush();
	dbgfb_unmap();
	return NOTIFY_DONE;
}

static struct notifier_block dbgfb_panic_nb = {
	.notifier_call	= dbgfb_panic_event,
	.priority	= INT_MAX,
};

void __init dbgfb_init(void)
{
	unsigned int line;

	for (line = 0; line < DBGFB_TEXT_LINES; line++)
		dbgfb_clear_line(line);
	dbgfb_unmap();
	register_console(&dbgfb_console);
	atomic_notifier_chain_register(&panic_notifier_list, &dbgfb_panic_nb);
}

/*
 * Once simplefb/fbcon own the framebuffer there is no one left to tell DECON
 * to send frames, so keep doing that. The same thread reloads the two cluster
 * watchdogs that sboot leaves running (they reset the phone after ~60 s).
 * Busy-waits on the counter so it does not depend on the tick.
 */
#define WDT_CL0_PHYS	0x10040000
#define WDT_CL1_PHYS	0x10050000
#define WTCON		0x00
#define WTDAT		0x04
#define WTCNT		0x08
#define WTCON_ENABLE	BIT(5)

static bool wdt_reload = true;
module_param(wdt_reload, bool, 0444);

static void dbgfb_wdt_reload(void __iomem *wdt)
{
	if (readl(wdt + WTCON) & WTCON_ENABLE)
		writel(readl(wdt + WTDAT), wdt + WTCNT);
}

static int dbgfb_kick_thread(void *unused)
{
	unsigned int iter = 0;
	void __iomem *wdt0 = ioremap(WDT_CL0_PHYS, 0x100);
	void __iomem *wdt1 = ioremap(WDT_CL1_PHYS, 0x100);
	void __iomem *decon = ioremap(DBGFB_DECON_PHYS, 0x100);
	u64 next;

	if (!decon)
		return -ENOMEM;

	while (!kthread_should_stop()) {
		dbgfb_decon_kick(decon);

		if (wdt_reload && wdt0 && wdt1 && !(++iter % 16)) {
			dbgfb_wdt_reload(wdt0);
			dbgfb_wdt_reload(wdt1);
		}

		next = read_sysreg(cntpct_el0) + 30 * (DBGFB_CNT_HZ / 1000);
		while (read_sysreg(cntpct_el0) < next)
			cond_resched();
	}
	return 0;
}

static int __init dbgfb_kick_init(void)
{
	struct task_struct *t = kthread_run(dbgfb_kick_thread, NULL, "dbgfb-kick");

	return PTR_ERR_OR_ZERO(t);
}
core_initcall(dbgfb_kick_init);

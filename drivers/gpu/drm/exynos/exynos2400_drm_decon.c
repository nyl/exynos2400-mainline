// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026 Nitescu Ion Laurentiu <me@nyl.ro>
 *
 * Exynos2400 DECON DRM CRTC driver.
 */

#include <linux/component.h>
#include <linux/delay.h>
#include <linux/hrtimer.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/mod_devicetable.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>

#include <drm/drm_fourcc.h>
#include <drm/drm_framebuffer.h>
#include <drm/drm_vblank.h>

#include "exynos_drm_crtc.h"
#include "exynos_drm_drv.h"
#include "exynos_drm_fb.h"
#include "exynos_drm_plane.h"

#define DECON_VERSION			0x0000
#define DECON_GLOBAL_CON		0x0020
#define DECON_TRIG_CON			0x0030
#define DECON_SHD_REG_UP_REQ		0x0050
#define DECON_INT_EN			0x0060
#define DECON_INT_PEND			0x0064
#define DECON_OUTIF_SEL			0x0200
#define DECON_SIZE			0x0220

#define DPP_DMA_ENABLE			0x0000
#define DPP_DMA_SRC_WIDTH		0x0010
#define DPP_DMA_BASE_ADDR_0		0x0040
#define DPP_DMA_BASE_ADDR_0_H		0x0044
#define DPP_DMA_SHD_UPDATE		0x0100

#define GLOBAL_CON_DECON_EN		BIT(0)
#define GLOBAL_CON_PSR_EN		BIT(8)
#define TRIG_CON_SW_TRIG		BIT(0)
#define TRIG_CON_HW_TRIG_EN		BIT(4)
#define SHD_REG_UP_REQ_GLOBAL		BIT(31)
#define DECON_INT_FRAME_DONE		BIT(0)

struct exynos2400_decon {
	struct device *dev;
	struct drm_device *drm_dev;
	struct exynos_drm_crtc *crtc;
	struct exynos_drm_plane planes[1];
	void __iomem *regs;
	void __iomem *dma_regs;
	int irq;
	struct hrtimer vblank_timer;
	spinlock_t lock;
};

static const u32 decon_formats[] = {
	DRM_FORMAT_XRGB8888,
	DRM_FORMAT_ARGB8888,
};

static const struct exynos_drm_plane_config decon_plane_cfg = {
	.zpos = 0,
	.type = DRM_PLANE_TYPE_PRIMARY,
	.pixel_formats = decon_formats,
	.num_pixel_formats = ARRAY_SIZE(decon_formats),
};

static void exynos2400_decon_atomic_enable(struct exynos_drm_crtc *crtc)
{
	struct exynos2400_decon *ctx = crtc->ctx;
	u32 val;

	pm_runtime_get_sync(ctx->dev);

	val = readl(ctx->regs + DECON_GLOBAL_CON);
	writel(val | GLOBAL_CON_DECON_EN | GLOBAL_CON_PSR_EN,
	       ctx->regs + DECON_GLOBAL_CON);
}

static void exynos2400_decon_atomic_disable(struct exynos_drm_crtc *crtc)
{
	struct exynos2400_decon *ctx = crtc->ctx;
	u32 val;

	val = readl(ctx->regs + DECON_GLOBAL_CON);
	writel(val & ~GLOBAL_CON_DECON_EN, ctx->regs + DECON_GLOBAL_CON);

	pm_runtime_put_sync(ctx->dev);
}

static enum hrtimer_restart exynos2400_decon_vblank_timer(struct hrtimer *timer)
{
	struct exynos2400_decon *ctx = container_of(timer, struct exynos2400_decon,
						    vblank_timer);

	if (ctx->drm_dev && drm_dev_has_vblank(ctx->drm_dev) && ctx->crtc)
		drm_crtc_handle_vblank(&ctx->crtc->base);

	hrtimer_forward_now(timer, ns_to_ktime(16666667));
	return HRTIMER_RESTART;
}

static int exynos2400_decon_enable_vblank(struct exynos_drm_crtc *crtc)
{
	struct exynos2400_decon *ctx = crtc->ctx;
	u32 val;

	val = readl(ctx->regs + DECON_INT_EN);
	writel(val | DECON_INT_FRAME_DONE, ctx->regs + DECON_INT_EN);

	hrtimer_start(&ctx->vblank_timer, ns_to_ktime(16666667),
		      HRTIMER_MODE_REL);

	return 0;
}

static void exynos2400_decon_disable_vblank(struct exynos_drm_crtc *crtc)
{
	struct exynos2400_decon *ctx = crtc->ctx;
	u32 val;

	hrtimer_try_to_cancel(&ctx->vblank_timer);

	val = readl(ctx->regs + DECON_INT_EN);
	writel(val & ~DECON_INT_FRAME_DONE, ctx->regs + DECON_INT_EN);
}

static void exynos2400_decon_update_plane(struct exynos_drm_crtc *crtc,
					  struct exynos_drm_plane *plane)
{
	struct exynos2400_decon *ctx = crtc->ctx;
	struct drm_plane_state *state = plane->base.state;
	dma_addr_t dma_addr;

	if (!ctx->dma_regs || !state || !state->fb)
		return;

	dma_addr = exynos_drm_fb_dma_addr(state->fb, 0);
	u32 stride_px = state->fb->pitches[0] / state->fb->format->cpp[0];

	writel(stride_px, ctx->dma_regs + DPP_DMA_SRC_WIDTH);
	writel(lower_32_bits(dma_addr), ctx->dma_regs + DPP_DMA_BASE_ADDR_0);
	writel(upper_32_bits(dma_addr), ctx->dma_regs + DPP_DMA_BASE_ADDR_0_H);
	writel(readl(ctx->dma_regs + DPP_DMA_SHD_UPDATE) | BIT(0),
	       ctx->dma_regs + DPP_DMA_SHD_UPDATE);

	writel(stride_px, ctx->dma_regs + 0x1000 + DPP_DMA_SRC_WIDTH);
	writel(lower_32_bits(dma_addr),
	       ctx->dma_regs + 0x1000 + DPP_DMA_BASE_ADDR_0);
	writel(upper_32_bits(dma_addr),
	       ctx->dma_regs + 0x1000 + DPP_DMA_BASE_ADDR_0_H);
	writel(readl(ctx->dma_regs + 0x1000 + DPP_DMA_SHD_UPDATE) | BIT(0),
	       ctx->dma_regs + 0x1000 + DPP_DMA_SHD_UPDATE);
}

static void exynos2400_decon_atomic_flush(struct exynos_drm_crtc *crtc)
{
	struct exynos2400_decon *ctx = crtc->ctx;
	unsigned long flags;
	u32 val;

	spin_lock_irqsave(&ctx->lock, flags);

	writel(0xffffffff, ctx->regs + DECON_SHD_REG_UP_REQ);

	val = readl(ctx->regs + DECON_TRIG_CON);
	writel((val | TRIG_CON_SW_TRIG) & ~TRIG_CON_HW_TRIG_EN,
	       ctx->regs + DECON_TRIG_CON);

	spin_unlock_irqrestore(&ctx->lock, flags);

	exynos_crtc_handle_event(crtc);
}

static const struct exynos_drm_crtc_ops exynos2400_decon_crtc_ops = {
	.atomic_enable = exynos2400_decon_atomic_enable,
	.atomic_disable = exynos2400_decon_atomic_disable,
	.enable_vblank = exynos2400_decon_enable_vblank,
	.disable_vblank = exynos2400_decon_disable_vblank,
	.update_plane = exynos2400_decon_update_plane,
	.atomic_flush = exynos2400_decon_atomic_flush,
};

static irqreturn_t exynos2400_decon_irq_handler(int irq, void *dev_id)
{
	struct exynos2400_decon *ctx = dev_id;
	u32 val;

	val = readl(ctx->regs + DECON_INT_PEND);
	if (val)
		writel(val, ctx->regs + DECON_INT_PEND);

	if ((val & DECON_INT_FRAME_DONE) && ctx->drm_dev &&
	    drm_dev_has_vblank(ctx->drm_dev) && ctx->crtc)
		drm_crtc_handle_vblank(&ctx->crtc->base);

	return IRQ_HANDLED;
}

static int exynos2400_decon_bind(struct device *dev, struct device *master,
				 void *data)
{
	struct exynos2400_decon *ctx = dev_get_drvdata(dev);
	struct drm_device *drm_dev = data;
	int ret;

	ctx->drm_dev = drm_dev;

	ret = exynos_plane_init(drm_dev, &ctx->planes[0], 0, &decon_plane_cfg);
	if (ret)
		return ret;

	ctx->crtc = exynos_drm_crtc_create(drm_dev, &ctx->planes[0].base,
					   EXYNOS_DISPLAY_TYPE_LCD,
					   &exynos2400_decon_crtc_ops, ctx);
	if (IS_ERR(ctx->crtc))
		return PTR_ERR(ctx->crtc);

	return 0;
}

static void exynos2400_decon_unbind(struct device *dev, struct device *master,
				    void *data)
{
	struct exynos2400_decon *ctx = dev_get_drvdata(dev);

	exynos2400_decon_atomic_disable(ctx->crtc);
}

static const struct component_ops exynos2400_decon_component_ops = {
	.bind = exynos2400_decon_bind,
	.unbind = exynos2400_decon_unbind,
};

static int exynos2400_decon_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct exynos2400_decon *ctx;

	ctx = devm_kzalloc(dev, sizeof(*ctx), GFP_KERNEL);
	if (!ctx)
		return -ENOMEM;

	ctx->dev = dev;
	spin_lock_init(&ctx->lock);
	hrtimer_setup(&ctx->vblank_timer, exynos2400_decon_vblank_timer,
		      CLOCK_MONOTONIC, HRTIMER_MODE_REL);

	ctx->regs = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(ctx->regs))
		return PTR_ERR(ctx->regs);

	ctx->dma_regs = devm_platform_ioremap_resource_byname(pdev, "dma");
	if (IS_ERR(ctx->dma_regs))
		ctx->dma_regs = NULL;

	writel(0, ctx->regs + DECON_INT_EN);
	writel(0xffffffff, ctx->regs + DECON_INT_PEND);

	ctx->irq = platform_get_irq_byname_optional(pdev, "frame_done");
	if (ctx->irq > 0) {
		int ret = devm_request_irq(dev, ctx->irq,
					   exynos2400_decon_irq_handler,
					   0, "exynos2400-decon", ctx);
		if (ret)
			return ret;
	}

	platform_set_drvdata(pdev, ctx);
	pm_runtime_enable(dev);

	return component_add(dev, &exynos2400_decon_component_ops);
}

static void exynos2400_decon_remove(struct platform_device *pdev)
{
	struct exynos2400_decon *ctx = platform_get_drvdata(pdev);

	hrtimer_cancel(&ctx->vblank_timer);
	pm_runtime_disable(&pdev->dev);
	component_del(&pdev->dev, &exynos2400_decon_component_ops);
}

static const struct of_device_id exynos2400_decon_driver_dt_match[] = {
	{ .compatible = "samsung,exynos2400-decon" },
	{ }
};
MODULE_DEVICE_TABLE(of, exynos2400_decon_driver_dt_match);

struct platform_driver exynos2400_decon_driver = {
	.probe = exynos2400_decon_probe,
	.remove = exynos2400_decon_remove,
	.driver = {
		.name = "exynos2400-decon",
		.of_match_table = exynos2400_decon_driver_dt_match,
	},
};

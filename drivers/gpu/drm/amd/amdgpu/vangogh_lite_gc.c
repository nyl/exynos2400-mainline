// SPDX-License-Identifier: MIT
/*
 * Copyright (C) 2020 - 2021 Advanced Micro Devices, Inc.  All rights reserved.
 */

#include "soc15_common.h"

#include "gc/gc_10_4_0_offset.h"
#include "gc/gc_10_4_0_sh_mask.h"
#include "amdgpu.h"
#include "vangogh_lite_reg.h"

void vangogh_lite_gc_update_median_grain_clock_gating(struct amdgpu_device *adev,
						      bool enable)
{
	uint32_t data, def;

	if (!(adev->cg_flags & (AMD_CG_SUPPORT_GFX_MGCG | AMD_CG_SUPPORT_GFX_MGLS)))
		return;

	/* It is disabled by HW by default */
	if (enable && (adev->cg_flags & AMD_CG_SUPPORT_GFX_MGCG)) {
		def = data = RREG32_SOC15(GC, 0, mmRLC_CGTT_MGCG_OVERRIDE);
		data &= ~(RLC_CGTT_MGCG_OVERRIDE__GRBM_CGTT_SCLK_OVERRIDE_MASK |
			  RLC_CGTT_MGCG_OVERRIDE__GFXIP_MGCG_OVERRIDE_MASK |
			  RLC_CGTT_MGCG_OVERRIDE__RLC_CGTT_SCLK_OVERRIDE_MASK |
			  RLC_CGTT_MGCG_OVERRIDE__ENABLE_CGTS_LEGACY_MASK);

		/* FGCG */
		data &= ~(RLC_CGTT_MGCG_OVERRIDE__GFXIP_FGCG_OVERRIDE_MASK |
			  RLC_CGTT_MGCG_OVERRIDE__GFXIP_REP_FGCG_OVERRIDE_MASK);

		if (def != data)
			WREG32_SOC15(GC, 0, mmRLC_CGTT_MGCG_OVERRIDE, data);
	} else {
		def = data = RREG32_SOC15(GC, 0, mmRLC_CGTT_MGCG_OVERRIDE);
		data |= (RLC_CGTT_MGCG_OVERRIDE__RLC_CGTT_SCLK_OVERRIDE_MASK |
			 RLC_CGTT_MGCG_OVERRIDE__GRBM_CGTT_SCLK_OVERRIDE_MASK |
			 RLC_CGTT_MGCG_OVERRIDE__GFXIP_MGCG_OVERRIDE_MASK |
			 RLC_CGTT_MGCG_OVERRIDE__ENABLE_CGTS_LEGACY_MASK |
			 RLC_CGTT_MGCG_OVERRIDE__GFXIP_FGCG_OVERRIDE_MASK |
			 RLC_CGTT_MGCG_OVERRIDE__GFXIP_REP_FGCG_OVERRIDE_MASK);
		if (def != data)
			WREG32_SOC15(GC, 0, mmRLC_CGTT_MGCG_OVERRIDE, data);
	}
}

void vangogh_lite_gc_clock_gating_workaround(struct amdgpu_device *adev)
{
	uint32_t data, def;

	/*
	 * Override clock gating for tcp_mem so read return data is not dropped
	 * while tcp_ofifo is waiting for it.
	 */
	if (adev->cg_flags &
	    (AMD_CG_SUPPORT_GFX_CGCG | AMD_CG_SUPPORT_GFX_MGCG |
	     AMD_CG_SUPPORT_GFX_3D_CGCG)) {
		def = data = RREG32_SOC15(GC, 0, mmCGTT_TCPI_CLK_CTRL_0);
		data |= CGTT_TCPI_CLK_CTRL_0__SOFT_OVERRIDE_17_MASK;
		if (def != data)
			WREG32_SOC15(GC, 0, mmCGTT_TCPI_CLK_CTRL_0, data);
	}
}

void vangogh_lite_gc_perfcounter_cg_workaround(struct amdgpu_device *adev,
					       bool enable)
{
	uint32_t data, def;

	if (adev->cg_flags & AMD_CG_SUPPORT_GFX_MGCG) {
		def = data = RREG32_SOC15(GC, 0, mmCGTT_GL1C_4CYCLE_CLK_CTRL);
		if (enable)
			data |= CGTT_GL1C_4CYCLE_CLK_CTRL__SOFT_OVERRIDE8_MASK;
		else
			data &= ~CGTT_GL1C_4CYCLE_CLK_CTRL__SOFT_OVERRIDE8_MASK;
		if (def != data)
			WREG32_SOC15(GC, 0, mmCGTT_GL1C_4CYCLE_CLK_CTRL, data);
	}
}

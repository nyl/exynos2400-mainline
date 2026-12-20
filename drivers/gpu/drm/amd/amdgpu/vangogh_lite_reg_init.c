// SPDX-License-Identifier: MIT
/*
 * Copyright (C) 2019-2021 Advanced Micro Devices, Inc.
 */

#include <linux/arm-smccc.h>
#include <linux/delay.h>

#include "amdgpu.h"
#include "nv.h"
#include "soc15_common.h"
#include "soc15_hw_ip.h"
#include "vangogh_lite_ip_offset.h"
#include "gc/gc_10_4_0_offset.h"
#include "gc/gc_10_4_0_sh_mask.h"
#include "vangogh_lite_reg.h"

#define EXYNOS_SMC_CMD_REG		0x82000501
#define EXYNOS_SMC_REG_ID_SFR_W(addr)	((addr) | 0x2)

int vangogh_lite_reg_base_init(struct amdgpu_device *adev)
{
	u32 i;

	for (i = 0; i < MAX_INSTANCE; ++i) {
		adev->reg_offset[GC_HWIP][i] = (u32 *)(&GC_BASE.instance[i]);
		adev->reg_offset[NBIO_HWIP][i] =
				(u32 *)(&NBIO_BASE.instance[i]);
	}

	return 0;
}

void vangogh_lite_gpu_hard_reset(struct amdgpu_device *adev)
{
	struct arm_smccc_res res;
	u32 addr = (u32)adev->rmmio_base + RSMU_HARD_RESETB_GC_OFFSET;

	arm_smccc_smc(EXYNOS_SMC_CMD_REG, EXYNOS_SMC_REG_ID_SFR_W(addr),
		      0x0, 0, 0, 0, 0, 0, &res);
	if (res.a0)
		dev_err(adev->dev, "SMC write 0 to 0x%x failed: %ld\n",
			addr, res.a0);

	udelay(SMC_SAFE_WAIT_US);

	arm_smccc_smc(EXYNOS_SMC_CMD_REG, EXYNOS_SMC_REG_ID_SFR_W(addr),
		      0x1, 0, 0, 0, 0, 0, &res);
	if (res.a0)
		dev_err(adev->dev, "SMC write 1 to 0x%x failed: %ld\n",
			addr, res.a0);
}

void vangogh_lite_gpu_soft_reset(struct amdgpu_device *adev)
{
	WREG32_SOC15(GC, 0, mmRLC_RLCS_GRBM_SOFT_RESET, 0x1);
}

void vangogh_lite_gpu_quiesce(struct amdgpu_device *adev)
{
	unsigned long timeout;
	bool quiescent;
	u32 val, i;

	val = readl(adev->rmmio + GL2ACEM_RST_OFFSET);
	val |= (0x1 << GL2ACEM_RST__SRT_ST__SHIFT);
	writel(val, adev->rmmio + GL2ACEM_RST_OFFSET);

	timeout = jiffies + usecs_to_jiffies(QUIESCE_TIMEOUT_WAIT_US);
	do {
		quiescent = true;
		for (i = 0; i < 4; i++) {
			WREG32_SOC15(GC, 0, mmGRBM_GFX_INDEX, i);
			val = readl(adev->rmmio + GL2ACEM_RST_OFFSET);
			quiescent &= val & GL2ACEM_RST__SRT_CP_MASK;
			udelay(SMC_SAFE_WAIT_US);

			if (!time_before(jiffies, timeout)) {
				dev_err(adev->dev, "failed to quiesce GPU\n");
				return;
			}
		}
	} while (!quiescent);
}

/* SPDX-License-Identifier: MIT */
/*
 * Copyright (C) 2020 Advanced Micro Devices, Inc.  All rights reserved.
 */

#ifndef __AMDGPU_VANGOGH_REG_H__
#define __AMDGPU_VANGOGH_REG_H__

#define BG3D_PWRCTL_CTL1_OFFSET			0x0
#define BG3D_PWRCTL_CTL2_OFFSET			0x4
#define BG3D_PWRCTL_STATUS_OFFSET		0x8
#define BG3D_PWRCTL_LOCK_OFFSET			0xc

#define BG3D_PWRCTL_CTL2_GPUPWRREQ		0x12

#define BG3D_PWRCTL_STATUS_LOCK_VALUE__SHIFT	0x18
#define BG3D_PWRCTL_STATUS_GPU_READY_MASK	0x80000000L
#define BG3D_PWRCTL_STATUS_GPUPWRREQ_VALUE_MASK	0x40000000L
#define BG3D_PWRCTL_STATUS_LOCK_VALUE_MASK	0x3F000000L
#define BG3D_PWRCTL_STATUS_GPUPWRACK_MASK	0x00000002L

#define BG3D_PWRCTL_LOCK_GPU_READY_MASK		0x80000000L
#define BG3D_PWRCTL_LOCK_GPU_RESET_MASK		0x00000001L

#define RSMU_HARD_RESETB_GC_OFFSET		0x40008
#define SMC_SAFE_WAIT_US			1000
#define QUIESCE_TIMEOUT_WAIT_US			50000

/* GL2ACEM_RST offset on Exynos 2400 (M2 EVT1+) */
#define GL2ACEM_RST_OFFSET			0x33A00

int vangogh_lite_reg_base_init(struct amdgpu_device *adev);
void vangogh_lite_gpu_hard_reset(struct amdgpu_device *adev);
void vangogh_lite_gpu_soft_reset(struct amdgpu_device *adev);
void vangogh_lite_gpu_quiesce(struct amdgpu_device *adev);
void vangogh_lite_gc_update_median_grain_clock_gating(struct amdgpu_device *adev,
						      bool enable);
void vangogh_lite_gc_clock_gating_workaround(struct amdgpu_device *adev);
void vangogh_lite_gc_perfcounter_cg_workaround(struct amdgpu_device *adev,
					       bool enable);

#endif

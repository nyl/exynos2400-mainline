// SPDX-License-Identifier: MIT
#include "amdgpu.h"
#include "amdgpu_mode.h"

int amdgpu_fbdev_init(struct amdgpu_device *adev)
{
	return 0;
}

void amdgpu_fbdev_fini(struct amdgpu_device *adev)
{
}

void amdgpu_fbdev_set_suspend(struct amdgpu_device *adev, int state)
{
}

int amdgpu_fbdev_total_size(struct amdgpu_device *adev)
{
	return 0;
}

bool amdgpu_fbdev_robj_is_fb(struct amdgpu_device *adev, struct amdgpu_bo *robj)
{
	return false;
}

int amdgpu_align_pitch(struct amdgpu_device *adev, int width, int bpp, bool tiled)
{
	int aligned = width;
	int pitch_mask = 0;

	switch (bpp / 8) {
	case 1:
		pitch_mask = 255;
		break;
	case 2:
		pitch_mask = 127;
		break;
	case 3:
	case 4:
		pitch_mask = 63;
		break;
	}

	aligned += pitch_mask;
	aligned &= ~pitch_mask;
	return aligned * ((bpp + 7) / 8);
}

/* SPDX-License-Identifier: MIT */
#ifndef __SGPU_DRM_H__
#define __SGPU_DRM_H__

#include <drm/amdgpu_drm.h>

#ifndef AMDGPU_GEM_CREATE_SHADOW
#define AMDGPU_GEM_CREATE_SHADOW	(1 << 4)
#endif

#ifndef AMDGPU_IDS_FLAGS_NON_IOCOHERENT
#define AMDGPU_IDS_FLAGS_NON_IOCOHERENT	(1 << 4)
#endif

#define SGPU_INFO_GPU_PAGE_FAULTS	0x21
#define SGPU_INFO_GPU_PAGE_FAULTS_MAX	16
#define SGPU_INFO_BPMD_TO_FD		0x22
#define SGPU_INFO_BPMD			0x23
#define SGPU_INFO_BPMD_FLAG_DUMP	1

#ifndef DRM_UNLOCKED
#define DRM_UNLOCKED			0
#endif

#ifndef AMDGPU_CHUNK_ID_TIME
#define AMDGPU_CHUNK_ID_TIME		0x0b
#endif
#ifndef AMDGPU_CHUNK_ID_MEMTRACK_HTILE_WA
#define AMDGPU_CHUNK_ID_MEMTRACK_HTILE_WA 0x0c
#endif

#ifndef AMDGPU_FAMILY_MGFX
#define AMDGPU_FAMILY_MGFX		147
#endif

#ifndef AMDGPU_IB_FLAG_PERF_COUNTER
#define AMDGPU_IB_FLAG_PERF_COUNTER	(1 << 4)
#endif
#ifndef AMDGPU_IB_FLAG_SQ_THREAD_TRACE
#define AMDGPU_IB_FLAG_SQ_THREAD_TRACE	(1 << 5)
#endif

#ifndef AMDGPU_CTX_FLAGS_SECURE
#define AMDGPU_CTX_FLAGS_SECURE		(1 << 0)
#endif
#ifndef AMDGPU_CTX_FLAGS_IFH
#define AMDGPU_CTX_FLAGS_IFH		(1 << 1)
#endif

#ifndef AMDGPU_GEM_METADATA_OP_GET_BO_FLAGS
#define AMDGPU_GEM_METADATA_OP_GET_BO_FLAGS 3
#endif

#ifndef AMDGPU_GEM_OP_CACHESYNC
#define AMDGPU_GEM_OP_CACHESYNC		2
#endif

#define SGPU_GEM_CACHESYNC_TYPE_PARTIAL		(1 << 0)
#define SGPU_GEM_CACHESYNC_MODE_FOR_CPU		(1 << 1)
#define SGPU_GEM_CACHESYNC_TYPE_GPU_WRITE	(1 << 2)
#define SGPU_GEM_CACHESYNC_TYPE_GPU_READ	(1 << 3)

struct drm_amdgpu_cs_chunk_time {
	__u64 start;
	__u64 end;
	__u64 total;
};

struct drm_amdgpu_cs_chunk_memtrack_htile_wa {
	__u64 mem_size;
};

struct drm_sgpu_cache_sync {
	__u32 op_flags;
	__u32 pad;
	__u64 offset;
	__u64 length;
};

struct drm_sgpu_query_gpu_page_faults {
	__u32 num_faults;
	__u32 pad;
	__u64 fault_addr[SGPU_INFO_GPU_PAGE_FAULTS_MAX];
};

#define DRM_SGPU_GEM_CREATE		0x20
#define DRM_SGPU_INSTANCE_DATA		0x21
#define DRM_AMDGPU_WGP_GATING		0x22
#define DRM_SGPU_MEM_PROFILE_ADD	0x23

#define AMDGPU_WGP_GATING_WGP_CLOCK_ON	1
#define AMDGPU_WGP_GATING_WGP_AON	2
#define AMDGPU_WGP_GATING_WGP_STATUS	3

#define SGPU_INSTANCE_DATA_OP_CREATE	1
#define SGPU_INSTANCE_DATA_OP_DESTROY	2

struct drm_sgpu_gem_create {
	union drm_amdgpu_gem_create gem_create_info;
	struct {
		__u64 flags;
		__u64 tiling_info;
		__u32 data_size_bytes;
		__u32 data[64];
	} data;
};

struct drm_amdgpu_wgp_gating_in {
	__u32 op;
	__u32 value;
};

struct drm_amdgpu_wgp_gating_out {
	union {
		struct {
			__u32 number;
		} wgp_clock_on;
		struct {
			__u32 number;
			__u32 bitmap[4];
		} wgp_aon;
		struct {
			__u32 bitmap[4];
		} wgp_status;
	};
};

union drm_amdgpu_wgp_gating {
	struct drm_amdgpu_wgp_gating_in in;
	struct drm_amdgpu_wgp_gating_out out;
};

struct drm_sgpu_instance_data_in {
	__u32 op;
	__u32 handle;
};

struct drm_sgpu_instance_data_out {
	__u32 handle;
};

union drm_sgpu_instance_data {
	struct drm_sgpu_instance_data_in in;
	struct drm_sgpu_instance_data_out out;
};

struct drm_sgpu_mem_profile_add {
	__u64 buffer;
	__u32 len;
	__u32 instance_data_handle;
};

#define DRM_IOCTL_SGPU_GEM_CREATE \
	DRM_IOWR(DRM_COMMAND_BASE + DRM_SGPU_GEM_CREATE, struct drm_sgpu_gem_create)
#define DRM_IOCTL_SGPU_INSTANCE_DATA \
	DRM_IOWR(DRM_COMMAND_BASE + DRM_SGPU_INSTANCE_DATA, union drm_sgpu_instance_data)
#define DRM_IOCTL_AMDGPU_WGP_GATING \
	DRM_IOWR(DRM_COMMAND_BASE + DRM_AMDGPU_WGP_GATING, union drm_amdgpu_wgp_gating)
#define DRM_IOCTL_SGPU_MEM_PROFILE_ADD \
	DRM_IOWR(DRM_COMMAND_BASE + DRM_SGPU_MEM_PROFILE_ADD, struct drm_sgpu_mem_profile_add)

#endif

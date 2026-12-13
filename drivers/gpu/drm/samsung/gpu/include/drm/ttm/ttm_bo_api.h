/* SPDX-License-Identifier: MIT */
#include <drm/ttm/ttm_bo.h>
#include <drm/drm_gem.h>

#ifndef ttm_bo_get
#define ttm_bo_get(bo) drm_gem_object_get(&(bo)->base)
#endif
#ifndef ttm_bo_put
#define ttm_bo_put(bo) drm_gem_object_put(&(bo)->base)
#endif

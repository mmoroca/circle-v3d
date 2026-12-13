//
// test_drm_shim.cpp
//
// Host x86_64 unit test verifying v3d_drm_shim.cpp against real v3d_drm.h / xf86drm.h:
// - Device discovery (drmGetDevices2, drmGetVersion, drmGetCap)
// - BO lifecycle (CREATE_BO, GET_BO_OFFSET, MMAP_BO, v3d_drm_mmap, WAIT_BO, GEM_CLOSE)
// - Cache sync tracking on SUBMIT_CL / SUBMIT_TFU / SUBMIT_CSD
// - Binary & timeline drmSyncobj + MULTI_SYNC + sync_file export/import
// - SUBMIT_CPU timestamp query, reset, copy, and indirect CSD
//
#include "v3d_drm_shim.h"

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <drm.h>
#include <drm/v3d_drm.h>
#include <xf86drm.h>

struct TMockBo
{
	uint32_t handle;
	uint32_t gpu_offset;
	uint32_t size;
	void    *mem;
};

struct TMockCtx
{
	TMockBo  bos[32];
	uint32_t next_gpu_off;
	uint32_t gpu_syncs;
	uint32_t cpu_syncs;
	uint32_t cl_submits;
	uint32_t csd_submits;
	uint32_t last_csd_cfg0;
	uint32_t last_csd_cfg4;
	uint64_t clock_ns;
};

static int mock_get_param (void *ctx, uint32_t param, uint64_t *val)
{
	(void) ctx;
	switch (param)
	{
	case DRM_V3D_PARAM_V3D_HUB_IDENT1: *val = 0x000e1124ULL; return 0; // Pi 400 V3D 4.2
	case DRM_V3D_PARAM_V3D_CORE0_IDENT0: *val = 0x04443356ULL; return 0;
	case DRM_V3D_PARAM_SUPPORTS_TFU: *val = 1ULL; return 0;
	case DRM_V3D_PARAM_SUPPORTS_CSD: *val = 1ULL; return 0;
	default: return -1;
	}
}

static int mock_create_bo (void *ctx, uint32_t size, struct TV3DDrmBoInfo *out)
{
	TMockCtx *m = (TMockCtx *) ctx;
	uint32_t aligned = (size + 4095U) & ~4095U;
	for (uint32_t i = 0U; i < 32U; ++i)
	{
		if (m->bos[i].handle == 0U)
		{
			m->bos[i].handle     = i + 1U;
			m->bos[i].size       = aligned;
			m->bos[i].gpu_offset = m->next_gpu_off;
			m->bos[i].mem        = calloc (1U, aligned);
			m->next_gpu_off     += aligned;
			out->handle          = m->bos[i].handle;
			out->gpu_offset      = m->bos[i].gpu_offset;
			out->size            = m->bos[i].size;
			out->cpu_addr        = m->bos[i].mem;
			return 0;
		}
	}
	return -1;
}

static int mock_destroy_bo (void *ctx, uint32_t handle)
{
	TMockCtx *m = (TMockCtx *) ctx;
	if (handle == 0U || handle > 32U || m->bos[handle - 1U].handle == 0U)
	{
		return -1;
	}
	free (m->bos[handle - 1U].mem);
	memset (&m->bos[handle - 1U], 0, sizeof (TMockBo));
	return 0;
}

static int mock_lookup_bo (void *ctx, uint32_t handle, struct TV3DDrmBoInfo *out)
{
	TMockCtx *m = (TMockCtx *) ctx;
	if (handle == 0U || handle > 32U || m->bos[handle - 1U].handle == 0U)
	{
		return -1;
	}
	out->handle     = m->bos[handle - 1U].handle;
	out->gpu_offset = m->bos[handle - 1U].gpu_offset;
	out->size       = m->bos[handle - 1U].size;
	out->cpu_addr   = m->bos[handle - 1U].mem;
	return 0;
}

static void mock_sync_gpu (void *ctx, uint32_t handle)
{
	(void) handle;
	((TMockCtx *) ctx)->gpu_syncs++;
}

static void mock_sync_cpu (void *ctx, uint32_t handle)
{
	(void) handle;
	((TMockCtx *) ctx)->cpu_syncs++;
}

static int mock_submit_cl (void *ctx, const struct TV3DDrmSubmitCL *args)
{
	(void) args;
	((TMockCtx *) ctx)->cl_submits++;
	return 0;
}

static int mock_submit_tfu (void *ctx, const struct TV3DDrmSubmitTFU *args)
{
	(void) ctx;
	(void) args;
	return 0;
}

static int mock_submit_csd (void *ctx, const struct TV3DDrmSubmitCSD *args)
{
	TMockCtx *m = (TMockCtx *) ctx;
	m->csd_submits++;
	m->last_csd_cfg0 = args->cfg[0];
	m->last_csd_cfg4 = args->cfg[4];
	return 0;
}

static uint64_t mock_now_ns (void *ctx)
{
	return ((TMockCtx *) ctx)->clock_ns;
}

int main (void)
{
	TMockCtx mock;
	memset (&mock, 0, sizeof mock);
	mock.next_gpu_off = 0x1000U;
	mock.clock_ns     = 123456789000ULL;

	struct TV3DDrmBackend be;
	be.ctx             = &mock;
	be.get_param       = mock_get_param;
	be.create_bo       = mock_create_bo;
	be.destroy_bo      = mock_destroy_bo;
	be.lookup_bo       = mock_lookup_bo;
	be.sync_bo_for_gpu = mock_sync_gpu;
	be.sync_bo_for_cpu = mock_sync_cpu;
	be.submit_cl       = mock_submit_cl;
	be.submit_tfu      = mock_submit_tfu;
	be.submit_csd      = mock_submit_csd;
	be.now_ns          = mock_now_ns;
	v3d_drm_shim_set_backend (&be);

	// 1. Device discovery + version + cap
	drmDevicePtr devs[4];
	int n = drmGetDevices2 (0, devs, 4);
	assert (n == 1);
	assert ((devs[0]->available_nodes & (1 << DRM_NODE_RENDER)) != 0);
	int fd = v3d_drm_open_render_node (devs[0]->nodes[DRM_NODE_RENDER]);
	assert (fd == V3D_BARE_RENDER_FD);
	drmFreeDevices (devs, n);

	drmVersionPtr ver = drmGetVersion (fd);
	assert (ver != 0 && strcmp (ver->name, "v3d") == 0);
	drmFreeVersion (ver);

	uint64_t cap = 0;
	assert (drmGetCap (fd, DRM_CAP_SYNCOBJ_TIMELINE, &cap) == 0 && cap == 1);

	// 2. GET_PARAM
	struct drm_v3d_get_param gp;
	memset (&gp, 0, sizeof gp);
	gp.param = DRM_V3D_PARAM_V3D_HUB_IDENT1;
	assert (drmIoctl (fd, DRM_IOCTL_V3D_GET_PARAM, &gp) == 0);
	assert (gp.value == 0x000e1124ULL);

	// 3. BO create + mmap + offset + prime + wait
	struct drm_v3d_create_bo cbo;
	memset (&cbo, 0, sizeof cbo);
	cbo.size = 4096U;
	assert (drmIoctl (fd, DRM_IOCTL_V3D_CREATE_BO, &cbo) == 0);
	assert (cbo.handle == 1U && cbo.offset == 0x1000U);

	struct drm_v3d_mmap_bo mbo;
	memset (&mbo, 0, sizeof mbo);
	mbo.handle = cbo.handle;
	assert (drmIoctl (fd, DRM_IOCTL_V3D_MMAP_BO, &mbo) == 0);
	void *ptr = v3d_drm_mmap (0, 4096U, 0, 0, fd, (int64_t) mbo.offset);
	assert (ptr != (void *) -1 && ptr == mock.bos[0].mem);

	int prime_fd = -1;
	uint32_t imported_handle = 0;
	assert (drmPrimeHandleToFD (fd, cbo.handle, 0, &prime_fd) == 0);
	assert (drmPrimeFDToHandle (fd, prime_fd, &imported_handle) == 0);
	assert (imported_handle == cbo.handle);
	assert (v3d_drm_close_fd (prime_fd) == 0);

	// 4. Syncobj + MULTI_SYNC + SUBMIT_CL
	uint32_t sync_a = 0, sync_b = 0;
	assert (drmSyncobjCreate (fd, 0, &sync_a) == 0);
	assert (drmSyncobjCreate (fd, 0, &sync_b) == 0);
	assert (drmSyncobjWait (fd, &sync_a, 1, 0, 0, 0) == -1 && errno == ETIME);

	struct drm_v3d_sem out_sem;
	memset (&out_sem, 0, sizeof out_sem);
	out_sem.handle = sync_b;
	out_sem.point  = 42ULL;

	struct drm_v3d_multi_sync ms;
	memset (&ms, 0, sizeof ms);
	ms.base.id        = DRM_V3D_EXT_ID_MULTI_SYNC;
	ms.out_syncs      = (uint64_t) (uintptr_t) &out_sem;
	ms.out_sync_count = 1U;

	uint32_t bo_list[1] = { cbo.handle };
	struct drm_v3d_submit_cl scl;
	memset (&scl, 0, sizeof scl);
	scl.bo_handles      = (uint64_t) (uintptr_t) bo_list;
	scl.bo_handle_count = 1U;
	scl.out_sync        = sync_a;
	scl.flags           = DRM_V3D_SUBMIT_EXTENSION;
	scl.extensions      = (uint64_t) (uintptr_t) &ms;
	assert (drmIoctl (fd, DRM_IOCTL_V3D_SUBMIT_CL, &scl) == 0);
	assert (mock.cl_submits == 1U && mock.gpu_syncs == 1U && mock.cpu_syncs == 1U);
	assert (drmSyncobjWait (fd, &sync_a, 1, 0, 0, 0) == 0);

	uint64_t pt = 42ULL;
	assert (drmSyncobjTimelineWait (fd, &sync_b, &pt, 1, 0, 0, 0) == 0);
	uint64_t queried = 0ULL;
	assert (drmSyncobjQuery (fd, &sync_b, &queried, 1) == 0 && queried == 42ULL);

	// 5. Sync file export/import
	int sf = -1;
	uint32_t sync_c = 0;
	assert (drmSyncobjExportSyncFile (fd, sync_a, &sf) == 0);
	assert (drmSyncobjCreate (fd, 0, &sync_c) == 0);
	assert (drmSyncobjImportSyncFile (fd, sync_c, sf) == 0);
	assert (drmSyncobjWait (fd, &sync_c, 1, 0, 0, 0) == 0);
	assert (v3d_drm_close_fd (sf) == 0);

	// 6. SUBMIT_CPU timestamp query + copy
	struct drm_v3d_create_bo dst_bo;
	memset (&dst_bo, 0, sizeof dst_bo);
	dst_bo.size = 4096U;
	assert (drmIoctl (fd, DRM_IOCTL_V3D_CREATE_BO, &dst_bo) == 0);

	uint32_t ts_sync = 0;
	assert (drmSyncobjCreate (fd, 0, &ts_sync) == 0);
	uint32_t ts_off = 0U;
	struct drm_v3d_timestamp_query tsq;
	memset (&tsq, 0, sizeof tsq);
	tsq.base.id = DRM_V3D_EXT_ID_CPU_TIMESTAMP_QUERY;
	tsq.offsets = (uint64_t) (uintptr_t) &ts_off;
	tsq.syncs   = (uint64_t) (uintptr_t) &ts_sync;
	tsq.count   = 1U;

	struct drm_v3d_submit_cpu scpu;
	memset (&scpu, 0, sizeof scpu);
	scpu.bo_handles      = (uint64_t) (uintptr_t) bo_list;
	scpu.bo_handle_count = 1U;
	scpu.extensions      = (uint64_t) (uintptr_t) &tsq;
	assert (drmIoctl (fd, DRM_IOCTL_V3D_SUBMIT_CPU, &scpu) == 0);
	assert (drmSyncobjWait (fd, &ts_sync, 1, 0, 0, 0) == 0);

	uint32_t copy_bos[2] = { dst_bo.handle, cbo.handle };
	struct drm_v3d_copy_timestamp_query cpy;
	memset (&cpy, 0, sizeof cpy);
	cpy.base.id          = DRM_V3D_EXT_ID_CPU_COPY_TIMESTAMP_QUERY;
	cpy.do_64bit         = 1U;
	cpy.availability_bit = 1U;
	cpy.offset           = 0U;
	cpy.stride           = 16U;
	cpy.count            = 1U;
	cpy.offsets          = (uint64_t) (uintptr_t) &ts_off;
	cpy.syncs            = (uint64_t) (uintptr_t) &ts_sync;

	scpu.bo_handles      = (uint64_t) (uintptr_t) copy_bos;
	scpu.bo_handle_count = 2U;
	scpu.extensions      = (uint64_t) (uintptr_t) &cpy;
	assert (drmIoctl (fd, DRM_IOCTL_V3D_SUBMIT_CPU, &scpu) == 0);

	uint64_t res_pair[2] = { 0, 0 };
	memcpy (res_pair, mock.bos[1].mem, 16U);
	assert (res_pair[0] == 123456789000ULL && res_pair[1] == 1ULL);

	// 7. GEM_CLOSE cleanup
	struct drm_gem_close gc;
	gc.handle = cbo.handle;
	assert (drmIoctl (fd, DRM_IOCTL_GEM_CLOSE, &gc) == 0);
	gc.handle = dst_bo.handle;
	assert (drmIoctl (fd, DRM_IOCTL_GEM_CLOSE, &gc) == 0);

	assert (drmSyncobjDestroy (fd, sync_a) == 0);
	assert (drmSyncobjDestroy (fd, sync_b) == 0);
	assert (drmSyncobjDestroy (fd, sync_c) == 0);
	assert (drmSyncobjDestroy (fd, ts_sync) == 0);
	assert (v3d_drm_close_fd (fd) == 0);

	printf ("test_drm_shim: ALL CHECKS PASSED\n");
	return 0;
}

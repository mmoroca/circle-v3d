//
// v3d_drm_circle.cpp
//
// Connects Circle's CV3DDevice to the bare-metal DRM shim (v3d_drm_shim.cpp).
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <http://www.gnu.org/licenses/>.
//
#include "v3d_drm_shim.h"
#include <v3d/v3d_device.h>
#include <circle/timer.h>

static int circle_get_param (void *ctx, uint32_t param, uint64_t *value)
{
	CV3DDevice *pDev = (CV3DDevice *) ctx;
	u64 nVal = 0;
	if (!pDev->GetParam ((TV3DParam) param, &nVal))
	{
		return -1;
	}
	*value = nVal;
	return 0;
}

static int circle_create_bo (void *ctx, uint32_t size, struct TV3DDrmBoInfo *out)
{
	CV3DDevice *pDev = (CV3DDevice *) ctx;
	TV3DBufferObject BO;
	if (!pDev->CreateBO (size, &BO))
	{
		return -1;
	}
	out->handle     = BO.nHandle;
	out->gpu_offset = BO.nGpuOffset;
	out->size       = BO.nSize;
	out->cpu_addr   = BO.pCpuAddr;
	return 0;
}

static int circle_import_external_bo (void *ctx, void *phys_addr, uint32_t size,
				      struct TV3DDrmBoInfo *out)
{
	CV3DDevice *pDev = (CV3DDevice *) ctx;
	TV3DBufferObject BO;
	if (!pDev->ImportExternalBO (phys_addr, size, &BO))
	{
		return -1;
	}
	out->handle     = BO.nHandle;
	out->gpu_offset = BO.nGpuOffset;
	out->size       = BO.nSize;
	out->cpu_addr   = BO.pCpuAddr;
	return 0;
}

static int circle_destroy_bo (void *ctx, uint32_t handle)
{
	CV3DDevice *pDev = (CV3DDevice *) ctx;
	return pDev->DestroyBO (handle) ? 0 : -1;
}

static int circle_lookup_bo (void *ctx, uint32_t handle, struct TV3DDrmBoInfo *out)
{
	CV3DDevice *pDev = (CV3DDevice *) ctx;
	const TV3DBufferObject *pBO = pDev->LookupBO (handle);
	if (pBO == 0)
	{
		return -1;
	}
	out->handle     = pBO->nHandle;
	out->gpu_offset = pBO->nGpuOffset;
	out->size       = pBO->nSize;
	out->cpu_addr   = pBO->pCpuAddr;
	return 0;
}

static void circle_sync_bo_for_gpu (void *ctx, uint32_t handle)
{
	CV3DDevice *pDev = (CV3DDevice *) ctx;
	const TV3DBufferObject *pBO = pDev->LookupBO (handle);
	if (pBO != 0)
	{
		pDev->SyncBOForGPU (*pBO);
	}
}

static void circle_sync_bo_for_cpu (void *ctx, uint32_t handle)
{
	CV3DDevice *pDev = (CV3DDevice *) ctx;
	const TV3DBufferObject *pBO = pDev->LookupBO (handle);
	if (pBO != 0)
	{
		pDev->SyncBOForCPU (*pBO);
	}
}

static int circle_submit_cl (void *ctx, const struct TV3DDrmSubmitCL *args)
{
	CV3DDevice *pDev = (CV3DDevice *) ctx;
	TV3DSubmitCL Sub;
	Sub.nBclStart = args->bcl_start;
	Sub.nBclEnd   = args->bcl_end;
	Sub.nRclStart = args->rcl_start;
	Sub.nRclEnd   = args->rcl_end;
	Sub.nQma      = args->qma;
	Sub.nQms      = args->qms;
	Sub.nQts      = args->qts;
	Sub.nFlags    = args->flags;
	return pDev->SubmitCL (Sub) ? 0 : -1;
}

static int circle_submit_tfu (void *ctx, const struct TV3DDrmSubmitTFU *args)
{
	CV3DDevice *pDev = (CV3DDevice *) ctx;
	TV3DSubmitTFU Sub;
	Sub.nIcfg = args->icfg;
	Sub.nIia  = args->iia;
	Sub.nIis  = args->iis;
	Sub.nIca  = args->ica;
	Sub.nIua  = args->iua;
	Sub.nIoa  = args->ioa;
	Sub.nIos  = args->ios;
	Sub.nIoc  = args->ioc;
	for (unsigned i = 0U; i < 4U; ++i)
	{
		Sub.nCoef[i] = args->coef[i];
	}
	return pDev->SubmitTFU (Sub) ? 0 : -1;
}

static int circle_submit_csd (void *ctx, const struct TV3DDrmSubmitCSD *args)
{
	CV3DDevice *pDev = (CV3DDevice *) ctx;
	TV3DSubmitCSD Sub;
	for (unsigned i = 0U; i < 7U; ++i)
	{
		Sub.nCfg[i] = args->cfg[i];
	}
	return pDev->SubmitCSD (Sub) ? 0 : -1;
}

static uint64_t circle_now_ns (void *ctx)
{
	(void) ctx;
	return CTimer::GetClockTicks64 () * 1000ULL;
}

extern "C" void v3d_posix_init_tls (void);

void v3d_drm_shim_bind_circle (CV3DDevice *pDevice)
{
	v3d_posix_init_tls ();
	if (pDevice == 0)
	{
		v3d_drm_shim_set_backend (0);
		return;
	}

	struct TV3DDrmBackend Backend;
	Backend.ctx             = pDevice;
	Backend.get_param       = circle_get_param;
	Backend.create_bo          = circle_create_bo;
	Backend.import_external_bo = circle_import_external_bo;
	Backend.destroy_bo         = circle_destroy_bo;
	Backend.lookup_bo       = circle_lookup_bo;
	Backend.sync_bo_for_gpu = circle_sync_bo_for_gpu;
	Backend.sync_bo_for_cpu = circle_sync_bo_for_cpu;
	Backend.submit_cl       = circle_submit_cl;
	Backend.submit_tfu      = circle_submit_tfu;
	Backend.submit_csd      = circle_submit_csd;
	Backend.now_ns          = circle_now_ns;

	v3d_drm_shim_set_backend (&Backend);
}

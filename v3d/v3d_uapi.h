//
// v3d_uapi.h
//
// Bare-metal V3D kernel interface types mirroring Linux include/uapi/drm/v3d_drm.h
// so that Mesa (v3dv / v3d) can call directly into circle-v3d without
// kernel syscalls or libdrm.
//
// Circle - A C++ bare metal environment for Raspberry Pi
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
#ifndef _v3d_v3d_uapi_h
#define _v3d_v3d_uapi_h

#include <circle/types.h>

#ifdef __cplusplus
extern "C" {
#endif

// Matches enum drm_v3d_param in include/uapi/drm/v3d_drm.h
enum TV3DParam
{
	V3D_PARAM_UIFCFG = 0,
	V3D_PARAM_HUB_IDENT1,
	V3D_PARAM_HUB_IDENT2,
	V3D_PARAM_HUB_IDENT3,
	V3D_PARAM_CORE0_IDENT0,
	V3D_PARAM_CORE0_IDENT1,
	V3D_PARAM_CORE0_IDENT2,
	V3D_PARAM_SUPPORTS_TFU,
	V3D_PARAM_SUPPORTS_CSD,
	V3D_PARAM_SUPPORTS_CACHE_FLUSH,
	V3D_PARAM_SUPPORTS_PERFMON,
	V3D_PARAM_SUPPORTS_MULTISYNC_EXT,
	V3D_PARAM_SUPPORTS_CPU_QUEUE,
	V3D_PARAM_MAX_PERF_COUNTERS,
	V3D_PARAM_SUPPORTS_SUPER_PAGES,
	V3D_PARAM_GLOBAL_RESET_COUNTER,
	V3D_PARAM_CONTEXT_RESET_COUNTER
};

// Matches enum v3d_queue in include/uapi/drm/v3d_drm.h
enum TV3DQueue
{
	V3D_QUEUE_BIN = 0,
	V3D_QUEUE_RENDER,
	V3D_QUEUE_TFU,
	V3D_QUEUE_CSD,
	V3D_QUEUE_CACHE_CLEAN,
	V3D_QUEUE_CPU,
	V3D_QUEUE_COUNT
};

// Flags for TV3DSubmitCL::nFlags
#define V3D_SUBMIT_CL_FLUSH_CACHE	0x01U

struct TV3DSubmitCL
{
	u32	nBclStart;		// GPU VA start of binner CL (0 = no binner job)
	u32	nBclEnd;		// GPU VA end of binner CL
	u32	nRclStart;		// GPU VA start of render CL (0 = no render job)
	u32	nRclEnd;		// GPU VA end of render CL
	u32	nQma;			// GPU VA of tile alloc memory (optional if 0)
	u32	nQms;			// Size of tile alloc memory
	u32	nQts;			// GPU VA of tile state data array (optional if 0)
	u32	nFlags;			// V3D_SUBMIT_CL_*
};

struct TV3DSubmitTFU
{
	u32	nIcfg;
	u32	nIia;
	u32	nIis;
	u32	nIca;
	u32	nIua;
	u32	nIoa;
	u32	nIos;
	u32	nIoc;			// V3D 7.1+ output config
	u32	nCoef[4];
};

struct TV3DSubmitCSD
{
	u32	nCfg[7];
};

#ifdef __cplusplus
}
#endif

#endif

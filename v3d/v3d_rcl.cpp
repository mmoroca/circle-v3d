//
// v3d_rcl.cpp
//
// Hardware BCL+RCL command list emitter for V3D 4.2 (Pi 4) and V3D 7.1 (Pi 5).
//
// Packet sequence mirrors Mesa's v3dvx_cmd_buffer.c (job_emit_binning_prolog /
// job_emit_binning_flush) and v3dvx_meta_common.c (meta_emit_fill_buffer_rcl).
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
#include <v3d/v3d_rcl.h>
#include <circle/logger.h>
#include <circle/timer.h>
#include <circle/util.h>
#include <assert.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#if RASPPI == 4
	#include "v3d_packet_v42_pack.h"
	#define V3DP(name)		V3D42_##name
	#define V3D_IS_V71		0
#else
	#include "v3d_packet_v71_pack.h"
	#define V3DP(name)		V3D71_##name
	#define V3D_IS_V71		1
#endif
#pragma GCC diagnostic pop

static const char FromV3DRcl[] = "v3d-rcl";

// Verified against Mesa src/broadcom/common/v3d_limits.h and v3d_util.c
static const u32 kTileWidth                = 64U;
static const u32 kTileHeight               = 64U;
static const u32 kTileAllocInitBlockSize   = 128U;
static const u32 kTileAllocInitBlockEnum   = 1U;	// 128 >> 7
static const u32 kTileAllocOverBlockEnum   = 0U;	// 64 >> 7
static const u32 kMaxSupertiles            = 256U;
static const u32 kCmdBoSize                = 65536U;

static inline u32 DivRoundUp (u32 a, u32 b)
{
	return (a + b - 1U) / b;
}

static inline u32 AlignUp32 (u32 v, u32 a)
{
	return (v + a - 1U) & ~(a - 1U);
}

static inline struct TV3DClAddr MakeClAddr (u32 nGpuOffset)
{
	struct TV3DClAddr Addr;
	Addr.offset = nGpuOffset;
	return Addr;
}

struct TClWriter
{
	u8     *pBase;
	u32	nGpuBase;
	u32	nPos;
	u32	nCap;

	u32 CurrentGpuAddr (void) const { return nGpuBase + nPos; }
	u8 *Reserve (u32 nBytes)
	{
		assert (nPos + nBytes <= nCap);
		u8 *p = pBase + nPos;
		nPos += nBytes;
		return p;
	}
};

#define EMIT_PKT(writer, name, var)							\
	_Pragma ("GCC diagnostic push")							\
	_Pragma ("GCC diagnostic ignored \"-Wmissing-field-initializers\"")		\
	for (struct V3DP (name) var = { V3DP (name##_header) },				\
	     *_once = &var; _once != 0;							\
	     V3DP (name##_pack) (0, (writer).Reserve (V3DP (name##_length)), &var),	\
	     _once = 0)									\
	_Pragma ("GCC diagnostic pop")

CV3DClearContext::CV3DClearContext (CV3DDevice *pDevice)
:	m_pDevice (pDevice),
	m_bInitialized (FALSE),
	m_nMaxWidth (0),
	m_nMaxHeight (0)
{
	memset (&m_CmdBO, 0, sizeof m_CmdBO);
	memset (&m_TileAllocBO, 0, sizeof m_TileAllocBO);
	memset (&m_TileStateBO, 0, sizeof m_TileStateBO);
}

CV3DClearContext::~CV3DClearContext (void)
{
	Shutdown ();
}

boolean CV3DClearContext::Initialize (u32 nMaxWidth, u32 nMaxHeight)
{
	if (m_bInitialized)
	{
		return TRUE;
	}

	if (m_pDevice == 0 || nMaxWidth == 0U || nMaxHeight == 0U)
	{
		return FALSE;
	}

	const u32 nTilesX = DivRoundUp (nMaxWidth, kTileWidth);
	const u32 nTilesY = DivRoundUp (nMaxHeight, kTileHeight);

	// Matches v3d_tile_alloc_sizes() in Mesa src/broadcom/common/v3d_util.c
	const u32 nTileAllocSize = AlignUp32 (nTilesX * nTilesY * kTileAllocInitBlockSize, 4096U) + 8192U;
	const u32 nTileStateSize = AlignUp32 (nTilesX * nTilesY * 256U, 4096U);

	if (!m_pDevice->CreateBO (kCmdBoSize, &m_CmdBO))
	{
		CLogger::Get ()->Write (FromV3DRcl, LogError, "Failed to allocate CL BO");
		return FALSE;
	}

	if (!m_pDevice->CreateBO (nTileAllocSize, &m_TileAllocBO))
	{
		CLogger::Get ()->Write (FromV3DRcl, LogError, "Failed to allocate tile_alloc BO");
		Shutdown ();
		return FALSE;
	}

	if (!m_pDevice->CreateBO (nTileStateSize, &m_TileStateBO))
	{
		CLogger::Get ()->Write (FromV3DRcl, LogError, "Failed to allocate tile_state BO");
		Shutdown ();
		return FALSE;
	}

	m_nMaxWidth    = nMaxWidth;
	m_nMaxHeight   = nMaxHeight;
	m_bInitialized = TRUE;
	return TRUE;
}

void CV3DClearContext::Shutdown (void)
{
	if (m_pDevice != 0)
	{
		if (m_TileStateBO.nHandle != 0U)
		{
			m_pDevice->DestroyBO (m_TileStateBO.nHandle);
			memset (&m_TileStateBO, 0, sizeof m_TileStateBO);
		}
		if (m_TileAllocBO.nHandle != 0U)
		{
			m_pDevice->DestroyBO (m_TileAllocBO.nHandle);
			memset (&m_TileAllocBO, 0, sizeof m_TileAllocBO);
		}
		if (m_CmdBO.nHandle != 0U)
		{
			m_pDevice->DestroyBO (m_CmdBO.nHandle);
			memset (&m_CmdBO, 0, sizeof m_CmdBO);
		}
	}
	m_bInitialized = FALSE;
}

boolean CV3DClearContext::ClearLinearRGBA8 (const TV3DBufferObject &TargetBO,
					    u32 nByteOffset,
					    u32 nWidth,
					    u32 nHeight,
					    u32 nStrideBytes,
					    u32 nColorRGBA8,
					    u32 *pElapsedUs)
{
	if (!m_bInitialized || nWidth == 0U || nHeight == 0U ||
	    nWidth > m_nMaxWidth || nHeight > m_nMaxHeight ||
	    nStrideBytes < nWidth * 4U)
	{
		return FALSE;
	}

	const u32 nTilesX = DivRoundUp (nWidth, kTileWidth);
	const u32 nTilesY = DivRoundUp (nHeight, kTileHeight);

	// Size up supertiles until frame_w, frame_h < 256 and total <= 256 (v3dx_rcl.c).
	u32 nSupertileW = 1U;
	u32 nSupertileH = 1U;
	u32 nFrameSupertilesX = 1U;
	u32 nFrameSupertilesY = 1U;
	for (;;)
	{
		nFrameSupertilesX = DivRoundUp (nTilesX, nSupertileW);
		nFrameSupertilesY = DivRoundUp (nTilesY, nSupertileH);
		if (nFrameSupertilesX < kMaxSupertiles &&
		    nFrameSupertilesY < kMaxSupertiles &&
		    (nFrameSupertilesX * nFrameSupertilesY) <= kMaxSupertiles)
		{
			break;
		}
		if (nSupertileW < nSupertileH)
		{
			nSupertileW++;
		}
		else
		{
			nSupertileH++;
		}
	}

	TClWriter Cl;
	Cl.pBase    = (u8 *) m_CmdBO.pCpuAddr;
	Cl.nGpuBase = m_CmdBO.nGpuOffset;
	Cl.nPos     = 0U;
	Cl.nCap     = m_CmdBO.nSize;

	// ------------------------------------------------------------------
	// 1. Binner Command List (BCL): initialize empty per-tile lists in
	//    tile_alloc so the RCL can branch to implicit tile lists cleanly.
	// ------------------------------------------------------------------
	const u32 nBclStart = Cl.CurrentGpuAddr ();

	EMIT_PKT (Cl, NUMBER_OF_LAYERS, cfg)
	{
		cfg.number_of_layers = 1U;
	}

	EMIT_PKT (Cl, TILE_BINNING_MODE_CFG, cfg)
	{
		cfg.width_in_pixels                    = nWidth;
		cfg.height_in_pixels                   = nHeight;
		cfg.tile_allocation_initial_block_size = kTileAllocInitBlockEnum;
		cfg.tile_allocation_block_size         = kTileAllocOverBlockEnum;
#if !V3D_IS_V71
		cfg.number_of_render_targets           = 1U;
		cfg.multisample_mode_4x                = false;
		cfg.double_buffer_in_non_ms_mode       = false;
		cfg.maximum_bpp_of_all_render_targets  = V3D_INTERNAL_BPP_32;
#else
		cfg.log2_tile_width                    = TILE_WIDTH_64_PIXELS;
		cfg.log2_tile_height                   = TILE_HEIGHT_64_PIXELS;
#endif
	}

	EMIT_PKT (Cl, FLUSH_VCD_CACHE, flush) {}
	EMIT_PKT (Cl, START_TILE_BINNING, bin) {}
	EMIT_PKT (Cl, FLUSH, end) {}

	const u32 nBclEnd = Cl.CurrentGpuAddr ();

	// Align indirect tile list start to 16 bytes for clean inspection.
	Cl.nPos = AlignUp32 (Cl.nPos, 16U);

	// ------------------------------------------------------------------
	// 2. Generic per-tile sub-list: store RT0 (cleared color) to linear RAM.
	// ------------------------------------------------------------------
	const u32 nTileListStart = Cl.CurrentGpuAddr ();

	EMIT_PKT (Cl, TILE_COORDINATES_IMPLICIT, coords) {}
	EMIT_PKT (Cl, END_OF_LOADS, loads) {}
	EMIT_PKT (Cl, BRANCH_TO_IMPLICIT_TILE_LIST, br) {}

	EMIT_PKT (Cl, STORE_TILE_BUFFER_GENERAL, store)
	{
		store.buffer_to_store           = RENDER_TARGET_0;
		store.address                   = MakeClAddr (TargetBO.nGpuOffset + nByteOffset);
		store.clear_buffer_being_stored = false;
		store.output_image_format       = V3D_OUTPUT_IMAGE_FORMAT_RGBA8UI;
		store.memory_format             = V3D_MEMORY_FORMAT_RASTER;
		store.height_in_ub_or_stride    = nStrideBytes;
		store.decimate_mode             = V3D_DECIMATE_MODE_SAMPLE_0;
	}

	EMIT_PKT (Cl, END_OF_TILE_MARKER, eot) {}
	EMIT_PKT (Cl, RETURN_FROM_SUB_LIST, ret) {}

	const u32 nTileListEnd = Cl.CurrentGpuAddr ();

	Cl.nPos = AlignUp32 (Cl.nPos, 16U);

	// ------------------------------------------------------------------
	// 3. Render Command List (RCL): configure TLB + clear color + GFXH-1742
	//    initial clears + dispatch supertiles.
	// ------------------------------------------------------------------
	const u32 nRclStart = Cl.CurrentGpuAddr ();

	EMIT_PKT (Cl, TILE_RENDERING_MODE_CFG_COMMON, cfg)
	{
		cfg.early_z_disable              = true;
		cfg.image_width_pixels           = nWidth;
		cfg.image_height_pixels          = nHeight;
		cfg.number_of_render_targets     = 1U;
		cfg.multisample_mode_4x          = false;
		cfg.double_buffer_in_non_ms_mode = false;
		cfg.internal_depth_type          = V3D_INTERNAL_TYPE_DEPTH_32F;
#if !V3D_IS_V71
		cfg.maximum_bpp_of_all_render_targets = V3D_INTERNAL_BPP_32;
#else
		cfg.log2_tile_width              = TILE_WIDTH_64_PIXELS;
		cfg.log2_tile_height             = TILE_HEIGHT_64_PIXELS;
#endif
	}

#if !V3D_IS_V71
	EMIT_PKT (Cl, TILE_RENDERING_MODE_CFG_CLEAR_COLORS_PART1, clr)
	{
		clr.clear_color_low_32_bits  = nColorRGBA8;
		clr.clear_color_next_24_bits = 0U;
		clr.render_target_number     = 0U;
	}

	EMIT_PKT (Cl, TILE_RENDERING_MODE_CFG_COLOR, rt)
	{
		rt.render_target_0_internal_bpp  = V3D_INTERNAL_BPP_32;
		rt.render_target_0_internal_type = V3D_INTERNAL_TYPE_8UI;
		rt.render_target_0_clamp         = V3D_RENDER_TARGET_CLAMP_NONE;
	}
#else
	EMIT_PKT (Cl, TILE_RENDERING_MODE_CFG_RENDER_TARGET_PART1, rt)
	{
		rt.clear_color_low_bits       = nColorRGBA8;
		rt.internal_bpp               = V3D_INTERNAL_BPP_32;
		rt.internal_type_and_clamping = V3D_RENDER_TARGET_TYPE_CLAMP_8UI_CLAMPED;
		// v3d_compute_rt_row_row_stride_128_bits(64, 1) = (64 * 1) / 2 = 32
		rt.stride                     = (kTileWidth * 1U) / 2U;
		rt.base_address               = 0U;
		rt.render_target_number       = 0U;
	}
#endif

	// Must be last TILE_RENDERING_MODE_CFG packet.
	EMIT_PKT (Cl, TILE_RENDERING_MODE_CFG_ZS_CLEAR_VALUES, zs)
	{
		zs.z_clear_value       = 1.0f;
		zs.stencil_clear_value = 0U;
	}

	EMIT_PKT (Cl, TILE_LIST_INITIAL_BLOCK_SIZE, init)
	{
		init.use_auto_chained_tile_lists              = true;
		init.size_of_first_block_in_chained_tile_lists = kTileAllocInitBlockEnum;
	}

	EMIT_PKT (Cl, MULTICORE_RENDERING_TILE_LIST_SET_BASE, base)
	{
		base.address = MakeClAddr (m_TileAllocBO.nGpuOffset);
	}

	EMIT_PKT (Cl, MULTICORE_RENDERING_SUPERTILE_CFG, scfg)
	{
		scfg.number_of_bin_tile_lists        = 1U;
		scfg.total_frame_width_in_tiles      = nTilesX;
		scfg.total_frame_height_in_tiles     = nTilesY;
		scfg.supertile_width_in_tiles        = nSupertileW;
		scfg.supertile_height_in_tiles       = nSupertileH;
		scfg.total_frame_width_in_supertiles = nFrameSupertilesX;
		scfg.total_frame_height_in_supertiles = nFrameSupertilesY;
	}

	// GFXH-1742 workaround + initial tile buffer clear (matches v3dvx_meta_common.c).
	for (u32 i = 0U; i < 2U; ++i)
	{
		EMIT_PKT (Cl, TILE_COORDINATES, coords)
		{
			coords.tile_column_number = 0U;
			coords.tile_row_number    = 0U;
		}
		EMIT_PKT (Cl, END_OF_LOADS, loads) {}
		EMIT_PKT (Cl, STORE_TILE_BUFFER_GENERAL, store)
		{
			store.buffer_to_store = NONE;
		}
		if (i == 0U)
		{
#if !V3D_IS_V71
			EMIT_PKT (Cl, CLEAR_TILE_BUFFERS, clr)
			{
				clr.clear_z_stencil_buffer   = true;
				clr.clear_all_render_targets = true;
			}
#else
			EMIT_PKT (Cl, CLEAR_RENDER_TARGETS, clr) {}
#endif
		}
		EMIT_PKT (Cl, END_OF_TILE_MARKER, eot) {}
	}

	EMIT_PKT (Cl, FLUSH_VCD_CACHE, flush) {}

	EMIT_PKT (Cl, START_ADDRESS_OF_GENERIC_TILE_LIST, gen)
	{
		gen.start = MakeClAddr (nTileListStart);
		gen.end   = MakeClAddr (nTileListEnd);
	}

	for (u32 y = 0U; y < nFrameSupertilesY; ++y)
	{
		for (u32 x = 0U; x < nFrameSupertilesX; ++x)
		{
			EMIT_PKT (Cl, SUPERTILE_COORDINATES, sc)
			{
				sc.column_number_in_supertiles = x;
				sc.row_number_in_supertiles    = y;
			}
		}
	}

	EMIT_PKT (Cl, END_OF_RENDERING, eor) {}

	const u32 nRclEnd = Cl.CurrentGpuAddr ();

	// Flush only the written prefix of CmdBO out of ARM caches before GPU fetch.
	m_pDevice->SyncBOForGPU (m_CmdBO);

	TV3DSubmitCL Sub;
	memset (&Sub, 0, sizeof Sub);
	Sub.nBclStart = nBclStart;
	Sub.nBclEnd   = nBclEnd;
	Sub.nRclStart = nRclStart;
	Sub.nRclEnd   = nRclEnd;
	Sub.nQma      = m_TileAllocBO.nGpuOffset;
	Sub.nQms      = m_TileAllocBO.nSize;
	Sub.nQts      = m_TileStateBO.nGpuOffset;
	Sub.nFlags    = 0U;

	const u64 nT0 = CTimer::GetClockTicks64 ();
	const boolean bOk = m_pDevice->SubmitCL (Sub, 2000);
	const u64 nT1 = CTimer::GetClockTicks64 ();

	if (pElapsedUs != 0)
	{
		*pElapsedUs = (u32)(nT1 - nT0);
	}

	return bOk;
}

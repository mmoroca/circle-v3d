//
// v3d_rcl.h
//
// Hardware BCL+RCL command list emitter for V3D 4.2 (Pi 4) and V3D 7.1 (Pi 5),
// using Mesa XML-generated packet packers.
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
#ifndef _v3d_v3d_rcl_h
#define _v3d_v3d_rcl_h

#include <v3d/v3d_device.h>

// Reusable scratch BOs for emitting BCL+RCL clear jobs with zero per-frame allocations.
class CV3DClearContext
{
public:
	CV3DClearContext (CV3DDevice *pDevice);
	~CV3DClearContext (void);

	// Pre-allocate command list, tile_alloc, and tile_state BOs for surfaces up to
	// nMaxWidth x nMaxHeight pixels (32bpp RGBA8UI linear raster output).
	boolean Initialize (u32 nMaxWidth, u32 nMaxHeight);

	void Shutdown (void);

	// Execute a real hardware BCL + RCL clear into a linear RGBA8888 surface inside
	// TargetBO at byte offset nByteOffset with row pitch nStrideBytes.
	// nColorRGBA8 is written verbatim as little-endian u32 (0xAABBGGRR).
	boolean ClearLinearRGBA8 (const TV3DBufferObject &TargetBO,
				  u32 nByteOffset,
				  u32 nWidth,
				  u32 nHeight,
				  u32 nStrideBytes,
				  u32 nColorRGBA8,
				  u32 *pElapsedUs = 0);

private:
	CV3DDevice	       *m_pDevice;
	boolean			m_bInitialized;
	u32			m_nMaxWidth;
	u32			m_nMaxHeight;

	TV3DBufferObject	m_CmdBO;	// Holds BCL + indirect tile list + RCL
	TV3DBufferObject	m_TileAllocBO;	// PTB tile allocation memory (QMA/QMS)
	TV3DBufferObject	m_TileStateBO;	// PTB tile state data array (QTS)
};

#endif

//
// v3d_perf_hud.h
//
// Shared tear-free bare-metal performance monitor HUD for Circle V3D demos
// (Vulkan 1.3 and OpenGL / OpenGL ES).
//
// Renders directly into the offscreen 32bpp BGRA backbuffer before page-flip:
//   - Rolling FPS (avg + min / 1% worst frame in 64-frame window)
//   - Frame time, CPU prep time, GPU submit/wait time, and CPU load %
//   - ARM CPU clock, V3D GPU clock, SoC temperature, free RAM, MMU faults
//   - Real-time 64-frame sparkline graph (green <= 16.7ms, yellow <= 33.3ms, red > 33.3ms)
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
#ifndef _v3d_v3d_perf_hud_h
#define _v3d_v3d_perf_hud_h

#include <stdint.h>
#include <stddef.h>
#include <circle/chargenerator.h>
#include <circle/types.h>
#include <v3d/v3d_device.h>

class CV3DPerfHud
{
public:
	static constexpr uint32_t kHistoryLen = 64U;
	static constexpr uint32_t kBarHeight  = 58U;

	CV3DPerfHud (void);
	~CV3DPerfHud (void);

	// Optional hardware binding for live V3D clock and MMU fault count.
	void BindDevice (const CV3DDevice *pDevice);

	// Enable/disable on-screen HUD drawing (telemetry continues updating when hidden).
	void SetEnabled (bool bEnabled) { m_bEnabled = bEnabled; }
	bool IsEnabled (void) const     { return m_bEnabled; }
	void Toggle (void)              { m_bEnabled = !m_bEnabled; }

	// Call once at the very start of each frame loop iteration (CTimer::GetClockTicks64()).
	void BeginFrame (uint64_t nowUs);

	// Call right after CPU scene/command prep and before GPU wait / SwapBuffers.
	void MarkCpuDone (uint64_t nowUs);

	// Call right after GPU rendering finishes (before drawing the HUD overlay).
	// gpuWaitUs: time spent waiting on GPU submission/fence (us).
	void EndFrame (uint64_t nowUs, uint64_t gpuWaitUs);

	// Draw the 3-line telemetry header + live 64-frame sparkline onto a 32bpp BGRA backbuffer.
	void Draw (uint8_t *pBackBuf, uint32_t width, uint32_t height, uint32_t pitch,
		   const char *pTitleLine, const char *pExtraLine = 0);

	// Accessors for serial/QEMU benchmark logging.
	float    GetAvgFps (void) const        { return m_AvgFps; }
	float    GetMinFps (void) const        { return m_MinFps; }
	float    GetAvgFrameMs (void) const    { return m_AvgFrameMs; }
	float    GetAvgCpuMs (void) const      { return m_AvgCpuMs; }
	float    GetAvgGpuMs (void) const      { return m_AvgGpuMs; }
	uint32_t GetCpuLoadPct (void) const    { return m_CpuLoadPct; }
	uint32_t GetArmMhz (void) const        { return m_ArmMhz; }
	uint32_t GetV3dMhz (void) const        { return m_V3dMhz; }
	uint32_t GetTempMilliC (void) const    { return m_TempMilliC; }
	uint32_t GetFreeRamMiB (void) const    { return m_FreeRamMiB; }
	uint64_t GetFrameCount (void) const    { return m_FrameCount; }

	// Format a single-line CSV/text summary for serial/benchmark capture.
	void FormatSummary (char *pBuf, size_t bufSize) const;

private:
	void RefreshSlowTelemetry (uint64_t nowUs);
	void DrawText (uint8_t *pBuf, uint32_t width, uint32_t height, uint32_t pitch,
		       uint32_t x0, uint32_t y0, const char *pText,
		       uint32_t fgBgra, uint32_t bgBgra) const;
	void DrawSparkline (uint8_t *pBuf, uint32_t width, uint32_t height, uint32_t pitch,
			    uint32_t x0, uint32_t y0, uint32_t graphW, uint32_t graphH) const;

private:
	const CV3DDevice *m_pDevice;
	CCharGenerator    m_Font;
	bool              m_bEnabled;

	uint64_t m_FrameCount;
	uint64_t m_LastBeginUs;
	uint64_t m_CurBeginUs;
	uint64_t m_CurCpuDoneUs;
	uint64_t m_LastSlowRefreshUs;

	uint32_t m_HistFrameUs[kHistoryLen];
	uint32_t m_HistCpuUs[kHistoryLen];
	uint32_t m_HistGpuUs[kHistoryLen];
	uint32_t m_HistIdx;
	uint32_t m_HistValid;

	float    m_AvgFps;
	float    m_MinFps;
	float    m_AvgFrameMs;
	float    m_AvgCpuMs;
	float    m_AvgGpuMs;
	uint32_t m_CpuLoadPct;

	uint32_t m_ArmMhz;
	uint32_t m_V3dMhz;
	uint32_t m_TempMilliC;
	uint32_t m_FreeRamMiB;

	uint32_t *m_pScratch;
	uint32_t  m_nScratchPixels;
};

#endif

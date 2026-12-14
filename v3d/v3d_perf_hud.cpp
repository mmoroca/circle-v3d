//
// v3d_perf_hud.cpp
//
// Shared tear-free bare-metal performance monitor HUD for Circle V3D demos.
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
#include <v3d/v3d_perf_hud.h>

#include <circle/bcmpropertytags.h>
#include <circle/memory.h>
#include <stdio.h>
#include <string.h>

#define V3D_CLOCK_ID_V3D	5U

CV3DPerfHud::CV3DPerfHud (void)
:	m_pDevice (0),
	m_bEnabled (true),
	m_FrameCount (0ULL),
	m_LastBeginUs (0ULL),
	m_CurBeginUs (0ULL),
	m_CurCpuDoneUs (0ULL),
	m_LastSlowRefreshUs (0ULL),
	m_HistIdx (0U),
	m_HistValid (0U),
	m_AvgFps (0.0f),
	m_MinFps (0.0f),
	m_AvgFrameMs (0.0f),
	m_AvgCpuMs (0.0f),
	m_AvgGpuMs (0.0f),
	m_CpuLoadPct (0U),
	m_ArmMhz (0U),
	m_V3dMhz (0U),
	m_TempMilliC (0U),
	m_FreeRamMiB (0U),
	m_pScratch (0),
	m_nScratchPixels (0U)
{
	memset (m_HistFrameUs, 0, sizeof (m_HistFrameUs));
	memset (m_HistCpuUs, 0, sizeof (m_HistCpuUs));
	memset (m_HistGpuUs, 0, sizeof (m_HistGpuUs));
}

CV3DPerfHud::~CV3DPerfHud (void)
{
	delete[] m_pScratch;
	m_pScratch = 0;
	m_nScratchPixels = 0U;
}

void CV3DPerfHud::BindDevice (const CV3DDevice *pDevice)
{
	m_pDevice = pDevice;
	if (m_pDevice != 0)
	{
		m_V3dMhz = m_pDevice->GetHardwareInfo ().nClockRateHz / 1000000U;
	}
}

void CV3DPerfHud::BeginFrame (uint64_t nowUs)
{
	if (m_LastBeginUs != 0ULL && nowUs > m_LastBeginUs)
	{
		const uint64_t deltaUs = nowUs - m_LastBeginUs;
		const uint32_t clamped = (deltaUs > 5000000ULL) ? 5000000U : (uint32_t) deltaUs;
		m_HistFrameUs[m_HistIdx] = clamped;
	}
	else
	{
		m_HistFrameUs[m_HistIdx] = 16667U;
	}

	m_LastBeginUs  = nowUs;
	m_CurBeginUs   = nowUs;
	m_CurCpuDoneUs = nowUs;

	if (m_LastSlowRefreshUs == 0ULL || (nowUs - m_LastSlowRefreshUs) >= 1000000ULL)
	{
		RefreshSlowTelemetry (nowUs);
	}
}

void CV3DPerfHud::MarkCpuDone (uint64_t nowUs)
{
	m_CurCpuDoneUs = nowUs;
}

void CV3DPerfHud::EndFrame (uint64_t nowUs, uint64_t gpuWaitUs)
{
	uint64_t cpuUs = 0ULL;
	if (m_CurCpuDoneUs > m_CurBeginUs)
	{
		cpuUs = m_CurCpuDoneUs - m_CurBeginUs;
	}
	else if (nowUs > m_CurBeginUs)
	{
		const uint64_t totalUs = nowUs - m_CurBeginUs;
		cpuUs = (totalUs > gpuWaitUs) ? (totalUs - gpuWaitUs) : 0ULL;
	}

	m_HistCpuUs[m_HistIdx] = (cpuUs > 5000000ULL) ? 5000000U : (uint32_t) cpuUs;
	m_HistGpuUs[m_HistIdx] = (gpuWaitUs > 5000000ULL) ? 5000000U : (uint32_t) gpuWaitUs;

	m_HistIdx = (m_HistIdx + 1U) % kHistoryLen;
	if (m_HistValid < kHistoryLen)
	{
		++m_HistValid;
	}
	++m_FrameCount;

	uint64_t sumFrame = 0ULL;
	uint64_t sumCpu   = 0ULL;
	uint64_t sumGpu   = 0ULL;
	uint32_t maxFrame = 1U;

	for (uint32_t i = 0U; i < m_HistValid; ++i)
	{
		const uint32_t f = m_HistFrameUs[i];
		sumFrame += f;
		sumCpu   += m_HistCpuUs[i];
		sumGpu   += m_HistGpuUs[i];
		if (f > maxFrame)
		{
			maxFrame = f;
		}
	}

	if (m_HistValid > 0U && sumFrame > 0ULL)
	{
		const float invN = 1.0f / (float) m_HistValid;
		const float avgFrameUs = (float) sumFrame * invN;
		m_AvgFrameMs = avgFrameUs * 0.001f;
		m_AvgCpuMs   = (float) sumCpu * invN * 0.001f;
		m_AvgGpuMs   = (float) sumGpu * invN * 0.001f;
		m_AvgFps     = (avgFrameUs > 1.0f) ? (1000000.0f / avgFrameUs) : 0.0f;
		m_MinFps     = (maxFrame > 1U) ? (1000000.0f / (float) maxFrame) : 0.0f;

		const uint64_t activeUs = sumCpu + sumGpu;
		uint64_t pct = (activeUs * 100ULL) / sumFrame;
		if (pct > 100ULL)
		{
			pct = 100ULL;
		}
		m_CpuLoadPct = (uint32_t) pct;
	}
}

void CV3DPerfHud::RefreshSlowTelemetry (uint64_t nowUs)
{
	m_LastSlowRefreshUs = nowUs;

	CMemorySystem *pMem = CMemorySystem::Get ();
	if (pMem != 0)
	{
		m_FreeRamMiB = (uint32_t) (pMem->GetHeapFreeSpace (HEAP_ANY) / (1024U * 1024U));
	}

	CBcmPropertyTags Tags;

	TPropertyTagClockRate ArmClk;
	memset (&ArmClk, 0, sizeof (ArmClk));
	ArmClk.nClockId = CLOCK_ID_ARM;
	if (Tags.GetTag (PROPTAG_GET_CLOCK_RATE_MEASURED, &ArmClk, sizeof (ArmClk), 4) && ArmClk.nRate > 0U)
	{
		m_ArmMhz = ArmClk.nRate / 1000000U;
	}
	else
	{
		memset (&ArmClk, 0, sizeof (ArmClk));
		ArmClk.nClockId = CLOCK_ID_ARM;
		if (Tags.GetTag (PROPTAG_GET_CLOCK_RATE, &ArmClk, sizeof (ArmClk), 4) && ArmClk.nRate > 0U)
		{
			m_ArmMhz = ArmClk.nRate / 1000000U;
		}
	}

	TPropertyTagClockRate V3dClk;
	memset (&V3dClk, 0, sizeof (V3dClk));
	V3dClk.nClockId = V3D_CLOCK_ID_V3D;
	if (Tags.GetTag (PROPTAG_GET_CLOCK_RATE, &V3dClk, sizeof (V3dClk), 4) && V3dClk.nRate > 0U)
	{
		m_V3dMhz = V3dClk.nRate / 1000000U;
	}
	else if (m_pDevice != 0)
	{
		m_V3dMhz = m_pDevice->GetHardwareInfo ().nClockRateHz / 1000000U;
	}

	TPropertyTagTemperature Temp;
	memset (&Temp, 0, sizeof (Temp));
	Temp.nTemperatureId = TEMPERATURE_ID;
	if (Tags.GetTag (PROPTAG_GET_TEMPERATURE, &Temp, sizeof (Temp), 4))
	{
		m_TempMilliC = Temp.nValue;
	}
}

void CV3DPerfHud::DrawText (uint8_t *pBuf, uint32_t width, uint32_t height, uint32_t pitch,
			    uint32_t x0, uint32_t y0, const char *pText,
			    uint32_t fgBgra, uint32_t bgBgra) const
{
	if (pBuf == 0 || pText == 0)
	{
		return;
	}

	const uint32_t cw = m_Font.GetCharWidth ();
	const uint32_t ch = m_Font.GetCharHeight ();
	uint32_t cx = x0;

	for (const char *p = pText; *p != '\0'; ++p)
	{
		if (cx + cw > width)
		{
			break;
		}
		for (uint32_t y = 0U; y < ch && (y0 + y) < height; ++y)
		{
			const CCharGenerator::TPixelLine line = m_Font.GetPixelLine (*p, y);
			uint32_t *pRow = (uint32_t *) (pBuf + (size_t) (y0 + y) * pitch) + cx;
			for (uint32_t x = 0U; x < cw; ++x)
			{
				pRow[x] = m_Font.GetPixel (x, line) ? fgBgra : bgBgra;
			}
		}
		cx += cw;
	}
}

void CV3DPerfHud::DrawSparkline (uint8_t *pBuf, uint32_t width, uint32_t height, uint32_t pitch,
				 uint32_t x0, uint32_t y0, uint32_t graphW, uint32_t graphH) const
{
	if (x0 + graphW > width || y0 + graphH > height || graphH < 8U)
	{
		return;
	}

	const uint32_t bgCol   = 0xFF090E18U;
	const uint32_t gridCol = 0xFF283A56U;
	const uint32_t ref60Y  = graphH / 2U; // 16.7 ms = half of 33.3 ms scale

	for (uint32_t y = 0U; y < graphH; ++y)
	{
		uint32_t *pRow = (uint32_t *) (pBuf + (size_t) (y0 + y) * pitch) + x0;
		const bool isBorder = (y == 0U || y == graphH - 1U);
		const bool isRef60  = (y == ref60Y);
		for (uint32_t x = 0U; x < graphW; ++x)
		{
			if (isBorder || x == 0U || x == graphW - 1U)
			{
				pRow[x] = gridCol;
			}
			else if (isRef60 && ((x & 3U) < 2U))
			{
				pRow[x] = 0xFF3E5B88U;
			}
			else
			{
				pRow[x] = bgCol;
			}
		}
	}

	const uint32_t innerH = graphH - 2U;
	for (uint32_t i = 0U; i < kHistoryLen; ++i)
	{
		const uint32_t idx = (m_HistIdx + i) % kHistoryLen;
		const uint32_t us  = m_HistFrameUs[idx];
		if (us == 0U)
		{
			continue;
		}

		// Scale 0..33333 us -> 1..innerH pixels
		uint32_t barH = (uint32_t) (((uint64_t) us * innerH) / 33333ULL);
		if (barH < 1U) { barH = 1U; }
		if (barH > innerH) { barH = innerH; }

		uint32_t col = 0xFF3BE078U; // green (<= 17.5 ms)
		if (us > 33500U)
		{
			col = 0xFFFF5252U; // red (> 33.5 ms)
		}
		else if (us > 17500U)
		{
			col = 0xFFFFCA42U; // yellow (17.5..33.5 ms)
		}

		const uint32_t bx = x0 + 1U + i * 2U;
		if (bx + 1U >= x0 + graphW)
		{
			break;
		}
		for (uint32_t py = 0U; py < barH; ++py)
		{
			const uint32_t sy = y0 + graphH - 2U - py;
			uint32_t *pRow = (uint32_t *) (pBuf + (size_t) sy * pitch);
			pRow[bx]     = col;
			pRow[bx + 1U] = col;
		}
	}
}

void CV3DPerfHud::Draw (uint8_t *pBackBuf, uint32_t width, uint32_t height, uint32_t pitch,
			const char *pTitleLine, const char *pExtraLine)
{
	if (!m_bEnabled || pBackBuf == 0 || height < kBarHeight + 4U)
	{
		return;
	}

	const uint32_t bg     = 0xFF0E1420U;
	const uint32_t border = 0xFF2B4C7EU;

	// Circle maps VideoCore framebuffer RAM as Device memory (ATTRINDX_DEVICE),
	// so scattered per-pixel / per-glyph writes directly to pBackBuf stall on
	// every store. Render into a cached RAM scratch bar first, then bulk-copy.
	const uint32_t needPixels = width * kBarHeight;
	if (needPixels > m_nScratchPixels && width <= 4096U)
	{
		delete[] m_pScratch;
		m_pScratch = new uint32_t[needPixels];
		m_nScratchPixels = (m_pScratch != 0) ? needPixels : 0U;
	}

	uint8_t *pTarget      = (m_pScratch != 0) ? (uint8_t *) m_pScratch : pBackBuf;
	const uint32_t tPitch = (m_pScratch != 0) ? (width * 4U) : pitch;

	for (uint32_t y = 0U; y < kBarHeight; ++y)
	{
		uint32_t *pRow = (uint32_t *) (pTarget + (size_t) y * tPitch);
		const uint32_t col = (y == kBarHeight - 1U) ? border : bg;
		for (uint32_t x = 0U; x < width; ++x)
		{
			pRow[x] = col;
		}
	}

	const uint32_t faults = (m_pDevice != 0) ? m_pDevice->GetMmuFaultCount () : 0U;
	const uint32_t tempWhole = m_TempMilliC / 1000U;
	const uint32_t tempTenth = (m_TempMilliC % 1000U) / 100U;

	char line2[160];
	snprintf (line2, sizeof (line2),
		  "FPS %.1f (min %.1f) | Frame %.2f ms (CPU %.2f ms, GPU %.2f ms) | Load %u%%",
		  (double) m_AvgFps, (double) m_MinFps,
		  (double) m_AvgFrameMs, (double) m_AvgCpuMs, (double) m_AvgGpuMs,
		  (unsigned) m_CpuLoadPct);

	char line3[160];
	if (m_TempMilliC > 0U)
	{
		snprintf (line3, sizeof (line3),
			  "ARM %u MHz | V3D %u MHz | SoC %u.%uC | RAM %u MiB | Faults %u%s%s",
			  (unsigned) m_ArmMhz, (unsigned) m_V3dMhz,
			  (unsigned) tempWhole, (unsigned) tempTenth,
			  (unsigned) m_FreeRamMiB, (unsigned) faults,
			  (pExtraLine != 0 && pExtraLine[0] != '\0') ? " | " : "",
			  (pExtraLine != 0) ? pExtraLine : "");
	}
	else
	{
		snprintf (line3, sizeof (line3),
			  "ARM %u MHz | V3D %u MHz | SoC --C | RAM %u MiB | Faults %u%s%s",
			  (unsigned) m_ArmMhz, (unsigned) m_V3dMhz,
			  (unsigned) m_FreeRamMiB, (unsigned) faults,
			  (pExtraLine != 0 && pExtraLine[0] != '\0') ? " | " : "",
			  (pExtraLine != 0) ? pExtraLine : "");
	}

	const bool showGraph = (width >= 760U);
	const uint32_t textLimitW = showGraph ? (width - 144U) : width;

	DrawText (pTarget, textLimitW, kBarHeight, tPitch, 10U,  4U, pTitleLine, 0xFF9CE8FFU, bg);
	DrawText (pTarget, textLimitW, kBarHeight, tPitch, 10U, 21U, line2,      0xFFF2F6FCU, bg);
	DrawText (pTarget, textLimitW, kBarHeight, tPitch, 10U, 38U, line3,      0xFFB6C6DCU, bg);

	if (showGraph)
	{
		DrawSparkline (pTarget, width, kBarHeight, tPitch, width - 138U, 6U, 130U, 46U);
	}

	if (m_pScratch != 0)
	{
		const size_t rowBytes = (size_t) width * 4U;
		if (pitch == rowBytes)
		{
			memcpy (pBackBuf, m_pScratch, rowBytes * kBarHeight);
		}
		else
		{
			for (uint32_t y = 0U; y < kBarHeight; ++y)
			{
				memcpy (pBackBuf + (size_t) y * pitch,
					pTarget + (size_t) y * rowBytes, rowBytes);
			}
		}
	}
}

void CV3DPerfHud::FormatSummary (char *pBuf, size_t bufSize) const
{
	const uint32_t faults = (m_pDevice != 0) ? m_pDevice->GetMmuFaultCount () : 0U;
	snprintf (pBuf, bufSize,
		  "frames=%llu fps=%.1f min_fps=%.1f frame_ms=%.2f cpu_ms=%.2f gpu_ms=%.2f "
		  "load=%u%% arm=%uMHz v3d=%uMHz temp=%.1fC free=%uMiB faults=%u",
		  (unsigned long long) m_FrameCount,
		  (double) m_AvgFps, (double) m_MinFps,
		  (double) m_AvgFrameMs, (double) m_AvgCpuMs, (double) m_AvgGpuMs,
		  (unsigned) m_CpuLoadPct, (unsigned) m_ArmMhz, (unsigned) m_V3dMhz,
		  (double) m_TempMilliC * 0.001, (unsigned) m_FreeRamMiB, (unsigned) faults);
}

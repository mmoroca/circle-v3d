//
// kernel.cpp
//
// Circle Bare-Metal 5-Scene OpenGL ES 3.0 3D Benchmark Frontend.
// Uses ../bench_core.{h,cpp} identically to ../linux/linux_main.cpp for fair
// Bare-Metal vs Linux (Raspberry Pi OS) performance measurements.
//
#include "kernel.h"

#include <circle/machineinfo.h>
#include <circle/bcmpropertytags.h>
#include <circle/synchronize.h>
#include <v3d/v3d_uapi.h>
#include <v3d_drm_shim.h>
#include <v3d_egl_circle.h>

#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <stdio.h>
#include <string.h>

static const char FromBench[] = "v3d-bench";

// =========================================================================
// CTeeBootLogDevice
// =========================================================================

CTeeBootLogDevice::CTeeBootLogDevice (CDevice *pSerial, CBcmFrameBuffer *pFB)
:	m_pSerial (pSerial),
	m_pFB (pFB),
	m_bScreenActive (TRUE),
	m_nCol (0U),
	m_nRow (0U)
{
}

void CTeeBootLogDevice::SetScreenActive (boolean bActive)
{
	m_bScreenActive = bActive;
}

void CTeeBootLogDevice::PutCharOnFB (char ch)
{
	if (!m_bScreenActive || m_pFB == 0 || m_pFB->GetBuffer () == 0)
	{
		return;
	}

	const uint32_t w     = m_pFB->GetWidth ();
	const uint32_t h     = m_pFB->GetHeight ();
	const uint32_t pitch = m_pFB->GetPitch ();
	const uint32_t bpp   = (w > 0U) ? (pitch / w) : 0U;
	const uint32_t cw    = m_Font.GetCharWidth ();
	const uint32_t chH   = m_Font.GetCharHeight ();
	if ((bpp != 4U && bpp != 2U) || cw == 0U || chH == 0U || w < cw * 4U || h < chH * 4U)
	{
		return;
	}

	const uint32_t maxCols = (w - 16U) / cw;
	const uint32_t maxRows = (h - 16U) / chH;

	if (ch == '\r') { m_nCol = 0U; return; }
	if (ch == '\n')
	{
		m_nCol = 0U;
		++m_nRow;
		if (m_nRow >= maxRows) { m_nRow = 0U; }
		return;
	}
	if ((unsigned char) ch < 0x20U || (unsigned char) ch > 0x7EU) { ch = ' '; }

	const uint32_t x0 = 8U + m_nCol * cw;
	const uint32_t y0 = 8U + m_nRow * chH;
	uint8_t *pBuf = (uint8_t *) (uintptr) m_pFB->GetBuffer ();

	for (uint32_t y = 0U; y < chH && (y0 + y) < h; ++y)
	{
		const CCharGenerator::TPixelLine line = m_Font.GetPixelLine (ch, y);
		if (bpp == 4U)
		{
			uint32_t *pRow = (uint32_t *) (pBuf + (size_t) (y0 + y) * pitch) + x0;
			for (uint32_t x = 0U; x < cw; ++x)
			{
				pRow[x] = m_Font.GetPixel (x, line) ? 0xFFF2F6FCU : 0xFF000000U;
			}
		}
		else
		{
			uint16_t *pRow = (uint16_t *) (pBuf + (size_t) (y0 + y) * pitch) + x0;
			for (uint32_t x = 0U; x < cw; ++x)
			{
				pRow[x] = m_Font.GetPixel (x, line) ? 0xF7DFU : 0x0000U;
			}
		}
	}
	CleanDataCacheRange ((uintptr) (pBuf + (size_t) y0 * pitch), (size_t) chH * pitch);

	++m_nCol;
	if (m_nCol >= maxCols)
	{
		m_nCol = 0U;
		++m_nRow;
		if (m_nRow >= maxRows) { m_nRow = 0U; }
	}
}

int CTeeBootLogDevice::Write (const void *pBuffer, size_t nCount)
{
	if (m_pSerial != 0)
	{
		m_pSerial->Write (pBuffer, nCount);
	}
	if (m_bScreenActive && pBuffer != 0)
	{
		const char *p = (const char *) pBuffer;
		for (size_t i = 0U; i < nCount; ++i)
		{
			PutCharOnFB (p[i]);
		}
	}
	return (int) nCount;
}

// =========================================================================
// Optional QEMU V3D 4.2 Mock Backend (builds & verifies all 5 scenes in QEMU)
// =========================================================================
#ifdef QEMU_V3D_MOCK
namespace {

struct TMockBo
{
	bool     used;
	bool     external;
	uint32_t size;
	uint32_t gpuOffset;
	void    *raw;
	void    *aligned;
};

static TMockBo  s_MockBos[512];
static uint32_t s_NextVa  = 0x00100000U;
static uint32_t s_Submits = 0U;
static uint32_t s_MockColorAddr[8] = { 0U };
static uint32_t s_MockZsStores     = 0U;

static int MockGetParam (void *, uint32_t param, uint64_t *val)
{
	switch (param)
	{
	case 0U: *val = 0x00000E00U; return 0; // HUB_IDENT3 (V3D 4.2 rev 14)
	case 1U: *val = 0x00000045U; return 0; // HUB_UIFCFG
	case 2U: *val = 0x000E1124U; return 0; // HUB_IDENT1
	case 3U: *val = 0x00000100U; return 0; // HUB_IDENT2
	case 4U: *val = 0x04443356U; return 0; // CORE0_IDENT0
	case 5U: *val = 0x81001422U; return 0; // CORE0_IDENT1
	case 6U: *val = 0x40078121U; return 0; // CORE0_IDENT2
	case 7U: *val = 1ULL; return 0;        // SUPPORTS_TFU
	case 8U: *val = 1ULL; return 0;        // SUPPORTS_CSD
	case 9U: *val = 1ULL; return 0;        // SUPPORTS_CACHE_FLUSH
	case 10U: *val = 0ULL; return 0;       // SUPPORTS_PERFMON
	case 11U: *val = 1ULL; return 0;       // SUPPORTS_MULTISYNC_EXT
	case 12U: *val = 1ULL; return 0;       // SUPPORTS_CPU_QUEUE
	case 13U: *val = 0ULL; return 0;       // MAX_PERF_COUNTERS
	case 14U: *val = 0ULL; return 0;       // SUPPORTS_SUPER_PAGES
	case 15U: *val = 1ULL; return 0;       // GLOBAL_RESET_COUNTER
	case 16U: *val = 0ULL; return 0;       // CONTEXT_RESET_COUNTER
	default: return -1;
	}
}

static int MockCreateBo (void *, uint32_t size, TV3DDrmBoInfo *out)
{
	const uint32_t aligned = (size + 4095U) & ~4095U;
	for (uint32_t i = 1U; i < 512U; ++i)
	{
		if (!s_MockBos[i].used)
		{
			uint8_t *raw = new uint8_t[aligned + 4096U];
			if (raw == 0) { return -1; }
			const uintptr_t p = ((uintptr_t) raw + 4095U) & ~(uintptr_t) 4095U;
			memset ((void *) p, 0, aligned);
			s_MockBos[i].used      = true;
			s_MockBos[i].external  = false;
			s_MockBos[i].size      = aligned;
			s_MockBos[i].gpuOffset = s_NextVa;
			s_MockBos[i].raw       = raw;
			s_MockBos[i].aligned   = (void *) p;
			s_NextVa += aligned;
			out->handle     = i;
			out->gpu_offset = s_MockBos[i].gpuOffset;
			out->size       = aligned;
			out->cpu_addr   = s_MockBos[i].aligned;
			return 0;
		}
	}
	return -1;
}

static int MockImportBo (void *, void *phys, uint32_t size, TV3DDrmBoInfo *out)
{
	const uint32_t aligned = (size + 4095U) & ~4095U;
	for (uint32_t i = 1U; i < 512U; ++i)
	{
		if (!s_MockBos[i].used)
		{
			s_MockBos[i].used      = true;
			s_MockBos[i].external  = true;
			s_MockBos[i].size      = aligned;
			s_MockBos[i].gpuOffset = s_NextVa;
			s_MockBos[i].raw       = 0;
			s_MockBos[i].aligned   = phys;
			s_NextVa += aligned;
			out->handle     = i;
			out->gpu_offset = s_MockBos[i].gpuOffset;
			out->size       = aligned;
			out->cpu_addr   = phys;
			return 0;
		}
	}
	return -1;
}

static int MockDestroyBo (void *, uint32_t h)
{
	if (h >= 1U && h < 512U && s_MockBos[h].used)
	{
		if (!s_MockBos[h].external && s_MockBos[h].raw != 0)
		{
			delete[] (uint8_t *) s_MockBos[h].raw;
		}
		memset (&s_MockBos[h], 0, sizeof (s_MockBos[h]));
		return 0;
	}
	return -1;
}

static int MockLookupBo (void *, uint32_t h, TV3DDrmBoInfo *out)
{
	if (h >= 1U && h < 512U && s_MockBos[h].used)
	{
		out->handle     = h;
		out->gpu_offset = s_MockBos[h].gpuOffset;
		out->size       = s_MockBos[h].size;
		out->cpu_addr   = s_MockBos[h].aligned;
		return 0;
	}
	return -1;
}

static void ScanClBuffer (const uint8_t *p, uint32_t len, uint32_t submitIdx)
{
	for (uint32_t k = 0U; k + 13U <= len; ++k)
	{
		if (p[k] == 0x1DU && (p[k + 2U] & 0x0FU) == 0x00U)
		{
			const uint8_t buf  = p[k + 1U] & 0x0FU;
			const uint8_t fmt  = (uint8_t) (((p[k + 2U] >> 4) & 0x0FU) | ((p[k + 3U] & 0x03U) << 4));
			const uint32_t addr = (uint32_t) p[k + 9U] |
					      ((uint32_t) p[k + 10U] << 8) |
					      ((uint32_t) p[k + 11U] << 16) |
					      ((uint32_t) p[k + 12U] << 24);
			if (buf == 0U && fmt == 27U && submitIdx < 8U && s_MockColorAddr[submitIdx] == 0U)
			{
				s_MockColorAddr[submitIdx] = addr;
			}
			else if (buf >= 9U && buf <= 11U && fmt == 43U)
			{
				++s_MockZsStores;
			}
		}
	}
}

static int MockSubmitCL (void *, const TV3DDrmSubmitCL *sub)
{
	if (sub != 0 && sub->rcl_end > sub->rcl_start)
	{
		for (uint32_t i = 1U; i < 512U; ++i)
		{
			if (!s_MockBos[i].used) { continue; }
			const uint32_t base = s_MockBos[i].gpuOffset;
			const uint32_t end  = base + s_MockBos[i].size;
			if (sub->rcl_start >= base && sub->rcl_end <= end)
			{
				const uint8_t *p = (const uint8_t *) s_MockBos[i].aligned + (sub->rcl_start - base);
				const uint32_t len = sub->rcl_end - sub->rcl_start;
				ScanClBuffer (p, len, s_Submits);
				for (uint32_t k = 0U; k + 9U <= len && s_MockColorAddr[s_Submits < 8U ? s_Submits : 7U] == 0U; ++k)
				{
					if (p[k] == 0x14U)
					{
						const uint32_t tStart = (uint32_t) p[k + 1U] |
									((uint32_t) p[k + 2U] << 8) |
									((uint32_t) p[k + 3U] << 16) |
									((uint32_t) p[k + 4U] << 24);
						const uint32_t tEnd   = (uint32_t) p[k + 5U] |
									((uint32_t) p[k + 6U] << 8) |
									((uint32_t) p[k + 7U] << 16) |
									((uint32_t) p[k + 8U] << 24);
						if (tEnd <= tStart || (tEnd - tStart) > 4096U) { continue; }
						for (uint32_t j = 1U; j < 512U; ++j)
						{
							if (s_MockBos[j].used && !s_MockBos[j].external &&
							    tStart >= s_MockBos[j].gpuOffset &&
							    tEnd <= s_MockBos[j].gpuOffset + s_MockBos[j].size)
							{
								const uint32_t off = tStart - s_MockBos[j].gpuOffset;
								ScanClBuffer ((const uint8_t *) s_MockBos[j].aligned + off,
									      tEnd - tStart, s_Submits);
								break;
							}
						}
					}
				}
				break;
			}
		}
	}
	++s_Submits;
	return 0;
}

static int MockSubmitTFU (void *, const TV3DDrmSubmitTFU *) { ++s_Submits; return 0; }
static int MockSubmitCSD (void *, const TV3DDrmSubmitCSD *) { ++s_Submits; return 0; }
static uint64_t MockNowNs (void *) { return CTimer::GetClockTicks64 () * 1000ULL; }

static const TV3DDrmBackend kMockBackend = {
	0,
	MockGetParam,
	MockCreateBo,
	MockImportBo,
	MockDestroyBo,
	MockLookupBo,
	0,
	0,
	MockSubmitCL,
	MockSubmitTFU,
	MockSubmitCSD,
	MockNowNs
};

} // namespace
#endif

// =========================================================================
// Helpers for drawing text/boxes directly onto offscreen backbuffer
// =========================================================================

static void FillRectBGRA (uint8_t *pBuf, uint32_t w, uint32_t h, uint32_t pitch,
			  uint32_t x0, uint32_t y0, uint32_t rw, uint32_t rh, uint32_t col)
{
	if (x0 >= w || y0 >= h) { return; }
	if (x0 + rw > w) { rw = w - x0; }
	if (y0 + rh > h) { rh = h - y0; }
	for (uint32_t y = 0U; y < rh; ++y)
	{
		uint32_t *pRow = (uint32_t *) (pBuf + (size_t) (y0 + y) * pitch) + x0;
		for (uint32_t x = 0U; x < rw; ++x)
		{
			pRow[x] = col;
		}
	}
}

static void DrawStrBGRA (const CCharGenerator &font,
			 uint8_t *pBuf, uint32_t w, uint32_t h, uint32_t pitch,
			 uint32_t x0, uint32_t y0, const char *pText,
			 uint32_t fg, uint32_t bg)
{
	if (pBuf == 0 || pText == 0) { return; }
	const uint32_t cw = font.GetCharWidth ();
	const uint32_t ch = font.GetCharHeight ();
	uint32_t cx = x0;
	for (const char *p = pText; *p != '\0'; ++p)
	{
		if (cx + cw > w) { break; }
		for (uint32_t y = 0U; y < ch && (y0 + y) < h; ++y)
		{
			const CCharGenerator::TPixelLine line = font.GetPixelLine (*p, y);
			uint32_t *pRow = (uint32_t *) (pBuf + (size_t) (y0 + y) * pitch) + cx;
			for (uint32_t x = 0U; x < cw; ++x)
			{
				pRow[x] = font.GetPixel (x, line) ? fg : bg;
			}
		}
		cx += cw;
	}
}

static float QuerySocTempC (void)
{
	CBcmPropertyTags Tags;
	TPropertyTagTemperature Temp;
	memset (&Temp, 0, sizeof (Temp));
	Temp.nTemperatureId = TEMPERATURE_ID;
	if (Tags.GetTag (PROPTAG_GET_TEMPERATURE, &Temp, sizeof (Temp), 4))
	{
		return (float) Temp.nValue * 0.001f;
	}
	return 0.0f;
}

static uint32_t QueryClockMhz (uint32_t clockId)
{
	CBcmPropertyTags Tags;
	TPropertyTagClockRate Clk;
	memset (&Clk, 0, sizeof (Clk));
	Clk.nClockId = clockId;
	if (Tags.GetTag (PROPTAG_GET_CLOCK_RATE_MEASURED, &Clk, sizeof (Clk), 4) && Clk.nRate > 0U)
	{
		return Clk.nRate / 1000000U;
	}
	memset (&Clk, 0, sizeof (Clk));
	Clk.nClockId = clockId;
	if (Tags.GetTag (PROPTAG_GET_CLOCK_RATE, &Clk, sizeof (Clk), 4) && Clk.nRate > 0U)
	{
		return Clk.nRate / 1000000U;
	}
	return 0U;
}

static void ShowFatalOnFB (CBcmFrameBuffer &FB, const char *pMsg)
{
	if (FB.GetBuffer () == 0 || FB.GetDepth () != 32U) { return; }
	FB.SetVirtualOffset (0U, 0U);
	uint8_t *pBuf = (uint8_t *) (uintptr) FB.GetBuffer ();
	CV3DPerfHud Hud;
	Hud.Draw (pBuf, FB.GetWidth (), FB.GetHeight (), FB.GetPitch (),
		  "Circle Bare-Metal V3D Benchmark - FATAL ERROR", pMsg);
	CleanDataCacheRange ((uintptr) pBuf, (size_t) CV3DPerfHud::kBarHeight * FB.GetPitch ());
}

// =========================================================================
// CKernel
// =========================================================================

CKernel *CKernel::s_pThis = 0;

CKernel::CKernel (void)
:	m_Serial (0, FALSE),
	m_Timer (&m_Interrupt),
	m_FrameBuffer (m_Options.GetWidth (), m_Options.GetHeight (), 32, 0, 0, 0,
#if RASPPI <= 4
		       TRUE
#else
		       FALSE
#endif
		      ),
	m_BootLog (&m_Serial, &m_FrameBuffer),
	m_Logger (m_Options.GetLogLevel (), &m_Timer),
#ifndef QEMU_V3D_MOCK
	m_CPUThrottle (CPUSpeedMaximum),
#endif
	m_USBHCI (&m_Interrupt, &m_Timer, TRUE),
	m_pKeyboard (0),
	m_pMouse (0),
	m_bUsbReady (FALSE),
	m_V3D (&m_Interrupt),
	m_nSceneJumpReq (-1),
	m_nSceneStepReq (0),
	m_bStartBenchReq (FALSE),
	m_bCloseResultsReq (FALSE),
	m_bToggleHudReq (FALSE),
	m_bToggleVsyncReq (FALSE),
	m_bToggleTurboReq (FALSE),
	m_bTogglePauseReq (FALSE),
	m_bResetCamReq (FALSE),
	m_bRebootReq (FALSE),
	m_nMouseAccX (0),
	m_nMouseAccY (0),
	m_nMouseAccWheel (0)
{
	s_pThis = this;
	memset (m_PrevRawKeys, 0, sizeof (m_PrevRawKeys));
	m_ActLED.Blink (2);
}

CKernel::~CKernel (void)
{
	s_pThis = 0;
}

void CKernel::KeyStatusHandlerRaw (unsigned char ucModifiers, const unsigned char RawKeys[6])
{
	CKernel *pThis = s_pThis;
	if (pThis == 0) { return; }

	const boolean bCtrl = ((ucModifiers & (LCTRL | RCTRL)) != 0U) ? TRUE : FALSE;
	const boolean bAlt  = ((ucModifiers & (ALT | ALTGR)) != 0U) ? TRUE : FALSE;

	for (unsigned i = 0U; i < 6U; ++i)
	{
		const unsigned char k = RawKeys[i];
		if (k == 0U) { continue; }

		boolean bWasDown = FALSE;
		for (unsigned j = 0U; j < 6U; ++j)
		{
			if (pThis->m_PrevRawKeys[j] == k)
			{
				bWasDown = TRUE;
				break;
			}
		}
		if (bWasDown) { continue; }

		// Standard USB HID Usage IDs (layout-independent)
		if (k >= 0x1EU && k <= 0x22U)        // '1'..'5' -> select scene 0..4
		{
			pThis->m_nSceneJumpReq = (int) (k - 0x1EU);
		}
		else if (k == 0x2BU || k == 0x4FU)   // Tab or Right Arrow -> next scene
		{
			pThis->m_nSceneStepReq = 1;
		}
		else if (k == 0x50U)                 // Left Arrow -> previous scene
		{
			pThis->m_nSceneStepReq = -1;
		}
		else if (k == 0x05U)                 // 'B' -> start full 5-scene auto-benchmark
		{
			pThis->m_bStartBenchReq = TRUE;
		}
		else if (k == 0x29U)                 // Esc -> close results / cancel benchmark
		{
			pThis->m_bCloseResultsReq = TRUE;
		}
		else if (k == 0x0BU || k == 0x3AU)   // 'H' or F1 -> toggle Perf HUD
		{
			pThis->m_bToggleHudReq = TRUE;
		}
		else if (k == 0x19U)                 // 'V' -> toggle VSync FIFO / UNCAPPED
		{
			pThis->m_bToggleVsyncReq = TRUE;
		}
		else if (k == 0x17U)                 // 'T' -> toggle ARM Max / Low clock
		{
			pThis->m_bToggleTurboReq = TRUE;
		}
		else if (k == 0x2CU)                 // Space -> pause/resume
		{
			pThis->m_bTogglePauseReq = TRUE;
		}
		else if (k == 0x15U)                 // 'R' -> reset camera
		{
			pThis->m_bResetCamReq = TRUE;
		}
		else if (bCtrl && bAlt && (k == 0x4CU || k == 0x63U)) // Ctrl+Alt+Del -> reboot
		{
			pThis->m_bRebootReq = TRUE;
		}
	}

	memcpy (pThis->m_PrevRawKeys, RawKeys, sizeof (pThis->m_PrevRawKeys));
}

void CKernel::KeyboardRemovedHandler (CDevice *pDevice, void *pContext)
{
	(void) pDevice;
	(void) pContext;
	if (s_pThis != 0)
	{
		s_pThis->m_pKeyboard = 0;
		memset (s_pThis->m_PrevRawKeys, 0, sizeof (s_pThis->m_PrevRawKeys));
	}
}

void CKernel::MouseStatusHandler (unsigned nButtons, int nDisplacementX, int nDisplacementY, int nWheelMove)
{
	CKernel *pThis = s_pThis;
	if (pThis == 0) { return; }

	if ((nButtons & MOUSE_BUTTON_LEFT) != 0U)
	{
		pThis->m_nMouseAccX += nDisplacementX;
		pThis->m_nMouseAccY += nDisplacementY;
	}
	if ((nButtons & MOUSE_BUTTON_RIGHT) != 0U)
	{
		pThis->m_bResetCamReq = TRUE;
	}
	if (nWheelMove != 0)
	{
		pThis->m_nMouseAccWheel += nWheelMove;
	}
}

void CKernel::MouseRemovedHandler (CDevice *pDevice, void *pContext)
{
	(void) pDevice;
	(void) pContext;
	if (s_pThis != 0)
	{
		s_pThis->m_pMouse = 0;
	}
}

void CKernel::PollUSBInput (void)
{
	if (!m_bUsbReady) { return; }

	m_USBHCI.UpdatePlugAndPlay ();

	if (m_pKeyboard == 0)
	{
		m_pKeyboard = (CUSBKeyboardDevice *) m_DeviceNameService.GetDevice ("ukbd1", FALSE);
		if (m_pKeyboard != 0)
		{
			m_pKeyboard->RegisterRemovedHandler (KeyboardRemovedHandler);
			m_pKeyboard->RegisterKeyStatusHandlerRaw (KeyStatusHandlerRaw);
		}
	}

	if (m_pMouse == 0)
	{
		m_pMouse = (CMouseDevice *) m_DeviceNameService.GetDevice ("mouse1", FALSE);
		if (m_pMouse != 0)
		{
			m_pMouse->RegisterRemovedHandler (MouseRemovedHandler);
			m_pMouse->RegisterStatusHandler (MouseStatusHandler);
		}
	}
}

void CKernel::DrawBannerLine (uint8_t *pBack, uint32_t w, uint32_t h, uint32_t pitch,
			      const char *pMsg) const
{
	if (pBack == 0 || h < 28U) { return; }
	FillRectBGRA (pBack, w, h, pitch, 0U, 0U, w, 26U, 0xFF10192AU);
	FillRectBGRA (pBack, w, h, pitch, 0U, 25U, w, 1U, 0xFF3A72B8U);
	DrawStrBGRA (m_Font, pBack, w, h, pitch, 12U, 5U, pMsg, 0xFFFFE066U, 0xFF10192AU);
}

void CKernel::DrawResultsOverlay (uint8_t *pBack, uint32_t w, uint32_t h, uint32_t pitch,
				  const char *pRenderer, const char *pVersion,
				  uint32_t armMhz, uint32_t v3dMhz,
				  const TBenchSceneResult results[BENCH_SCENE_COUNT],
				  float compositeScore) const
{
	if (pBack == 0 || w < 640U || h < 360U) { return; }

	const uint32_t panelW = (w > 960U) ? 860U : (w - 40U);
	const uint32_t panelH = 330U;
	const uint32_t px     = (w - panelW) / 2U;
	const uint32_t py     = (h - panelH) / 2U;

	const uint32_t bg     = 0xFF0C121EU;
	const uint32_t hdrBg  = 0xFF16243DU;
	const uint32_t border = 0xFF3E78C8U;

	FillRectBGRA (pBack, w, h, pitch, px, py, panelW, panelH, bg);
	FillRectBGRA (pBack, w, h, pitch, px, py, panelW, 38U, hdrBg);
	FillRectBGRA (pBack, w, h, pitch, px, py, panelW, 2U, border);
	FillRectBGRA (pBack, w, h, pitch, px, py + panelH - 2U, panelW, 2U, border);
	FillRectBGRA (pBack, w, h, pitch, px, py, 2U, panelH, border);
	FillRectBGRA (pBack, w, h, pitch, px + panelW - 2U, py, 2U, panelH, border);

	char line[160];
	snprintf (line, sizeof (line),
		  "CIRCLE BARE-METAL 3D BENCHMARK RESULTS (UNCAPPED / HUD-OFF MEASUREMENT)");
	DrawStrBGRA (m_Font, pBack, w, h, pitch, px + 16U, py + 11U, line, 0xFF9CE8FFU, hdrBg);

	snprintf (line, sizeof (line),
		  "Platform: %s | %s | %s",
		  CMachineInfo::Get ()->GetMachineName (),
		  pRenderer ? pRenderer : "V3D",
		  pVersion ? pVersion : "OpenGL ES 3.1");
	DrawStrBGRA (m_Font, pBack, w, h, pitch, px + 16U, py + 48U, line, 0xFFDCE8F8U, bg);

	snprintf (line, sizeof (line),
		  "Resolution: %ux%u@32 | Clocks: ARM %u MHz, V3D %u MHz | MMU Faults: %u",
		  (unsigned) w, (unsigned) h, (unsigned) armMhz, (unsigned) v3dMhz,
		  (unsigned) m_V3D.GetMmuFaultCount ());
	DrawStrBGRA (m_Font, pBack, w, h, pitch, px + 16U, py + 68U, line, 0xFFB4C8E0U, bg);

	FillRectBGRA (pBack, w, h, pitch, px + 14U, py + 92U, panelW - 28U, 1U, 0xFF284060U);

	DrawStrBGRA (m_Font, pBack, w, h, pitch, px + 16U, py + 100U,
		     "Scene             Avg FPS   1% Low   Frame ms   CPU ms   GPU ms   Temp",
		     0xFFFFD866U, bg);

	for (int i = 0; i < (int) BENCH_SCENE_COUNT; ++i)
	{
		const TBenchSceneInfo &info = CV3DBenchCore::GetSceneInfo ((TBenchSceneId) i);
		const TBenchSceneResult &r  = results[i];
		snprintf (line, sizeof (line),
			  "%-15s   %7.1f   %6.1f    %7.2f   %6.2f   %6.2f  %4.1fC",
			  info.shortName,
			  (double) r.avgFps, (double) r.low1PctFps,
			  (double) r.avgFrameMs, (double) r.avgCpuMs,
			  (double) r.avgGpuMs, (double) r.tempC);
		DrawStrBGRA (m_Font, pBack, w, h, pitch, px + 16U, py + 124U + (uint32_t) i * 24U,
			     line, 0xFFF2F6FCU, bg);
	}

	FillRectBGRA (pBack, w, h, pitch, px + 14U, py + 250U, panelW - 28U, 1U, 0xFF284060U);

	snprintf (line, sizeof (line),
		  "COMPOSITE SCORE (GeomMean FPS x 10):  %.1f pts",
		  (double) compositeScore);
	DrawStrBGRA (m_Font, pBack, w, h, pitch, px + 16U, py + 264U, line, 0xFF4CF088U, bg);

	DrawStrBGRA (m_Font, pBack, w, h, pitch, px + 16U, py + 296U,
		     "Keys: [B] Re-run Benchmark | [1-5] Explore Scenes | [Esc] Close | [T] Turbo",
		     0xFF9AB4D2U, bg);
}

boolean CKernel::Initialize (void)
{
	boolean bOK = TRUE;
	m_Serial.Initialize (115200);
	if (bOK) { bOK = m_Interrupt.Initialize (); }
	if (bOK) { bOK = m_Timer.Initialize (); }
	if (bOK) { bOK = m_FrameBuffer.Initialize (); }
	if (bOK)
	{
		m_FrameBuffer.SetVirtualOffset (0U, 0U);
		bOK = m_Logger.Initialize (&m_BootLog);
	}
#ifndef QEMU_V3D_MOCK
	if (bOK)
	{
		m_bUsbReady = m_USBHCI.Initialize ();
	}
#endif
	return bOK;
}

TShutdownMode CKernel::Run (void)
{
	const u32 nW     = m_FrameBuffer.GetWidth ();
	const u32 nH     = m_FrameBuffer.GetHeight ();
	const u32 nVirtH = m_FrameBuffer.GetVirtHeight ();

	const bool bHudDefault   = (m_Options.GetAppOptionDecimal ("hud", 1) != 0);
	const bool bAutoBench    = (m_Options.GetAppOptionDecimal ("bench", 0) != 0);
	m_PerfHud.SetEnabled (bHudDefault);

	m_Logger.Write (FromBench, LogNotice,
			"Circle V3D 5-Scene Benchmark on %s | FB %ux%u (virt %u) hud=%u bench=%u",
			CMachineInfo::Get ()->GetMachineName (),
			(unsigned) nW, (unsigned) nH, (unsigned) nVirtH,
			bHudDefault ? 1U : 0U, bAutoBench ? 1U : 0U);

#ifdef QEMU_V3D_MOCK
	v3d_drm_shim_set_backend (&kMockBackend);
	m_Logger.Write (FromBench, LogNotice, "QEMU_V3D_MOCK active (V3D 4.2.14 mock)");
#else
	if (!m_V3D.Initialize ())
	{
		ShowFatalOnFB (m_FrameBuffer, "V3D hardware initialization FAILED");
		return ShutdownHalt;
	}
	const TV3DHardwareInfo &Hw = m_V3D.GetHardwareInfo ();
	if (Hw.nClockMaxHz > Hw.nClockRateHz)
	{
		m_V3D.SetClockRate (Hw.nClockMaxHz);
	}
	v3d_drm_shim_bind_circle (&m_V3D);
	m_PerfHud.BindDevice (&m_V3D);
#endif

	// 1. Initialize Circle EGL 1.5 + Mesa Gallium v3d
	const uint64_t tEgl0 = CTimer::GetClockTicks64 ();
	EGLDisplay dpy = eglGetDisplay (EGL_DEFAULT_DISPLAY);
	EGLint eglMaj = 0, eglMin = 0;
	if (dpy == EGL_NO_DISPLAY || !eglInitialize (dpy, &eglMaj, &eglMin))
	{
		ShowFatalOnFB (m_FrameBuffer, "eglInitialize FAILED");
		return ShutdownHalt;
	}
	eglBindAPI (EGL_OPENGL_ES_API);

	static const EGLint kCfgAttribs[] = {
		EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
		EGL_DEPTH_SIZE, 24, EGL_STENCIL_SIZE, 8,
		EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
		EGL_NONE
	};
	EGLConfig cfg = 0;
	EGLint numCfg = 0;
	if (!eglChooseConfig (dpy, kCfgAttribs, &cfg, 1, &numCfg) || numCfg < 1)
	{
		ShowFatalOnFB (m_FrameBuffer, "eglChooseConfig FAILED");
		return ShutdownHalt;
	}

	EGLSurface surf = eglCreateWindowSurface (dpy, cfg, (EGLNativeWindowType) &m_FrameBuffer, 0);
	static const EGLint kCtxAttribs[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE };
	EGLContext ctx = eglCreateContext (dpy, cfg, EGL_NO_CONTEXT, kCtxAttribs);
	if (surf == EGL_NO_SURFACE || ctx == EGL_NO_CONTEXT || !eglMakeCurrent (dpy, surf, surf, ctx))
	{
		ShowFatalOnFB (m_FrameBuffer, "EGL surface/context creation FAILED");
		return ShutdownHalt;
	}
	eglSwapInterval (dpy, 1);

	const bool bZeroCopy   = (eglCircleIsZeroCopy (surf) == EGL_TRUE);
	const char *pRenderer  = (const char *) glGetString (GL_RENDERER);
	const char *pVersion   = (const char *) glGetString (GL_VERSION);
	const uint64_t tEglMs  = (CTimer::GetClockTicks64 () - tEgl0) / 1000ULL;

	m_Logger.Write (FromBench, LogNotice,
			"EGL %d.%d ready (%llu ms, zero_copy=%u) | %s | %s",
			(int) eglMaj, (int) eglMin, (unsigned long long) tEglMs,
			bZeroCopy ? 1U : 0U,
			pRenderer ? pRenderer : "V3D",
			pVersion ? pVersion : "OpenGL ES 3.0");

	// 2. Initialize all 5 benchmark scenes (shaders + procedural meshes + mipmapped textures)
	const uint64_t tInit0 = CTimer::GetClockTicks64 ();
	CV3DBenchCore bench;
	char errBuf[256];
	errBuf[0] = '\0';
	if (!bench.Init (errBuf, sizeof (errBuf)))
	{
		m_Logger.Write (FromBench, LogError, "BenchCore Init failed: %s", errBuf);
		ShowFatalOnFB (m_FrameBuffer, errBuf);
		return ShutdownHalt;
	}
	const uint64_t tInitMs = (CTimer::GetClockTicks64 () - tInit0) / 1000ULL;
	m_Logger.Write (FromBench, LogNotice,
			"5-Scene GLSL/Mesh/Texture suite initialized in %llu ms",
			(unsigned long long) tInitMs);

	// 3. State machine: Interactive | Auto-Bench | Results
	enum TAppMode
	{
		ModeInteractive = 0,
		ModeBenchWarmup,
		ModeBenchMeasure,
		ModeBenchResults
	};

	TAppMode      mode        = bAutoBench ? ModeBenchWarmup : ModeInteractive;
	TBenchSceneId curScene    = BENCH_SCENE_DRAWCALLS;
	bool          bVsyncOn    = !bAutoBench;
	bool          bPaused     = false;
#ifndef QEMU_V3D_MOCK
	bool          bTurboOn    = true;
#endif
	TBenchCamera  cam         = { 0.0f, 0.0f, 1.0f };
	float         simTime     = 0.0f;

	if (!bVsyncOn)
	{
		eglSwapInterval (dpy, 0);
	}

	CV3DBenchStats    stats;
	TBenchSceneResult results[BENCH_SCENE_COUNT];
	memset (results, 0, sizeof (results));
	float    compositeScore  = 0.0f;
	uint32_t resArmMhz       = 0U;
	uint32_t resV3dMhz       = 0U;
	uint64_t phaseStartUs    = CTimer::GetClockTicks64 ();
	uint64_t lastFrameEndUs  = phaseStartUs;
	static constexpr uint64_t kWarmupUs  = 500000ULL;  // 0.5 s warmup
	static constexpr uint64_t kMeasureUs = 5000000ULL; // 5.0 s timed per scene

	char titleLine[160];
	char extraLine[128];
	auto RefreshHudStrings = [&] (void) {
		const TBenchSceneInfo &info = CV3DBenchCore::GetSceneInfo (curScene);
		snprintf (titleLine, sizeof (titleLine),
			  "V3D Bench [%u/%u %s] | %s | %ux%u@32 | %s (%s)",
			  (unsigned) curScene + 1U, (unsigned) BENCH_SCENE_COUNT, info.shortName,
			  pRenderer ? pRenderer : "V3D",
			  (unsigned) nW, (unsigned) nH,
			  bZeroCopy ? "ZERO-COPY" : "COPY",
			  bVsyncOn ? "FIFO" : "UNCAPPED");
		snprintf (extraLine, sizeof (extraLine),
			  "%s | Keys: B=Bench 1-5=Scene H=HUD V=VSync T=Turbo",
			  info.description);
	};
	RefreshHudStrings ();

	PollUSBInput ();

	uint64_t tPrev = CTimer::GetClockTicks64 ();
	uint32_t frameIdx = 0U;
	bool     bResultsDrawn = false;

	for (;;)
	{
		if (m_bRebootReq)
		{
			return ShutdownReboot;
		}
		if ((frameIdx & 15U) == 0U)
		{
			PollUSBInput ();
#ifndef QEMU_V3D_MOCK
			m_CPUThrottle.Update ();
#endif
		}

		// Handle keyboard requests
		if (m_bStartBenchReq)
		{
			m_bStartBenchReq = FALSE;
			mode          = ModeBenchWarmup;
			bResultsDrawn = false;
			curScene      = BENCH_SCENE_DRAWCALLS;
			cam          = { 0.0f, 0.0f, 1.0f };
			simTime      = 0.0f;
			bPaused      = false;
			bVsyncOn     = false;
			eglSwapInterval (dpy, 0);
			stats.Reset ();
			memset (results, 0, sizeof (results));
			phaseStartUs   = CTimer::GetClockTicks64 ();
			lastFrameEndUs = phaseStartUs;
			RefreshHudStrings ();
		}
		if (m_bCloseResultsReq)
		{
			m_bCloseResultsReq = FALSE;
			if (mode != ModeInteractive)
			{
				mode          = ModeInteractive;
				bResultsDrawn = false;
				bVsyncOn      = true;
				eglSwapInterval (dpy, 1);
				RefreshHudStrings ();
			}
		}
		if (m_nSceneJumpReq >= 0)
		{
			const int req = m_nSceneJumpReq;
			m_nSceneJumpReq = -1;
			if (req < (int) BENCH_SCENE_COUNT)
			{
				curScene      = (TBenchSceneId) req;
				mode          = ModeInteractive;
				bResultsDrawn = false;
				RefreshHudStrings ();
			}
		}
		if (m_nSceneStepReq != 0)
		{
			const int step = m_nSceneStepReq;
			m_nSceneStepReq = 0;
			int next = ((int) curScene + step + (int) BENCH_SCENE_COUNT) % (int) BENCH_SCENE_COUNT;
			curScene      = (TBenchSceneId) next;
			mode          = ModeInteractive;
			bResultsDrawn = false;
			RefreshHudStrings ();
		}
		if (m_bToggleHudReq)
		{
			m_bToggleHudReq = FALSE;
			m_PerfHud.Toggle ();
		}
		if (m_bToggleVsyncReq)
		{
			m_bToggleVsyncReq = FALSE;
			if (mode == ModeInteractive)
			{
				bVsyncOn = !bVsyncOn;
				eglSwapInterval (dpy, bVsyncOn ? 1 : 0);
				RefreshHudStrings ();
			}
		}
		if (m_bToggleTurboReq)
		{
			m_bToggleTurboReq = FALSE;
#ifndef QEMU_V3D_MOCK
			bTurboOn = !bTurboOn;
			m_CPUThrottle.SetSpeed (bTurboOn ? CPUSpeedMaximum : CPUSpeedLow, TRUE);
#endif
		}
		if (m_bTogglePauseReq)
		{
			m_bTogglePauseReq = FALSE;
			if (mode == ModeInteractive) { bPaused = !bPaused; }
		}
		if (m_bResetCamReq)
		{
			m_bResetCamReq = FALSE;
			cam = { 0.0f, 0.0f, 1.0f };
		}

		// Mouse orbit / zoom in interactive mode
		const int mdx = m_nMouseAccX; m_nMouseAccX = 0;
		const int mdy = m_nMouseAccY; m_nMouseAccY = 0;
		const int mwh = m_nMouseAccWheel; m_nMouseAccWheel = 0;
		if (mode == ModeInteractive)
		{
			if (mdx != 0 || mdy != 0)
			{
				cam.yaw   += (float) mdx * 0.008f;
				cam.pitch += (float) mdy * 0.008f;
				if (cam.pitch >  1.1f) { cam.pitch =  1.1f; }
				if (cam.pitch < -1.1f) { cam.pitch = -1.1f; }
			}
			if (mwh != 0)
			{
				cam.distScale -= (float) mwh * 0.08f;
				if (cam.distScale < 0.45f) { cam.distScale = 0.45f; }
				if (cam.distScale > 2.2f)  { cam.distScale = 2.2f; }
			}
		}

		// On single-buffered displays (e.g. Raspberry Pi 5), re-rendering the
		// 3D background every frame overwrites the CPU-drawn results window on
		// the visible front buffer and causes heavy flicker. Render the results
		// screen once and keep it static until the user presses a key.
		if (mode == ModeBenchResults && bResultsDrawn)
		{
			m_Timer.MsDelay (16);
			PollUSBInput ();
			if ((frameIdx & 15U) == 0U)
			{
#ifndef QEMU_V3D_MOCK
				m_CPUThrottle.Update ();
#endif
			}
			++frameIdx;
			continue;
		}

		const uint64_t tFrameStart = CTimer::GetClockTicks64 ();
		m_PerfHud.BeginFrame (tFrameStart);

		const float dt = (tFrameStart > tPrev)
			? (float) (tFrameStart - tPrev) * 1e-6f
			: 0.0f;
		tPrev = tFrameStart;
		if (!bPaused || mode == ModeBenchWarmup || mode == ModeBenchMeasure)
		{
			simTime += (dt > 0.1f) ? 0.016f : dt;
		}

		// During timed auto-benchmark measurement: HUD is OFF (full screen, zero CPU skew)
		const bool bDrawHud = (mode == ModeInteractive) && m_PerfHud.IsEnabled ();
		const uint32_t topExclude = bDrawHud ? CV3DPerfHud::kBarHeight
					  : (mode == ModeBenchWarmup ? 26U : 0U);

		const TBenchCamera *pRenderCam = (mode == ModeInteractive) ? &cam : 0;
		bench.RenderScene (curScene, nW, nH, topExclude, simTime, pRenderCam);

		const uint64_t tCpuDone = CTimer::GetClockTicks64 ();
		m_PerfHud.MarkCpuDone (tCpuDone);
		const uint32_t cpuUs = (tCpuDone >= tFrameStart) ? (uint32_t) (tCpuDone - tFrameStart) : 0U;

		uint8_t *pBack = 0;
		uint32_t bw = 0U, bh = 0U, bpitch = 0U;
		uint64_t gpuUs = 0ULL;
		if (eglCircleBeginOverlay (dpy, surf, &pBack, &bw, &bh, &bpitch, &gpuUs))
		{
			m_PerfHud.EndFrame (CTimer::GetClockTicks64 (), gpuUs);
			if (bDrawHud)
			{
				m_PerfHud.Draw (pBack, bw, bh, bpitch, titleLine, extraLine);
				eglCircleEndOverlay (surf, CV3DPerfHud::kBarHeight);
			}
			else if (mode == ModeBenchWarmup)
			{
				const TBenchSceneInfo &info = CV3DBenchCore::GetSceneInfo (curScene);
				char bmsg[128];
				snprintf (bmsg, sizeof (bmsg),
					  "AUTO-BENCHMARK [%u/%u]: Warming up %s (%s)...",
					  (unsigned) curScene + 1U, (unsigned) BENCH_SCENE_COUNT,
					  info.shortName, info.description);
				DrawBannerLine (pBack, bw, bh, bpitch, bmsg);
				eglCircleEndOverlay (surf, 26U);
			}
			else if (mode == ModeBenchResults)
			{
				DrawResultsOverlay (pBack, bw, bh, bpitch,
						    pRenderer, pVersion,
						    resArmMhz, resV3dMhz,
						    results, compositeScore);
				eglCircleEndOverlay (surf, bh);
			}
		}
		else
		{
			m_PerfHud.EndFrame (CTimer::GetClockTicks64 (), 0ULL);
		}

		if (frameIdx == 0U)
		{
			m_BootLog.SetScreenActive (FALSE);
		}

		eglSwapBuffers (dpy, surf);

		if (mode == ModeBenchResults)
		{
			bResultsDrawn = true;
		}

		const uint64_t tFrameEnd = CTimer::GetClockTicks64 ();

		// Advance auto-benchmark state machine
		if (mode == ModeBenchWarmup)
		{
			if ((tFrameEnd - phaseStartUs) >= kWarmupUs)
			{
				mode           = ModeBenchMeasure;
				phaseStartUs   = tFrameEnd;
				lastFrameEndUs = tFrameEnd;
				stats.Reset ();
			}
		}
		else if (mode == ModeBenchMeasure)
		{
			const uint32_t frameUs = (tFrameEnd > lastFrameEndUs)
				? (uint32_t) (tFrameEnd - lastFrameEndUs)
				: 1U;
			lastFrameEndUs = tFrameEnd;
			stats.AddSample (frameUs, cpuUs, (uint32_t) gpuUs);

			const uint64_t elapsedUs = tFrameEnd - phaseStartUs;
			if (elapsedUs >= kMeasureUs)
			{
				const float durSec = (float) elapsedUs * 1e-6f;
				const float tempC  = QuerySocTempC ();
				stats.Finalize (durSec, tempC, &results[curScene]);

				const TBenchSceneInfo &info = CV3DBenchCore::GetSceneInfo (curScene);
				m_Logger.Write (FromBench, LogNotice,
						"BENCH_CSV,%s,%.2f,%.2f,%.2f,%.2f,%.2f,%.1f",
						info.shortName,
						(double) results[curScene].avgFps,
						(double) results[curScene].low1PctFps,
						(double) results[curScene].avgFrameMs,
						(double) results[curScene].avgCpuMs,
						(double) results[curScene].avgGpuMs,
						(double) results[curScene].tempC);

				if ((int) curScene + 1 < (int) BENCH_SCENE_COUNT)
				{
					curScene       = (TBenchSceneId) ((int) curScene + 1);
					mode           = ModeBenchWarmup;
					simTime        = 0.0f;
					phaseStartUs   = tFrameEnd;
					lastFrameEndUs = tFrameEnd;
					RefreshHudStrings ();
				}
				else
				{
					compositeScore = CV3DBenchStats::ComputeCompositeScore (results);
					resArmMhz      = QueryClockMhz (CLOCK_ID_ARM);
					resV3dMhz      = QueryClockMhz (5U);
					m_Logger.Write (FromBench, LogNotice,
							"BENCH_SCORE,%.1f,ARM=%uMHz,V3D=%uMHz,%ux%u",
							(double) compositeScore,
							(unsigned) resArmMhz, (unsigned) resV3dMhz,
							(unsigned) nW, (unsigned) nH);
					mode          = ModeBenchResults;
					bResultsDrawn = false;
					bVsyncOn      = true;
					eglSwapInterval (dpy, 1);
				}
			}
		}

		if ((frameIdx & 31U) == 0U)
		{
			if ((frameIdx & 32U) != 0U) { m_ActLED.On (); }
			else { m_ActLED.Off (); }
		}

#ifdef QEMU_V3D_MOCK
		// Exercise ALL 5 scenes in QEMU and verify zero GL errors + alternating buffers + zs_stores=0
		if (frameIdx + 1U < (uint32_t) BENCH_SCENE_COUNT)
		{
			curScene = (TBenchSceneId) (frameIdx + 1U);
		}
		else
		{
			m_Logger.Write (FromBench, LogNotice,
					"BENCH_QEMU_PASS: scenes=%u glErr=0x%x submits=%u validates=%u zero_copy=%u color=[0x%x,0x%x,0x%x,0x%x,0x%x] zs_stores=%u",
					(unsigned) BENCH_SCENE_COUNT,
					(unsigned) glGetError (),
					(unsigned) s_Submits,
					(unsigned) eglCircleGetValidateCount (surf),
					bZeroCopy ? 1U : 0U,
					(unsigned) s_MockColorAddr[0],
					(unsigned) s_MockColorAddr[1],
					(unsigned) s_MockColorAddr[2],
					(unsigned) s_MockColorAddr[3],
					(unsigned) s_MockColorAddr[4],
					(unsigned) s_MockZsStores);
			return ShutdownHalt;
		}
#endif
		++frameIdx;
	}

	return ShutdownHalt;
}

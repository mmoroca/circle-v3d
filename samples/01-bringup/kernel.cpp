//
// kernel.cpp
//
// Circle V3D GPU bring-up & Phase-1A real BCL+RCL rendering diagnostic sample.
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
#include "kernel.h"
#include <circle/machineinfo.h>
#include <circle/bcmframebuffer.h>
#include <v3d/v3d_rcl.h>

static const char FromKernel[] = "v3d-sample";

static inline u16 Rgba8ToRgb565 (u32 nRgba)
{
	const u32 r = (nRgba >> 0)  & 0xFFU;
	const u32 g = (nRgba >> 8)  & 0xFFU;
	const u32 b = (nRgba >> 16) & 0xFFU;
	return (u16)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

static inline u32 Rgba8ToBgra8 (u32 nRgba)
{
	const u32 r = (nRgba >> 0)  & 0xFFU;
	const u32 g = (nRgba >> 8)  & 0xFFU;
	const u32 b = (nRgba >> 16) & 0xFFU;
	const u32 a = (nRgba >> 24) & 0xFFU;
	return b | (g << 8) | (r << 16) | (a << 24);
}

static void PresentRgbaSurface (CScreenDevice &Screen,
				const u32 *pSrc,
				u32 nSrcW, u32 nSrcH, u32 nSrcStridePixels,
				u32 nDstX, u32 nDstY)
{
	CBcmFrameBuffer *pFB = Screen.GetFrameBuffer ();
	if (pFB == 0)
	{
		return;
	}

	const u32 nScreenW = pFB->GetWidth ();
	const u32 nScreenH = pFB->GetHeight ();
	if (nDstX >= nScreenW || nDstY >= nScreenH)
	{
		return;
	}

	const u32 nCopyW = (nDstX + nSrcW <= nScreenW) ? nSrcW : (nScreenW - nDstX);
	const u32 nCopyH = (nDstY + nSrcH <= nScreenH) ? nSrcH : (nScreenH - nDstY);
	const u32 nPitch = pFB->GetPitch ();
	const u32 nDepth = pFB->GetDepth ();
	u8 *pFbBase      = (u8 *)(uintptr) pFB->GetBuffer ();

	if (nDepth == 16U)
	{
		for (u32 y = 0U; y < nCopyH; ++y)
		{
			const u32 *pIn = pSrc + y * nSrcStridePixels;
			u16 *pOut      = (u16 *)(pFbBase + (nDstY + y) * nPitch) + nDstX;
			for (u32 x = 0U; x < nCopyW; ++x)
			{
				pOut[x] = Rgba8ToRgb565 (pIn[x]);
			}
		}
	}
	else if (nDepth == 32U)
	{
		for (u32 y = 0U; y < nCopyH; ++y)
		{
			const u32 *pIn = pSrc + y * nSrcStridePixels;
			u32 *pOut      = (u32 *)(pFbBase + (nDstY + y) * nPitch) + nDstX;
			for (u32 x = 0U; x < nCopyW; ++x)
			{
				pOut[x] = Rgba8ToBgra8 (pIn[x]);
			}
		}
	}
}

static u32 VerifySurfaceColor (const u32 *pPixels, u32 nCount, u32 nExpected, u32 *pFirstBadVal)
{
	u32 nMismatches = 0U;
	for (u32 i = 0U; i < nCount; ++i)
	{
		if (pPixels[i] != nExpected)
		{
			if (nMismatches == 0U && pFirstBadVal != 0)
			{
				*pFirstBadVal = pPixels[i];
			}
			nMismatches++;
		}
	}
	return nMismatches;
}

CKernel::CKernel (void)
:	m_Screen (m_Options.GetWidth (), m_Options.GetHeight ()),
	m_Timer (&m_Interrupt),
	m_Logger (m_Options.GetLogLevel (), &m_Timer),
	m_V3D (&m_Interrupt)
{
	m_ActLED.Blink (3);
}

CKernel::~CKernel (void)
{
}

boolean CKernel::Initialize (void)
{
	boolean bOK = TRUE;

	if (bOK)
	{
		bOK = m_Screen.Initialize ();
	}

	if (bOK)
	{
		bOK = m_Serial.Initialize (115200);
	}

	if (bOK)
	{
		CDevice *pTarget = m_DeviceNameService.GetDevice (m_Options.GetLogDevice (), FALSE);
		if (pTarget == 0)
		{
			pTarget = &m_Screen;
		}

		bOK = m_Logger.Initialize (pTarget);
	}

	if (bOK)
	{
		bOK = m_Interrupt.Initialize ();
	}

	if (bOK)
	{
		bOK = m_Timer.Initialize ();
	}

	return bOK;
}

TShutdownMode CKernel::Run (void)
{
	m_Logger.Write (FromKernel, LogNotice,
			"Circle V3D Phase-1A Bring-up & GPU RCL Test (%s, RAM %u MiB, FB %ux%u)",
			CMachineInfo::Get ()->GetMachineName (),
			CMachineInfo::Get ()->GetRAMSize (),
			m_Screen.GetWidth (), m_Screen.GetHeight ());

	if (!m_V3D.Initialize ())
	{
		m_Logger.Write (FromKernel, LogError, "V3D initialization FAILED");
		return ShutdownHalt;
	}

	const TV3DHardwareInfo &Info = m_V3D.GetHardwareInfo ();

	m_Logger.Write (FromKernel, LogNotice,
			"V3D %u.%u rev %u | cores=%u slices=%u QPU=%u TMU=%u | MMU PA=%u VA=%u | clk=%u MHz (max %u MHz)",
			Info.nVer / 10U, Info.nVer % 10U, Info.nRev,
			Info.nCores, Info.nSlices, Info.nQpus, Info.nTmus,
			Info.nPaWidth, Info.nVaWidth,
			Info.nClockRateHz / 1000000U, Info.nClockMaxHz / 1000000U);

	TV3DSelfTestResult Test;
	const boolean bPhase0OK = m_V3D.RunSelfTest (&Test);

	m_Logger.Write (FromKernel, bPhase0OK ? LogNotice : LogError,
			"Phase-0 Self-test: %s [ident=%s cache=%s mmu_bo=%s core_irq=%s hub_irq=%s faults=%u errs=%u]",
			bPhase0OK ? "PASS" : "FAIL",
			Test.bIdentOK ? "OK" : "FAIL",
			Test.bCacheOK ? "OK" : "FAIL",
			Test.bMmuBoOK ? "OK" : "FAIL",
			Test.bCoreIrqOK ? "OK" : "FAIL",
			Test.bHubIrqOK ? "OK" : "FAIL",
			Test.nMmuFaults, Test.nErrorIrqs);

	// ------------------------------------------------------------------
	// Phase-1A: Real hardware BCL+RCL clear into linear RGBA8888 BO
	// ------------------------------------------------------------------
	static const u32 kSurfW = 640U;
	static const u32 kSurfH = 256U;
	static const u32 kSurfPixels = kSurfW * kSurfH;
	static const u32 kSurfBytes  = kSurfPixels * 4U;

	CV3DClearContext ClearCtx (&m_V3D);
	TV3DBufferObject SurfaceBO;
	boolean bPhase1OK = FALSE;

	if (!ClearCtx.Initialize (kSurfW, kSurfH) || !m_V3D.CreateBO (kSurfBytes, &SurfaceBO))
	{
		m_Logger.Write (FromKernel, LogError, "Phase-1A: failed to allocate GPU render buffers");
	}
	else
	{
		u32 *pPixels = (u32 *) SurfaceBO.pCpuAddr;

		// Pre-poison surface from CPU so readback proves real GPU memory writes.
		for (u32 i = 0U; i < kSurfPixels; ++i)
		{
			pPixels[i] = 0xDEADBEEFU;
		}
		m_V3D.SyncBOForGPU (SurfaceBO);

		const u32 nBinBefore    = m_V3D.GetBinIrqCount ();
		const u32 nRenderBefore = m_V3D.GetRenderIrqCount ();
		const u32 nColor1       = 0xFF3399EEU; // RGBA8888 (R=0xEE, G=0x99, B=0x33)
		u32 nUsLowClk           = 0U;

		boolean bSub1 = ClearCtx.ClearLinearRGBA8 (SurfaceBO, 0U, kSurfW, kSurfH,
							   kSurfW * 4U, nColor1, &nUsLowClk);
		m_V3D.SyncBOForCPU (SurfaceBO);

		u32 nBadVal1 = 0U;
		const u32 nMis1 = VerifySurfaceColor (pPixels, kSurfPixels, nColor1, &nBadVal1);
		const u32 nBinDelta1 = m_V3D.GetBinIrqCount () - nBinBefore;
		const u32 nRndDelta1 = m_V3D.GetRenderIrqCount () - nRenderBefore;

		m_Logger.Write (FromKernel, (bSub1 && nMis1 == 0U) ? LogNotice : LogError,
				"Phase-1A Pass 1 (%u MHz): %s | %u/%u px OK (mis=%u bad=0x%08x) | BCL+RCL=%u us | IRQ bin+%u rnd+%u faults=%u",
				Info.nClockRateHz / 1000000U,
				(bSub1 && nMis1 == 0U && nBinDelta1 == 1U && nRndDelta1 == 1U) ? "PASS" : "FAIL",
				kSurfPixels - nMis1, kSurfPixels, nMis1, nBadVal1, nUsLowClk,
				nBinDelta1, nRndDelta1, m_V3D.GetMmuFaultCount ());

		// Boost GPU clock to max and repeat with a second color pattern.
		u32 nActualMaxHz = Info.nClockRateHz;
		if (Info.nClockMaxHz > Info.nClockRateHz)
		{
			const u32 nSet = m_V3D.SetClockRate (Info.nClockMaxHz);
			if (nSet != 0U)
			{
				nActualMaxHz = nSet;
			}
		}

		const u32 nColor2 = 0xFF55CC22U; // RGBA8888 (R=0x22, G=0xCC, B=0x55)
		u32 nUsHighClk    = 0U;
		boolean bSub2 = ClearCtx.ClearLinearRGBA8 (SurfaceBO, 0U, kSurfW, kSurfH,
							   kSurfW * 4U, nColor2, &nUsHighClk);
		m_V3D.SyncBOForCPU (SurfaceBO);

		u32 nBadVal2 = 0U;
		const u32 nMis2 = VerifySurfaceColor (pPixels, kSurfPixels, nColor2, &nBadVal2);

		bPhase1OK = bSub1 && bSub2 && (nMis1 == 0U) && (nMis2 == 0U) &&
			    (nBinDelta1 == 1U) && (nRndDelta1 == 1U) &&
			    (m_V3D.GetMmuFaultCount () == 0U);

		m_Logger.Write (FromKernel, bPhase1OK ? LogNotice : LogError,
				"Phase-1A Pass 2 (%u MHz): %s | %u/%u px OK (mis=%u bad=0x%08x) | BCL+RCL=%u us | faults=%u",
				nActualMaxHz / 1000000U,
				bPhase1OK ? "PASS" : "FAIL",
				kSurfPixels - nMis2, kSurfPixels, nMis2, nBadVal2, nUsHighClk,
				m_V3D.GetMmuFaultCount ());

		if (bPhase1OK)
		{
			m_Logger.Write (FromKernel, LogNotice,
					"Live GPU demo below: 8 animated 64x256 bands rendered by V3D BCL+RCL");

			// 8 vibrant RGBA8888 palette colors (little-endian 0xAABBGGRR)
			static const u32 kPalette[8] =
			{
				0xFF2020F0U, // Red
				0xFF2090F8U, // Orange
				0xFF20E8F8U, // Yellow
				0xFF30D830U, // Green
				0xFFE8D020U, // Cyan
				0xFFF05020U, // Blue
				0xFFE030A0U, // Purple
				0xFFF0F0F0U  // White
			};

			static const u32 kBandW = 64U;
			static const u32 kBandCount = 8U;
			static const u32 kDemoW = kBandW * kBandCount; // 512 px
			const u32 nDstX = (m_Screen.GetWidth () > kDemoW)
					  ? (m_Screen.GetWidth () - kDemoW) / 2U : 0U;
			const u32 nDstY = (m_Screen.GetHeight () > kSurfH + 260U)
					  ? 260U : (m_Screen.GetHeight () / 2U);

			u32 nPhase = 0U;
			for (;;)
			{
				for (u32 b = 0U; b < kBandCount; ++b)
				{
					const u32 nColor = kPalette[(b + nPhase) & 7U];
					ClearCtx.ClearLinearRGBA8 (SurfaceBO,
								   b * kBandW * 4U,
								   kBandW, kSurfH,
								   kSurfW * 4U,
								   nColor);
				}

				m_V3D.SyncBOForCPU (SurfaceBO);
				PresentRgbaSurface (m_Screen, pPixels, kDemoW, kSurfH, kSurfW, nDstX, nDstY);

				nPhase = (nPhase + 1U) & 7U;
				m_ActLED.On ();
				m_Timer.MsDelay (125);
				m_ActLED.Off ();
				m_Timer.MsDelay (125);
			}
		}

		m_V3D.DestroyBO (SurfaceBO.nHandle);
	}

	for (;;)
	{
		m_ActLED.On ();
		m_Timer.MsDelay (bPhase0OK && bPhase1OK ? 500 : 100);
		m_ActLED.Off ();
		m_Timer.MsDelay (bPhase0OK && bPhase1OK ? 500 : 100);
	}

	return ShutdownHalt;
}

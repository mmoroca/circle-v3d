//
// v3d_device.cpp
//
// Bare-metal Broadcom V3D GPU driver for Raspberry Pi 4 (V3D 4.2 / BCM2711)
// and Raspberry Pi 5 (V3D 7.1 / BCM2712).
//
// Hardware sequences follow Linux drivers/gpu/drm/v3d/ (GPL-2.0+) and
// drivers/pmdomain/bcm/bcm2835-power.c (GPL-2.0+).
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
#include <v3d/v3d_device.h>
#include <circle/bcmpropertytags.h>
#include <circle/logger.h>
#include <circle/memory.h>
#include <circle/memio.h>
#include <circle/synchronize.h>
#include <circle/util.h>
#include <assert.h>

static const char FromV3D[] = "v3d";

struct TPropertyTagClockState
{
	TPropertyTag	Tag;
	u32		nClockId;
	u32		nState;
}
PACKED;

static inline void CleanCacheRange (const void *pAddr, size_t nLength)
{
#if AARCH == 64
	CleanDataCacheRange ((u64)(uintptr) pAddr, (u64) nLength);
#else
	CleanAndInvalidateDataCacheRange ((u32)(uintptr) pAddr, (u32) nLength);
#endif
}

static inline void InvalidateCacheRange (const void *pAddr, size_t nLength)
{
#if AARCH == 64
	InvalidateDataCacheRange ((u64)(uintptr) pAddr, (u64) nLength);
#else
	CleanAndInvalidateDataCacheRange ((u32)(uintptr) pAddr, (u32) nLength);
#endif
}

static inline uintptr AlignUp (uintptr ulAddr, uintptr ulAlign)
{
	return (ulAddr + ulAlign - 1U) & ~(ulAlign - 1U);
}

static inline boolean IsAlignedPair (u32 nPage, u32 nPfn, u32 nAlignPages)
{
	return ((nPage & (nAlignPages - 1U)) == 0U) &&
	       ((nPfn & (nAlignPages - 1U)) == 0U);
}

static void *AllocPhysAligned (size_t nSize, size_t nAlign, void **ppRawOut)
{
	assert (nAlign >= V3D_MMU_PAGE_SIZE);
	assert ((nAlign & (nAlign - 1U)) == 0U);

	// Circle's memalign() asserts nAlign <= HEAP_BLOCK_ALIGN (16 bytes),
	// so page-aligned allocations must over-allocate and align manually.
	void *pRaw = CMemorySystem::HeapAllocate (nSize + nAlign, HEAP_ANY);
	if (pRaw == 0)
	{
		*ppRawOut = 0;
		return 0;
	}

	uintptr ulAligned = AlignUp ((uintptr) pRaw, (uintptr) nAlign);
	*ppRawOut = pRaw;
	return (void *) ulAligned;
}

static boolean PollUntilClear (uintptr ulAddr, u32 nMask, unsigned nTimeoutUs)
{
	u64 nStart = CTimer::GetClockTicks64 ();
	while ((read32 (ulAddr) & nMask) != 0U)
	{
		if ((CTimer::GetClockTicks64 () - nStart) >= (u64) nTimeoutUs)
		{
			return FALSE;
		}
	}
	return TRUE;
}

CV3DDevice::CV3DDevice (CInterruptSystem *pInterruptSystem)
:	m_pInterruptSystem (pInterruptSystem),
	m_bInitialized (FALSE),
	m_bIrqConnected (FALSE),
	m_pPageTableRaw (0),
	m_pPageTable (0),
	m_pScratchRaw (0),
	m_pScratchPage (0),
	m_nFreeSpanCount (0),
	m_bBinDone (FALSE),
	m_bRenderDone (FALSE),
	m_bTfuDone (FALSE),
	m_bCsdDone (FALSE),
	m_bBinnerOOM (FALSE),
	m_nBinIrqCount (0),
	m_nRenderIrqCount (0),
	m_nTfuIrqCount (0),
	m_nCsdIrqCount (0),
	m_nOomIrqCount (0),
	m_nMmuFaultCount (0),
	m_nErrorIrqCount (0),
	m_nLastMmuFaultAddr (0),
	m_nLastMmuFaultId (0),
	m_nLastMmuFaultSts (0),
	m_nResetCounter (0)
{
	memset (&m_Info, 0, sizeof m_Info);
	memset (m_BOs, 0, sizeof m_BOs);
	memset (m_FreeSpans, 0, sizeof m_FreeSpans);
}

CV3DDevice::~CV3DDevice (void)
{
	Shutdown ();
}

u32 CV3DDevice::ReadHub (u32 nOffset) const
{
	return read32 ((uintptr) V3D_HUB_BASE + (uintptr) nOffset);
}

void CV3DDevice::WriteHub (u32 nOffset, u32 nValue) const
{
	write32 ((uintptr) V3D_HUB_BASE + (uintptr) nOffset, nValue);
}

u32 CV3DDevice::ReadCore0 (u32 nOffset) const
{
	return read32 ((uintptr) V3D_CORE0_BASE + (uintptr) nOffset);
}

void CV3DDevice::WriteCore0 (u32 nOffset, u32 nValue) const
{
	write32 ((uintptr) V3D_CORE0_BASE + (uintptr) nOffset, nValue);
}

u32 CV3DDevice::ReadSMS (u32 nOffset) const
{
#if RASPPI >= 5
	return read32 ((uintptr) V3D_SMS_BASE + (uintptr) nOffset);
#else
	(void) nOffset;
	return 0U;
#endif
}

void CV3DDevice::WriteSMS (u32 nOffset, u32 nValue) const
{
#if RASPPI >= 5
	write32 ((uintptr) V3D_SMS_BASE + (uintptr) nOffset, nValue);
#else
	(void) nOffset;
	(void) nValue;
#endif
}

boolean CV3DDevice::SetClockState (boolean bEnable)
{
	CBcmPropertyTags Tags;
	TPropertyTagClockState TagState;
	TagState.nClockId = V3D_CLOCK_ID;
	TagState.nState   = bEnable ? V3D_CLOCK_STATE_ON : 0U;

	if (!Tags.GetTag (V3D_PROPTAG_SET_CLOCK_STATE, &TagState, sizeof TagState, 8))
	{
		return FALSE;
	}

	if ((TagState.nState & V3D_CLOCK_STATE_NOT_EXIST) != 0U)
	{
		return FALSE;
	}

	return TRUE;
}

boolean CV3DDevice::EnableClock (void)
{
	if (!SetClockState (TRUE))
	{
		CLogger::Get ()->Write (FromV3D, LogError, "Failed to enable V3D firmware clock");
		return FALSE;
	}

	CBcmPropertyTags Tags;
	TPropertyTagClockRate TagMin;
	TagMin.nClockId = V3D_CLOCK_ID;
	if (Tags.GetTag (PROPTAG_GET_MIN_CLOCK_RATE, &TagMin, sizeof TagMin, 4))
	{
		m_Info.nClockMinHz = TagMin.nRate;
	}

	TPropertyTagClockRate TagMax;
	TagMax.nClockId = V3D_CLOCK_ID;
	if (Tags.GetTag (PROPTAG_GET_MAX_CLOCK_RATE, &TagMax, sizeof TagMax, 4))
	{
		m_Info.nClockMaxHz = TagMax.nRate;
	}

	TPropertyTagClockRate TagRate;
	TagRate.nClockId = V3D_CLOCK_ID;
	if (Tags.GetTag (PROPTAG_GET_CLOCK_RATE, &TagRate, sizeof TagRate, 4))
	{
		m_Info.nClockRateHz = TagRate.nRate;
	}

	// If firmware left V3D clock rate at 0 Hz, request a valid clock rate
	// before touching MMIO registers to prevent AXI bus lockup.
	if (m_Info.nClockRateHz == 0U && m_Info.nClockMinHz != 0U)
	{
		TPropertyTagSetClockRate TagSet;
		TagSet.nClockId          = V3D_CLOCK_ID;
		TagSet.nRate             = m_Info.nClockMinHz;
		TagSet.nSkipSettingTurbo = 0U;
		if (Tags.GetTag (PROPTAG_SET_CLOCK_RATE, &TagSet, sizeof TagSet, 12))
		{
			m_Info.nClockRateHz = TagSet.nRate;
		}
	}

	return TRUE;
}

u32 CV3DDevice::SetClockRate (u32 nRateHz)
{
	CBcmPropertyTags Tags;
	TPropertyTagSetClockRate TagSet;
	TagSet.nClockId          = V3D_CLOCK_ID;
	TagSet.nRate             = nRateHz;
	TagSet.nSkipSettingTurbo = 0U;

	if (!Tags.GetTag (PROPTAG_SET_CLOCK_RATE, &TagSet, sizeof TagSet, 12))
	{
		return 0U;
	}

	m_Info.nClockRateHz = TagSet.nRate;
	return TagSet.nRate;
}

boolean CV3DDevice::PowerOnHardware (void)
{
	if (!EnableClock ())
	{
		return FALSE;
	}

	// Matches bcm2835_asb_power_on() in drivers/pmdomain/bcm/bcm2835-power.c:
	// let reset propagate for >= 32 V3D clocks, gate clock briefly, deassert
	// PM_V3DRSTN, re-enable clock, then release AXI async bridges (BCM2711).
	CTimer::SimpleusDelay (2);
	SetClockState (FALSE);

#if RASPPI == 4
	const uintptr ulPmReg = (uintptr) V3D_PM_BASE + (uintptr) V3D_PM_GRAFX;
	u32 nPmVal = read32 (ulPmReg);
	write32 (ulPmReg, V3D_PM_PASSWORD | (nPmVal | V3D_PM_V3DRSTN));
	DataSyncBarrier ();

	if (!EnableClock ())
	{
		return FALSE;
	}

	const u32 nBrdgId = read32 ((uintptr) V3D_RPIVID_ASB_BASE + V3D_ASB_AXI_BRDG_ID);
	if (nBrdgId != V3D_ASB_BRDG_ID_MAGIC)
	{
		CLogger::Get ()->Write (FromV3D, LogError,
					"Unexpected rpivid_asb ID: 0x%08x (expected 0x%08x)",
					nBrdgId, V3D_ASB_BRDG_ID_MAGIC);
		return FALSE;
	}

	// Enable ASB master then slave bridges for V3D.
	const uintptr ulAsbM = (uintptr) V3D_RPIVID_ASB_BASE + V3D_ASB_V3D_M_CTRL;
	write32 (ulAsbM, V3D_PM_PASSWORD | (read32 (ulAsbM) & ~V3D_ASB_REQ_STOP));
	if (!PollUntilClear (ulAsbM, V3D_ASB_ACK, 1000))
	{
		CLogger::Get ()->Write (FromV3D, LogError, "Timeout enabling V3D ASB master");
		return FALSE;
	}

	const uintptr ulAsbS = (uintptr) V3D_RPIVID_ASB_BASE + V3D_ASB_V3D_S_CTRL;
	write32 (ulAsbS, V3D_PM_PASSWORD | (read32 (ulAsbS) & ~V3D_ASB_REQ_STOP));
	if (!PollUntilClear (ulAsbS, V3D_ASB_ACK, 1000))
	{
		CLogger::Get ()->Write (FromV3D, LogError, "Timeout enabling V3D ASB slave");
		return FALSE;
	}
#else	// RASPPI >= 5
	const uintptr ulPmReg = (uintptr) V3D_PM_BASE + (uintptr) V3D_PM_GRAFX_2712;
	u32 nPmVal = read32 (ulPmReg);
	write32 (ulPmReg, V3D_PM_PASSWORD | (nPmVal | V3D_PM_V3DRSTN));
	DataSyncBarrier ();

	if (!EnableClock ())
	{
		return FALSE;
	}

	// BCM2712 requires powering up and resetting SMS before accessing hub/core.
	if (!ResumeSMS ())
	{
		return FALSE;
	}
#endif

	return TRUE;
}

boolean CV3DDevice::PowerOffHardware (void)
{
#if RASPPI == 4
	const uintptr ulAsbS = (uintptr) V3D_RPIVID_ASB_BASE + V3D_ASB_V3D_S_CTRL;
	write32 (ulAsbS, V3D_PM_PASSWORD | (read32 (ulAsbS) | V3D_ASB_REQ_STOP));
	u64 nStart = CTimer::GetClockTicks64 ();
	while ((read32 (ulAsbS) & V3D_ASB_ACK) == 0U)
	{
		if ((CTimer::GetClockTicks64 () - nStart) >= 1000ULL)
		{
			CLogger::Get ()->Write (FromV3D, LogWarning, "Timeout disabling V3D ASB slave");
			return FALSE;
		}
	}

	const uintptr ulAsbM = (uintptr) V3D_RPIVID_ASB_BASE + V3D_ASB_V3D_M_CTRL;
	write32 (ulAsbM, V3D_PM_PASSWORD | (read32 (ulAsbM) | V3D_ASB_REQ_STOP));
	nStart = CTimer::GetClockTicks64 ();
	while ((read32 (ulAsbM) & V3D_ASB_ACK) == 0U)
	{
		if ((CTimer::GetClockTicks64 () - nStart) >= 1000ULL)
		{
			CLogger::Get ()->Write (FromV3D, LogWarning, "Timeout disabling V3D ASB master");
			return FALSE;
		}
	}

	SetClockState (FALSE);

	const uintptr ulPmReg = (uintptr) V3D_PM_BASE + (uintptr) V3D_PM_GRAFX;
	write32 (ulPmReg, V3D_PM_PASSWORD | (read32 (ulPmReg) & ~V3D_PM_V3DRSTN));
	DataSyncBarrier ();
#else	// RASPPI >= 5
	SetClockState (FALSE);

	const uintptr ulPmReg = (uintptr) V3D_PM_BASE + (uintptr) V3D_PM_GRAFX_2712;
	write32 (ulPmReg, V3D_PM_PASSWORD | (read32 (ulPmReg) & ~V3D_PM_V3DRSTN));
	DataSyncBarrier ();
#endif

	return TRUE;
}

boolean CV3DDevice::ResumeSMS (void)
{
#if RASPPI >= 5
	WriteSMS (V3D_SMS_TEE_CS, V3D_SMS_CLEAR_POWER_OFF);

	u64 nStart = CTimer::GetClockTicks64 ();
	while (V3D_GET_FIELD (ReadSMS (V3D_SMS_TEE_CS), V3D_SMS_STATE) != V3D_SMS_IDLE)
	{
		if ((CTimer::GetClockTicks64 () - nStart) >= 100000ULL)
		{
			CLogger::Get ()->Write (FromV3D, LogError,
						"Timeout powering up V3D SMS (TEE_CS=0x%08x)",
						ReadSMS (V3D_SMS_TEE_CS));
			return FALSE;
		}
	}

	return ResetSMS ();
#else
	return TRUE;
#endif
}

boolean CV3DDevice::ResetSMS (void)
{
#if RASPPI >= 5
	WriteSMS (V3D_SMS_REE_CS, V3D_SET_FIELD (V3D_SMS_RESET_CMD, V3D_SMS_STATE));

	u64 nStart = CTimer::GetClockTicks64 ();
	for (;;)
	{
		u32 nState = V3D_GET_FIELD (ReadSMS (V3D_SMS_REE_CS), V3D_SMS_STATE);
		if (nState != V3D_SMS_ISOLATING_FOR_RESET && nState != V3D_SMS_RESETTING)
		{
			break;
		}
		if ((CTimer::GetClockTicks64 () - nStart) >= 100000ULL)
		{
			CLogger::Get ()->Write (FromV3D, LogError,
						"Timeout resetting V3D SMS (REE_CS=0x%08x)",
						ReadSMS (V3D_SMS_REE_CS));
			return FALSE;
		}
	}
#endif
	return TRUE;
}

boolean CV3DDevice::SuspendSMS (void)
{
#if RASPPI >= 5
	WriteSMS (V3D_SMS_TEE_CS, V3D_SMS_POWER_OFF);

	u64 nStart = CTimer::GetClockTicks64 ();
	while (V3D_GET_FIELD (ReadSMS (V3D_SMS_TEE_CS), V3D_SMS_STATE) != V3D_SMS_POWER_OFF_STATE)
	{
		if ((CTimer::GetClockTicks64 () - nStart) >= 100000ULL)
		{
			CLogger::Get ()->Write (FromV3D, LogWarning, "Timeout powering off V3D SMS");
			return FALSE;
		}
	}
#endif
	return TRUE;
}

void CV3DDevice::IdleAXI (void)
{
	const u32 nBusyMask = (u32)(V3D_GMP_STATUS_RD_COUNT_MASK |
				    V3D_GMP_STATUS_WR_COUNT_MASK |
				    V3D_GMP_STATUS_CFG_BUSY);

	if (m_Info.nVer >= V3D_GEN_71)
	{
		WriteHub (V3D_GMP_CFG (m_Info.nVer), V3D_GMP_CFG_STOP_REQ);
		if (!PollUntilClear ((uintptr) V3D_HUB_BASE + V3D_GMP_STATUS (m_Info.nVer),
				     nBusyMask, 100000))
		{
			CLogger::Get ()->Write (FromV3D, LogWarning, "Timeout idling V3D 7.x GMP");
		}
	}
	else
	{
		WriteCore0 (V3D_GMP_CFG (m_Info.nVer), V3D_GMP_CFG_STOP_REQ);
		if (!PollUntilClear ((uintptr) V3D_CORE0_BASE + V3D_GMP_STATUS (m_Info.nVer),
				     nBusyMask, 100000))
		{
			CLogger::Get ()->Write (FromV3D, LogWarning, "Timeout idling V3D 4.x GMP");
		}
	}
}

void CV3DDevice::InitHardwareState (void)
{
	// Configure L2T cache flushes to always span the entire address range.
	WriteCore0 (V3D_CTL_L2TFLSTA, 0U);
	WriteCore0 (V3D_CTL_L2TFLEND, ~0U);
}

boolean CV3DDevice::Initialize (void)
{
	if (m_bInitialized)
	{
		return TRUE;
	}

	if (!PowerOnHardware ())
	{
		return FALSE;
	}

	// Read hardware identification registers (matches v3d_platform_drm_probe).
	m_Info.nHubIdent0   = ReadHub (V3D_HUB_IDENT0);
	m_Info.nHubIdent1   = ReadHub (V3D_HUB_IDENT1);
	m_Info.nHubIdent2   = ReadHub (V3D_HUB_IDENT2);
	m_Info.nHubIdent3   = ReadHub (V3D_HUB_IDENT3);
	m_Info.nHubUifCfg   = ReadHub (V3D_HUB_UIFCFG);
	m_Info.nCore0Ident0 = ReadCore0 (V3D_CTL_IDENT0);
	m_Info.nCore0Ident1 = ReadCore0 (V3D_CTL_IDENT1);
	m_Info.nCore0Ident2 = ReadCore0 (V3D_CTL_IDENT2);

	const u32 nTver = V3D_GET_FIELD (m_Info.nHubIdent1, V3D_HUB_IDENT1_TVER);
	const u32 nRev  = V3D_GET_FIELD (m_Info.nHubIdent1, V3D_HUB_IDENT1_REV);
	m_Info.nVer     = nTver * 10U + nRev;
	m_Info.nRev     = V3D_GET_FIELD (m_Info.nHubIdent3, V3D_HUB_IDENT3_IPREV);
	m_Info.nCores   = V3D_GET_FIELD (m_Info.nHubIdent1, V3D_HUB_IDENT1_NCORES);
	m_Info.nHosts   = V3D_GET_FIELD (m_Info.nHubIdent1, V3D_HUB_IDENT1_NHOSTS);
	m_Info.bHasTFU  = (m_Info.nHubIdent1 & V3D_HUB_IDENT1_WITH_TFU) != 0U;
	m_Info.bHasL3C  = (m_Info.nHubIdent1 & V3D_HUB_IDENT1_WITH_L3C) != 0U;
	m_Info.bHasMMU  = (m_Info.nHubIdent2 & V3D_HUB_IDENT2_WITH_MMU) != 0U;
	m_Info.bHasCSD  = m_Info.nVer >= V3D_GEN_41;
	m_Info.nL3CacheKB = V3D_GET_FIELD (m_Info.nHubIdent2, V3D_HUB_IDENT2_L3C_NKB);

	m_Info.nSlices    = V3D_GET_FIELD (m_Info.nCore0Ident1, V3D_IDENT1_NSLC);
	m_Info.nQpus      = V3D_GET_FIELD (m_Info.nCore0Ident1, V3D_IDENT1_QUPS);
	m_Info.nTmus      = V3D_GET_FIELD (m_Info.nCore0Ident1, V3D_IDENT1_NTMU);
	m_Info.nVpmSizeKB = V3D_GET_FIELD (m_Info.nCore0Ident1, V3D_IDENT1_VPM_SIZE);

	const u32 nMmuDebug = ReadHub (V3D_MMU_DEBUG_INFO);
	m_Info.nPaWidth     = 30U + V3D_GET_FIELD (nMmuDebug, V3D_MMU_PA_WIDTH);
	m_Info.nVaWidth     = 30U + V3D_GET_FIELD (nMmuDebug, V3D_MMU_VA_WIDTH);
	m_Info.nMmuVersion  = V3D_GET_FIELD (nMmuDebug, V3D_MMU_VERSION);

	if (m_Info.nVer == 0U || m_Info.nCores == 0U)
	{
		CLogger::Get ()->Write (FromV3D, LogError,
					"Invalid V3D identity (HUB_IDENT1=0x%08x CORE0_IDENT0=0x%08x)",
					m_Info.nHubIdent1, m_Info.nCore0Ident0);
		return FALSE;
	}

	if (m_Info.nVer != V3D_EXPECTED_GEN)
	{
		CLogger::Get ()->Write (FromV3D, LogWarning,
					"V3D version %u.%u differs from expected %u.%u",
					m_Info.nVer / 10U, m_Info.nVer % 10U,
					V3D_EXPECTED_GEN / 10U, V3D_EXPECTED_GEN % 10U);
	}

	InitHardwareState ();
	InitVAAllocator ();

	if (!InitMMU ())
	{
		return FALSE;
	}

	if (!ConnectIRQs ())
	{
		return FALSE;
	}

	EnableHardwareIRQs ();

	m_bInitialized = TRUE;

	CLogger::Get ()->Write (FromV3D, LogNotice,
				"V3D %u.%u (rev %u) ready: %u core, %u slice, %u QPU, %u TMU, "
				"MMU PA=%u-bit VA=%u-bit, clk=%u MHz",
				m_Info.nVer / 10U, m_Info.nVer % 10U, m_Info.nRev,
				m_Info.nCores, m_Info.nSlices, m_Info.nQpus, m_Info.nTmus,
				m_Info.nPaWidth, m_Info.nVaWidth,
				m_Info.nClockRateHz / 1000000U);

	return TRUE;
}

void CV3DDevice::Shutdown (void)
{
	if (!m_bInitialized)
	{
		return;
	}

	DisableHardwareIRQs ();
	DisconnectIRQs ();

	CleanCaches ();
	IdleAXI ();
	SuspendSMS ();
	PowerOffHardware ();

	for (u32 i = 0U; i < V3D_MAX_BOS; ++i)
	{
		if (m_BOs[i].nHandle != 0U)
		{
			if (!m_BOs[i].bImported && m_BOs[i].pRawAlloc != 0)
			{
				CMemorySystem::HeapFree (m_BOs[i].pRawAlloc);
			}
			memset (&m_BOs[i], 0, sizeof m_BOs[i]);
		}
	}

	if (m_pPageTableRaw != 0)
	{
		CMemorySystem::HeapFree (m_pPageTableRaw);
		m_pPageTableRaw = 0;
		m_pPageTable = 0;
	}

	if (m_pScratchRaw != 0)
	{
		CMemorySystem::HeapFree (m_pScratchRaw);
		m_pScratchRaw = 0;
		m_pScratchPage = 0;
	}

	m_bInitialized = FALSE;
}

boolean CV3DDevice::Reset (void)
{
	CLogger::Get ()->Write (FromV3D, LogWarning,
				"Resetting V3D GPU (ERR_STAT=0x%08x)",
				ReadCore0 (V3D_ERR_STAT));

	DisableHardwareIRQs ();

#if RASPPI >= 5
	ResetSMS ();
#endif

	PowerOffHardware ();
	if (!PowerOnHardware ())
	{
		return FALSE;
	}

	InitHardwareState ();
	if (!ProgramMMUPageTable ())
	{
		return FALSE;
	}

	EnableHardwareIRQs ();
	m_nResetCounter++;

	return TRUE;
}

boolean CV3DDevice::InitMMU (void)
{
	m_pPageTable = (u32 *) AllocPhysAligned (V3D_MMU_PT_SIZE, 65536U, &m_pPageTableRaw);
	if (m_pPageTable == 0)
	{
		CLogger::Get ()->Write (FromV3D, LogError, "Failed to allocate 4 MiB V3D page table");
		return FALSE;
	}

	m_pScratchPage = AllocPhysAligned (V3D_MMU_PAGE_SIZE, V3D_MMU_PAGE_SIZE, &m_pScratchRaw);
	if (m_pScratchPage == 0)
	{
		CLogger::Get ()->Write (FromV3D, LogError, "Failed to allocate V3D MMU scratch page");
		return FALSE;
	}

	memset (m_pPageTable, 0, V3D_MMU_PT_SIZE);
	memset (m_pScratchPage, 0, V3D_MMU_PAGE_SIZE);

	CleanCacheRange (m_pPageTable, V3D_MMU_PT_SIZE);
	CleanCacheRange (m_pScratchPage, V3D_MMU_PAGE_SIZE);

	return ProgramMMUPageTable ();
}

boolean CV3DDevice::ProgramMMUPageTable (void)
{
	const u32 nPtPfn      = (u32)(((uintptr) m_pPageTable) >> V3D_MMU_PAGE_SHIFT);
	const u32 nScratchPfn = (u32)(((uintptr) m_pScratchPage) >> V3D_MMU_PAGE_SHIFT);

	WriteHub (V3D_MMU_PT_PA_BASE, nPtPfn);
	WriteHub (V3D_MMU_CTL,
		  V3D_MMU_CTL_ENABLE |
		  V3D_MMU_CTL_PT_INVALID_ENABLE |
		  V3D_MMU_CTL_PT_INVALID_ABORT |
		  V3D_MMU_CTL_PT_INVALID_INT |
		  V3D_MMU_CTL_WRITE_VIO_ABORT |
		  V3D_MMU_CTL_WRITE_VIO_INT |
		  V3D_MMU_CTL_CAP_EXCEEDED_ABORT |
		  V3D_MMU_CTL_CAP_EXCEEDED_INT);
	WriteHub (V3D_MMU_ILLEGAL_ADDR, nScratchPfn | V3D_MMU_ILLEGAL_ADDR_ENABLE);
	WriteHub (V3D_MMUC_CONTROL, V3D_MMUC_CONTROL_ENABLE);

	return FlushMMU ();
}

boolean CV3DDevice::FlushMMU (void)
{
	WriteHub (V3D_MMUC_CONTROL, V3D_MMUC_CONTROL_FLUSH | V3D_MMUC_CONTROL_ENABLE);
	if (!PollUntilClear ((uintptr) V3D_HUB_BASE + V3D_MMUC_CONTROL,
			     V3D_MMUC_CONTROL_FLUSHING, 100000))
	{
		CLogger::Get ()->Write (FromV3D, LogError, "V3D MMUC flush timeout");
		return FALSE;
	}

	WriteHub (V3D_MMU_CTL, ReadHub (V3D_MMU_CTL) | V3D_MMU_CTL_TLB_CLEAR);
	if (!PollUntilClear ((uintptr) V3D_HUB_BASE + V3D_MMU_CTL,
			     V3D_MMU_CTL_TLB_CLEARING, 100000))
	{
		CLogger::Get ()->Write (FromV3D, LogError, "V3D MMU TLB clear timeout");
		return FALSE;
	}

	return TRUE;
}

void CV3DDevice::InitVAAllocator (void)
{
	// Never allocate page 0: V3D treats GPU VA 0 as "disabled" in several units.
	m_FreeSpans[0].nStartPage = 1U;
	m_FreeSpans[0].nPageCount = V3D_MMU_PT_ENTRIES - 1U;
	m_nFreeSpanCount = 1U;
}

boolean CV3DDevice::AllocVA (u32 nPageCount, u32 nAlignPages, u32 *pOutStartPage)
{
	assert (nPageCount > 0U);
	assert (nAlignPages >= 1U && (nAlignPages & (nAlignPages - 1U)) == 0U);

	for (u32 i = 0U; i < m_nFreeSpanCount; ++i)
	{
		const u32 nSpanStart = m_FreeSpans[i].nStartPage;
		const u32 nSpanEnd   = nSpanStart + m_FreeSpans[i].nPageCount;
		const u32 nAligned   = (nSpanStart + nAlignPages - 1U) & ~(nAlignPages - 1U);

		if (nAligned < nSpanStart || nAligned + nPageCount > nSpanEnd)
		{
			continue;
		}

		const u32 nPrefix = nAligned - nSpanStart;
		const u32 nSuffix = nSpanEnd - (nAligned + nPageCount);

		if (nPrefix > 0U && nSuffix > 0U)
		{
			if (m_nFreeSpanCount >= V3D_MAX_VA_SPANS)
			{
				continue;
			}
			for (u32 j = m_nFreeSpanCount; j > i + 1U; --j)
			{
				m_FreeSpans[j] = m_FreeSpans[j - 1U];
			}
			m_FreeSpans[i].nPageCount     = nPrefix;
			m_FreeSpans[i + 1U].nStartPage = nAligned + nPageCount;
			m_FreeSpans[i + 1U].nPageCount = nSuffix;
			m_nFreeSpanCount++;
		}
		else if (nPrefix > 0U)
		{
			m_FreeSpans[i].nPageCount = nPrefix;
		}
		else if (nSuffix > 0U)
		{
			m_FreeSpans[i].nStartPage = nAligned + nPageCount;
			m_FreeSpans[i].nPageCount = nSuffix;
		}
		else
		{
			for (u32 j = i; j + 1U < m_nFreeSpanCount; ++j)
			{
				m_FreeSpans[j] = m_FreeSpans[j + 1U];
			}
			m_nFreeSpanCount--;
		}

		*pOutStartPage = nAligned;
		return TRUE;
	}

	return FALSE;
}

void CV3DDevice::FreeVA (u32 nStartPage, u32 nPageCount)
{
	if (nPageCount == 0U)
	{
		return;
	}

	u32 nPos = 0U;
	while (nPos < m_nFreeSpanCount && m_FreeSpans[nPos].nStartPage < nStartPage)
	{
		++nPos;
	}

	const boolean bMergePrev = (nPos > 0U) &&
				   (m_FreeSpans[nPos - 1U].nStartPage +
				    m_FreeSpans[nPos - 1U].nPageCount == nStartPage);
	const boolean bMergeNext = (nPos < m_nFreeSpanCount) &&
				   (nStartPage + nPageCount == m_FreeSpans[nPos].nStartPage);

	if (bMergePrev && bMergeNext)
	{
		m_FreeSpans[nPos - 1U].nPageCount += nPageCount + m_FreeSpans[nPos].nPageCount;
		for (u32 j = nPos; j + 1U < m_nFreeSpanCount; ++j)
		{
			m_FreeSpans[j] = m_FreeSpans[j + 1U];
		}
		m_nFreeSpanCount--;
	}
	else if (bMergePrev)
	{
		m_FreeSpans[nPos - 1U].nPageCount += nPageCount;
	}
	else if (bMergeNext)
	{
		m_FreeSpans[nPos].nStartPage = nStartPage;
		m_FreeSpans[nPos].nPageCount += nPageCount;
	}
	else if (m_nFreeSpanCount < V3D_MAX_VA_SPANS)
	{
		for (u32 j = m_nFreeSpanCount; j > nPos; --j)
		{
			m_FreeSpans[j] = m_FreeSpans[j - 1U];
		}
		m_FreeSpans[nPos].nStartPage = nStartPage;
		m_FreeSpans[nPos].nPageCount = nPageCount;
		m_nFreeSpanCount++;
	}
}

boolean CV3DDevice::InsertPTEs (u32 nStartPage, uintptr ulPhysAddr, u32 nSize)
{
	u32 nPage = nStartPage;
	u32 nPfn  = (u32)(ulPhysAddr >> V3D_MMU_PAGE_SHIFT);
	u32 nRem  = nSize;

	while (nRem > 0U)
	{
		const u32 nProt = V3D_PTE_WRITEABLE | V3D_PTE_VALID;
		u32 nPteBase    = nProt | nPfn;
		u32 nChunkPages = 1U;

		// Use 1 MiB superpages / 64 KiB bigpages when both VA and PA align,
		// matching v3d_mmu_insert_ptes() in Linux.
		if (nRem >= (1024U * 1024U) && IsAlignedPair (nPage, nPfn, 256U))
		{
			nChunkPages = 256U;
			nPteBase |= V3D_PTE_SUPERPAGE;
		}
		else if (nRem >= 65536U && IsAlignedPair (nPage, nPfn, 16U))
		{
			nChunkPages = 16U;
			nPteBase |= V3D_PTE_BIGPAGE;
		}

		for (u32 i = 0U; i < nChunkPages; ++i)
		{
			m_pPageTable[nPage++] = nPteBase + i;
			nPfn++;
		}

		nRem -= nChunkPages << V3D_MMU_PAGE_SHIFT;
	}

	const u32 nTotalPages = nSize >> V3D_MMU_PAGE_SHIFT;
	CleanCacheRange (&m_pPageTable[nStartPage], (size_t) nTotalPages * sizeof (u32));

	return FlushMMU ();
}

boolean CV3DDevice::RemovePTEs (u32 nStartPage, u32 nPageCount)
{
	for (u32 i = 0U; i < nPageCount; ++i)
	{
		m_pPageTable[nStartPage + i] = 0U;
	}

	CleanCacheRange (&m_pPageTable[nStartPage], (size_t) nPageCount * sizeof (u32));

	return FlushMMU ();
}

boolean CV3DDevice::CreateBO (u32 nSize, TV3DBufferObject *pOutBO)
{
	if (!m_bInitialized || nSize == 0U || pOutBO == 0)
	{
		return FALSE;
	}

	const u32 nAlignedSize = (nSize + V3D_MMU_PAGE_SIZE - 1U) & ~(V3D_MMU_PAGE_SIZE - 1U);
	const u32 nPageCount   = nAlignedSize >> V3D_MMU_PAGE_SHIFT;

	// Choose alignment that lets V3D MMU use bigpages / superpages automatically.
	u32 nAlignBytes = V3D_MMU_PAGE_SIZE;
	u32 nAlignPages = 1U;
	if (nAlignedSize >= (1024U * 1024U))
	{
		nAlignBytes = 1024U * 1024U;
		nAlignPages = 256U;
	}
	else if (nAlignedSize >= 65536U)
	{
		nAlignBytes = 65536U;
		nAlignPages = 16U;
	}

	u32 nSlot = V3D_MAX_BOS;
	for (u32 i = 0U; i < V3D_MAX_BOS; ++i)
	{
		if (m_BOs[i].nHandle == 0U)
		{
			nSlot = i;
			break;
		}
	}
	if (nSlot == V3D_MAX_BOS)
	{
		return FALSE;
	}

	void *pRaw = 0;
	void *pCpu = AllocPhysAligned (nAlignedSize, nAlignBytes, &pRaw);
	if (pCpu == 0)
	{
		return FALSE;
	}

	u32 nStartPage = 0U;
	if (!AllocVA (nPageCount, nAlignPages, &nStartPage))
	{
		CMemorySystem::HeapFree (pRaw);
		return FALSE;
	}

	memset (pCpu, 0, nAlignedSize);
	CleanCacheRange (pCpu, nAlignedSize);
	InvalidateCacheRange (pCpu, nAlignedSize);

	if (!InsertPTEs (nStartPage, (uintptr) pCpu, nAlignedSize))
	{
		FreeVA (nStartPage, nPageCount);
		CMemorySystem::HeapFree (pRaw);
		return FALSE;
	}

	TV3DBufferObject &BO = m_BOs[nSlot];
	BO.nHandle    = nSlot + 1U;
	BO.nStartPage = nStartPage;
	BO.nPageCount = nPageCount;
	BO.nSize      = nAlignedSize;
	BO.nGpuOffset = nStartPage << V3D_MMU_PAGE_SHIFT;
	BO.pRawAlloc  = pRaw;
	BO.pCpuAddr   = pCpu;
	BO.bImported  = FALSE;

	*pOutBO = BO;
	return TRUE;
}

boolean CV3DDevice::ImportExternalBO (void *pPhysAlignedAddr, u32 nSize, TV3DBufferObject *pOutBO)
{
	if (!m_bInitialized || pPhysAlignedAddr == 0 || nSize == 0U || pOutBO == 0)
	{
		return FALSE;
	}

	if (((uintptr) pPhysAlignedAddr & (V3D_MMU_PAGE_SIZE - 1U)) != 0U)
	{
		return FALSE;
	}

	const u32 nAlignedSize = (nSize + V3D_MMU_PAGE_SIZE - 1U) & ~(V3D_MMU_PAGE_SIZE - 1U);
	const u32 nPageCount   = nAlignedSize >> V3D_MMU_PAGE_SHIFT;

	u32 nSlot = V3D_MAX_BOS;
	for (u32 i = 0U; i < V3D_MAX_BOS; ++i)
	{
		if (m_BOs[i].nHandle == 0U)
		{
			nSlot = i;
			break;
		}
	}
	if (nSlot == V3D_MAX_BOS)
	{
		return FALSE;
	}

	u32 nStartPage = 0U;
	if (!AllocVA (nPageCount, 1U, &nStartPage))
	{
		return FALSE;
	}

	if (!InsertPTEs (nStartPage, (uintptr) pPhysAlignedAddr, nAlignedSize))
	{
		FreeVA (nStartPage, nPageCount);
		return FALSE;
	}

	TV3DBufferObject &BO = m_BOs[nSlot];
	BO.nHandle    = nSlot + 1U;
	BO.nStartPage = nStartPage;
	BO.nPageCount = nPageCount;
	BO.nSize      = nAlignedSize;
	BO.nGpuOffset = nStartPage << V3D_MMU_PAGE_SHIFT;
	BO.pRawAlloc  = 0;
	BO.pCpuAddr   = pPhysAlignedAddr;
	BO.bImported  = TRUE;

	*pOutBO = BO;
	return TRUE;
}

boolean CV3DDevice::DestroyBO (u32 nHandle)
{
	if (!m_bInitialized || nHandle == 0U || nHandle > V3D_MAX_BOS)
	{
		return FALSE;
	}

	TV3DBufferObject &BO = m_BOs[nHandle - 1U];
	if (BO.nHandle == 0U)
	{
		return FALSE;
	}

	boolean bOk = RemovePTEs (BO.nStartPage, BO.nPageCount);
	FreeVA (BO.nStartPage, BO.nPageCount);

	if (!BO.bImported && BO.pRawAlloc != 0)
	{
		CMemorySystem::HeapFree (BO.pRawAlloc);
	}

	memset (&BO, 0, sizeof BO);
	return bOk;
}

const TV3DBufferObject *CV3DDevice::LookupBO (u32 nHandle) const
{
	if (nHandle == 0U || nHandle > V3D_MAX_BOS)
	{
		return 0;
	}

	const TV3DBufferObject &BO = m_BOs[nHandle - 1U];
	return (BO.nHandle == nHandle) ? &BO : 0;
}

void CV3DDevice::SyncBOForGPU (const TV3DBufferObject &BO) const
{
	if (BO.pCpuAddr != 0 && BO.nSize > 0U)
	{
		CleanCacheRange (BO.pCpuAddr, BO.nSize);
	}
}

void CV3DDevice::SyncBOForCPU (const TV3DBufferObject &BO) const
{
	if (BO.pCpuAddr != 0 && BO.nSize > 0U)
	{
		InvalidateCacheRange (BO.pCpuAddr, BO.nSize);
	}
}

void CV3DDevice::InvalidateCaches (void)
{
	// Invalidate outside-in (L2T first, then read-only slice caches), matching v3d_gem.c.
	WriteCore0 (V3D_CTL_L2TCACTL,
		    V3D_L2TCACTL_L2TFLS |
		    V3D_SET_FIELD (V3D_L2TCACTL_FLM_FLUSH, V3D_L2TCACTL_FLM));

	WriteCore0 (V3D_CTL_SLCACTL,
		    V3D_SET_FIELD (0xFU, V3D_SLCACTL_TVCCS) |
		    V3D_SET_FIELD (0xFU, V3D_SLCACTL_TDCCS) |
		    V3D_SET_FIELD (0xFU, V3D_SLCACTL_UCC) |
		    V3D_SET_FIELD (0xFU, V3D_SLCACTL_ICC));
}

boolean CV3DDevice::CleanCaches (void)
{
	// GFXH-1897: on V3D < 7.1, wait for any pending L2T flush before writing L2TCACTL.
	if (m_Info.nVer < V3D_GEN_71)
	{
		if (!PollUntilClear ((uintptr) V3D_CORE0_BASE + V3D_CTL_L2TCACTL,
				     V3D_L2TCACTL_L2TFLS, 100000))
		{
			CLogger::Get ()->Write (FromV3D, LogError, "Timeout waiting for prior L2T flush");
			return FALSE;
		}
	}

	WriteCore0 (V3D_CTL_L2TCACTL, V3D_L2TCACTL_TMUWCF);
	if (!PollUntilClear ((uintptr) V3D_CORE0_BASE + V3D_CTL_L2TCACTL,
			     V3D_L2TCACTL_TMUWCF, 100000))
	{
		CLogger::Get ()->Write (FromV3D, LogError, "Timeout waiting for TMU write combiner flush");
		return FALSE;
	}

	WriteCore0 (V3D_CTL_L2TCACTL,
		    V3D_L2TCACTL_L2TFLS |
		    V3D_SET_FIELD (V3D_L2TCACTL_FLM_CLEAN, V3D_L2TCACTL_FLM));
	if (!PollUntilClear ((uintptr) V3D_CORE0_BASE + V3D_CTL_L2TCACTL,
			     V3D_L2TCACTL_L2TFLS, 100000))
	{
		CLogger::Get ()->Write (FromV3D, LogError, "Timeout waiting for L2T clean");
		return FALSE;
	}

	return TRUE;
}

boolean CV3DDevice::ConnectIRQs (void)
{
	if (m_pInterruptSystem == 0)
	{
		return FALSE;
	}

	m_pInterruptSystem->ConnectIRQ (V3D_IRQ_CORE0, CoreIRQStub, this);

#if !V3D_SINGLE_IRQ_LINE
	m_pInterruptSystem->ConnectIRQ (V3D_IRQ_HUB, HubIRQStub, this);
#endif

	m_bIrqConnected = TRUE;
	return TRUE;
}

void CV3DDevice::DisconnectIRQs (void)
{
	if (!m_bIrqConnected || m_pInterruptSystem == 0)
	{
		return;
	}

	m_pInterruptSystem->DisconnectIRQ (V3D_IRQ_CORE0);

#if !V3D_SINGLE_IRQ_LINE
	m_pInterruptSystem->DisconnectIRQ (V3D_IRQ_HUB);
#endif

	m_bIrqConnected = FALSE;
}

void CV3DDevice::EnableHardwareIRQs (void)
{
	const u32 nCoreMask = V3D_CORE_IRQS (m_Info.nVer);
	const u32 nHubMask  = V3D_HUB_IRQS (m_Info.nVer);

	WriteCore0 (V3D_CTL_INT_CLR, nCoreMask);
	WriteHub (V3D_HUB_INT_CLR, nHubMask);

	WriteCore0 (V3D_CTL_INT_MSK_SET, ~nCoreMask);
	WriteCore0 (V3D_CTL_INT_MSK_CLR, nCoreMask);

	WriteHub (V3D_HUB_INT_MSK_SET, ~nHubMask);
	WriteHub (V3D_HUB_INT_MSK_CLR, nHubMask);
}

void CV3DDevice::DisableHardwareIRQs (void)
{
	WriteCore0 (V3D_CTL_INT_MSK_SET, ~0U);
	WriteHub (V3D_HUB_INT_MSK_SET, ~0U);

	WriteCore0 (V3D_CTL_INT_CLR, V3D_CORE_IRQS (m_Info.nVer));
	WriteHub (V3D_HUB_INT_CLR, V3D_HUB_IRQS (m_Info.nVer));
}

void CV3DDevice::CoreIRQStub (void *pParam)
{
	((CV3DDevice *) pParam)->CoreIRQHandler ();
}

void CV3DDevice::HubIRQStub (void *pParam)
{
	((CV3DDevice *) pParam)->HubIRQHandler ();
}

void CV3DDevice::CoreIRQHandler (void)
{
	const u32 nSts = ReadCore0 (V3D_CTL_INT_STS);
	if (nSts != 0U)
	{
		WriteCore0 (V3D_CTL_INT_CLR, nSts);

		if ((nSts & V3D_INT_OUTOMEM) != 0U)
		{
			m_bBinnerOOM = TRUE;
			m_nOomIrqCount = m_nOomIrqCount + 1U;
		}
		if ((nSts & V3D_INT_FLDONE) != 0U)
		{
			m_bBinDone = TRUE;
			m_nBinIrqCount = m_nBinIrqCount + 1U;
		}
		if ((nSts & V3D_INT_FRDONE) != 0U)
		{
			m_bRenderDone = TRUE;
			m_nRenderIrqCount = m_nRenderIrqCount + 1U;
		}
		if ((nSts & V3D_INT_CSDDONE (m_Info.nVer)) != 0U)
		{
			m_bCsdDone = TRUE;
			m_nCsdIrqCount = m_nCsdIrqCount + 1U;
		}
		if (m_Info.nVer < V3D_GEN_71 && (nSts & V3D_INT_GMPV) != 0U)
		{
			m_nErrorIrqCount = m_nErrorIrqCount + 1U;
		}
	}

#if V3D_SINGLE_IRQ_LINE
	// BCM2711 wires hub and core0 to the same GIC SPI; always inspect hub too.
	HubIRQHandler ();
#endif
}

void CV3DDevice::HubIRQHandler (void)
{
	const u32 nSts = ReadHub (V3D_HUB_INT_STS);
	if (nSts == 0U)
	{
		return;
	}

	WriteHub (V3D_HUB_INT_CLR, nSts);

	if ((nSts & V3D_HUB_INT_TFUC) != 0U)
	{
		m_bTfuDone = TRUE;
		m_nTfuIrqCount = m_nTfuIrqCount + 1U;
	}

	const u32 nMmuErr = V3D_HUB_INT_MMU_WRV | V3D_HUB_INT_MMU_PTI | V3D_HUB_INT_MMU_CAP;
	if ((nSts & nMmuErr) != 0U)
	{
		m_nLastMmuFaultId   = ReadHub (V3D_MMU_VIO_ID);
		m_nLastMmuFaultAddr = ReadHub (V3D_MMU_VIO_ADDR);
		m_nLastMmuFaultSts  = nSts;
		m_nMmuFaultCount    = m_nMmuFaultCount + 1U;

		// Re-write MMU_CTL to acknowledge the latched fault status bits.
		WriteHub (V3D_MMU_CTL, ReadHub (V3D_MMU_CTL));
	}

	if (m_Info.nVer >= V3D_GEN_71 && (nSts & V3D_V7_HUB_INT_GMPV) != 0U)
	{
		m_nErrorIrqCount = m_nErrorIrqCount + 1U;
	}
}

boolean CV3DDevice::HandleBinnerOOM (u32 *pOomHandles, u32 *pOomCount)
{
	if (pOomHandles == 0 || pOomCount == 0 || *pOomCount >= V3D_MAX_OOM_BOS)
	{
		return FALSE;
	}

	TV3DBufferObject OomBO;
	if (!CreateBO (256U * 1024U, &OomBO))
	{
		return FALSE;
	}

	pOomHandles[*pOomCount] = OomBO.nHandle;
	(*pOomCount)++;

	WriteCore0 (V3D_PTB_BPOA, OomBO.nGpuOffset);
	WriteCore0 (V3D_PTB_BPOS, OomBO.nSize);
	return TRUE;
}

boolean CV3DDevice::WaitForFlag (volatile boolean *pFlag, unsigned nTimeoutMs,
				 boolean bHandleOOM, u32 *pOomHandles, u32 *pOomCount)
{
	const u64 nTimeoutUs = (u64) nTimeoutMs * 1000ULL;
	const u64 nStart     = CTimer::GetClockTicks64 ();

	while (!(*pFlag))
	{
		if (bHandleOOM && m_bBinnerOOM)
		{
			m_bBinnerOOM = FALSE;
			if (!HandleBinnerOOM (pOomHandles, pOomCount))
			{
				CLogger::Get ()->Write (FromV3D, LogError, "Binner OOM allocation failed");
				return FALSE;
			}
		}

		if ((CTimer::GetClockTicks64 () - nStart) >= nTimeoutUs)
		{
			return FALSE;
		}

		DataMemBarrier ();
	}

	return TRUE;
}

boolean CV3DDevice::SubmitCL (const TV3DSubmitCL &Args, unsigned nTimeoutMs)
{
	if (!m_bInitialized)
	{
		return FALSE;
	}

	u32 OomHandles[V3D_MAX_OOM_BOS];
	u32 nOomCount = 0U;
	boolean bOk   = TRUE;

	if (Args.nBclStart != Args.nBclEnd)
	{
		m_bBinDone   = FALSE;
		m_bBinnerOOM = FALSE;
		WriteCore0 (V3D_PTB_BPOS, 0U);
		InvalidateCaches ();

		if (Args.nQma != 0U)
		{
			WriteCore0 (V3D_CLE_CT0QMA, Args.nQma);
			WriteCore0 (V3D_CLE_CT0QMS, Args.nQms);
		}
		if (Args.nQts != 0U)
		{
			WriteCore0 (V3D_CLE_CT0QTS, V3D_CLE_CT0QTS_ENABLE | Args.nQts);
		}

		DataSyncBarrier ();
		WriteCore0 (V3D_CLE_CT0QBA, Args.nBclStart);
		WriteCore0 (V3D_CLE_CT0QEA, Args.nBclEnd);

		if (!WaitForFlag (&m_bBinDone, nTimeoutMs, TRUE, OomHandles, &nOomCount))
		{
			CLogger::Get ()->Write (FromV3D, LogError, "BCL timeout (CT0CS=0x%08x)",
						ReadCore0 (V3D_CLE_CT0CS));
			Reset ();
			bOk = FALSE;
		}
	}

	if (bOk && Args.nRclStart != Args.nRclEnd)
	{
		m_bRenderDone = FALSE;
		InvalidateCaches ();

		DataSyncBarrier ();
		WriteCore0 (V3D_CLE_CT1QBA, Args.nRclStart);
		WriteCore0 (V3D_CLE_CT1QEA, Args.nRclEnd);

		if (!WaitForFlag (&m_bRenderDone, nTimeoutMs))
		{
			CLogger::Get ()->Write (FromV3D, LogError, "RCL timeout (CT1CS=0x%08x)",
						ReadCore0 (V3D_CLE_CT1CS));
			Reset ();
			bOk = FALSE;
		}
	}

	if (bOk && (Args.nFlags & V3D_SUBMIT_CL_FLUSH_CACHE) != 0U)
	{
		if (!CleanCaches ())
		{
			bOk = FALSE;
		}
	}

	for (u32 i = 0U; i < nOomCount; ++i)
	{
		DestroyBO (OomHandles[i]);
	}

	return bOk;
}

boolean CV3DDevice::SubmitTFU (const TV3DSubmitTFU &Args, unsigned nTimeoutMs)
{
	if (!m_bInitialized || !m_Info.bHasTFU)
	{
		return FALSE;
	}

	const u32 nVer = m_Info.nVer;
	m_bTfuDone = FALSE;

	WriteHub (V3D_TFU_IIA (nVer), Args.nIia);
	WriteHub (V3D_TFU_IIS (nVer), Args.nIis);
	WriteHub (V3D_TFU_ICA (nVer), Args.nIca);
	WriteHub (V3D_TFU_IUA (nVer), Args.nIua);
	WriteHub (V3D_TFU_IOA (nVer), Args.nIoa);
	if (nVer >= V3D_GEN_71)
	{
		WriteHub (V3D_V7_TFU_IOC, Args.nIoc);
	}
	WriteHub (V3D_TFU_IOS (nVer), Args.nIos);
	WriteHub (V3D_TFU_COEF0 (nVer), Args.nCoef[0]);
	if (nVer >= V3D_GEN_71 || (Args.nCoef[0] & V3D_TFU_COEF0_USECOEF) != 0U)
	{
		WriteHub (V3D_TFU_COEF1 (nVer), Args.nCoef[1]);
		WriteHub (V3D_TFU_COEF2 (nVer), Args.nCoef[2]);
		WriteHub (V3D_TFU_COEF3 (nVer), Args.nCoef[3]);
	}

	DataSyncBarrier ();
	WriteHub (V3D_TFU_ICFG (nVer), Args.nIcfg | V3D_TFU_ICFG_IOC);

	if (!WaitForFlag (&m_bTfuDone, nTimeoutMs))
	{
		CLogger::Get ()->Write (FromV3D, LogError, "TFU timeout (TFU_CS=0x%08x)",
					ReadHub (V3D_TFU_CS (nVer)));
		Reset ();
		return FALSE;
	}

	return TRUE;
}

boolean CV3DDevice::SubmitCSD (const TV3DSubmitCSD &Args, unsigned nTimeoutMs)
{
	if (!m_bInitialized || !m_Info.bHasCSD)
	{
		return FALSE;
	}

	// Hardware treats 0 workgroups in any axis as 65536; mirror Linux guard.
	if (V3D_GET_FIELD (Args.nCfg[0], V3D_CSD_QUEUED_CFG0_NUM_WGS_X) == 0U ||
	    V3D_GET_FIELD (Args.nCfg[1], V3D_CSD_QUEUED_CFG1_NUM_WGS_Y) == 0U ||
	    V3D_GET_FIELD (Args.nCfg[2], V3D_CSD_QUEUED_CFG2_NUM_WGS_Z) == 0U)
	{
		return TRUE;
	}

	const u32 nVer  = m_Info.nVer;
	const u32 nCfg0 = V3D_CSD_QUEUED_CFG0 (nVer);

	m_bCsdDone = FALSE;
	InvalidateCaches ();

	for (u32 i = 1U; i <= 6U; ++i)
	{
		WriteCore0 (nCfg0 + 4U * i, Args.nCfg[i]);
	}
	if (nVer >= V3D_GEN_71)
	{
		WriteCore0 (V3D_V7_CSD_QUEUED_CFG7, 0U);
	}

	DataSyncBarrier ();
	WriteCore0 (nCfg0, Args.nCfg[0]);

	if (!WaitForFlag (&m_bCsdDone, nTimeoutMs))
	{
		CLogger::Get ()->Write (FromV3D, LogError, "CSD timeout (CSD_STATUS=0x%08x)",
					ReadCore0 (V3D_CSD_STATUS));
		Reset ();
		return FALSE;
	}

	return CleanCaches ();
}

boolean CV3DDevice::GetParam (TV3DParam Param, u64 *pValue) const
{
	if (!m_bInitialized || pValue == 0)
	{
		return FALSE;
	}

	switch (Param)
	{
	case V3D_PARAM_UIFCFG:		*pValue = ReadHub (V3D_HUB_UIFCFG);		return TRUE;
	case V3D_PARAM_HUB_IDENT1:	*pValue = ReadHub (V3D_HUB_IDENT1);		return TRUE;
	case V3D_PARAM_HUB_IDENT2:	*pValue = ReadHub (V3D_HUB_IDENT2);		return TRUE;
	case V3D_PARAM_HUB_IDENT3:	*pValue = ReadHub (V3D_HUB_IDENT3);		return TRUE;
	case V3D_PARAM_CORE0_IDENT0:	*pValue = ReadCore0 (V3D_CTL_IDENT0);		return TRUE;
	case V3D_PARAM_CORE0_IDENT1:	*pValue = ReadCore0 (V3D_CTL_IDENT1);		return TRUE;
	case V3D_PARAM_CORE0_IDENT2:	*pValue = ReadCore0 (V3D_CTL_IDENT2);		return TRUE;
	case V3D_PARAM_SUPPORTS_TFU:	*pValue = m_Info.bHasTFU ? 1ULL : 0ULL;		return TRUE;
	case V3D_PARAM_SUPPORTS_CSD:	*pValue = m_Info.bHasCSD ? 1ULL : 0ULL;		return TRUE;
	case V3D_PARAM_SUPPORTS_CACHE_FLUSH: *pValue = 1ULL;				return TRUE;
	case V3D_PARAM_SUPPORTS_PERFMON: *pValue = 0ULL;				return TRUE;
	case V3D_PARAM_SUPPORTS_MULTISYNC_EXT: *pValue = 0ULL;				return TRUE;
	case V3D_PARAM_SUPPORTS_CPU_QUEUE: *pValue = 0ULL;				return TRUE;
	case V3D_PARAM_MAX_PERF_COUNTERS: *pValue = 0ULL;				return TRUE;
	case V3D_PARAM_SUPPORTS_SUPER_PAGES: *pValue = 1ULL;				return TRUE;
	case V3D_PARAM_GLOBAL_RESET_COUNTER:
	case V3D_PARAM_CONTEXT_RESET_COUNTER:
		*pValue = m_nResetCounter;
		return TRUE;
	default:
		return FALSE;
	}
}

boolean CV3DDevice::RunSelfTest (TV3DSelfTestResult *pResult)
{
	TV3DSelfTestResult Res;
	memset (&Res, 0, sizeof Res);

	if (!m_bInitialized)
	{
		if (pResult != 0)
		{
			*pResult = Res;
		}
		return FALSE;
	}

	// 1. Verify hardware identification registers.
	Res.bIdentOK = (m_Info.nVer == V3D_EXPECTED_GEN) &&
		       (m_Info.nCores >= 1U) &&
		       (m_Info.nQpus >= 1U) &&
		       m_Info.bHasMMU;

	// 2. Verify internal GPU cache invalidation and clean cycles complete.
	InvalidateCaches ();
	Res.bCacheOK = CleanCaches ();

	// 3. Verify BO allocation, BIGPAGE + 4K PTE insertion, MMU flush, and cleanup.
	TV3DBufferObject BoBig;
	TV3DBufferObject BoSmall;
	boolean bBoBigOk   = CreateBO (65536U, &BoBig);
	boolean bBoSmallOk = bBoBigOk && CreateBO (4096U, &BoSmall);

	if (bBoBigOk && bBoSmallOk)
	{
		const u32 nBigPte   = m_pPageTable[BoBig.nStartPage];
		const u32 nSmallPte = m_pPageTable[BoSmall.nStartPage];
		const boolean bPteOk =
			(BoBig.nGpuOffset != 0U) &&
			(BoSmall.nGpuOffset != 0U) &&
			(BoBig.nGpuOffset != BoSmall.nGpuOffset) &&
			((nBigPte & (V3D_PTE_VALID | V3D_PTE_WRITEABLE | V3D_PTE_BIGPAGE)) ==
			 (V3D_PTE_VALID | V3D_PTE_WRITEABLE | V3D_PTE_BIGPAGE)) &&
			((nSmallPte & (V3D_PTE_VALID | V3D_PTE_WRITEABLE)) ==
			 (V3D_PTE_VALID | V3D_PTE_WRITEABLE));

		boolean bFreeOk = DestroyBO (BoSmall.nHandle) && DestroyBO (BoBig.nHandle);
		boolean bCleared = (m_pPageTable[BoBig.nStartPage] == 0U) &&
				   (m_pPageTable[BoSmall.nStartPage] == 0U);

		Res.bMmuBoOK = bPteOk && bFreeOk && bCleared;
	}
	else
	{
		if (bBoSmallOk)
		{
			DestroyBO (BoSmall.nHandle);
		}
		if (bBoBigOk)
		{
			DestroyBO (BoBig.nHandle);
		}
		Res.bMmuBoOK = FALSE;
	}

	// 4. Verify live GIC interrupt routing for core0 (FRDONE) and hub (TFUC).
	const u32 nPrevRenderIrq = m_nRenderIrqCount;
	m_bRenderDone = FALSE;
	WriteCore0 (V3D_CTL_INT_SET, V3D_INT_FRDONE);
	Res.bCoreIrqOK = WaitForFlag (&m_bRenderDone, 200) &&
			 (m_nRenderIrqCount == nPrevRenderIrq + 1U);

	const u32 nPrevTfuIrq = m_nTfuIrqCount;
	m_bTfuDone = FALSE;
	WriteHub (V3D_HUB_INT_SET, V3D_HUB_INT_TFUC);
	Res.bHubIrqOK = WaitForFlag (&m_bTfuDone, 200) &&
			(m_nTfuIrqCount == nPrevTfuIrq + 1U);

	Res.nMmuFaults = m_nMmuFaultCount;
	Res.nErrorIrqs = m_nErrorIrqCount;

	if (pResult != 0)
	{
		*pResult = Res;
	}

	return Res.bIdentOK && Res.bCacheOK && Res.bMmuBoOK &&
	       Res.bCoreIrqOK && Res.bHubIrqOK &&
	       (Res.nMmuFaults == 0U) && (Res.nErrorIrqs == 0U);
}

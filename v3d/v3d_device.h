//
// v3d_device.h
//
// Bare-metal Broadcom V3D GPU driver for Raspberry Pi 4 (V3D 4.2 / BCM2711)
// and Raspberry Pi 5 (V3D 7.1 / BCM2712).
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
#ifndef _v3d_v3d_device_h
#define _v3d_v3d_device_h

#include <circle/interrupt.h>
#include <circle/timer.h>
#include <circle/types.h>
#include <v3d/v3d_regs.h>
#include <v3d/v3d_uapi.h>

#define V3D_MAX_BOS		4096U
#define V3D_MAX_VA_SPANS	2048U
#define V3D_MAX_POOL_SPANS	2048U
#define V3D_MAX_OOM_BOS		16U

struct TV3DHardwareInfo
{
	u32	nVer;			// e.g. 42 (V3D 4.2), 71 (V3D 7.1)
	u32	nRev;			// IP revision (HUB_IDENT3.IPREV)
	u32	nCores;			// Number of V3D cores
	u32	nHosts;			// Number of hosts
	u32	nSlices;		// Core0 slice count
	u32	nQpus;			// Core0 QPU count
	u32	nTmus;			// Core0 TMU count
	u32	nVpmSizeKB;		// Core0 VPM size in KiB
	u32	nL3CacheKB;		// Hub L3 cache size in KiB
	u32	nPaWidth;		// MMU physical address width (bits)
	u32	nVaWidth;		// MMU virtual address width (bits)
	u32	nMmuVersion;		// MMU hardware version
	u32	nClockRateHz;		// Active V3D clock rate (Hz)
	u32	nClockMinHz;		// Firmware min V3D clock (Hz)
	u32	nClockMaxHz;		// Firmware max V3D clock (Hz)
	u32	nHubIdent0;
	u32	nHubIdent1;
	u32	nHubIdent2;
	u32	nHubIdent3;
	u32	nHubUifCfg;
	u32	nCore0Ident0;
	u32	nCore0Ident1;
	u32	nCore0Ident2;
	boolean	bHasMMU;
	boolean	bHasTFU;
	boolean	bHasL3C;
	boolean	bHasCSD;
};

struct TV3DBufferObject
{
	u32	nHandle;		// 1-based handle (0 = unused)
	u32	nStartPage;		// Start page in V3D 4 GiB VA space
	u32	nPageCount;		// Size in 4 KiB pages
	u32	nSize;			// Byte size (multiple of 4 KiB)
	u32	nGpuOffset;		// GPU virtual address (nStartPage << 12)
	u32	nPoolStartPage;		// Start page inside WC pool (if bNonCacheable)
	void   *pRawAlloc;		// Backing heap pointer (0 if imported or pooled)
	void   *pCpuAddr;		// 4 KiB+ aligned CPU pointer (VA == PA)
	boolean	bImported;		// TRUE if backed by external memory
	boolean	bNonCacheable;		// TRUE if backed by Normal-NC (Write-Combine) pool
};

struct TV3DSelfTestResult
{
	boolean	bIdentOK;
	boolean	bCacheOK;
	boolean	bMmuBoOK;
	boolean	bCoreIrqOK;
	boolean	bHubIrqOK;
	u32	nMmuFaults;
	u32	nErrorIrqs;
};

class CV3DDevice
{
public:
	CV3DDevice (CInterruptSystem *pInterruptSystem);
	~CV3DDevice (void);

	// Power on V3D, configure MMU, connect GIC IRQs, and identify hardware.
	boolean Initialize (void);

	// Gracefully idle GPU, disable IRQs, and release resources.
	void Shutdown (void);

	// Full hardware reset (used on job timeout / hang recovery).
	boolean Reset (void);

	// Hardware identification snapshot populated during Initialize().
	const TV3DHardwareInfo &GetHardwareInfo (void) const { return m_Info; }

	// Change V3D GPU clock rate via firmware mailbox (returns actual Hz, or 0 on error).
	u32 SetClockRate (u32 nRateHz);

	// Direct UAPI query matching DRM_IOCTL_V3D_GET_PARAM.
	boolean GetParam (TV3DParam Param, u64 *pValue) const;

	// Buffer Object lifecycle & GPU MMU mapping.
	boolean CreateBO (u32 nSize, TV3DBufferObject *pOutBO);
	boolean ImportExternalBO (void *pPhysAlignedAddr, u32 nSize, TV3DBufferObject *pOutBO);
	boolean DestroyBO (u32 nHandle);
	const TV3DBufferObject *LookupBO (u32 nHandle) const;

	// Explicit ARM data-cache maintenance for non-coherent GPU RAM.
	void SyncBOForGPU (const TV3DBufferObject &BO) const;
	void SyncBOForCPU (const TV3DBufferObject &BO) const;

	// V3D internal cache & MMU operations.
	boolean FlushMMU (void);
	void InvalidateCaches (void);
	boolean CleanCaches (void);

	// Synchronous hardware job submissions (IRQ-driven with timeout).
	boolean SubmitCL (const TV3DSubmitCL &Args, unsigned nTimeoutMs = 2000);
	boolean SubmitTFU (const TV3DSubmitTFU &Args, unsigned nTimeoutMs = 2000);
	boolean SubmitCSD (const TV3DSubmitCSD &Args, unsigned nTimeoutMs = 2000);

	// Phase-0 hardware verification: ID, caches, MMU/BO, and real GIC IRQs.
	boolean RunSelfTest (TV3DSelfTestResult *pResult = 0);

	// Write-Combine (Normal-NC) BO pool status and standalone MMU remap self-test.
	boolean IsWcPoolActive (void) const { return m_bWcPoolReady; }
	boolean SelfTestWcPool (void);

	// Diagnostics / counters.
	u32 GetResetCounter (void) const { return m_nResetCounter; }
	u32 GetBinIrqCount (void) const { return m_nBinIrqCount; }
	u32 GetRenderIrqCount (void) const { return m_nRenderIrqCount; }
	u32 GetTfuIrqCount (void) const { return m_nTfuIrqCount; }
	u32 GetCsdIrqCount (void) const { return m_nCsdIrqCount; }
	u32 GetOomIrqCount (void) const { return m_nOomIrqCount; }
	u32 GetMmuFaultCount (void) const { return m_nMmuFaultCount; }
	u32 GetLastMmuFaultAddr (void) const { return m_nLastMmuFaultAddr; }
	u32 GetLastMmuFaultId (void) const { return m_nLastMmuFaultId; }
	u32 GetLastMmuFaultStatus (void) const { return m_nLastMmuFaultSts; }
	u32 GetSubmitClCount (void) const { return m_nSubmitClCount; }
	u32 GetCreateBoCount (void) const { return m_nCreateBoCount; }
	u32 GetActiveBoCount (void) const { return m_nActiveBoCount; }
	u64 GetTotalBclUs (void) const { return m_nTotalBclUs; }
	u64 GetTotalRclUs (void) const { return m_nTotalRclUs; }
	u64 GetTotalCleanUs (void) const { return m_nTotalCleanUs; }
	u64 GetTotalMmuFlushUs (void) const { return m_nTotalMmuFlushUs; }

	// Low-level MMIO accessors (for diagnostics and bring-up inspection).
	u32 ReadHub (u32 nOffset) const;
	void WriteHub (u32 nOffset, u32 nValue) const;
	u32 ReadCore0 (u32 nOffset) const;
	void WriteCore0 (u32 nOffset, u32 nValue) const;
	u32 ReadSMS (u32 nOffset) const;
	void WriteSMS (u32 nOffset, u32 nValue) const;

private:
	struct TVASpan
	{
		u32	nStartPage;
		u32	nPageCount;
	};

	boolean EnableClock (void);
	boolean SetClockState (boolean bEnable);
	boolean PowerOnHardware (void);
	boolean PowerOffHardware (void);
	boolean ResumeSMS (void);
	boolean ResetSMS (void);
	boolean SuspendSMS (void);
	void IdleAXI (void);
	void InitHardwareState (void);

	boolean InitMMU (void);
	boolean ProgramMMUPageTable (void);
	boolean InsertPTEs (u32 nStartPage, uintptr ulPhysAddr, u32 nSize);
	boolean RemovePTEs (u32 nStartPage, u32 nPageCount);

	void InitVAAllocator (void);
	boolean AllocVA (u32 nPageCount, u32 nAlignPages, u32 *pOutStartPage);
	void FreeVA (u32 nStartPage, u32 nPageCount);

	void InitWcPool (void);
	void ShutdownWcPool (void);
	static boolean AllocSpan (TVASpan *pSpans, u32 *pSpanCount, u32 nMaxSpans,
				  u32 nPageCount, u32 nAlignPages, u32 *pOutStartPage);
	static void FreeSpan (TVASpan *pSpans, u32 *pSpanCount, u32 nMaxSpans,
			      u32 nStartPage, u32 nPageCount);

	boolean ConnectIRQs (void);
	void DisconnectIRQs (void);
	void EnableHardwareIRQs (void);
	void DisableHardwareIRQs (void);

	boolean HandleBinnerOOM (u32 *pOomHandles, u32 *pOomCount);
	boolean WaitForFlag (volatile boolean *pFlag, unsigned nTimeoutMs,
			     boolean bHandleOOM = FALSE,
			     u32 *pOomHandles = 0, u32 *pOomCount = 0);

	static void CoreIRQStub (void *pParam);
	static void HubIRQStub (void *pParam);
	void CoreIRQHandler (void);
	void HubIRQHandler (void);

private:
	CInterruptSystem       *m_pInterruptSystem;
	boolean			m_bInitialized;
	boolean			m_bIrqConnected;

	TV3DHardwareInfo	m_Info;

	// V3D MMU page table (4 MiB contiguous, >= 4 KiB aligned) & scratch page (4 KiB)
	void		       *m_pPageTableRaw;
	u32		       *m_pPageTable;
	void		       *m_pScratchRaw;
	void		       *m_pScratchPage;

	// Write-Combine (Normal Non-Cacheable) BO pool for zero-flush GPU coherency
	void		       *m_pWcPoolRaw;
	u8		       *m_pWcPoolBase;
	u32			m_nWcPoolPages;
	boolean			m_bWcPoolReady;
	TVASpan		       *m_pPoolFreeSpans;
	u32			m_nPoolFreeSpanCount;

	// GPU VA space free list and BO table (heap-allocated so CV3DDevice stays
	// small enough to live inside CKernel on Circle's 128 KiB main stack)
	TVASpan		       *m_pFreeSpans;
	u32			m_nFreeSpanCount;
	u32			m_nNextBoHint;
	TV3DBufferObject       *m_pBOs;

	// IRQ completion flags and diagnostic counters
	volatile boolean	m_bBinDone;
	volatile boolean	m_bRenderDone;
	volatile boolean	m_bTfuDone;
	volatile boolean	m_bCsdDone;
	volatile boolean	m_bBinnerOOM;

	volatile u32		m_nBinIrqCount;
	volatile u32		m_nRenderIrqCount;
	volatile u32		m_nTfuIrqCount;
	volatile u32		m_nCsdIrqCount;
	volatile u32		m_nOomIrqCount;
	volatile u32		m_nMmuFaultCount;
	volatile u32		m_nErrorIrqCount;
	volatile u32		m_nLastMmuFaultAddr;
	volatile u32		m_nLastMmuFaultId;
	volatile u32		m_nLastMmuFaultSts;

	u32			m_nResetCounter;
	u32			m_nSubmitClCount;
	u32			m_nCreateBoCount;
	u32			m_nActiveBoCount;
	u64			m_nTotalBclUs;
	u64			m_nTotalRclUs;
	u64			m_nTotalCleanUs;
	u64			m_nTotalMmuFlushUs;
};

#endif

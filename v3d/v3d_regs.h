//
// v3d_regs.h
//
// Broadcom V3D (VideoCore VI / VII) hardware register definitions and
// BCM2711 (Raspberry Pi 4) / BCM2712 (Raspberry Pi 5) SoC integration constants.
//
// Register offsets and bitfields are derived from the Linux kernel V3D driver
// (drivers/gpu/drm/v3d/v3d_regs.h, drivers/pmdomain/bcm/bcm2835-power.c,
// arch/arm/boot/dts/broadcom/bcm2711.dtsi, arch/arm64/boot/dts/broadcom/bcm2712.dtsi),
// licensed under GPL-2.0+.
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
#ifndef _v3d_v3d_regs_h
#define _v3d_v3d_regs_h

#include <circle/types.h>
#include <circle/bcm2835.h>
#include <circle/bcm2835int.h>

#if RASPPI < 4
	#error V3D driver requires Raspberry Pi 4 (BCM2711) or newer.
#endif

//
// Bit helpers (explicit u32 to avoid sign/conversion warnings)
//
#define V3D_BIT(n)			(1U << (n))
#define V3D_MASK(high, low)		((((1ULL << ((high) - (low) + 1U)) - 1ULL) << (low)))
#define V3D_GET_FIELD(word, field)	(((u32)(word) & (u32)(field##_MASK)) >> (field##_SHIFT))
#define V3D_SET_FIELD(value, field)	(((u32)(value) << (field##_SHIFT)) & (u32)(field##_MASK))

//
// V3D generation numbers (TVER * 10 + REV)
//
#define V3D_GEN_33			33U
#define V3D_GEN_41			41U
#define V3D_GEN_42			42U	// BCM2711 (Raspberry Pi 4 / 400 / CM4)
#define V3D_GEN_71			71U	// BCM2712 (Raspberry Pi 5 / 500 / CM5)

//
// SoC MMIO base addresses and GIC IRQs
//
#if RASPPI == 4

// bcm2711.dtsi: scb ranges map 0x7c000000 -> 0xfc000000
#define V3D_HUB_BASE			0xFEC00000UL
#define V3D_CORE0_BASE			0xFEC04000UL
#define V3D_SMS_BASE			0UL		// Not present on BCM2711

// bcm2711.dtsi: pm @ 0x7e100000, asb @ 0x7e00a000, rpivid_asb @ 0x7ec11000
#define V3D_PM_BASE			(ARM_IO_BASE + 0x100000UL)
#define V3D_RPIVID_ASB_BASE		0xFEC11000UL

// bcm2711.dtsi: single shared GIC SPI 74 for core0 + hub
#define V3D_IRQ_CORE0			GIC_SPI (74)
#define V3D_IRQ_HUB			0U
#define V3D_SINGLE_IRQ_LINE		1

#define V3D_EXPECTED_GEN		V3D_GEN_42

#else	// RASPPI >= 5

// bcm2712.dtsi: axi bus (1:1 identity), already inside MEM_IOMEM_AXI in Circle
#define V3D_HUB_BASE			0x1002000000UL
#define V3D_CORE0_BASE			0x1002008000UL
#define V3D_SMS_BASE			0x1002030800UL

// bcm2712.dtsi: soc @ 0x107c000000, pm @ 0x7d200000 -> 0x107d200000
#define V3D_PM_BASE			0x107D200000UL
#define V3D_RPIVID_ASB_BASE		0UL		// No ASB on BCM2712

// bcm2712.dtsi: index 0 = hub (SPI 250), index 1 = core0 (SPI 249)
#define V3D_IRQ_HUB			GIC_SPI (250)
#define V3D_IRQ_CORE0			GIC_SPI (249)
#define V3D_SINGLE_IRQ_LINE		0

#define V3D_EXPECTED_GEN		V3D_GEN_71

#endif

//
// Firmware mailbox clock tags and V3D clock ID
// (include/soc/bcm2835/raspberrypi-firmware.h)
//
#define V3D_PROPTAG_GET_CLOCK_STATE	0x00030001U
#define V3D_PROPTAG_SET_CLOCK_STATE	0x00038001U
#define V3D_CLOCK_ID			5U		// RPI_FIRMWARE_V3D_CLK_ID
#define V3D_CLOCK_STATE_ON		V3D_BIT (0)
#define V3D_CLOCK_STATE_NOT_EXIST	V3D_BIT (1)

//
// Power Management (PM) and Async AXI Bridge (ASB) registers
// (drivers/pmdomain/bcm/bcm2835-power.c)
//
#define V3D_PM_PASSWORD			0x5A000000U
#define V3D_PM_GRAFX			0x10CU		// BCM2711
#define V3D_PM_GRAFX_2712		0x304U		// BCM2712
#define V3D_PM_V3DRSTN			V3D_BIT (6)

#define V3D_ASB_V3D_S_CTRL		0x08U
#define V3D_ASB_V3D_M_CTRL		0x0CU
#define V3D_ASB_AXI_BRDG_ID		0x20U
#define V3D_ASB_BRDG_ID_MAGIC		0x62726467U	// "BRDG"
#define V3D_ASB_REQ_STOP		V3D_BIT (0)
#define V3D_ASB_ACK			V3D_BIT (1)

//
// Hub registers (shared across V3D cores)
//
#define V3D_HUB_AXICFG			0x00000U
#define V3D_HUB_AXICFG_MAX_LEN_MASK	V3D_MASK (3, 0)
#define V3D_HUB_AXICFG_MAX_LEN_SHIFT	0U
#define V3D_HUB_UIFCFG			0x00004U
#define V3D_HUB_IDENT0			0x00008U

#define V3D_HUB_IDENT1			0x0000CU
#define V3D_HUB_IDENT1_WITH_MSO		V3D_BIT (19)
#define V3D_HUB_IDENT1_WITH_TSY		V3D_BIT (18)
#define V3D_HUB_IDENT1_WITH_TFU		V3D_BIT (17)
#define V3D_HUB_IDENT1_WITH_L3C		V3D_BIT (16)
#define V3D_HUB_IDENT1_NHOSTS_MASK	V3D_MASK (15, 12)
#define V3D_HUB_IDENT1_NHOSTS_SHIFT	12U
#define V3D_HUB_IDENT1_NCORES_MASK	V3D_MASK (11, 8)
#define V3D_HUB_IDENT1_NCORES_SHIFT	8U
#define V3D_HUB_IDENT1_REV_MASK		V3D_MASK (7, 4)
#define V3D_HUB_IDENT1_REV_SHIFT	4U
#define V3D_HUB_IDENT1_TVER_MASK	V3D_MASK (3, 0)
#define V3D_HUB_IDENT1_TVER_SHIFT	0U

#define V3D_HUB_IDENT2			0x00010U
#define V3D_HUB_IDENT2_WITH_MMU		V3D_BIT (8)
#define V3D_HUB_IDENT2_L3C_NKB_MASK	V3D_MASK (7, 0)
#define V3D_HUB_IDENT2_L3C_NKB_SHIFT	0U

#define V3D_HUB_IDENT3			0x00014U
#define V3D_HUB_IDENT3_IPREV_MASK	V3D_MASK (15, 8)
#define V3D_HUB_IDENT3_IPREV_SHIFT	8U
#define V3D_HUB_IDENT3_IPIDX_MASK	V3D_MASK (7, 0)
#define V3D_HUB_IDENT3_IPIDX_SHIFT	0U

#define V3D_HUB_INT_STS			0x00050U
#define V3D_HUB_INT_SET			0x00054U
#define V3D_HUB_INT_CLR			0x00058U
#define V3D_HUB_INT_MSK_STS		0x0005CU
#define V3D_HUB_INT_MSK_SET		0x00060U
#define V3D_HUB_INT_MSK_CLR		0x00064U
#define V3D_V7_HUB_INT_GMPV		V3D_BIT (6)
#define V3D_HUB_INT_MMU_WRV		V3D_BIT (5)
#define V3D_HUB_INT_MMU_PTI		V3D_BIT (4)
#define V3D_HUB_INT_MMU_CAP		V3D_BIT (3)
#define V3D_HUB_INT_MSO			V3D_BIT (2)
#define V3D_HUB_INT_TFUC		V3D_BIT (1)
#define V3D_HUB_INT_TFUF		V3D_BIT (0)

//
// Texture Formatting Unit (TFU) registers (inside hub)
//
#define V3D_TFU_CS(ver)			(((ver) >= V3D_GEN_71) ? 0x00700U : 0x00400U)
#define V3D_TFU_CS_TFURST		V3D_BIT (31)
#define V3D_TFU_CS_BUSY			V3D_BIT (0)
#define V3D_TFU_SU(ver)			(((ver) >= V3D_GEN_71) ? 0x00704U : 0x00404U)
#define V3D_TFU_ICFG(ver)		(((ver) >= V3D_GEN_71) ? 0x00708U : 0x00408U)
#define V3D_TFU_ICFG_IOC		V3D_BIT (0)
#define V3D_TFU_IIA(ver)		(((ver) >= V3D_GEN_71) ? 0x0070CU : 0x0040CU)
#define V3D_TFU_ICA(ver)		(((ver) >= V3D_GEN_71) ? 0x00710U : 0x00410U)
#define V3D_TFU_IIS(ver)		(((ver) >= V3D_GEN_71) ? 0x00714U : 0x00414U)
#define V3D_TFU_IUA(ver)		(((ver) >= V3D_GEN_71) ? 0x00718U : 0x00418U)
#define V3D_V7_TFU_IOC			0x0071CU
#define V3D_TFU_IOA(ver)		(((ver) >= V3D_GEN_71) ? 0x00720U : 0x0041CU)
#define V3D_TFU_IOS(ver)		(((ver) >= V3D_GEN_71) ? 0x00724U : 0x00420U)
#define V3D_TFU_COEF0(ver)		(((ver) >= V3D_GEN_71) ? 0x00728U : 0x00424U)
#define V3D_TFU_COEF0_USECOEF		V3D_BIT (31)
#define V3D_TFU_COEF1(ver)		(((ver) >= V3D_GEN_71) ? 0x0072CU : 0x00428U)
#define V3D_TFU_COEF2(ver)		(((ver) >= V3D_GEN_71) ? 0x00730U : 0x0042CU)
#define V3D_TFU_COEF3(ver)		(((ver) >= V3D_GEN_71) ? 0x00734U : 0x00430U)

//
// GPU MMU registers (inside hub)
//
#define V3D_MMU_PAGE_SHIFT		12U
#define V3D_MMU_PAGE_SIZE		(1U << V3D_MMU_PAGE_SHIFT)
#define V3D_MMU_PT_ENTRIES		(1024U * 1024U)		// 4 GiB VA / 4 KiB
#define V3D_MMU_PT_SIZE			(V3D_MMU_PT_ENTRIES * sizeof (u32))

#define V3D_PTE_SUPERPAGE		V3D_BIT (31)		// 1 MiB
#define V3D_PTE_BIGPAGE			V3D_BIT (30)		// 64 KiB
#define V3D_PTE_WRITEABLE		V3D_BIT (29)
#define V3D_PTE_VALID			V3D_BIT (28)

#define V3D_MMUC_CONTROL		0x01000U
#define V3D_MMUC_CONTROL_CLEAR(ver)	(((ver) >= V3D_GEN_71) ? V3D_BIT (11) : V3D_BIT (3))
#define V3D_MMUC_CONTROL_FLUSHING	V3D_BIT (2)
#define V3D_MMUC_CONTROL_FLUSH		V3D_BIT (1)
#define V3D_MMUC_CONTROL_ENABLE		V3D_BIT (0)

#define V3D_MMU_CTL			0x01200U
#define V3D_MMU_CTL_CAP_EXCEEDED	V3D_BIT (27)
#define V3D_MMU_CTL_CAP_EXCEEDED_ABORT	V3D_BIT (26)
#define V3D_MMU_CTL_CAP_EXCEEDED_INT	V3D_BIT (25)
#define V3D_MMU_CTL_PT_INVALID		V3D_BIT (20)
#define V3D_MMU_CTL_PT_INVALID_ABORT	V3D_BIT (19)
#define V3D_MMU_CTL_PT_INVALID_INT	V3D_BIT (18)
#define V3D_MMU_CTL_PT_INVALID_ENABLE	V3D_BIT (16)
#define V3D_MMU_CTL_WRITE_VIOLATION	V3D_BIT (12)
#define V3D_MMU_CTL_WRITE_VIO_ABORT	V3D_BIT (11)
#define V3D_MMU_CTL_WRITE_VIO_INT	V3D_BIT (10)
#define V3D_MMU_CTL_TLB_CLEARING	V3D_BIT (7)
#define V3D_MMU_CTL_TLB_STATS_CLEAR	V3D_BIT (3)
#define V3D_MMU_CTL_TLB_CLEAR		V3D_BIT (2)
#define V3D_MMU_CTL_TLB_STATS_ENABLE	V3D_BIT (1)
#define V3D_MMU_CTL_ENABLE		V3D_BIT (0)

#define V3D_MMU_PT_PA_BASE		0x01204U
#define V3D_MMU_HIT			0x01208U
#define V3D_MMU_MISSES			0x0120CU
#define V3D_MMU_STALLS			0x01210U
#define V3D_MMU_ADDR_CAP		0x01214U
#define V3D_MMU_SHOOT_DOWN		0x01218U
#define V3D_MMU_VIO_ID			0x0122CU
#define V3D_MMU_ILLEGAL_ADDR		0x01230U
#define V3D_MMU_ILLEGAL_ADDR_ENABLE	V3D_BIT (31)
#define V3D_MMU_VIO_ADDR		0x01234U

#define V3D_MMU_DEBUG_INFO		0x01238U
#define V3D_MMU_PA_WIDTH_MASK		V3D_MASK (11, 8)
#define V3D_MMU_PA_WIDTH_SHIFT		8U
#define V3D_MMU_VA_WIDTH_MASK		V3D_MASK (7, 4)
#define V3D_MMU_VA_WIDTH_SHIFT		4U
#define V3D_MMU_VERSION_MASK		V3D_MASK (3, 0)
#define V3D_MMU_VERSION_SHIFT		0U

//
// Per-V3D-core registers (core0)
//
#define V3D_CTL_IDENT0			0x00000U
#define V3D_IDENT0_VER_MASK		V3D_MASK (31, 24)
#define V3D_IDENT0_VER_SHIFT		24U

#define V3D_CTL_IDENT1			0x00004U
#define V3D_IDENT1_VPM_SIZE_MASK	V3D_MASK (31, 28)
#define V3D_IDENT1_VPM_SIZE_SHIFT	28U
#define V3D_IDENT1_NSEM_MASK		V3D_MASK (23, 16)
#define V3D_IDENT1_NSEM_SHIFT		16U
#define V3D_IDENT1_NTMU_MASK		V3D_MASK (15, 12)
#define V3D_IDENT1_NTMU_SHIFT		12U
#define V3D_IDENT1_QUPS_MASK		V3D_MASK (11, 8)
#define V3D_IDENT1_QUPS_SHIFT		8U
#define V3D_IDENT1_NSLC_MASK		V3D_MASK (7, 4)
#define V3D_IDENT1_NSLC_SHIFT		4U
#define V3D_IDENT1_REV_MASK		V3D_MASK (3, 0)
#define V3D_IDENT1_REV_SHIFT		0U

#define V3D_CTL_IDENT2			0x00008U
#define V3D_IDENT2_BCG_INT		V3D_BIT (28)

#define V3D_CTL_SLCACTL			0x00024U
#define V3D_SLCACTL_TVCCS_MASK		V3D_MASK (27, 24)
#define V3D_SLCACTL_TVCCS_SHIFT		24U
#define V3D_SLCACTL_TDCCS_MASK		V3D_MASK (19, 16)
#define V3D_SLCACTL_TDCCS_SHIFT		16U
#define V3D_SLCACTL_UCC_MASK		V3D_MASK (11, 8)
#define V3D_SLCACTL_UCC_SHIFT		8U
#define V3D_SLCACTL_ICC_MASK		V3D_MASK (3, 0)
#define V3D_SLCACTL_ICC_SHIFT		0U

#define V3D_CTL_L2TCACTL		0x00030U
#define V3D_L2TCACTL_TMUWCF		V3D_BIT (8)
#define V3D_L2TCACTL_FLM_FLUSH		0U
#define V3D_L2TCACTL_FLM_CLEAR		1U
#define V3D_L2TCACTL_FLM_CLEAN		2U
#define V3D_L2TCACTL_FLM_MASK		V3D_MASK (2, 1)
#define V3D_L2TCACTL_FLM_SHIFT		1U
#define V3D_L2TCACTL_L2TFLS		V3D_BIT (0)
#define V3D_CTL_L2TFLSTA		0x00034U
#define V3D_CTL_L2TFLEND		0x00038U

#define V3D_CTL_INT_STS			0x00050U
#define V3D_CTL_INT_SET			0x00054U
#define V3D_CTL_INT_CLR			0x00058U
#define V3D_CTL_INT_MSK_STS		0x0005CU
#define V3D_CTL_INT_MSK_SET		0x00060U
#define V3D_CTL_INT_MSK_CLR		0x00064U
#define V3D_INT_CSDDONE(ver)		(((ver) >= V3D_GEN_71) ? V3D_BIT (6) : V3D_BIT (7))
#define V3D_INT_PCTR(ver)		(((ver) >= V3D_GEN_71) ? V3D_BIT (5) : V3D_BIT (6))
#define V3D_INT_GMPV			V3D_BIT (5)
#define V3D_INT_TRFB			V3D_BIT (4)
#define V3D_INT_SPILLUSE		V3D_BIT (3)
#define V3D_INT_OUTOMEM			V3D_BIT (2)
#define V3D_INT_FLDONE			V3D_BIT (1)
#define V3D_INT_FRDONE			V3D_BIT (0)

#define V3D_CORE_IRQS(ver)		((u32)(V3D_INT_OUTOMEM |		\
					       V3D_INT_FLDONE |			\
					       V3D_INT_FRDONE |			\
					       V3D_INT_CSDDONE (ver) |		\
					       ((ver) < V3D_GEN_71 ? V3D_INT_GMPV : 0U)))

#define V3D_HUB_IRQS(ver)		((u32)(V3D_HUB_INT_MMU_WRV |		\
					       V3D_HUB_INT_MMU_PTI |		\
					       V3D_HUB_INT_MMU_CAP |		\
					       V3D_HUB_INT_TFUC |		\
					       ((ver) >= V3D_GEN_71 ? V3D_V7_HUB_INT_GMPV : 0U)))

//
// Control List Executor (CLE) & Primitive Tile Binner (PTB)
//
#define V3D_CLE_CT0CS			0x00100U
#define V3D_CLE_CT1CS			0x00104U
#define V3D_CLE_CT0EA			0x00108U
#define V3D_CLE_CT1EA			0x0010CU
#define V3D_CLE_CT0CA			0x00110U
#define V3D_CLE_CT1CA			0x00114U
#define V3D_CLE_CT0QTS			0x0015CU
#define V3D_CLE_CT0QTS_ENABLE		V3D_BIT (1)
#define V3D_CLE_CT0QBA			0x00160U
#define V3D_CLE_CT1QBA			0x00164U
#define V3D_CLE_CT0QEA			0x00168U
#define V3D_CLE_CT1QEA			0x0016CU
#define V3D_CLE_CT0QMA			0x00170U
#define V3D_CLE_CT0QMS			0x00174U

#define V3D_PTB_BPCA			0x00300U
#define V3D_PTB_BPCS			0x00304U
#define V3D_PTB_BPOA			0x00308U
#define V3D_PTB_BPOS			0x0030CU

//
// GPU Memory Protection (GMP) — in hub on V3D >= 71, in core on V3D < 71
//
#define V3D_GMP_STATUS(ver)		(((ver) >= V3D_GEN_71) ? 0x00600U : 0x00800U)
#define V3D_GMP_STATUS_WR_COUNT_MASK	V3D_MASK (30, 24)
#define V3D_GMP_STATUS_RD_COUNT_MASK	V3D_MASK (22, 16)
#define V3D_GMP_STATUS_CFG_BUSY		V3D_BIT (3)
#define V3D_GMP_CFG(ver)		(((ver) >= V3D_GEN_71) ? 0x00604U : 0x00804U)
#define V3D_GMP_CFG_STOP_REQ		V3D_BIT (1)

//
// Compute Shader Dispatch (CSD)
//
#define V3D_CSD_STATUS			0x00900U
#define V3D_CSD_QUEUED_CFG0(ver)	(((ver) >= V3D_GEN_71) ? 0x00930U : 0x00904U)
#define V3D_CSD_QUEUED_CFG0_NUM_WGS_X_MASK	V3D_MASK (31, 16)
#define V3D_CSD_QUEUED_CFG0_NUM_WGS_X_SHIFT	16U
#define V3D_CSD_QUEUED_CFG1(ver)	(((ver) >= V3D_GEN_71) ? 0x00934U : 0x00908U)
#define V3D_CSD_QUEUED_CFG1_NUM_WGS_Y_MASK	V3D_MASK (31, 16)
#define V3D_CSD_QUEUED_CFG1_NUM_WGS_Y_SHIFT	16U
#define V3D_CSD_QUEUED_CFG2(ver)	(((ver) >= V3D_GEN_71) ? 0x00938U : 0x0090CU)
#define V3D_CSD_QUEUED_CFG2_NUM_WGS_Z_MASK	V3D_MASK (31, 16)
#define V3D_CSD_QUEUED_CFG2_NUM_WGS_Z_SHIFT	16U
#define V3D_V7_CSD_QUEUED_CFG7		0x0094CU

//
// Error status
//
#define V3D_ERR_STAT			0x00F20U

//
// SMS (Secure Mode Switch / Reset Sequencer) — V3D 7.1+ (BCM2712)
//
#define V3D_SMS_REE_CS			0x00000U
#define V3D_SMS_TEE_CS			0x00400U
#define V3D_SMS_POWER_OFF		V3D_BIT (30)
#define V3D_SMS_CLEAR_POWER_OFF		V3D_BIT (29)
#define V3D_SMS_STATE_MASK		V3D_MASK (3, 0)
#define V3D_SMS_STATE_SHIFT		0U
#define V3D_SMS_IDLE			0x0U
#define V3D_SMS_RESET_CMD		0x4U
#define V3D_SMS_ISOLATING_FOR_RESET	0xAU
#define V3D_SMS_RESETTING		0xBU
#define V3D_SMS_POWER_OFF_STATE		0xDU

#endif

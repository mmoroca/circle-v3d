//
// kernel.h — Circle Bare-Metal 5-Scene OpenGL ES 3.0 3D Benchmark
//
#ifndef _v3d_bench_circle_kernel_h
#define _v3d_bench_circle_kernel_h

#include <circle/actled.h>
#include <circle/koptions.h>
#include <circle/devicenameservice.h>
#include <circle/device.h>
#include <circle/chargenerator.h>
#include <circle/bcmframebuffer.h>
#include <circle/cputhrottle.h>
#include <circle/serial.h>
#include <circle/exceptionhandler.h>
#include <circle/interrupt.h>
#include <circle/timer.h>
#include <circle/logger.h>
#include <circle/usb/usbhcidevice.h>
#include <circle/usb/usbkeyboard.h>
#include <circle/input/mouse.h>
#include <circle/types.h>
#include <v3d/v3d_device.h>
#include <v3d/v3d_perf_hud.h>

#include "../bench_core.h"

enum TShutdownMode
{
	ShutdownNone,
	ShutdownHalt,
	ShutdownReboot
};

class CTeeBootLogDevice : public CDevice
{
public:
	CTeeBootLogDevice (CDevice *pSerial, CBcmFrameBuffer *pFB);

	void SetScreenActive (boolean bActive);
	int Write (const void *pBuffer, size_t nCount) override;

private:
	void PutCharOnFB (char ch);

private:
	CDevice         *m_pSerial;
	CBcmFrameBuffer *m_pFB;
	CCharGenerator   m_Font;
	boolean          m_bScreenActive;
	unsigned         m_nCol;
	unsigned         m_nRow;
};

class CKernel
{
public:
	CKernel (void);
	~CKernel (void);

	boolean Initialize (void);
	TShutdownMode Run (void);

private:
	void PollUSBInput (void);
	void DrawResultsOverlay (uint8_t *pBack, uint32_t w, uint32_t h, uint32_t pitch,
				 const char *pRenderer, const char *pVersion,
				 uint32_t armMhz, uint32_t v3dMhz,
				 const TBenchSceneResult results[BENCH_SCENE_COUNT],
				 float compositeScore) const;
	void DrawBannerLine (uint8_t *pBack, uint32_t w, uint32_t h, uint32_t pitch,
			     const char *pMsg) const;

	static void KeyStatusHandlerRaw (unsigned char ucModifiers, const unsigned char RawKeys[6]);
	static void KeyboardRemovedHandler (CDevice *pDevice, void *pContext);
	static void MouseStatusHandler (unsigned nButtons, int nDisplacementX, int nDisplacementY, int nWheelMove);
	static void MouseRemovedHandler (CDevice *pDevice, void *pContext);

private:
	static CKernel		*s_pThis;

	CActLED			m_ActLED;
	CKernelOptions		m_Options;
	CDeviceNameService	m_DeviceNameService;
	CSerialDevice		m_Serial;
	CExceptionHandler	m_ExceptionHandler;
	CInterruptSystem	m_Interrupt;
	CTimer			m_Timer;
	CBcmFrameBuffer		m_FrameBuffer;
	CTeeBootLogDevice	m_BootLog;
	CLogger			m_Logger;
#ifndef QEMU_V3D_MOCK
	CCPUThrottle		m_CPUThrottle;
#endif
	CUSBHCIDevice		m_USBHCI;
	CUSBKeyboardDevice     *m_pKeyboard;
	CMouseDevice	       *m_pMouse;
	boolean			m_bUsbReady;
	CV3DDevice		m_V3D;
	CV3DPerfHud		m_PerfHud;
	CCharGenerator		m_Font;

	unsigned char		m_PrevRawKeys[6];
	volatile int		m_nSceneJumpReq;	// -1 none, 0..4 scene id
	volatile int		m_nSceneStepReq;	// -1 / +1
	volatile boolean	m_bStartBenchReq;
	volatile boolean	m_bCloseResultsReq;
	volatile boolean	m_bToggleHudReq;
	volatile boolean	m_bToggleVsyncReq;
	volatile boolean	m_bToggleTurboReq;
	volatile boolean	m_bTogglePauseReq;
	volatile boolean	m_bResetCamReq;
	volatile boolean	m_bRebootReq;
	volatile int		m_nMouseAccX;
	volatile int		m_nMouseAccY;
	volatile int		m_nMouseAccWheel;
};

#endif

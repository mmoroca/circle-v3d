//
// kernel.h — Full-screen Bare-Metal OpenGL ES 3.0 3D Demo (Circle EGL + Mesa Gallium v3d)
//
#ifndef _v3d_sample_gl3d_kernel_h
#define _v3d_sample_gl3d_kernel_h

#include <circle/actled.h>
#include <circle/koptions.h>
#include <circle/devicenameservice.h>
#include <circle/device.h>
#include <circle/chargenerator.h>
#include <circle/bcmframebuffer.h>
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

enum TShutdownMode
{
	ShutdownNone,
	ShutdownHalt,
	ShutdownReboot
};

// Lightweight logger target that mirrors boot/error logs to both UART and HDMI
// framebuffer buffer 0 (cache-cleaned) until full-screen 3D takes over.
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
	CUSBHCIDevice		m_USBHCI;
	CUSBKeyboardDevice     *m_pKeyboard;
	CMouseDevice	       *m_pMouse;
	boolean			m_bUsbReady;
	CV3DDevice		m_V3D;
	CV3DPerfHud		m_PerfHud;

	unsigned char		m_PrevRawKeys[6];
	volatile boolean	m_bToggleHudReq;
	volatile boolean	m_bToggleVsyncReq;
	volatile boolean	m_bTogglePauseReq;
	volatile boolean	m_bResetCamReq;
	volatile boolean	m_bRebootReq;
	volatile int		m_nMouseAccX;
	volatile int		m_nMouseAccY;
	volatile int		m_nMouseAccWheel;
};

#endif

//
// linux_main.cpp
//
// Native Linux OpenGL ES 3.0 runner for the exact same 5-scene benchmark
// core (../bench_core.cpp) used on Circle bare-metal Raspberry Pi.
//
// Supports two backends (selected at compile time):
//   -DBENCH_BACKEND_DRM : Direct KMS/DRM + GBM + EGL (run from TTY console
//                         without X11/Wayland compositor overhead)
//   -DBENCH_BACKEND_X11 : Standard X11 + EGL window (run on desktop)
//
#include "../bench_core.h"

#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#if defined(BENCH_BACKEND_DRM)
#include <EGL/eglext.h>
#include <poll.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <gbm.h>
#elif defined(BENCH_BACKEND_X11)
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#else
#error "Define either BENCH_BACKEND_DRM or BENCH_BACKEND_X11"
#endif

static uint64_t NowMicros (void)
{
	struct timespec ts;
	clock_gettime (CLOCK_MONOTONIC, &ts);
	return (uint64_t) ts.tv_sec * 1000000ULL + (uint64_t) ts.tv_nsec / 1000ULL;
}

static float ReadLinuxTempC (void)
{
	FILE *f = fopen ("/sys/class/thermal/thermal_zone0/temp", "r");
	if (!f) { return 0.0f; }
	long milli = 0;
	const int n = fscanf (f, "%ld", &milli);
	fclose (f);
	return (n == 1) ? ((float) milli * 0.001f) : 0.0f;
}

static uint32_t ReadLinuxArmMhz (void)
{
	FILE *f = fopen ("/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq", "r");
	if (!f) { return 0U; }
	unsigned long khz = 0UL;
	const int n = fscanf (f, "%lu", &khz);
	fclose (f);
	return (n == 1) ? (uint32_t) (khz / 1000UL) : 0U;
}

struct TWinContext
{
	EGLDisplay dpy;
	EGLSurface surf;
	EGLContext ctx;
	uint32_t   width;
	uint32_t   height;
#if defined(BENCH_BACKEND_DRM)
	int                 drmFd;
	drmModeConnector   *conn;
	drmModeModeInfo     mode;
	uint32_t            crtcId;
	drmModeCrtc        *savedCrtc;
	struct gbm_device  *gbmDev;
	struct gbm_surface *gbmSurf;
	struct gbm_bo      *displayedBo;
	struct gbm_bo      *pendingBo;
	bool                flipPending;
#elif defined(BENCH_BACKEND_X11)
	Display *xDpy;
	Window   xWin;
#endif
};

#if defined(BENCH_BACKEND_DRM)

struct TDrmFb
{
	int      drmFd;
	uint32_t fbId;
};

static void DrmFbDestroyCb (struct gbm_bo *bo, void *data)
{
	(void) bo;
	TDrmFb *fb = (TDrmFb *) data;
	if (fb)
	{
		if (fb->fbId != 0U) { drmModeRmFB (fb->drmFd, fb->fbId); }
		free (fb);
	}
}

static uint32_t GetOrCreateDrmFb (int drmFd, struct gbm_bo *bo)
{
	TDrmFb *fb = (TDrmFb *) gbm_bo_get_user_data (bo);
	if (fb) { return fb->fbId; }

	const uint32_t w      = gbm_bo_get_width (bo);
	const uint32_t h      = gbm_bo_get_height (bo);
	const uint32_t stride = gbm_bo_get_stride (bo);
	const uint32_t handle = gbm_bo_get_handle (bo).u32;

	uint32_t fbId = 0U;
	if (drmModeAddFB (drmFd, w, h, 24, 32, stride, handle, &fbId) != 0)
	{
		return 0U;
	}

	fb = (TDrmFb *) calloc (1, sizeof (*fb));
	if (!fb)
	{
		drmModeRmFB (drmFd, fbId);
		return 0U;
	}
	fb->drmFd = drmFd;
	fb->fbId  = fbId;
	gbm_bo_set_user_data (bo, fb, DrmFbDestroyCb);
	return fbId;
}

static bool OpenDisplay (TWinContext *w, uint32_t reqW, uint32_t reqH, int swapInterval)
{
	(void) reqW;
	(void) reqH;
	memset (w, 0, sizeof (*w));
	w->drmFd = -1;

	const char *cards[] = { "/dev/dri/card1", "/dev/dri/card0", "/dev/dri/card2" };
	drmModeRes *res = 0;
	for (size_t i = 0; i < sizeof (cards) / sizeof (cards[0]); ++i)
	{
		int fd = open (cards[i], O_RDWR | O_CLOEXEC);
		if (fd < 0) { continue; }
		res = drmModeGetResources (fd);
		if (res && res->count_connectors > 0)
		{
			w->drmFd = fd;
			break;
		}
		if (res) { drmModeFreeResources (res); res = 0; }
		close (fd);
	}
	if (w->drmFd < 0 || !res)
	{
		fprintf (stderr, "Error: no KMS/DRM card found (run from TTY console or check /dev/dri/card*)\n");
		return false;
	}

	for (int i = 0; i < res->count_connectors; ++i)
	{
		drmModeConnector *c = drmModeGetConnector (w->drmFd, res->connectors[i]);
		if (c && c->connection == DRM_MODE_CONNECTED && c->count_modes > 0)
		{
			w->conn = c;
			break;
		}
		if (c) { drmModeFreeConnector (c); }
	}
	if (!w->conn)
	{
		fprintf (stderr, "Error: no connected HDMI display found\n");
		drmModeFreeResources (res);
		return false;
	}

	// Pick preferred mode (or requested WxH if matched)
	w->mode = w->conn->modes[0];
	for (int i = 0; i < w->conn->count_modes; ++i)
	{
		if (reqW > 0U && reqH > 0U &&
		    w->conn->modes[i].hdisplay == reqW && w->conn->modes[i].vdisplay == reqH)
		{
			w->mode = w->conn->modes[i];
			break;
		}
		if (w->conn->modes[i].type & DRM_MODE_TYPE_PREFERRED)
		{
			w->mode = w->conn->modes[i];
		}
	}

	drmModeEncoder *enc = w->conn->encoder_id ? drmModeGetEncoder (w->drmFd, w->conn->encoder_id) : 0;
	if (enc && enc->crtc_id)
	{
		w->crtcId = enc->crtc_id;
	}
	else if (res->count_crtcs > 0)
	{
		w->crtcId = res->crtcs[0];
	}
	if (enc) { drmModeFreeEncoder (enc); }
	drmModeFreeResources (res);

	w->savedCrtc = drmModeGetCrtc (w->drmFd, w->crtcId);
	w->width     = w->mode.hdisplay;
	w->height    = w->mode.vdisplay;

	w->gbmDev = gbm_create_device (w->drmFd);
	if (!w->gbmDev)
	{
		fprintf (stderr, "Error: gbm_create_device failed\n");
		return false;
	}

	w->dpy = eglGetPlatformDisplay (EGL_PLATFORM_GBM_KHR, w->gbmDev, 0);
	if (w->dpy == EGL_NO_DISPLAY)
	{
		w->dpy = eglGetDisplay ((EGLNativeDisplayType) w->gbmDev);
	}
	if (w->dpy == EGL_NO_DISPLAY || !eglInitialize (w->dpy, 0, 0))
	{
		fprintf (stderr, "Error: eglInitialize failed (err=0x%x)\n", (unsigned) eglGetError ());
		return false;
	}
	eglBindAPI (EGL_OPENGL_ES_API);

	// Match EGLConfig EGL_NATIVE_VISUAL_ID to the exact GBM format (required by Mesa GBM!)
	static const EGLint kCfgAttribs[] = {
		EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
		EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
		EGL_DEPTH_SIZE, 24, EGL_STENCIL_SIZE, 8,
		EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
		EGL_NONE
	};
	EGLConfig cfgs[64];
	EGLint nCfg = 0;
	if (!eglChooseConfig (w->dpy, kCfgAttribs, cfgs, 64, &nCfg) || nCfg < 1)
	{
		fprintf (stderr, "Error: eglChooseConfig failed (err=0x%x)\n", (unsigned) eglGetError ());
		return false;
	}

	EGLConfig cfg = 0;
	uint32_t gbmFmt = GBM_FORMAT_XRGB8888;
	const uint32_t kPrefFmts[2] = { GBM_FORMAT_XRGB8888, GBM_FORMAT_ARGB8888 };
	for (int f = 0; f < 2 && cfg == 0; ++f)
	{
		for (EGLint i = 0; i < nCfg; ++i)
		{
			EGLint visId = 0;
			if (eglGetConfigAttrib (w->dpy, cfgs[i], EGL_NATIVE_VISUAL_ID, &visId) &&
			    (uint32_t) visId == kPrefFmts[f])
			{
				cfg    = cfgs[i];
				gbmFmt = kPrefFmts[f];
				break;
			}
		}
	}
	if (cfg == 0)
	{
		cfg = cfgs[0];
		EGLint visId = 0;
		if (eglGetConfigAttrib (w->dpy, cfg, EGL_NATIVE_VISUAL_ID, &visId) && visId != 0)
		{
			gbmFmt = (uint32_t) visId;
		}
	}

	w->gbmSurf = gbm_surface_create (w->gbmDev, w->width, w->height,
					 gbmFmt,
					 GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING);
	if (!w->gbmSurf)
	{
		fprintf (stderr, "Error: gbm_surface_create(0x%08x) failed\n", (unsigned) gbmFmt);
		return false;
	}

	static const EGLint kCtxAttribs[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE };
	w->ctx = eglCreateContext (w->dpy, cfg, EGL_NO_CONTEXT, kCtxAttribs);
	if (w->ctx == EGL_NO_CONTEXT)
	{
		fprintf (stderr, "Error: eglCreateContext failed (err=0x%x)\n", (unsigned) eglGetError ());
		return false;
	}
	w->surf = eglCreateWindowSurface (w->dpy, cfg, (EGLNativeWindowType) w->gbmSurf, 0);
	if (w->surf == EGL_NO_SURFACE)
	{
		fprintf (stderr, "Error: eglCreateWindowSurface(fmt=0x%08x) failed (err=0x%x)\n",
			 (unsigned) gbmFmt, (unsigned) eglGetError ());
		return false;
	}
	if (!eglMakeCurrent (w->dpy, w->surf, w->surf, w->ctx))
	{
		fprintf (stderr, "Error: eglMakeCurrent failed (err=0x%x)\n", (unsigned) eglGetError ());
		return false;
	}
	eglSwapInterval (w->dpy, swapInterval);
	return true;
}

static void PageFlipHandler (int fd, unsigned int frame, unsigned int sec,
			     unsigned int usec, void *data)
{
	(void) fd; (void) frame; (void) sec; (void) usec;
	TWinContext *w = (TWinContext *) data;
	if (!w) { return; }
	if (w->displayedBo && w->gbmSurf)
	{
		gbm_surface_release_buffer (w->gbmSurf, w->displayedBo);
	}
	w->displayedBo = w->pendingBo;
	w->pendingBo   = 0;
	w->flipPending = false;
}

static void DrainPageFlipEvents (TWinContext *w, int timeoutMs)
{
	if (!w->flipPending) { return; }
	struct pollfd pfd;
	pfd.fd      = w->drmFd;
	pfd.events  = POLLIN;
	pfd.revents = 0;
	if (poll (&pfd, 1, timeoutMs) > 0 && (pfd.revents & POLLIN))
	{
		drmEventContext ev;
		memset (&ev, 0, sizeof (ev));
		ev.version           = DRM_EVENT_CONTEXT_VERSION;
		ev.page_flip_handler = PageFlipHandler;
		drmHandleEvent (w->drmFd, &ev);
	}
}

static void PresentFrame (TWinContext *w, bool waitVsync)
{
	eglSwapBuffers (w->dpy, w->surf);
	DrainPageFlipEvents (w, waitVsync ? 100 : 0);

	struct gbm_bo *bo = gbm_surface_lock_front_buffer (w->gbmSurf);
	if (!bo) { return; }

	const uint32_t fbId = GetOrCreateDrmFb (w->drmFd, bo);
	if (fbId == 0U)
	{
		gbm_surface_release_buffer (w->gbmSurf, bo);
		return;
	}

	if (w->displayedBo == 0)
	{
		// First frame: set CRTC scanout mode
		if (drmModeSetCrtc (w->drmFd, w->crtcId, fbId, 0, 0,
				    &w->conn->connector_id, 1, &w->mode) == 0)
		{
			w->displayedBo = bo;
		}
		else
		{
			gbm_surface_release_buffer (w->gbmSurf, bo);
		}
		return;
	}

	if (!w->flipPending)
	{
		if (drmModePageFlip (w->drmFd, w->crtcId, fbId,
				     DRM_MODE_PAGE_FLIP_EVENT, w) == 0)
		{
			w->pendingBo   = bo;
			w->flipPending = true;
			if (waitVsync)
			{
				DrainPageFlipEvents (w, 100);
			}
		}
		else
		{
			gbm_surface_release_buffer (w->gbmSurf, bo);
		}
	}
	else
	{
		// Uncapped mailbox behavior: flip already queued for next VSync,
		// release this intermediate front buffer immediately so rendering never stalls.
		gbm_surface_release_buffer (w->gbmSurf, bo);
	}
}

static void CloseDisplay (TWinContext *w)
{
	if (w->flipPending)
	{
		DrainPageFlipEvents (w, 100);
	}
	if (w->pendingBo && w->gbmSurf)
	{
		gbm_surface_release_buffer (w->gbmSurf, w->pendingBo);
		w->pendingBo = 0;
	}
	if (w->displayedBo && w->gbmSurf)
	{
		gbm_surface_release_buffer (w->gbmSurf, w->displayedBo);
		w->displayedBo = 0;
	}
	if (w->dpy != EGL_NO_DISPLAY)
	{
		eglMakeCurrent (w->dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
		if (w->ctx  != EGL_NO_CONTEXT) { eglDestroyContext (w->dpy, w->ctx); }
		if (w->surf != EGL_NO_SURFACE) { eglDestroySurface (w->dpy, w->surf); }
		eglTerminate (w->dpy);
	}
	if (w->savedCrtc && w->conn && w->drmFd >= 0)
	{
		drmModeSetCrtc (w->drmFd, w->savedCrtc->crtc_id, w->savedCrtc->buffer_id,
				w->savedCrtc->x, w->savedCrtc->y,
				&w->conn->connector_id, 1, &w->savedCrtc->mode);
		drmModeFreeCrtc (w->savedCrtc);
	}
	if (w->gbmSurf) { gbm_surface_destroy (w->gbmSurf); }
	if (w->gbmDev)  { gbm_device_destroy (w->gbmDev); }
	if (w->conn)    { drmModeFreeConnector (w->conn); }
	if (w->drmFd >= 0) { close (w->drmFd); }
}

#elif defined(BENCH_BACKEND_X11)

static bool OpenDisplay (TWinContext *w, uint32_t reqW, uint32_t reqH, int swapInterval)
{
	memset (w, 0, sizeof (*w));
	w->width  = (reqW > 0U) ? reqW : 1280U;
	w->height = (reqH > 0U) ? reqH : 720U;

	w->xDpy = XOpenDisplay (0);
	if (!w->xDpy)
	{
		fprintf (stderr, "Error: XOpenDisplay failed (is DISPLAY set?)\n");
		return false;
	}

	Window root = DefaultRootWindow (w->xDpy);
	XSetWindowAttributes swa;
	memset (&swa, 0, sizeof (swa));
	swa.event_mask = ExposureMask | KeyPressMask | StructureNotifyMask;

	w->xWin = XCreateWindow (w->xDpy, root, 0, 0, w->width, w->height, 0,
				 CopyFromParent, InputOutput, CopyFromParent,
				 CWEventMask, &swa);
	XStoreName (w->xDpy, w->xWin, "V3D 5-Scene OpenGL ES 3.0 Benchmark (Linux X11)");
	XMapWindow (w->xDpy, w->xWin);
	XFlush (w->xDpy);

	w->dpy = eglGetDisplay ((EGLNativeDisplayType) w->xDpy);
	if (w->dpy == EGL_NO_DISPLAY || !eglInitialize (w->dpy, 0, 0))
	{
		fprintf (stderr, "Error: eglInitialize failed\n");
		return false;
	}
	eglBindAPI (EGL_OPENGL_ES_API);

	static const EGLint kCfgAttribs[] = {
		EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
		EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
		EGL_DEPTH_SIZE, 24, EGL_STENCIL_SIZE, 8,
		EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
		EGL_NONE
	};
	EGLConfig cfg = 0;
	EGLint nCfg = 0;
	if (!eglChooseConfig (w->dpy, kCfgAttribs, &cfg, 1, &nCfg) || nCfg < 1)
	{
		fprintf (stderr, "Error: eglChooseConfig failed\n");
		return false;
	}

	static const EGLint kCtxAttribs[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE };
	w->ctx  = eglCreateContext (w->dpy, cfg, EGL_NO_CONTEXT, kCtxAttribs);
	w->surf = eglCreateWindowSurface (w->dpy, cfg, (EGLNativeWindowType) w->xWin, 0);
	if (w->ctx == EGL_NO_CONTEXT || w->surf == EGL_NO_SURFACE ||
	    !eglMakeCurrent (w->dpy, w->surf, w->surf, w->ctx))
	{
		fprintf (stderr, "Error: EGL context/surface makeCurrent failed\n");
		return false;
	}
	eglSwapInterval (w->dpy, swapInterval);
	return true;
}

static void PresentFrame (TWinContext *w, bool waitVsync)
{
	(void) waitVsync;
	eglSwapBuffers (w->dpy, w->surf);
	while (XPending (w->xDpy) > 0)
	{
		XEvent ev;
		XNextEvent (w->xDpy, &ev);
	}
}

static void CloseDisplay (TWinContext *w)
{
	if (w->dpy != EGL_NO_DISPLAY)
	{
		eglMakeCurrent (w->dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
		if (w->ctx  != EGL_NO_CONTEXT) { eglDestroyContext (w->dpy, w->ctx); }
		if (w->surf != EGL_NO_SURFACE) { eglDestroySurface (w->dpy, w->surf); }
		eglTerminate (w->dpy);
	}
	if (w->xDpy)
	{
		if (w->xWin) { XDestroyWindow (w->xDpy, w->xWin); }
		XCloseDisplay (w->xDpy);
	}
}

#endif

int main (int argc, char **argv)
{
	uint32_t reqW       = 0U;
	uint32_t reqH       = 0U;
	float    measureSec = 5.0f;
	int      swapInt    = 0;
	bool     useFinish  = false;

	for (int i = 1; i < argc; ++i)
	{
		if (strcmp (argv[i], "--width") == 0 && i + 1 < argc)
		{
			reqW = (uint32_t) strtoul (argv[++i], 0, 10);
		}
		else if (strcmp (argv[i], "--height") == 0 && i + 1 < argc)
		{
			reqH = (uint32_t) strtoul (argv[++i], 0, 10);
		}
		else if (strcmp (argv[i], "--seconds") == 0 && i + 1 < argc)
		{
			measureSec = (float) atof (argv[++i]);
		}
		else if (strcmp (argv[i], "--vsync") == 0 && i + 1 < argc)
		{
			swapInt = atoi (argv[++i]) ? 1 : 0;
		}
		else if (strcmp (argv[i], "--finish") == 0)
		{
			useFinish = true;
		}
		else if (strcmp (argv[i], "-h") == 0 || strcmp (argv[i], "--help") == 0)
		{
			printf ("Usage: %s [--width W] [--height H] [--seconds S] [--vsync 0|1] [--finish]\n", argv[0]);
			return 0;
		}
	}

	TWinContext win;
	if (!OpenDisplay (&win, reqW, reqH, swapInt))
	{
		return 1;
	}

	const char *pRenderer = (const char *) glGetString (GL_RENDERER);
	const char *pVersion  = (const char *) glGetString (GL_VERSION);
	printf ("==========================================================================\n");
	printf ("LINUX V3D 5-SCENE OPENGL ES 3.0 BENCHMARK (%s)\n",
#if defined(BENCH_BACKEND_DRM)
		"DRM/KMS+GBM"
#else
		"X11+EGL"
#endif
	);
	printf ("Renderer : %s\n", pRenderer ? pRenderer : "unknown");
	printf ("GL       : %s\n", pVersion  ? pVersion  : "unknown");
	printf ("Mode     : %ux%u | VSync=%d | Finish=%d | %.1fs/scene\n",
		(unsigned) win.width, (unsigned) win.height, swapInt, useFinish ? 1 : 0,
		(double) measureSec);
	printf ("ARM MHz  : %u MHz | SoC Temp: %.1f C\n",
		(unsigned) ReadLinuxArmMhz (), (double) ReadLinuxTempC ());
	printf ("==========================================================================\n");

	CV3DBenchCore bench;
	char errBuf[256];
	errBuf[0] = '\0';
	if (!bench.Init (errBuf, sizeof (errBuf)))
	{
		fprintf (stderr, "BenchCore Init failed: %s\n", errBuf);
		CloseDisplay (&win);
		return 1;
	}

	const uint64_t warmupUs  = 500000ULL;
	const uint64_t measureUs = (uint64_t) ((double) measureSec * 1000000.0);

	TBenchSceneResult results[BENCH_SCENE_COUNT];
	memset (results, 0, sizeof (results));

	printf ("%-15s  %7s  %7s  %8s  %7s  %7s  %6s\n",
		"Scene", "Avg FPS", "1% Low", "Frame ms", "CPU ms", "GPU ms", "Temp");
	printf ("--------------------------------------------------------------------------\n");

	for (int s = 0; s < (int) BENCH_SCENE_COUNT; ++s)
	{
		const TBenchSceneId sid = (TBenchSceneId) s;
		CV3DBenchStats stats;

		// Warmup phase (0.5 s)
		const uint64_t tWarm0 = NowMicros ();
		while ((NowMicros () - tWarm0) < warmupUs)
		{
			const float simT = (float) (NowMicros () - tWarm0) * 1e-6f;
			bench.RenderScene (sid, win.width, win.height, 0U, simT, 0);
			if (useFinish) { glFinish (); }
			PresentFrame (&win, swapInt != 0);
		}

		// Timed measurement phase (keep simT continuous from tWarm0 so there is no visual jump)
		const uint64_t tStart = NowMicros ();
		uint64_t tPrev = tStart;
		for (;;)
		{
			const uint64_t t0 = NowMicros ();
			const float simT = (float) (t0 - tWarm0) * 1e-6f;
			bench.RenderScene (sid, win.width, win.height, 0U, simT, 0);
			const uint64_t tCpu1 = NowMicros ();
			if (useFinish) { glFinish (); }
			PresentFrame (&win, swapInt != 0);
			const uint64_t tEnd = NowMicros ();

			const uint32_t frameUs = (tEnd > tPrev) ? (uint32_t) (tEnd - tPrev) : 1U;
			const uint32_t cpuUs   = (tCpu1 > t0)   ? (uint32_t) (tCpu1 - t0)   : 0U;
			const uint32_t gpuUs   = (tEnd > tCpu1) ? (uint32_t) (tEnd - tCpu1) : 0U;
			stats.AddSample (frameUs, cpuUs, gpuUs);
			tPrev = tEnd;

			if ((tEnd - tStart) >= measureUs)
			{
				const float durSec = (float) (tEnd - tStart) * 1e-6f;
				stats.Finalize (durSec, ReadLinuxTempC (), &results[s]);
				break;
			}
		}

		const TBenchSceneInfo &info = CV3DBenchCore::GetSceneInfo (sid);
		printf ("%-15s  %7.1f  %7.1f  %8.2f  %7.2f  %7.2f  %5.1fC\n",
			info.shortName,
			(double) results[s].avgFps,
			(double) results[s].low1PctFps,
			(double) results[s].avgFrameMs,
			(double) results[s].avgCpuMs,
			(double) results[s].avgGpuMs,
			(double) results[s].tempC);
		fflush (stdout);
	}

	const float score = CV3DBenchStats::ComputeCompositeScore (results);
	printf ("--------------------------------------------------------------------------\n");
	printf ("COMPOSITE SCORE (GeomMean FPS x 10): %.1f pts\n", (double) score);
	printf ("==========================================================================\n");

	bench.Shutdown ();
	CloseDisplay (&win);
	return 0;
}

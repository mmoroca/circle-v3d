//
// v3d_egl_circle.cpp
//
// Bare-metal EGL 1.5 implementation over Mesa Gallium v3d + Circle CBcmFrameBuffer.
// Supports both OpenGL ES (1.1 / 2.0 / 3.0 / 3.1) and Desktop OpenGL (3.1 Core/Compat)
// with zero-copy double-buffered VSync scanout.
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
#include <v3d/gl/v3d_egl_circle.h>
#include "v3d_gl_mesa_glue.h"

#include <circle/bcmframebuffer.h>
#include <circle/logger.h>
#include <circle/synchronize.h>
#include <circle/timer.h>
#include <v3d/drm_shim/v3d_drm_shim.h>
#include <xf86drm.h>

#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern "C" void v3d_posix_init_tls (void);

namespace {

struct TCircleEglConfig
{
	EGLint configId;
	EGLint redSize;
	EGLint greenSize;
	EGLint blueSize;
	EGLint alphaSize;
	EGLint depthSize;
	EGLint stencilSize;
	EGLint renderableType;
};

static const TCircleEglConfig kConfigs[] = {
	{ 1, 8, 8, 8, 8, 24, 8,
	  EGL_OPENGL_ES_BIT | EGL_OPENGL_ES2_BIT | EGL_OPENGL_ES3_BIT | EGL_OPENGL_BIT },
	{ 2, 8, 8, 8, 8,  0, 0,
	  EGL_OPENGL_ES_BIT | EGL_OPENGL_ES2_BIT | EGL_OPENGL_ES3_BIT | EGL_OPENGL_BIT },
};

struct TCircleEglDisplay
{
	bool         initialized;
	int          drmFd;
	V3DGlScreen *screen;
	int          swapInterval;
};

struct TCircleEglSurface
{
	TCircleEglDisplay *dpy;
	const TCircleEglConfig *cfg;
	CBcmFrameBuffer   *pFB;
	V3DGlSurface      *mesaSurf;
	uint32_t           width;
	uint32_t           height;
	uint32_t           pitch;
	uint32_t           actualBpp;
	uint32_t           numBuffers;
	uint32_t           fbBoHandle;
	int                fbPrimeFd;
	uint8_t           *pFbBase;
	uint8_t           *pShadowBgra;
	bool               zeroCopy;
	bool               flushedThisFrame;
	uint64_t           lastGpuUs;
};

static void BlitBgraToRgb565 (uint8_t *pDst, uint32_t dstPitch,
			      const uint8_t *pSrc, uint32_t w, uint32_t h)
{
	const uint32_t srcPitch = w * 4U;
	for (uint32_t y = 0U; y < h; ++y)
	{
		const uint32_t *pIn = (const uint32_t *) (pSrc + (size_t) y * srcPitch);
		uint16_t *pOut      = (uint16_t *) (pDst + (size_t) y * dstPitch);
		for (uint32_t x = 0U; x < w; ++x)
		{
			const uint32_t p = pIn[x];
			const uint32_t b = (p >> 0)  & 0xFFU;
			const uint32_t g = (p >> 8)  & 0xFFU;
			const uint32_t r = (p >> 16) & 0xFFU;
			pOut[x] = (uint16_t) (((r & 0xF8U) << 8) | ((g & 0xFCU) << 3) | (b >> 3));
		}
	}
}

struct TCircleEglContext
{
	TCircleEglDisplay *dpy;
	const TCircleEglConfig *cfg;
	EGLenum            api;
	V3DGlContext      *mesaCtx;
};

static TCircleEglDisplay  s_Display     = { false, -1, 0, 1 };
static EGLint             s_LastError   = EGL_SUCCESS;
static EGLenum            s_BoundApi    = EGL_OPENGL_ES_API;
static TCircleEglContext *s_CurCtx      = 0;
static TCircleEglSurface *s_CurDraw     = 0;
static TCircleEglSurface *s_CurRead     = 0;

static void SetError (EGLint err)
{
	s_LastError = err;
}

static bool IsValidDisplay (EGLDisplay dpy)
{
	return (dpy == (EGLDisplay) &s_Display);
}

static const TCircleEglConfig *ToConfig (EGLConfig cfg)
{
	for (size_t i = 0U; i < sizeof (kConfigs) / sizeof (kConfigs[0]); ++i)
	{
		if (cfg == (EGLConfig) &kConfigs[i])
		{
			return &kConfigs[i];
		}
	}
	return 0;
}

} // anonymous namespace

extern "C" {

EGLint eglGetError (void)
{
	const EGLint err = s_LastError;
	s_LastError = EGL_SUCCESS;
	return err;
}

EGLDisplay eglGetDisplay (EGLNativeDisplayType display_id)
{
	(void) display_id;
	v3d_posix_init_tls ();
	SetError (EGL_SUCCESS);
	return (EGLDisplay) &s_Display;
}

EGLBoolean eglInitialize (EGLDisplay dpy, EGLint *major, EGLint *minor)
{
	v3d_posix_init_tls ();

	if (!IsValidDisplay (dpy))
	{
		SetError (EGL_BAD_DISPLAY);
		return EGL_FALSE;
	}

	if (!s_Display.initialized)
	{
		const int fd = open ("/dev/dri/renderD128", O_RDWR);
		if (fd < 0)
		{
			SetError (EGL_NOT_INITIALIZED);
			return EGL_FALSE;
		}

		V3DGlScreen *scr = v3d_gl_mesa_create_screen (fd);
		if (scr == 0)
		{
			close (fd);
			SetError (EGL_NOT_INITIALIZED);
			return EGL_FALSE;
		}

		s_Display.drmFd        = fd;
		s_Display.screen       = scr;
		s_Display.swapInterval = 1;
		s_Display.initialized  = true;
	}

	if (major != 0) { *major = 1; }
	if (minor != 0) { *minor = 5; }
	SetError (EGL_SUCCESS);
	return EGL_TRUE;
}

EGLBoolean eglTerminate (EGLDisplay dpy)
{
	if (!IsValidDisplay (dpy))
	{
		SetError (EGL_BAD_DISPLAY);
		return EGL_FALSE;
	}

	if (s_Display.initialized)
	{
		if (s_CurCtx != 0)
		{
			v3d_gl_mesa_make_current (0, 0, 0);
			s_CurCtx  = 0;
			s_CurDraw = 0;
			s_CurRead = 0;
		}
		if (s_Display.screen != 0)
		{
			v3d_gl_mesa_destroy_screen (s_Display.screen);
			s_Display.screen = 0;
		}
		s_Display.drmFd       = -1; // closed by v3d_screen_destroy
		s_Display.initialized = false;
	}

	SetError (EGL_SUCCESS);
	return EGL_TRUE;
}

const char *eglQueryString (EGLDisplay dpy, EGLint name)
{
	if (dpy != EGL_NO_DISPLAY && (!IsValidDisplay (dpy) || !s_Display.initialized))
	{
		SetError (EGL_BAD_DISPLAY);
		return 0;
	}

	SetError (EGL_SUCCESS);
	switch (name)
	{
	case EGL_VENDOR:      return "Circle Bare-Metal / Mesa Gallium V3D";
	case EGL_VERSION:     return "1.5 Circle Bare-Metal";
	case EGL_CLIENT_APIS: return "OpenGL_ES OpenGL";
	case EGL_EXTENSIONS:  return "EGL_KHR_create_context EGL_KHR_surfaceless_context";
	default:
		SetError (EGL_BAD_PARAMETER);
		return 0;
	}
}

EGLBoolean eglBindAPI (EGLenum api)
{
	if (api != EGL_OPENGL_ES_API && api != EGL_OPENGL_API)
	{
		SetError (EGL_BAD_PARAMETER);
		return EGL_FALSE;
	}
	s_BoundApi = api;
	SetError (EGL_SUCCESS);
	return EGL_TRUE;
}

EGLenum eglQueryAPI (void)
{
	SetError (EGL_SUCCESS);
	return s_BoundApi;
}

EGLBoolean eglGetConfigs (EGLDisplay dpy, EGLConfig *configs,
			  EGLint config_size, EGLint *num_config)
{
	if (!IsValidDisplay (dpy) || !s_Display.initialized)
	{
		SetError (EGL_NOT_INITIALIZED);
		return EGL_FALSE;
	}
	if (num_config == 0)
	{
		SetError (EGL_BAD_PARAMETER);
		return EGL_FALSE;
	}

	const EGLint total = (EGLint) (sizeof (kConfigs) / sizeof (kConfigs[0]));
	if (configs == 0)
	{
		*num_config = total;
		SetError (EGL_SUCCESS);
		return EGL_TRUE;
	}

	const EGLint count = (config_size < total) ? config_size : total;
	for (EGLint i = 0; i < count; ++i)
	{
		configs[i] = (EGLConfig) &kConfigs[i];
	}
	*num_config = count;
	SetError (EGL_SUCCESS);
	return EGL_TRUE;
}

EGLBoolean eglChooseConfig (EGLDisplay dpy, const EGLint *attrib_list,
			    EGLConfig *configs, EGLint config_size,
			    EGLint *num_config)
{
	if (!IsValidDisplay (dpy) || !s_Display.initialized)
	{
		SetError (EGL_NOT_INITIALIZED);
		return EGL_FALSE;
	}
	if (num_config == 0)
	{
		SetError (EGL_BAD_PARAMETER);
		return EGL_FALSE;
	}

	EGLint minDepth   = 0;
	EGLint minStencil = 0;
	EGLint reqRender  = 0;

	if (attrib_list != 0)
	{
		for (size_t i = 0U; attrib_list[i] != EGL_NONE; i += 2U)
		{
			const EGLint key = attrib_list[i];
			const EGLint val = attrib_list[i + 1U];
			switch (key)
			{
			case EGL_DEPTH_SIZE:      minDepth   = val; break;
			case EGL_STENCIL_SIZE:    minStencil = val; break;
			case EGL_RENDERABLE_TYPE: reqRender  = val; break;
			default: break;
			}
		}
	}

	EGLint matched = 0;
	const EGLint total = (EGLint) (sizeof (kConfigs) / sizeof (kConfigs[0]));
	for (EGLint i = 0; i < total; ++i)
	{
		const TCircleEglConfig &c = kConfigs[i];
		if (c.depthSize < minDepth || c.stencilSize < minStencil)
		{
			continue;
		}
		if (reqRender != 0 && (c.renderableType & reqRender) != reqRender)
		{
			continue;
		}
		if (configs != 0 && matched < config_size)
		{
			configs[matched] = (EGLConfig) &c;
		}
		++matched;
	}

	if (configs != 0 && matched > config_size)
	{
		matched = config_size;
	}
	*num_config = matched;
	SetError (EGL_SUCCESS);
	return EGL_TRUE;
}

EGLBoolean eglGetConfigAttrib (EGLDisplay dpy, EGLConfig config,
			       EGLint attribute, EGLint *value)
{
	if (!IsValidDisplay (dpy) || !s_Display.initialized)
	{
		SetError (EGL_NOT_INITIALIZED);
		return EGL_FALSE;
	}
	const TCircleEglConfig *c = ToConfig (config);
	if (c == 0 || value == 0)
	{
		SetError (EGL_BAD_CONFIG);
		return EGL_FALSE;
	}

	SetError (EGL_SUCCESS);
	switch (attribute)
	{
	case EGL_CONFIG_ID:            *value = c->configId; break;
	case EGL_BUFFER_SIZE:          *value = 32; break;
	case EGL_RED_SIZE:             *value = c->redSize; break;
	case EGL_GREEN_SIZE:           *value = c->greenSize; break;
	case EGL_BLUE_SIZE:            *value = c->blueSize; break;
	case EGL_ALPHA_SIZE:           *value = c->alphaSize; break;
	case EGL_DEPTH_SIZE:           *value = c->depthSize; break;
	case EGL_STENCIL_SIZE:         *value = c->stencilSize; break;
	case EGL_SURFACE_TYPE:         *value = EGL_WINDOW_BIT; break;
	case EGL_RENDERABLE_TYPE:      *value = c->renderableType; break;
	case EGL_CONFORMANT:           *value = c->renderableType; break;
	case EGL_CONFIG_CAVEAT:        *value = EGL_NONE; break;
	case EGL_NATIVE_RENDERABLE:    *value = EGL_TRUE; break;
	case EGL_NATIVE_VISUAL_ID:     *value = 0; break;
	case EGL_NATIVE_VISUAL_TYPE:   *value = EGL_NONE; break;
	case EGL_SAMPLE_BUFFERS:       *value = 0; break;
	case EGL_SAMPLES:              *value = 0; break;
	case EGL_MIN_SWAP_INTERVAL:    *value = 0; break;
	case EGL_MAX_SWAP_INTERVAL:    *value = 1; break;
	case EGL_COLOR_BUFFER_TYPE:    *value = EGL_RGB_BUFFER; break;
	case EGL_TRANSPARENT_TYPE:     *value = EGL_NONE; break;
	default:
		SetError (EGL_BAD_ATTRIBUTE);
		return EGL_FALSE;
	}
	return EGL_TRUE;
}

EGLSurface eglCreateWindowSurface (EGLDisplay dpy, EGLConfig config,
				   EGLNativeWindowType win,
				   const EGLint *attrib_list)
{
	(void) attrib_list;

	if (!IsValidDisplay (dpy) || !s_Display.initialized)
	{
		SetError (EGL_NOT_INITIALIZED);
		return EGL_NO_SURFACE;
	}
	const TCircleEglConfig *c = ToConfig (config);
	if (c == 0)
	{
		SetError (EGL_BAD_CONFIG);
		return EGL_NO_SURFACE;
	}

	CBcmFrameBuffer *pFB = (CBcmFrameBuffer *) (uintptr_t) win;
	if (pFB == 0 || pFB->GetBuffer () == 0 || pFB->GetWidth () == 0U || pFB->GetHeight () == 0U)
	{
		SetError (EGL_BAD_NATIVE_WINDOW);
		return EGL_NO_SURFACE;
	}

	// Derive true bytes-per-pixel from firmware pitch/width rather than trusting
	// GetDepth() alone: Raspberry Pi 5 firmware silently keeps a 16-bit RGB565
	// framebuffer unless config.txt sets framebuffer_depth=32 and
	// framebuffer_ignore_alpha=1 (Circle issue #511).
	const uint32_t fbW       = pFB->GetWidth ();
	const uint32_t fbH       = pFB->GetHeight ();
	const uint32_t fbPitch   = pFB->GetPitch ();
	const uint32_t actualBpp = fbPitch / fbW;
	if (actualBpp != 4U && actualBpp != 2U)
	{
		SetError (EGL_BAD_NATIVE_WINDOW);
		return EGL_NO_SURFACE;
	}

	TCircleEglSurface *surf = (TCircleEglSurface *) calloc (1, sizeof (*surf));
	if (surf == 0)
	{
		SetError (EGL_BAD_ALLOC);
		return EGL_NO_SURFACE;
	}

	surf->dpy       = &s_Display;
	surf->cfg       = c;
	surf->pFB       = pFB;
	surf->width     = fbW;
	surf->height    = fbH;
	surf->pitch     = fbPitch;
	surf->actualBpp = actualBpp;
	surf->pFbBase   = (uint8_t *) (uintptr) pFB->GetBuffer ();
	surf->fbPrimeFd = -1;

	const uint32_t frameBytes = surf->pitch * surf->height;
	const uint32_t totalBytes = pFB->GetSize ();
	uint32_t numBufs          = (totalBytes >= frameBytes * 2U) ? 2U : 1U;

	// Verify SetVirtualOffset() actually works before enabling double-buffered
	// zero-copy scanout (Pi 5 mailbox firmware does not support virtual panning).
	if (numBufs >= 2U)
	{
		if (!pFB->SetVirtualOffset (0U, surf->height) || !pFB->SetVirtualOffset (0U, 0U))
		{
			numBufs = 1U;
		}
	}

	uint32_t offsets[2] = { 0U, (numBufs >= 2U) ? frameBytes : 0U };

	if (actualBpp == 4U)
	{
		/* Import Circle's contiguous 32-bit physical framebuffer DRAM as a V3D PRIME FD */
		const uintptr_t fbPhys = (uintptr_t) pFB->GetBuffer ();
		if ((fbPhys & 4095U) == 0U && totalBytes >= frameBytes)
		{
			const uint32_t alignedSize = (totalBytes + 4095U) & ~4095U;
			uint32_t boHandle = 0U;
			uint32_t boSize   = 0U;
			if (v3d_drm_import_external_bo ((void *) fbPhys, alignedSize, &boHandle, &boSize) == 0)
			{
				int primeFd = -1;
				if (drmPrimeHandleToFD (s_Display.drmFd, boHandle,
							DRM_RDWR, &primeFd) == 0)
				{
					surf->fbBoHandle = boHandle;
					surf->fbPrimeFd  = primeFd;
				}
				else
				{
					struct drm_gem_close cl = { boHandle, 0U };
					drmIoctl (s_Display.drmFd, DRM_IOCTL_GEM_CLOSE, &cl);
				}
			}
		}
	}
	else
	{
		// 16-bit RGB565 fallback: never import as 32-bit zero-copy (which would
		// overrun the BO and cause V3D MMU faults + striped colors).
		numBufs = 1U;
		offsets[1] = 0U;
		if (CLogger::Get () != 0)
		{
			CLogger::Get ()->Write ("egl", LogWarning,
				"Framebuffer is 16-bit RGB565 (pitch=%u for width=%u); using copy fallback. "
				"On Pi 5 add framebuffer_depth=32 and framebuffer_ignore_alpha=1 under [pi5] in config.txt for 32-bit zero-copy.",
				(unsigned) surf->pitch, (unsigned) surf->width);
		}
		surf->pShadowBgra = (uint8_t *) malloc ((size_t) surf->width * surf->height * 4U);
		if (surf->pShadowBgra == 0)
		{
			free (surf);
			SetError (EGL_BAD_ALLOC);
			return EGL_NO_SURFACE;
		}
	}

	bool zeroCopy = false;
	surf->mesaSurf = v3d_gl_mesa_create_surface (s_Display.screen,
						     surf->width, surf->height, surf->pitch,
						     surf->fbPrimeFd, numBufs, offsets,
						     c->depthSize > 0, &zeroCopy);
	if (surf->mesaSurf == 0)
	{
		if (surf->fbPrimeFd >= 0) { close (surf->fbPrimeFd); }
		if (surf->fbBoHandle != 0U)
		{
			struct drm_gem_close cl = { surf->fbBoHandle, 0U };
			drmIoctl (s_Display.drmFd, DRM_IOCTL_GEM_CLOSE, &cl);
		}
		free (surf->pShadowBgra);
		free (surf);
		SetError (EGL_BAD_ALLOC);
		return EGL_NO_SURFACE;
	}

	surf->zeroCopy   = zeroCopy;
	surf->numBuffers = zeroCopy ? numBufs : 1U;
	if (surf->zeroCopy && surf->numBuffers >= 2U)
	{
		pFB->SetVirtualOffset (0U, 0U); // display buffer 0 while GPU draws buffer 1
	}

	SetError (EGL_SUCCESS);
	return (EGLSurface) surf;
}

EGLBoolean eglDestroySurface (EGLDisplay dpy, EGLSurface surface)
{
	if (!IsValidDisplay (dpy) || !s_Display.initialized)
	{
		SetError (EGL_NOT_INITIALIZED);
		return EGL_FALSE;
	}
	TCircleEglSurface *surf = (TCircleEglSurface *) surface;
	if (surf == 0)
	{
		SetError (EGL_BAD_SURFACE);
		return EGL_FALSE;
	}

	if (s_CurDraw == surf) { s_CurDraw = 0; }
	if (s_CurRead == surf) { s_CurRead = 0; }

	if (surf->mesaSurf != 0)
	{
		v3d_gl_mesa_destroy_surface (surf->mesaSurf);
	}
	if (surf->fbPrimeFd >= 0)
	{
		close (surf->fbPrimeFd);
	}
	if (surf->fbBoHandle != 0U)
	{
		struct drm_gem_close cl = { surf->fbBoHandle, 0U };
		drmIoctl (s_Display.drmFd, DRM_IOCTL_GEM_CLOSE, &cl);
	}
	free (surf->pShadowBgra);
	free (surf);
	SetError (EGL_SUCCESS);
	return EGL_TRUE;
}

EGLBoolean eglQuerySurface (EGLDisplay dpy, EGLSurface surface,
			    EGLint attribute, EGLint *value)
{
	if (!IsValidDisplay (dpy) || !s_Display.initialized)
	{
		SetError (EGL_NOT_INITIALIZED);
		return EGL_FALSE;
	}
	TCircleEglSurface *surf = (TCircleEglSurface *) surface;
	if (surf == 0 || value == 0)
	{
		SetError (EGL_BAD_SURFACE);
		return EGL_FALSE;
	}

	SetError (EGL_SUCCESS);
	switch (attribute)
	{
	case EGL_WIDTH:         *value = (EGLint) surf->width; break;
	case EGL_HEIGHT:        *value = (EGLint) surf->height; break;
	case EGL_CONFIG_ID:     *value = surf->cfg->configId; break;
	case EGL_RENDER_BUFFER: *value = EGL_BACK_BUFFER; break;
	case EGL_SWAP_BEHAVIOR: *value = EGL_BUFFER_DESTROYED; break;
	default:
		SetError (EGL_BAD_ATTRIBUTE);
		return EGL_FALSE;
	}
	return EGL_TRUE;
}

EGLContext eglCreateContext (EGLDisplay dpy, EGLConfig config,
			     EGLContext share_context,
			     const EGLint *attrib_list)
{
	if (!IsValidDisplay (dpy) || !s_Display.initialized)
	{
		SetError (EGL_NOT_INITIALIZED);
		return EGL_NO_CONTEXT;
	}
	const TCircleEglConfig *c = ToConfig (config);
	if (c == 0)
	{
		SetError (EGL_BAD_CONFIG);
		return EGL_NO_CONTEXT;
	}

	EGLint major       = (s_BoundApi == EGL_OPENGL_API) ? 3 : 2;
	EGLint minor       = 0;
	EGLint profileMask = EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT;

	if (attrib_list != 0)
	{
		for (size_t i = 0U; attrib_list[i] != EGL_NONE; i += 2U)
		{
			const EGLint key = attrib_list[i];
			const EGLint val = attrib_list[i + 1U];
			switch (key)
			{
			case EGL_CONTEXT_MAJOR_VERSION:       major = val; break;
			case EGL_CONTEXT_MINOR_VERSION:       minor = val; break;
			case EGL_CONTEXT_OPENGL_PROFILE_MASK: profileMask = val; break;
			default: break;
			}
		}
	}

	V3DGlProfile prof = V3D_GL_PROFILE_ES2;
	if (s_BoundApi == EGL_OPENGL_API)
	{
		prof = (profileMask & EGL_CONTEXT_OPENGL_COMPATIBILITY_PROFILE_BIT)
			? V3D_GL_PROFILE_COMPAT
			: V3D_GL_PROFILE_CORE;
	}
	else
	{
		prof = (major <= 1) ? V3D_GL_PROFILE_ES1 : V3D_GL_PROFILE_ES2;
	}

	TCircleEglContext *share = (TCircleEglContext *) share_context;
	V3DGlContext *mctx = v3d_gl_mesa_create_context (s_Display.screen,
							 prof, major, minor,
							 c->depthSize > 0,
							 share ? share->mesaCtx : 0);
	if (mctx == 0)
	{
		SetError (EGL_BAD_MATCH);
		return EGL_NO_CONTEXT;
	}

	TCircleEglContext *ctx = (TCircleEglContext *) calloc (1, sizeof (*ctx));
	if (ctx == 0)
	{
		v3d_gl_mesa_destroy_context (mctx);
		SetError (EGL_BAD_ALLOC);
		return EGL_NO_CONTEXT;
	}

	ctx->dpy     = &s_Display;
	ctx->cfg     = c;
	ctx->api     = s_BoundApi;
	ctx->mesaCtx = mctx;
	SetError (EGL_SUCCESS);
	return (EGLContext) ctx;
}

EGLBoolean eglDestroyContext (EGLDisplay dpy, EGLContext context)
{
	if (!IsValidDisplay (dpy) || !s_Display.initialized)
	{
		SetError (EGL_NOT_INITIALIZED);
		return EGL_FALSE;
	}
	TCircleEglContext *ctx = (TCircleEglContext *) context;
	if (ctx == 0)
	{
		SetError (EGL_BAD_CONTEXT);
		return EGL_FALSE;
	}

	if (s_CurCtx == ctx)
	{
		v3d_gl_mesa_make_current (0, 0, 0);
		s_CurCtx  = 0;
		s_CurDraw = 0;
		s_CurRead = 0;
	}
	v3d_gl_mesa_destroy_context (ctx->mesaCtx);
	free (ctx);
	SetError (EGL_SUCCESS);
	return EGL_TRUE;
}

EGLBoolean eglQueryContext (EGLDisplay dpy, EGLContext context,
			    EGLint attribute, EGLint *value)
{
	if (!IsValidDisplay (dpy) || !s_Display.initialized)
	{
		SetError (EGL_NOT_INITIALIZED);
		return EGL_FALSE;
	}
	TCircleEglContext *ctx = (TCircleEglContext *) context;
	if (ctx == 0 || value == 0)
	{
		SetError (EGL_BAD_CONTEXT);
		return EGL_FALSE;
	}

	SetError (EGL_SUCCESS);
	switch (attribute)
	{
	case EGL_CONFIG_ID:           *value = ctx->cfg->configId; break;
	case EGL_CONTEXT_CLIENT_TYPE: *value = (EGLint) ctx->api; break;
	case EGL_RENDER_BUFFER:       *value = EGL_BACK_BUFFER; break;
	default:
		SetError (EGL_BAD_ATTRIBUTE);
		return EGL_FALSE;
	}
	return EGL_TRUE;
}

EGLBoolean eglMakeCurrent (EGLDisplay dpy, EGLSurface draw,
			   EGLSurface read, EGLContext context)
{
	if (!IsValidDisplay (dpy) || !s_Display.initialized)
	{
		SetError (EGL_NOT_INITIALIZED);
		return EGL_FALSE;
	}

	TCircleEglContext *ctx = (TCircleEglContext *) context;
	TCircleEglSurface *ds  = (TCircleEglSurface *) draw;
	TCircleEglSurface *rs  = (TCircleEglSurface *) read;

	if (!v3d_gl_mesa_make_current (ctx ? ctx->mesaCtx : 0,
				       ds ? ds->mesaSurf : 0,
				       rs ? rs->mesaSurf : 0))
	{
		SetError (EGL_BAD_MATCH);
		return EGL_FALSE;
	}

	s_CurCtx  = ctx;
	s_CurDraw = ds;
	s_CurRead = rs;
	SetError (EGL_SUCCESS);
	return EGL_TRUE;
}

EGLContext eglGetCurrentContext (void)
{
	return (EGLContext) s_CurCtx;
}

EGLSurface eglGetCurrentSurface (EGLint readdraw)
{
	if (readdraw == EGL_READ) { return (EGLSurface) s_CurRead; }
	if (readdraw == EGL_DRAW) { return (EGLSurface) s_CurDraw; }
	SetError (EGL_BAD_PARAMETER);
	return EGL_NO_SURFACE;
}

EGLDisplay eglGetCurrentDisplay (void)
{
	return s_CurCtx ? (EGLDisplay) s_CurCtx->dpy : EGL_NO_DISPLAY;
}

EGLBoolean eglSwapInterval (EGLDisplay dpy, EGLint interval)
{
	if (!IsValidDisplay (dpy) || !s_Display.initialized)
	{
		SetError (EGL_NOT_INITIALIZED);
		return EGL_FALSE;
	}
	s_Display.swapInterval = (interval > 0) ? 1 : 0;
	SetError (EGL_SUCCESS);
	return EGL_TRUE;
}

EGLBoolean eglCircleBeginOverlay (EGLDisplay dpy, EGLSurface surface,
				  uint8_t **ppBackBuf, uint32_t *pWidth,
				  uint32_t *pHeight, uint32_t *pPitch,
				  uint64_t *pGpuUs)
{
	if (!IsValidDisplay (dpy) || !s_Display.initialized || surface == EGL_NO_SURFACE)
	{
		SetError (EGL_BAD_SURFACE);
		return EGL_FALSE;
	}

	TCircleEglSurface *surf = (TCircleEglSurface *) surface;

	if (s_CurCtx != 0 && !surf->flushedThisFrame)
	{
		const uint64_t t0 = CTimer::GetClockTicks64 ();
		v3d_gl_mesa_flush (s_CurCtx->mesaCtx, surf->mesaSurf, true, true);
		const uint64_t t1 = CTimer::GetClockTicks64 ();
		surf->lastGpuUs = (t1 >= t0) ? (t1 - t0) : 0ULL;
		surf->flushedThisFrame = true;

		if (!surf->zeroCopy)
		{
			if (surf->pShadowBgra != 0)
			{
				v3d_gl_mesa_readback_surface (s_CurCtx->mesaCtx, surf->mesaSurf,
							      surf->pShadowBgra, surf->width * 4U);
			}
			else
			{
				v3d_gl_mesa_readback_surface (s_CurCtx->mesaCtx, surf->mesaSurf,
							      surf->pFbBase, surf->pitch);
			}
		}
	}

	uint8_t *pBack = 0;
	uint32_t backPitch = surf->pitch;
	if (!surf->zeroCopy && surf->pShadowBgra != 0)
	{
		pBack     = surf->pShadowBgra;
		backPitch = surf->width * 4U;
	}
	else
	{
		const uint32_t idx = surf->zeroCopy
			? v3d_gl_mesa_surface_back_index (surf->mesaSurf)
			: 0U;
		pBack = surf->pFbBase + (size_t) idx * (size_t) surf->pitch * surf->height;
	}

	if (ppBackBuf != 0) { *ppBackBuf = pBack; }
	if (pWidth    != 0) { *pWidth    = surf->width; }
	if (pHeight   != 0) { *pHeight   = surf->height; }
	if (pPitch    != 0) { *pPitch    = backPitch; }
	if (pGpuUs    != 0) { *pGpuUs    = surf->lastGpuUs; }

	SetError (EGL_SUCCESS);
	return EGL_TRUE;
}

void eglCircleEndOverlay (EGLSurface surface, uint32_t overlayHeight)
{
	TCircleEglSurface *surf = (TCircleEglSurface *) surface;
	if (surf == 0 || overlayHeight == 0U)
	{
		return;
	}
	if (!surf->zeroCopy && surf->pShadowBgra != 0)
	{
		// Shadow buffer will be converted & flushed to FB in eglSwapBuffers().
		return;
	}
	if (overlayHeight > surf->height)
	{
		overlayHeight = surf->height;
	}
	const uint32_t idx = surf->zeroCopy
		? v3d_gl_mesa_surface_back_index (surf->mesaSurf)
		: 0U;
	uint8_t *pBack = surf->pFbBase + (size_t) idx * (size_t) surf->pitch * surf->height;
	CleanDataCacheRange ((uintptr) pBack, (size_t) overlayHeight * surf->pitch);
}

EGLBoolean eglSwapBuffers (EGLDisplay dpy, EGLSurface surface)
{
	if (!IsValidDisplay (dpy) || !s_Display.initialized)
	{
		SetError (EGL_NOT_INITIALIZED);
		return EGL_FALSE;
	}
	TCircleEglSurface *surf = (TCircleEglSurface *) surface;
	if (surf == 0)
	{
		SetError (EGL_BAD_SURFACE);
		return EGL_FALSE;
	}

	if (s_CurCtx != 0 && !surf->flushedThisFrame)
	{
		const uint64_t t0 = CTimer::GetClockTicks64 ();
		v3d_gl_mesa_flush (s_CurCtx->mesaCtx, surf->mesaSurf, true, true);
		const uint64_t t1 = CTimer::GetClockTicks64 ();
		surf->lastGpuUs = (t1 >= t0) ? (t1 - t0) : 0ULL;

		if (!surf->zeroCopy)
		{
			if (surf->pShadowBgra != 0)
			{
				v3d_gl_mesa_readback_surface (s_CurCtx->mesaCtx, surf->mesaSurf,
							      surf->pShadowBgra, surf->width * 4U);
			}
			else
			{
				v3d_gl_mesa_readback_surface (s_CurCtx->mesaCtx, surf->mesaSurf,
							      surf->pFbBase, surf->pitch);
			}
		}
	}
	surf->flushedThisFrame = false;

	if (!surf->zeroCopy)
	{
		if (surf->pShadowBgra != 0)
		{
			BlitBgraToRgb565 (surf->pFbBase, surf->pitch,
					  surf->pShadowBgra, surf->width, surf->height);
		}
		CleanDataCacheRange ((uintptr) surf->pFbBase,
				     (size_t) surf->pitch * surf->height);
	}

	if (surf->zeroCopy && surf->numBuffers >= 2U)
	{
		const uint32_t presentIdx = v3d_gl_mesa_surface_back_index (surf->mesaSurf);
		// Schedule page-flip BEFORE WaitForVerticalSync so HVS latches the
		// new buffer at the upcoming VSync and the previous buffer is safely
		// off-screen before we hand it back to V3D for the next frame.
		surf->pFB->SetVirtualOffset (0U, presentIdx * surf->height);
		if (s_Display.swapInterval > 0)
		{
			surf->pFB->WaitForVerticalSync ();
		}
		v3d_gl_mesa_surface_advance_back (s_CurCtx ? s_CurCtx->mesaCtx : 0, surf->mesaSurf);
	}
	else if (s_Display.swapInterval > 0)
	{
		surf->pFB->WaitForVerticalSync ();
	}

	SetError (EGL_SUCCESS);
	return EGL_TRUE;
}

EGLBoolean eglWaitGL (void)
{
	if (s_CurCtx != 0)
	{
		v3d_gl_mesa_flush (s_CurCtx->mesaCtx, 0, false, true);
	}
	SetError (EGL_SUCCESS);
	return EGL_TRUE;
}

EGLBoolean eglWaitClient (void)
{
	return eglWaitGL ();
}

EGLBoolean eglWaitNative (EGLint engine)
{
	(void) engine;
	SetError (EGL_SUCCESS);
	return EGL_TRUE;
}

EGLBoolean eglReleaseThread (void)
{
	if (s_CurCtx != 0)
	{
		v3d_gl_mesa_make_current (0, 0, 0);
		s_CurCtx  = 0;
		s_CurDraw = 0;
		s_CurRead = 0;
	}
	SetError (EGL_SUCCESS);
	return EGL_TRUE;
}

__eglMustCastToProperFunctionPointerType eglGetProcAddress (const char *procname)
{
	if (procname == 0)
	{
		return 0;
	}
	return (__eglMustCastToProperFunctionPointerType) v3d_gl_mesa_get_proc_address (procname);
}

EGLBoolean eglCircleIsZeroCopy (EGLSurface surface)
{
	TCircleEglSurface *surf = (TCircleEglSurface *) surface;
	return (surf != 0 && surf->zeroCopy) ? EGL_TRUE : EGL_FALSE;
}

uint64_t eglCircleGetLastGpuUs (EGLSurface surface)
{
	TCircleEglSurface *surf = (TCircleEglSurface *) surface;
	return surf ? surf->lastGpuUs : 0ULL;
}

const char *eglCircleGetScreenName (EGLDisplay dpy)
{
	if (!IsValidDisplay (dpy) || !s_Display.initialized || s_Display.screen == 0)
	{
		return "V3D";
	}
	return v3d_gl_mesa_screen_name (s_Display.screen);
}

void eglCircleQueryVersions (EGLDisplay dpy, int *glCore, int *glCompat,
			     int *glEs1, int *glEs2)
{
	if (!IsValidDisplay (dpy) || !s_Display.initialized || s_Display.screen == 0)
	{
		if (glCore)   { *glCore   = 0; }
		if (glCompat) { *glCompat = 0; }
		if (glEs1)    { *glEs1    = 0; }
		if (glEs2)    { *glEs2    = 0; }
		return;
	}
	v3d_gl_mesa_query_versions (s_Display.screen, glCore, glCompat, glEs1, glEs2);
}

uint32_t eglCircleGetValidateCount (EGLSurface surface)
{
	TCircleEglSurface *surf = (TCircleEglSurface *) surface;
	return (surf != 0 && surf->mesaSurf != 0)
		? v3d_gl_mesa_surface_validate_count (surf->mesaSurf)
		: 0U;
}

} // extern "C"

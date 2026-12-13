//
// v3d_egl_circle.h
//
// Bare-metal EGL 1.5 + OpenGL 3.1 / OpenGL ES 3.1 / 2.0 / 1.1 bridge for
// Raspberry Pi 4 (V3D 4.2) & Raspberry Pi 5 (V3D 7.1) on Circle.
//
// Usage:
//   #include <v3d/gl/v3d_egl_circle.h>
//   #include <GLES3/gl3.h>   // or <GL/gl.h>
//
//   EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
//   eglInitialize(dpy, &maj, &min);
//   eglBindAPI(EGL_OPENGL_ES_API);          // or EGL_OPENGL_API
//   eglChooseConfig(dpy, attribs, &cfg, 1, &n);
//   EGLSurface surf = eglCreateWindowSurface(dpy, cfg, (EGLNativeWindowType)&m_FB, NULL);
//   EGLContext ctx  = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctxAttribs);
//   eglMakeCurrent(dpy, surf, surf, ctx);
//   ... standard OpenGL / OpenGL ES calls ...
//   eglSwapBuffers(dpy, surf);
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
#ifndef _v3d_gl_v3d_egl_circle_h
#define _v3d_gl_v3d_egl_circle_h

#ifndef __unix__
#define __unix__ 1
#endif

#include <EGL/egl.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Query whether the EGLSurface imported Circle's CBcmFrameBuffer directly (zero-copy).
EGLBoolean eglCircleIsZeroCopy (EGLSurface surface);

// Flush & wait for V3D GPU rendering on the current backbuffer and return its
// CPU pointer so an overlay (e.g. CV3DPerfHud) can be drawn tear-free right
// before eglSwapBuffers(). Also outputs GPU wait time in microseconds if non-NULL.
EGLBoolean eglCircleBeginOverlay (EGLDisplay dpy, EGLSurface surface,
				  uint8_t **ppBackBuf, uint32_t *pWidth,
				  uint32_t *pHeight, uint32_t *pPitch,
				  uint64_t *pGpuUs);

// Clean ARM data cache for the drawn HUD region (0..overlayHeight rows) before flip.
void eglCircleEndOverlay (EGLSurface surface, uint32_t overlayHeight);

// Return last frame's GPU flush+wait duration in microseconds.
uint64_t eglCircleGetLastGpuUs (EGLSurface surface);

// Return the active V3D driver renderer name (e.g. "V3D 4.2.14.0").
const char *eglCircleGetScreenName (EGLDisplay dpy);

// Query supported OpenGL / OpenGL ES versions (major*10 + minor, e.g. 31 = 3.1).
void eglCircleQueryVersions (EGLDisplay dpy, int *glCore, int *glCompat,
			     int *glEs1, int *glEs2);

// Return how many times Mesa re-validated the surface backbuffer (diagnostics).
uint32_t eglCircleGetValidateCount (EGLSurface surface);

#ifdef __cplusplus
}
#endif

#endif

/*
 * v3d_gl_mesa_glue.h
 *
 * Internal C11-to-C++ bridge isolating Mesa Gallium/state-tracker headers
 * from Circle bare-metal C++ code.
 */
#ifndef _V3D_GL_MESA_GLUE_H_
#define _V3D_GL_MESA_GLUE_H_

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct V3DGlScreen   V3DGlScreen;
typedef struct V3DGlSurface  V3DGlSurface;
typedef struct V3DGlContext  V3DGlContext;

enum V3DGlProfile {
	V3D_GL_PROFILE_COMPAT = 0,
	V3D_GL_PROFILE_CORE   = 1,
	V3D_GL_PROFILE_ES1    = 2,
	V3D_GL_PROFILE_ES2    = 3
};

/* Screen lifecycle (wraps v3d_screen_create + pipe_frontend_screen) */
V3DGlScreen *v3d_gl_mesa_create_screen(int drm_fd);
void         v3d_gl_mesa_destroy_screen(V3DGlScreen *scr);
const char  *v3d_gl_mesa_screen_name(V3DGlScreen *scr);
void         v3d_gl_mesa_query_versions(V3DGlScreen *scr,
					int *gl_core, int *gl_compat,
					int *gl_es1, int *gl_es2);

/* Surface lifecycle (supports zero-copy double-buffered PRIME FD import
 * or offscreen fallback if prime_fd < 0) */
V3DGlSurface *v3d_gl_mesa_create_surface(V3DGlScreen *scr,
					 uint32_t width, uint32_t height,
					 uint32_t pitch,
					 int prime_fd,
					 uint32_t num_buffers,
					 uint32_t buffer_offsets[2],
					 bool want_depth_stencil,
					 bool *out_zero_copy);
void          v3d_gl_mesa_destroy_surface(V3DGlSurface *surf);
uint32_t      v3d_gl_mesa_surface_back_index(const V3DGlSurface *surf);
uint32_t      v3d_gl_mesa_surface_validate_count(const V3DGlSurface *surf);
void          v3d_gl_mesa_surface_advance_back(V3DGlContext *ctx, V3DGlSurface *surf);

/* Context lifecycle (wraps st_api_create_context / st_api_make_current) */
V3DGlContext *v3d_gl_mesa_create_context(V3DGlScreen *scr,
					 enum V3DGlProfile profile,
					 int major, int minor,
					 bool has_depth_stencil,
					 V3DGlContext *share_ctx);
void          v3d_gl_mesa_destroy_context(V3DGlContext *ctx);
bool          v3d_gl_mesa_make_current(V3DGlContext *ctx,
				       V3DGlSurface *draw_surf,
				       V3DGlSurface *read_surf);

/* Flush + wait for V3D GPU completion (invalidates ancillary depth/stencil on EOF) */
void          v3d_gl_mesa_flush(V3DGlContext *ctx, V3DGlSurface *surf,
				bool end_of_frame, bool wait);

/* Copy-fallback readback from back color texture to CPU BGRA framebuffer */
bool          v3d_gl_mesa_readback_surface(V3DGlContext *ctx,
					   V3DGlSurface *surf,
					   uint8_t *dst_bgra,
					   uint32_t dst_pitch);

/* Dispatch table proc lookup (for eglGetProcAddress) */
void         *v3d_gl_mesa_get_proc_address(const char *name);

#ifdef __cplusplus
}
#endif

#endif /* _V3D_GL_MESA_GLUE_H_ */

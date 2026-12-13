/*
 * v3d_gl_mesa_glue.c
 *
 * Pure C11 bridge between Circle's bare-metal EGL layer and Mesa 27's
 * Gallium v3d driver + Mesa OpenGL/GLES state tracker (st_api_*).
 */
#include "v3d_gl_mesa_glue.h"

#include <stdlib.h>
#include <string.h>

#include "drm-uapi/drm_fourcc.h"
#include "frontend/api.h"
#include "frontend/winsys_handle.h"
#include "glapi/glapi.h"
#include "pipe/p_context.h"
#include "pipe/p_defines.h"
#include "pipe/p_screen.h"
#include "pipe/p_state.h"
#include "state_tracker/st_context.h"
#include "util/driconf.h"
#include "util/format/u_formats.h"
#include "util/u_inlines.h"
#include "util/xmlconfig.h"

/* Declared in src/gallium/drivers/v3d/v3d_screen.h */
struct renderonly;
extern struct pipe_screen *v3d_screen_create(int fd,
					     const struct pipe_screen_config *config,
					     struct renderonly *ro);

static const driOptionDescription kV3dMinimalDriConf[] = {
	DRI_CONF_SECTION_MISCELLANEOUS
		DRI_CONF_HEAP_MEMORY_PERCENT(0.0)
	DRI_CONF_SECTION_END
};

struct V3DGlScreen {
	struct pipe_frontend_screen fscreen;
	driOptionCache option_info;
	driOptionCache option_cache;
	enum pipe_format depth_stencil_format;
	uint32_t next_drawable_id;
};

static enum pipe_format pick_depth_stencil_format(struct pipe_screen *pscreen)
{
	static const enum pipe_format kCandidates[] = {
		PIPE_FORMAT_S8_UINT_Z24_UNORM,
		PIPE_FORMAT_Z24_UNORM_S8_UINT,
		PIPE_FORMAT_Z32_FLOAT_S8X24_UINT,
	};
	for (unsigned i = 0; i < (unsigned)(sizeof(kCandidates) / sizeof(kCandidates[0])); ++i) {
		if (pscreen->is_format_supported &&
		    pscreen->is_format_supported(pscreen, kCandidates[i],
						 PIPE_TEXTURE_2D, 0, 0,
						 PIPE_BIND_DEPTH_STENCIL)) {
			return kCandidates[i];
		}
	}
	return PIPE_FORMAT_NONE;
}

struct V3DGlSurface {
	struct pipe_frontend_drawable base;
	struct st_visual visual;
	V3DGlScreen *scr;
	uint32_t width;
	uint32_t height;
	uint32_t pitch;
	uint32_t num_buffers;
	uint32_t back_idx;
	uint32_t validate_count;
	bool zero_copy;
	bool want_depth_stencil;
	struct pipe_resource *color_bufs[2];
	struct pipe_resource *depth_stencil;
};

struct V3DGlContext {
	struct st_context *st;
	V3DGlScreen *scr;
};

static bool circle_drawable_flush_front(struct st_context *st,
					struct pipe_frontend_drawable *pdrawable,
					enum st_attachment_type statt)
{
	(void)st;
	(void)pdrawable;
	(void)statt;
	return true;
}

static bool circle_drawable_flush_swapbuffers(struct st_context *st,
					      struct pipe_frontend_drawable *pdrawable)
{
	(void)st;
	(void)pdrawable;
	return true;
}

static bool circle_drawable_validate(struct st_context *st,
				     struct pipe_frontend_drawable *pdrawable,
				     const enum st_attachment_type *statts,
				     unsigned count,
				     struct pipe_resource **out,
				     struct pipe_resource **resolve)
{
	(void)st;
	(void)resolve;

	V3DGlSurface *surf = (V3DGlSurface *)pdrawable;
	if (!surf || !out)
		return true;

	++surf->validate_count;

	for (unsigned i = 0; i < count; ++i) {
		struct pipe_resource *res = NULL;
		switch (statts[i]) {
		case ST_ATTACHMENT_BACK_LEFT:
			res = surf->color_bufs[surf->back_idx];
			break;
		case ST_ATTACHMENT_FRONT_LEFT:
			res = surf->color_bufs[(surf->num_buffers > 1U) ? (surf->back_idx ^ 1U) : 0U];
			break;
		case ST_ATTACHMENT_DEPTH_STENCIL:
			res = surf->depth_stencil;
			break;
		default:
			res = NULL;
			break;
		}
		pipe_resource_reference(&out[i], res);
	}
	return true;
}

V3DGlScreen *v3d_gl_mesa_create_screen(int drm_fd)
{
	V3DGlScreen *scr = (V3DGlScreen *)calloc(1, sizeof(*scr));
	if (!scr)
		return NULL;

	/* Ensure glapi TLS dispatch table starts pointing at noop table */
	_mesa_glapi_set_dispatch(NULL);

	driParseOptionInfo(&scr->option_info, kV3dMinimalDriConf,
			   (unsigned)(sizeof(kV3dMinimalDriConf) / sizeof(kV3dMinimalDriConf[0])));

	struct pipe_screen_config cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.options = &scr->option_cache;
	cfg.options_info = &scr->option_info;

	struct pipe_screen *pscreen = v3d_screen_create(drm_fd, &cfg, NULL);
	if (!pscreen) {
		driDestroyOptionCache(&scr->option_cache);
		driDestroyOptionInfo(&scr->option_info);
		free(scr);
		return NULL;
	}

	scr->fscreen.screen = pscreen;
	scr->depth_stencil_format = pick_depth_stencil_format(pscreen);
	scr->next_drawable_id = 1U;
	return scr;
}

void v3d_gl_mesa_destroy_screen(V3DGlScreen *scr)
{
	if (!scr)
		return;
	st_screen_destroy(&scr->fscreen);
	if (scr->fscreen.screen)
		scr->fscreen.screen->destroy(scr->fscreen.screen);
	driDestroyOptionCache(&scr->option_cache);
	driDestroyOptionInfo(&scr->option_info);
	free(scr);
}

const char *v3d_gl_mesa_screen_name(V3DGlScreen *scr)
{
	if (!scr || !scr->fscreen.screen || !scr->fscreen.screen->get_name)
		return "V3D";
	return scr->fscreen.screen->get_name(scr->fscreen.screen);
}

void v3d_gl_mesa_query_versions(V3DGlScreen *scr,
				int *gl_core, int *gl_compat,
				int *gl_es1, int *gl_es2)
{
	if (!scr)
		return;
	struct st_config_options opts;
	memset(&opts, 0, sizeof(opts));
	st_api_query_versions(&scr->fscreen, &opts,
			      gl_core, gl_compat, gl_es1, gl_es2);
}

V3DGlSurface *v3d_gl_mesa_create_surface(V3DGlScreen *scr,
					 uint32_t width, uint32_t height,
					 uint32_t pitch,
					 int prime_fd,
					 uint32_t num_buffers,
					 uint32_t buffer_offsets[2],
					 bool want_depth_stencil,
					 bool *out_zero_copy)
{
	if (!scr || !scr->fscreen.screen || width == 0U || height == 0U)
		return NULL;

	struct pipe_screen *pscreen = scr->fscreen.screen;
	V3DGlSurface *surf = (V3DGlSurface *)calloc(1, sizeof(*surf));
	if (!surf)
		return NULL;

	surf->scr = scr;
	surf->width = width;
	surf->height = height;
	surf->pitch = pitch;
	surf->num_buffers = (num_buffers >= 2U) ? 2U : 1U;
	surf->back_idx = (surf->num_buffers > 1U) ? 1U : 0U;
	surf->want_depth_stencil = want_depth_stencil;

	/* Try zero-copy import of Circle's linear BGRA8 framebuffer via PRIME FD */
	bool imported = false;
	if (prime_fd >= 0 && pscreen->resource_from_handle) {
		struct pipe_resource tmpl;
		memset(&tmpl, 0, sizeof(tmpl));
		tmpl.target = PIPE_TEXTURE_2D;
		tmpl.format = PIPE_FORMAT_B8G8R8A8_UNORM;
		tmpl.width0 = width;
		tmpl.height0 = height;
		tmpl.depth0 = 1;
		tmpl.array_size = 1;
		tmpl.last_level = 0;
		tmpl.nr_samples = 0;
		tmpl.nr_storage_samples = 0;
		tmpl.usage = PIPE_USAGE_DEFAULT;
		tmpl.bind = PIPE_BIND_RENDER_TARGET | PIPE_BIND_DISPLAY_TARGET |
			    PIPE_BIND_SCANOUT | PIPE_BIND_SHARED;

		imported = true;
		for (uint32_t i = 0; i < surf->num_buffers; ++i) {
			struct winsys_handle wh;
			memset(&wh, 0, sizeof(wh));
			wh.type = WINSYS_HANDLE_TYPE_FD;
			wh.handle = (unsigned)prime_fd;
			wh.stride = pitch;
			wh.offset = buffer_offsets ? buffer_offsets[i] : 0U;
			wh.format = DRM_FORMAT_ARGB8888;
			wh.modifier = DRM_FORMAT_MOD_LINEAR;

			surf->color_bufs[i] =
				pscreen->resource_from_handle(pscreen, &tmpl, &wh, 0);
			if (!surf->color_bufs[i]) {
				imported = false;
				break;
			}
		}

		if (!imported) {
			for (uint32_t i = 0; i < 2U; ++i)
				pipe_resource_reference(&surf->color_bufs[i], NULL);
		}
	}

	if (!imported) {
		/* Offscreen fallback render target */
		struct pipe_resource tmpl;
		memset(&tmpl, 0, sizeof(tmpl));
		tmpl.target = PIPE_TEXTURE_2D;
		tmpl.format = PIPE_FORMAT_B8G8R8A8_UNORM;
		tmpl.width0 = width;
		tmpl.height0 = height;
		tmpl.depth0 = 1;
		tmpl.array_size = 1;
		tmpl.usage = PIPE_USAGE_DEFAULT;
		tmpl.bind = PIPE_BIND_RENDER_TARGET | PIPE_BIND_SAMPLER_VIEW;

		surf->num_buffers = 1U;
		surf->back_idx = 0U;
		surf->color_bufs[0] = pscreen->resource_create(pscreen, &tmpl);
		if (!surf->color_bufs[0]) {
			free(surf);
			return NULL;
		}
	}

	surf->zero_copy = imported;
	if (out_zero_copy)
		*out_zero_copy = imported;

	/* Hardware D24S8 depth/stencil buffer (queried via is_format_supported) */
	if (want_depth_stencil && scr->depth_stencil_format != PIPE_FORMAT_NONE) {
		struct pipe_resource dtmpl;
		memset(&dtmpl, 0, sizeof(dtmpl));
		dtmpl.target = PIPE_TEXTURE_2D;
		dtmpl.format = scr->depth_stencil_format;
		dtmpl.width0 = width;
		dtmpl.height0 = height;
		dtmpl.depth0 = 1;
		dtmpl.array_size = 1;
		dtmpl.usage = PIPE_USAGE_DEFAULT;
		dtmpl.bind = PIPE_BIND_DEPTH_STENCIL;

		surf->depth_stencil = pscreen->resource_create(pscreen, &dtmpl);
		if (!surf->depth_stencil) {
			for (uint32_t i = 0; i < 2U; ++i)
				pipe_resource_reference(&surf->color_bufs[i], NULL);
			free(surf);
			return NULL;
		}
	}

	/* Configure st_visual and pipe_frontend_drawable */
	surf->visual.buffer_mask = ST_ATTACHMENT_BACK_LEFT_MASK;
	if (surf->depth_stencil)
		surf->visual.buffer_mask |= ST_ATTACHMENT_DEPTH_STENCIL_MASK;
	surf->visual.color_format = PIPE_FORMAT_B8G8R8A8_UNORM;
	surf->visual.depth_stencil_format =
		surf->depth_stencil ? scr->depth_stencil_format : PIPE_FORMAT_NONE;
	surf->visual.accum_format = PIPE_FORMAT_NONE;
	surf->visual.samples = 1;

	surf->base.stamp = 1;
	surf->base.ID = scr->next_drawable_id++;
	surf->base.fscreen = &scr->fscreen;
	surf->base.visual = &surf->visual;
	surf->base.flush_front = circle_drawable_flush_front;
	surf->base.validate = circle_drawable_validate;
	surf->base.flush_swapbuffers = circle_drawable_flush_swapbuffers;

	return surf;
}

void v3d_gl_mesa_destroy_surface(V3DGlSurface *surf)
{
	if (!surf)
		return;
	st_api_destroy_drawable(&surf->base);
	for (uint32_t i = 0; i < 2U; ++i)
		pipe_resource_reference(&surf->color_bufs[i], NULL);
	pipe_resource_reference(&surf->depth_stencil, NULL);
	free(surf);
}

uint32_t v3d_gl_mesa_surface_back_index(const V3DGlSurface *surf)
{
	return surf ? surf->back_idx : 0U;
}

uint32_t v3d_gl_mesa_surface_validate_count(const V3DGlSurface *surf)
{
	return surf ? surf->validate_count : 0U;
}

void v3d_gl_mesa_surface_advance_back(V3DGlContext *ctx, V3DGlSurface *surf)
{
	if (!surf || surf->num_buffers < 2U)
		return;
	surf->back_idx ^= 1U;
	__atomic_fetch_add(&surf->base.stamp, 1, __ATOMIC_RELEASE);
	if (ctx && ctx->st) {
		st_invalidate_buffers(ctx->st);
		st_context_invalidate_state(ctx->st, ST_INVALIDATE_FB_STATE);
	}
}

V3DGlContext *v3d_gl_mesa_create_context(V3DGlScreen *scr,
					 enum V3DGlProfile profile,
					 int major, int minor,
					 bool has_depth_stencil,
					 V3DGlContext *share_ctx)
{
	if (!scr)
		return NULL;

	V3DGlContext *ctx = (V3DGlContext *)calloc(1, sizeof(*ctx));
	if (!ctx)
		return NULL;

	struct st_context_attribs attribs;
	memset(&attribs, 0, sizeof(attribs));

	switch (profile) {
	case V3D_GL_PROFILE_CORE:
		attribs.profile = API_OPENGL_CORE;
		break;
	case V3D_GL_PROFILE_ES1:
		attribs.profile = API_OPENGLES;
		break;
	case V3D_GL_PROFILE_ES2:
		attribs.profile = API_OPENGLES2;
		break;
	case V3D_GL_PROFILE_COMPAT:
	default:
		attribs.profile = API_OPENGL_COMPAT;
		break;
	}

	attribs.major = major;
	attribs.minor = minor;
	attribs.visual.buffer_mask = ST_ATTACHMENT_BACK_LEFT_MASK;
	if (has_depth_stencil)
		attribs.visual.buffer_mask |= ST_ATTACHMENT_DEPTH_STENCIL_MASK;
	attribs.visual.color_format = PIPE_FORMAT_B8G8R8A8_UNORM;
	attribs.visual.depth_stencil_format =
		has_depth_stencil ? scr->depth_stencil_format : PIPE_FORMAT_NONE;
	attribs.visual.accum_format = PIPE_FORMAT_NONE;
	attribs.visual.samples = 1;

	enum st_context_error err = ST_CONTEXT_SUCCESS;
	ctx->st = st_api_create_context(&scr->fscreen, &attribs, &err,
					share_ctx ? share_ctx->st : NULL);
	if (!ctx->st) {
		free(ctx);
		return NULL;
	}

	ctx->scr = scr;
	return ctx;
}

void v3d_gl_mesa_destroy_context(V3DGlContext *ctx)
{
	if (!ctx)
		return;
	if (ctx->st) {
		st_context_flush(ctx->st, 0, NULL, NULL, NULL);
		st_destroy_context(ctx->st);
	}
	free(ctx);
}

bool v3d_gl_mesa_make_current(V3DGlContext *ctx,
			      V3DGlSurface *draw_surf,
			      V3DGlSurface *read_surf)
{
	return st_api_make_current(ctx ? ctx->st : NULL,
				   draw_surf ? &draw_surf->base : NULL,
				   read_surf ? &read_surf->base : NULL);
}

void v3d_gl_mesa_flush(V3DGlContext *ctx, V3DGlSurface *surf,
		       bool end_of_frame, bool wait)
{
	if (!ctx || !ctx->st)
		return;

	/* Match Mesa DRI's __DRI2_FLUSH_INVALIDATE_ANCILLARY on SwapBuffers:
	 * discard the window's depth/stencil buffer before flushing so V3D's
	 * tile-based RCL skips writing 7+ MiB of Z/Stencil back to DRAM. */
	if (end_of_frame && surf && surf->depth_stencil &&
	    ctx->st->pipe && ctx->st->pipe->invalidate_resource) {
		ctx->st->pipe->invalidate_resource(ctx->st->pipe, surf->depth_stencil);
	}

	unsigned flags = 0U;
	if (end_of_frame)
		flags |= ST_FLUSH_END_OF_FRAME;
	if (wait)
		flags |= ST_FLUSH_WAIT;

	struct pipe_fence_handle *fence = NULL;
	st_context_flush(ctx->st, flags, wait ? &fence : NULL, NULL, NULL);
	if (fence) {
		struct pipe_screen *pscreen = ctx->scr->fscreen.screen;
		if (pscreen->fence_finish)
			pscreen->fence_finish(pscreen, ctx->st->pipe, fence, OS_TIMEOUT_INFINITE);
		if (pscreen->fence_reference)
			pscreen->fence_reference(pscreen, &fence, NULL);
	}
}

bool v3d_gl_mesa_readback_surface(V3DGlContext *ctx,
				  V3DGlSurface *surf,
				  uint8_t *dst_bgra,
				  uint32_t dst_pitch)
{
	if (!ctx || !ctx->st || !ctx->st->pipe || !surf || !dst_bgra)
		return false;

	struct pipe_resource *res = surf->color_bufs[surf->back_idx];
	if (!res)
		return false;

	struct pipe_context *pipe = ctx->st->pipe;
	struct pipe_box box = { 0, 0, 0, (int)surf->width, (int)surf->height, 1 };
	struct pipe_transfer *xfer = NULL;
	uint8_t *src = (uint8_t *)pipe->texture_map(pipe, res, 0, PIPE_MAP_READ, &box, &xfer);
	if (!src || !xfer)
		return false;

	const uint32_t row_bytes = surf->width * 4U;
	for (uint32_t y = 0; y < surf->height; ++y) {
		memcpy(dst_bgra + (size_t)y * dst_pitch,
		       src + (size_t)y * xfer->stride,
		       row_bytes);
	}
	pipe->texture_unmap(pipe, xfer);
	return true;
}

void *v3d_gl_mesa_get_proc_address(const char *name)
{
	if (!name)
		return NULL;
	return (void *)_mesa_glapi_get_proc_address(name);
}

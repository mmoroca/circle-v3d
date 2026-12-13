//
// v3d_drm_shim.cpp
//
// Bare-metal implementation of libdrm / drmIoctl / drmSyncobj / v3d_drm.h
// for Mesa v3dv (Vulkan 1.3) and v3d (OpenGL ES 3.1).
//
// Compiles cleanly on both Circle AArch64 and x86_64 host (for unit tests).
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
#include "v3d_drm_shim.h"

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <drm.h>
#include <drm/v3d_drm.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <libsync.h>

// Synthetic mmap offset tag identifying a V3D GEM BO mapping.
#define V3D_MMAP_OFFSET_TAG	0x4000000000000000ULL
#define V3D_MMAP_HANDLE_SHIFT	32U
#define V3D_MMAP_HANDLE_MASK	0x00FFFFFFULL

#define V3D_MAX_SYNCOBJS	1024U
#define V3D_MAX_TRACKED_BOS	2048U
#define V3D_MAX_SYNC_FILES	(V3D_BARE_SYNC_FD_MAX - V3D_BARE_SYNC_FD_BASE)
#define V3D_MAX_PRIME_FDS	(V3D_BARE_PRIME_FD_MAX - V3D_BARE_PRIME_FD_BASE)

struct TSyncObjSlot
{
	uint8_t  in_use;
	uint8_t  signaled;
	uint64_t timeline_value;
};

struct TSyncFileSlot
{
	uint8_t in_use;
	uint8_t signaled;
};

struct TPrimeFdSlot
{
	uint8_t  in_use;
	uint32_t bo_handle;
};

static struct TV3DDrmBackend s_Backend;
static int                   s_HasBackend = 0;
static struct TSyncObjSlot   s_SyncObjs[V3D_MAX_SYNCOBJS];
static struct TSyncFileSlot  s_SyncFiles[V3D_MAX_SYNC_FILES];
static struct TPrimeFdSlot   s_PrimeFds[V3D_MAX_PRIME_FDS];
// Tracks which BO handles have been CPU-mapped via DRM_IOCTL_V3D_MMAP_BO.
// GPU-only BOs (depth/stencil, imported scanout framebuffers) never touch ARM
// caches via Mesa and skip per-submit Clean/Invalidate (saves ~43 MiB/frame).
static uint8_t               s_BoCpuMapped[V3D_MAX_TRACKED_BOS];

static inline void set_bo_cpu_mapped (uint32_t handle, uint8_t mapped)
{
	if (handle < V3D_MAX_TRACKED_BOS)
	{
		s_BoCpuMapped[handle] = mapped;
	}
}

static inline int is_bo_cpu_mapped (uint32_t handle)
{
	return (handle < V3D_MAX_TRACKED_BOS) ? (int) s_BoCpuMapped[handle] : 1;
}

void v3d_drm_shim_reset (void)
{
	memset (s_SyncObjs, 0, sizeof s_SyncObjs);
	memset (s_SyncFiles, 0, sizeof s_SyncFiles);
	memset (s_PrimeFds, 0, sizeof s_PrimeFds);
	memset (s_BoCpuMapped, 0, sizeof s_BoCpuMapped);
}

void v3d_drm_shim_set_backend (const struct TV3DDrmBackend *backend)
{
	v3d_drm_shim_reset ();
	if (backend != 0)
	{
		s_Backend    = *backend;
		s_HasBackend = 1;
	}
	else
	{
		memset (&s_Backend, 0, sizeof s_Backend);
		s_HasBackend = 0;
	}
}

static struct TSyncObjSlot *lookup_syncobj (uint32_t handle)
{
	if (handle == 0U || handle > V3D_MAX_SYNCOBJS)
	{
		return 0;
	}
	struct TSyncObjSlot *slot = &s_SyncObjs[handle - 1U];
	return slot->in_use ? slot : 0;
}

static void signal_syncobj_point (uint32_t handle, uint64_t point)
{
	struct TSyncObjSlot *slot = lookup_syncobj (handle);
	if (slot == 0)
	{
		return;
	}
	slot->signaled = 1U;
	if (point > slot->timeline_value)
	{
		slot->timeline_value = point;
	}
}

static void reset_syncobj_handle (uint32_t handle)
{
	struct TSyncObjSlot *slot = lookup_syncobj (handle);
	if (slot == 0)
	{
		return;
	}
	slot->signaled       = 0U;
	slot->timeline_value = 0ULL;
}

static void signal_multi_sync_extensions (uint64_t ext_ptr)
{
	while (ext_ptr != 0ULL)
	{
		const struct drm_v3d_extension *ext =
			(const struct drm_v3d_extension *) (uintptr_t) ext_ptr;
		if (ext->id == DRM_V3D_EXT_ID_MULTI_SYNC)
		{
			const struct drm_v3d_multi_sync *ms =
				(const struct drm_v3d_multi_sync *) ext;
			const struct drm_v3d_sem *outs =
				(const struct drm_v3d_sem *) (uintptr_t) ms->out_syncs;
			for (uint32_t i = 0U; i < ms->out_sync_count; ++i)
			{
				signal_syncobj_point (outs[i].handle, outs[i].point);
			}
		}
		ext_ptr = ext->next;
	}
}

static void sync_bo_list_for_gpu (uint64_t handles_ptr, uint32_t count)
{
	if (handles_ptr == 0ULL || count == 0U || s_Backend.sync_bo_for_gpu == 0)
	{
		return;
	}
	const uint32_t *handles = (const uint32_t *) (uintptr_t) handles_ptr;
	for (uint32_t i = 0U; i < count; ++i)
	{
		if (handles[i] != 0U && is_bo_cpu_mapped (handles[i]))
		{
			s_Backend.sync_bo_for_gpu (s_Backend.ctx, handles[i]);
		}
	}
}

static void sync_bo_list_for_cpu (uint64_t handles_ptr, uint32_t count)
{
	if (handles_ptr == 0ULL || count == 0U || s_Backend.sync_bo_for_cpu == 0)
	{
		return;
	}
	const uint32_t *handles = (const uint32_t *) (uintptr_t) handles_ptr;
	for (uint32_t i = 0U; i < count; ++i)
	{
		if (handles[i] != 0U && is_bo_cpu_mapped (handles[i]))
		{
			s_Backend.sync_bo_for_cpu (s_Backend.ctx, handles[i]);
		}
	}
}

static int handle_submit_csd_internal (const struct drm_v3d_submit_csd *args)
{
	if (s_Backend.submit_csd == 0)
	{
		errno = ENODEV;
		return -1;
	}

	sync_bo_list_for_gpu (args->bo_handles, args->bo_handle_count);

	struct TV3DDrmSubmitCSD sub;
	for (uint32_t i = 0U; i < 7U; ++i)
	{
		sub.cfg[i] = args->cfg[i];
	}

	if (s_Backend.submit_csd (s_Backend.ctx, &sub) != 0)
	{
		errno = EIO;
		return -1;
	}

	sync_bo_list_for_cpu (args->bo_handles, args->bo_handle_count);

	if (args->out_sync != 0U)
	{
		signal_syncobj_point (args->out_sync, 0ULL);
	}
	if ((args->flags & DRM_V3D_SUBMIT_EXTENSION) != 0U)
	{
		signal_multi_sync_extensions (args->extensions);
	}

	return 0;
}

static int handle_submit_cpu (const struct drm_v3d_submit_cpu *args)
{
	const uint32_t *bo_handles = (const uint32_t *) (uintptr_t) args->bo_handles;
	uint64_t ext_ptr = args->extensions;

	while (ext_ptr != 0ULL)
	{
		const struct drm_v3d_extension *ext =
			(const struct drm_v3d_extension *) (uintptr_t) ext_ptr;

		switch (ext->id)
		{
		case DRM_V3D_EXT_ID_MULTI_SYNC:
			break;

		case DRM_V3D_EXT_ID_CPU_TIMESTAMP_QUERY:
		{
			if (args->bo_handle_count < 1U || bo_handles == 0)
			{
				errno = EINVAL;
				return -1;
			}
			struct TV3DDrmBoInfo bo;
			if (s_Backend.lookup_bo (s_Backend.ctx, bo_handles[0], &bo) != 0)
			{
				errno = ENOENT;
				return -1;
			}
			const struct drm_v3d_timestamp_query *q =
				(const struct drm_v3d_timestamp_query *) ext;
			const uint32_t *offsets = (const uint32_t *) (uintptr_t) q->offsets;
			const uint32_t *syncs   = (const uint32_t *) (uintptr_t) q->syncs;
			const uint64_t now      = s_Backend.now_ns ? s_Backend.now_ns (s_Backend.ctx) : 0ULL;
			uint8_t *base           = (uint8_t *) bo.cpu_addr;

			for (uint32_t i = 0U; i < q->count; ++i)
			{
				if (offsets[i] + sizeof (uint64_t) <= bo.size)
				{
					memcpy (base + offsets[i], &now, sizeof (uint64_t));
				}
				if (syncs != 0 && syncs[i] != 0U)
				{
					signal_syncobj_point (syncs[i], 0ULL);
				}
			}
			break;
		}

		case DRM_V3D_EXT_ID_CPU_RESET_TIMESTAMP_QUERY:
		{
			if (args->bo_handle_count < 1U || bo_handles == 0)
			{
				errno = EINVAL;
				return -1;
			}
			struct TV3DDrmBoInfo bo;
			if (s_Backend.lookup_bo (s_Backend.ctx, bo_handles[0], &bo) != 0)
			{
				errno = ENOENT;
				return -1;
			}
			const struct drm_v3d_reset_timestamp_query *q =
				(const struct drm_v3d_reset_timestamp_query *) ext;
			const uint32_t *syncs = (const uint32_t *) (uintptr_t) q->syncs;
			uint8_t *base         = (uint8_t *) bo.cpu_addr;
			const uint32_t bytes  = q->count * (uint32_t) sizeof (uint64_t);

			if (q->offset + bytes <= bo.size)
			{
				memset (base + q->offset, 0, bytes);
			}
			for (uint32_t i = 0U; i < q->count; ++i)
			{
				if (syncs != 0 && syncs[i] != 0U)
				{
					reset_syncobj_handle (syncs[i]);
				}
			}
			break;
		}

		case DRM_V3D_EXT_ID_CPU_COPY_TIMESTAMP_QUERY:
		{
			if (args->bo_handle_count < 2U || bo_handles == 0)
			{
				errno = EINVAL;
				return -1;
			}
			struct TV3DDrmBoInfo dst_bo;
			struct TV3DDrmBoInfo src_bo;
			if (s_Backend.lookup_bo (s_Backend.ctx, bo_handles[0], &dst_bo) != 0 ||
			    s_Backend.lookup_bo (s_Backend.ctx, bo_handles[1], &src_bo) != 0)
			{
				errno = ENOENT;
				return -1;
			}
			const struct drm_v3d_copy_timestamp_query *q =
				(const struct drm_v3d_copy_timestamp_query *) ext;
			const uint32_t *offsets = (const uint32_t *) (uintptr_t) q->offsets;
			const uint32_t *syncs   = (const uint32_t *) (uintptr_t) q->syncs;
			const uint8_t *src_base = (const uint8_t *) src_bo.cpu_addr;
			uint8_t *dst_base       = (uint8_t *) dst_bo.cpu_addr;

			for (uint32_t i = 0U; i < q->count; ++i)
			{
				const struct TSyncObjSlot *slot =
					(syncs != 0) ? lookup_syncobj (syncs[i]) : 0;
				const uint8_t avail = (slot == 0 || slot->signaled) ? 1U : 0U;
				uint64_t val = 0ULL;
				if (offsets[i] + sizeof (uint64_t) <= src_bo.size)
				{
					memcpy (&val, src_base + offsets[i], sizeof (uint64_t));
				}

				const uint32_t dst_off = q->offset + i * q->stride;
				if (q->do_64bit)
				{
					if ((avail || q->do_partial) && dst_off + 8U <= dst_bo.size)
					{
						memcpy (dst_base + dst_off, &val, 8U);
					}
					if (q->availability_bit && dst_off + 16U <= dst_bo.size)
					{
						uint64_t a64 = avail;
						memcpy (dst_base + dst_off + 8U, &a64, 8U);
					}
				}
				else
				{
					if ((avail || q->do_partial) && dst_off + 4U <= dst_bo.size)
					{
						uint32_t v32 = (uint32_t) val;
						memcpy (dst_base + dst_off, &v32, 4U);
					}
					if (q->availability_bit && dst_off + 8U <= dst_bo.size)
					{
						uint32_t a32 = avail;
						memcpy (dst_base + dst_off + 4U, &a32, 4U);
					}
				}
			}
			break;
		}

		case DRM_V3D_EXT_ID_CPU_INDIRECT_CSD:
		{
			if (args->bo_handle_count < 1U || bo_handles == 0)
			{
				errno = EINVAL;
				return -1;
			}
			const struct drm_v3d_indirect_csd *icsd =
				(const struct drm_v3d_indirect_csd *) ext;
			struct TV3DDrmBoInfo indirect_bo;
			if (s_Backend.lookup_bo (s_Backend.ctx, icsd->indirect, &indirect_bo) != 0)
			{
				errno = ENOENT;
				return -1;
			}
			if (s_Backend.sync_bo_for_cpu != 0)
			{
				s_Backend.sync_bo_for_cpu (s_Backend.ctx, icsd->indirect);
			}
			if (icsd->offset + 12U > indirect_bo.size)
			{
				errno = EINVAL;
				return -1;
			}
			uint32_t wg[3];
			memcpy (wg, (const uint8_t *) indirect_bo.cpu_addr + icsd->offset, 12U);
			if (wg[0] == 0U || wg[1] == 0U || wg[2] == 0U)
			{
				break;
			}

			struct drm_v3d_submit_csd csd = icsd->submit;
			csd.cfg[0] = (wg[0] << 16) | (csd.cfg[0] & 0xFFFFU);
			csd.cfg[1] = (wg[1] << 16) | (csd.cfg[1] & 0xFFFFU);
			csd.cfg[2] = (wg[2] << 16) | (csd.cfg[2] & 0xFFFFU);
			const uint32_t batches = ((icsd->wg_size + 15U) / 16U) * wg[0] * wg[1] * wg[2];
			csd.cfg[4] = (batches > 0U) ? (batches - 1U) : 0U;

			struct TV3DDrmBoInfo uniform_bo;
			if (s_Backend.lookup_bo (s_Backend.ctx, bo_handles[0], &uniform_bo) == 0)
			{
				uint32_t *u = (uint32_t *) uniform_bo.cpu_addr;
				for (uint32_t k = 0U; k < 3U; ++k)
				{
					if (icsd->wg_uniform_offsets[k] != 0xFFFFFFFFU &&
					    (icsd->wg_uniform_offsets[k] + 1U) * 4U <= uniform_bo.size)
					{
						u[icsd->wg_uniform_offsets[k]] = wg[k];
					}
				}
			}

			if (handle_submit_csd_internal (&csd) != 0)
			{
				return -1;
			}
			break;
		}

		default:
			errno = EINVAL;
			return -1;
		}

		ext_ptr = ext->next;
	}

	if ((args->flags & DRM_V3D_SUBMIT_EXTENSION) != 0U)
	{
		signal_multi_sync_extensions (args->extensions);
	}

	return 0;
}

// =========================================================================
// Bare-metal POSIX helpers
// =========================================================================

extern "C" int v3d_drm_open_render_node (const char *path)
{
	if (path == 0)
	{
		return -1;
	}
	if (strcmp (path, "/dev/dri/renderD128") == 0)
	{
		return V3D_BARE_RENDER_FD;
	}
	if (strcmp (path, "/dev/dri/card0") == 0)
	{
		return V3D_BARE_PRIMARY_FD;
	}
	return -1;
}

extern "C" int v3d_drm_is_shim_fd (int fd)
{
	return (fd == V3D_BARE_RENDER_FD) ||
	       (fd == V3D_BARE_PRIMARY_FD) ||
	       (fd >= V3D_BARE_SYNC_FD_BASE && fd < V3D_BARE_SYNC_FD_MAX) ||
	       (fd >= V3D_BARE_PRIME_FD_BASE && fd < V3D_BARE_PRIME_FD_MAX);
}

extern "C" int v3d_drm_close_fd (int fd)
{
	if (fd == V3D_BARE_RENDER_FD || fd == V3D_BARE_PRIMARY_FD)
	{
		return 0;
	}
	if (fd >= V3D_BARE_SYNC_FD_BASE && fd < V3D_BARE_SYNC_FD_MAX)
	{
		s_SyncFiles[fd - V3D_BARE_SYNC_FD_BASE].in_use   = 0U;
		s_SyncFiles[fd - V3D_BARE_SYNC_FD_BASE].signaled = 0U;
		return 0;
	}
	if (fd >= V3D_BARE_PRIME_FD_BASE && fd < V3D_BARE_PRIME_FD_MAX)
	{
		s_PrimeFds[fd - V3D_BARE_PRIME_FD_BASE].in_use    = 0U;
		s_PrimeFds[fd - V3D_BARE_PRIME_FD_BASE].bo_handle = 0U;
		return 0;
	}
	errno = EBADF;
	return -1;
}

extern "C" void *v3d_drm_mmap (void *addr, size_t length, int prot, int flags,
			       int fd, int64_t offset)
{
	(void) addr;
	(void) prot;
	(void) flags;

	if ((fd == V3D_BARE_RENDER_FD || fd == V3D_BARE_PRIMARY_FD) &&
	    s_HasBackend && s_Backend.lookup_bo != 0)
	{
		const uint64_t uoff = (uint64_t) offset;
		if ((uoff & V3D_MMAP_OFFSET_TAG) != 0ULL)
		{
			const uint32_t handle = (uint32_t) ((uoff >> V3D_MMAP_HANDLE_SHIFT) & V3D_MMAP_HANDLE_MASK);
			struct TV3DDrmBoInfo bo;
			if (s_Backend.lookup_bo (s_Backend.ctx, handle, &bo) == 0 &&
			    length <= bo.size)
			{
				return bo.cpu_addr;
			}
		}
		errno = EINVAL;
		return (void *) -1;
	}

	// Anonymous mappings (e.g. Mesa util / shader arenas) fall back to calloc().
	if (fd < 0)
	{
		void *p = calloc (1U, length > 0U ? length : 1U);
		if (p == 0)
		{
			errno = ENOMEM;
			return (void *) -1;
		}
		return p;
	}

	errno = EINVAL;
	return (void *) -1;
}

extern "C" int v3d_drm_munmap (void *addr, size_t length)
{
	(void) addr;
	(void) length;
	// BO CPU pointers remain valid until GEM_CLOSE; nothing to unmap in identity VA space.
	return 0;
}

extern "C" int v3d_drm_import_external_bo (void *phys_addr, uint32_t size,
					   uint32_t *out_handle, uint32_t *out_size)
{
	if (!s_HasBackend || s_Backend.import_external_bo == 0 || phys_addr == 0 || size == 0U)
	{
		errno = ENODEV;
		return -1;
	}
	struct TV3DDrmBoInfo bo;
	memset (&bo, 0, sizeof (bo));
	if (s_Backend.import_external_bo (s_Backend.ctx, phys_addr, size, &bo) != 0)
	{
		errno = EINVAL;
		return -1;
	}
	set_bo_cpu_mapped (bo.handle, 0U);
	if (out_handle != 0)
	{
		*out_handle = bo.handle;
	}
	if (out_size != 0)
	{
		*out_size = bo.size;
	}
	return 0;
}

extern "C" int64_t v3d_drm_prime_fd_size (int fd)
{
	if (!s_HasBackend || s_Backend.lookup_bo == 0 ||
	    fd < V3D_BARE_PRIME_FD_BASE || fd >= V3D_BARE_PRIME_FD_MAX)
	{
		return -1;
	}
	const struct TPrimeFdSlot *slot = &s_PrimeFds[fd - V3D_BARE_PRIME_FD_BASE];
	if (!slot->in_use)
	{
		return -1;
	}
	struct TV3DDrmBoInfo bo;
	if (s_Backend.lookup_bo (s_Backend.ctx, slot->bo_handle, &bo) != 0)
	{
		return -1;
	}
	return (int64_t) bo.size;
}

// =========================================================================
// libdrm public API implementation
// =========================================================================

extern "C" int drmIoctl (int fd, unsigned long request, void *arg)
{
	// Handle Linux sync_file SYNC_IOC_MERGE on exported sync_file FDs.
	if (fd >= V3D_BARE_SYNC_FD_BASE && fd < V3D_BARE_SYNC_FD_MAX)
	{
		if (request == SYNC_IOC_MERGE && arg != 0)
		{
			struct sync_merge_data *m = (struct sync_merge_data *) arg;
			const struct TSyncFileSlot *a = &s_SyncFiles[fd - V3D_BARE_SYNC_FD_BASE];
			if (!a->in_use ||
			    m->fd2 < V3D_BARE_SYNC_FD_BASE || m->fd2 >= V3D_BARE_SYNC_FD_MAX)
			{
				errno = EBADF;
				return -1;
			}
			const struct TSyncFileSlot *b = &s_SyncFiles[m->fd2 - V3D_BARE_SYNC_FD_BASE];
			if (!b->in_use)
			{
				errno = EBADF;
				return -1;
			}
			for (uint32_t i = 0U; i < V3D_MAX_SYNC_FILES; ++i)
			{
				if (!s_SyncFiles[i].in_use)
				{
					s_SyncFiles[i].in_use   = 1U;
					s_SyncFiles[i].signaled = (a->signaled && b->signaled) ? 1U : 0U;
					m->fence = (int32_t) (V3D_BARE_SYNC_FD_BASE + i);
					return 0;
				}
			}
			errno = EMFILE;
			return -1;
		}
		errno = ENOTTY;
		return -1;
	}

	if ((fd != V3D_BARE_RENDER_FD && fd != V3D_BARE_PRIMARY_FD) || !s_HasBackend || arg == 0)
	{
		errno = EBADF;
		return -1;
	}

	switch (request)
	{
	case DRM_IOCTL_V3D_GET_PARAM:
	{
		struct drm_v3d_get_param *p = (struct drm_v3d_get_param *) arg;
		if (p->pad != 0U)
		{
			errno = EINVAL;
			return -1;
		}
		if (p->param == DRM_V3D_PARAM_SUPPORTS_MULTISYNC_EXT ||
		    p->param == DRM_V3D_PARAM_SUPPORTS_CPU_QUEUE)
		{
			p->value = 1ULL;
			return 0;
		}
		if (p->param == DRM_V3D_PARAM_SUPPORTS_PERFMON ||
		    p->param == DRM_V3D_PARAM_MAX_PERF_COUNTERS ||
		    p->param == DRM_V3D_PARAM_SUPPORTS_TFU_CCOL)
		{
			p->value = 0ULL;
			return 0;
		}
		uint64_t val = 0ULL;
		if (s_Backend.get_param (s_Backend.ctx, p->param, &val) != 0)
		{
			errno = EINVAL;
			return -1;
		}
		p->value = val;
		return 0;
	}

	case DRM_IOCTL_V3D_CREATE_BO:
	{
		struct drm_v3d_create_bo *c = (struct drm_v3d_create_bo *) arg;
		struct TV3DDrmBoInfo bo;
		if (s_Backend.create_bo (s_Backend.ctx, c->size, &bo) != 0)
		{
			errno = ENOMEM;
			return -1;
		}
		set_bo_cpu_mapped (bo.handle, 0U);
		c->handle = bo.handle;
		c->offset = bo.gpu_offset;
		return 0;
	}

	case DRM_IOCTL_V3D_GET_BO_OFFSET:
	{
		struct drm_v3d_get_bo_offset *g = (struct drm_v3d_get_bo_offset *) arg;
		struct TV3DDrmBoInfo bo;
		if (s_Backend.lookup_bo (s_Backend.ctx, g->handle, &bo) != 0)
		{
			errno = ENOENT;
			return -1;
		}
		g->offset = bo.gpu_offset;
		return 0;
	}

	case DRM_IOCTL_V3D_MMAP_BO:
	{
		struct drm_v3d_mmap_bo *m = (struct drm_v3d_mmap_bo *) arg;
		struct TV3DDrmBoInfo bo;
		if (s_Backend.lookup_bo (s_Backend.ctx, m->handle, &bo) != 0)
		{
			errno = ENOENT;
			return -1;
		}
		set_bo_cpu_mapped (m->handle, 1U);
		m->offset = V3D_MMAP_OFFSET_TAG |
			    (((uint64_t) m->handle & V3D_MMAP_HANDLE_MASK) << V3D_MMAP_HANDLE_SHIFT);
		return 0;
	}

	case DRM_IOCTL_V3D_WAIT_BO:
	{
		struct drm_v3d_wait_bo *w = (struct drm_v3d_wait_bo *) arg;
		struct TV3DDrmBoInfo bo;
		if (s_Backend.lookup_bo (s_Backend.ctx, w->handle, &bo) != 0)
		{
			errno = ENOENT;
			return -1;
		}
		if (s_Backend.sync_bo_for_cpu != 0 && is_bo_cpu_mapped (w->handle))
		{
			s_Backend.sync_bo_for_cpu (s_Backend.ctx, w->handle);
		}
		return 0;
	}

	case DRM_IOCTL_GEM_CLOSE:
	{
		struct drm_gem_close *c = (struct drm_gem_close *) arg;
		set_bo_cpu_mapped (c->handle, 0U);
		if (s_Backend.destroy_bo (s_Backend.ctx, c->handle) != 0)
		{
			errno = ENOENT;
			return -1;
		}
		return 0;
	}

	case DRM_IOCTL_V3D_SUBMIT_CL:
	{
		const struct drm_v3d_submit_cl *s = (const struct drm_v3d_submit_cl *) arg;
		sync_bo_list_for_gpu (s->bo_handles, s->bo_handle_count);

		struct TV3DDrmSubmitCL sub;
		sub.bcl_start = s->bcl_start;
		sub.bcl_end   = s->bcl_end;
		sub.rcl_start = s->rcl_start;
		sub.rcl_end   = s->rcl_end;
		sub.qma       = s->qma;
		sub.qms       = s->qms;
		sub.qts       = s->qts;
		sub.flags     = s->flags;

		if (s_Backend.submit_cl (s_Backend.ctx, &sub) != 0)
		{
			errno = EIO;
			return -1;
		}

		sync_bo_list_for_cpu (s->bo_handles, s->bo_handle_count);

		if (s->out_sync != 0U)
		{
			signal_syncobj_point (s->out_sync, 0ULL);
		}
		if ((s->flags & DRM_V3D_SUBMIT_EXTENSION) != 0U)
		{
			signal_multi_sync_extensions (s->extensions);
		}
		return 0;
	}

	case DRM_IOCTL_V3D_SUBMIT_TFU:
	{
		const struct drm_v3d_submit_tfu *t = (const struct drm_v3d_submit_tfu *) arg;
		for (uint32_t i = 0U; i < 4U; ++i)
		{
			if (t->bo_handles[i] != 0U && s_Backend.sync_bo_for_gpu != 0)
			{
				s_Backend.sync_bo_for_gpu (s_Backend.ctx, t->bo_handles[i]);
			}
		}

		struct TV3DDrmSubmitTFU sub;
		sub.icfg = t->icfg;
		sub.iia  = t->iia;
		sub.iis  = t->iis;
		sub.ica  = t->ica;
		sub.iua  = t->iua;
		sub.ioa  = t->ioa;
		sub.ios  = t->ios;
		sub.ioc  = t->v71.ioc;
		for (uint32_t i = 0U; i < 4U; ++i)
		{
			sub.coef[i] = t->coef[i];
		}

		if (s_Backend.submit_tfu (s_Backend.ctx, &sub) != 0)
		{
			errno = EIO;
			return -1;
		}

		if (t->bo_handles[0] != 0U && s_Backend.sync_bo_for_cpu != 0)
		{
			s_Backend.sync_bo_for_cpu (s_Backend.ctx, t->bo_handles[0]);
		}
		if (t->out_sync != 0U)
		{
			signal_syncobj_point (t->out_sync, 0ULL);
		}
		if ((t->flags & DRM_V3D_SUBMIT_EXTENSION) != 0U)
		{
			signal_multi_sync_extensions (t->extensions);
		}
		return 0;
	}

	case DRM_IOCTL_V3D_SUBMIT_CSD:
		return handle_submit_csd_internal ((const struct drm_v3d_submit_csd *) arg);

	case DRM_IOCTL_V3D_SUBMIT_CPU:
		return handle_submit_cpu ((const struct drm_v3d_submit_cpu *) arg);

	case DRM_IOCTL_GET_CAP:
	{
		struct drm_get_cap *cap = (struct drm_get_cap *) arg;
		switch (cap->capability)
		{
		case DRM_CAP_SYNCOBJ:
		case DRM_CAP_SYNCOBJ_TIMELINE:
		case DRM_CAP_PRIME:
			cap->value = 1ULL;
			return 0;
		default:
			cap->value = 0ULL;
			return 0;
		}
	}

	case DRM_IOCTL_SYNCOBJ_CREATE:
	{
		struct drm_syncobj_create *s = (struct drm_syncobj_create *) arg;
		return drmSyncobjCreate (fd, s->flags, &s->handle);
	}

	case DRM_IOCTL_SYNCOBJ_DESTROY:
	{
		struct drm_syncobj_destroy *s = (struct drm_syncobj_destroy *) arg;
		return drmSyncobjDestroy (fd, s->handle);
	}

	case DRM_IOCTL_SYNCOBJ_RESET:
	{
		struct drm_syncobj_array *a = (struct drm_syncobj_array *) arg;
		return drmSyncobjReset (fd, (const uint32_t *) (uintptr_t) a->handles, a->count_handles);
	}

	case DRM_IOCTL_SYNCOBJ_SIGNAL:
	{
		struct drm_syncobj_array *a = (struct drm_syncobj_array *) arg;
		return drmSyncobjSignal (fd, (const uint32_t *) (uintptr_t) a->handles, a->count_handles);
	}

	case DRM_IOCTL_SYNCOBJ_WAIT:
	{
		struct drm_syncobj_wait *w = (struct drm_syncobj_wait *) arg;
		return drmSyncobjWait (fd, (uint32_t *) (uintptr_t) w->handles,
				       w->count_handles, w->timeout_nsec,
				       w->flags, &w->first_signaled);
	}

	case DRM_IOCTL_SYNCOBJ_TIMELINE_WAIT:
	{
		struct drm_syncobj_timeline_wait *w = (struct drm_syncobj_timeline_wait *) arg;
		return drmSyncobjTimelineWait (fd, (uint32_t *) (uintptr_t) w->handles,
					       (uint64_t *) (uintptr_t) w->points,
					       w->count_handles, w->timeout_nsec,
					       w->flags, &w->first_signaled);
	}

	case DRM_IOCTL_SYNCOBJ_TIMELINE_SIGNAL:
	{
		struct drm_syncobj_timeline_array *a = (struct drm_syncobj_timeline_array *) arg;
		return drmSyncobjTimelineSignal (fd, (const uint32_t *) (uintptr_t) a->handles,
						 (uint64_t *) (uintptr_t) a->points, a->count_handles);
	}

	case DRM_IOCTL_SYNCOBJ_QUERY:
	{
		struct drm_syncobj_timeline_array *a = (struct drm_syncobj_timeline_array *) arg;
		return drmSyncobjQuery2 (fd, (uint32_t *) (uintptr_t) a->handles,
					 (uint64_t *) (uintptr_t) a->points,
					 a->count_handles, a->flags);
	}

	case DRM_IOCTL_SYNCOBJ_TRANSFER:
	{
		struct drm_syncobj_transfer *t = (struct drm_syncobj_transfer *) arg;
		return drmSyncobjTransfer (fd, t->dst_handle, t->dst_point,
					   t->src_handle, t->src_point, t->flags);
	}

	default:
		errno = ENOSYS;
		return -1;
	}
}

// =========================================================================
// drmSyncobj API
// =========================================================================

extern "C" int drmSyncobjCreate (int fd, uint32_t flags, uint32_t *handle)
{
	(void) fd;
	if (handle == 0)
	{
		errno = EINVAL;
		return -1;
	}
	for (uint32_t i = 0U; i < V3D_MAX_SYNCOBJS; ++i)
	{
		if (!s_SyncObjs[i].in_use)
		{
			s_SyncObjs[i].in_use         = 1U;
			s_SyncObjs[i].signaled       = (flags & DRM_SYNCOBJ_CREATE_SIGNALED) ? 1U : 0U;
			s_SyncObjs[i].timeline_value = 0ULL;
			*handle = i + 1U;
			return 0;
		}
	}
	errno = ENOMEM;
	return -1;
}

extern "C" int drmSyncobjDestroy (int fd, uint32_t handle)
{
	(void) fd;
	struct TSyncObjSlot *slot = lookup_syncobj (handle);
	if (slot == 0)
	{
		errno = ENOENT;
		return -1;
	}
	slot->in_use         = 0U;
	slot->signaled       = 0U;
	slot->timeline_value = 0ULL;
	return 0;
}

extern "C" int drmSyncobjReset (int fd, const uint32_t *handles, uint32_t handle_count)
{
	(void) fd;
	for (uint32_t i = 0U; i < handle_count; ++i)
	{
		reset_syncobj_handle (handles[i]);
	}
	return 0;
}

extern "C" int drmSyncobjSignal (int fd, const uint32_t *handles, uint32_t handle_count)
{
	(void) fd;
	for (uint32_t i = 0U; i < handle_count; ++i)
	{
		signal_syncobj_point (handles[i], 0ULL);
	}
	return 0;
}

extern "C" int drmSyncobjWait (int fd, uint32_t *handles, unsigned num_handles,
			       int64_t timeout_nsec, unsigned flags,
			       uint32_t *first_signaled)
{
	(void) fd;
	(void) timeout_nsec;

	if (num_handles == 0U)
	{
		return 0;
	}

	const int wait_all = (flags & DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL) != 0U;
	uint32_t signaled_count = 0U;
	uint32_t first_idx      = 0U;

	for (unsigned i = 0U; i < num_handles; ++i)
	{
		struct TSyncObjSlot *slot = lookup_syncobj (handles[i]);
		if (slot == 0)
		{
			errno = ENOENT;
			return -1;
		}
		if (slot->signaled)
		{
			if (signaled_count == 0U)
			{
				first_idx = i;
			}
			signaled_count++;
		}
	}

	if ((wait_all && signaled_count == num_handles) ||
	    (!wait_all && signaled_count > 0U))
	{
		if (first_signaled != 0)
		{
			*first_signaled = first_idx;
		}
		return 0;
	}

	errno = ETIME;
	return -1;
}

extern "C" int drmSyncobjTimelineWait (int fd, uint32_t *handles, uint64_t *points,
				       unsigned num_handles, int64_t timeout_nsec,
				       unsigned flags, uint32_t *first_signaled)
{
	(void) fd;
	(void) timeout_nsec;

	if (num_handles == 0U)
	{
		return 0;
	}

	const int wait_all = (flags & DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL) != 0U;
	uint32_t ready_count = 0U;
	uint32_t first_idx   = 0U;

	for (unsigned i = 0U; i < num_handles; ++i)
	{
		struct TSyncObjSlot *slot = lookup_syncobj (handles[i]);
		if (slot == 0)
		{
			errno = ENOENT;
			return -1;
		}
		const uint64_t target = (points != 0) ? points[i] : 0ULL;
		const int is_ready    = (target == 0ULL)
					? (slot->signaled != 0U)
					: (slot->signaled != 0U && slot->timeline_value >= target);
		if (is_ready)
		{
			if (ready_count == 0U)
			{
				first_idx = i;
			}
			ready_count++;
		}
	}

	if ((wait_all && ready_count == num_handles) ||
	    (!wait_all && ready_count > 0U))
	{
		if (first_signaled != 0)
		{
			*first_signaled = first_idx;
		}
		return 0;
	}

	errno = ETIME;
	return -1;
}

extern "C" int drmSyncobjTimelineSignal (int fd, const uint32_t *handles,
					 uint64_t *points, uint32_t handle_count)
{
	(void) fd;
	for (uint32_t i = 0U; i < handle_count; ++i)
	{
		signal_syncobj_point (handles[i], (points != 0) ? points[i] : 0ULL);
	}
	return 0;
}

extern "C" int drmSyncobjQuery (int fd, uint32_t *handles, uint64_t *points,
				uint32_t handle_count)
{
	return drmSyncobjQuery2 (fd, handles, points, handle_count, 0U);
}

extern "C" int drmSyncobjQuery2 (int fd, uint32_t *handles, uint64_t *points,
				 uint32_t handle_count, uint32_t flags)
{
	(void) fd;
	(void) flags;
	for (uint32_t i = 0U; i < handle_count; ++i)
	{
		struct TSyncObjSlot *slot = lookup_syncobj (handles[i]);
		if (slot == 0)
		{
			errno = ENOENT;
			return -1;
		}
		points[i] = slot->timeline_value;
	}
	return 0;
}

extern "C" int drmSyncobjTransfer (int fd, uint32_t dst_handle, uint64_t dst_point,
				   uint32_t src_handle, uint64_t src_point,
				   uint32_t flags)
{
	(void) fd;
	(void) src_point;
	(void) flags;
	struct TSyncObjSlot *src = lookup_syncobj (src_handle);
	struct TSyncObjSlot *dst = lookup_syncobj (dst_handle);
	if (src == 0 || dst == 0)
	{
		errno = ENOENT;
		return -1;
	}
	dst->signaled = src->signaled;
	if (dst_point != 0ULL && src->signaled)
	{
		if (dst_point > dst->timeline_value)
		{
			dst->timeline_value = dst_point;
		}
	}
	else if (src->timeline_value > dst->timeline_value)
	{
		dst->timeline_value = src->timeline_value;
	}
	return 0;
}

extern "C" int drmSyncobjExportSyncFile (int fd, uint32_t handle, int *sync_file_fd)
{
	(void) fd;
	struct TSyncObjSlot *slot = lookup_syncobj (handle);
	if (slot == 0 || sync_file_fd == 0)
	{
		errno = EINVAL;
		return -1;
	}
	for (uint32_t i = 0U; i < V3D_MAX_SYNC_FILES; ++i)
	{
		if (!s_SyncFiles[i].in_use)
		{
			s_SyncFiles[i].in_use   = 1U;
			s_SyncFiles[i].signaled = slot->signaled;
			*sync_file_fd = (int) (V3D_BARE_SYNC_FD_BASE + i);
			return 0;
		}
	}
	errno = EMFILE;
	return -1;
}

extern "C" int drmSyncobjImportSyncFile (int fd, uint32_t handle, int sync_file_fd)
{
	(void) fd;
	struct TSyncObjSlot *slot = lookup_syncobj (handle);
	if (slot == 0)
	{
		errno = ENOENT;
		return -1;
	}
	if (sync_file_fd < 0)
	{
		slot->signaled = 1U;
		return 0;
	}
	if (sync_file_fd < V3D_BARE_SYNC_FD_BASE || sync_file_fd >= V3D_BARE_SYNC_FD_MAX)
	{
		errno = EBADF;
		return -1;
	}
	const struct TSyncFileSlot *sf = &s_SyncFiles[sync_file_fd - V3D_BARE_SYNC_FD_BASE];
	if (!sf->in_use)
	{
		errno = EBADF;
		return -1;
	}
	slot->signaled = sf->signaled;
	return 0;
}

extern "C" int drmSyncobjHandleToFD (int fd, uint32_t handle, int *obj_fd)
{
	return drmSyncobjExportSyncFile (fd, handle, obj_fd);
}

extern "C" int drmSyncobjFDToHandle (int fd, int obj_fd, uint32_t *handle)
{
	if (drmSyncobjCreate (fd, 0U, handle) != 0)
	{
		return -1;
	}
	return drmSyncobjImportSyncFile (fd, *handle, obj_fd);
}

// =========================================================================
// Device discovery, version, prime, and minimal KMS stubs
// =========================================================================

extern "C" int drmGetCap (int fd, uint64_t capability, uint64_t *value)
{
	struct drm_get_cap cap;
	cap.capability = capability;
	cap.value      = 0ULL;
	if (drmIoctl (fd, DRM_IOCTL_GET_CAP, &cap) != 0)
	{
		return -1;
	}
	if (value != 0)
	{
		*value = cap.value;
	}
	return 0;
}

extern "C" drmVersionPtr drmGetVersion (int fd)
{
	if (fd != V3D_BARE_RENDER_FD && fd != V3D_BARE_PRIMARY_FD)
	{
		errno = EBADF;
		return 0;
	}

	drmVersionPtr v = (drmVersionPtr) calloc (1U, sizeof (*v));
	if (v == 0)
	{
		return 0;
	}
	v->version_major      = 1;
	v->version_minor      = 0;
	v->version_patchlevel = 0;
	v->name               = strdup ("v3d");
	v->name_len           = 3;
	v->date               = strdup ("20261210");
	v->date_len           = 8;
	// Returning "shim" tells Mesa v3dv to use synchronous in-thread queue submission
	// instead of spawning a POSIX background submit thread (v3dv_device.c:1571).
	v->desc               = strdup ("shim");
	v->desc_len           = 4;
	return v;
}

extern "C" void drmFreeVersion (drmVersionPtr v)
{
	if (v == 0)
	{
		return;
	}
	free (v->name);
	free (v->date);
	free (v->desc);
	free (v);
}

static drmDevicePtr alloc_static_v3d_device (void)
{
	drmDevicePtr dev = (drmDevicePtr) calloc (1U, sizeof (*dev));
	if (dev == 0)
	{
		return 0;
	}
	dev->nodes = (char **) calloc (DRM_NODE_MAX, sizeof (char *));
	if (dev->nodes == 0)
	{
		free (dev);
		return 0;
	}
	dev->available_nodes          = (1 << DRM_NODE_PRIMARY) | (1 << DRM_NODE_RENDER);
	dev->nodes[DRM_NODE_PRIMARY]  = strdup ("/dev/dri/card0");
	dev->nodes[DRM_NODE_RENDER]   = strdup ("/dev/dri/renderD128");
	dev->bustype                 = DRM_BUS_PLATFORM;
	dev->businfo.platform        = (drmPlatformBusInfoPtr) calloc (1U, sizeof (drmPlatformBusInfo));
	dev->deviceinfo.platform     = (drmPlatformDeviceInfoPtr) calloc (1U, sizeof (drmPlatformDeviceInfo));
	if (dev->businfo.platform != 0)
	{
		strncpy (dev->businfo.platform->fullname, "v3d", DRM_PLATFORM_DEVICE_NAME_LEN - 1);
	}
	return dev;
}

extern "C" int drmGetDevices2 (uint32_t flags, drmDevicePtr devices[], int max_devices)
{
	(void) flags;
	if (!s_HasBackend)
	{
		return 0;
	}
	if (devices == 0 || max_devices <= 0)
	{
		return 1;
	}
	devices[0] = alloc_static_v3d_device ();
	return (devices[0] != 0) ? 1 : -ENOMEM;
}

extern "C" int drmGetDeviceFromDevId (dev_t dev_id, uint32_t flags, drmDevicePtr *device)
{
	(void) dev_id;
	(void) flags;
	if (!s_HasBackend || device == 0)
	{
		return -ENODEV;
	}
	*device = alloc_static_v3d_device ();
	return (*device != 0) ? 0 : -ENOMEM;
}

extern "C" void drmFreeDevice (drmDevicePtr *device)
{
	if (device == 0 || *device == 0)
	{
		return;
	}
	drmDevicePtr dev = *device;
	if (dev->nodes != 0)
	{
		for (int i = 0; i < DRM_NODE_MAX; ++i)
		{
			free (dev->nodes[i]);
		}
		free (dev->nodes);
	}
	free (dev->businfo.platform);
	free (dev->deviceinfo.platform);
	free (dev);
	*device = 0;
}

extern "C" void drmFreeDevices (drmDevicePtr devices[], int count)
{
	if (devices == 0)
	{
		return;
	}
	for (int i = 0; i < count; ++i)
	{
		drmFreeDevice (&devices[i]);
	}
}

extern "C" int drmPrimeHandleToFD (int fd, uint32_t handle, uint32_t flags, int *prime_fd)
{
	(void) fd;
	(void) flags;
	if (!s_HasBackend || prime_fd == 0)
	{
		errno = EINVAL;
		return -1;
	}
	struct TV3DDrmBoInfo bo;
	if (s_Backend.lookup_bo (s_Backend.ctx, handle, &bo) != 0)
	{
		errno = ENOENT;
		return -1;
	}
	for (uint32_t i = 0U; i < V3D_MAX_PRIME_FDS; ++i)
	{
		if (!s_PrimeFds[i].in_use)
		{
			s_PrimeFds[i].in_use    = 1U;
			s_PrimeFds[i].bo_handle = handle;
			*prime_fd = (int) (V3D_BARE_PRIME_FD_BASE + i);
			return 0;
		}
	}
	errno = EMFILE;
	return -1;
}

extern "C" int drmPrimeFDToHandle (int fd, int prime_fd, uint32_t *handle)
{
	(void) fd;
	if (handle == 0 || prime_fd < V3D_BARE_PRIME_FD_BASE || prime_fd >= V3D_BARE_PRIME_FD_MAX)
	{
		errno = EBADF;
		return -1;
	}
	const struct TPrimeFdSlot *slot = &s_PrimeFds[prime_fd - V3D_BARE_PRIME_FD_BASE];
	if (!slot->in_use)
	{
		errno = EBADF;
		return -1;
	}
	*handle = slot->bo_handle;
	return 0;
}

extern "C" int drmIsKMS (int fd)
{
	(void) fd;
	return 0;
}

extern "C" drmModeResPtr drmModeGetResources (int fd)
{
	(void) fd;
	return 0;
}

extern "C" void drmModeFreeResources (drmModeResPtr ptr)
{
	(void) ptr;
}

extern "C" drmModeConnectorPtr drmModeGetConnector (int fd, uint32_t connectorId)
{
	(void) fd;
	(void) connectorId;
	return 0;
}

extern "C" void drmModeFreeConnector (drmModeConnectorPtr ptr)
{
	(void) ptr;
}

// Additional libdrm / KMS entrypoints referenced by Mesa vulkan_wsi (unused when display_fd == -1).
extern "C" int drmGetDevice2 (int fd, uint32_t flags, drmDevicePtr *device)
{
	(void) flags;
	if ((fd != V3D_BARE_RENDER_FD && fd != V3D_BARE_PRIMARY_FD) || !s_HasBackend || device == 0)
	{
		return -ENODEV;
	}
	*device = alloc_static_v3d_device ();
	return (*device != 0) ? 0 : -ENOMEM;
}

extern "C" int drmDevicesEqual (drmDevicePtr a, drmDevicePtr b)
{
	if (a == 0 || b == 0)
	{
		return 0;
	}
	return (a->bustype == b->bustype && a->available_nodes == b->available_nodes) ? 1 : 0;
}

extern "C" int drmAuthMagic (int fd, uint32_t magic) { (void) fd; (void) magic; return 0; }
extern "C" int drmSetClientCap (int fd, uint64_t cap, uint64_t val) { (void) fd; (void) cap; (void) val; return 0; }
extern "C" int drmSetMaster (int fd) { (void) fd; return 0; }
extern "C" int drmDropMaster (int fd) { (void) fd; return 0; }
extern "C" int drmIsMaster (int fd) { (void) fd; return 0; }
extern "C" int drmHandleEvent (int fd, drmEventContextPtr evctx) { (void) fd; (void) evctx; return -ENOSYS; }
extern "C" int drmCrtcGetSequence (int fd, uint32_t crtcId, uint64_t *seq, uint64_t *ns)
{
	(void) fd; (void) crtcId;
	if (seq != 0) *seq = 0ULL;
	if (ns != 0) *ns = 0ULL;
	return -ENOSYS;
}
extern "C" int drmCrtcQueueSequence (int fd, uint32_t crtcId, uint32_t flags,
				     uint64_t seq, uint64_t *seq_queued, uint64_t user_data)
{
	(void) fd; (void) crtcId; (void) flags; (void) seq; (void) seq_queued; (void) user_data;
	return -ENOSYS;
}

extern "C" drmModeConnectorPtr drmModeGetConnectorCurrent (int fd, uint32_t id) { (void) fd; (void) id; return 0; }
extern "C" drmModeCrtcPtr drmModeGetCrtc (int fd, uint32_t id) { (void) fd; (void) id; return 0; }
extern "C" void drmModeFreeCrtc (drmModeCrtcPtr ptr) { (void) ptr; }
extern "C" drmModeEncoderPtr drmModeGetEncoder (int fd, uint32_t id) { (void) fd; (void) id; return 0; }
extern "C" void drmModeFreeEncoder (drmModeEncoderPtr ptr) { (void) ptr; }
extern "C" drmModePlaneResPtr drmModeGetPlaneResources (int fd) { (void) fd; return 0; }
extern "C" void drmModeFreePlaneResources (drmModePlaneResPtr ptr) { (void) ptr; }
extern "C" drmModePlanePtr drmModeGetPlane (int fd, uint32_t id) { (void) fd; (void) id; return 0; }
extern "C" void drmModeFreePlane (drmModePlanePtr ptr) { (void) ptr; }
extern "C" drmModePropertyPtr drmModeGetProperty (int fd, uint32_t id) { (void) fd; (void) id; return 0; }
extern "C" void drmModeFreeProperty (drmModePropertyPtr ptr) { (void) ptr; }
extern "C" drmModePropertyBlobPtr drmModeGetPropertyBlob (int fd, uint32_t id) { (void) fd; (void) id; return 0; }
extern "C" void drmModeFreePropertyBlob (drmModePropertyBlobPtr ptr) { (void) ptr; }
extern "C" int drmModeCreatePropertyBlob (int fd, const void *data, size_t size, uint32_t *id)
{
	(void) fd; (void) data; (void) size; (void) id;
	return -ENOSYS;
}
extern "C" drmModeObjectPropertiesPtr drmModeObjectGetProperties (int fd, uint32_t obj_id, uint32_t obj_type)
{
	(void) fd; (void) obj_id; (void) obj_type;
	return 0;
}
extern "C" void drmModeFreeObjectProperties (drmModeObjectPropertiesPtr ptr) { (void) ptr; }
extern "C" int drmModeConnectorSetProperty (int fd, uint32_t conn_id, uint32_t prop_id, uint64_t val)
{
	(void) fd; (void) conn_id; (void) prop_id; (void) val;
	return -ENOSYS;
}
extern "C" int drmModeAddFB2WithModifiers (int fd, uint32_t w, uint32_t h, uint32_t fmt,
					   const uint32_t bo[4], const uint32_t pitches[4],
					   const uint32_t offsets[4], const uint64_t mods[4],
					   uint32_t *buf_id, uint32_t flags)
{
	(void) fd; (void) w; (void) h; (void) fmt; (void) bo;
	(void) pitches; (void) offsets; (void) mods; (void) buf_id; (void) flags;
	return -ENOSYS;
}
extern "C" int drmModeRmFB (int fd, uint32_t fb_id) { (void) fd; (void) fb_id; return 0; }
extern "C" drmModeAtomicReqPtr drmModeAtomicAlloc (void) { return 0; }
extern "C" void drmModeAtomicFree (drmModeAtomicReqPtr req) { (void) req; }
extern "C" int drmModeAtomicAddProperty (drmModeAtomicReqPtr req, uint32_t obj_id, uint32_t prop_id, uint64_t val)
{
	(void) req; (void) obj_id; (void) prop_id; (void) val;
	return -ENOSYS;
}
extern "C" int drmModeAtomicCommit (int fd, drmModeAtomicReqPtr req, uint32_t flags, void *user_data)
{
	(void) fd; (void) req; (void) flags; (void) user_data;
	return -ENOSYS;
}

//
// v3d_drm_shim.h
//
// Bare-metal libdrm / v3d_drm.h kernel bridge for Mesa v3dv (Vulkan 1.3)
// and v3d (OpenGL ES 3.1) on Circle.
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
#ifndef _v3d_drm_shim_h
#define _v3d_drm_shim_h

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Synthetic file descriptors owned by the bare-metal V3D DRM shim.
#define V3D_BARE_RENDER_FD	100
#define V3D_BARE_PRIMARY_FD	101
#define V3D_BARE_SYNC_FD_BASE	1000
#define V3D_BARE_SYNC_FD_MAX	1256
#define V3D_BARE_PRIME_FD_BASE	1300
#define V3D_BARE_PRIME_FD_MAX	1556

// Minimal hardware backend interface implemented by CV3DDevice on Circle
// (and by a mock in host unit tests).
struct TV3DDrmBoInfo
{
	uint32_t handle;
	uint32_t gpu_offset;
	uint32_t size;
	void    *cpu_addr;
};

struct TV3DDrmSubmitCL
{
	uint32_t bcl_start;
	uint32_t bcl_end;
	uint32_t rcl_start;
	uint32_t rcl_end;
	uint32_t qma;
	uint32_t qms;
	uint32_t qts;
	uint32_t flags;
};

struct TV3DDrmSubmitTFU
{
	uint32_t icfg;
	uint32_t iia;
	uint32_t iis;
	uint32_t ica;
	uint32_t iua;
	uint32_t ioa;
	uint32_t ios;
	uint32_t ioc;
	uint32_t coef[4];
};

struct TV3DDrmSubmitCSD
{
	uint32_t cfg[7];
};

struct TV3DDrmBackend
{
	void *ctx;
	int (*get_param)(void *ctx, uint32_t param, uint64_t *value);
	int (*create_bo)(void *ctx, uint32_t size, struct TV3DDrmBoInfo *out);
	int (*import_external_bo)(void *ctx, void *phys_addr, uint32_t size, struct TV3DDrmBoInfo *out);
	int (*destroy_bo)(void *ctx, uint32_t handle);
	int (*lookup_bo)(void *ctx, uint32_t handle, struct TV3DDrmBoInfo *out);
	void (*sync_bo_for_gpu)(void *ctx, uint32_t handle);
	void (*sync_bo_for_cpu)(void *ctx, uint32_t handle);
	int (*submit_cl)(void *ctx, const struct TV3DDrmSubmitCL *args);
	int (*submit_tfu)(void *ctx, const struct TV3DDrmSubmitTFU *args);
	int (*submit_csd)(void *ctx, const struct TV3DDrmSubmitCSD *args);
	uint64_t (*now_ns)(void *ctx);
};

// Register/reset the active hardware backend.
void v3d_drm_shim_set_backend (const struct TV3DDrmBackend *backend);
void v3d_drm_shim_reset (void);

// Bare-metal POSIX-facing entrypoints used by Mesa (and callable from syscalls).
int v3d_drm_open_render_node (const char *path);
int v3d_drm_close_fd (int fd);
int v3d_drm_is_shim_fd (int fd);
void *v3d_drm_mmap (void *addr, size_t length, int prot, int flags, int fd, int64_t offset);
int v3d_drm_munmap (void *addr, size_t length);
int v3d_drm_import_external_bo (void *phys_addr, uint32_t size, uint32_t *out_handle, uint32_t *out_size);
int64_t v3d_drm_prime_fd_size (int fd);

#ifdef __cplusplus
}

// Forward declaration for Circle binding (defined in v3d_drm_circle.cpp).
class CV3DDevice;
void v3d_drm_shim_bind_circle (CV3DDevice *pDevice);
#endif

#endif

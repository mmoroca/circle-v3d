//
// kernel.cpp
//
// Full-screen Bare-Metal OpenGL ES 3.0 / OpenGL 3D Demo on Raspberry Pi 4 / Pi 5:
//   - Standard EGL 1.5 + OpenGL ES 3.0 C API via libv3d_gl_circle.a + Mesa Gallium v3d
//   - On-device GLSL ES 3.00 -> NIR -> VIR -> QPU shader compilation from source strings
//   - Zero-copy double-buffered scanout over Circle CBcmFrameBuffer (VSync)
//   - Hardware D24S8 Z-buffer + backface culling + VAO/VBO/IBO + per-pixel Blinn-Phong
//   - 5 animated 3D lit cubes + tear-free CV3DPerfHud telemetry & live frame-time graph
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
#include "kernel.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <v3d/drm_shim/v3d_drm_shim.h>
#include <v3d/gl/v3d_egl_circle.h>
#include <GLES3/gl3.h>

#include <circle/chargenerator.h>
#include <circle/machineinfo.h>
#include <circle/memory.h>
#include <circle/synchronize.h>

static const char FromKernel[] = "gl3d";

// =========================================================================
// CTeeBootLogDevice — mirrors boot/error logs to UART + HDMI buffer 0
// =========================================================================

CTeeBootLogDevice::CTeeBootLogDevice (CDevice *pSerial, CBcmFrameBuffer *pFB)
:	m_pSerial (pSerial),
	m_pFB (pFB),
	m_bScreenActive (TRUE),
	m_nCol (0U),
	m_nRow (0U)
{
}

void CTeeBootLogDevice::SetScreenActive (boolean bActive)
{
	m_bScreenActive = bActive;
}

void CTeeBootLogDevice::PutCharOnFB (char ch)
{
	if (!m_bScreenActive || m_pFB == 0 || m_pFB->GetBuffer () == 0)
	{
		return;
	}

	const unsigned cw     = m_Font.GetCharWidth ();
	const unsigned chH    = m_Font.GetCharHeight ();
	const unsigned nW     = m_pFB->GetWidth ();
	const unsigned nH     = m_pFB->GetHeight ();
	const unsigned nPitch = m_pFB->GetPitch ();
	const unsigned nBpp   = (nW > 0U) ? (nPitch / nW) : 0U;
	if (nBpp != 4U && nBpp != 2U)
	{
		return;
	}
	const unsigned maxCols = (nW > 16U) ? ((nW - 16U) / cw) : 1U;
	const unsigned maxRows = (nH > 16U) ? ((nH - 16U) / chH) : 1U;

	if (ch == '\r')
	{
		m_nCol = 0U;
		return;
	}
	if (ch == '\n')
	{
		m_nCol = 0U;
		if (++m_nRow >= maxRows)
		{
			m_nRow = 0U;
		}
		return;
	}

	if (m_nCol >= maxCols)
	{
		m_nCol = 0U;
		if (++m_nRow >= maxRows)
		{
			m_nRow = 0U;
		}
	}

	const unsigned x0 = 8U + m_nCol * cw;
	const unsigned y0 = 8U + m_nRow * chH;
	uint8_t *pBuf = (uint8_t *) (uintptr) m_pFB->GetBuffer ();
	const uint32_t fg = 0xFFE8F4FFU;
	const uint32_t bg = 0xFF000000U;

	for (unsigned y = 0U; y < chH && (y0 + y) < nH; ++y)
	{
		const CCharGenerator::TPixelLine line = m_Font.GetPixelLine (ch, y);
		if (nBpp == 4U)
		{
			uint32_t *pRow = (uint32_t *) (pBuf + (size_t) (y0 + y) * nPitch) + x0;
			for (unsigned x = 0U; x < cw; ++x)
			{
				pRow[x] = m_Font.GetPixel (x, line) ? fg : bg;
			}
		}
		else
		{
			uint16_t *pRow = (uint16_t *) (pBuf + (size_t) (y0 + y) * nPitch) + x0;
			for (unsigned x = 0U; x < cw; ++x)
			{
				pRow[x] = m_Font.GetPixel (x, line) ? 0xEFBFU : 0x0000U;
			}
		}
	}
	CleanDataCacheRange ((uintptr) (pBuf + (size_t) y0 * nPitch), (size_t) chH * nPitch);
	++m_nCol;
}

int CTeeBootLogDevice::Write (const void *pBuffer, size_t nCount)
{
	if (m_pSerial != 0)
	{
		m_pSerial->Write (pBuffer, nCount);
	}
	if (m_bScreenActive && pBuffer != 0)
	{
		const char *p = (const char *) pBuffer;
		for (size_t i = 0U; i < nCount; ++i)
		{
			PutCharOnFB (p[i]);
		}
	}
	return (int) nCount;
}

#ifdef QEMU_V3D_MOCK
// =========================================================================
// QEMU raspi4b mock V3D backend (returns real Pi 400 V3D 4.2.14 IDENT regs
// and accepts BO/submit calls so we can test the exact AArch64 ELF end-to-end
// in QEMU before deploying to hardware). Never compiled into hardware kernels.
// =========================================================================
namespace {

struct TMockBo
{
	bool     used;
	bool     external;
	uint32_t size;
	uint32_t gpuOffset;
	void    *raw;
	void    *aligned;
};

static TMockBo  s_MockBos[512];
static uint32_t s_NextVa = 0x00100000U;
static uint32_t s_Submits = 0U;

static int MockGetParam (void *, uint32_t param, uint64_t *val)
{
	switch (param)
	{
	case 0U: *val = 0x42554856ULL; return 0; // V3D_UIFCFG / HUB_IDENT0 (Pi 400 V3D 4.2)
	case 1U: *val = 0x000e1124ULL; return 0; // HUB_IDENT1
	case 2U: *val = 0x00000100ULL; return 0; // HUB_IDENT2
	case 3U: *val = 0x00000e00ULL; return 0; // HUB_IDENT3 (rev 14)
	case 4U: *val = 0x04443356ULL; return 0; // CORE0_IDENT0
	case 5U: *val = 0x81001422ULL; return 0; // CORE0_IDENT1
	case 6U: *val = 0x40078121ULL; return 0; // CORE0_IDENT2
	case 7U: *val = 1ULL; return 0;          // SUPPORTS_TFU
	case 8U: *val = 1ULL; return 0;          // SUPPORTS_CSD
	case 9U: *val = 1ULL; return 0;          // SUPPORTS_CACHE_FLUSH
	case 10U: *val = 0ULL; return 0;         // SUPPORTS_PERFMON
	case 11U: *val = 1ULL; return 0;         // SUPPORTS_MULTISYNC_EXT
	case 12U: *val = 0ULL; return 0;         // SUPPORTS_CPU_QUEUE
	case 13U: *val = 0ULL; return 0;         // MAX_PERF_COUNTERS (0 -> Mesa static table)
	case 14U: *val = 1ULL; return 0;         // SUPPORTS_SUPER_PAGES
	case 15U: *val = 0ULL; return 0;         // GLOBAL_RESET_COUNTER
	case 16U: *val = 0ULL; return 0;         // CONTEXT_RESET_COUNTER
	default: return -1;
	}
}

static int MockCreateBo (void *, uint32_t size, TV3DDrmBoInfo *out)
{
	const uint32_t aligned = (size + 4095U) & ~4095U;
	for (uint32_t i = 1U; i < 512U; ++i)
	{
		if (!s_MockBos[i].used)
		{
			void *raw = new uint8_t[aligned + 4096U];
			uintptr_t p = ((uintptr_t) raw + 4095U) & ~(uintptr_t) 4095U;
			memset ((void *) p, 0, aligned);
			s_MockBos[i].used      = true;
			s_MockBos[i].external  = false;
			s_MockBos[i].size      = aligned;
			s_MockBos[i].gpuOffset = s_NextVa;
			s_MockBos[i].raw       = raw;
			s_MockBos[i].aligned   = (void *) p;
			s_NextVa += aligned;
			out->handle     = i;
			out->gpu_offset = s_MockBos[i].gpuOffset;
			out->size       = aligned;
			out->cpu_addr   = s_MockBos[i].aligned;
			return 0;
		}
	}
	return -1;
}

static int MockImportBo (void *, void *phys, uint32_t size, TV3DDrmBoInfo *out)
{
	const uint32_t aligned = (size + 4095U) & ~4095U;
	for (uint32_t i = 1U; i < 512U; ++i)
	{
		if (!s_MockBos[i].used)
		{
			s_MockBos[i].used      = true;
			s_MockBos[i].external  = true;
			s_MockBos[i].size      = aligned;
			s_MockBos[i].gpuOffset = s_NextVa;
			s_MockBos[i].raw       = 0;
			s_MockBos[i].aligned   = phys;
			s_NextVa += aligned;
			out->handle     = i;
			out->gpu_offset = s_MockBos[i].gpuOffset;
			out->size       = aligned;
			out->cpu_addr   = phys;
			return 0;
		}
	}
	return -1;
}

static int MockDestroyBo (void *, uint32_t h)
{
	if (h >= 1U && h < 512U && s_MockBos[h].used)
	{
		if (!s_MockBos[h].external && s_MockBos[h].raw != 0)
		{
			delete[] (uint8_t *) s_MockBos[h].raw;
		}
		memset (&s_MockBos[h], 0, sizeof (s_MockBos[h]));
		return 0;
	}
	return -1;
}

static int MockLookupBo (void *, uint32_t h, TV3DDrmBoInfo *out)
{
	if (h >= 1U && h < 512U && s_MockBos[h].used)
	{
		out->handle     = h;
		out->gpu_offset = s_MockBos[h].gpuOffset;
		out->size       = s_MockBos[h].size;
		out->cpu_addr   = s_MockBos[h].aligned;
		return 0;
	}
	return -1;
}

static uint32_t s_MockColorAddr[4] = { 0U, 0U, 0U, 0U };
static uint32_t s_MockZsStores = 0U;

static void ScanClBuffer (const uint8_t *p, uint32_t len, uint32_t submitIdx)
{
	for (uint32_t k = 0U; k + 13U <= len; ++k)
	{
		if (p[k] == 0x1DU && (p[k + 2U] & 0x0FU) == 0x00U)
		{
			const uint8_t buf  = p[k + 1U] & 0x0FU;
			const uint8_t fmt  = (uint8_t) (((p[k + 2U] >> 4) & 0x0FU) | ((p[k + 3U] & 0x03U) << 4));
			const uint32_t addr = (uint32_t) p[k + 9U] |
					      ((uint32_t) p[k + 10U] << 8) |
					      ((uint32_t) p[k + 11U] << 16) |
					      ((uint32_t) p[k + 12U] << 24);
			if (buf == 0U && fmt == 27U && submitIdx < 4U && s_MockColorAddr[submitIdx] == 0U)
			{
				s_MockColorAddr[submitIdx] = addr;
			}
			else if (buf >= 9U && buf <= 11U && fmt == 43U)
			{
				++s_MockZsStores;
			}
		}
	}
}

static int MockSubmitCL (void *, const TV3DDrmSubmitCL *sub)
{
	if (sub != 0 && sub->rcl_end > sub->rcl_start)
	{
		for (uint32_t i = 1U; i < 512U; ++i)
		{
			if (!s_MockBos[i].used) { continue; }
			const uint32_t base = s_MockBos[i].gpuOffset;
			const uint32_t end  = base + s_MockBos[i].size;
			if (sub->rcl_start >= base && sub->rcl_end <= end)
			{
				const uint8_t *p = (const uint8_t *) s_MockBos[i].aligned + (sub->rcl_start - base);
				const uint32_t len = sub->rcl_end - sub->rcl_start;
				ScanClBuffer (p, len, s_Submits);
				// Follow START_ADDRESS_OF_GENERIC_TILE_LIST (opcode 0x14, start+end VAs)
				for (uint32_t k = 0U; k + 9U <= len && s_MockColorAddr[s_Submits < 4U ? s_Submits : 3U] == 0U; ++k)
				{
					if (p[k] == 0x14U)
					{
						const uint32_t tStart = (uint32_t) p[k + 1U] |
									((uint32_t) p[k + 2U] << 8) |
									((uint32_t) p[k + 3U] << 16) |
									((uint32_t) p[k + 4U] << 24);
						const uint32_t tEnd   = (uint32_t) p[k + 5U] |
									((uint32_t) p[k + 6U] << 8) |
									((uint32_t) p[k + 7U] << 16) |
									((uint32_t) p[k + 8U] << 24);
						if (tEnd <= tStart || (tEnd - tStart) > 4096U) { continue; }
						for (uint32_t j = 1U; j < 512U; ++j)
						{
							if (s_MockBos[j].used && !s_MockBos[j].external &&
							    tStart >= s_MockBos[j].gpuOffset &&
							    tEnd <= s_MockBos[j].gpuOffset + s_MockBos[j].size)
							{
								const uint32_t off = tStart - s_MockBos[j].gpuOffset;
								ScanClBuffer ((const uint8_t *) s_MockBos[j].aligned + off,
									      tEnd - tStart, s_Submits);
								break;
							}
						}
					}
				}
				break;
			}
		}
	}
	++s_Submits;
	return 0;
}
static int MockSubmitTFU (void *, const TV3DDrmSubmitTFU *) { ++s_Submits; return 0; }
static int MockSubmitCSD (void *, const TV3DDrmSubmitCSD *) { ++s_Submits; return 0; }
static uint64_t MockNowNs (void *) { return CTimer::GetClockTicks64 () * 1000ULL; }

static const TV3DDrmBackend kMockBackend = {
	0,
	MockGetParam,
	MockCreateBo,
	MockImportBo,
	MockDestroyBo,
	MockLookupBo,
	0,
	0,
	MockSubmitCL,
	MockSubmitTFU,
	MockSubmitCSD,
	MockNowNs
};

} // namespace
#endif

// =========================================================================
// Minimal 3D math (column-major 4x4 matrices for OpenGL right-handed NDC [-1, 1])
// =========================================================================

struct TMat4
{
	float m[16];
};

static TMat4 MatIdentity (void)
{
	TMat4 r;
	memset (&r, 0, sizeof (r));
	r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.0f;
	return r;
}

static TMat4 MatMul (const TMat4 &a, const TMat4 &b)
{
	TMat4 r;
	for (int c = 0; c < 4; ++c)
	{
		for (int row = 0; row < 4; ++row)
		{
			r.m[c * 4 + row] =
				a.m[0 * 4 + row] * b.m[c * 4 + 0] +
				a.m[1 * 4 + row] * b.m[c * 4 + 1] +
				a.m[2 * 4 + row] * b.m[c * 4 + 2] +
				a.m[3 * 4 + row] * b.m[c * 4 + 3];
		}
	}
	return r;
}

static TMat4 MatTranslate (float x, float y, float z)
{
	TMat4 r = MatIdentity ();
	r.m[12] = x;
	r.m[13] = y;
	r.m[14] = z;
	return r;
}

static TMat4 MatScale (float s)
{
	TMat4 r = MatIdentity ();
	r.m[0] = r.m[5] = r.m[10] = s;
	return r;
}

static TMat4 MatRotateX (float a)
{
	TMat4 r = MatIdentity ();
	const float c = cosf (a);
	const float s = sinf (a);
	r.m[5]  =  c; r.m[9]  = -s;
	r.m[6]  =  s; r.m[10] =  c;
	return r;
}

static TMat4 MatRotateY (float a)
{
	TMat4 r = MatIdentity ();
	const float c = cosf (a);
	const float s = sinf (a);
	r.m[0]  =  c; r.m[8]  =  s;
	r.m[2]  = -s; r.m[10] =  c;
	return r;
}

static TMat4 MatRotateZ (float a)
{
	TMat4 r = MatIdentity ();
	const float c = cosf (a);
	const float s = sinf (a);
	r.m[0] =  c; r.m[4] = -s;
	r.m[1] =  s; r.m[5] =  c;
	return r;
}

static TMat4 MatPerspectiveGL (float fovyRad, float aspect, float zNear, float zFar)
{
	TMat4 r;
	memset (&r, 0, sizeof (r));
	const float f = 1.0f / tanf (fovyRad * 0.5f);
	r.m[0]  = f / aspect;
	r.m[5]  = f;
	r.m[10] = (zFar + zNear) / (zNear - zFar);
	r.m[11] = -1.0f;
	r.m[14] = (2.0f * zFar * zNear) / (zNear - zFar);
	return r;
}

// =========================================================================
// 3D Cube geometry (24 vertices, 36 uint16 indices, 6 colored faces)
// =========================================================================

struct TVertex
{
	float pos[3];
	float normal[3];
	float color[3];
	float uv[2];
};

static const TVertex kCubeVerts[24] = {
	// +Z (Front) — warm coral-red
	{ {-0.5f,-0.5f, 0.5f}, { 0, 0, 1}, {0.95f,0.28f,0.24f}, {0,0} },
	{ { 0.5f,-0.5f, 0.5f}, { 0, 0, 1}, {0.95f,0.28f,0.24f}, {1,0} },
	{ { 0.5f, 0.5f, 0.5f}, { 0, 0, 1}, {0.95f,0.28f,0.24f}, {1,1} },
	{ {-0.5f, 0.5f, 0.5f}, { 0, 0, 1}, {0.95f,0.28f,0.24f}, {0,1} },
	// -Z (Back) — emerald green
	{ { 0.5f,-0.5f,-0.5f}, { 0, 0,-1}, {0.18f,0.86f,0.42f}, {0,0} },
	{ {-0.5f,-0.5f,-0.5f}, { 0, 0,-1}, {0.18f,0.86f,0.42f}, {1,0} },
	{ {-0.5f, 0.5f,-0.5f}, { 0, 0,-1}, {0.18f,0.86f,0.42f}, {1,1} },
	{ { 0.5f, 0.5f,-0.5f}, { 0, 0,-1}, {0.18f,0.86f,0.42f}, {0,1} },
	// +X (Right) — cyan-blue
	{ { 0.5f,-0.5f, 0.5f}, { 1, 0, 0}, {0.20f,0.68f,0.98f}, {0,0} },
	{ { 0.5f,-0.5f,-0.5f}, { 1, 0, 0}, {0.20f,0.68f,0.98f}, {1,0} },
	{ { 0.5f, 0.5f,-0.5f}, { 1, 0, 0}, {0.20f,0.68f,0.98f}, {1,1} },
	{ { 0.5f, 0.5f, 0.5f}, { 1, 0, 0}, {0.20f,0.68f,0.98f}, {0,1} },
	// -X (Left) — golden amber
	{ {-0.5f,-0.5f,-0.5f}, {-1, 0, 0}, {0.98f,0.78f,0.18f}, {0,0} },
	{ {-0.5f,-0.5f, 0.5f}, {-1, 0, 0}, {0.98f,0.78f,0.18f}, {1,0} },
	{ {-0.5f, 0.5f, 0.5f}, {-1, 0, 0}, {0.98f,0.78f,0.18f}, {1,1} },
	{ {-0.5f, 0.5f,-0.5f}, {-1, 0, 0}, {0.98f,0.78f,0.18f}, {0,1} },
	// +Y (Top) — violet-magenta
	{ {-0.5f, 0.5f, 0.5f}, { 0, 1, 0}, {0.78f,0.34f,0.96f}, {0,0} },
	{ { 0.5f, 0.5f, 0.5f}, { 0, 1, 0}, {0.78f,0.34f,0.96f}, {1,0} },
	{ { 0.5f, 0.5f,-0.5f}, { 0, 1, 0}, {0.78f,0.34f,0.96f}, {1,1} },
	{ {-0.5f, 0.5f,-0.5f}, { 0, 1, 0}, {0.78f,0.34f,0.96f}, {0,1} },
	// -Y (Bottom) — turquoise
	{ {-0.5f,-0.5f,-0.5f}, { 0,-1, 0}, {0.16f,0.90f,0.84f}, {0,0} },
	{ { 0.5f,-0.5f,-0.5f}, { 0,-1, 0}, {0.16f,0.90f,0.84f}, {1,0} },
	{ { 0.5f,-0.5f, 0.5f}, { 0,-1, 0}, {0.16f,0.90f,0.84f}, {1,1} },
	{ {-0.5f,-0.5f, 0.5f}, { 0,-1, 0}, {0.16f,0.90f,0.84f}, {0,1} },
};

static const uint16_t kCubeIndices[36] = {
	 0, 1, 2,  0, 2, 3,
	 4, 5, 6,  4, 6, 7,
	 8, 9,10,  8,10,11,
	12,13,14, 12,14,15,
	16,17,18, 16,18,19,
	20,21,22, 20,22,23,
};

// =========================================================================
// GLSL ES 3.00 shaders — compiled ON-DEVICE by Mesa's GLSL -> NIR -> V3D QPU!
// =========================================================================

static const char kVertShaderSrc[] =
	"#version 300 es\n"
	"precision highp float;\n"
	"layout(location = 0) in vec3 aPos;\n"
	"layout(location = 1) in vec3 aNormal;\n"
	"layout(location = 2) in vec3 aColor;\n"
	"layout(location = 3) in vec2 aUV;\n"
	"uniform mat4 uMVP;\n"
	"uniform mat4 uModel;\n"
	"out vec3 vNormal;\n"
	"out vec3 vColor;\n"
	"out vec3 vWorldPos;\n"
	"out vec2 vUV;\n"
	"void main() {\n"
	"    vec4 wp = uModel * vec4(aPos, 1.0);\n"
	"    vWorldPos = wp.xyz;\n"
	"    vNormal = normalize(mat3(uModel) * aNormal);\n"
	"    vColor = aColor;\n"
	"    vUV = aUV;\n"
	"    gl_Position = uMVP * vec4(aPos, 1.0);\n"
	"}\n";

static const char kFragShaderSrc[] =
	"#version 300 es\n"
	"precision highp float;\n"
	"in vec3 vNormal;\n"
	"in vec3 vColor;\n"
	"in vec3 vWorldPos;\n"
	"in vec2 vUV;\n"
	"out vec4 fragColor;\n"
	"void main() {\n"
	"    vec2 cell = floor(vUV * 4.0);\n"
	"    float chk = mod(cell.x + cell.y, 2.0);\n"
	"    float edge = smoothstep(0.0, 0.04, min(min(vUV.x, 1.0 - vUV.x), min(vUV.y, 1.0 - vUV.y)));\n"
	"    vec3 base = vColor * mix(0.78, 1.05, chk) * mix(0.25, 1.0, edge);\n"
	"    vec3 N = normalize(vNormal);\n"
	"    vec3 L = normalize(vec3(2.4, 3.2, 4.0) - vWorldPos);\n"
	"    vec3 V = normalize(vec3(0.0, 0.0, 5.2) - vWorldPos);\n"
	"    vec3 H = normalize(L + V);\n"
	"    float diff = max(dot(N, L), 0.0);\n"
	"    float spec = pow(max(dot(N, H), 0.0), 36.0) * 0.45;\n"
	"    float rim  = pow(1.0 - max(dot(N, V), 0.0), 3.0) * 0.18;\n"
	"    vec3 col = base * (0.24 + 0.86 * diff) + vec3(spec) + vec3(0.25, 0.45, 0.75) * rim;\n"
	"    fragColor = vec4(col, 1.0);\n"
	"}\n";

static GLuint CompileShader (GLenum type, const char *pSrc, CLogger &Logger)
{
	GLuint sh = glCreateShader (type);
	glShaderSource (sh, 1, &pSrc, 0);
	glCompileShader (sh);

	GLint ok = 0;
	glGetShaderiv (sh, GL_COMPILE_STATUS, &ok);
	if (!ok)
	{
		char log[512];
		GLsizei len = 0;
		glGetShaderInfoLog (sh, (GLsizei) sizeof (log), &len, log);
		Logger.Write (FromKernel, LogError, "Shader compile failed: %s", log);
		glDeleteShader (sh);
		return 0U;
	}
	return sh;
}

static void ShowFatalOnFB (CBcmFrameBuffer &FB, const char *pMsg)
{
	if (FB.GetBuffer () == 0 || FB.GetDepth () != 32U)
	{
		return;
	}
	FB.SetVirtualOffset (0U, 0U);
	uint8_t *pBuf = (uint8_t *) (uintptr) FB.GetBuffer ();
	CV3DPerfHud Hud;
	Hud.Draw (pBuf, FB.GetWidth (), FB.GetHeight (), FB.GetPitch (),
		  "Circle Bare-Metal OpenGL ES 3.0 - FATAL ERROR", pMsg);
	CleanDataCacheRange ((uintptr) pBuf, (size_t) CV3DPerfHud::kBarHeight * FB.GetPitch ());
}

// =========================================================================
// CKernel
// =========================================================================

CKernel *CKernel::s_pThis = 0;

CKernel::CKernel (void)
:	m_Serial (0, FALSE),
	m_Timer (&m_Interrupt),
	m_FrameBuffer (m_Options.GetWidth (), m_Options.GetHeight (), 32, 0, 0, 0,
#if RASPPI <= 4
		       TRUE
#else
		       FALSE
#endif
		      ),
	m_BootLog (&m_Serial, &m_FrameBuffer),
	m_Logger (m_Options.GetLogLevel (), &m_Timer),
	m_USBHCI (&m_Interrupt, &m_Timer, TRUE),
	m_pKeyboard (0),
	m_pMouse (0),
	m_bUsbReady (FALSE),
	m_V3D (&m_Interrupt),
	m_bToggleHudReq (FALSE),
	m_bToggleVsyncReq (FALSE),
	m_bTogglePauseReq (FALSE),
	m_bResetCamReq (FALSE),
	m_bRebootReq (FALSE),
	m_nMouseAccX (0),
	m_nMouseAccY (0),
	m_nMouseAccWheel (0)
{
	s_pThis = this;
	memset (m_PrevRawKeys, 0, sizeof (m_PrevRawKeys));
	m_ActLED.Blink (2);
}

CKernel::~CKernel (void)
{
	s_pThis = 0;
}

void CKernel::KeyStatusHandlerRaw (unsigned char ucModifiers, const unsigned char RawKeys[6])
{
	CKernel *pThis = s_pThis;
	if (pThis == 0) { return; }

	const boolean bCtrl = ((ucModifiers & (LCTRL | RCTRL)) != 0U) ? TRUE : FALSE;
	const boolean bAlt  = ((ucModifiers & (ALT | ALTGR)) != 0U) ? TRUE : FALSE;

	for (unsigned i = 0U; i < 6U; ++i)
	{
		const unsigned char k = RawKeys[i];
		if (k == 0U) { continue; }

		boolean bWasDown = FALSE;
		for (unsigned j = 0U; j < 6U; ++j)
		{
			if (pThis->m_PrevRawKeys[j] == k)
			{
				bWasDown = TRUE;
				break;
			}
		}
		if (bWasDown) { continue; }

		// Standard USB HID Usage IDs (layout-independent)
		if (k == 0x0BU || k == 0x3AU)       // 'H' or F1 -> toggle Perf HUD
		{
			pThis->m_bToggleHudReq = TRUE;
		}
		else if (k == 0x19U)                // 'V' -> toggle VSync FIFO / IMMEDIATE
		{
			pThis->m_bToggleVsyncReq = TRUE;
		}
		else if (k == 0x2CU)                // Space -> pause/resume animation
		{
			pThis->m_bTogglePauseReq = TRUE;
		}
		else if (k == 0x15U)                // 'R' -> reset camera
		{
			pThis->m_bResetCamReq = TRUE;
		}
		else if (bCtrl && bAlt && (k == 0x4CU || k == 0x63U)) // Ctrl+Alt+Del -> reboot
		{
			pThis->m_bRebootReq = TRUE;
		}
	}

	memcpy (pThis->m_PrevRawKeys, RawKeys, sizeof (pThis->m_PrevRawKeys));
}

void CKernel::KeyboardRemovedHandler (CDevice *pDevice, void *pContext)
{
	(void) pDevice;
	(void) pContext;
	if (s_pThis != 0)
	{
		s_pThis->m_pKeyboard = 0;
		memset (s_pThis->m_PrevRawKeys, 0, sizeof (s_pThis->m_PrevRawKeys));
	}
}

void CKernel::MouseStatusHandler (unsigned nButtons, int nDisplacementX, int nDisplacementY, int nWheelMove)
{
	CKernel *pThis = s_pThis;
	if (pThis == 0) { return; }

	if ((nButtons & MOUSE_BUTTON_LEFT) != 0U)
	{
		pThis->m_nMouseAccX += nDisplacementX;
		pThis->m_nMouseAccY += nDisplacementY;
	}
	if ((nButtons & MOUSE_BUTTON_RIGHT) != 0U)
	{
		pThis->m_bResetCamReq = TRUE;
	}
	if (nWheelMove != 0)
	{
		pThis->m_nMouseAccWheel += nWheelMove;
	}
}

void CKernel::MouseRemovedHandler (CDevice *pDevice, void *pContext)
{
	(void) pDevice;
	(void) pContext;
	if (s_pThis != 0)
	{
		s_pThis->m_pMouse = 0;
	}
}

void CKernel::PollUSBInput (void)
{
	if (!m_bUsbReady) { return; }

	m_USBHCI.UpdatePlugAndPlay ();

	if (m_pKeyboard == 0)
	{
		m_pKeyboard = (CUSBKeyboardDevice *) m_DeviceNameService.GetDevice ("ukbd1", FALSE);
		if (m_pKeyboard != 0)
		{
			m_pKeyboard->RegisterRemovedHandler (KeyboardRemovedHandler);
			m_pKeyboard->RegisterKeyStatusHandlerRaw (KeyStatusHandlerRaw);
		}
	}

	if (m_pMouse == 0)
	{
		m_pMouse = (CMouseDevice *) m_DeviceNameService.GetDevice ("mouse1", FALSE);
		if (m_pMouse != 0)
		{
			m_pMouse->RegisterRemovedHandler (MouseRemovedHandler);
			m_pMouse->RegisterStatusHandler (MouseStatusHandler);
		}
	}
}

boolean CKernel::Initialize (void)
{
	boolean bOK = TRUE;
	m_Serial.Initialize (115200);
	if (bOK) { bOK = m_Interrupt.Initialize (); }
	if (bOK) { bOK = m_Timer.Initialize (); }
	if (bOK) { bOK = m_FrameBuffer.Initialize (); }
	if (bOK)
	{
		m_FrameBuffer.SetVirtualOffset (0U, 0U);
		bOK = m_Logger.Initialize (&m_BootLog);
	}
#ifndef QEMU_V3D_MOCK
	if (bOK)
	{
		m_bUsbReady = m_USBHCI.Initialize ();
	}
#endif
	return bOK;
}

TShutdownMode CKernel::Run (void)
{
	const u32 nW     = m_FrameBuffer.GetWidth ();
	const u32 nH     = m_FrameBuffer.GetHeight ();
	const u32 nVirtH = m_FrameBuffer.GetVirtHeight ();
	const u32 nPitch = m_FrameBuffer.GetPitch ();

	const bool bShowHud = (m_Options.GetAppOptionDecimal ("hud", 1U) != 0U);
	m_PerfHud.SetEnabled (bShowHud);

	m_Logger.Write (FromKernel, LogNotice,
			"Circle OpenGL ES 3.0 3D Demo on %s | FB %ux%u (virt %u) pitch=%u addr=0x%08x hud=%u",
			CMachineInfo::Get ()->GetMachineName (),
			nW, nH, nVirtH, nPitch, m_FrameBuffer.GetBuffer (), bShowHud ? 1U : 0U);

	// 1. Hardware V3D init (or QEMU mock) + max clock + DRM shim binding
#ifdef QEMU_V3D_MOCK
	v3d_drm_shim_set_backend (&kMockBackend);
	m_Logger.Write (FromKernel, LogNotice, "QEMU_V3D_MOCK active (V3D 4.2.14 mock backend)");
#else
	if (!m_V3D.Initialize ())
	{
		ShowFatalOnFB (m_FrameBuffer, "CV3DDevice::Initialize() FAILED");
		return ShutdownHalt;
	}
	const TV3DHardwareInfo &Hw = m_V3D.GetHardwareInfo ();
	if (Hw.nClockMaxHz > Hw.nClockRateHz)
	{
		m_V3D.SetClockRate (Hw.nClockMaxHz);
	}
	v3d_drm_shim_bind_circle (&m_V3D);
	m_PerfHud.BindDevice (&m_V3D);
#endif

	// 2. Standard EGL 1.5 initialization
	const uint64_t tInit0 = CTimer::GetClockTicks64 ();

	EGLDisplay dpy = eglGetDisplay (EGL_DEFAULT_DISPLAY);
	EGLint eglMaj = 0, eglMin = 0;
	if (!eglInitialize (dpy, &eglMaj, &eglMin))
	{
		m_Logger.Write (FromKernel, LogError, "eglInitialize failed (err=0x%x)", eglGetError ());
		ShowFatalOnFB (m_FrameBuffer, "eglInitialize FAILED");
		return ShutdownHalt;
	}

	eglBindAPI (EGL_OPENGL_ES_API);

	static const EGLint kCfgAttribs[] = {
		EGL_RED_SIZE,        8,
		EGL_GREEN_SIZE,      8,
		EGL_BLUE_SIZE,       8,
		EGL_ALPHA_SIZE,      8,
		EGL_DEPTH_SIZE,      24,
		EGL_STENCIL_SIZE,    8,
		EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
		EGL_NONE
	};

	EGLConfig cfg = 0;
	EGLint numCfg = 0;
	if (!eglChooseConfig (dpy, kCfgAttribs, &cfg, 1, &numCfg) || numCfg < 1)
	{
		ShowFatalOnFB (m_FrameBuffer, "eglChooseConfig FAILED");
		return ShutdownHalt;
	}

	EGLSurface surf = eglCreateWindowSurface (dpy, cfg, (EGLNativeWindowType) &m_FrameBuffer, 0);
	if (surf == EGL_NO_SURFACE)
	{
		ShowFatalOnFB (m_FrameBuffer, "eglCreateWindowSurface FAILED");
		return ShutdownHalt;
	}

	static const EGLint kCtxAttribs[] = {
		EGL_CONTEXT_MAJOR_VERSION, 3,
		EGL_CONTEXT_MINOR_VERSION, 0,
		EGL_NONE
	};
	EGLContext ctx = eglCreateContext (dpy, cfg, EGL_NO_CONTEXT, kCtxAttribs);
	if (ctx == EGL_NO_CONTEXT)
	{
		ShowFatalOnFB (m_FrameBuffer, "eglCreateContext(GLES 3.0) FAILED");
		return ShutdownHalt;
	}

	if (!eglMakeCurrent (dpy, surf, surf, ctx))
	{
		ShowFatalOnFB (m_FrameBuffer, "eglMakeCurrent FAILED");
		return ShutdownHalt;
	}

	eglSwapInterval (dpy, 1);

	const char *pVendor   = (const char *) glGetString (GL_VENDOR);
	const char *pRenderer = (const char *) glGetString (GL_RENDERER);
	const char *pVersion  = (const char *) glGetString (GL_VERSION);
	const char *pGlsl     = (const char *) glGetString (GL_SHADING_LANGUAGE_VERSION);
	const bool  bZeroCopy = (eglCircleIsZeroCopy (surf) == EGL_TRUE);

	const uint64_t tInitMs = (CTimer::GetClockTicks64 () - tInit0) / 1000ULL;
	int glCore = 0, glCompat = 0, glEs1 = 0, glEs2 = 0;
	eglCircleQueryVersions (dpy, &glCore, &glCompat, &glEs1, &glEs2);
	m_Logger.Write (FromKernel, LogNotice,
			"EGL %d.%d ready in %llu ms | zero_copy=%u | Vendor: %s | Renderer: %s",
			eglMaj, eglMin, (unsigned long long) tInitMs,
			bZeroCopy ? 1U : 0U,
			pVendor ? pVendor : "?", pRenderer ? pRenderer : "?");
	m_Logger.Write (FromKernel, LogNotice,
			"GL: %s | GLSL: %s | Caps: GL=%d.%d Compat=%d.%d ES1=%d.%d ES=%d.%d",
			pVersion ? pVersion : "?", pGlsl ? pGlsl : "?",
			glCore / 10, glCore % 10, glCompat / 10, glCompat % 10,
			glEs1 / 10, glEs1 % 10, glEs2 / 10, glEs2 % 10);

	// 3. Compile GLSL ES 3.00 shaders on-device (GLSL -> NIR -> VIR -> QPU)
	const uint64_t tSh0 = CTimer::GetClockTicks64 ();
	GLuint vs = CompileShader (GL_VERTEX_SHADER, kVertShaderSrc, m_Logger);
	GLuint fs = CompileShader (GL_FRAGMENT_SHADER, kFragShaderSrc, m_Logger);
	if (vs == 0U || fs == 0U)
	{
		ShowFatalOnFB (m_FrameBuffer, "GLSL shader compile FAILED");
		return ShutdownHalt;
	}

	GLuint prog = glCreateProgram ();
	glAttachShader (prog, vs);
	glAttachShader (prog, fs);
	glLinkProgram (prog);
	glDeleteShader (vs);
	glDeleteShader (fs);

	GLint linkOk = 0;
	glGetProgramiv (prog, GL_LINK_STATUS, &linkOk);
	if (!linkOk)
	{
		char log[512];
		GLsizei len = 0;
		glGetProgramInfoLog (prog, (GLsizei) sizeof (log), &len, log);
		m_Logger.Write (FromKernel, LogError, "Program link failed: %s", log);
		ShowFatalOnFB (m_FrameBuffer, "glLinkProgram FAILED");
		return ShutdownHalt;
	}

	const uint64_t tCompileMs = (CTimer::GetClockTicks64 () - tSh0) / 1000ULL;
	m_Logger.Write (FromKernel, LogNotice,
			"GLSL ES 3.00 -> NIR -> VIR -> QPU program linked in %llu ms!",
			(unsigned long long) tCompileMs);

	const GLint locMVP   = glGetUniformLocation (prog, "uMVP");
	const GLint locModel = glGetUniformLocation (prog, "uModel");

	// 4. Upload Cube VAO + VBO + IBO
	GLuint vao = 0U, vbo = 0U, ibo = 0U;
	glGenVertexArrays (1, &vao);
	glGenBuffers (1, &vbo);
	glGenBuffers (1, &ibo);

	glBindVertexArray (vao);

	glBindBuffer (GL_ARRAY_BUFFER, vbo);
	glBufferData (GL_ARRAY_BUFFER, (GLsizeiptr) sizeof (kCubeVerts), kCubeVerts, GL_STATIC_DRAW);

	glBindBuffer (GL_ELEMENT_ARRAY_BUFFER, ibo);
	glBufferData (GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr) sizeof (kCubeIndices), kCubeIndices, GL_STATIC_DRAW);

	glEnableVertexAttribArray (0U);
	glVertexAttribPointer (0U, 3, GL_FLOAT, GL_FALSE, (GLsizei) sizeof (TVertex),
			       (const void *) offsetof (TVertex, pos));
	glEnableVertexAttribArray (1U);
	glVertexAttribPointer (1U, 3, GL_FLOAT, GL_FALSE, (GLsizei) sizeof (TVertex),
			       (const void *) offsetof (TVertex, normal));
	glEnableVertexAttribArray (2U);
	glVertexAttribPointer (2U, 3, GL_FLOAT, GL_FALSE, (GLsizei) sizeof (TVertex),
			       (const void *) offsetof (TVertex, color));
	glEnableVertexAttribArray (3U);
	glVertexAttribPointer (3U, 2, GL_FLOAT, GL_FALSE, (GLsizei) sizeof (TVertex),
			       (const void *) offsetof (TVertex, uv));

	glViewport (0, 0, (GLsizei) nW, (GLsizei) nH);
	glEnable (GL_DEPTH_TEST);
	glDepthFunc (GL_LESS);
	glEnable (GL_CULL_FACE);
	glCullFace (GL_BACK);
	glFrontFace (GL_CCW);

	const float aspect = (float) nW / (float) nH;
	const TMat4 proj   = MatPerspectiveGL (0.85f, aspect, 0.1f, 50.0f);

	bool bVsyncOn = true;
	bool bPaused  = false;
	float camYaw  = 0.0f;
	float camPitch = 0.0f;
	float camDist = 5.2f;
	float simTime = 0.0f;

	char titleLine[160];
	auto RefreshTitle = [&] (void) {
		snprintf (titleLine, sizeof (titleLine),
			  "Circle Bare-Metal %s | %s | %ux%u@32 | %s (%s)",
			  pVersion ? pVersion : "OpenGL ES 3.0",
			  pRenderer ? pRenderer : "V3D",
			  (unsigned) nW, (unsigned) nH,
			  bZeroCopy ? "ZERO-COPY" : "COPY",
			  bVsyncOn ? "FIFO" : "UNCAPPED");
	};
	RefreshTitle ();

	char extraLine[112];
	snprintf (extraLine, sizeof (extraLine),
		  "5x Cubes (GLSL %llums) | Keys: H/F1=HUD V=VSync Space=Pause",
		  (unsigned long long) tCompileMs);

	// Initial USB enumeration so keyboard/mouse are ready on frame 0
	PollUSBInput ();

	// 5. Real-time 3D OpenGL ES render loop + Perf Monitor HUD
	uint64_t tPrev = CTimer::GetClockTicks64 ();
	uint32_t frameIdx = 0U;

	for (;;)
	{
		if (m_bRebootReq)
		{
			return ShutdownReboot;
		}
		if ((frameIdx & 15U) == 0U)
		{
			PollUSBInput ();
		}
		if (m_bToggleHudReq)
		{
			m_bToggleHudReq = FALSE;
			m_PerfHud.Toggle ();
		}
		if (m_bToggleVsyncReq)
		{
			m_bToggleVsyncReq = FALSE;
			bVsyncOn = !bVsyncOn;
			eglSwapInterval (dpy, bVsyncOn ? 1 : 0);
			RefreshTitle ();
		}
		if (m_bTogglePauseReq)
		{
			m_bTogglePauseReq = FALSE;
			bPaused = !bPaused;
		}
		if (m_bResetCamReq)
		{
			m_bResetCamReq = FALSE;
			camYaw   = 0.0f;
			camPitch = 0.0f;
			camDist  = 5.2f;
		}

		// Consume accumulated mouse orbit/zoom deltas
		const int mdx = m_nMouseAccX; m_nMouseAccX = 0;
		const int mdy = m_nMouseAccY; m_nMouseAccY = 0;
		const int mwh = m_nMouseAccWheel; m_nMouseAccWheel = 0;
		if (mdx != 0 || mdy != 0)
		{
			camYaw   += (float) mdx * 0.008f;
			camPitch += (float) mdy * 0.008f;
			if (camPitch >  1.2f) { camPitch =  1.2f; }
			if (camPitch < -1.2f) { camPitch = -1.2f; }
		}
		if (mwh != 0)
		{
			camDist -= (float) mwh * 0.35f;
			if (camDist < 2.2f)  { camDist = 2.2f; }
			if (camDist > 12.0f) { camDist = 12.0f; }
		}

		const uint64_t tFrameStart = CTimer::GetClockTicks64 ();
		m_PerfHud.BeginFrame (tFrameStart);

		const float dt = (tFrameStart > tPrev)
			? (float) (tFrameStart - tPrev) * 1e-6f
			: 0.0f;
		tPrev = tFrameStart;
		if (!bPaused)
		{
			simTime += (dt > 0.1f) ? 0.016f : dt;
		}
		const float t = simTime;

		const TMat4 view = MatMul (MatTranslate (0.0f, 0.0f, -camDist),
					   MatMul (MatRotateX (camPitch), MatRotateY (camYaw)));
		const TMat4 vp   = MatMul (proj, view);

		if (m_PerfHud.IsEnabled () && nH > CV3DPerfHud::kBarHeight)
		{
			glEnable (GL_SCISSOR_TEST);
			glScissor (0, 0, (GLsizei) nW, (GLsizei) (nH - CV3DPerfHud::kBarHeight));
		}
		else
		{
			glDisable (GL_SCISSOR_TEST);
		}

		const float bgPulse = 0.05f * sinf (t * 0.7f);
		glClearColor (0.06f + bgPulse * 0.3f, 0.09f + bgPulse * 0.4f, 0.16f + bgPulse, 1.0f);
		glClear (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

		glUseProgram (prog);
		glBindVertexArray (vao);

		// Center hero cube
		{
			TMat4 model = MatMul (MatRotateY (t * 0.85f),
					      MatMul (MatRotateX (t * 0.55f),
						      MatScale (1.55f)));
			TMat4 mvp = MatMul (vp, model);
			glUniformMatrix4fv (locMVP, 1, GL_FALSE, mvp.m);
			glUniformMatrix4fv (locModel, 1, GL_FALSE, model.m);
			glDrawElements (GL_TRIANGLES, 36, GL_UNSIGNED_SHORT, 0);
		}

		// 4 orbiting cubes
		for (int i = 0; i < 4; ++i)
		{
			const float ang = t * 0.95f + (float) i * 1.5707963f;
			const float rx  = cosf (ang) * 2.45f;
			const float ry  = sinf (ang * 1.5f + (float) i) * 0.85f;
			const float rz  = sinf (ang) * 1.95f;

			TMat4 rot = MatMul (MatRotateY (-t * 1.4f + (float) i),
					    MatRotateZ (t * 1.1f + (float) i * 0.7f));
			TMat4 model = MatMul (MatTranslate (rx, ry, rz),
					      MatMul (rot, MatScale (0.58f)));
			TMat4 mvp = MatMul (vp, model);
			glUniformMatrix4fv (locMVP, 1, GL_FALSE, mvp.m);
			glUniformMatrix4fv (locModel, 1, GL_FALSE, model.m);
			glDrawElements (GL_TRIANGLES, 36, GL_UNSIGNED_SHORT, 0);
		}

		m_PerfHud.MarkCpuDone (CTimer::GetClockTicks64 ());

		// Flush GPU, measure GPU render time, draw tear-free Perf HUD onto offscreen backbuffer
		if (frameIdx == 0U)
		{
			m_Logger.Write (FromKernel, LogNotice, "Frame 0: submitting V3D BCL+RCL...");
		}
		uint8_t *pBack = 0;
		uint32_t bw = 0U, bh = 0U, bpitch = 0U;
		uint64_t gpuUs = 0ULL;
		if (eglCircleBeginOverlay (dpy, surf, &pBack, &bw, &bh, &bpitch, &gpuUs))
		{
			m_PerfHud.EndFrame (CTimer::GetClockTicks64 (), gpuUs);
			if (m_PerfHud.IsEnabled ())
			{
				m_PerfHud.Draw (pBack, bw, bh, bpitch, titleLine, extraLine);
				eglCircleEndOverlay (surf, CV3DPerfHud::kBarHeight);
			}
		}
		else
		{
			m_PerfHud.EndFrame (CTimer::GetClockTicks64 (), 0ULL);
		}

		if (frameIdx == 0U)
		{
			m_Logger.Write (FromKernel, LogNotice,
					"Frame 0: V3D flush OK (%llu us, glErr=0x%x)! Switching to 3D...",
					(unsigned long long) gpuUs, (unsigned) glGetError ());
			m_BootLog.SetScreenActive (FALSE);
		}

		eglSwapBuffers (dpy, surf);

		if ((frameIdx & 31U) == 0U)
		{
			if ((frameIdx & 32U) != 0U) { m_ActLED.On (); }
			else { m_ActLED.Off (); }
		}

#ifdef QEMU_V3D_MOCK
		if (frameIdx == 2U)
		{
			char summary[220];
			m_PerfHud.FormatSummary (summary, sizeof (summary));
			m_Logger.Write (FromKernel, LogNotice,
					"GL3D_QEMU_PASS: glErr=0x%x submits=%u validates=%u zero_copy=%u color=[0x%x,0x%x,0x%x] zs_stores=%u | %s",
					(unsigned) glGetError (), (unsigned) s_Submits,
					(unsigned) eglCircleGetValidateCount (surf),
					bZeroCopy ? 1U : 0U,
					(unsigned) s_MockColorAddr[0],
					(unsigned) s_MockColorAddr[1],
					(unsigned) s_MockColorAddr[2],
					(unsigned) s_MockZsStores,
					summary);
			return ShutdownHalt;
		}
#endif
		++frameIdx;
	}

	return ShutdownHalt;
}

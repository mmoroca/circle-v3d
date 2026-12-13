//
// bench_core.cpp
//
// Portable 5-scene OpenGL ES 3.0 3D benchmark core.
// Identical geometry, textures, shaders, and deterministic animation on
// Circle bare-metal (Mesa v3d) and Linux (Raspberry Pi OS / desktop Mesa).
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
#include "bench_core.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace {

static constexpr float kPi = 3.14159265358979323846f;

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

static TMat4 MatScale (float sx, float sy, float sz)
{
	TMat4 r = MatIdentity ();
	r.m[0]  = sx;
	r.m[5]  = sy;
	r.m[10] = sz;
	return r;
}

static TMat4 MatRotateX (float a)
{
	TMat4 r = MatIdentity ();
	const float c = cosf (a), s = sinf (a);
	r.m[5] = c;  r.m[9]  = -s;
	r.m[6] = s;  r.m[10] =  c;
	return r;
}

static TMat4 MatRotateY (float a)
{
	TMat4 r = MatIdentity ();
	const float c = cosf (a), s = sinf (a);
	r.m[0] =  c; r.m[8]  = s;
	r.m[2] = -s; r.m[10] = c;
	return r;
}

static TMat4 MatPerspectiveGL (float fovYRad, float aspect, float zn, float zf)
{
	TMat4 r;
	memset (&r, 0, sizeof (r));
	const float f = 1.0f / tanf (fovYRad * 0.5f);
	r.m[0]  = f / aspect;
	r.m[5]  = f;
	r.m[10] = (zf + zn) / (zn - zf);
	r.m[11] = -1.0f;
	r.m[14] = (2.0f * zf * zn) / (zn - zf);
	return r;
}

struct TVertex
{
	float pos[3];
	float normal[3];
	float color[3];
	float uv[2];
};

static const TVertex kCubeVerts[24] = {
	// +Z
	{ {-0.5f,-0.5f, 0.5f}, { 0, 0, 1}, {0.95f,0.32f,0.26f}, {0,0} },
	{ { 0.5f,-0.5f, 0.5f}, { 0, 0, 1}, {0.95f,0.32f,0.26f}, {1,0} },
	{ { 0.5f, 0.5f, 0.5f}, { 0, 0, 1}, {0.95f,0.32f,0.26f}, {1,1} },
	{ {-0.5f, 0.5f, 0.5f}, { 0, 0, 1}, {0.95f,0.32f,0.26f}, {0,1} },
	// -Z
	{ { 0.5f,-0.5f,-0.5f}, { 0, 0,-1}, {0.20f,0.85f,0.44f}, {0,0} },
	{ {-0.5f,-0.5f,-0.5f}, { 0, 0,-1}, {0.20f,0.85f,0.44f}, {1,0} },
	{ {-0.5f, 0.5f,-0.5f}, { 0, 0,-1}, {0.20f,0.85f,0.44f}, {1,1} },
	{ { 0.5f, 0.5f,-0.5f}, { 0, 0,-1}, {0.20f,0.85f,0.44f}, {0,1} },
	// +X
	{ { 0.5f,-0.5f, 0.5f}, { 1, 0, 0}, {0.22f,0.68f,0.98f}, {0,0} },
	{ { 0.5f,-0.5f,-0.5f}, { 1, 0, 0}, {0.22f,0.68f,0.98f}, {1,0} },
	{ { 0.5f, 0.5f,-0.5f}, { 1, 0, 0}, {0.22f,0.68f,0.98f}, {1,1} },
	{ { 0.5f, 0.5f, 0.5f}, { 1, 0, 0}, {0.22f,0.68f,0.98f}, {0,1} },
	// -X
	{ {-0.5f,-0.5f,-0.5f}, {-1, 0, 0}, {0.98f,0.78f,0.20f}, {0,0} },
	{ {-0.5f,-0.5f, 0.5f}, {-1, 0, 0}, {0.98f,0.78f,0.20f}, {1,0} },
	{ {-0.5f, 0.5f, 0.5f}, {-1, 0, 0}, {0.98f,0.78f,0.20f}, {1,1} },
	{ {-0.5f, 0.5f,-0.5f}, {-1, 0, 0}, {0.98f,0.78f,0.20f}, {0,1} },
	// +Y
	{ {-0.5f, 0.5f, 0.5f}, { 0, 1, 0}, {0.78f,0.36f,0.96f}, {0,0} },
	{ { 0.5f, 0.5f, 0.5f}, { 0, 1, 0}, {0.78f,0.36f,0.96f}, {1,0} },
	{ { 0.5f, 0.5f,-0.5f}, { 0, 1, 0}, {0.78f,0.36f,0.96f}, {1,1} },
	{ {-0.5f, 0.5f,-0.5f}, { 0, 1, 0}, {0.78f,0.36f,0.96f}, {0,1} },
	// -Y
	{ {-0.5f,-0.5f,-0.5f}, { 0,-1, 0}, {0.18f,0.90f,0.84f}, {0,0} },
	{ { 0.5f,-0.5f,-0.5f}, { 0,-1, 0}, {0.18f,0.90f,0.84f}, {1,0} },
	{ { 0.5f,-0.5f, 0.5f}, { 0,-1, 0}, {0.18f,0.90f,0.84f}, {1,1} },
	{ {-0.5f,-0.5f, 0.5f}, { 0,-1, 0}, {0.18f,0.90f,0.84f}, {0,1} },
};

static const uint16_t kCubeIndices[36] = {
	 0, 1, 2,  0, 2, 3,
	 4, 5, 6,  4, 6, 7,
	 8, 9,10,  8,10,11,
	12,13,14, 12,14,15,
	16,17,18, 16,18,19,
	20,21,22, 20,22,23,
};

static const float kQuadVerts[24] = {
	// pos.xy, uv.xy
	-1.0f, -1.0f, 0.0f, 0.0f,
	 1.0f, -1.0f, 1.0f, 0.0f,
	 1.0f,  1.0f, 1.0f, 1.0f,
	-1.0f, -1.0f, 0.0f, 0.0f,
	 1.0f,  1.0f, 1.0f, 1.0f,
	-1.0f,  1.0f, 0.0f, 1.0f,
};

// -------------------------------------------------------------------------
// GLSL ES 3.00 Shaders (identical on Circle bare metal and Linux)
// -------------------------------------------------------------------------

static const char kLitVertSrc[] =
	"#version 300 es\n"
	"precision highp float;\n"
	"layout(location = 0) in vec3 aPos;\n"
	"layout(location = 1) in vec3 aNormal;\n"
	"layout(location = 2) in vec3 aColor;\n"
	"layout(location = 3) in vec2 aUV;\n"
	"uniform mat4 uMVP;\n"
	"uniform mat4 uModel;\n"
	"out vec3 vWorldPos;\n"
	"out vec3 vNormal;\n"
	"out vec3 vColor;\n"
	"out vec2 vUV;\n"
	"void main() {\n"
	"    vec4 wp = uModel * vec4(aPos, 1.0);\n"
	"    vWorldPos = wp.xyz;\n"
	"    vNormal = normalize(mat3(uModel) * aNormal);\n"
	"    vColor = aColor;\n"
	"    vUV = aUV;\n"
	"    gl_Position = uMVP * vec4(aPos, 1.0);\n"
	"}\n";

static const char kLitFragSrc[] =
	"#version 300 es\n"
	"precision highp float;\n"
	"in vec3 vWorldPos;\n"
	"in vec3 vNormal;\n"
	"in vec3 vColor;\n"
	"in vec2 vUV;\n"
	"uniform vec3 uLight0;\n"
	"uniform vec3 uLight1;\n"
	"uniform vec3 uCamPos;\n"
	"uniform vec3 uTint;\n"
	"uniform float uUseTex;\n"
	"uniform sampler2D uTex;\n"
	"out vec4 fragColor;\n"
	"void main() {\n"
	"    vec3 N = normalize(vNormal);\n"
	"    vec3 V = normalize(uCamPos - vWorldPos);\n"
	"    vec3 L0 = normalize(uLight0 - vWorldPos);\n"
	"    vec3 H0 = normalize(L0 + V);\n"
	"    float d0 = max(dot(N, L0), 0.0);\n"
	"    float s0 = pow(max(dot(N, H0), 0.0), 32.0) * 0.45;\n"
	"    vec3 L1 = normalize(uLight1 - vWorldPos);\n"
	"    vec3 H1 = normalize(L1 + V);\n"
	"    float d1 = max(dot(N, L1), 0.0);\n"
	"    float s1 = pow(max(dot(N, H1), 0.0), 24.0) * 0.30;\n"
	"    vec3 texCol = (uUseTex > 0.5) ? texture(uTex, vUV).rgb : vec3(1.0);\n"
	"    vec3 albedo = vColor * uTint * texCol;\n"
	"    vec3 lit = albedo * (0.20 + 0.78 * d0 * vec3(1.0, 0.96, 0.88)\n"
	"                       + 0.45 * d1 * vec3(0.45, 0.75, 1.0))\n"
	"             + vec3(1.0, 0.96, 0.90) * s0 + vec3(0.5, 0.8, 1.0) * s1;\n"
	"    fragColor = vec4(lit, 1.0);\n"
	"}\n";

static const char kFillVertSrc[] =
	"#version 300 es\n"
	"precision highp float;\n"
	"layout(location = 0) in vec2 aPos;\n"
	"layout(location = 1) in vec2 aUV;\n"
	"out vec2 vUV;\n"
	"void main() {\n"
	"    vUV = aUV;\n"
	"    gl_Position = vec4(aPos, 0.0, 1.0);\n"
	"}\n";

static const char kFillFragSrc[] =
	"#version 300 es\n"
	"precision highp float;\n"
	"in vec2 vUV;\n"
	"uniform float uTime;\n"
	"uniform float uLayer;\n"
	"uniform sampler2D uTex;\n"
	"out vec4 fragColor;\n"
	"void main() {\n"
	"    float ang = uTime * (0.28 + 0.05 * uLayer) + uLayer * 0.65;\n"
	"    float c = cos(ang), s = sin(ang);\n"
	"    vec2 p = vUV - vec2(0.5);\n"
	"    float scale = 1.35 + 0.35 * uLayer;\n"
	"    vec2 uv = vec2(p.x * c - p.y * s, p.x * s + p.y * c) * scale + vec2(0.5 + uTime * 0.09 * (uLayer * 0.2 - 0.7));\n"
	"    vec3 col = texture(uTex, uv).rgb;\n"
	"    vec3 hue = 0.55 + 0.45 * cos(vec3(0.0, 2.1, 4.2) + uLayer * 0.72 + uTime * 0.6);\n"
	"    fragColor = vec4(col * hue, 0.24);\n"
	"}\n";

static const char kAluFragSrc[] =
	"#version 300 es\n"
	"precision highp float;\n"
	"in vec2 vUV;\n"
	"uniform float uTime;\n"
	"uniform vec2 uRes;\n"
	"out vec4 fragColor;\n"
	"float hash21(vec2 p) {\n"
	"    p = fract(p * vec2(123.34, 456.21));\n"
	"    p += dot(p, p + 45.32);\n"
	"    return fract(p.x * p.y);\n"
	"}\n"
	"float vnoise(vec2 p) {\n"
	"    vec2 i = floor(p);\n"
	"    vec2 f = fract(p);\n"
	"    f = f * f * (3.0 - 2.0 * f);\n"
	"    float a = hash21(i);\n"
	"    float b = hash21(i + vec2(1.0, 0.0));\n"
	"    float c = hash21(i + vec2(0.0, 1.0));\n"
	"    float d = hash21(i + vec2(1.0, 1.0));\n"
	"    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);\n"
	"}\n"
	"float fbm(vec2 p) {\n"
	"    float v = 0.0;\n"
	"    float a = 0.5;\n"
	"    mat2 m = mat2(0.80, 0.60, -0.60, 0.80);\n"
	"    for (int i = 0; i < 3; ++i) {\n"
	"        v += a * vnoise(p);\n"
	"        p = m * p * 2.02 + vec2(1.7, 9.2);\n"
	"        a *= 0.5;\n"
	"    }\n"
	"    return v;\n"
	"}\n"
	"void main() {\n"
	"    vec2 p = (vUV * 2.0 - 1.0) * vec2(uRes.x / max(uRes.y, 1.0), 1.0);\n"
	"    vec2 q = p * 2.4 + vec2(uTime * 0.25, -uTime * 0.18);\n"
	"    float h0 = fbm(q);\n"
	"    float hx = fbm(q + vec2(0.02, 0.0));\n"
	"    float hy = fbm(q + vec2(0.0, 0.02));\n"
	"    vec3 N = normalize(vec3((h0 - hx) * 6.0, (h0 - hy) * 6.0, 1.0));\n"
	"    vec3 P = vec3(p, h0 * 0.4);\n"
	"    vec3 V = normalize(vec3(0.0, 0.0, 2.5) - P);\n"
	"    vec3 base = mix(vec3(0.08, 0.22, 0.42), vec3(0.88, 0.62, 0.28), smoothstep(0.20, 0.72, h0));\n"
	"    vec3 acc = base * 0.16;\n"
	"    for (int i = 0; i < 2; ++i) {\n"
	"        float fi = float(i);\n"
	"        float a = uTime * (0.8 + 0.35 * fi) + fi * 3.1415926;\n"
	"        vec3 lp = vec3(cos(a) * 1.25, sin(a * 1.3) * 0.85, 0.90 + 0.25 * sin(uTime + fi));\n"
	"        vec3 lc = (i == 0) ? vec3(1.0, 0.82, 0.55) : vec3(0.45, 0.78, 1.0);\n"
	"        vec3 L = lp - P;\n"
	"        float dist = length(L);\n"
	"        L /= max(dist, 0.001);\n"
	"        float atten = 1.0 / (0.55 + 0.75 * dist * dist);\n"
	"        float diff = max(dot(N, L), 0.0);\n"
	"        vec3 H = normalize(L + V);\n"
	"        float spec = pow(max(dot(N, H), 0.0), 36.0) * 0.65;\n"
	"        acc += (base * diff + vec3(spec)) * lc * atten;\n"
	"    }\n"
	"    fragColor = vec4(acc, 1.0);\n"
	"}\n";

static const char kSkyFragSrc[] =
	"#version 300 es\n"
	"precision highp float;\n"
	"in vec2 vUV;\n"
	"uniform float uTime;\n"
	"out vec4 fragColor;\n"
	"void main() {\n"
	"    float y = clamp(vUV.y, 0.0, 1.0);\n"
	"    vec3 horizon = vec3(0.24, 0.34, 0.52);\n"
	"    vec3 zenith  = vec3(0.04, 0.07, 0.18);\n"
	"    vec3 col = mix(horizon, zenith, pow(y, 0.65));\n"
	"    vec2 sunPos = vec2(0.5 + 0.25 * cos(uTime * 0.35), 0.72 + 0.08 * sin(uTime * 0.35));\n"
	"    float d = length((vUV - sunPos) * vec2(1.6, 1.0));\n"
	"    col += vec3(1.0, 0.78, 0.48) * exp(-d * 7.5) * 0.75;\n"
	"    fragColor = vec4(col, 1.0);\n"
	"}\n";

static const TBenchSceneInfo kSceneInfos[BENCH_SCENE_COUNT] = {
	{ BENCH_SCENE_DRAWCALLS, "S1:DrawCalls", "256 lit cubes (CPU/driver submit)",       9216U,  256U },
	{ BENCH_SCENE_HIGHPOLY,  "S2:HighPoly",  "65k-tri torus knot (vertex+binner)",     65536U,    1U },
	{ BENCH_SCENE_FILLRATE,  "S3:Fillrate",  "8x alpha-blended mip quads (TMU/BW)",       16U,    8U },
	{ BENCH_SCENE_FRAG_ALU,  "S4:FragALU",   "2-light 3-oct FBM shader (QPU ALU)",         2U,    1U },
	{ BENCH_SCENE_GAME,      "S5:GameScene", "Terrain + 36 cubes + 2 lights + sky",     9490U,   38U },
};

static GLuint CompileShader (GLenum type, const char *pSrc, char *pErrBuf, size_t errBufSize)
{
	GLuint sh = glCreateShader (type);
	glShaderSource (sh, 1, &pSrc, 0);
	glCompileShader (sh);
	GLint ok = 0;
	glGetShaderiv (sh, GL_COMPILE_STATUS, &ok);
	if (!ok)
	{
		if (pErrBuf != 0 && errBufSize > 0U)
		{
			GLsizei len = 0;
			glGetShaderInfoLog (sh, (GLsizei) errBufSize, &len, pErrBuf);
		}
		glDeleteShader (sh);
		return 0U;
	}
	return sh;
}

static GLuint LinkProgram (const char *pVS, const char *pFS, char *pErrBuf, size_t errBufSize)
{
	GLuint vs = CompileShader (GL_VERTEX_SHADER, pVS, pErrBuf, errBufSize);
	if (vs == 0U) { return 0U; }
	GLuint fs = CompileShader (GL_FRAGMENT_SHADER, pFS, pErrBuf, errBufSize);
	if (fs == 0U) { glDeleteShader (vs); return 0U; }

	GLuint prog = glCreateProgram ();
	glAttachShader (prog, vs);
	glAttachShader (prog, fs);
	glLinkProgram (prog);
	glDeleteShader (vs);
	glDeleteShader (fs);

	GLint ok = 0;
	glGetProgramiv (prog, GL_LINK_STATUS, &ok);
	if (!ok)
	{
		if (pErrBuf != 0 && errBufSize > 0U)
		{
			GLsizei len = 0;
			glGetProgramInfoLog (prog, (GLsizei) errBufSize, &len, pErrBuf);
		}
		glDeleteProgram (prog);
		return 0U;
	}
	return prog;
}

static void SetupLitAttribs (void)
{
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
}

static void SiftDownU32 (uint32_t *a, uint32_t start, uint32_t end)
{
	uint32_t root = start;
	while (root * 2U + 1U <= end)
	{
		uint32_t child = root * 2U + 1U;
		uint32_t swapIdx = root;
		if (a[swapIdx] < a[child])
		{
			swapIdx = child;
		}
		if (child + 1U <= end && a[swapIdx] < a[child + 1U])
		{
			swapIdx = child + 1U;
		}
		if (swapIdx == root)
		{
			return;
		}
		const uint32_t tmp = a[root];
		a[root] = a[swapIdx];
		a[swapIdx] = tmp;
		root = swapIdx;
	}
}

static void HeapSortU32 (uint32_t *a, uint32_t n)
{
	if (n < 2U) { return; }
	for (uint32_t start = n / 2U; start > 0U; --start)
	{
		SiftDownU32 (a, start - 1U, n - 1U);
	}
	for (uint32_t end = n - 1U; end > 0U; --end)
	{
		const uint32_t tmp = a[end];
		a[end] = a[0];
		a[0] = tmp;
		SiftDownU32 (a, 0U, end - 1U);
	}
}

static float TerrainHeight (float x, float z)
{
	return 0.85f * sinf (x * 0.42f) * cosf (z * 0.38f)
	     + 0.42f * sinf (x * 0.95f + z * 0.72f)
	     + 0.22f * cosf (x * 1.6f - z * 1.3f);
}

} // namespace

// =========================================================================
// CV3DBenchCore
// =========================================================================

CV3DBenchCore::CV3DBenchCore (void)
:	m_bInitialized (false),
	m_InitCompileHint (0ULL),
	m_ProgLit (0U),
	m_LitMVP (-1), m_LitModel (-1), m_LitLight0 (-1), m_LitLight1 (-1),
	m_LitCamPos (-1), m_LitTint (-1), m_LitUseTex (-1), m_LitTex (-1),
	m_ProgFill (0U), m_FillTime (-1), m_FillLayer (-1), m_FillTex (-1),
	m_ProgAlu (0U), m_AluTime (-1), m_AluRes (-1),
	m_ProgSky (0U), m_SkyTime (-1),
	m_CubeVao (0U), m_CubeVbo (0U), m_CubeIbo (0U),
	m_TorusVao (0U), m_TorusVbo (0U), m_TorusIbo (0U), m_TorusIndexCount (0U),
	m_QuadVao (0U), m_QuadVbo (0U),
	m_TerrainVao (0U), m_TerrainVbo (0U), m_TerrainIbo (0U), m_TerrainIndexCount (0U),
	m_TexPattern (0U), m_TexTerrain (0U)
{
}

CV3DBenchCore::~CV3DBenchCore (void)
{
	Shutdown ();
}

const TBenchSceneInfo &CV3DBenchCore::GetSceneInfo (TBenchSceneId id)
{
	const unsigned idx = ((unsigned) id < (unsigned) BENCH_SCENE_COUNT) ? (unsigned) id : 0U;
	return kSceneInfos[idx];
}

bool CV3DBenchCore::Init (char *pErrBuf, size_t errBufSize)
{
	if (m_bInitialized)
	{
		return true;
	}
	if (!BuildShaders (pErrBuf, errBufSize))
	{
		Shutdown ();
		return false;
	}
	if (!BuildCubeMesh () || !BuildTorusKnotMesh () || !BuildQuadMesh () ||
	    !BuildTerrainMesh () || !BuildTextures ())
	{
		if (pErrBuf != 0 && errBufSize > 0U)
		{
			snprintf (pErrBuf, errBufSize, "Procedural mesh/texture allocation failed");
		}
		Shutdown ();
		return false;
	}
	m_bInitialized = true;
	return true;
}

void CV3DBenchCore::Shutdown (void)
{
	if (m_ProgLit)    { glDeleteProgram (m_ProgLit); m_ProgLit = 0U; }
	if (m_ProgFill)   { glDeleteProgram (m_ProgFill); m_ProgFill = 0U; }
	if (m_ProgAlu)    { glDeleteProgram (m_ProgAlu); m_ProgAlu = 0U; }
	if (m_ProgSky)    { glDeleteProgram (m_ProgSky); m_ProgSky = 0U; }
	if (m_CubeVao)    { glDeleteVertexArrays (1, &m_CubeVao); m_CubeVao = 0U; }
	if (m_CubeVbo)    { glDeleteBuffers (1, &m_CubeVbo); m_CubeVbo = 0U; }
	if (m_CubeIbo)    { glDeleteBuffers (1, &m_CubeIbo); m_CubeIbo = 0U; }
	if (m_TorusVao)   { glDeleteVertexArrays (1, &m_TorusVao); m_TorusVao = 0U; }
	if (m_TorusVbo)   { glDeleteBuffers (1, &m_TorusVbo); m_TorusVbo = 0U; }
	if (m_TorusIbo)   { glDeleteBuffers (1, &m_TorusIbo); m_TorusIbo = 0U; }
	if (m_QuadVao)    { glDeleteVertexArrays (1, &m_QuadVao); m_QuadVao = 0U; }
	if (m_QuadVbo)    { glDeleteBuffers (1, &m_QuadVbo); m_QuadVbo = 0U; }
	if (m_TerrainVao) { glDeleteVertexArrays (1, &m_TerrainVao); m_TerrainVao = 0U; }
	if (m_TerrainVbo) { glDeleteBuffers (1, &m_TerrainVbo); m_TerrainVbo = 0U; }
	if (m_TerrainIbo) { glDeleteBuffers (1, &m_TerrainIbo); m_TerrainIbo = 0U; }
	if (m_TexPattern) { glDeleteTextures (1, &m_TexPattern); m_TexPattern = 0U; }
	if (m_TexTerrain) { glDeleteTextures (1, &m_TexTerrain); m_TexTerrain = 0U; }
	m_bInitialized = false;
}

bool CV3DBenchCore::BuildShaders (char *pErrBuf, size_t errBufSize)
{
	m_ProgLit = LinkProgram (kLitVertSrc, kLitFragSrc, pErrBuf, errBufSize);
	if (!m_ProgLit) { return false; }
	m_LitMVP    = glGetUniformLocation (m_ProgLit, "uMVP");
	m_LitModel  = glGetUniformLocation (m_ProgLit, "uModel");
	m_LitLight0 = glGetUniformLocation (m_ProgLit, "uLight0");
	m_LitLight1 = glGetUniformLocation (m_ProgLit, "uLight1");
	m_LitCamPos = glGetUniformLocation (m_ProgLit, "uCamPos");
	m_LitTint   = glGetUniformLocation (m_ProgLit, "uTint");
	m_LitUseTex = glGetUniformLocation (m_ProgLit, "uUseTex");
	m_LitTex    = glGetUniformLocation (m_ProgLit, "uTex");

	m_ProgFill = LinkProgram (kFillVertSrc, kFillFragSrc, pErrBuf, errBufSize);
	if (!m_ProgFill) { return false; }
	m_FillTime  = glGetUniformLocation (m_ProgFill, "uTime");
	m_FillLayer = glGetUniformLocation (m_ProgFill, "uLayer");
	m_FillTex   = glGetUniformLocation (m_ProgFill, "uTex");

	m_ProgAlu = LinkProgram (kFillVertSrc, kAluFragSrc, pErrBuf, errBufSize);
	if (!m_ProgAlu) { return false; }
	m_AluTime = glGetUniformLocation (m_ProgAlu, "uTime");
	m_AluRes  = glGetUniformLocation (m_ProgAlu, "uRes");

	m_ProgSky = LinkProgram (kFillVertSrc, kSkyFragSrc, pErrBuf, errBufSize);
	if (!m_ProgSky) { return false; }
	m_SkyTime = glGetUniformLocation (m_ProgSky, "uTime");

	return true;
}

bool CV3DBenchCore::BuildCubeMesh (void)
{
	glGenVertexArrays (1, &m_CubeVao);
	glGenBuffers (1, &m_CubeVbo);
	glGenBuffers (1, &m_CubeIbo);

	glBindVertexArray (m_CubeVao);
	glBindBuffer (GL_ARRAY_BUFFER, m_CubeVbo);
	glBufferData (GL_ARRAY_BUFFER, (GLsizeiptr) sizeof (kCubeVerts), kCubeVerts, GL_STATIC_DRAW);
	glBindBuffer (GL_ELEMENT_ARRAY_BUFFER, m_CubeIbo);
	glBufferData (GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr) sizeof (kCubeIndices), kCubeIndices, GL_STATIC_DRAW);
	SetupLitAttribs ();
	glBindVertexArray (0U);
	return true;
}

bool CV3DBenchCore::BuildTorusKnotMesh (void)
{
	// 256 rings x 128 sides = 32,768 quads = 65,536 triangles
	static constexpr uint32_t kSegU = 256U;
	static constexpr uint32_t kSegV = 128U;
	const uint32_t numVerts   = (kSegU + 1U) * (kSegV + 1U);
	const uint32_t numIndices = kSegU * kSegV * 6U;

	TVertex *verts = (TVertex *) malloc ((size_t) numVerts * sizeof (TVertex));
	uint32_t *idx  = (uint32_t *) malloc ((size_t) numIndices * sizeof (uint32_t));
	if (verts == 0 || idx == 0)
	{
		free (verts);
		free (idx);
		return false;
	}

	const float pKnot = 3.0f;
	const float qKnot = 5.0f;
	const float tubeR = 0.34f;

	auto KnotPos = [&] (float u, float out[3]) {
		const float cu = cosf (u), su = sinf (u);
		const float r  = 1.25f + 0.45f * cosf (qKnot * u / pKnot);
		out[0] = r * cu;
		out[1] = 0.55f * sinf (qKnot * u / pKnot);
		out[2] = r * su;
	};

	uint32_t vi = 0U;
	for (uint32_t iu = 0U; iu <= kSegU; ++iu)
	{
		const float fu = (float) iu / (float) kSegU;
		const float u  = fu * 2.0f * kPi * pKnot;
		float c0[3], c1[3];
		KnotPos (u, c0);
		KnotPos (u + 0.002f, c1);

		float tx = c1[0] - c0[0], ty = c1[1] - c0[1], tz = c1[2] - c0[2];
		const float tLen = sqrtf (tx * tx + ty * ty + tz * tz);
		const float invT = (tLen > 1e-6f) ? (1.0f / tLen) : 1.0f;
		tx *= invT; ty *= invT; tz *= invT;

		// Reference up vector -> binormal & normal frame
		float bx = ty * 0.0f - tz * 1.0f;
		float by = tz * 0.0f - tx * 0.0f;
		float bz = tx * 1.0f - ty * 0.0f;
		const float bLen = sqrtf (bx * bx + by * by + bz * bz);
		if (bLen > 1e-5f) { bx /= bLen; by /= bLen; bz /= bLen; }
		else              { bx = 1.0f; by = 0.0f; bz = 0.0f; }

		const float nx = by * tz - bz * ty;
		const float ny = bz * tx - bx * tz;
		const float nz = bx * ty - by * tx;

		for (uint32_t iv = 0U; iv <= kSegV; ++iv)
		{
			const float fv = (float) iv / (float) kSegV;
			const float v  = fv * 2.0f * kPi;
			const float cv = cosf (v), sv = sinf (v);

			const float rx = nx * cv + bx * sv;
			const float ry = ny * cv + by * sv;
			const float rz = nz * cv + bz * sv;

			TVertex &vt = verts[vi++];
			vt.pos[0]    = c0[0] + rx * tubeR;
			vt.pos[1]    = c0[1] + ry * tubeR;
			vt.pos[2]    = c0[2] + rz * tubeR;
			vt.normal[0] = rx;
			vt.normal[1] = ry;
			vt.normal[2] = rz;
			vt.color[0]  = 0.55f + 0.42f * cosf (fu * 6.283185f * 2.0f + 0.0f);
			vt.color[1]  = 0.55f + 0.42f * cosf (fu * 6.283185f * 2.0f + 2.094f);
			vt.color[2]  = 0.55f + 0.42f * cosf (fu * 6.283185f * 2.0f + 4.188f);
			vt.uv[0]     = fu * 24.0f;
			vt.uv[1]     = fv * 4.0f;
		}
	}

	uint32_t ii = 0U;
	const uint32_t stride = kSegV + 1U;
	for (uint32_t iu = 0U; iu < kSegU; ++iu)
	{
		for (uint32_t iv = 0U; iv < kSegV; ++iv)
		{
			const uint32_t a = iu * stride + iv;
			const uint32_t b = (iu + 1U) * stride + iv;
			const uint32_t c = (iu + 1U) * stride + (iv + 1U);
			const uint32_t d = iu * stride + (iv + 1U);
			// Outward-facing CCW winding: (B x T) = +N
			idx[ii++] = a; idx[ii++] = c; idx[ii++] = b;
			idx[ii++] = a; idx[ii++] = d; idx[ii++] = c;
		}
	}

	m_TorusIndexCount = numIndices;

	glGenVertexArrays (1, &m_TorusVao);
	glGenBuffers (1, &m_TorusVbo);
	glGenBuffers (1, &m_TorusIbo);

	glBindVertexArray (m_TorusVao);
	glBindBuffer (GL_ARRAY_BUFFER, m_TorusVbo);
	glBufferData (GL_ARRAY_BUFFER, (GLsizeiptr) ((size_t) numVerts * sizeof (TVertex)), verts, GL_STATIC_DRAW);
	glBindBuffer (GL_ELEMENT_ARRAY_BUFFER, m_TorusIbo);
	glBufferData (GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr) ((size_t) numIndices * sizeof (uint32_t)), idx, GL_STATIC_DRAW);
	SetupLitAttribs ();
	glBindVertexArray (0U);

	free (verts);
	free (idx);
	return true;
}

bool CV3DBenchCore::BuildQuadMesh (void)
{
	glGenVertexArrays (1, &m_QuadVao);
	glGenBuffers (1, &m_QuadVbo);

	glBindVertexArray (m_QuadVao);
	glBindBuffer (GL_ARRAY_BUFFER, m_QuadVbo);
	glBufferData (GL_ARRAY_BUFFER, (GLsizeiptr) sizeof (kQuadVerts), kQuadVerts, GL_STATIC_DRAW);
	glEnableVertexAttribArray (0U);
	glVertexAttribPointer (0U, 2, GL_FLOAT, GL_FALSE, (GLsizei) (4U * sizeof (float)), (const void *) 0);
	glEnableVertexAttribArray (1U);
	glVertexAttribPointer (1U, 2, GL_FLOAT, GL_FALSE, (GLsizei) (4U * sizeof (float)),
			       (const void *) (2U * sizeof (float)));
	glBindVertexArray (0U);
	return true;
}

bool CV3DBenchCore::BuildTerrainMesh (void)
{
	// 64x64 grid = 4,096 quads = 8,192 triangles
	static constexpr uint32_t kGrid = 64U;
	const uint32_t numVerts   = (kGrid + 1U) * (kGrid + 1U);
	const uint32_t numIndices = kGrid * kGrid * 6U;

	TVertex *verts = (TVertex *) malloc ((size_t) numVerts * sizeof (TVertex));
	uint16_t *idx  = (uint16_t *) malloc ((size_t) numIndices * sizeof (uint16_t));
	if (verts == 0 || idx == 0)
	{
		free (verts);
		free (idx);
		return false;
	}

	const float extent = 16.0f;
	uint32_t vi = 0U;
	for (uint32_t iz = 0U; iz <= kGrid; ++iz)
	{
		const float fz = (float) iz / (float) kGrid;
		const float z  = (fz - 0.5f) * extent;
		for (uint32_t ix = 0U; ix <= kGrid; ++ix)
		{
			const float fx = (float) ix / (float) kGrid;
			const float x  = (fx - 0.5f) * extent;
			const float y  = TerrainHeight (x, z);

			const float hx = TerrainHeight (x + 0.08f, z) - TerrainHeight (x - 0.08f, z);
			const float hz = TerrainHeight (x, z + 0.08f) - TerrainHeight (x, z - 0.08f);
			float nx = -hx, ny = 0.16f, nz = -hz;
			const float nLen = sqrtf (nx * nx + ny * ny + nz * nz);
			if (nLen > 1e-6f) { nx /= nLen; ny /= nLen; nz /= nLen; }

			TVertex &vt = verts[vi++];
			vt.pos[0]    = x;
			vt.pos[1]    = y - 1.6f;
			vt.pos[2]    = z;
			vt.normal[0] = nx;
			vt.normal[1] = ny;
			vt.normal[2] = nz;

			if (y > 0.65f)
			{
				vt.color[0] = 0.86f; vt.color[1] = 0.89f; vt.color[2] = 0.94f; // snow peak
			}
			else if (y > 0.15f)
			{
				vt.color[0] = 0.48f; vt.color[1] = 0.46f; vt.color[2] = 0.42f; // rock
			}
			else
			{
				vt.color[0] = 0.24f; vt.color[1] = 0.58f; vt.color[2] = 0.30f; // grass
			}
			vt.uv[0] = fx * 12.0f;
			vt.uv[1] = fz * 12.0f;
		}
	}

	uint32_t ii = 0U;
	const uint32_t stride = kGrid + 1U;
	for (uint32_t iz = 0U; iz < kGrid; ++iz)
	{
		for (uint32_t ix = 0U; ix < kGrid; ++ix)
		{
			const uint16_t a = (uint16_t) (iz * stride + ix);
			const uint16_t b = (uint16_t) ((iz + 1U) * stride + ix);
			const uint16_t c = (uint16_t) ((iz + 1U) * stride + (ix + 1U));
			const uint16_t d = (uint16_t) (iz * stride + (ix + 1U));
			idx[ii++] = a; idx[ii++] = b; idx[ii++] = c;
			idx[ii++] = a; idx[ii++] = c; idx[ii++] = d;
		}
	}

	m_TerrainIndexCount = numIndices;

	glGenVertexArrays (1, &m_TerrainVao);
	glGenBuffers (1, &m_TerrainVbo);
	glGenBuffers (1, &m_TerrainIbo);

	glBindVertexArray (m_TerrainVao);
	glBindBuffer (GL_ARRAY_BUFFER, m_TerrainVbo);
	glBufferData (GL_ARRAY_BUFFER, (GLsizeiptr) ((size_t) numVerts * sizeof (TVertex)), verts, GL_STATIC_DRAW);
	glBindBuffer (GL_ELEMENT_ARRAY_BUFFER, m_TerrainIbo);
	glBufferData (GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr) ((size_t) numIndices * sizeof (uint16_t)), idx, GL_STATIC_DRAW);
	SetupLitAttribs ();
	glBindVertexArray (0U);

	free (verts);
	free (idx);
	return true;
}

bool CV3DBenchCore::BuildTextures (void)
{
	static constexpr uint32_t kTexSize = 256U;
	uint8_t *pix = (uint8_t *) malloc ((size_t) kTexSize * kTexSize * 4U);
	if (pix == 0) { return false; }

	// Texture 1: geometric tech/checker pattern (for Fillrate & Cubes)
	for (uint32_t y = 0U; y < kTexSize; ++y)
	{
		for (uint32_t x = 0U; x < kTexSize; ++x)
		{
			const uint32_t cell = ((x >> 5) ^ (y >> 5)) & 1U;
			const uint32_t grid = ((x & 31U) < 2U || (y & 31U) < 2U) ? 1U : 0U;
			const float fx = (float) x / (float) kTexSize;
			const float fy = (float) y / (float) kTexSize;
			const float wave = 0.5f + 0.5f * sinf ((fx + fy) * 18.84955f);
			const uint32_t base = cell ? 215U : 140U;
			uint32_t r = grid ? 60U : (uint32_t) ((float) base * (0.75f + 0.25f * wave));
			uint32_t g = grid ? 70U : (uint32_t) ((float) base * (0.85f + 0.15f * (1.0f - wave)));
			uint32_t b = grid ? 90U : base;
			if (r > 255U) { r = 255U; }
			if (g > 255U) { g = 255U; }
			if (b > 255U) { b = 255U; }
			uint8_t *p = pix + ((size_t) y * kTexSize + x) * 4U;
			p[0] = (uint8_t) r;
			p[1] = (uint8_t) g;
			p[2] = (uint8_t) b;
			p[3] = 255U;
		}
	}

	glGenTextures (1, &m_TexPattern);
	glBindTexture (GL_TEXTURE_2D, m_TexPattern);
	glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei) kTexSize, (GLsizei) kTexSize, 0,
		      GL_RGBA, GL_UNSIGNED_BYTE, pix);
	glGenerateMipmap (GL_TEXTURE_2D);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);

	// Texture 2: organic micro-detail terrain noise
	for (uint32_t y = 0U; y < kTexSize; ++y)
	{
		for (uint32_t x = 0U; x < kTexSize; ++x)
		{
			uint32_t h = (x * 374761393U) ^ (y * 668265263U);
			h = (h ^ (h >> 13)) * 1274126177U;
			const uint32_t n = 190U + ((h >> 24) & 63U);
			const uint32_t stripe = (((x + y) & 15U) < 2U) ? 16U : 0U;
			const uint8_t v = (uint8_t) ((n > stripe) ? (n - stripe) : 128U);
			uint8_t *p = pix + ((size_t) y * kTexSize + x) * 4U;
			p[0] = v;
			p[1] = v;
			p[2] = v;
			p[3] = 255U;
		}
	}

	glGenTextures (1, &m_TexTerrain);
	glBindTexture (GL_TEXTURE_2D, m_TexTerrain);
	glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei) kTexSize, (GLsizei) kTexSize, 0,
		      GL_RGBA, GL_UNSIGNED_BYTE, pix);
	glGenerateMipmap (GL_TEXTURE_2D);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
	glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);

	free (pix);
	return true;
}

void CV3DBenchCore::RenderScene (TBenchSceneId sceneId,
				 uint32_t width, uint32_t height,
				 uint32_t topExcludePx,
				 float timeSec,
				 const TBenchCamera *pCam)
{
	if (!m_bInitialized || width == 0U || height == 0U)
	{
		return;
	}

	glViewport (0, 0, (GLsizei) width, (GLsizei) height);
	if (topExcludePx > 0U && height > topExcludePx)
	{
		glEnable (GL_SCISSOR_TEST);
		glScissor (0, 0, (GLsizei) width, (GLsizei) (height - topExcludePx));
	}
	else
	{
		glDisable (GL_SCISSOR_TEST);
	}

	TBenchCamera cam;
	if (pCam != 0)
	{
		cam = *pCam;
	}
	else
	{
		cam.yaw = 0.0f;
		cam.pitch = 0.0f;
		cam.distScale = 1.0f;
	}

	const float aspect = (float) width / (float) height;

	switch (sceneId)
	{
	case BENCH_SCENE_DRAWCALLS:
		RenderDrawCalls (aspect, timeSec, cam);
		break;
	case BENCH_SCENE_HIGHPOLY:
		RenderHighPoly (aspect, timeSec, cam);
		break;
	case BENCH_SCENE_FILLRATE:
		RenderFillrate (timeSec);
		break;
	case BENCH_SCENE_FRAG_ALU:
		RenderFragAlu (width, height, timeSec);
		break;
	case BENCH_SCENE_GAME:
	default:
		RenderGameScene (aspect, timeSec, cam);
		break;
	}
}

void CV3DBenchCore::RenderDrawCalls (float aspect, float t, const TBenchCamera &cam)
{
	glEnable (GL_DEPTH_TEST);
	glDepthFunc (GL_LESS);
	glEnable (GL_CULL_FACE);
	glCullFace (GL_BACK);
	glDisable (GL_BLEND);

	glClearColor (0.04f, 0.06f, 0.12f, 1.0f);
	glClear (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

	const float dist = 16.5f * cam.distScale;
	const TMat4 proj = MatPerspectiveGL (0.85f, aspect, 0.2f, 80.0f);
	const TMat4 view = MatMul (MatTranslate (0.0f, 0.0f, -dist),
				   MatMul (MatRotateX (0.58f + cam.pitch),
					   MatRotateY (t * 0.28f + cam.yaw)));
	const TMat4 vp   = MatMul (proj, view);

	glUseProgram (m_ProgLit);
	glBindVertexArray (m_CubeVao);
	glUniform3f (m_LitLight0, 8.0f * cosf (t * 0.7f), 10.0f, 8.0f * sinf (t * 0.7f));
	glUniform3f (m_LitLight1, -9.0f, 5.0f, -6.0f);
	glUniform3f (m_LitCamPos, 0.0f, 8.0f, dist);
	glUniform1f (m_LitUseTex, 0.0f);

	// 16 x 16 = 256 individual draw calls
	for (int iz = 0; iz < 16; ++iz)
	{
		const float fz = ((float) iz - 7.5f) * 0.92f;
		for (int ix = 0; ix < 16; ++ix)
		{
			const float fx = ((float) ix - 7.5f) * 0.92f;
			const float fy = 1.15f * sinf (fx * 0.55f + t * 2.1f) * cosf (fz * 0.55f - t * 1.6f);
			const TMat4 rot = MatMul (MatRotateY (t * 1.1f + fx * 0.25f),
						  MatRotateX (t * 0.8f + fz * 0.25f));
			const TMat4 model = MatMul (MatTranslate (fx, fy, fz),
						    MatMul (rot, MatScale (0.46f, 0.46f, 0.46f)));
			const TMat4 mvp = MatMul (vp, model);
			glUniformMatrix4fv (m_LitMVP, 1, GL_FALSE, mvp.m);
			glUniformMatrix4fv (m_LitModel, 1, GL_FALSE, model.m);
			glUniform3f (m_LitTint,
				     0.65f + 0.35f * sinf ((float) ix * 0.35f + t),
				     0.65f + 0.35f * cosf ((float) iz * 0.35f - t),
				     0.85f);
			glDrawElements (GL_TRIANGLES, 36, GL_UNSIGNED_SHORT, 0);
		}
	}
}

void CV3DBenchCore::RenderHighPoly (float aspect, float t, const TBenchCamera &cam)
{
	glEnable (GL_DEPTH_TEST);
	glDepthFunc (GL_LESS);
	glEnable (GL_CULL_FACE);
	glCullFace (GL_BACK);
	glDisable (GL_BLEND);

	glClearColor (0.05f, 0.04f, 0.10f, 1.0f);
	glClear (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

	const float dist = 4.8f * cam.distScale;
	const TMat4 proj  = MatPerspectiveGL (0.82f, aspect, 0.1f, 50.0f);
	const TMat4 view  = MatMul (MatTranslate (0.0f, 0.0f, -dist),
				    MatMul (MatRotateX (0.25f + cam.pitch), MatRotateY (cam.yaw)));
	const TMat4 model = MatMul (MatRotateY (t * 0.65f),
				    MatRotateX (t * 0.42f));
	const TMat4 mvp   = MatMul (MatMul (proj, view), model);

	glUseProgram (m_ProgLit);
	glBindVertexArray (m_TorusVao);
	glActiveTexture (GL_TEXTURE0);
	glBindTexture (GL_TEXTURE_2D, m_TexPattern);
	glUniform1i (m_LitTex, 0);
	glUniform1f (m_LitUseTex, 1.0f);
	glUniform3f (m_LitLight0, 4.0f * cosf (t), 4.5f, 4.0f * sinf (t));
	glUniform3f (m_LitLight1, -4.5f, -2.5f, 3.0f);
	glUniform3f (m_LitCamPos, 0.0f, 0.5f, dist);
	glUniform3f (m_LitTint, 1.0f, 1.0f, 1.0f);
	glUniformMatrix4fv (m_LitMVP, 1, GL_FALSE, mvp.m);
	glUniformMatrix4fv (m_LitModel, 1, GL_FALSE, model.m);

	glDrawElements (GL_TRIANGLES, (GLsizei) m_TorusIndexCount, GL_UNSIGNED_INT, 0);
}

void CV3DBenchCore::RenderFillrate (float t)
{
	glDisable (GL_DEPTH_TEST);
	glDisable (GL_CULL_FACE);
	glEnable (GL_BLEND);
	glBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

	glClearColor (0.02f, 0.03f, 0.07f, 1.0f);
	glClear (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

	glUseProgram (m_ProgFill);
	glBindVertexArray (m_QuadVao);
	glActiveTexture (GL_TEXTURE0);
	glBindTexture (GL_TEXTURE_2D, m_TexPattern);
	glUniform1i (m_FillTex, 0);
	glUniform1f (m_FillTime, t);

	// 8 full-screen alpha-blended textured layers = 8x overdraw
	for (int i = 0; i < 8; ++i)
	{
		glUniform1f (m_FillLayer, (float) i);
		glDrawArrays (GL_TRIANGLES, 0, 6);
	}
	glDisable (GL_BLEND);
}

void CV3DBenchCore::RenderFragAlu (uint32_t width, uint32_t height, float t)
{
	glDisable (GL_DEPTH_TEST);
	glDisable (GL_CULL_FACE);
	glDisable (GL_BLEND);

	glClearColor (0.0f, 0.0f, 0.0f, 1.0f);
	glClear (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

	glUseProgram (m_ProgAlu);
	glBindVertexArray (m_QuadVao);
	glUniform1f (m_AluTime, t);
	glUniform2f (m_AluRes, (float) width, (float) height);
	glDrawArrays (GL_TRIANGLES, 0, 6);
}

void CV3DBenchCore::RenderGameScene (float aspect, float t, const TBenchCamera &cam)
{
	glClearColor (0.04f, 0.07f, 0.16f, 1.0f);
	glClear (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

	// 1. Sky gradient backdrop (no depth write)
	glDisable (GL_DEPTH_TEST);
	glDepthMask (GL_FALSE);
	glDisable (GL_CULL_FACE);
	glDisable (GL_BLEND);
	glUseProgram (m_ProgSky);
	glBindVertexArray (m_QuadVao);
	glUniform1f (m_SkyTime, t);
	glDrawArrays (GL_TRIANGLES, 0, 6);
	glDepthMask (GL_TRUE);

	// 2. 3D lit terrain + 36 orbiting cubes
	glEnable (GL_DEPTH_TEST);
	glDepthFunc (GL_LESS);
	glEnable (GL_CULL_FACE);
	glCullFace (GL_BACK);

	const float dist = 10.5f * cam.distScale;
	const TMat4 proj = MatPerspectiveGL (0.85f, aspect, 0.15f, 80.0f);
	const TMat4 view = MatMul (MatTranslate (0.0f, -0.6f, -dist),
				   MatMul (MatRotateX (0.36f + cam.pitch),
					   MatRotateY (t * 0.24f + cam.yaw)));
	const TMat4 vp   = MatMul (proj, view);

	const float l0x = 7.0f * cosf (t * 0.55f);
	const float l0z = 7.0f * sinf (t * 0.55f);
	const float l1x = 5.5f * cosf (-t * 0.85f + 1.4f);
	const float l1z = 5.5f * sinf (-t * 0.85f + 1.4f);

	glUseProgram (m_ProgLit);
	glUniform3f (m_LitLight0, l0x, 6.5f, l0z);
	glUniform3f (m_LitLight1, l1x, 3.2f, l1z);
	glUniform3f (m_LitCamPos, 0.0f, 3.8f, dist);
	glUniform1i (m_LitTex, 0);
	glUniform1f (m_LitUseTex, 1.0f);

	// Terrain mesh
	glActiveTexture (GL_TEXTURE0);
	glBindTexture (GL_TEXTURE_2D, m_TexTerrain);
	glBindVertexArray (m_TerrainVao);
	const TMat4 id = MatIdentity ();
	glUniformMatrix4fv (m_LitMVP, 1, GL_FALSE, vp.m);
	glUniformMatrix4fv (m_LitModel, 1, GL_FALSE, id.m);
	glUniform3f (m_LitTint, 1.0f, 1.0f, 1.0f);
	glDrawElements (GL_TRIANGLES, (GLsizei) m_TerrainIndexCount, GL_UNSIGNED_SHORT, 0);

	// 36 orbiting textured lit cubes above the terrain
	glBindTexture (GL_TEXTURE_2D, m_TexPattern);
	glBindVertexArray (m_CubeVao);
	for (int i = 0; i < 36; ++i)
	{
		const float fi  = (float) i;
		const float rad = 2.0f + 0.16f * fi;
		const float ang = t * (0.45f + 0.02f * (float) (i & 7)) + fi * 0.52f;
		const float ox  = cosf (ang) * rad;
		const float oz  = sinf (ang) * rad;
		const float oy  = TerrainHeight (ox, oz) - 0.65f + 0.35f * sinf (t * 2.2f + fi);

		const TMat4 rot = MatMul (MatRotateY (t * 1.2f + fi), MatRotateX (t * 0.9f + fi * 0.3f));
		const TMat4 model = MatMul (MatTranslate (ox, oy, oz),
					    MatMul (rot, MatScale (0.45f, 0.45f, 0.45f)));
		const TMat4 mvp = MatMul (vp, model);
		glUniformMatrix4fv (m_LitMVP, 1, GL_FALSE, mvp.m);
		glUniformMatrix4fv (m_LitModel, 1, GL_FALSE, model.m);
		glUniform3f (m_LitTint, 0.95f, 0.95f, 1.0f);
		glDrawElements (GL_TRIANGLES, 36, GL_UNSIGNED_SHORT, 0);
	}
}

// =========================================================================
// CV3DBenchStats
// =========================================================================

CV3DBenchStats::CV3DBenchStats (void)
{
	Reset ();
}

void CV3DBenchStats::Reset (void)
{
	m_Count      = 0U;
	m_Stored     = 0U;
	m_SumFrameUs = 0ULL;
	m_SumCpuUs   = 0ULL;
	m_SumGpuUs   = 0ULL;
}

void CV3DBenchStats::AddSample (uint32_t frameUs, uint32_t cpuUs, uint32_t gpuUs)
{
	++m_Count;
	m_SumFrameUs += frameUs;
	m_SumCpuUs   += cpuUs;
	m_SumGpuUs   += gpuUs;
	if (m_Stored < kMaxSamples)
	{
		m_Samples[m_Stored++] = frameUs;
	}
}

void CV3DBenchStats::Finalize (float durationSec, float tempC, TBenchSceneResult *pOut) const
{
	if (pOut == 0) { return; }
	memset (pOut, 0, sizeof (*pOut));
	pOut->frames      = m_Count;
	pOut->durationSec = durationSec;
	pOut->tempC       = tempC;

	if (m_Count == 0U || m_SumFrameUs == 0ULL)
	{
		return;
	}

	const double avgFrameUs = (double) m_SumFrameUs / (double) m_Count;
	pOut->avgFrameMs = (float) (avgFrameUs * 0.001);
	pOut->avgCpuMs   = (float) (((double) m_SumCpuUs / (double) m_Count) * 0.001);
	pOut->avgGpuMs   = (float) (((double) m_SumGpuUs / (double) m_Count) * 0.001);
	pOut->avgFps     = (durationSec > 0.001f)
				? ((float) m_Count / durationSec)
				: (float) (1000000.0 / avgFrameUs);

	if (m_Stored > 0U)
	{
		uint32_t sorted[kMaxSamples];
		memcpy (sorted, m_Samples, (size_t) m_Stored * sizeof (uint32_t));
		HeapSortU32 (sorted, m_Stored);
		uint32_t p99Idx = (m_Stored * 99U) / 100U;
		if (p99Idx >= m_Stored) { p99Idx = m_Stored - 1U; }
		const uint32_t p99Us = (sorted[p99Idx] > 0U) ? sorted[p99Idx] : 1U;
		pOut->low1PctFps = 1000000.0f / (float) p99Us;
	}
}

float CV3DBenchStats::ComputeCompositeScore (const TBenchSceneResult results[BENCH_SCENE_COUNT])
{
	double logSum = 0.0;
	int valid = 0;
	for (int i = 0; i < (int) BENCH_SCENE_COUNT; ++i)
	{
		if (results[i].avgFps > 0.01f)
		{
			logSum += log ((double) results[i].avgFps);
			++valid;
		}
	}
	if (valid == 0) { return 0.0f; }
	// Geometric mean of the 5 scene FPS x 10 (balanced across CPU, Vertex, Fill, ALU, Mixed)
	return (float) (exp (logSum / (double) valid) * 10.0);
}

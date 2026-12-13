//
// bench_core.h
//
// Portable 5-scene OpenGL ES 3.0 3D benchmark core for direct
// Bare-Metal (Circle V3D) vs Linux (Raspberry Pi OS / Mesa V3D) comparison.
//
// Zero platform dependencies: uses only standard <GLES3/gl3.h> and C/C++ stdlib.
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
#ifndef _v3d_bench_core_h
#define _v3d_bench_core_h

#include <GLES3/gl3.h>
#include <stdint.h>
#include <stddef.h>

enum TBenchSceneId
{
	BENCH_SCENE_DRAWCALLS = 0,	// 256 individual lit cube draws (CPU/driver overhead)
	BENCH_SCENE_HIGHPOLY  = 1,	// 65,536-tri procedural torus knot (vertex + binner)
	BENCH_SCENE_FILLRATE  = 2,	// 16x full-screen alpha-blended mipmapped quads (TMU/BW)
	BENCH_SCENE_FRAG_ALU  = 3,	// Multi-light procedural FBM shader (QPU ALU)
	BENCH_SCENE_GAME      = 4,	// Terrain + 36 orbiting cubes + 2 moving lights + sky
	BENCH_SCENE_COUNT     = 5
};

struct TBenchSceneInfo
{
	TBenchSceneId id;
	const char   *shortName;
	const char   *description;
	uint32_t      trianglesPerFrame;
	uint32_t      drawCallsPerFrame;
};

struct TBenchCamera
{
	float yaw;
	float pitch;
	float distScale;
};

struct TBenchSceneResult
{
	uint32_t frames;
	float    durationSec;
	float    avgFps;
	float    low1PctFps;
	float    avgFrameMs;
	float    avgCpuMs;
	float    avgGpuMs;
	float    tempC;
};

class CV3DBenchCore
{
public:
	CV3DBenchCore (void);
	~CV3DBenchCore (void);

	// Compiles all GLSL ES 3.00 programs and builds all procedural meshes & textures.
	// On error, writes diagnostic text into pErrBuf (if non-null) and returns false.
	bool Init (char *pErrBuf, size_t errBufSize);
	void Shutdown (void);

	// Renders one deterministic frame of the selected scene.
	// topExcludePx: height of opaque top HUD bar excluded via GL_SCISSOR_TEST (0 = full screen).
	void RenderScene (TBenchSceneId sceneId,
			  uint32_t width, uint32_t height,
			  uint32_t topExcludePx,
			  float timeSec,
			  const TBenchCamera *pCam = 0);

	static const TBenchSceneInfo &GetSceneInfo (TBenchSceneId id);
	uint64_t GetInitTimeMs (void) const { return m_InitCompileHint; }

private:
	bool BuildShaders (char *pErrBuf, size_t errBufSize);
	bool BuildCubeMesh (void);
	bool BuildTorusKnotMesh (void);
	bool BuildQuadMesh (void);
	bool BuildTerrainMesh (void);
	bool BuildTextures (void);

	void RenderDrawCalls (float aspect, float t, const TBenchCamera &cam);
	void RenderHighPoly  (float aspect, float t, const TBenchCamera &cam);
	void RenderFillrate  (float t);
	void RenderFragAlu   (uint32_t width, uint32_t height, float t);
	void RenderGameScene (float aspect, float t, const TBenchCamera &cam);

private:
	bool     m_bInitialized;
	uint64_t m_InitCompileHint;

	// Shader programs
	GLuint m_ProgLit;
	GLint  m_LitMVP;
	GLint  m_LitModel;
	GLint  m_LitLight0;
	GLint  m_LitLight1;
	GLint  m_LitCamPos;
	GLint  m_LitTint;
	GLint  m_LitUseTex;
	GLint  m_LitTex;

	GLuint m_ProgFill;
	GLint  m_FillTime;
	GLint  m_FillLayer;
	GLint  m_FillTex;

	GLuint m_ProgAlu;
	GLint  m_AluTime;
	GLint  m_AluRes;

	GLuint m_ProgSky;
	GLint  m_SkyTime;

	// Procedural geometry VAOs / VBOs / IBOs
	GLuint   m_CubeVao, m_CubeVbo, m_CubeIbo;
	GLuint   m_TorusVao, m_TorusVbo, m_TorusIbo;
	uint32_t m_TorusIndexCount;
	GLuint   m_QuadVao, m_QuadVbo;
	GLuint   m_TerrainVao, m_TerrainVbo, m_TerrainIbo;
	uint32_t m_TerrainIndexCount;

	// Procedural RGBA8 mipmapped textures
	GLuint m_TexPattern;
	GLuint m_TexTerrain;
};

// Lightweight per-scene benchmark accumulator (computes exact Avg FPS & 1% Low FPS)
class CV3DBenchStats
{
public:
	static constexpr uint32_t kMaxSamples = 4096U;

	CV3DBenchStats (void);

	void Reset (void);
	void AddSample (uint32_t frameUs, uint32_t cpuUs, uint32_t gpuUs);
	void Finalize (float durationSec, float tempC, TBenchSceneResult *pOut) const;

	static float ComputeCompositeScore (const TBenchSceneResult results[BENCH_SCENE_COUNT]);

private:
	uint32_t m_Count;
	uint32_t m_Stored;
	uint64_t m_SumFrameUs;
	uint64_t m_SumCpuUs;
	uint64_t m_SumGpuUs;
	uint32_t m_Samples[kMaxSamples];
};

#endif

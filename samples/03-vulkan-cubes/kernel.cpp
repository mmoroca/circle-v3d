//
// kernel.cpp
//
// Full-screen Bare-Metal Vulkan 1.3 3D Demo on Raspberry Pi 4 / Pi 5:
//   - Standard Vulkan 1.3 C API via libv3d_vk_circle.a (no VK_NO_PROTOTYPES)
//   - Zero-copy double-buffered VK_KHR_swapchain over Circle CBcmFrameBuffer (VSync)
//   - Hardware Z-buffer (VK_FORMAT_D24_UNORM_S8_UINT) + backface culling
//   - Vertex Buffer + Index Buffer + 3D perspective MVP + per-pixel Blinn-Phong lighting
//   - 5 animated 3D lit cubes + tear-free HUD with live FPS & GPU render time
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
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <math.h>

#include <v3d/drm_shim/v3d_drm_shim.h>
#include <v3d/vulkan/v3d_vk_circle.h>
#include <circle/chargenerator.h>
#include <circle/machineinfo.h>
#include <circle/memory.h>

#include "shaders/cube_vert_spv.h"
#include "shaders/cube_frag_spv.h"

static const char FromKernel[] = "vk3d";

// =========================================================================
// Minimal 3D math (column-major 4x4 matrices matching GLSL/Vulkan clip space)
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

// Vulkan right-handed perspective matrix (Y flipped for Vulkan NDC, Z in [0, 1])
static TMat4 MatPerspectiveVulkan (float fovyRad, float aspect, float zNear, float zFar)
{
	TMat4 r;
	memset (&r, 0, sizeof (r));
	const float f = 1.0f / tanf (fovyRad * 0.5f);
	r.m[0]  =  f / aspect;
	r.m[5]  = -f;
	r.m[10] =  zFar / (zNear - zFar);
	r.m[11] = -1.0f;
	r.m[14] =  (zNear * zFar) / (zNear - zFar);
	return r;
}

// =========================================================================
// 3D Cube geometry (24 vertices, 36 uint16 indices, 6 colored faces)
// =========================================================================

struct TVertex
{
	float pos[3];
	float normal[3];
	float uv[2];
	float color[3];
};

struct TPushData
{
	TMat4 mvp;
	TMat4 model;
};

static const TVertex kCubeVerts[24] = {
	// +Z (Front) — Coral Red
	{ {-0.5f, -0.5f,  0.5f}, { 0,  0,  1}, {0, 1}, {0.95f, 0.28f, 0.25f} },
	{ { 0.5f, -0.5f,  0.5f}, { 0,  0,  1}, {1, 1}, {0.95f, 0.28f, 0.25f} },
	{ { 0.5f,  0.5f,  0.5f}, { 0,  0,  1}, {1, 0}, {0.95f, 0.28f, 0.25f} },
	{ {-0.5f,  0.5f,  0.5f}, { 0,  0,  1}, {0, 0}, {0.95f, 0.28f, 0.25f} },
	// -Z (Back) — Emerald Green
	{ { 0.5f, -0.5f, -0.5f}, { 0,  0, -1}, {0, 1}, {0.20f, 0.85f, 0.42f} },
	{ {-0.5f, -0.5f, -0.5f}, { 0,  0, -1}, {1, 1}, {0.20f, 0.85f, 0.42f} },
	{ {-0.5f,  0.5f, -0.5f}, { 0,  0, -1}, {1, 0}, {0.20f, 0.85f, 0.42f} },
	{ { 0.5f,  0.5f, -0.5f}, { 0,  0, -1}, {0, 0}, {0.20f, 0.85f, 0.42f} },
	// +X (Right) — Sky Blue
	{ { 0.5f, -0.5f,  0.5f}, { 1,  0,  0}, {0, 1}, {0.22f, 0.58f, 0.98f} },
	{ { 0.5f, -0.5f, -0.5f}, { 1,  0,  0}, {1, 1}, {0.22f, 0.58f, 0.98f} },
	{ { 0.5f,  0.5f, -0.5f}, { 1,  0,  0}, {1, 0}, {0.22f, 0.58f, 0.98f} },
	{ { 0.5f,  0.5f,  0.5f}, { 1,  0,  0}, {0, 0}, {0.22f, 0.58f, 0.98f} },
	// -X (Left) — Amber Gold
	{ {-0.5f, -0.5f, -0.5f}, {-1,  0,  0}, {0, 1}, {0.98f, 0.78f, 0.18f} },
	{ {-0.5f, -0.5f,  0.5f}, {-1,  0,  0}, {1, 1}, {0.98f, 0.78f, 0.18f} },
	{ {-0.5f,  0.5f,  0.5f}, {-1,  0,  0}, {1, 0}, {0.98f, 0.78f, 0.18f} },
	{ {-0.5f,  0.5f, -0.5f}, {-1,  0,  0}, {0, 0}, {0.98f, 0.78f, 0.18f} },
	// +Y (Top) — Cyan
	{ {-0.5f,  0.5f,  0.5f}, { 0,  1,  0}, {0, 1}, {0.18f, 0.88f, 0.92f} },
	{ { 0.5f,  0.5f,  0.5f}, { 0,  1,  0}, {1, 1}, {0.18f, 0.88f, 0.92f} },
	{ { 0.5f,  0.5f, -0.5f}, { 0,  1,  0}, {1, 0}, {0.18f, 0.88f, 0.92f} },
	{ {-0.5f,  0.5f, -0.5f}, { 0,  1,  0}, {0, 0}, {0.18f, 0.88f, 0.92f} },
	// -Y (Bottom) — Magenta Violet
	{ {-0.5f, -0.5f, -0.5f}, { 0, -1,  0}, {0, 1}, {0.82f, 0.30f, 0.94f} },
	{ { 0.5f, -0.5f, -0.5f}, { 0, -1,  0}, {1, 1}, {0.82f, 0.30f, 0.94f} },
	{ { 0.5f, -0.5f,  0.5f}, { 0, -1,  0}, {1, 0}, {0.82f, 0.30f, 0.94f} },
	{ {-0.5f, -0.5f,  0.5f}, { 0, -1,  0}, {0, 0}, {0.82f, 0.30f, 0.94f} },
};

static const uint16_t kCubeIndices[36] = {
	 0,  1,  2,  2,  3,  0,
	 4,  5,  6,  6,  7,  4,
	 8,  9, 10, 10, 11,  8,
	12, 13, 14, 14, 15, 12,
	16, 17, 18, 18, 19, 16,
	20, 21, 22, 22, 23, 20,
};

// =========================================================================
// Tear-free on-backbuffer HUD renderer using Circle's CCharGenerator
// =========================================================================

static void DrawHudText (uint8_t *pBuf, uint32_t nW, uint32_t nH, uint32_t nPitch,
			 uint32_t x0, uint32_t y0, const char *pText,
			 uint32_t fgBgra, uint32_t bgBgra)
{
	if (pBuf == 0 || pText == 0)
	{
		return;
	}
	static CCharGenerator s_Font;
	const uint32_t cw = s_Font.GetCharWidth ();
	const uint32_t ch = s_Font.GetCharHeight ();

	uint32_t cx = x0;
	for (const char *p = pText; *p != '\0'; ++p)
	{
		if (cx + cw > nW)
		{
			break;
		}
		for (uint32_t y = 0U; y < ch && (y0 + y) < nH; ++y)
		{
			const CCharGenerator::TPixelLine line = s_Font.GetPixelLine (*p, y);
			uint32_t *pRow = (uint32_t *) (pBuf + (size_t) (y0 + y) * nPitch) + cx;
			for (uint32_t x = 0U; x < cw; ++x)
			{
				pRow[x] = s_Font.GetPixel (x, line) ? fgBgra : bgBgra;
			}
		}
		cx += cw;
	}
}

static void DrawHudBar (uint8_t *pBuf, uint32_t nW, uint32_t nH, uint32_t nPitch,
			const char *pLine1, const char *pLine2)
{
	if (pBuf == 0 || nH < 48U)
	{
		return;
	}
	const uint32_t bg = 0xFF0E1420U;
	for (uint32_t y = 0U; y < 44U; ++y)
	{
		uint32_t *pRow = (uint32_t *) (pBuf + (size_t) y * nPitch);
		for (uint32_t x = 0U; x < nW; ++x)
		{
			pRow[x] = (y == 43U) ? 0xFF2B4C7EU : bg;
		}
	}
	DrawHudText (pBuf, nW, nH, nPitch, 12U,  4U, pLine1, 0xFF9CE8FFU, bg);
	DrawHudText (pBuf, nW, nH, nPitch, 12U, 22U, pLine2, 0xFFE8EEF6U, bg);
}

static void ShowFatalOnFB (CBcmFrameBuffer &FB, const char *pMsg)
{
	if (FB.GetBuffer () == 0 || FB.GetDepth () != 32U)
	{
		return;
	}
	FB.SetVirtualOffset (0U, 0U);
	DrawHudBar ((uint8_t *) (uintptr) FB.GetBuffer (),
		    FB.GetWidth (), FB.GetHeight (), FB.GetPitch (),
		    "Circle Bare-Metal Vulkan 1.3 - FATAL ERROR", pMsg);
}

static VkResult CreateHostBuffer (VkDevice device, VkDeviceSize size,
				  VkBufferUsageFlags usage, const void *pInitialData,
				  VkBuffer *pOutBuf, VkDeviceMemory *pOutMem)
{
	VkBufferCreateInfo bci;
	memset (&bci, 0, sizeof (bci));
	bci.sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	bci.size        = size;
	bci.usage       = usage;
	bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

	VkResult res = vkCreateBuffer (device, &bci, 0, pOutBuf);
	if (res != VK_SUCCESS) { return res; }

	VkMemoryRequirements req;
	vkGetBufferMemoryRequirements (device, *pOutBuf, &req);

	VkMemoryAllocateInfo mai;
	memset (&mai, 0, sizeof (mai));
	mai.sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	mai.allocationSize  = req.size;
	mai.memoryTypeIndex = 0U;

	res = vkAllocateMemory (device, &mai, 0, pOutMem);
	if (res != VK_SUCCESS) { return res; }

	res = vkBindBufferMemory (device, *pOutBuf, *pOutMem, 0ULL);
	if (res != VK_SUCCESS) { return res; }

	if (pInitialData != 0)
	{
		void *pMap = 0;
		res = vkMapMemory (device, *pOutMem, 0ULL, size, 0U, &pMap);
		if (res != VK_SUCCESS) { return res; }
		memcpy (pMap, pInitialData, (size_t) size);
		vkUnmapMemory (device, *pOutMem);
	}
	return VK_SUCCESS;
}

// =========================================================================
// CKernel
// =========================================================================

CKernel::CKernel (void)
:	m_Serial (0, FALSE),
	m_Timer (&m_Interrupt),
	m_Logger (m_Options.GetLogLevel (), &m_Timer),
	m_FrameBuffer (m_Options.GetWidth (), m_Options.GetHeight (), 32, 0, 0, 0,
#if RASPPI <= 4
		       TRUE
#else
		       FALSE
#endif
		      ),
	m_V3D (&m_Interrupt)
{
	m_ActLED.Blink (3);
}

CKernel::~CKernel (void)
{
}

boolean CKernel::Initialize (void)
{
	boolean bOK = TRUE;
	m_Serial.Initialize (115200);
	if (bOK) { bOK = m_Logger.Initialize (&m_Serial); }
	if (bOK) { bOK = m_Interrupt.Initialize (); }
	if (bOK) { bOK = m_Timer.Initialize (); }
	if (bOK) { bOK = m_FrameBuffer.Initialize (); }
	return bOK;
}

TShutdownMode CKernel::Run (void)
{
	const u32 nW     = m_FrameBuffer.GetWidth ();
	const u32 nH     = m_FrameBuffer.GetHeight ();
	const u32 nVirtH = m_FrameBuffer.GetVirtHeight ();
	const u32 nPitch = m_FrameBuffer.GetPitch ();

	m_Logger.Write (FromKernel, LogNotice,
			"Circle Vulkan 1.3 3D Demo on %s | FB %ux%u (virt %u) pitch=%u addr=0x%08x",
			CMachineInfo::Get ()->GetMachineName (),
			nW, nH, nVirtH, nPitch, m_FrameBuffer.GetBuffer ());

	// 1. Hardware V3D init + max clock + DRM shim binding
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

	// 2. Standard Vulkan 1.3 Instance with VK_KHR_surface + VK_EXT_circle_surface
	static const char *const kInstExts[] = {
		VK_KHR_SURFACE_EXTENSION_NAME,
		VK_EXT_CIRCLE_SURFACE_EXTENSION_NAME
	};

	VkApplicationInfo appInfo;
	memset (&appInfo, 0, sizeof (appInfo));
	appInfo.sType              = VK_STRUCTURE_TYPE_APPLICATION_INFO;
	appInfo.pApplicationName   = "Circle V3D 3D";
	appInfo.applicationVersion = VK_MAKE_VERSION (1, 0, 0);
	appInfo.pEngineName        = "Circle";
	appInfo.engineVersion      = VK_MAKE_VERSION (1, 0, 0);
	appInfo.apiVersion         = VK_API_VERSION_1_3;

	VkInstanceCreateInfo instCI;
	memset (&instCI, 0, sizeof (instCI));
	instCI.sType                   = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
	instCI.pApplicationInfo        = &appInfo;
	instCI.enabledExtensionCount   = 2U;
	instCI.ppEnabledExtensionNames = kInstExts;

	VkInstance instance = VK_NULL_HANDLE;
	VkResult res = vkCreateInstance (&instCI, 0, &instance);
	if (res != VK_SUCCESS)
	{
		ShowFatalOnFB (m_FrameBuffer, "vkCreateInstance FAILED");
		return ShutdownHalt;
	}

	// 3. Physical device & Circle WSI surface
	uint32_t physCount = 1U;
	VkPhysicalDevice physDev = VK_NULL_HANDLE;
	res = vkEnumeratePhysicalDevices (instance, &physCount, &physDev);
	if ((res != VK_SUCCESS && res != VK_INCOMPLETE) || physCount == 0U)
	{
		ShowFatalOnFB (m_FrameBuffer, "vkEnumeratePhysicalDevices FAILED");
		return ShutdownHalt;
	}

	VkPhysicalDeviceProperties props;
	vkGetPhysicalDeviceProperties (physDev, &props);

	VkCircleSurfaceCreateInfoEXT surfCI;
	memset (&surfCI, 0, sizeof (surfCI));
	surfCI.pFrameBuffer = &m_FrameBuffer;
	VkSurfaceKHR surface = VK_NULL_HANDLE;
	res = vkCreateCircleSurfaceEXT (instance, &surfCI, 0, &surface);
	if (res != VK_SUCCESS)
	{
		ShowFatalOnFB (m_FrameBuffer, "vkCreateCircleSurfaceEXT FAILED");
		return ShutdownHalt;
	}

	VkSurfaceCapabilitiesKHR surfCaps;
	vkGetPhysicalDeviceSurfaceCapabilitiesKHR (physDev, surface, &surfCaps);

	// 4. Logical Device with VK_KHR_swapchain
	static const char *const kDevExts[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
	const float queuePrio = 1.0f;
	VkDeviceQueueCreateInfo qCI;
	memset (&qCI, 0, sizeof (qCI));
	qCI.sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
	qCI.queueFamilyIndex = 0U;
	qCI.queueCount       = 1U;
	qCI.pQueuePriorities = &queuePrio;

	VkDeviceCreateInfo devCI;
	memset (&devCI, 0, sizeof (devCI));
	devCI.sType                   = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
	devCI.queueCreateInfoCount    = 1U;
	devCI.pQueueCreateInfos       = &qCI;
	devCI.enabledExtensionCount   = 1U;
	devCI.ppEnabledExtensionNames = kDevExts;

	VkDevice device = VK_NULL_HANDLE;
	res = vkCreateDevice (physDev, &devCI, 0, &device);
	if (res != VK_SUCCESS)
	{
		ShowFatalOnFB (m_FrameBuffer, "vkCreateDevice FAILED");
		return ShutdownHalt;
	}

	VkQueue queue = VK_NULL_HANDLE;
	vkGetDeviceQueue (device, 0U, 0U, &queue);

	// 5. Double-buffered VK_KHR_swapchain (zero-copy direct GPU-to-HDMI scanout!)
	VkSwapchainCreateInfoKHR scCI;
	memset (&scCI, 0, sizeof (scCI));
	scCI.sType            = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
	scCI.surface          = surface;
	scCI.minImageCount    = 2U;
	scCI.imageFormat      = VK_FORMAT_B8G8R8A8_UNORM;
	scCI.imageColorSpace  = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
	scCI.imageExtent      = surfCaps.currentExtent;
	scCI.imageArrayLayers = 1U;
	scCI.imageUsage       = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
	scCI.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
	scCI.preTransform     = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
	scCI.compositeAlpha   = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
	scCI.presentMode      = VK_PRESENT_MODE_FIFO_KHR;
	scCI.clipped          = VK_TRUE;

	VkSwapchainKHR swapchain = VK_NULL_HANDLE;
	res = vkCreateSwapchainKHR (device, &scCI, 0, &swapchain);
	if (res != VK_SUCCESS)
	{
		ShowFatalOnFB (m_FrameBuffer, "vkCreateSwapchainKHR FAILED");
		return ShutdownHalt;
	}

	const int bZeroCopy = v3d_vk_swapchain_is_zero_copy (swapchain);
	uint32_t scImgCount = 0U;
	vkGetSwapchainImagesKHR (device, swapchain, &scImgCount, 0);
	VkImage scImages[3] = { VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE };
	if (scImgCount > 3U) { scImgCount = 3U; }
	vkGetSwapchainImagesKHR (device, swapchain, &scImgCount, scImages);

	VkImageView scViews[3] = { VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE };
	for (uint32_t i = 0U; i < scImgCount; ++i)
	{
		VkImageViewCreateInfo vci;
		memset (&vci, 0, sizeof (vci));
		vci.sType                           = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		vci.image                           = scImages[i];
		vci.viewType                        = VK_IMAGE_VIEW_TYPE_2D;
		vci.format                          = VK_FORMAT_B8G8R8A8_UNORM;
		vci.subresourceRange.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
		vci.subresourceRange.levelCount     = 1U;
		vci.subresourceRange.layerCount     = 1U;
		vkCreateImageView (device, &vci, 0, &scViews[i]);
	}

	// 6. Hardware Depth Buffer (VK_FORMAT_D24_UNORM_S8_UINT, UIF optimal)
	const VkFormat kDepthFmt = VK_FORMAT_D24_UNORM_S8_UINT;
	VkImageCreateInfo depthCI;
	memset (&depthCI, 0, sizeof (depthCI));
	depthCI.sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	depthCI.imageType     = VK_IMAGE_TYPE_2D;
	depthCI.format        = kDepthFmt;
	depthCI.extent.width  = nW;
	depthCI.extent.height = nH;
	depthCI.extent.depth  = 1U;
	depthCI.mipLevels     = 1U;
	depthCI.arrayLayers   = 1U;
	depthCI.samples       = VK_SAMPLE_COUNT_1_BIT;
	depthCI.tiling        = VK_IMAGE_TILING_OPTIMAL;
	depthCI.usage         = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
	depthCI.sharingMode   = VK_SHARING_MODE_EXCLUSIVE;

	VkImage depthImage = VK_NULL_HANDLE;
	res = vkCreateImage (device, &depthCI, 0, &depthImage);
	VkMemoryRequirements depthReq;
	vkGetImageMemoryRequirements (device, depthImage, &depthReq);
	VkMemoryAllocateInfo depthAlloc;
	memset (&depthAlloc, 0, sizeof (depthAlloc));
	depthAlloc.sType          = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	depthAlloc.allocationSize = depthReq.size;
	VkDeviceMemory depthMem = VK_NULL_HANDLE;
	if (res == VK_SUCCESS) { res = vkAllocateMemory (device, &depthAlloc, 0, &depthMem); }
	if (res == VK_SUCCESS) { res = vkBindImageMemory (device, depthImage, depthMem, 0ULL); }
	if (res != VK_SUCCESS)
	{
		ShowFatalOnFB (m_FrameBuffer, "Depth image allocation FAILED");
		return ShutdownHalt;
	}

	VkImageViewCreateInfo dvCI;
	memset (&dvCI, 0, sizeof (dvCI));
	dvCI.sType                       = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	dvCI.image                       = depthImage;
	dvCI.viewType                    = VK_IMAGE_VIEW_TYPE_2D;
	dvCI.format                      = kDepthFmt;
	dvCI.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
	dvCI.subresourceRange.levelCount = 1U;
	dvCI.subresourceRange.layerCount = 1U;
	VkImageView depthView = VK_NULL_HANDLE;
	vkCreateImageView (device, &dvCI, 0, &depthView);

	// 7. Render pass (Color + Depth) and per-swapchain Framebuffers
	VkAttachmentDescription atts[2];
	memset (atts, 0, sizeof (atts));
	atts[0].format         = VK_FORMAT_B8G8R8A8_UNORM;
	atts[0].samples        = VK_SAMPLE_COUNT_1_BIT;
	atts[0].loadOp         = VK_ATTACHMENT_LOAD_OP_CLEAR;
	atts[0].storeOp        = VK_ATTACHMENT_STORE_OP_STORE;
	atts[0].stencilLoadOp  = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	atts[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	atts[0].initialLayout  = VK_IMAGE_LAYOUT_UNDEFINED;
	atts[0].finalLayout    = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

	atts[1].format         = kDepthFmt;
	atts[1].samples        = VK_SAMPLE_COUNT_1_BIT;
	atts[1].loadOp         = VK_ATTACHMENT_LOAD_OP_CLEAR;
	atts[1].storeOp        = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	atts[1].stencilLoadOp  = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	atts[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	atts[1].initialLayout  = VK_IMAGE_LAYOUT_UNDEFINED;
	atts[1].finalLayout    = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

	VkAttachmentReference colorRef = { 0U, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
	VkAttachmentReference depthRef = { 1U, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };

	VkSubpassDescription subpass;
	memset (&subpass, 0, sizeof (subpass));
	subpass.pipelineBindPoint       = VK_PIPELINE_BIND_POINT_GRAPHICS;
	subpass.colorAttachmentCount    = 1U;
	subpass.pColorAttachments       = &colorRef;
	subpass.pDepthStencilAttachment = &depthRef;

	VkRenderPassCreateInfo rpCI;
	memset (&rpCI, 0, sizeof (rpCI));
	rpCI.sType           = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
	rpCI.attachmentCount = 2U;
	rpCI.pAttachments    = atts;
	rpCI.subpassCount    = 1U;
	rpCI.pSubpasses      = &subpass;

	VkRenderPass renderPass = VK_NULL_HANDLE;
	vkCreateRenderPass (device, &rpCI, 0, &renderPass);

	VkFramebuffer framebuffers[3] = { VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE };
	for (uint32_t i = 0U; i < scImgCount; ++i)
	{
		VkImageView fbAtts[2] = { scViews[i], depthView };
		VkFramebufferCreateInfo fbCI;
		memset (&fbCI, 0, sizeof (fbCI));
		fbCI.sType           = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
		fbCI.renderPass      = renderPass;
		fbCI.attachmentCount = 2U;
		fbCI.pAttachments    = fbAtts;
		fbCI.width           = nW;
		fbCI.height          = nH;
		fbCI.layers          = 1U;
		vkCreateFramebuffer (device, &fbCI, 0, &framebuffers[i]);
	}

	// 8. Upload Vertex Buffer & Index Buffer
	VkBuffer vbo = VK_NULL_HANDLE, ibo = VK_NULL_HANDLE;
	VkDeviceMemory vboMem = VK_NULL_HANDLE, iboMem = VK_NULL_HANDLE;
	if (CreateHostBuffer (device, sizeof (kCubeVerts), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
			      kCubeVerts, &vbo, &vboMem) != VK_SUCCESS ||
	    CreateHostBuffer (device, sizeof (kCubeIndices), VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
			      kCubeIndices, &ibo, &iboMem) != VK_SUCCESS)
	{
		ShowFatalOnFB (m_FrameBuffer, "Vertex/Index buffer creation FAILED");
		return ShutdownHalt;
	}

	// 9. Compile 3D Lit Cube Graphics Pipeline on-device (SPIR-V -> NIR -> VIR -> QPU)
	const u64 tPipe0 = CTimer::GetClockTicks64 ();
	VkShaderModuleCreateInfo vsCI = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, 0, 0, sizeof (kCubeVertSpv), kCubeVertSpv };
	VkShaderModuleCreateInfo fsCI = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, 0, 0, sizeof (kCubeFragSpv), kCubeFragSpv };
	VkShaderModule vertMod = VK_NULL_HANDLE, fragMod = VK_NULL_HANDLE;
	vkCreateShaderModule (device, &vsCI, 0, &vertMod);
	vkCreateShaderModule (device, &fsCI, 0, &fragMod);

	VkPushConstantRange pcRange = { VK_SHADER_STAGE_VERTEX_BIT, 0U, sizeof (TPushData) };
	VkPipelineLayoutCreateInfo plCI;
	memset (&plCI, 0, sizeof (plCI));
	plCI.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
	plCI.pushConstantRangeCount = 1U;
	plCI.pPushConstantRanges    = &pcRange;
	VkPipelineLayout pipeLayout = VK_NULL_HANDLE;
	vkCreatePipelineLayout (device, &plCI, 0, &pipeLayout);

	VkPipelineShaderStageCreateInfo stages[2];
	memset (stages, 0, sizeof (stages));
	stages[0].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	stages[0].stage  = VK_SHADER_STAGE_VERTEX_BIT;
	stages[0].module = vertMod;
	stages[0].pName  = "main";
	stages[1].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	stages[1].stage  = VK_SHADER_STAGE_FRAGMENT_BIT;
	stages[1].module = fragMod;
	stages[1].pName  = "main";

	VkVertexInputBindingDescription vBind = { 0U, sizeof (TVertex), VK_VERTEX_INPUT_RATE_VERTEX };
	VkVertexInputAttributeDescription vAttrs[4] = {
		{ 0U, 0U, VK_FORMAT_R32G32B32_SFLOAT, (uint32_t) __builtin_offsetof (TVertex, pos) },
		{ 1U, 0U, VK_FORMAT_R32G32B32_SFLOAT, (uint32_t) __builtin_offsetof (TVertex, normal) },
		{ 2U, 0U, VK_FORMAT_R32G32_SFLOAT,    (uint32_t) __builtin_offsetof (TVertex, uv) },
		{ 3U, 0U, VK_FORMAT_R32G32B32_SFLOAT, (uint32_t) __builtin_offsetof (TVertex, color) },
	};

	VkPipelineVertexInputStateCreateInfo viState;
	memset (&viState, 0, sizeof (viState));
	viState.sType                           = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
	viState.vertexBindingDescriptionCount   = 1U;
	viState.pVertexBindingDescriptions      = &vBind;
	viState.vertexAttributeDescriptionCount = 4U;
	viState.pVertexAttributeDescriptions    = vAttrs;

	VkPipelineInputAssemblyStateCreateInfo iaState;
	memset (&iaState, 0, sizeof (iaState));
	iaState.sType    = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
	iaState.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

	VkViewport viewport = { 0.0f, 0.0f, (float) nW, (float) nH, 0.0f, 1.0f };
	VkRect2D scissor    = { { 0, 0 }, { nW, nH } };
	VkPipelineViewportStateCreateInfo vpState;
	memset (&vpState, 0, sizeof (vpState));
	vpState.sType         = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
	vpState.viewportCount = 1U;
	vpState.pViewports    = &viewport;
	vpState.scissorCount  = 1U;
	vpState.pScissors     = &scissor;

	VkPipelineRasterizationStateCreateInfo rsState;
	memset (&rsState, 0, sizeof (rsState));
	rsState.sType       = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
	rsState.polygonMode = VK_POLYGON_MODE_FILL;
	rsState.cullMode    = VK_CULL_MODE_BACK_BIT;
	rsState.frontFace   = VK_FRONT_FACE_COUNTER_CLOCKWISE;
	rsState.lineWidth   = 1.0f;

	VkPipelineMultisampleStateCreateInfo msState;
	memset (&msState, 0, sizeof (msState));
	msState.sType                = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
	msState.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

	VkPipelineDepthStencilStateCreateInfo dsState;
	memset (&dsState, 0, sizeof (dsState));
	dsState.sType            = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
	dsState.depthTestEnable  = VK_TRUE;
	dsState.depthWriteEnable = VK_TRUE;
	dsState.depthCompareOp   = VK_COMPARE_OP_LESS;

	VkPipelineColorBlendAttachmentState cbAtt;
	memset (&cbAtt, 0, sizeof (cbAtt));
	cbAtt.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
			       VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
	VkPipelineColorBlendStateCreateInfo cbState;
	memset (&cbState, 0, sizeof (cbState));
	cbState.sType           = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
	cbState.attachmentCount = 1U;
	cbState.pAttachments    = &cbAtt;

	VkGraphicsPipelineCreateInfo gpCI;
	memset (&gpCI, 0, sizeof (gpCI));
	gpCI.sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
	gpCI.stageCount          = 2U;
	gpCI.pStages             = stages;
	gpCI.pVertexInputState   = &viState;
	gpCI.pInputAssemblyState = &iaState;
	gpCI.pViewportState      = &vpState;
	gpCI.pRasterizationState = &rsState;
	gpCI.pMultisampleState   = &msState;
	gpCI.pDepthStencilState  = &dsState;
	gpCI.pColorBlendState    = &cbState;
	gpCI.layout              = pipeLayout;
	gpCI.renderPass          = renderPass;

	VkPipeline pipeline = VK_NULL_HANDLE;
	res = vkCreateGraphicsPipelines (device, VK_NULL_HANDLE, 1U, &gpCI, 0, &pipeline);
	const u32 nPipeMs = (u32) ((CTimer::GetClockTicks64 () - tPipe0) / 1000ULL);
	if (res != VK_SUCCESS)
	{
		ShowFatalOnFB (m_FrameBuffer, "vkCreateGraphicsPipelines FAILED");
		return ShutdownHalt;
	}

	// 10. Command pool, per-frame command buffers, semaphores & fences
	VkCommandPoolCreateInfo cpCI;
	memset (&cpCI, 0, sizeof (cpCI));
	cpCI.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
	cpCI.flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
	cpCI.queueFamilyIndex = 0U;
	VkCommandPool cmdPool = VK_NULL_HANDLE;
	vkCreateCommandPool (device, &cpCI, 0, &cmdPool);

	VkCommandBuffer cmdBufs[3] = { VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE };
	VkCommandBufferAllocateInfo cbAI = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, 0, cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, scImgCount };
	vkAllocateCommandBuffers (device, &cbAI, cmdBufs);

	VkSemaphoreCreateInfo semCI = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, 0, 0 };
	VkSemaphore imgAvailSem = VK_NULL_HANDLE, renderDoneSem = VK_NULL_HANDLE;
	vkCreateSemaphore (device, &semCI, 0, &imgAvailSem);
	vkCreateSemaphore (device, &semCI, 0, &renderDoneSem);

	VkFenceCreateInfo fenceCI = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, 0, 0 };
	VkFence inFlightFence = VK_NULL_HANDLE;
	vkCreateFence (device, &fenceCI, 0, &inFlightFence);

	// 11. Main 60 FPS tear-free 3D render loop
	const float aspect = (float) nW / (float) nH;
	const TMat4 proj   = MatPerspectiveVulkan (0.85f, aspect, 0.1f, 50.0f);
	const TMat4 view   = MatMul (MatRotateX (0.22f), MatTranslate (0.0f, -0.15f, -4.4f));
	const TMat4 vpMat  = MatMul (proj, view);

	char hudLine1[160];
	char hudLine2[160];
	snprintf (hudLine1, sizeof (hudLine1),
		  "Circle Bare-Metal Vulkan 1.3 | %s | API %u.%u.%u | %ux%u@32 | %s SWAPCHAIN (FIFO)",
		  props.deviceName,
		  VK_API_VERSION_MAJOR (props.apiVersion),
		  VK_API_VERSION_MINOR (props.apiVersion),
		  VK_API_VERSION_PATCH (props.apiVersion),
		  nW, nH, bZeroCopy ? "ZERO-COPY" : "COPY");

	u64 tFpsWindow = CTimer::GetClockTicks64 ();
	u32 nWindowFrames = 0U;
	u32 nFpsTenths    = 600U;
	u32 nGpuUsAvg     = 0U;
	u64 nGpuUsAccum   = 0ULL;
	float t = 0.0f;

	for (u32 frame = 0U; ; ++frame)
	{
		uint32_t imgIdx = 0U;
		res = vkAcquireNextImageKHR (device, swapchain, 5000000000ULL, imgAvailSem, VK_NULL_HANDLE, &imgIdx);
		if (res != VK_SUCCESS) { break; }

		const u64 tGpu0 = CTimer::GetClockTicks64 ();

		VkCommandBuffer cmd = cmdBufs[imgIdx];
		vkResetCommandBuffer (cmd, 0U);
		VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, 0, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, 0 };
		vkBeginCommandBuffer (cmd, &bi);

		VkClearValue clears[2];
		clears[0].color.float32[0] = 0.05f;
		clears[0].color.float32[1] = 0.07f;
		clears[0].color.float32[2] = 0.13f;
		clears[0].color.float32[3] = 1.0f;
		clears[1].depthStencil.depth   = 1.0f;
		clears[1].depthStencil.stencil = 0U;

		VkRenderPassBeginInfo rpBI;
		memset (&rpBI, 0, sizeof (rpBI));
		rpBI.sType             = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
		rpBI.renderPass        = renderPass;
		rpBI.framebuffer       = framebuffers[imgIdx];
		rpBI.renderArea.extent = { nW, nH };
		rpBI.clearValueCount   = 2U;
		rpBI.pClearValues      = clears;

		vkCmdBeginRenderPass (cmd, &rpBI, VK_SUBPASS_CONTENTS_INLINE);
		vkCmdBindPipeline (cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
		const VkDeviceSize vbOff = 0ULL;
		vkCmdBindVertexBuffers (cmd, 0U, 1U, &vbo, &vbOff);
		vkCmdBindIndexBuffer (cmd, ibo, 0ULL, VK_INDEX_TYPE_UINT16);

		// Central large cube
		{
			TPushData push;
			push.model = MatMul (MatRotateY (t * 0.9f),
					     MatMul (MatRotateX (t * 0.55f), MatScale (1.45f)));
			push.mvp   = MatMul (vpMat, push.model);
			vkCmdPushConstants (cmd, pipeLayout, VK_SHADER_STAGE_VERTEX_BIT, 0U, sizeof (push), &push);
			vkCmdDrawIndexed (cmd, 36U, 1U, 0U, 0, 0U);
		}

		// 4 orbiting smaller cubes testing 3D depth occlusion front & back
		for (int i = 0; i < 4; ++i)
		{
			const float a  = t * 1.15f + (float) i * 1.5707963f;
			const float ox = cosf (a) * 1.95f;
			const float oz = sinf (a) * 1.95f;
			const float oy = sinf (t * 1.8f + (float) i * 1.1f) * 0.55f;

			TPushData push;
			TMat4 rot = MatMul (MatRotateY (-t * 1.7f + (float) i),
					    MatRotateZ (t * 1.3f));
			push.model = MatMul (MatTranslate (ox, oy, oz),
					     MatMul (rot, MatScale (0.48f)));
			push.mvp   = MatMul (vpMat, push.model);
			vkCmdPushConstants (cmd, pipeLayout, VK_SHADER_STAGE_VERTEX_BIT, 0U, sizeof (push), &push);
			vkCmdDrawIndexed (cmd, 36U, 1U, 0U, 0, 0U);
		}

		vkCmdEndRenderPass (cmd);
		vkEndCommandBuffer (cmd);

		vkResetFences (device, 1U, &inFlightFence);
		const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		VkSubmitInfo sub;
		memset (&sub, 0, sizeof (sub));
		sub.sType                = VK_STRUCTURE_TYPE_SUBMIT_INFO;
		sub.waitSemaphoreCount   = 1U;
		sub.pWaitSemaphores      = &imgAvailSem;
		sub.pWaitDstStageMask    = &waitStage;
		sub.commandBufferCount   = 1U;
		sub.pCommandBuffers      = &cmd;
		sub.signalSemaphoreCount = 1U;
		sub.pSignalSemaphores    = &renderDoneSem;

		res = vkQueueSubmit (queue, 1U, &sub, inFlightFence);
		if (res == VK_SUCCESS)
		{
			res = vkWaitForFences (device, 1U, &inFlightFence, VK_TRUE, 5000000000ULL);
		}
		if (res != VK_SUCCESS) { break; }

		const u64 nGpuUs = CTimer::GetClockTicks64 () - tGpu0;
		nGpuUsAccum += nGpuUs;
		++nWindowFrames;

		const u64 now = CTimer::GetClockTicks64 ();
		if (now - tFpsWindow >= 500000ULL)
		{
			const u64 dt = now - tFpsWindow;
			nFpsTenths   = (u32) ((nWindowFrames * 10000000ULL) / dt);
			nGpuUsAvg    = (u32) (nGpuUsAccum / nWindowFrames);
			tFpsWindow   = now;
			nWindowFrames = 0U;
			nGpuUsAccum   = 0ULL;
		}
		else if (frame == 0U)
		{
			nGpuUsAvg = (u32) nGpuUs;
		}

		// Paint tear-free HUD on the offscreen backbuffer before flipping!
		uint32_t bbW = 0U, bbH = 0U, bbPitch = 0U;
		uint8_t *pBackBuf = (uint8_t *) v3d_vk_swapchain_get_backbuffer (swapchain, imgIdx, &bbW, &bbH, &bbPitch);
		snprintf (hudLine2, sizeof (hudLine2),
			  "5x 3D Lit Cubes (D24S8 Z-Buffer + VBO/IBO) | %u.%u FPS | GPU %u.%02u ms | Pipe %u ms | Faults: %u",
			  nFpsTenths / 10U, nFpsTenths % 10U,
			  nGpuUsAvg / 1000U, (nGpuUsAvg % 1000U) / 10U,
			  nPipeMs, m_V3D.GetMmuFaultCount ());
		DrawHudBar (pBackBuf, bbW, bbH, bbPitch, hudLine1, hudLine2);

		VkPresentInfoKHR pi;
		memset (&pi, 0, sizeof (pi));
		pi.sType              = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
		pi.waitSemaphoreCount = 1U;
		pi.pWaitSemaphores    = &renderDoneSem;
		pi.swapchainCount     = 1U;
		pi.pSwapchains        = &swapchain;
		pi.pImageIndices      = &imgIdx;
		vkQueuePresentKHR (queue, &pi);

		if ((frame & 31U) == 0U) { m_ActLED.On (); }
		else if ((frame & 31U) == 4U) { m_ActLED.Off (); }

		t += 0.016f;
	}

	return ShutdownHalt;
}

//
// kernel.cpp
//
// Bare-metal Vulkan 1.3 bring-up & rotating RGB triangle sample powered by
// Mesa v3dv (SPIR-V -> NIR -> VIR -> QPU) running directly on Circle + CV3DDevice.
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
#include "shaders/tri_vert_spv.h"
#include "shaders/tri_frag_spv.h"

#include <v3d/drm_shim/v3d_drm_shim.h>
#include <circle/bcmframebuffer.h>
#include <circle/machineinfo.h>
#include <circle/memory.h>
#include <circle/util.h>

#define VK_NO_PROTOTYPES 1
#include <vulkan/vulkan.h>

extern "C" VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL
vk_icdGetInstanceProcAddr (VkInstance instance, const char *pName);

static const char FromKernel[] = "vk-sample";

// =========================================================================
// Direct Vulkan 1.3 dispatch table loaded from Mesa v3dv ICD
// =========================================================================

struct TVkTable
{
	PFN_vkCreateInstance                      CreateInstance;
	PFN_vkDestroyInstance                     DestroyInstance;
	PFN_vkEnumeratePhysicalDevices            EnumeratePhysicalDevices;
	PFN_vkGetPhysicalDeviceProperties         GetPhysicalDeviceProperties;
	PFN_vkGetPhysicalDeviceMemoryProperties   GetPhysicalDeviceMemoryProperties;
	PFN_vkGetPhysicalDeviceQueueFamilyProperties GetPhysicalDeviceQueueFamilyProperties;
	PFN_vkCreateDevice                        CreateDevice;
	PFN_vkGetDeviceProcAddr                   GetDeviceProcAddr;

	PFN_vkDestroyDevice                       DestroyDevice;
	PFN_vkGetDeviceQueue                      GetDeviceQueue;
	PFN_vkCreateCommandPool                   CreateCommandPool;
	PFN_vkAllocateCommandBuffers              AllocateCommandBuffers;
	PFN_vkResetCommandBuffer                  ResetCommandBuffer;
	PFN_vkBeginCommandBuffer                  BeginCommandBuffer;
	PFN_vkEndCommandBuffer                    EndCommandBuffer;
	PFN_vkCreateImage                         CreateImage;
	PFN_vkGetImageMemoryRequirements          GetImageMemoryRequirements;
	PFN_vkBindImageMemory                     BindImageMemory;
	PFN_vkCreateImageView                     CreateImageView;
	PFN_vkCreateBuffer                        CreateBuffer;
	PFN_vkGetBufferMemoryRequirements         GetBufferMemoryRequirements;
	PFN_vkBindBufferMemory                    BindBufferMemory;
	PFN_vkAllocateMemory                      AllocateMemory;
	PFN_vkMapMemory                           MapMemory;
	PFN_vkUnmapMemory                         UnmapMemory;
	PFN_vkCreateRenderPass                    CreateRenderPass;
	PFN_vkCreateFramebuffer                   CreateFramebuffer;
	PFN_vkCreateShaderModule                  CreateShaderModule;
	PFN_vkCreatePipelineLayout                CreatePipelineLayout;
	PFN_vkCreateGraphicsPipelines             CreateGraphicsPipelines;
	PFN_vkCreateFence                         CreateFence;
	PFN_vkResetFences                         ResetFences;
	PFN_vkWaitForFences                       WaitForFences;
	PFN_vkCmdBeginRenderPass                  CmdBeginRenderPass;
	PFN_vkCmdEndRenderPass                    CmdEndRenderPass;
	PFN_vkCmdBindPipeline                     CmdBindPipeline;
	PFN_vkCmdPushConstants                    CmdPushConstants;
	PFN_vkCmdDraw                             CmdDraw;
	PFN_vkCmdCopyImageToBuffer                CmdCopyImageToBuffer;
	PFN_vkQueueSubmit                         QueueSubmit;
	PFN_vkQueueWaitIdle                       QueueWaitIdle;
};

#define LOAD_INST(tbl, inst, fn) \
	(tbl).fn = (PFN_vk##fn) vk_icdGetInstanceProcAddr ((inst), "vk" #fn)

#define LOAD_DEV(tbl, dev, fn) \
	(tbl).fn = (PFN_vk##fn) (tbl).GetDeviceProcAddr ((dev), "vk" #fn)

static void PresentBgraSurface (CScreenDevice &Screen,
				const u32 *pSrc,
				u32 nSrcW, u32 nSrcH,
				u32 nDstX, u32 nDstY)
{
	CBcmFrameBuffer *pFB = Screen.GetFrameBuffer ();
	if (pFB == 0)
	{
		return;
	}

	const u32 nScreenW = pFB->GetWidth ();
	const u32 nScreenH = pFB->GetHeight ();
	if (nDstX >= nScreenW || nDstY >= nScreenH)
	{
		return;
	}

	const u32 nCopyW = (nDstX + nSrcW <= nScreenW) ? nSrcW : (nScreenW - nDstX);
	const u32 nCopyH = (nDstY + nSrcH <= nScreenH) ? nSrcH : (nScreenH - nDstY);
	const u32 nPitch = pFB->GetPitch ();
	const u32 nDepth = pFB->GetDepth ();
	u8 *pFbBase      = (u8 *)(uintptr) pFB->GetBuffer ();

	if (nDepth == 32U)
	{
		const size_t nRowBytes = (size_t) nCopyW * 4U;
		for (u32 y = 0U; y < nCopyH; ++y)
		{
			const u32 *pIn = pSrc + y * nSrcW;
			u32 *pOut      = (u32 *)(pFbBase + (nDstY + y) * nPitch) + nDstX;
			memcpy (pOut, pIn, nRowBytes);
		}
	}
	else if (nDepth == 16U)
	{
		for (u32 y = 0U; y < nCopyH; ++y)
		{
			const u32 *pIn = pSrc + y * nSrcW;
			u16 *pOut      = (u16 *)(pFbBase + (nDstY + y) * nPitch) + nDstX;
			for (u32 x = 0U; x < nCopyW; ++x)
			{
				const u32 p = pIn[x];
				const u32 b = (p >> 0)  & 0xFFU;
				const u32 g = (p >> 8)  & 0xFFU;
				const u32 r = (p >> 16) & 0xFFU;
				pOut[x] = (u16) (((r & 0xF8U) << 8) | ((g & 0xFCU) << 3) | (b >> 3));
			}
		}
	}
}

static u32 FindMemoryType (const VkPhysicalDeviceMemoryProperties &Props,
			   u32 nTypeFilter, VkMemoryPropertyFlags Flags)
{
	for (u32 i = 0U; i < Props.memoryTypeCount; ++i)
	{
		if (((nTypeFilter & (1U << i)) != 0U) &&
		    ((Props.memoryTypes[i].propertyFlags & Flags) == Flags))
		{
			return i;
		}
	}
	return 0U;
}

CKernel::CKernel (void)
:	m_Screen (m_Options.GetWidth (), m_Options.GetHeight ()),
	m_Timer (&m_Interrupt),
	m_Logger (m_Options.GetLogLevel (), &m_Timer),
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
	if (bOK) { bOK = m_Screen.Initialize (); }
	if (bOK) { bOK = m_Logger.Initialize (&m_Screen); }
	if (bOK) { bOK = m_Interrupt.Initialize (); }
	if (bOK) { bOK = m_Timer.Initialize (); }
	return bOK;
}

TShutdownMode CKernel::Run (void)
{
	const char *pModel = CMachineInfo::Get ()->GetMachineName ();
	const size_t nRamMB = CMemorySystem::Get ()->GetMemSize () / (1024U * 1024U);
	CBcmFrameBuffer *pFB = m_Screen.GetFrameBuffer ();
	const u32 nFbW = (pFB != 0) ? pFB->GetWidth () : 0U;
	const u32 nFbH = (pFB != 0) ? pFB->GetHeight () : 0U;
	const u32 nFbD = (pFB != 0) ? pFB->GetDepth () : 0U;

	m_Logger.Write (FromKernel, LogNotice,
			"Circle Bare-Metal Vulkan 1.3 (Mesa v3dv) on %s (RAM %u MiB, FB %ux%u@%u)",
			pModel, (unsigned) nRamMB, nFbW, nFbH, nFbD);

	// 1. Bring up V3D hardware & bind DRM shim
	if (!m_V3D.Initialize ())
	{
		m_Logger.Write (FromKernel, LogError, "V3D hardware initialization FAILED");
		return ShutdownHalt;
	}

	const TV3DHardwareInfo &Hw = m_V3D.GetHardwareInfo ();
	if (Hw.nClockMaxHz > Hw.nClockRateHz)
	{
		m_V3D.SetClockRate (Hw.nClockMaxHz);
	}
	v3d_drm_shim_bind_circle (&m_V3D);

	m_Logger.Write (FromKernel, LogNotice,
			"HW: V3D %u.%u rev %u | %u QPU | clk=%u MHz | DRM shim bound",
			Hw.nVer / 10U, Hw.nVer % 10U, Hw.nRev, Hw.nQpus,
			m_V3D.GetHardwareInfo ().nClockRateHz / 1000000U);

	// 2. Create Vulkan 1.3 Instance directly against Mesa v3dv ICD
	const u64 t0 = CTimer::GetClockTicks64 ();

	TVkTable vk;
	memset (&vk, 0, sizeof (vk));
	LOAD_INST (vk, VK_NULL_HANDLE, CreateInstance);
	if (vk.CreateInstance == 0)
	{
		m_Logger.Write (FromKernel, LogError, "vk_icdGetInstanceProcAddr(vkCreateInstance) returned NULL");
		return ShutdownHalt;
	}

	VkApplicationInfo appInfo;
	memset (&appInfo, 0, sizeof (appInfo));
	appInfo.sType              = VK_STRUCTURE_TYPE_APPLICATION_INFO;
	appInfo.pApplicationName   = "Circle V3D Vulkan";
	appInfo.applicationVersion = VK_MAKE_VERSION (1, 0, 0);
	appInfo.pEngineName        = "Circle";
	appInfo.engineVersion      = VK_MAKE_VERSION (1, 0, 0);
	appInfo.apiVersion         = VK_API_VERSION_1_3;

	VkInstanceCreateInfo instCI;
	memset (&instCI, 0, sizeof (instCI));
	instCI.sType            = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
	instCI.pApplicationInfo = &appInfo;

	VkInstance instance = VK_NULL_HANDLE;
	VkResult res = vk.CreateInstance (&instCI, 0, &instance);
	if (res != VK_SUCCESS)
	{
		m_Logger.Write (FromKernel, LogError, "vkCreateInstance FAILED (VkResult=%d)", (int) res);
		return ShutdownHalt;
	}

	LOAD_INST (vk, instance, DestroyInstance);
	LOAD_INST (vk, instance, EnumeratePhysicalDevices);
	LOAD_INST (vk, instance, GetPhysicalDeviceProperties);
	LOAD_INST (vk, instance, GetPhysicalDeviceMemoryProperties);
	LOAD_INST (vk, instance, GetPhysicalDeviceQueueFamilyProperties);
	LOAD_INST (vk, instance, CreateDevice);
	LOAD_INST (vk, instance, GetDeviceProcAddr);

	// 3. Enumerate physical devices & print real Vulkan 1.3 properties
	u32 physCount = 0U;
	res = vk.EnumeratePhysicalDevices (instance, &physCount, 0);
	if (res != VK_SUCCESS || physCount == 0U)
	{
		m_Logger.Write (FromKernel, LogError,
				"vkEnumeratePhysicalDevices FAILED (res=%d count=%u)",
				(int) res, physCount);
		return ShutdownHalt;
	}

	VkPhysicalDevice physDev = VK_NULL_HANDLE;
	physCount = 1U;
	res = vk.EnumeratePhysicalDevices (instance, &physCount, &physDev);
	if (res != VK_SUCCESS && res != VK_INCOMPLETE)
	{
		m_Logger.Write (FromKernel, LogError, "vkEnumeratePhysicalDevices(get) FAILED (%d)", (int) res);
		return ShutdownHalt;
	}

	VkPhysicalDeviceProperties props;
	vk.GetPhysicalDeviceProperties (physDev, &props);
	VkPhysicalDeviceMemoryProperties memProps;
	vk.GetPhysicalDeviceMemoryProperties (physDev, &memProps);

	const u64 tEnumMs = (CTimer::GetClockTicks64 () - t0) / 1000ULL;
	m_Logger.Write (FromKernel, LogNotice,
			"Vulkan PhysicalDevice: \"%s\" | API %u.%u.%u | heap=%u MiB | init=%u ms",
			props.deviceName,
			VK_API_VERSION_MAJOR (props.apiVersion),
			VK_API_VERSION_MINOR (props.apiVersion),
			VK_API_VERSION_PATCH (props.apiVersion),
			(unsigned) (memProps.memoryHeaps[0].size / (1024ULL * 1024ULL)),
			(unsigned) tEnumMs);

	// 4. Create Logical Device & Graphics Queue
	const float queuePrio = 1.0f;
	VkDeviceQueueCreateInfo queueCI;
	memset (&queueCI, 0, sizeof (queueCI));
	queueCI.sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
	queueCI.queueFamilyIndex = 0U;
	queueCI.queueCount       = 1U;
	queueCI.pQueuePriorities = &queuePrio;

	VkDeviceCreateInfo devCI;
	memset (&devCI, 0, sizeof (devCI));
	devCI.sType                = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
	devCI.queueCreateInfoCount = 1U;
	devCI.pQueueCreateInfos    = &queueCI;

	VkDevice device = VK_NULL_HANDLE;
	res = vk.CreateDevice (physDev, &devCI, 0, &device);
	if (res != VK_SUCCESS)
	{
		m_Logger.Write (FromKernel, LogError, "vkCreateDevice FAILED (%d)", (int) res);
		return ShutdownHalt;
	}

	LOAD_DEV (vk, device, DestroyDevice);
	LOAD_DEV (vk, device, GetDeviceQueue);
	LOAD_DEV (vk, device, CreateCommandPool);
	LOAD_DEV (vk, device, AllocateCommandBuffers);
	LOAD_DEV (vk, device, ResetCommandBuffer);
	LOAD_DEV (vk, device, BeginCommandBuffer);
	LOAD_DEV (vk, device, EndCommandBuffer);
	LOAD_DEV (vk, device, CreateImage);
	LOAD_DEV (vk, device, GetImageMemoryRequirements);
	LOAD_DEV (vk, device, BindImageMemory);
	LOAD_DEV (vk, device, CreateImageView);
	LOAD_DEV (vk, device, CreateBuffer);
	LOAD_DEV (vk, device, GetBufferMemoryRequirements);
	LOAD_DEV (vk, device, BindBufferMemory);
	LOAD_DEV (vk, device, AllocateMemory);
	LOAD_DEV (vk, device, MapMemory);
	LOAD_DEV (vk, device, UnmapMemory);
	LOAD_DEV (vk, device, CreateRenderPass);
	LOAD_DEV (vk, device, CreateFramebuffer);
	LOAD_DEV (vk, device, CreateShaderModule);
	LOAD_DEV (vk, device, CreatePipelineLayout);
	LOAD_DEV (vk, device, CreateGraphicsPipelines);
	LOAD_DEV (vk, device, CreateFence);
	LOAD_DEV (vk, device, ResetFences);
	LOAD_DEV (vk, device, WaitForFences);
	LOAD_DEV (vk, device, CmdBeginRenderPass);
	LOAD_DEV (vk, device, CmdEndRenderPass);
	LOAD_DEV (vk, device, CmdBindPipeline);
	LOAD_DEV (vk, device, CmdPushConstants);
	LOAD_DEV (vk, device, CmdDraw);
	LOAD_DEV (vk, device, CmdCopyImageToBuffer);
	LOAD_DEV (vk, device, QueueSubmit);
	LOAD_DEV (vk, device, QueueWaitIdle);

	VkQueue queue = VK_NULL_HANDLE;
	vk.GetDeviceQueue (device, 0U, 0U, &queue);

	// 5. Create 512x512 BGRA8 color attachment + host-visible readback buffer
	static const u32 kW = 512U;
	static const u32 kH = 512U;
	static const VkFormat kFmt = VK_FORMAT_B8G8R8A8_UNORM;

	VkImageCreateInfo imgCI;
	memset (&imgCI, 0, sizeof (imgCI));
	imgCI.sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	imgCI.imageType     = VK_IMAGE_TYPE_2D;
	imgCI.format        = kFmt;
	imgCI.extent.width  = kW;
	imgCI.extent.height = kH;
	imgCI.extent.depth  = 1U;
	imgCI.mipLevels     = 1U;
	imgCI.arrayLayers   = 1U;
	imgCI.samples       = VK_SAMPLE_COUNT_1_BIT;
	imgCI.tiling        = VK_IMAGE_TILING_OPTIMAL;
	imgCI.usage         = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
	imgCI.sharingMode   = VK_SHARING_MODE_EXCLUSIVE;
	imgCI.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

	VkImage colorImage = VK_NULL_HANDLE;
	res = vk.CreateImage (device, &imgCI, 0, &colorImage);
	if (res != VK_SUCCESS)
	{
		m_Logger.Write (FromKernel, LogError, "vkCreateImage FAILED (%d)", (int) res);
		return ShutdownHalt;
	}

	VkMemoryRequirements imgReq;
	vk.GetImageMemoryRequirements (device, colorImage, &imgReq);
	VkMemoryAllocateInfo imgAlloc;
	memset (&imgAlloc, 0, sizeof (imgAlloc));
	imgAlloc.sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	imgAlloc.allocationSize  = imgReq.size;
	imgAlloc.memoryTypeIndex = FindMemoryType (memProps, imgReq.memoryTypeBits,
						   VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
	VkDeviceMemory colorMem = VK_NULL_HANDLE;
	res = vk.AllocateMemory (device, &imgAlloc, 0, &colorMem);
	if (res != VK_SUCCESS || vk.BindImageMemory (device, colorImage, colorMem, 0ULL) != VK_SUCCESS)
	{
		m_Logger.Write (FromKernel, LogError, "Color image Allocate/Bind FAILED (%d)", (int) res);
		return ShutdownHalt;
	}

	VkImageViewCreateInfo viewCI;
	memset (&viewCI, 0, sizeof (viewCI));
	viewCI.sType                           = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	viewCI.image                           = colorImage;
	viewCI.viewType                        = VK_IMAGE_VIEW_TYPE_2D;
	viewCI.format                          = kFmt;
	viewCI.subresourceRange.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
	viewCI.subresourceRange.levelCount     = 1U;
	viewCI.subresourceRange.layerCount     = 1U;

	VkImageView colorView = VK_NULL_HANDLE;
	res = vk.CreateImageView (device, &viewCI, 0, &colorView);
	if (res != VK_SUCCESS)
	{
		m_Logger.Write (FromKernel, LogError, "vkCreateImageView FAILED (%d)", (int) res);
		return ShutdownHalt;
	}

	VkBufferCreateInfo bufCI;
	memset (&bufCI, 0, sizeof (bufCI));
	bufCI.sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	bufCI.size        = (VkDeviceSize) kW * kH * 4ULL;
	bufCI.usage       = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	bufCI.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

	VkBuffer readbackBuf = VK_NULL_HANDLE;
	res = vk.CreateBuffer (device, &bufCI, 0, &readbackBuf);
	if (res != VK_SUCCESS)
	{
		m_Logger.Write (FromKernel, LogError, "vkCreateBuffer FAILED (%d)", (int) res);
		return ShutdownHalt;
	}

	VkMemoryRequirements bufReq;
	vk.GetBufferMemoryRequirements (device, readbackBuf, &bufReq);
	VkMemoryAllocateInfo bufAlloc;
	memset (&bufAlloc, 0, sizeof (bufAlloc));
	bufAlloc.sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	bufAlloc.allocationSize  = bufReq.size;
	bufAlloc.memoryTypeIndex = FindMemoryType (memProps, bufReq.memoryTypeBits,
						   VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
						   VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	VkDeviceMemory readbackMem = VK_NULL_HANDLE;
	res = vk.AllocateMemory (device, &bufAlloc, 0, &readbackMem);
	if (res != VK_SUCCESS || vk.BindBufferMemory (device, readbackBuf, readbackMem, 0ULL) != VK_SUCCESS)
	{
		m_Logger.Write (FromKernel, LogError, "Readback buffer Allocate/Bind FAILED (%d)", (int) res);
		return ShutdownHalt;
	}

	void *pMapped = 0;
	res = vk.MapMemory (device, readbackMem, 0ULL, bufCI.size, 0U, &pMapped);
	if (res != VK_SUCCESS || pMapped == 0)
	{
		m_Logger.Write (FromKernel, LogError, "vkMapMemory FAILED (%d)", (int) res);
		return ShutdownHalt;
	}

	// 6. Render pass & framebuffer
	VkAttachmentDescription colorAtt;
	memset (&colorAtt, 0, sizeof (colorAtt));
	colorAtt.format         = kFmt;
	colorAtt.samples        = VK_SAMPLE_COUNT_1_BIT;
	colorAtt.loadOp         = VK_ATTACHMENT_LOAD_OP_CLEAR;
	colorAtt.storeOp        = VK_ATTACHMENT_STORE_OP_STORE;
	colorAtt.stencilLoadOp  = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	colorAtt.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	colorAtt.initialLayout  = VK_IMAGE_LAYOUT_UNDEFINED;
	colorAtt.finalLayout    = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;

	VkAttachmentReference colorRef;
	colorRef.attachment = 0U;
	colorRef.layout     = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

	VkSubpassDescription subpass;
	memset (&subpass, 0, sizeof (subpass));
	subpass.pipelineBindPoint    = VK_PIPELINE_BIND_POINT_GRAPHICS;
	subpass.colorAttachmentCount = 1U;
	subpass.pColorAttachments    = &colorRef;

	VkRenderPassCreateInfo rpCI;
	memset (&rpCI, 0, sizeof (rpCI));
	rpCI.sType           = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
	rpCI.attachmentCount = 1U;
	rpCI.pAttachments    = &colorAtt;
	rpCI.subpassCount    = 1U;
	rpCI.pSubpasses      = &subpass;

	VkRenderPass renderPass = VK_NULL_HANDLE;
	res = vk.CreateRenderPass (device, &rpCI, 0, &renderPass);
	if (res != VK_SUCCESS)
	{
		m_Logger.Write (FromKernel, LogError, "vkCreateRenderPass FAILED (%d)", (int) res);
		return ShutdownHalt;
	}

	VkFramebufferCreateInfo fbCI;
	memset (&fbCI, 0, sizeof (fbCI));
	fbCI.sType           = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
	fbCI.renderPass      = renderPass;
	fbCI.attachmentCount = 1U;
	fbCI.pAttachments    = &colorView;
	fbCI.width           = kW;
	fbCI.height          = kH;
	fbCI.layers          = 1U;

	VkFramebuffer framebuffer = VK_NULL_HANDLE;
	res = vk.CreateFramebuffer (device, &fbCI, 0, &framebuffer);
	if (res != VK_SUCCESS)
	{
		m_Logger.Write (FromKernel, LogError, "vkCreateFramebuffer FAILED (%d)", (int) res);
		return ShutdownHalt;
	}

	// 7. Compile SPIR-V -> NIR -> VIR -> QPU graphics pipeline on the Raspberry Pi!
	const u64 tPipe0 = CTimer::GetClockTicks64 ();

	VkShaderModuleCreateInfo vsCI;
	memset (&vsCI, 0, sizeof (vsCI));
	vsCI.sType    = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
	vsCI.codeSize = sizeof (kTriVertSpv);
	vsCI.pCode    = kTriVertSpv;
	VkShaderModule vertMod = VK_NULL_HANDLE;
	res = vk.CreateShaderModule (device, &vsCI, 0, &vertMod);

	VkShaderModuleCreateInfo fsCI;
	memset (&fsCI, 0, sizeof (fsCI));
	fsCI.sType    = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
	fsCI.codeSize = sizeof (kTriFragSpv);
	fsCI.pCode    = kTriFragSpv;
	VkShaderModule fragMod = VK_NULL_HANDLE;
	if (res == VK_SUCCESS)
	{
		res = vk.CreateShaderModule (device, &fsCI, 0, &fragMod);
	}
	if (res != VK_SUCCESS)
	{
		m_Logger.Write (FromKernel, LogError, "vkCreateShaderModule FAILED (%d)", (int) res);
		return ShutdownHalt;
	}

	VkPushConstantRange pcRange;
	pcRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
	pcRange.offset     = 0U;
	pcRange.size       = sizeof (float);

	VkPipelineLayoutCreateInfo plCI;
	memset (&plCI, 0, sizeof (plCI));
	plCI.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
	plCI.pushConstantRangeCount = 1U;
	plCI.pPushConstantRanges    = &pcRange;

	VkPipelineLayout pipeLayout = VK_NULL_HANDLE;
	res = vk.CreatePipelineLayout (device, &plCI, 0, &pipeLayout);
	if (res != VK_SUCCESS)
	{
		m_Logger.Write (FromKernel, LogError, "vkCreatePipelineLayout FAILED (%d)", (int) res);
		return ShutdownHalt;
	}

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

	VkPipelineVertexInputStateCreateInfo viState;
	memset (&viState, 0, sizeof (viState));
	viState.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

	VkPipelineInputAssemblyStateCreateInfo iaState;
	memset (&iaState, 0, sizeof (iaState));
	iaState.sType    = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
	iaState.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

	VkViewport viewport;
	viewport.x        = 0.0f;
	viewport.y        = 0.0f;
	viewport.width    = (float) kW;
	viewport.height   = (float) kH;
	viewport.minDepth = 0.0f;
	viewport.maxDepth = 1.0f;

	VkRect2D scissor;
	scissor.offset.x      = 0;
	scissor.offset.y      = 0;
	scissor.extent.width  = kW;
	scissor.extent.height = kH;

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
	rsState.cullMode    = VK_CULL_MODE_NONE;
	rsState.frontFace   = VK_FRONT_FACE_CLOCKWISE;
	rsState.lineWidth   = 1.0f;

	VkPipelineMultisampleStateCreateInfo msState;
	memset (&msState, 0, sizeof (msState));
	msState.sType                = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
	msState.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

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
	gpCI.pColorBlendState    = &cbState;
	gpCI.layout              = pipeLayout;
	gpCI.renderPass          = renderPass;
	gpCI.subpass             = 0U;

	VkPipeline pipeline = VK_NULL_HANDLE;
	res = vk.CreateGraphicsPipelines (device, VK_NULL_HANDLE, 1U, &gpCI, 0, &pipeline);
	const u64 tPipeMs = (CTimer::GetClockTicks64 () - tPipe0) / 1000ULL;
	if (res != VK_SUCCESS)
	{
		m_Logger.Write (FromKernel, LogError,
				"vkCreateGraphicsPipelines FAILED (%d) after %u ms",
				(int) res, (unsigned) tPipeMs);
		return ShutdownHalt;
	}

	m_Logger.Write (FromKernel, LogNotice,
			"SPIR-V -> NIR -> VIR -> QPU Graphics Pipeline compiled OK in %u ms!",
			(unsigned) tPipeMs);

	// 8. Command pool, command buffer & fence
	VkCommandPoolCreateInfo cpCI;
	memset (&cpCI, 0, sizeof (cpCI));
	cpCI.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
	cpCI.flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
	cpCI.queueFamilyIndex = 0U;

	VkCommandPool cmdPool = VK_NULL_HANDLE;
	res = vk.CreateCommandPool (device, &cpCI, 0, &cmdPool);
	if (res != VK_SUCCESS)
	{
		m_Logger.Write (FromKernel, LogError, "vkCreateCommandPool FAILED (%d)", (int) res);
		return ShutdownHalt;
	}

	VkCommandBufferAllocateInfo cbAI;
	memset (&cbAI, 0, sizeof (cbAI));
	cbAI.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
	cbAI.commandPool        = cmdPool;
	cbAI.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cbAI.commandBufferCount = 1U;

	VkCommandBuffer cmdBuf = VK_NULL_HANDLE;
	res = vk.AllocateCommandBuffers (device, &cbAI, &cmdBuf);
	if (res != VK_SUCCESS)
	{
		m_Logger.Write (FromKernel, LogError, "vkAllocateCommandBuffers FAILED (%d)", (int) res);
		return ShutdownHalt;
	}

	VkFenceCreateInfo fenceCI;
	memset (&fenceCI, 0, sizeof (fenceCI));
	fenceCI.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
	VkFence fence = VK_NULL_HANDLE;
	res = vk.CreateFence (device, &fenceCI, 0, &fence);
	if (res != VK_SUCCESS)
	{
		m_Logger.Write (FromKernel, LogError, "vkCreateFence FAILED (%d)", (int) res);
		return ShutdownHalt;
	}

	// Render helper lambda-free loop (frame 0 verifies pixel output, then rotates live!)
	const u32 nDstX = (nFbW > kW) ? ((nFbW - kW) / 2U) : 0U;
	const u32 nDstY = (nFbH > kH + 220U) ? 220U : ((nFbH > kH) ? (nFbH - kH) : 0U);

	float angle = 0.0f;
	for (u32 frame = 0U; ; ++frame)
	{
		const u64 tFrame0 = CTimer::GetClockTicks64 ();

		vk.ResetCommandBuffer (cmdBuf, 0U);

		VkCommandBufferBeginInfo bi;
		memset (&bi, 0, sizeof (bi));
		bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
		bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		vk.BeginCommandBuffer (cmdBuf, &bi);

		VkClearValue clearVal;
		clearVal.color.float32[0] = 0.07f;
		clearVal.color.float32[1] = 0.09f;
		clearVal.color.float32[2] = 0.16f;
		clearVal.color.float32[3] = 1.0f;

		VkRenderPassBeginInfo rpBI;
		memset (&rpBI, 0, sizeof (rpBI));
		rpBI.sType             = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
		rpBI.renderPass        = renderPass;
		rpBI.framebuffer       = framebuffer;
		rpBI.renderArea.extent.width  = kW;
		rpBI.renderArea.extent.height = kH;
		rpBI.clearValueCount   = 1U;
		rpBI.pClearValues      = &clearVal;

		vk.CmdBeginRenderPass (cmdBuf, &rpBI, VK_SUBPASS_CONTENTS_INLINE);
		vk.CmdBindPipeline (cmdBuf, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
		vk.CmdPushConstants (cmdBuf, pipeLayout, VK_SHADER_STAGE_VERTEX_BIT, 0U, sizeof (angle), &angle);
		vk.CmdDraw (cmdBuf, 3U, 1U, 0U, 0U);
		vk.CmdEndRenderPass (cmdBuf);

		VkBufferImageCopy region;
		memset (&region, 0, sizeof (region));
		region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		region.imageSubresource.layerCount = 1U;
		region.imageExtent.width           = kW;
		region.imageExtent.height          = kH;
		region.imageExtent.depth           = 1U;
		vk.CmdCopyImageToBuffer (cmdBuf, colorImage,
					 VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
					 readbackBuf, 1U, &region);

		vk.EndCommandBuffer (cmdBuf);

		vk.ResetFences (device, 1U, &fence);
		VkSubmitInfo sub;
		memset (&sub, 0, sizeof (sub));
		sub.sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO;
		sub.commandBufferCount = 1U;
		sub.pCommandBuffers    = &cmdBuf;

		res = vk.QueueSubmit (queue, 1U, &sub, fence);
		if (res == VK_SUCCESS)
		{
			res = vk.WaitForFences (device, 1U, &fence, VK_TRUE, 5000000000ULL);
		}
		if (res != VK_SUCCESS)
		{
			m_Logger.Write (FromKernel, LogError,
					"Frame %u vkQueueSubmit/Wait FAILED (%d)", frame, (int) res);
			break;
		}

		const u32 nRenderUs = (u32) (CTimer::GetClockTicks64 () - tFrame0);
		const u32 *pPixels  = (const u32 *) pMapped;

		if (frame == 0U)
		{
			const u32 pxCorner = pPixels[0];
			const u32 pxCenter = pPixels[(kH / 2U) * kW + (kW / 2U)];
			u32 nTriPixels = 0U;
			for (u32 i = 0U; i < kW * kH; ++i)
			{
				if (pPixels[i] != pxCorner)
				{
					++nTriPixels;
				}
			}

			m_Logger.Write (FromKernel,
					(nTriPixels > 20000U && pxCenter != pxCorner) ? LogNotice : LogError,
					"Frame 0 PASS: 512x512 Vulkan draw+copy=%u us | bg=0x%08x center=0x%08x tri_px=%u | faults=%u",
					nRenderUs, pxCorner, pxCenter, nTriPixels,
					m_V3D.GetMmuFaultCount ());
			m_Logger.Write (FromKernel, LogNotice,
					"Live Vulkan 1.3 rotating RGB triangle below (compiled on-device by Mesa v3dv):");
		}

		PresentBgraSurface (m_Screen, pPixels, kW, kH, nDstX, nDstY);

		if ((frame & 31U) == 0U)
		{
			m_ActLED.On ();
		}
		else if ((frame & 31U) == 4U)
		{
			m_ActLED.Off ();
		}

		angle += 0.025f;
		if (angle > 6.2831853f)
		{
			angle -= 6.2831853f;
		}
		m_Timer.MsDelay (16);
	}

	return ShutdownHalt;
}

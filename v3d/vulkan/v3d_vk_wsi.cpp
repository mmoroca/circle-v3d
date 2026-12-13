//
// v3d_vk_wsi.cpp
//
// Bare-metal VK_KHR_surface + VK_KHR_swapchain implementation over Circle's
// CBcmFrameBuffer with zero-copy double-buffered VSync scanout.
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
#include "v3d_vk_circle.h"

#include <circle/bcmframebuffer.h>
#include <circle/util.h>
#include <v3d/drm_shim/v3d_drm_shim.h>
#include <xf86drm.h>

#include <stdlib.h>
#include <string.h>

static const uint32_t V3D_WSI_MAX_IMAGES = 3U;

struct TV3DCircleSurface
{
	CBcmFrameBuffer *pFB;
};

struct TV3DCircleSwapchain
{
	VkDevice         device;
	VkQueue          queue;
	CBcmFrameBuffer *pFB;
	uint32_t         width;
	uint32_t         height;
	uint32_t         pitch;
	uint32_t         imageCount;
	uint32_t         nextIndex;
	VkPresentModeKHR presentMode;
	int              bZeroCopy;
	int              bDoubleBuffered;

	VkDeviceMemory   sharedMemory;
	VkImage          images[V3D_WSI_MAX_IMAGES];
	VkDeviceMemory   imageMemories[V3D_WSI_MAX_IMAGES];
	uint8_t         *pCpuBase[V3D_WSI_MAX_IMAGES];
	uint32_t         srcRowPitch[V3D_WSI_MAX_IMAGES];
};

static void CopyLinearToFB (CBcmFrameBuffer *pFB, const uint8_t *pSrc,
			    uint32_t nW, uint32_t nH, uint32_t nSrcPitch,
			    uint32_t nDstYOffset)
{
	const uint32_t nDstPitch = pFB->GetPitch ();
	const uint32_t nFbW      = pFB->GetWidth ();
	const uint32_t nActualBpp = (nFbW > 0U) ? (nDstPitch / nFbW) : 0U;
	uint8_t *pDstBase        = (uint8_t *) (uintptr) pFB->GetBuffer () + (size_t) nDstYOffset * nDstPitch;

	if (nActualBpp == 4U)
	{
		const size_t nRowBytes = (size_t) nW * 4U;
		for (uint32_t y = 0U; y < nH; ++y)
		{
			memcpy (pDstBase + (size_t) y * nDstPitch,
				pSrc + (size_t) y * nSrcPitch,
				nRowBytes);
		}
	}
	else if (nActualBpp == 2U)
	{
		for (uint32_t y = 0U; y < nH; ++y)
		{
			const uint32_t *pIn = (const uint32_t *) (pSrc + (size_t) y * nSrcPitch);
			uint16_t *pOut      = (uint16_t *) (pDstBase + (size_t) y * nDstPitch);
			for (uint32_t x = 0U; x < nW; ++x)
			{
				const uint32_t p = pIn[x];
				const uint32_t b = (p >> 0)  & 0xFFU;
				const uint32_t g = (p >> 8)  & 0xFFU;
				const uint32_t r = (p >> 16) & 0xFFU;
				pOut[x] = (uint16_t) (((r & 0xF8U) << 8) | ((g & 0xFCU) << 3) | (b >> 3));
			}
		}
	}
}

extern "C" VKAPI_ATTR VkResult VKAPI_CALL
vkCreateCircleSurfaceEXT (VkInstance instance,
			  const VkCircleSurfaceCreateInfoEXT *pCreateInfo,
			  const VkAllocationCallbacks *pAllocator,
			  VkSurfaceKHR *pSurface)
{
	(void) instance;
	(void) pAllocator;
	if (pCreateInfo == 0 || pCreateInfo->pFrameBuffer == 0 || pSurface == 0)
	{
		return VK_ERROR_INITIALIZATION_FAILED;
	}

	TV3DCircleSurface *pSurf = (TV3DCircleSurface *) calloc (1U, sizeof (*pSurf));
	if (pSurf == 0)
	{
		return VK_ERROR_OUT_OF_HOST_MEMORY;
	}
	pSurf->pFB = pCreateInfo->pFrameBuffer;
	*pSurface  = (VkSurfaceKHR) pSurf;
	return VK_SUCCESS;
}

extern "C" VKAPI_ATTR void VKAPI_CALL
vkDestroySurfaceKHR (VkInstance instance, VkSurfaceKHR surface,
		     const VkAllocationCallbacks *pAllocator)
{
	(void) instance;
	(void) pAllocator;
	if (surface != VK_NULL_HANDLE)
	{
		free ((TV3DCircleSurface *) surface);
	}
}

extern "C" VKAPI_ATTR VkResult VKAPI_CALL
vkGetPhysicalDeviceSurfaceSupportKHR (VkPhysicalDevice physicalDevice,
				      uint32_t queueFamilyIndex,
				      VkSurfaceKHR surface,
				      VkBool32 *pSupported)
{
	(void) physicalDevice;
	if (surface == VK_NULL_HANDLE || pSupported == 0)
	{
		return VK_ERROR_INITIALIZATION_FAILED;
	}
	*pSupported = (queueFamilyIndex == 0U) ? VK_TRUE : VK_FALSE;
	return VK_SUCCESS;
}

extern "C" VKAPI_ATTR VkResult VKAPI_CALL
vkGetPhysicalDeviceSurfaceCapabilitiesKHR (VkPhysicalDevice physicalDevice,
					   VkSurfaceKHR surface,
					   VkSurfaceCapabilitiesKHR *pCaps)
{
	(void) physicalDevice;
	const TV3DCircleSurface *pSurf = (const TV3DCircleSurface *) surface;
	if (pSurf == 0 || pSurf->pFB == 0 || pCaps == 0)
	{
		return VK_ERROR_SURFACE_LOST_KHR;
	}

	const uint32_t w = pSurf->pFB->GetWidth ();
	const uint32_t h = pSurf->pFB->GetHeight ();

	memset (pCaps, 0, sizeof (*pCaps));
	pCaps->minImageCount           = 2U;
	pCaps->maxImageCount           = V3D_WSI_MAX_IMAGES;
	pCaps->currentExtent.width     = w;
	pCaps->currentExtent.height    = h;
	pCaps->minImageExtent.width    = w;
	pCaps->minImageExtent.height   = h;
	pCaps->maxImageExtent.width    = w;
	pCaps->maxImageExtent.height   = h;
	pCaps->maxImageArrayLayers     = 1U;
	pCaps->supportedTransforms     = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
	pCaps->currentTransform        = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
	pCaps->supportedCompositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
	pCaps->supportedUsageFlags     = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
					 VK_IMAGE_USAGE_TRANSFER_DST_BIT |
					 VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
	return VK_SUCCESS;
}

extern "C" VKAPI_ATTR VkResult VKAPI_CALL
vkGetPhysicalDeviceSurfaceFormatsKHR (VkPhysicalDevice physicalDevice,
				      VkSurfaceKHR surface,
				      uint32_t *pSurfaceFormatCount,
				      VkSurfaceFormatKHR *pSurfaceFormats)
{
	(void) physicalDevice;
	if (surface == VK_NULL_HANDLE || pSurfaceFormatCount == 0)
	{
		return VK_ERROR_SURFACE_LOST_KHR;
	}

	static const VkSurfaceFormatKHR kFormats[1] = {
		{ VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR }
	};

	if (pSurfaceFormats == 0)
	{
		*pSurfaceFormatCount = 1U;
		return VK_SUCCESS;
	}
	if (*pSurfaceFormatCount == 0U)
	{
		return VK_INCOMPLETE;
	}
	pSurfaceFormats[0]   = kFormats[0];
	*pSurfaceFormatCount = 1U;
	return VK_SUCCESS;
}

extern "C" VKAPI_ATTR VkResult VKAPI_CALL
vkGetPhysicalDeviceSurfacePresentModesKHR (VkPhysicalDevice physicalDevice,
					   VkSurfaceKHR surface,
					   uint32_t *pPresentModeCount,
					   VkPresentModeKHR *pPresentModes)
{
	(void) physicalDevice;
	if (surface == VK_NULL_HANDLE || pPresentModeCount == 0)
	{
		return VK_ERROR_SURFACE_LOST_KHR;
	}

	static const VkPresentModeKHR kModes[2] = {
		VK_PRESENT_MODE_FIFO_KHR,
		VK_PRESENT_MODE_IMMEDIATE_KHR
	};

	if (pPresentModes == 0)
	{
		*pPresentModeCount = 2U;
		return VK_SUCCESS;
	}
	const uint32_t n = (*pPresentModeCount < 2U) ? *pPresentModeCount : 2U;
	for (uint32_t i = 0U; i < n; ++i)
	{
		pPresentModes[i] = kModes[i];
	}
	*pPresentModeCount = n;
	return (n < 2U) ? VK_INCOMPLETE : VK_SUCCESS;
}

extern "C" VKAPI_ATTR VkResult VKAPI_CALL
vkCreateSwapchainKHR (VkDevice device,
		      const VkSwapchainCreateInfoKHR *pCreateInfo,
		      const VkAllocationCallbacks *pAllocator,
		      VkSwapchainKHR *pSwapchain)
{
	(void) pAllocator;
	if (device == VK_NULL_HANDLE || pCreateInfo == 0 || pSwapchain == 0)
	{
		return VK_ERROR_INITIALIZATION_FAILED;
	}
	const TV3DCircleSurface *pSurf = (const TV3DCircleSurface *) pCreateInfo->surface;
	if (pSurf == 0 || pSurf->pFB == 0)
	{
		return VK_ERROR_SURFACE_LOST_KHR;
	}

	CBcmFrameBuffer *pFB = pSurf->pFB;
	uint32_t nCount = pCreateInfo->minImageCount;
	if (nCount < 2U) { nCount = 2U; }
	if (nCount > V3D_WSI_MAX_IMAGES) { nCount = V3D_WSI_MAX_IMAGES; }

	TV3DCircleSwapchain *sc = (TV3DCircleSwapchain *) calloc (1U, sizeof (*sc));
	if (sc == 0)
	{
		return VK_ERROR_OUT_OF_HOST_MEMORY;
	}

	sc->device          = device;
	sc->pFB             = pFB;
	sc->width           = pCreateInfo->imageExtent.width;
	sc->height          = pCreateInfo->imageExtent.height;
	sc->pitch           = pFB->GetPitch ();
	sc->imageCount      = nCount;
	sc->nextIndex       = 0U;
	sc->presentMode     = pCreateInfo->presentMode;
	sc->bDoubleBuffered = (pFB->GetVirtHeight () >= sc->height * 2U) ? 1 : 0;
	if (sc->bDoubleBuffered)
	{
		if (!pFB->SetVirtualOffset (0U, sc->height) || !pFB->SetVirtualOffset (0U, 0U))
		{
			sc->bDoubleBuffered = 0;
		}
	}

	vkGetDeviceQueue (device, 0U, 0U, &sc->queue);

	// Attempt zero-copy direct scanout: import the double-buffered CBcmFrameBuffer
	// physical memory directly into V3D's MMU via PRIME FD + VK_KHR_external_memory_fd.
	const uintptr fbAddr     = (uintptr) pFB->GetBuffer ();
	const uint32_t fbSize    = pFB->GetSize ();
	const uint64_t frameSize = (uint64_t) sc->height * (uint64_t) sc->pitch;

	const int bCanZeroCopy =
		(pFB->GetDepth () == 32U) &&
		(sc->width == pFB->GetWidth ()) &&
		(sc->height == pFB->GetHeight ()) &&
		(sc->pitch == sc->width * 4U) &&
		((fbAddr & 0xFFFU) == 0U) &&
		((frameSize & 0x3FU) == 0ULL) &&
		(sc->imageCount == 2U) &&
		sc->bDoubleBuffered &&
		((uint64_t) fbSize >= frameSize * 2ULL);

	if (bCanZeroCopy)
	{
		uint32_t fbHandle = 0U;
		uint32_t boSize   = 0U;
		if (v3d_drm_import_external_bo ((void *) fbAddr, fbSize, &fbHandle, &boSize) == 0)
		{
			int primeFd = -1;
			if (drmPrimeHandleToFD (V3D_BARE_RENDER_FD, fbHandle, 0U, &primeFd) == 0)
			{
				VkImportMemoryFdInfoKHR importInfo;
				memset (&importInfo, 0, sizeof (importInfo));
				importInfo.sType      = VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR;
				importInfo.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
				importInfo.fd         = primeFd;

				VkMemoryAllocateInfo allocInfo;
				memset (&allocInfo, 0, sizeof (allocInfo));
				allocInfo.sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
				allocInfo.pNext           = &importInfo;
				allocInfo.allocationSize  = boSize;
				allocInfo.memoryTypeIndex = 0U;

				VkResult res = vkAllocateMemory (device, &allocInfo, 0, &sc->sharedMemory);
				if (res == VK_SUCCESS)
				{
					int bAllOK = 1;
					for (uint32_t i = 0U; i < sc->imageCount; ++i)
					{
						VkImageCreateInfo ici;
						memset (&ici, 0, sizeof (ici));
						ici.sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
						ici.imageType     = VK_IMAGE_TYPE_2D;
						ici.format        = pCreateInfo->imageFormat;
						ici.extent.width  = sc->width;
						ici.extent.height = sc->height;
						ici.extent.depth  = 1U;
						ici.mipLevels     = 1U;
						ici.arrayLayers   = 1U;
						ici.samples       = VK_SAMPLE_COUNT_1_BIT;
						ici.tiling        = VK_IMAGE_TILING_LINEAR;
						ici.usage         = pCreateInfo->imageUsage | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
						ici.sharingMode   = VK_SHARING_MODE_EXCLUSIVE;
						ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

						VkMemoryRequirements req;
						if (vkCreateImage (device, &ici, 0, &sc->images[i]) != VK_SUCCESS)
						{
							bAllOK = 0;
							break;
						}
						vkGetImageMemoryRequirements (device, sc->images[i], &req);
						const VkDeviceSize off = (VkDeviceSize) i * frameSize;
						if ((req.alignment > 0ULL && (off % req.alignment) != 0ULL) ||
						    off + frameSize > (VkDeviceSize) boSize ||
						    vkBindImageMemory (device, sc->images[i], sc->sharedMemory, off) != VK_SUCCESS)
						{
							bAllOK = 0;
							break;
						}
						sc->pCpuBase[i]    = (uint8_t *) fbAddr + (size_t) off;
						sc->srcRowPitch[i] = sc->pitch;
					}

					if (bAllOK)
					{
						sc->bZeroCopy = 1;
						*pSwapchain   = (VkSwapchainKHR) sc;
						return VK_SUCCESS;
					}

					for (uint32_t i = 0U; i < sc->imageCount; ++i)
					{
						if (sc->images[i] != VK_NULL_HANDLE)
						{
							vkDestroyImage (device, sc->images[i], 0);
							sc->images[i] = VK_NULL_HANDLE;
						}
					}
					vkFreeMemory (device, sc->sharedMemory, 0);
					sc->sharedMemory = VK_NULL_HANDLE;
				}
				else
				{
					v3d_drm_close_fd (primeFd);
				}
			}
		}
	}

	// Fallback path: allocate regular linear host-visible swapchain images and
	// copy to CBcmFrameBuffer on vkQueuePresentKHR.
	for (uint32_t i = 0U; i < sc->imageCount; ++i)
	{
		VkImageCreateInfo ici;
		memset (&ici, 0, sizeof (ici));
		ici.sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		ici.imageType     = VK_IMAGE_TYPE_2D;
		ici.format        = pCreateInfo->imageFormat;
		ici.extent.width  = sc->width;
		ici.extent.height = sc->height;
		ici.extent.depth  = 1U;
		ici.mipLevels     = 1U;
		ici.arrayLayers   = 1U;
		ici.samples       = VK_SAMPLE_COUNT_1_BIT;
		ici.tiling        = VK_IMAGE_TILING_LINEAR;
		ici.usage         = pCreateInfo->imageUsage | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
		ici.sharingMode   = VK_SHARING_MODE_EXCLUSIVE;
		ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

		VkResult res = vkCreateImage (device, &ici, 0, &sc->images[i]);
		if (res != VK_SUCCESS)
		{
			vkDestroySwapchainKHR (device, (VkSwapchainKHR) sc, 0);
			return res;
		}

		VkMemoryRequirements req;
		vkGetImageMemoryRequirements (device, sc->images[i], &req);

		VkMemoryAllocateInfo allocInfo;
		memset (&allocInfo, 0, sizeof (allocInfo));
		allocInfo.sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
		allocInfo.allocationSize  = req.size;
		allocInfo.memoryTypeIndex = 0U;

		res = vkAllocateMemory (device, &allocInfo, 0, &sc->imageMemories[i]);
		if (res == VK_SUCCESS)
		{
			res = vkBindImageMemory (device, sc->images[i], sc->imageMemories[i], 0ULL);
		}
		void *pMap = 0;
		if (res == VK_SUCCESS)
		{
			res = vkMapMemory (device, sc->imageMemories[i], 0ULL, req.size, 0U, &pMap);
		}
		if (res != VK_SUCCESS || pMap == 0)
		{
			vkDestroySwapchainKHR (device, (VkSwapchainKHR) sc, 0);
			return (res != VK_SUCCESS) ? res : VK_ERROR_OUT_OF_DEVICE_MEMORY;
		}

		VkImageSubresource sub;
		sub.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		sub.mipLevel   = 0U;
		sub.arrayLayer = 0U;
		VkSubresourceLayout layout;
		vkGetImageSubresourceLayout (device, sc->images[i], &sub, &layout);

		sc->pCpuBase[i]    = (uint8_t *) pMap + layout.offset;
		sc->srcRowPitch[i] = (uint32_t) layout.rowPitch;
	}

	sc->bZeroCopy = 0;
	*pSwapchain   = (VkSwapchainKHR) sc;
	return VK_SUCCESS;
}

extern "C" VKAPI_ATTR void VKAPI_CALL
vkDestroySwapchainKHR (VkDevice device, VkSwapchainKHR swapchain,
		       const VkAllocationCallbacks *pAllocator)
{
	(void) pAllocator;
	TV3DCircleSwapchain *sc = (TV3DCircleSwapchain *) swapchain;
	if (sc == 0)
	{
		return;
	}
	for (uint32_t i = 0U; i < sc->imageCount; ++i)
	{
		if (sc->images[i] != VK_NULL_HANDLE)
		{
			vkDestroyImage (device, sc->images[i], 0);
		}
		if (sc->imageMemories[i] != VK_NULL_HANDLE)
		{
			vkFreeMemory (device, sc->imageMemories[i], 0);
		}
	}
	if (sc->sharedMemory != VK_NULL_HANDLE)
	{
		vkFreeMemory (device, sc->sharedMemory, 0);
	}
	free (sc);
}

extern "C" VKAPI_ATTR VkResult VKAPI_CALL
vkGetSwapchainImagesKHR (VkDevice device, VkSwapchainKHR swapchain,
			 uint32_t *pSwapchainImageCount, VkImage *pSwapchainImages)
{
	(void) device;
	const TV3DCircleSwapchain *sc = (const TV3DCircleSwapchain *) swapchain;
	if (sc == 0 || pSwapchainImageCount == 0)
	{
		return VK_ERROR_INITIALIZATION_FAILED;
	}
	if (pSwapchainImages == 0)
	{
		*pSwapchainImageCount = sc->imageCount;
		return VK_SUCCESS;
	}
	const uint32_t n = (*pSwapchainImageCount < sc->imageCount) ? *pSwapchainImageCount : sc->imageCount;
	for (uint32_t i = 0U; i < n; ++i)
	{
		pSwapchainImages[i] = sc->images[i];
	}
	*pSwapchainImageCount = n;
	return (n < sc->imageCount) ? VK_INCOMPLETE : VK_SUCCESS;
}

extern "C" VKAPI_ATTR VkResult VKAPI_CALL
vkAcquireNextImageKHR (VkDevice device, VkSwapchainKHR swapchain,
		       uint64_t timeout, VkSemaphore semaphore,
		       VkFence fence, uint32_t *pImageIndex)
{
	(void) device;
	(void) timeout;
	TV3DCircleSwapchain *sc = (TV3DCircleSwapchain *) swapchain;
	if (sc == 0 || pImageIndex == 0)
	{
		return VK_ERROR_OUT_OF_DATE_KHR;
	}

	const uint32_t idx = sc->nextIndex;
	sc->nextIndex = (idx + 1U) % sc->imageCount;
	*pImageIndex = idx;

	if (semaphore != VK_NULL_HANDLE || fence != VK_NULL_HANDLE)
	{
		VkSubmitInfo si;
		memset (&si, 0, sizeof (si));
		si.sType                = VK_STRUCTURE_TYPE_SUBMIT_INFO;
		si.signalSemaphoreCount = (semaphore != VK_NULL_HANDLE) ? 1U : 0U;
		si.pSignalSemaphores    = (semaphore != VK_NULL_HANDLE) ? &semaphore : 0;
		VkResult res = vkQueueSubmit (sc->queue, 1U, &si, fence);
		if (res != VK_SUCCESS)
		{
			return res;
		}
	}

	return VK_SUCCESS;
}

extern "C" VKAPI_ATTR VkResult VKAPI_CALL
vkQueuePresentKHR (VkQueue queue, const VkPresentInfoKHR *pPresentInfo)
{
	if (queue == VK_NULL_HANDLE || pPresentInfo == 0)
	{
		return VK_ERROR_INITIALIZATION_FAILED;
	}

	// Ensure GPU rendering into the backbuffer has completed in DRAM.
	VkResult res = vkQueueWaitIdle (queue);
	if (res != VK_SUCCESS)
	{
		return res;
	}

	for (uint32_t i = 0U; i < pPresentInfo->swapchainCount; ++i)
	{
		TV3DCircleSwapchain *sc = (TV3DCircleSwapchain *) pPresentInfo->pSwapchains[i];
		const uint32_t idx      = pPresentInfo->pImageIndices[i];
		VkResult itemRes        = VK_SUCCESS;

		if (sc == 0 || idx >= sc->imageCount)
		{
			itemRes = VK_ERROR_OUT_OF_DATE_KHR;
		}
		else
		{
			const uint32_t yOff = sc->bDoubleBuffered ? ((idx & 1U) * sc->height) : 0U;
			if (!sc->bZeroCopy && sc->pCpuBase[idx] != 0)
			{
				CopyLinearToFB (sc->pFB, sc->pCpuBase[idx],
						sc->width, sc->height,
						sc->srcRowPitch[idx], yOff);
			}
			if (sc->bDoubleBuffered)
			{
				sc->pFB->SetVirtualOffset (0U, yOff);
			}
			if (sc->presentMode == VK_PRESENT_MODE_FIFO_KHR)
			{
				sc->pFB->WaitForVerticalSync ();
			}
		}

		if (pPresentInfo->pResults != 0)
		{
			pPresentInfo->pResults[i] = itemRes;
		}
		if (itemRes != VK_SUCCESS)
		{
			res = itemRes;
		}
	}

	return res;
}

extern "C" int v3d_vk_swapchain_is_zero_copy (VkSwapchainKHR swapchain)
{
	const TV3DCircleSwapchain *sc = (const TV3DCircleSwapchain *) swapchain;
	return (sc != 0) ? sc->bZeroCopy : 0;
}

extern "C" void *v3d_vk_swapchain_get_backbuffer (VkSwapchainKHR swapchain,
						  uint32_t imageIndex,
						  uint32_t *outWidth,
						  uint32_t *outHeight,
						  uint32_t *outPitch)
{
	const TV3DCircleSwapchain *sc = (const TV3DCircleSwapchain *) swapchain;
	if (sc == 0 || imageIndex >= sc->imageCount)
	{
		return 0;
	}
	if (outWidth != 0)  { *outWidth  = sc->width; }
	if (outHeight != 0) { *outHeight = sc->height; }
	if (outPitch != 0)  { *outPitch  = sc->srcRowPitch[imageIndex]; }
	return sc->pCpuBase[imageIndex];
}

extern "C" PFN_vkVoidFunction v3d_vk_wsi_lookup_proc (const char *pName)
{
	if (pName == 0) { return 0; }
	if (strcmp (pName, "vkCreateCircleSurfaceEXT") == 0)
		return (PFN_vkVoidFunction) vkCreateCircleSurfaceEXT;
	if (strcmp (pName, "vkDestroySurfaceKHR") == 0)
		return (PFN_vkVoidFunction) vkDestroySurfaceKHR;
	if (strcmp (pName, "vkGetPhysicalDeviceSurfaceSupportKHR") == 0)
		return (PFN_vkVoidFunction) vkGetPhysicalDeviceSurfaceSupportKHR;
	if (strcmp (pName, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR") == 0)
		return (PFN_vkVoidFunction) vkGetPhysicalDeviceSurfaceCapabilitiesKHR;
	if (strcmp (pName, "vkGetPhysicalDeviceSurfaceFormatsKHR") == 0)
		return (PFN_vkVoidFunction) vkGetPhysicalDeviceSurfaceFormatsKHR;
	if (strcmp (pName, "vkGetPhysicalDeviceSurfacePresentModesKHR") == 0)
		return (PFN_vkVoidFunction) vkGetPhysicalDeviceSurfacePresentModesKHR;
	if (strcmp (pName, "vkCreateSwapchainKHR") == 0)
		return (PFN_vkVoidFunction) vkCreateSwapchainKHR;
	if (strcmp (pName, "vkDestroySwapchainKHR") == 0)
		return (PFN_vkVoidFunction) vkDestroySwapchainKHR;
	if (strcmp (pName, "vkGetSwapchainImagesKHR") == 0)
		return (PFN_vkVoidFunction) vkGetSwapchainImagesKHR;
	if (strcmp (pName, "vkAcquireNextImageKHR") == 0)
		return (PFN_vkVoidFunction) vkAcquireNextImageKHR;
	if (strcmp (pName, "vkQueuePresentKHR") == 0)
		return (PFN_vkVoidFunction) vkQueuePresentKHR;
	return 0;
}

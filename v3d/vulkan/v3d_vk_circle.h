//
// v3d_vk_circle.h
//
// Bare-metal Vulkan 1.3 static loader + Circle CBcmFrameBuffer WSI extension
// (VK_KHR_surface + VK_KHR_swapchain with zero-copy double-buffered VSync).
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
#ifndef _v3d_vk_circle_h
#define _v3d_vk_circle_h

#include <vulkan/vulkan.h>
#include <stdint.h>

#ifdef __cplusplus
class CBcmFrameBuffer;
extern "C" {
#else
typedef struct CBcmFrameBuffer CBcmFrameBuffer;
#endif

#define VK_EXT_CIRCLE_SURFACE_EXTENSION_NAME "VK_EXT_circle_surface"

typedef struct VkCircleSurfaceCreateInfoEXT
{
	VkStructureType   sType;
	const void       *pNext;
	uint32_t          flags;
	CBcmFrameBuffer  *pFrameBuffer;
} VkCircleSurfaceCreateInfoEXT;

// Create a VkSurfaceKHR bound to an initialized Circle CBcmFrameBuffer.
// For tear-free zero-copy double buffering, create the CBcmFrameBuffer with
// nDepth = 32 and bDoubleBuffered = TRUE.
VKAPI_ATTR VkResult VKAPI_CALL
vkCreateCircleSurfaceEXT (VkInstance instance,
			  const VkCircleSurfaceCreateInfoEXT *pCreateInfo,
			  const VkAllocationCallbacks *pAllocator,
			  VkSurfaceKHR *pSurface);

// Optional diagnostics & backbuffer access for drawing a tear-free HUD
// (e.g. FPS counter) onto the backbuffer before vkQueuePresentKHR().
int v3d_vk_swapchain_is_zero_copy (VkSwapchainKHR swapchain);
void *v3d_vk_swapchain_get_backbuffer (VkSwapchainKHR swapchain,
				       uint32_t imageIndex,
				       uint32_t *outWidth,
				       uint32_t *outHeight,
				       uint32_t *outPitch);

// Internal hook used by the static loader to look up Circle WSI entrypoints.
PFN_vkVoidFunction v3d_vk_wsi_lookup_proc (const char *pName);

#ifdef __cplusplus
}
#endif

#endif

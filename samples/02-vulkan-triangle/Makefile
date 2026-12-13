#
# Makefile — 02-vulkan-triangle: Bare-metal Vulkan 1.3 (Mesa v3dv) rotating triangle
#

CIRCLEV3DHOME = ../..
CIRCLEHOME    = $(CIRCLEV3DHOME)/libs/circle

OBJS = main.o kernel.o

LIBS = $(CIRCLEV3DHOME)/v3d/mesa/libv3d_mesa_bridge.a \
       $(CIRCLEV3DHOME)/v3d/libv3d.a \
       $(CIRCLEHOME)/lib/libcircle.a

include $(CIRCLEV3DHOME)/Rules.mk

INCLUDE += -I $(MESA_ROOT)/include -I $(CIRCLEV3DHOME)/v3d -I $(CIRCLEV3DHOME)/v3d/drm_shim
CFLAGS  += -Wall -Wextra -Wconversion -Wno-unused-parameter

# Wrap libvulkan_broadcom.a in --whole-archive so weak Vulkan entrypoints
# (vk_common_*, ver42_*, ver71_*, wsi_*) resolve to their implementations.
EXTRALIBS := --whole-archive $(MESA_BUILD)/src/broadcom/vulkan/libvulkan_broadcom.a --no-whole-archive \
	     $(LIBSTDCPP) $(LIBM) $(LIBC) $(LIBGCC)
LDFLAGS   += --allow-multiple-definition

-include $(DEPS)

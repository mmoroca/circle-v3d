#
# Makefile — 03-vulkan-cubes: Full-screen Vulkan 1.3 3D cubes (Circle WSI + Mesa v3dv)
#

CIRCLEV3DHOME = ../..
CIRCLEHOME    = $(CIRCLEV3DHOME)/libs/circle

OBJS = main.o kernel.o

LIBS = $(CIRCLEV3DHOME)/v3d/vulkan/libv3d_vk_circle.a \
       $(CIRCLEV3DHOME)/v3d/mesa/libv3d_mesa_bridge.a \
       $(CIRCLEV3DHOME)/v3d/libv3d.a \
       $(CIRCLEHOME)/lib/libcircle.a

include $(CIRCLEV3DHOME)/Rules.mk

INCLUDE += -isystem $(MESA_ROOT)/include -I $(CIRCLEV3DHOME)/v3d \
           -I $(CIRCLEV3DHOME)/v3d/drm_shim -I $(CIRCLEV3DHOME)/v3d/vulkan
CFLAGS  += -Wall -Wextra -Wconversion -Wno-unused-parameter

EXTRALIBS := --whole-archive $(MESA_BUILD)/src/broadcom/vulkan/libvulkan_broadcom.a --no-whole-archive \
	     $(LIBSTDCPP) $(LIBM) $(LIBC) $(LIBGCC)
LDFLAGS   += --allow-multiple-definition

-include $(DEPS)

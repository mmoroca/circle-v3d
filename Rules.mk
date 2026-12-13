#
# Rules.mk — Shared build rules for circle-v3d libraries, samples, and benchmark
#

ifndef CIRCLEV3DHOME
$(error CIRCLEV3DHOME must be set before including Rules.mk)
endif

-include $(CIRCLEV3DHOME)/Config.mk

CIRCLEHOME    ?= $(CIRCLEV3DHOME)/libs/circle
MESA_ROOT     ?= $(abspath $(CIRCLEV3DHOME)/build/mesa-src)
MESA_BUILD    ?= $(abspath $(CIRCLEV3DHOME)/build/mesa-vk)
MESA_GL_BUILD ?= $(abspath $(CIRCLEV3DHOME)/build/mesa-gl)

# Default to section GC for Mesa-linked kernels unless overridden by Config2.mk or CLI
GC_SECTIONS ?= 1

include $(CIRCLEHOME)/Rules.mk

# Make <v3d/...> headers available across all libraries, samples, and apps
INCLUDE += -I $(CIRCLEV3DHOME)

V3D_LIB        = $(CIRCLEV3DHOME)/v3d/libv3d.a
V3D_BRIDGE_LIB = $(CIRCLEV3DHOME)/v3d/mesa/libv3d_mesa_bridge.a
V3D_VK_LIB     = $(CIRCLEV3DHOME)/v3d/vulkan/libv3d_vk_circle.a
V3D_GL_LIB     = $(CIRCLEV3DHOME)/v3d/gl/libv3d_gl_circle.a

LIBC      = "$(shell $(CC) $(ARCHCPU) -print-file-name=libc.a)"
LIBSTDCPP = "$(shell $(CPP) $(ARCHCPU) -print-file-name=libstdc++.a)"

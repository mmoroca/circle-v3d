#
# Makefile — libv3d_vk_circle.a (Static Vulkan 1.3 loader + Circle WSI swapchain)
#

CIRCLEV3DHOME = ../..

all: libv3d_vk_circle.a

include $(CIRCLEV3DHOME)/Rules.mk

ifneq ($(filter 4 5,$(strip $(RASPPI))),)
OBJS = v3d_vk_loader_gen.o v3d_vk_wsi.o
endif

INCLUDE += -I . -I .. -I ../drm_shim -isystem ../drm_shim/include \
           -isystem ../drm_shim/posix_include -isystem $(MESA_ROOT)/include
CFLAGS  += -Wall -Wextra -Wconversion -Wno-unused-parameter

libv3d_vk_circle.a: $(OBJS)
	@echo "  AR    $@"
	@rm -f $@
	@$(AR) cr $@ $(OBJS)

-include $(DEPS)

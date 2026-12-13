#
# Makefile — libv3d.a (Native bare-metal Broadcom V3D 4.2 / 7.1 GPU driver)
#

CIRCLEV3DHOME = ..

all: libv3d.a

include $(CIRCLEV3DHOME)/Rules.mk

ifneq ($(filter 4 5,$(strip $(RASPPI))),)
OBJS = v3d_device.o v3d_rcl.o v3d_perf_hud.o
endif

INCLUDE += -I .
CFLAGS  += -Wall -Wextra -Wconversion -Wno-unused-parameter

libv3d.a: $(OBJS)
	@echo "  AR    $@"
	@rm -f $@
	@$(AR) cr $@ $(OBJS)

-include $(DEPS)

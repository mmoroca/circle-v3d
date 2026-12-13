#
# Makefile — libv3d_mesa_bridge.a (DRM shim + Circle backend + POSIX runtime bridge)
#

CIRCLEV3DHOME = ../..

all: libv3d_mesa_bridge.a

include $(CIRCLEV3DHOME)/Rules.mk

ifneq ($(filter 4 5,$(strip $(RASPPI))),)
OBJS = ../drm_shim/v3d_drm_shim.o \
       ../drm_shim/v3d_drm_circle.o \
       v3d_posix_shim.o
endif

INCLUDE += -I .. -I ../drm_shim -isystem ../drm_shim/include \
           -isystem ../drm_shim/posix_include
DEFINE  += -D_GNU_SOURCE -D_POSIX_THREADS=1 -D_POSIX_BARRIERS=1 \
           -D_POSIX_READER_WRITER_LOCKS=1 -D_POSIX_SPIN_LOCKS=1 \
           -D_POSIX_TIMEOUTS=1 -D_POSIX_TIMERS=1 -D_POSIX_MONOTONIC_CLOCK=1 \
           -D_UNIX98_THREAD_MUTEX_ATTRIBUTES=1
CFLAGS  += -Wall -Wextra -Wconversion -Wno-unused-parameter

libv3d_mesa_bridge.a: $(OBJS)
	@echo "  AR    $@"
	@rm -f $@
	@$(AR) cr $@ $(OBJS)

clean-bridge:
	rm -f $(OBJS) libv3d_mesa_bridge.a ../drm_shim/*.d *.d

-include $(DEPS)

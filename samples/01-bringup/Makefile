#
# Makefile — 01-bringup: Native V3D 4.2/7.1 MMU, IRQ & RCL bring-up self-test
#

CIRCLEV3DHOME = ../..
CIRCLEHOME    = $(CIRCLEV3DHOME)/libs/circle

OBJS = main.o kernel.o

LIBS = $(CIRCLEV3DHOME)/v3d/libv3d.a \
       $(CIRCLEHOME)/lib/libcircle.a

include $(CIRCLEV3DHOME)/Rules.mk

CFLAGS += -Wall -Wextra -Wconversion -Wno-unused-parameter

-include $(DEPS)

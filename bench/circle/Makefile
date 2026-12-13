#
# Makefile — Circle Bare-Metal 5-Scene OpenGL ES 3.0 3D Benchmark
#            (shares ../bench_core.cpp identically with ../linux/)
#

CIRCLEV3DHOME = ../..
CIRCLEHOME    = $(CIRCLEV3DHOME)/libs/circle

OBJS = main.o kernel.o ../bench_core.o

LIBS = $(CIRCLEV3DHOME)/v3d/gl/libv3d_gl_circle.a \
       $(CIRCLEV3DHOME)/v3d/mesa/libv3d_mesa_bridge.a \
       $(CIRCLEV3DHOME)/v3d/libv3d.a \
       $(CIRCLEHOME)/lib/usb/libusb.a \
       $(CIRCLEHOME)/lib/input/libinput.a \
       $(CIRCLEHOME)/lib/fs/libfs.a \
       $(CIRCLEHOME)/lib/libcircle.a

include $(CIRCLEV3DHOME)/Rules.mk

# Prepend Mesa's modern Khronos EGL/GLES3 headers BEFORE Circle's legacy VC4 headers!
INCLUDE  := -I $(MESA_ROOT)/include -I .. -I $(CIRCLEV3DHOME) -I $(CIRCLEV3DHOME)/v3d \
            -I $(CIRCLEV3DHOME)/v3d/drm_shim -I $(CIRCLEV3DHOME)/v3d/gl $(INCLUDE)
CFLAGS   += -Wall -Wextra -Wconversion -Wno-unused-parameter -D__unix__=1 $(EXTRA_DEFS)
CPPFLAGS += -Wall -Wextra -Wconversion -Wno-unused-parameter -D__unix__=1 $(EXTRA_DEFS)

EXTRALIBS := --whole-archive $(MESA_GL_BUILD)/libmesa_v3d_gl.a --no-whole-archive \
	     $(LIBSTDCPP) $(LIBM) $(LIBC) $(LIBGCC)
LDFLAGS   += --allow-multiple-definition

clean-all: clean
	rm -f ../bench_core.o ../bench_core.d

-include $(DEPS)

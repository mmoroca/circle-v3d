#
# Makefile — Native Linux 5-Scene OpenGL ES 3.0 3D Benchmark
#            Compiles the EXACT same ../bench_core.cpp as Circle bare-metal!
#
# Targets:
#   make drm    -> v3d_bench_drm (KMS/DRM + GBM + EGL, zero compositor overhead;
#                                 run from TTY console on Raspberry Pi OS)
#   make x11    -> v3d_bench_x11 (X11 + EGL window; run on desktop)
#   make all    -> builds both targets
#
# Raspberry Pi OS packages:
#   sudo apt install build-essential pkg-config libdrm-dev libgbm-dev libegl-dev libgles2-dev libx11-dev
#

CXX      ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wconversion -Wno-unused-parameter -I..

DRM_CFLAGS := $(shell pkg-config --cflags libdrm gbm egl glesv2)
DRM_LIBS   := $(shell pkg-config --libs   libdrm gbm egl glesv2) -lm

X11_CFLAGS := $(shell pkg-config --cflags x11 egl glesv2)
X11_LIBS   := $(shell pkg-config --libs   x11 egl glesv2) -lm

.PHONY: all drm x11 clean

all: drm x11

drm: v3d_bench_drm
x11: v3d_bench_x11

v3d_bench_drm: linux_main.cpp ../bench_core.cpp ../bench_core.h
	$(CXX) $(CXXFLAGS) -DBENCH_BACKEND_DRM $(DRM_CFLAGS) linux_main.cpp ../bench_core.cpp -o $@ $(DRM_LIBS)

v3d_bench_x11: linux_main.cpp ../bench_core.cpp ../bench_core.h
	$(CXX) $(CXXFLAGS) -DBENCH_BACKEND_X11 $(X11_CFLAGS) linux_main.cpp ../bench_core.cpp -o $@ $(X11_LIBS)

clean:
	rm -f v3d_bench_drm v3d_bench_x11

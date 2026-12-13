#
# Makefile — Top-level orchestrator for circle-v3d
#

CIRCLEV3DHOME := $(CURDIR)

ifeq ($(wildcard Config.mk),)
ifneq ($(filter-out help clean mrproper test-host,$(MAKECMDGOALS)),)
$(error Config.mk not found. Run ./configure -r 4 (or -r 5) first)
endif
endif

-include Config.mk

CIRCLEHOME    ?= $(CIRCLEV3DHOME)/libs/circle
MESA_ROOT     ?= $(CIRCLEV3DHOME)/build/mesa-src
MESA_BUILD    ?= $(CIRCLEV3DHOME)/build/mesa-vk
MESA_GL_BUILD ?= $(CIRCLEV3DHOME)/build/mesa-gl

VK_ARCHIVE := $(MESA_BUILD)/src/broadcom/vulkan/libvulkan_broadcom.a
GL_ARCHIVE := $(MESA_GL_BUILD)/libmesa_v3d_gl.a

MESA_SCRIPT_ARGS = \
	--prefix "$(PREFIX64)" \
	--mesa-dir "$(MESA_ROOT)" \
	--vk-build "$(MESA_BUILD)" \
	--gl-build "$(MESA_GL_BUILD)" \
	$(if $(strip $(PYTHON3_BIN)),--python "$(PYTHON3_BIN)",)

.PHONY: all mesa circle v3d samples bench test-host clean mrproper clean-mesa help

all: mesa circle v3d samples bench

mesa: $(VK_ARCHIVE) $(GL_ARCHIVE)

$(VK_ARCHIVE) $(GL_ARCHIVE):
	./scripts/build-mesa.sh $(MESA_SCRIPT_ARGS)

circle:
	$(MAKE) -C $(CIRCLEHOME)/lib
	$(MAKE) -C $(CIRCLEHOME)/lib/usb
	$(MAKE) -C $(CIRCLEHOME)/lib/input
	$(MAKE) -C $(CIRCLEHOME)/lib/fs

v3d: mesa circle
	$(MAKE) -C v3d
	$(MAKE) -C v3d/mesa
	$(MAKE) -C v3d/vulkan
	$(MAKE) -C v3d/gl

samples: v3d
	$(MAKE) -C samples/01-bringup
	$(MAKE) -C samples/02-vulkan-triangle
	$(MAKE) -C samples/03-vulkan-cubes
	$(MAKE) -C samples/04-gles-cubes

bench: v3d
	$(MAKE) -C bench/circle

test-host:
	g++ -std=c++17 -O2 -Wall -Wextra -Wconversion -Wno-unused-parameter \
		-I v3d/drm_shim -isystem v3d/drm_shim/include \
		v3d/drm_shim/test_drm_shim.cpp v3d/drm_shim/v3d_drm_shim.cpp \
		-o v3d/drm_shim/test_drm_shim
	./v3d/drm_shim/test_drm_shim

clean:
	$(MAKE) -C v3d clean
	$(MAKE) -C v3d/mesa clean-bridge
	$(MAKE) -C v3d/vulkan clean
	$(MAKE) -C v3d/gl clean
	$(MAKE) -C samples/01-bringup clean
	$(MAKE) -C samples/02-vulkan-triangle clean
	$(MAKE) -C samples/03-vulkan-cubes clean
	$(MAKE) -C samples/04-gles-cubes clean
	$(MAKE) -C bench/circle clean-all
	rm -f v3d/drm_shim/test_drm_shim

mrproper: clean
	$(MAKE) -C $(CIRCLEHOME)/lib clean
	$(MAKE) -C $(CIRCLEHOME)/lib/usb clean
	$(MAKE) -C $(CIRCLEHOME)/lib/input clean
	$(MAKE) -C $(CIRCLEHOME)/lib/fs clean

clean-mesa:
	rm -rf "$(MESA_BUILD)" "$(MESA_GL_BUILD)" v3d/mesa/stub_libs v3d/mesa/circle-aarch64.ini

help:
	@echo "circle-v3d targets:"
	@echo "  ./configure -r <4|5> [-p <prefix>]  Configure Circle & V3D for Pi 4 or Pi 5"
	@echo "  make                                Build everything (mesa, circle, v3d, samples, bench)"
	@echo "  make mesa                           Fetch, patch, and build static Mesa v3dv + Gallium v3d"
	@echo "  make circle                         Build Circle core libraries (lib, usb, input, fs)"
	@echo "  make v3d                            Build V3D driver, DRM/POSIX bridge, Vulkan & EGL libs"
	@echo "  make samples                        Build all 4 bare-metal 3D samples"
	@echo "  make bench                          Build 5-scene OpenGL ES 3.0 benchmark (bench/circle)"
	@echo "  make test-host                      Build & run host DRM shim unit test"
	@echo "  make clean                          Clean V3D libraries, samples, and benchmark"
	@echo "  make mrproper                       Clean everything including Circle libraries (keeps Mesa)"
	@echo "  make clean-mesa                     Remove static Mesa build directories"

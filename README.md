# circle-v3d — Bare-Metal Vulkan 1.3 & OpenGL ES 3.1 / OpenGL for Raspberry Pi 4 & 5

*(Versión en español: [README.es.md](README.es.md))*

`circle-v3d` brings full hardware-accelerated 3D graphics (**Vulkan 1.3**, **OpenGL ES 3.1**, **OpenGL**, and **EGL 1.5**) to bare-metal [Circle](https://github.com/rsta2/circle) applications on **Raspberry Pi 4 / Pi 400 (BCM2711, V3D 4.2)** and **Raspberry Pi 5 / Pi 500 (BCM2712, V3D 7.1)** — with no Linux kernel, no display server, and no LLVM dependency.

Like [circle-stdlib](https://github.com/smuehlst/circle-stdlib), `circle-v3d` tracks upstream `rsta2/circle` as a clean Git submodule (`libs/circle`) with **zero patches to Circle**. It provides a native bare-metal V3D kernel driver (`CV3DDevice`) and a lightweight `libdrm` / syncobj / PRIME / POSIX bridge that statically links upstream **Mesa `v3dv` (Vulkan 1.3)** and **Mesa Gallium `v3d` (OpenGL ES 3.1 / OpenGL)** directly into the AArch64 Circle kernel image.

---

## Status

| Target / Subsystem | Status | Notes |
|---|---|---|
| **Pi 4 / Pi 400 (V3D 4.2, AArch64)** | **Verified on real hardware (Pi 4B & Pi 400)** | MMU, BOs, GIC IRQs, BCL/RCL, TFU mipmaps, 0 MMU faults |
| **Pi 5 (V3D 7.1, AArch64)** | **Verified on real Pi 5 (`V3D 7.1.7.0`, `1209.6 pts`)** | Requires `[pi5] framebuffer_depth=32` + `framebuffer_ignore_alpha=1` in `config.txt` for 32-bit zero-copy (auto-falls back to 16-bit RGB565 copy otherwise) |
| **Vulkan 1.3 (`v3dv` + Circle WSI)** | **Verified on Pi 400** | Static 215-entrypoint loader, zero-copy `VK_KHR_swapchain` |
| **OpenGL ES 3.1 / OpenGL (`v3d` + Circle EGL 1.5)** | **Verified on Pi 4B & Pi 400** | On-device GLSL ES 3.00 → NIR → VIR → QPU (~47 ms), zero-copy scanout, hardware TFU mipmaps |
| **Performance Monitor HUD (`CV3DPerfHud`)** | **Verified on Pi 400** | Tear-free FPS, 1% min, CPU/GPU ms, ARM/V3D MHz, SoC °C, RAM, MMU faults, 64-frame sparkline |
| **5-Scene Portable Benchmark (`bench/`)** | **Verified on Pi 4B & Pi 400 (Bare-Metal & Linux)** | Identical `bench_core.cpp` compiled for Circle and Linux (DRM/GBM & X11) |

---

## Architecture

```
+-------------------------------------------------------------------+
|  Application (Standard <vulkan/vulkan.h> or <EGL/egl.h>+<GLES3>)  |
+-----------------------------+-------------------------------------+
|  v3d/vulkan/                |  v3d/gl/                            |
|  Circle Vulkan 1.3 loader   |  Circle EGL 1.5 + Mesa Gallium glue |
|  & zero-copy WSI swapchain  |  (v3d_egl_circle, v3d_gl_mesa_glue) |
+-----------------------------+-------------------------------------+
|  Static Mesa 27 (no LLVM) — built via scripts/build-mesa.sh       |
|  libvulkan_broadcom.a (v3dv) | libmesa_v3d_gl.a (Gallium v3d+GLSL)|
+-------------------------------------------------------------------+
|  v3d/drm_shim/ + v3d/mesa/  (libv3d_mesa_bridge.a)                |
|  drmIoctl, drmSyncobj (binary+timeline), PRIME FD, POSIX/TLS shim |
+-------------------------------------------------------------------+
|  v3d/  (libv3d.a) — Native Bare-Metal V3D Driver                  |
|  CV3DDevice: V3D 4.2/7.1 MMU, BOs, GIC IRQs, BCL+RCL/TFU/CSD, HUD |
+-------------------------------------------------------------------+
|  libs/circle (unmodified upstream rsta2/circle submodule)         |
+-------------------------------------------------------------------+
```

---

## Real Hardware Benchmark: Bare-Metal vs Linux (Raspberry Pi 400)

Measured on the **exact same Raspberry Pi 400** (`V3D 4.2.14.0`, `ARM 1800 MHz`, `V3D 500 MHz`) at identical **`1920×1080@32`** resolution (`disable_overscan=1`), **VSync OFF**, **HUD OFF**, running the exact same [bench/bench_core.cpp](bench/bench_core.cpp) (0.5 s warmup + 5.0 s measured per scene):

- **Circle Bare-Metal:** OpenGL ES 3.1 Mesa `27.0.0-devel` (`5719eb72fd`), zero-copy linear double-buffered scanout, synchronous flush per frame, `0` MMU faults.
- **Raspberry Pi OS (Debian 13 Trixie arm64, kernel `6.18.60`):** OpenGL ES 3.1 Mesa `26.2.7`, direct DRM/KMS + GBM console (no X11/Wayland compositor), `performance` CPU governor, asynchronous 3-buffer UIF-tiled scanout.

| Scene | Circle Bare-Metal (1080p) | Linux DRM/KMS (1080p) | Comparison |
|---|---:|---:|---|
| **S1: DrawCalls** *(256 lit cubes)* | `144.3 FPS` (`1%L 120.9`)<br>**`CPU 1.14 ms`** · `GPU 5.67 ms` | `179.9 FPS` (`1%L 168.9`)<br>`CPU 1.27 ms` · `GPU 4.29 ms` | **−10.2% CPU time** in Bare-Metal; Linux async pipelining + UIF scanout leads total FPS |
| **S2: HighPoly** *(65,536-tri torus knot)* | `69.2 FPS` (`1%L 55.0`)<br>**`CPU 0.05 ms`** · `GPU 14.28 ms` | `76.3 FPS` (`1%L 62.8`)<br>`CPU 0.09 ms` · `GPU 13.02 ms` | **−44% CPU time** in Bare-Metal; 90.7% of Linux FPS |
| **S3: Fillrate** *(8× alpha mip quads)* | `13.1 FPS` (`1%L 12.8`)<br>`CPU 0.12 ms` · `GPU 76.14 ms` | `13.6 FPS` (`1%L 13.5`)<br>`CPU 0.09 ms` · `GPU 73.56 ms` | **96.3%** of Linux (linear vs UIF-tiled scanout) |
| **S4: FragALU** *(2-light 3-oct FBM)* | `8.6 FPS` (`1%L 8.5`)<br>`CPU 0.14 ms` · **`GPU 115.34 ms`** | `8.7 FPS` (`1%L 8.7`)<br>`CPU 0.07 ms` · **`GPU 115.14 ms`** | **`99.8%` identical** — proves full 100% native V3D QPU throughput |
| **S5: GameScene** *(Terrain + 36 cubes + sky)* | `55.5 FPS` (`1%L 52.2`)<br>**`CPU 0.24 ms`** · `GPU 17.66 ms` | `57.3 FPS` (`1%L 56.5`)<br>`CPU 0.29 ms` · `GPU 17.16 ms` | **−17% CPU time**, **96.9%** of Linux FPS |
| **Composite Score** *(GeomMean FPS × 10)* | **`362.6 pts`** | **`392.1 pts`** | **92.5%** of Linux (with sync 2-buf linear vs async 3-buf UIF) |
| **SoC Temperature** | **`28.2 – 30.1 °C`** | `34.1 – 35.1 °C` | **~5 °C cooler** (no OS background tasks) |
| **Cold Boot to 3D** | **`< 1 s`** | `~18 s` | **~18× faster boot** |

---

## Repository Layout

- `libs/circle/` — Upstream [rsta2/circle](https://github.com/rsta2/circle) Git submodule (unmodified; includes PR #790 `.tbss` linker script fix)
- `v3d/` — Native V3D 4.2/7.1 driver (`v3d_device.{h,cpp}`, `v3d_regs.h`, `v3d_uapi.h`, `v3d_rcl.{h,cpp}`, `v3d_perf_hud.{h,cpp}`)
- `v3d/drm_shim/` — Bare-metal `libdrm`, `drmSyncobj`, PRIME FD, minimal POSIX compat headers, and host unit test (`test_drm_shim.cpp`)
- `v3d/mesa/` — POSIX/TLS shim (`v3d_posix_shim.cpp`), Meson cross-file template (`circle-aarch64.ini.in`), compiler wrappers, and `patches/0001-circle-baremetal-v3dv-static.patch`
- `v3d/vulkan/` — Static Vulkan 1.3 C loader generator (`gen_vk_loader.py`) & zero-copy Circle WSI swapchain (`v3d_vk_wsi.cpp`)
- `v3d/gl/` — Bare-metal EGL 1.5 (`v3d_egl_circle.cpp`) & Gallium `v3d` C11 glue (`v3d_gl_mesa_glue.c`)
- `samples/01-bringup/` — Native V3D MMU, IRQ & RCL bring-up self-test
- `samples/02-vulkan-triangle/` — Vulkan 1.3 rotating triangle
- `samples/03-vulkan-cubes/` — Vulkan 1.3 5× 3D lit cubes with zero-copy swapchain
- `samples/04-gles-cubes/` — OpenGL ES 3.1 5× 3D lit cubes with USB keyboard/mouse & Perf HUD
- `bench/` — Portable 5-scene OpenGL ES 3.0 benchmark (`bench_core.{h,cpp}`, `circle/`, `linux/`)
- `scripts/` — `build-mesa.sh`, `make-sd-image.sh`, `update-sd.sh`

---

## Quick Start (Linux x86_64 host)

### 1. Prerequisites

- An `aarch64-none-elf-` bare-metal GCC toolchain
- Host tools: `git`, `meson`, `ninja`, `pkg-config`, `bison`, `flex`, `python3` with `mako` and `pyyaml`

### 2. Clone, Configure, and Build Everything

```bash
git clone --recursive https://github.com/mmoroca/circle-v3d.git
cd circle-v3d

# Configure for Raspberry Pi 4 / Pi 400 (-r 4) or Raspberry Pi 5 (-r 5).
# This automatically configures libs/circle/Config.mk and libs/circle/Config2.mk
# (KERNEL_MAX_SIZE=32 MiB, KERNEL_STACK_SIZE=2 MiB, DEPTH=32, GC_SECTIONS=1).
./configure -r 4 -p aarch64-none-elf-

# Fetch & build static Mesa (once), Circle libs, V3D libs, all samples, and bench/circle:
make -j"$(nproc)"
```

*(Run `./configure --help` for custom toolchain prefixes, Mesa paths, or `--python` virtualenv. Run `make help` to see individual build targets such as `make mesa`, `make circle`, `make v3d`, `make samples`, `make bench`, `make test-host`.)*

When switching between Raspberry Pi 4 (`-r 4`) and Raspberry Pi 5 (`-r 5`), run:
```bash
./configure -r 5 -p aarch64-none-elf-
make mrproper
make -j"$(nproc)"
```
*(Static Mesa archives in `build/mesa-vk` and `build/mesa-gl` include both V3D 4.2 and V3D 7.1 backends and do not need to be rebuilt when switching between Pi 4 and Pi 5.)*

### 3. Deploy to SD Card

Update a mounted FAT32 SD partition (auto-installs firmware & `config.txt` on first run):

```bash
./scripts/update-sd.sh \
  --sd /run/media/$USER/disk \
  --pi4-kernel bench/circle/kernel8-rpi4.img \
  --pi5-kernel bench/circle/kernel_2712.img
```

Or generate a standalone bootable SD image (`build/circle-v3d-sd.img`):

```bash
./scripts/make-sd-image.sh \
  --pi4-kernel bench/circle/kernel8-rpi4.img \
  --pi5-kernel bench/circle/kernel_2712.img
```

**Important `config.txt` notes:**
- Add `disable_overscan=1` for native edge-to-edge `1920×1080` HDMI output.
- On **Raspberry Pi 5**, `update-sd.sh` / `make-sd-image.sh` automatically add:
  ```ini
  [pi5]
  kernel=kernel_2712.img
  framebuffer_depth=32
  framebuffer_ignore_alpha=1
  ```
  Without those two lines, Pi 5 firmware allocates a 16-bit RGB565 framebuffer (Circle Issue #511) and `v3d_egl_circle` automatically falls back to software RGB565 conversion.

### 4. Run the Companion Linux Benchmark (Raspberry Pi OS)

```bash
cd bench/linux
make all
echo performance | sudo tee /sys/devices/system/cpu/cpu*/cpufreq/scaling_governor
# Console TTY (stop desktop manager first for DRM master):
./v3d_bench_drm --vsync 0
# Or inside X11/XWayland desktop:
./v3d_bench_x11 --width 1920 --height 1080 --vsync 0
```

---

## Interactive Controls (`bench/circle` & `samples/04-gles-cubes`)

| Key / Input | Action |
|---|---|
| `B` | Run full 5-scene auto-benchmark (VSync OFF, HUD OFF) and show summary table |
| `1` – `5` / `N` / `P` | Select scene (DrawCalls / HighPoly / Fillrate / FragALU / GameScene) |
| `H` | Toggle performance HUD (`cmdline.txt`: `v3dhud=0` boots full-screen) |
| `V` | Toggle VSync (`FIFO` 60 Hz vs `UNCAPPED`) |
| `T` | Toggle ARM CPU clock (`Turbo` vs `Low`) |
| `Space` | Pause / resume animation |
| `R` | Reset camera |
| `Mouse drag` / `Wheel` | Orbit camera / zoom |
| `Ctrl+Alt+Del` | Clean reboot |

*(Optional `cmdline.txt` flags: `v3dhud=0` starts with HUD hidden; `v3dbench=1` runs the 5-scene benchmark automatically on boot.)*

---

## License

- `circle-v3d` driver, bridge, WSI, EGL, samples, and benchmark: **GPL-3.0-or-later** (see [LICENSE](LICENSE)).
- [Circle](https://github.com/rsta2/circle): **GPL-3.0-or-later**.
- [Mesa](https://mesa3d.org/) (`v3dv`, Gallium `v3d`, NIR, GLSL): **MIT**.
- V3D hardware register definitions and power sequences derived from Linux `drivers/gpu/drm/v3d/` (**GPL-2.0+**).

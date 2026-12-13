# circle-v3d — Vulkan 1.3 y OpenGL ES 3.1 / OpenGL Bare-Metal para Raspberry Pi 4 y 5

*(English version: [README.md](README.md))*

`circle-v3d` añade aceleración 3D completa por hardware (**Vulkan 1.3**, **OpenGL ES 3.1**, **OpenGL** y **EGL 1.5**) a aplicaciones bare-metal de [Circle](https://github.com/rsta2/circle) en **Raspberry Pi 4 / Pi 400 (BCM2711, V3D 4.2)** y **Raspberry Pi 5 / Pi 500 (BCM2712, V3D 7.1)** — sin kernel Linux, sin servidor gráfico y sin LLVM.

Al igual que [circle-stdlib](https://github.com/smuehlst/circle-stdlib), `circle-v3d` incluye `rsta2/circle` upstream como un submódulo Git limpio (`libs/circle`) **sin ningún parche sobre Circle**. Aporta un driver nativo bare-metal para la GPU V3D (`CV3DDevice`) y un puente ligero `libdrm` / syncobj / PRIME / POSIX que enlaza estáticamente **Mesa `v3dv` (Vulkan 1.3)** y **Mesa Gallium `v3d` (OpenGL ES 3.1 / OpenGL)** directamente dentro de la imagen del kernel AArch64 de Circle.

---

## Estado actual

| Objetivo / Subsistema | Estado | Notas |
|---|---|---|
| **Pi 4 / Pi 400 (V3D 4.2, AArch64)** | **Verificado en hardware real (Pi 4B y Pi 400)** | MMU, BOs, IRQs GIC, BCL/RCL, mipmaps TFU, 0 fallos MMU |
| **Pi 5 (V3D 7.1, AArch64)** | **Verificado en Pi 5 real (`V3D 7.1.7.0`, `1209,6 pts`)** | Requiere `[pi5] framebuffer_depth=32` + `framebuffer_ignore_alpha=1` en `config.txt` para zero-copy de 32 bits (fallback automático a RGB565 de 16 bits si faltan) |
| **Vulkan 1.3 (`v3dv` + Circle WSI)** | **Verificado en Pi 400** | Cargador estático de 215 funciones, `VK_KHR_swapchain` zero-copy |
| **OpenGL ES 3.1 / OpenGL (`v3d` + Circle EGL 1.5)** | **Verificado en Pi 4B y Pi 400** | Compilación en placa GLSL ES 3.00 → NIR → VIR → QPU (~47 ms), scanout zero-copy, mipmaps TFU por hardware |
| **HUD de rendimiento (`CV3DPerfHud`)** | **Verificado en Pi 400** | FPS, mínimo, CPU/GPU ms, ARM/V3D MHz, °C SoC, RAM, fallos MMU y gráfica de 64 frames |
| **Benchmark portable de 5 escenas (`bench/`)** | **Verificado en Pi 4B y Pi 400 (Bare-Metal y Linux)** | Mismo `bench_core.cpp` compilado para Circle y Linux (DRM/GBM y X11) |

---

## Arquitectura

```
+-------------------------------------------------------------------+
|  Aplicación (<vulkan/vulkan.h> o <EGL/egl.h> + <GLES3/gl3.h>)     |
+-----------------------------+-------------------------------------+
|  v3d/vulkan/                |  v3d/gl/                            |
|  Cargador Vulkan 1.3        |  EGL 1.5 Circle + puente Gallium    |
|  y swapchain WSI zero-copy  |  (v3d_egl_circle, v3d_gl_mesa_glue) |
+-----------------------------+-------------------------------------+
|  Mesa 27 estático (sin LLVM) — compilado con scripts/build-mesa.sh|
|  libvulkan_broadcom.a (v3dv) | libmesa_v3d_gl.a (Gallium v3d+GLSL)|
+-------------------------------------------------------------------+
|  v3d/drm_shim/ + v3d/mesa/  (libv3d_mesa_bridge.a)                |
|  drmIoctl, drmSyncobj (binario+timeline), PRIME FD, POSIX/TLS shim|
+-------------------------------------------------------------------+
|  v3d/  (libv3d.a) — Driver nativo bare-metal V3D                  |
|  CV3DDevice: MMU V3D 4.2/7.1, BOs, IRQs GIC, BCL+RCL/TFU/CSD, HUD |
+-------------------------------------------------------------------+
|  libs/circle (submódulo rsta2/circle upstream sin modificaciones) |
+-------------------------------------------------------------------+
```

---

## Benchmark real en hardware: Bare-Metal vs Linux (Raspberry Pi 400)

Medido en la **misma Raspberry Pi 400** (`V3D 4.2.14.0`, `ARM 1800 MHz`, `V3D 500 MHz`) a idéntica resolución **`1920×1080@32`** (`disable_overscan=1`), **VSync OFF**, **HUD OFF**, ejecutando exactamente el mismo [bench/bench_core.cpp](bench/bench_core.cpp) (`0,5 s` de calentamiento + `5,0 s` medidos por escena):

- **Circle Bare-Metal:** OpenGL ES 3.1 Mesa `27.0.0-devel` (`5719eb72fd`), scanout lineal zero-copy en doble buffer, sincronización por frame, `0` fallos de MMU.
- **Raspberry Pi OS (Debian 13 Trixie arm64, kernel `6.18.60`):** OpenGL ES 3.1 Mesa `26.2.7`, consola directa DRM/KMS + GBM (sin compositor X11/Wayland), gobernador `performance`, triple buffer asíncrono con scanout tiled UIF.

| Escena | Circle Bare-Metal (1080p) | Linux DRM/KMS (1080p) | Comparativa |
|---|---:|---:|---|
| **S1: DrawCalls** *(256 cubos iluminados)* | `144,3 FPS` (`1%L 120,9`)<br>**`CPU 1,14 ms`** · `GPU 5,67 ms` | `179,9 FPS` (`1%L 168,9`)<br>`CPU 1,27 ms` · `GPU 4,29 ms` | **−10,2 % tiempo de CPU** en Bare-Metal; Linux lidera en FPS totales por pipelining asíncrono + UIF |
| **S2: HighPoly** *(nudo toroidal 65 536 tris)* | `69,2 FPS` (`1%L 55,0`)<br>**`CPU 0,05 ms`** · `GPU 14,28 ms` | `76,3 FPS` (`1%L 62,8`)<br>`CPU 0,09 ms` · `GPU 13,02 ms` | **−44 % tiempo de CPU** en Bare-Metal; 90,7 % de los FPS de Linux |
| **S3: Fillrate** *(8× quads alfa mip)* | `13,1 FPS` (`1%L 12,8`)<br>`CPU 0,12 ms` · `GPU 76,14 ms` | `13,6 FPS` (`1%L 13,5`)<br>`CPU 0,09 ms` · `GPU 73,56 ms` | **96,3 %** de Linux (scanout lineal frente a tiled UIF) |
| **S4: FragALU** *(FBM 3 octavas, 2 luces)* | `8,6 FPS` (`1%L 8,5`)<br>`CPU 0,14 ms` · **`GPU 115,34 ms`** | `8,7 FPS` (`1%L 8,7`)<br>`CPU 0,07 ms` · **`GPU 115,14 ms`** | **`99,8 %` idénticos** — demuestra el 100 % del rendimiento nativo de los QPU V3D |
| **S5: GameScene** *(Terreno + 36 cubos + cielo)* | `55,5 FPS` (`1%L 52,2`)<br>**`CPU 0,24 ms`** · `GPU 17,66 ms` | `57,3 FPS` (`1%L 56,5`)<br>`CPU 0,29 ms` · `GPU 17,16 ms` | **−17 % tiempo de CPU**, **96,9 %** de los FPS de Linux |
| **Puntuación compuesta** *(Media geom. FPS × 10)* | **`362,6 pts`** | **`392,1 pts`** | **92,5 %** de Linux (síncrono 2-buf lineal vs asíncrono 3-buf UIF) |
| **Temperatura del SoC** | **`28,2 – 30,1 °C`** | `34,1 – 35,1 °C` | **~5 °C más fresco** (sin procesos de fondo del SO) |
| **Arranque en frío hasta 3D** | **`< 1 s`** | `~18 s` | **~18× arranque más rápido** |

---

## Estructura del repositorio

- `libs/circle/` — Submódulo Git oficial [rsta2/circle](https://github.com/rsta2/circle) sin modificaciones (incluye el arreglo `.tbss` del PR #790)
- `v3d/` — Driver nativo V3D 4.2/7.1 (`v3d_device.{h,cpp}`, `v3d_regs.h`, `v3d_uapi.h`, `v3d_rcl.{h,cpp}`, `v3d_perf_hud.{h,cpp}`)
- `v3d/drm_shim/` — Capa `libdrm`, `drmSyncobj`, PRIME FD, cabeceras POSIX mínimas y test unitario de host (`test_drm_shim.cpp`)
- `v3d/mesa/` — Puente POSIX/TLS (`v3d_posix_shim.cpp`), plantilla Meson (`circle-aarch64.ini.in`), wrappers de compilador y parche `patches/0001-circle-baremetal-v3dv-static.patch`
- `v3d/vulkan/` — Generador del cargador C estático Vulkan 1.3 (`gen_vk_loader.py`) y swapchain WSI zero-copy (`v3d_vk_wsi.cpp`)
- `v3d/gl/` — EGL 1.5 bare-metal (`v3d_egl_circle.cpp`) y pegamento C11 para Gallium `v3d` (`v3d_gl_mesa_glue.c`)
- `samples/01-bringup/` — Arranque de hardware y autotest V3D (MMU, IRQ, RCL)
- `samples/02-vulkan-triangle/` — Triángulo rotando en Vulkan 1.3
- `samples/03-vulkan-cubes/` — 5 cubos 3D iluminados en Vulkan 1.3 con swapchain zero-copy
- `samples/04-gles-cubes/` — 5 cubos 3D iluminados en OpenGL ES 3.1 con teclado/ratón USB y HUD
- `bench/` — Benchmark portable de 5 escenas OpenGL ES 3.0 (`bench_core.{h,cpp}`, `circle/`, `linux/`)
- `scripts/` — `build-mesa.sh`, `make-sd-image.sh`, `update-sd.sh`

---

## Inicio rápido (host Linux x86_64)

### 1. Requisitos previos

- Toolchain GCC bare-metal `aarch64-none-elf-`
- Herramientas en host: `git`, `meson`, `ninja`, `pkg-config`, `bison`, `flex`, `python3` con `mako` y `pyyaml`

### 2. Clonar, configurar y compilar todo

```bash
git clone --recursive https://github.com/mmoroca/circle-v3d.git
cd circle-v3d

# Configura para Raspberry Pi 4 / Pi 400 (-r 4) o Raspberry Pi 5 (-r 5).
# Genera automáticamente libs/circle/Config.mk y libs/circle/Config2.mk
# (KERNEL_MAX_SIZE=32 MiB, KERNEL_STACK_SIZE=2 MiB, DEPTH=32, GC_SECTIONS=1).
./configure -r 4 -p aarch64-none-elf-

# Descarga y compila Mesa estático (una sola vez), Circle, V3D, las 4 demos y bench/circle:
make -j"$(nproc)"
```

*(Ejecuta `./configure --help` para prefijos personalizados, rutas de Mesa o entorno virtual `--python`. Ejecuta `make help` para ver objetivos individuales como `make mesa`, `make circle`, `make v3d`, `make samples`, `make bench`, `make test-host`.)*

Al cambiar entre Raspberry Pi 4 (`-r 4`) y Raspberry Pi 5 (`-r 5`):
```bash
./configure -r 5 -p aarch64-none-elf-
make mrproper
make -j"$(nproc)"
```
*(Las librerías estáticas de Mesa en `build/mesa-vk` y `build/mesa-gl` ya incluyen ambos backends V3D 4.2 y V3D 7.1 y no hace falta recompilarlas al cambiar entre Pi 4 y Pi 5.)*

### 3. Copiar a la tarjeta SD

Actualizar una partición FAT32 montada (instala automáticamente firmware y `config.txt` la primera vez):

```bash
./scripts/update-sd.sh \
  --sd /run/media/$USER/disk \
  --pi4-kernel bench/circle/kernel8-rpi4.img \
  --pi5-kernel bench/circle/kernel_2712.img
```

O generar una imagen SD arrancable (`build/circle-v3d-sd.img`):

```bash
./scripts/make-sd-image.sh \
  --pi4-kernel bench/circle/kernel8-rpi4.img \
  --pi5-kernel bench/circle/kernel_2712.img
```

**Notas importantes sobre `config.txt`:**
- Añade `disable_overscan=1` para salida HDMI nativa `1920×1080` sin márgenes negros.
- En **Raspberry Pi 5**, `update-sd.sh` y `make-sd-image.sh` añaden automáticamente:
  ```ini
  [pi5]
  kernel=kernel_2712.img
  framebuffer_depth=32
  framebuffer_ignore_alpha=1
  ```
  Sin esas dos líneas el firmware de Pi 5 asigna un framebuffer RGB565 de 16 bits (Circle Issue #511) y `v3d_egl_circle` activa automáticamente el fallback de conversión por software a RGB565.

### 4. Ejecutar el benchmark equivalente en Linux (Raspberry Pi OS)

```bash
cd bench/linux
make all
echo performance | sudo tee /sys/devices/system/cpu/cpu*/cpufreq/scaling_governor
# Consola TTY (deteniendo antes el gestor de escritorio para obtener maestro DRM):
./v3d_bench_drm --vsync 0
# O dentro del escritorio X11/XWayland:
./v3d_bench_x11 --width 1920 --height 1080 --vsync 0
```

---

## Controles interactivos (`bench/circle` y `samples/04-gles-cubes`)

| Tecla / Entrada | Acción |
|---|---|
| `B` | Ejecuta el benchmark automático de 5 escenas (VSync OFF, HUD OFF) y muestra la tabla resumen |
| `1` – `5` / `N` / `P` | Selecciona escena (DrawCalls / HighPoly / Fillrate / FragALU / GameScene) |
| `H` | Activa/oculta el HUD (`cmdline.txt`: `v3dhud=0` arranca a pantalla completa) |
| `V` | Alterna VSync (`FIFO` 60 Hz frente a `UNCAPPED`) |
| `T` | Alterna reloj ARM (`Turbo` frente a `Low`) |
| `Espacio` | Pausa / reanuda la animación |
| `R` | Reinicia la cámara |
| `Arrastrar ratón` / `Rueda` | Orbita la cámara / zoom |
| `Ctrl+Alt+Supr` | Reinicio limpio |

*(Opciones en `cmdline.txt`: `v3dhud=0` oculta el HUD al arrancar; `v3dbench=1` lanza el benchmark automáticamente al iniciar.)*

---

## Licencia

- Driver `circle-v3d`, puente DRM/POSIX, WSI, EGL, demos y benchmark: **GPL-3.0-or-later** (ver [LICENSE](LICENSE)).
- [Circle](https://github.com/rsta2/circle): **GPL-3.0-or-later**.
- [Mesa](https://mesa3d.org/) (`v3dv`, Gallium `v3d`, NIR, GLSL): **MIT**.
- Definiciones de registros y secuencias V3D derivadas de Linux `drivers/gpu/drm/v3d/` (**GPL-2.0+**).

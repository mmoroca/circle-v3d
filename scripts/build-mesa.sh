#!/usr/bin/env bash
#
# build-mesa.sh — Reproducibly fetch, patch, and cross-compile static Mesa 27
#                 drivers for bare-metal Circle on Raspberry Pi 4 / Pi 5:
#                   1) v3dv (Vulkan 1.3)         -> <vk-build>/src/broadcom/vulkan/libvulkan_broadcom.a
#                   2) Gallium v3d (GLES 3.1/GL) -> <gl-build>/libmesa_v3d_gl.a
#
# Host prerequisites:
#   git, meson, ninja, pkg-config, bison, flex, python3 (with mako, pyyaml),
#   and an aarch64-none-elf- GCC toolchain (set in Circle's Config.mk or PATH).
#
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
V3D_DIR="$REPO_DIR/v3d"
CIRCLE_DIR="$REPO_DIR/libs/circle"

MESA_REPO="https://gitlab.freedesktop.org/mesa/mesa.git"
MESA_COMMIT="5719eb72fdfa70add61954c51e066b7d3642c729"
PATCH_FILE="$V3D_DIR/mesa/patches/0001-circle-baremetal-v3dv-static.patch"

MESA_DIR="$REPO_DIR/build/mesa-src"
VK_BUILD="$REPO_DIR/build/mesa-vk"
GL_BUILD="$REPO_DIR/build/mesa-gl"
TOOLCHAIN_PREFIX=""
PYTHON3_BIN=""
ONLY="both"
SKIP_CLONE=0
JOBS="$(nproc)"

usage() {
    cat <<EOF
Usage: $(basename "$0") [options]

Options:
  --prefix <prefix>    AArch64 bare-metal toolchain prefix
                       (default: read PREFIX64 from Circle's Config.mk, or aarch64-none-elf-)
  --mesa-dir <dir>     Mesa source checkout directory (default: $MESA_DIR)
  --vk-build <dir>     Vulkan v3dv build directory    (default: $VK_BUILD)
  --gl-build <dir>     Gallium v3d GL build directory (default: $GL_BUILD)
  --python <path>      Python 3 interpreter with mako & pyyaml (default: auto)
  --only <vk|gl|both>  Build only Vulkan, only OpenGL/GLES, or both (default: both)
  --skip-clone         Use existing --mesa-dir without fetching from network
  -j <N>               Parallel build jobs (default: $JOBS)
  -h, --help           Show this help
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --prefix)     TOOLCHAIN_PREFIX="$2"; shift 2 ;;
        --mesa-dir)   MESA_DIR="$2"; shift 2 ;;
        --vk-build)   VK_BUILD="$2"; shift 2 ;;
        --gl-build)   GL_BUILD="$2"; shift 2 ;;
        --python)     PYTHON3_BIN="$2"; shift 2 ;;
        --only)       ONLY="$2"; shift 2 ;;
        --skip-clone) SKIP_CLONE=1; shift ;;
        -j)           JOBS="$2"; shift 2 ;;
        -j*)          JOBS="${1#-j}"; shift ;;
        -h|--help)    usage; exit 0 ;;
        *)            echo "Unknown option: $1" >&2; usage >&2; exit 1 ;;
    esac
done

case "$ONLY" in
    vk|gl|both) ;;
    *) echo "Invalid --only value '$ONLY' (expected vk, gl, or both)" >&2; exit 1 ;;
esac

# Auto-detect toolchain prefix from Config.mk or libs/circle/Config.mk if not given
if [[ -z "$TOOLCHAIN_PREFIX" && -f "$REPO_DIR/Config.mk" ]]; then
    TOOLCHAIN_PREFIX="$(awk -F= '/^[[:space:]]*PREFIX64[[:space:]]*=/{gsub(/^[[:space:]]+|[[:space:]]+$/, "", $2); print $2}' "$REPO_DIR/Config.mk" | tail -n 1)"
fi
if [[ -z "$TOOLCHAIN_PREFIX" && -f "$CIRCLE_DIR/Config.mk" ]]; then
    TOOLCHAIN_PREFIX="$(awk -F= '/^[[:space:]]*PREFIX64[[:space:]]*=/{gsub(/^[[:space:]]+|[[:space:]]+$/, "", $2); print $2}' "$CIRCLE_DIR/Config.mk" | tail -n 1)"
fi
if [[ -z "$TOOLCHAIN_PREFIX" ]]; then
    TOOLCHAIN_PREFIX="aarch64-none-elf-"
fi

if ! command -v "${TOOLCHAIN_PREFIX}gcc" >/dev/null 2>&1; then
    echo "Error: cannot find ${TOOLCHAIN_PREFIX}gcc. Pass --prefix or set PREFIX64 in Config.mk." >&2
    exit 1
fi

# Resolve full path to toolchain prefix so Meson cross-file works cleanly
GCC_PATH="$(command -v "${TOOLCHAIN_PREFIX}gcc")"
TOOLCHAIN_PREFIX="${GCC_PATH%gcc}"

if [[ -z "$PYTHON3_BIN" ]]; then
    PYTHON3_BIN="$(command -v python3)"
fi
PKG_CONFIG_BIN="$(command -v pkg-config)"

for tool in git meson ninja bison flex; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "Error: required host tool '$tool' not found in PATH." >&2
        exit 1
    fi
done

if ! "$PYTHON3_BIN" -c 'import mako, yaml' >/dev/null 2>&1; then
    echo "Error: '$PYTHON3_BIN' is missing Python modules 'mako' and/or 'pyyaml'." >&2
    echo "Install them (e.g. python3 -m venv mesa-venv && mesa-venv/bin/pip install mako pyyaml) and pass --python." >&2
    exit 1
fi

echo "==> Circle V3D dir   : $V3D_DIR"
echo "==> Toolchain prefix : $TOOLCHAIN_PREFIX"
echo "==> Python 3         : $PYTHON3_BIN"
echo "==> Mesa source      : $MESA_DIR (pinned commit $MESA_COMMIT)"

# 1. Fetch Mesa at exact pinned commit (recovers automatically if an earlier clone was interrupted)
if [[ ! -f "$MESA_DIR/meson.build" ]]; then
    if [[ "$SKIP_CLONE" -eq 1 ]]; then
        echo "Error: --skip-clone specified but '$MESA_DIR/meson.build' does not exist." >&2
        exit 1
    fi
    echo "==> Fetching Mesa $MESA_COMMIT into $MESA_DIR..."
    if [[ -d "$MESA_DIR" && ! -f "$MESA_DIR/meson.build" ]]; then
        rm -rf "$MESA_DIR"
    fi
    mkdir -p "$MESA_DIR"
    git -C "$MESA_DIR" init -q
    git -C "$MESA_DIR" remote add origin "$MESA_REPO"
    git -C "$MESA_DIR" fetch --depth 1 origin "$MESA_COMMIT"
    git -C "$MESA_DIR" checkout -q FETCH_HEAD
fi

# 2. Apply bare-metal static-build patch (idempotent)
if git -C "$MESA_DIR" apply --reverse --check "$PATCH_FILE" >/dev/null 2>&1; then
    echo "==> Mesa patch already applied."
else
    echo "==> Applying $PATCH_FILE..."
    git -C "$MESA_DIR" apply "$PATCH_FILE"
fi

# 3. Generate empty stub archives for Meson configure checks (-ldl, -lpthread, -lrt)
STUB_LIBS_DIR="$V3D_DIR/mesa/stub_libs"
mkdir -p "$STUB_LIBS_DIR"
for stub in libdl.a libpthread.a librt.a; do
    rm -f "$STUB_LIBS_DIR/$stub"
    "${TOOLCHAIN_PREFIX}ar" rcs "$STUB_LIBS_DIR/$stub"
done

# 4. Instantiate Meson cross-file from portable template
CROSS_FILE="$V3D_DIR/mesa/circle-aarch64.ini"
sed \
    -e "s|@V3D_DIR@|$V3D_DIR|g" \
    -e "s|@TOOLCHAIN_PREFIX@|$TOOLCHAIN_PREFIX|g" \
    -e "s|@PKG_CONFIG@|$PKG_CONFIG_BIN|g" \
    -e "s|@PYTHON3@|$PYTHON3_BIN|g" \
    -e "s|@STUB_LIBS_DIR@|$STUB_LIBS_DIR|g" \
    "$V3D_DIR/mesa/circle-aarch64.ini.in" > "$CROSS_FILE"

export CIRCLE_AARCH64_PREFIX="$TOOLCHAIN_PREFIX"

COMMON_MESON_OPTS=(
    --cross-file "$CROSS_FILE"
    -Dbuildtype=release
    -Ddefault_library=static
    -Dplatforms=
    -Dglx=disabled
    -Degl=disabled
    -Dgbm=disabled
    -Dglvnd=disabled
    -Dllvm=disabled
    -Dlibunwind=disabled
    -Dexpat=disabled
    -Dzstd=disabled
    -Dzlib=disabled
    -Dxmlconfig=disabled
    -Dshader-cache=disabled
    -Ddisplay-info=disabled
    -Dlmsensors=disabled
    -Dvalgrind=disabled
    -Dtools=
)

# 5. Build Vulkan 1.3 driver (v3dv)
if [[ "$ONLY" == "vk" || "$ONLY" == "both" ]]; then
    echo "==> Building static Mesa v3dv (Vulkan 1.3) in $VK_BUILD..."
    if [[ ! -f "$VK_BUILD/build.ninja" ]]; then
        meson setup "$VK_BUILD" "$MESA_DIR" \
            "${COMMON_MESON_OPTS[@]}" \
            -Dvulkan-drivers=broadcom \
            -Dgallium-drivers= \
            -Dopengl=false \
            -Dgles1=disabled \
            -Dgles2=disabled
    fi
    ninja -C "$VK_BUILD" -j"$JOBS" src/broadcom/vulkan/libvulkan_broadcom.a
    ls -lh "$VK_BUILD/src/broadcom/vulkan/libvulkan_broadcom.a"
fi

# 6. Build OpenGL ES 3.1 / OpenGL Gallium driver (v3d) and bundle into libmesa_v3d_gl.a
if [[ "$ONLY" == "gl" || "$ONLY" == "both" ]]; then
    echo "==> Building static Mesa Gallium v3d (OpenGL ES 3.1 / OpenGL) in $GL_BUILD..."
    if [[ ! -f "$GL_BUILD/build.ninja" ]]; then
        meson setup "$GL_BUILD" "$MESA_DIR" \
            "${COMMON_MESON_OPTS[@]}" \
            -Dvulkan-drivers= \
            -Dgallium-drivers=v3d \
            -Dopengl=true \
            -Dgles1=enabled \
            -Dgles2=enabled
    fi
    GL_ARCHIVES=(
        src/broadcom/cle/libbroadcom_cle.a
        src/broadcom/compiler/libbroadcom_compiler.a
        src/broadcom/libbroadcom_v3d.a
        src/broadcom/libbroadcom-v42.a
        src/broadcom/libbroadcom-v71.a
        src/broadcom/libv3d_neon.a
        src/broadcom/perfcntrs/libbroadcom_perfcntrs.a
        src/broadcom/perfcntrs/libv3d-perfcntrs-v42.a
        src/broadcom/perfcntrs/libv3d-perfcntrs-v71.a
        src/broadcom/qpu/libbroadcom_qpu.a
        src/c11/impl/libmesa_util_c11.a
        src/compiler/glsl/glcpp/libglcpp.a
        src/compiler/glsl/libglsl.a
        src/compiler/glsl/libglsl_util.a
        src/compiler/libcompiler.a
        src/compiler/nir/libnir.a
        src/compiler/spirv/libvtn.a
        src/gallium/auxiliary/libgallium.a
        src/gallium/drivers/v3d/libv3d.a
        src/gallium/drivers/v3d/libv3d-v42.a
        src/gallium/drivers/v3d/libv3d-v71.a
        src/gallium/winsys/v3d/drm/libv3dwinsys.a
        src/mesa/glapi/glapi/libglapi_bridge.a
        src/mesa/glapi/shared-glapi/libglapi.a
        src/mesa/libmesa.a
        src/util/blake3/libblake3.a
        src/util/libmesa_util.a
        src/util/libmesa_util_simd.a
        src/util/libxmlconfig.a
    )
    ninja -C "$GL_BUILD" -j"$JOBS" "${GL_ARCHIVES[@]}"

    echo "==> Bundling static Mesa Gallium v3d archives into $GL_BUILD/libmesa_v3d_gl.a..."
    MRI_FILE="$GL_BUILD/bundle_v3d_gl.mri"
    {
        echo "CREATE $GL_BUILD/libmesa_v3d_gl.a"
        for archive in "${GL_ARCHIVES[@]}"; do
            echo "ADDLIB $GL_BUILD/$archive"
        done
        echo "SAVE"
        echo "END"
    } > "$MRI_FILE"
    rm -f "$GL_BUILD/libmesa_v3d_gl.a"
    "${TOOLCHAIN_PREFIX}ar" -M < "$MRI_FILE"
    "${TOOLCHAIN_PREFIX}ranlib" "$GL_BUILD/libmesa_v3d_gl.a"
    ls -lh "$GL_BUILD/libmesa_v3d_gl.a"
fi

echo "==> Done! Mesa static libraries ready for Circle V3D builds."

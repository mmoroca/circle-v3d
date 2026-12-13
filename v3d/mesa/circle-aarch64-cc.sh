#!/usr/bin/env bash
# Wrapper around aarch64-none-elf-gcc for Meson cross-compilation on Circle bare metal.
# Strips Linux-only compiler flags (-pthread, -fPIC) that bare-metal GCC rejects or
# does not need when building static archives for AArch64 kernels.
set -euo pipefail
TOOL="${CIRCLE_AARCH64_PREFIX:-aarch64-none-elf-}gcc"
args=()
for a in "$@"; do
    case "$a" in
        -pthread|-fPIC|-fpic) ;;
        *) args+=("$a") ;;
    esac
done
exec "$TOOL" "${args[@]}"

#!/usr/bin/env bash
# Wrapper around aarch64-none-elf-g++ for Meson cross-compilation on Circle bare metal.
set -euo pipefail
TOOL="${CIRCLE_AARCH64_PREFIX:-aarch64-none-elf-}g++"
args=()
for a in "$@"; do
    case "$a" in
        -pthread|-fPIC|-fpic) ;;
        *) args+=("$a") ;;
    esac
done
exec "$TOOL" "${args[@]}"

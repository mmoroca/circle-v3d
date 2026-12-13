#!/usr/bin/env bash
#
# update-sd.sh — Deploy or update Circle V3D kernels (and optionally firmware/config)
# directly on a mounted FAT32 SD card.
#
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
CIRCLE_DIR="${REPO_DIR}/libs/circle"

SD_MOUNT="/run/media/${USER}/disk"
FIRMWARE_DIR="${CIRCLE_DIR}/boot"
PI4_KERNEL="${REPO_DIR}/bench/circle/kernel8-rpi4.img"
PI5_KERNEL="${REPO_DIR}/bench/circle/kernel_2712.img"
INIT_MODE=0
WITH_CONFIG=0
DRY_RUN=0
FORCE=0

usage() {
	cat <<EOF
Usage: $(basename "$0") [options]

Options:
  --sd <mountpoint>      Mounted SD card path (default: ${SD_MOUNT})
  --init                 Install full firmware, DTBs, overlays, config.txt, cmdline.txt & kernels
                         (auto-enabled if start4.elf or config.txt is missing on the SD card)
  --with-config          Also overwrite config.txt and cmdline.txt during kernel-only update
  --firmware-dir <dir>   Directory with RPi boot firmware & DTBs (default: ${FIRMWARE_DIR})
  --pi4-kernel <file>    Pi 4 AArch64 kernel image (default: ${PI4_KERNEL})
  --pi5-kernel <file>    Pi 5 AArch64 kernel image (default: ${PI5_KERNEL})
  --dry-run              Show what would be copied without modifying the SD card
  --force                Skip mountpoint check (allow staging into an ordinary directory)
  -h, --help             Show this help
EOF
}

while [[ $# -gt 0 ]]; do
	case "$1" in
		--sd)           SD_MOUNT="$2"; shift 2 ;;
		--init)         INIT_MODE=1; shift ;;
		--with-config)  WITH_CONFIG=1; shift ;;
		--firmware-dir) FIRMWARE_DIR="$2"; shift 2 ;;
		--pi4-kernel)   PI4_KERNEL="$2"; shift 2 ;;
		--pi5-kernel)   PI5_KERNEL="$2"; shift 2 ;;
		--dry-run)      DRY_RUN=1; shift ;;
		--force)        FORCE=1; shift ;;
		-h|--help)      usage; exit 0 ;;
		*)              echo "Unknown option: $1" >&2; usage >&2; exit 1 ;;
	esac
done

if [[ ! -d "${SD_MOUNT}" ]]; then
	echo "Error: SD mount directory does not exist: ${SD_MOUNT}" >&2
	exit 1
fi

if (( FORCE == 0 )) && ! mountpoint -q "${SD_MOUNT}"; then
	echo "Error: ${SD_MOUNT} is not a mountpoint (use --force to override)." >&2
	exit 1
fi

# Auto-enable --init if the SD card does not look initialized yet.
if (( INIT_MODE == 0 )) && { [[ ! -f "${SD_MOUNT}/start4.elf" ]] || [[ ! -f "${SD_MOUNT}/config.txt" ]]; }; then
	echo "Note: ${SD_MOUNT} has no firmware/config.txt yet — switching to --init mode."
	INIT_MODE=1
fi

BOOT_FILES=(
	LICENCE.broadcom
	COPYING.linux
	start4.elf
	fixup4.dat
	armstub8-rpi4.bin
	bcm2711-rpi-4-b.dtb
	bcm2711-rpi-400.dtb
	bcm2711-rpi-cm4.dtb
	bcm2712-rpi-5-b.dtb
	bcm2712d0-rpi-5-b.dtb
	bcm2712-rpi-500.dtb
	bcm2712-rpi-cm5-cm5io.dtb
	bcm2712-rpi-cm5l-cm5io.dtb
)
OVERLAY_FILES=(
	bcm2712d0.dtbo
)

copy_file() {
	local src="$1"
	local dst="$2"
	if (( DRY_RUN == 1 )); then
		echo "  [dry-run] cp ${src} -> ${dst}"
	else
		cp -f "${src}" "${dst}"
	fi
}

write_configs() {
	if (( DRY_RUN == 1 )); then
		echo "  [dry-run] write ${SD_MOUNT}/config.txt and ${SD_MOUNT}/cmdline.txt"
		return
	fi
	cat > "${SD_MOUNT}/config.txt" <<'EOF'
# Circle V3D (AArch64) boot configuration for Raspberry Pi 4 & 5
arm_64bit=1
kernel_address=0x80000
initial_turbo=0

[pi4]
armstub=armstub8-rpi4.bin
kernel=kernel8-rpi4.img
max_framebuffers=2

[cm4]
otg_mode=1

[pi5]
kernel=kernel_2712.img
framebuffer_depth=32
framebuffer_ignore_alpha=1
EOF
	printf 'loglevel=4\n' > "${SD_MOUNT}/cmdline.txt"
}

if (( INIT_MODE == 1 )); then
	for f in "${BOOT_FILES[@]}" "${OVERLAY_FILES[@]}"; do
		if [[ ! -f "${FIRMWARE_DIR}/${f}" ]]; then
			echo "Error: missing firmware file ${FIRMWARE_DIR}/${f}" >&2
			exit 1
		fi
	done

	echo "Initializing SD card at ${SD_MOUNT} from ${FIRMWARE_DIR}..."
	for f in "${BOOT_FILES[@]}"; do
		copy_file "${FIRMWARE_DIR}/${f}" "${SD_MOUNT}/${f}"
	done

	if (( DRY_RUN == 0 )); then
		mkdir -p "${SD_MOUNT}/overlays"
	else
		echo "  [dry-run] mkdir -p ${SD_MOUNT}/overlays"
	fi
	for f in "${OVERLAY_FILES[@]}"; do
		copy_file "${FIRMWARE_DIR}/${f}" "${SD_MOUNT}/overlays/${f}"
	done

	write_configs
elif (( WITH_CONFIG == 1 )); then
	echo "Updating config.txt and cmdline.txt on ${SD_MOUNT}..."
	write_configs
fi

copied_any=0
if [[ -f "${PI4_KERNEL}" ]]; then
	echo "Updating Pi 4 kernel -> ${SD_MOUNT}/kernel8-rpi4.img"
	copy_file "${PI4_KERNEL}" "${SD_MOUNT}/kernel8-rpi4.img"
	copied_any=1
fi
if [[ -f "${PI5_KERNEL}" ]]; then
	echo "Updating Pi 5 kernel -> ${SD_MOUNT}/kernel_2712.img"
	copy_file "${PI5_KERNEL}" "${SD_MOUNT}/kernel_2712.img"
	copied_any=1
fi

if (( copied_any == 0 )); then
	echo "Error: no kernel images found to copy." >&2
	exit 1
fi

if (( DRY_RUN == 0 )); then
	sync
	echo "Sync complete. Installed kernel checksums on ${SD_MOUNT}:"
	for k in kernel8-rpi4.img kernel_2712.img; do
		if [[ -f "${SD_MOUNT}/${k}" ]]; then
			sha256sum "${SD_MOUNT}/${k}"
		fi
	done
else
	echo "Dry-run complete (no files modified)."
fi

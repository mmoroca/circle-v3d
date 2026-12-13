#!/usr/bin/env bash
#
# make-sd-image.sh — Build a self-contained bootable MBR+FAT32 SD card image
# for Circle V3D (Raspberry Pi 4/400/CM4 and Raspberry Pi 5/500/CM5, AArch64).
#
# Requires no root privileges or loop mounts (uses truncate, sfdisk, mkfs.vfat, mtools).
#
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
CIRCLE_DIR="${REPO_DIR}/libs/circle"

OUTPUT="${REPO_DIR}/build/circle-v3d-sd.img"
SIZE_MB=64
FIRMWARE_DIR="${CIRCLE_DIR}/boot"
PI4_KERNEL="${REPO_DIR}/bench/circle/kernel8-rpi4.img"
PI5_KERNEL="${REPO_DIR}/bench/circle/kernel_2712.img"
LABEL="CIRCLE_V3D"

usage() {
	cat <<EOF
Usage: $(basename "$0") [options]

Options:
  --output <path>        Output .img path (default: ${OUTPUT})
  --size-mb <N>          Image size in MiB, >= 36 (default: ${SIZE_MB})
  --firmware-dir <dir>   Directory with RPi boot firmware & DTBs (default: ${FIRMWARE_DIR})
  --pi4-kernel <file>    Pi 4 AArch64 kernel image (default: ${PI4_KERNEL})
  --pi5-kernel <file>    Pi 5 AArch64 kernel image (default: ${PI5_KERNEL})
  --label <name>         FAT32 volume label, max 11 chars (default: ${LABEL})
  -h, --help             Show this help
EOF
}

while [[ $# -gt 0 ]]; do
	case "$1" in
		--output)       OUTPUT="$2"; shift 2 ;;
		--size-mb)      SIZE_MB="$2"; shift 2 ;;
		--firmware-dir) FIRMWARE_DIR="$2"; shift 2 ;;
		--pi4-kernel)   PI4_KERNEL="$2"; shift 2 ;;
		--pi5-kernel)   PI5_KERNEL="$2"; shift 2 ;;
		--label)        LABEL="$2"; shift 2 ;;
		-h|--help)      usage; exit 0 ;;
		*)              echo "Unknown option: $1" >&2; usage >&2; exit 1 ;;
	esac
done

for tool in truncate sfdisk mkfs.vfat mcopy mmd mdir; do
	if ! command -v "$tool" >/dev/null 2>&1; then
		echo "Error: required tool '$tool' not found in PATH." >&2
		exit 1
	fi
done

if (( SIZE_MB < 36 )); then
	echo "Error: --size-mb must be at least 36 MiB for FAT32." >&2
	exit 1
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

# Verify firmware files exist (download into Circle's boot/ if using default dir and missing).
missing=0
for f in "${BOOT_FILES[@]}" "${OVERLAY_FILES[@]}"; do
	if [[ ! -f "${FIRMWARE_DIR}/${f}" ]]; then
		missing=1
		break
	fi
done

if (( missing == 1 )); then
	if [[ "${FIRMWARE_DIR}" == "${CIRCLE_DIR}/boot" ]]; then
		echo "Firmware missing in ${FIRMWARE_DIR}; fetching via Circle boot/Makefile..."
		make -C "${CIRCLE_DIR}/boot" firmware armstub64
	else
		echo "Error: missing firmware files in ${FIRMWARE_DIR}:" >&2
		for f in "${BOOT_FILES[@]}" "${OVERLAY_FILES[@]}"; do
			[[ -f "${FIRMWARE_DIR}/${f}" ]] || echo "  - ${f}" >&2
		done
		exit 1
	fi
fi

if [[ ! -f "${PI4_KERNEL}" && ! -f "${PI5_KERNEL}" ]]; then
	echo "Error: neither Pi 4 kernel (${PI4_KERNEL}) nor Pi 5 kernel (${PI5_KERNEL}) exists." >&2
	exit 1
fi

TMPDIR="$(mktemp -d)"
trap 'rm -rf "${TMPDIR}"' EXIT

cat > "${TMPDIR}/config.txt" <<'EOF'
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

printf 'loglevel=4\n' > "${TMPDIR}/cmdline.txt"

# Partition 1 starts at 1 MiB (sector 2048) and spans the rest of the image.
PART_START_SECTORS=2048
TOTAL_SECTORS=$(( SIZE_MB * 2048 ))
PART_SECTORS=$(( TOTAL_SECTORS - PART_START_SECTORS ))
PART_OFFSET_BYTES=$(( PART_START_SECTORS * 512 ))

mkdir -p "$(dirname "${OUTPUT}")"
rm -f "${OUTPUT}"
truncate -s "${SIZE_MB}M" "${OUTPUT}"

sfdisk --quiet "${OUTPUT}" <<EOF
label: dos
unit: sectors

start=${PART_START_SECTORS}, size=${PART_SECTORS}, type=c, bootable
EOF

PART_IMG="${TMPDIR}/part1.fat32"
truncate -s "$(( PART_SECTORS * 512 ))" "${PART_IMG}"
mkfs.vfat -F 32 -n "${LABEL}" "${PART_IMG}" >/dev/null

for f in "${BOOT_FILES[@]}"; do
	mcopy -i "${PART_IMG}" "${FIRMWARE_DIR}/${f}" "::/${f}"
done

mmd -i "${PART_IMG}" "::/overlays"
for f in "${OVERLAY_FILES[@]}"; do
	mcopy -i "${PART_IMG}" "${FIRMWARE_DIR}/${f}" "::/overlays/${f}"
done

mcopy -i "${PART_IMG}" "${TMPDIR}/config.txt" "::/config.txt"
mcopy -i "${PART_IMG}" "${TMPDIR}/cmdline.txt" "::/cmdline.txt"

if [[ -f "${PI4_KERNEL}" ]]; then
	mcopy -i "${PART_IMG}" "${PI4_KERNEL}" "::/kernel8-rpi4.img"
fi
if [[ -f "${PI5_KERNEL}" ]]; then
	mcopy -i "${PART_IMG}" "${PI5_KERNEL}" "::/kernel_2712.img"
fi

dd if="${PART_IMG}" of="${OUTPUT}" bs=512 seek="${PART_START_SECTORS}" conv=notrunc status=none

echo "Created bootable SD image: ${OUTPUT} (${SIZE_MB} MiB)"
echo "FAT32 root contents:"
mdir -i "${OUTPUT}@@${PART_OFFSET_BYTES}" "::/"
echo "FAT32 /overlays contents:"
mdir -i "${OUTPUT}@@${PART_OFFSET_BYTES}" "::/overlays"
sha256sum "${OUTPUT}"

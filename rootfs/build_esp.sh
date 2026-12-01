#!/bin/sh
# Build the UEFI system partition (build/esp.img) for the 0.01 kernel.
#
# Creates a 16MB GPT disk image with a single EFI System Partition
# (GPT type EF00) holding the standard UEFI fallback boot path:
#   /EFI/BOOT/BOOTX64.EFI    64-bit UEFI  (qemu-system-x86_64 + OVMF)
#
# Each .efi (built by 'make' from boot/efi.s) embeds the whole system -
# kernel image plus root filesystem - so the ESP is the single boot
# artifact, the UEFI analogue of build/floppy.img.
#
# The ESP must be a GPT partition of type EF00 for OVMF to recognise it
# as a bootable EFI System Partition (a plain MBR/FAT disk is not).
# Because we cannot use loop devices (no root), the FAT filesystem is
# built as a standalone file and spliced into the disk at the partition's
# start LBA.
#
# This is a thin shell wrapper over the standard partitioning/formatting
# tools (sgdisk, mkfs.vfat, mtools): the script only chains those tools
# and does no computation of its own, so a C program would add nothing.
# It replaces rootfs/build_esp.py.
#
# Run from the tree root (the Makefile does this).
set -e
cd "$(dirname "$0")/.."

ESP=build/esp.img
ESP_SIZE=16M
SECT=512
PART_START_LBA=2048		# 1MB alignment, standard for ESPs

# 0. the loader must exist (built by 'make')
for f in build/efi/BOOTX64.EFI; do
	[ -f "$f" ] || { echo "build_esp: $f missing (run 'make' first)" >&2; exit 1; }
done

# 1. zero-filled 16MB disk (sparse, like the old Python's truncate)
rm -f "$ESP"
truncate -s "$ESP_SIZE" "$ESP"

# 2. GPT with one ESP partition (type EF00), from LBA 2048 to the end.
# sgdisk -Z prints a harmless "kernel is still using the old partition
# table" note (to stdout) even on a fresh blank disk; keep its output only
# if sgdisk actually fails, so a successful build stays quiet.
sgdisk_out=$(mktemp)
if ! sgdisk -Z -n "1:${PART_START_LBA}:0" -t 1:EF00 -c 1:ESP "$ESP" >"$sgdisk_out" 2>&1; then
	cat "$sgdisk_out" >&2
	rm -f "$sgdisk_out"
	exit 1
fi
rm -f "$sgdisk_out"

# 3. size of the partition, in bytes
last=$(sgdisk --info=1 "$ESP" | sed -n 's/.*Last sector:[[:space:]]*\([0-9][0-9]*\).*/\1/p')
[ -n "$last" ] || { echo "build_esp: could not parse partition last LBA from sgdisk" >&2; exit 1; }
part_sectors=$((last - PART_START_LBA + 1))
part_size=$((part_sectors * SECT))

# 4. build the FAT filesystem as a standalone file
fat="$ESP.fat"
truncate -s "$part_size" "$fat"
mkfs.vfat -F 16 -n ESP "$fat"
mmd -i "$fat" ::/EFI
mmd -i "$fat" ::/EFI/BOOT
mcopy -i "$fat" build/efi/BOOTX64.EFI ::/EFI/BOOT/BOOTX64.EFI
# Fallback: if OVMF drops to the UEFI shell instead of auto-detecting the
# ESP, the shell auto-runs startup.nsh from the boot device root, which
# launches the 64-bit loader. (No keyboard needed.)
if [ -f rootfs/startup.nsh ]; then
	mcopy -i "$fat" rootfs/startup.nsh ::/startup.nsh
fi

# 5. splice the FAT file into the disk at the partition start
dd if="$fat" of="$ESP" bs="$SECT" seek="$PART_START_LBA" conv=notrunc status=none
rm -f "$fat"

s64=$(stat -c %s build/efi/BOOTX64.EFI)
echo "esp.img: $((16 * 1024 * 1024)) bytes (GPT + FAT16 ESP, LBA ${PART_START_LBA}-${last}), BOOTX64.EFI ${s64} bytes"

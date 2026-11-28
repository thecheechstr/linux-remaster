#!/bin/sh
# Boot the 0.01 kernel in QEMU via UEFI (OVMF, 64-bit) from the GPT ESP
# (build/esp.img) and drive the root shell through the monitor: it types
# "ls", "ls dev", "ls bin", "echo hello 0.01", "help" at the shell prompt
# and screendumps the result to build/tmp/uefi64*.png.
#
# This is the 64-bit UEFI counterpart of run.sh (the BIOS floppy boot) and
# run_uefi.sh (the 32-bit OVMF32 boot). Real modern UEFI firmware is 64-bit
# and always exposes the Graphics Output Protocol, so this is the primary
# UEFI path: the kernel renders its console into the GOP linear framebuffer
# rather than the 0xb8000 text buffer.
#
# The 64-bit UEFI loader (build/efi/BOOTX64.EFI, packed into the ESP by
# rootfs/build_esp.sh) is started by OVMF's whole-disk boot option, which
# does the standard \EFI\BOOT\BOOTX64.EFI fallback lookup on the ESP.
#
# OVMF's boot messages (and the kernel's serial console) are captured to
# build/tmp/serial64.log. Use QEMU's monitor (Ctrl-A C) to type at the shell
# yourself.
set -e
cd "$(dirname "$0")/.."

SHOTS="build/tmp"
mkdir -p "$SHOTS"

# incremental: rebuilds only what is out of date (builds the ESP too, which
# in turn builds the 32/64-bit UEFI loaders)
make -s

# fresh writable VARS each run, so OVMF does its clean whole-disk boot scan
# and (re)creates the "UEFI QEMU HARDDISK" boot option pointing at the ESP
cp firmware/OVMF_VARS_4M.fd "$SHOTS/vars64.fd"

# QEMU 10.x monitor sendkey names: Enter is "ret" (not "enter"/"Ret"),
# "." is "dot" (not "period"), space is "spc". Layout forced to US (-k us)
# to match the kernel's 1991 US keymap in kernel/keyboard.s.
key() { sleep 0.15; echo "sendkey $1"; }

{
	# OVMF firmware init + boot scan + the loader + the kernel take a moment
	sleep 12
	echo screendump "$SHOTS/uefi64_1_boot.png"
	# ls
	for k in l s ret; do key $k; done
	sleep 2
	echo screendump "$SHOTS/uefi64_2_ls.png"
	# ls dev
	for k in l s spc d e v ret; do key $k; done
	sleep 2
	echo screendump "$SHOTS/uefi64_3_ls_dev.png"
	# ls bin
	for k in l s spc b i n ret; do key $k; done
	sleep 2
	echo screendump "$SHOTS/uefi64_4_ls_bin.png"
	# echo hello 0.01
	for k in e c h o spc h e l l o spc 0 dot 0 1 ret; do key $k; done
	sleep 2
	echo screendump "$SHOTS/uefi64_5_echo.png"
	# help
	for k in h e l p ret; do key $k; done
	sleep 2
	echo screendump "$SHOTS/uefi64_6_help.png"
	sleep 1
	echo quit
} | qemu-system-x86_64 \
	-k us -m 64 -no-reboot \
	-drive if=pflash,format=raw,readonly=on,file=firmware/OVMF_CODE_4M.fd \
	-drive if=pflash,format=raw,file="$SHOTS/vars64.fd" \
	-drive file=build/esp.img,if=ide,format=raw \
	-serial file:build/tmp/serial64.log -monitor stdio -display none

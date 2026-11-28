#!/bin/sh
# Boot the 0.01 kernel in QEMU from a single floppy and drive the root
# shell through the monitor: it types "ls", "ls dev", "ls bin",
# "echo hello 0.01", "help" at the shell prompt and screendumps the
# result to build/tmp/shot*.png.
#
# Use QEMU's monitor (Ctrl-A C) to type at the shell yourself.
set -e
cd "$(dirname "$0")/.."

SHOTS="build/tmp"
mkdir -p "$SHOTS"

# incremental: rebuilds only what is out of date (make builds the userland
# binaries and the floppy via the C tools in build/tools/)
make -s

# QEMU 10.x monitor sendkey names: Enter is "ret" (not "enter"/"Ret"),
# "." is "dot" (not "period"), space is "spc". Layout forced to US (-k us)
# to match the kernel's 1991 US keymap in kernel/keyboard.s.
key() { sleep 0.15; echo "sendkey $1"; }

{
	sleep 10
	echo screendump "$SHOTS/shot1_boot.png"
	# ls
	for k in l s ret; do key $k; done
	sleep 2
	echo screendump "$SHOTS/shot2_ls.png"
	# ls dev
	for k in l s spc d e v ret; do key $k; done
	sleep 2
	echo screendump "$SHOTS/shot3_ls_dev.png"
	# ls bin
	for k in l s spc b i n ret; do key $k; done
	sleep 2
	echo screendump "$SHOTS/shot4_ls_bin.png"
	# echo hello 0.01
	for k in e c h o spc h e l l o spc 0 dot 0 1 ret; do key $k; done
	sleep 2
	echo screendump "$SHOTS/shot5_echo.png"
	# help
	for k in h e l p ret; do key $k; done
	sleep 2
	echo screendump "$SHOTS/shot6_help.png"
	sleep 1
	echo quit
} | qemu-system-i386 \
	-k us -m 16 -no-reboot \
	-fda build/floppy.img \
	-serial null -monitor stdio -display none

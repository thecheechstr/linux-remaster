#
# Makefile for the Linux 0.01 kernel
#
# Builds "Image" - a bootable kernel (512-byte boot sector followed by
# the system image) - from the 1991 source, adapted to build with a
# modern 32-bit GNU toolchain (gcc -m32, binutils, nasm for the boot
# sector).
#
# All build output goes to build/, mirroring the source layout:
#   build/Image, build/System.map, build/floppy.img
#   build/{boot,init,kernel,mm,fs,lib}/*.o, build/tools/*
#   build/rootfs/obj/{sh,update}
#
# The kernel is written to boot from a 1.44MB floppy that also carries
# the root filesystem (see kernel/floppy.c); tools/build_floppy.c
# assembles that single floppy image from build/Image and the userland
# binaries in build/rootfs/obj/.
#
# It can also boot via UEFI: boot/efi.s is a PE/COFF loader that stages
# the same system + fs images and jumps to the kernel. It is built as a
# 64-bit (BOOTX64.EFI) image and packed into a FAT16 ESP (build/esp.img)
# by rootfs/build_esp.sh. See rootfs/run_uefi64.sh.
#
# `make dbg` (or `make DEBUG=1`) produces a debug build: the kernel and
# userland are compiled with -g and build/tools/system.dbg.elf (an
# unstripped copy of system.elf) is generated for GDB; see .vscode/.

CC      := gcc
AS      := as
LD      := ld -m elf_i386
AR      := ar
NASM    := nasm
OBJCOPY := objcopy
# PE/COFF linker for the UEFI loader (binutils PE target)
LD64PE  := ld -m i386pep
EFI_BASE := 0x400000

BUILD   := build

# floppy staging constants, parsed from include/linux/config.h so the
# kernel, the boot loader and tools/build_floppy.c cannot drift apart
FD_ROOT_SECTOR := $(shell sed -n 's/.*#define[ \t]*FD_ROOT_SECTOR[ \t]*\([0-9][0-9]*\).*/\1/p' include/linux/config.h)
FD_FS_SECTORS  := $(shell sed -n 's/.*#define[ \t]*FD_FS_SECTORS[ \t]*\([0-9][0-9]*\).*/\1/p' include/linux/config.h)
FD_FS_RAM_ADDR := $(shell sed -n 's/.*#define[ \t]*FD_FS_RAM_ADDR[ \t]*\(0[xX][0-9A-Fa-f][0-9A-Fa-f]*\).*/\1/p' include/linux/config.h)

CFLAGS   := -m32 -std=gnu89 -Wall -O1 -fomit-frame-pointer \
            -fno-stack-protector -nostdinc -Iinclude
DEPFLAGS := -MMD -MP
LDFLAGS  := -s -x

# Debug build: `make dbg` (or `make DEBUG=1`) compiles the kernel and
# userland with -g and keeps symbols in the system image, producing
# build/tools/system.dbg.elf for GDB (see .vscode/launch.json). The
# booted image (build/tools/system, floppy.img, esp.img) is byte-identical
# either way; only the ELF symbol/line info differs. The mode is stamped
# in build/.dbgmode, so switching between `make` and `make dbg` rebuilds
# the objects (a plain make would otherwise keep the stale -g objects).
DEBUG ?= 0
ASFLAGS :=
ifeq ($(DEBUG),1)
CFLAGS  += -g
ASFLAGS += -g
LDFLAGS :=
endif
# `all` is the default goal (the debug-stamp target below is defined first,
# which would otherwise make it the default).
.DEFAULT_GOAL := all

DBGMODE := $(BUILD)/.dbgmode
# FORCE always runs, so the stamp recipe re-checks the mode on every make.
# It only rewrites the stamp (giving it a fresh timestamp) when the mode
# flips; because every object depends on $(DBGMODE), the new timestamp
# makes make rebuild the whole kernel (and userland) with the right -g.
# When the mode is unchanged the stamp is not touched, so a plain
# `make` stays a no-op.
$(DBGMODE): FORCE
	@mkdir -p $(dir $@)
	@if [ ! -f $@ ] || [ "$$(cat $@ 2>/dev/null)" != "$(DEBUG)" ]; then \
		echo "$(DEBUG)" > $@; \
	fi
FORCE:

# `make dbg`: a full debug build (bootable image + the GDB symbol file).
# It re-invokes make with DEBUG=1 on the command line so the parse-time
# ifeq above (which adds -g / drops -s) sees it; a target-specific
# variable would not, because CFLAGS is computed at parse time.
dbg:
	$(MAKE) DEBUG=1 all $(BUILD)/tools/system.dbg.elf

# GDB symbol file: an unstripped copy of system.elf (identical code,
# plus the -g DWARF sections). Only meaningful after `make dbg`.
$(BUILD)/tools/system.dbg.elf: $(BUILD)/tools/system.elf $(DBGMODE)
	@mkdir -p $(BUILD)/tools
	cp -f $(BUILD)/tools/system.elf $@

INIT_OBJS   := $(BUILD)/init/main.o
KERNEL_OBJS := $(BUILD)/kernel/sched.o $(BUILD)/kernel/system_call.o \
               $(BUILD)/kernel/traps.o $(BUILD)/kernel/asm.o \
               $(BUILD)/kernel/fork.o $(BUILD)/kernel/panic.o \
               $(BUILD)/kernel/printk.o $(BUILD)/kernel/vsprintf.o \
               $(BUILD)/kernel/tty_io.o $(BUILD)/kernel/console.o \
               $(BUILD)/kernel/keyboard.o $(BUILD)/kernel/rs_io.o \
               $(BUILD)/kernel/hd.o $(BUILD)/kernel/floppy.o \
               $(BUILD)/kernel/sys.o $(BUILD)/kernel/exit.o \
               $(BUILD)/kernel/serial.o $(BUILD)/kernel/mktime.o
MM_OBJS     := $(BUILD)/mm/memory.o $(BUILD)/mm/page.o
FS_OBJS     := $(BUILD)/fs/open.o $(BUILD)/fs/read_write.o \
               $(BUILD)/fs/inode.o $(BUILD)/fs/file_table.o \
               $(BUILD)/fs/buffer.o $(BUILD)/fs/super.o \
               $(BUILD)/fs/block_dev.o $(BUILD)/fs/char_dev.o \
               $(BUILD)/fs/file_dev.o $(BUILD)/fs/stat.o $(BUILD)/fs/exec.o \
               $(BUILD)/fs/pipe.o $(BUILD)/fs/namei.o $(BUILD)/fs/bitmap.o \
               $(BUILD)/fs/fcntl.o $(BUILD)/fs/ioctl.o \
               $(BUILD)/fs/tty_ioctl.o $(BUILD)/fs/truncate.o
LIB_OBJS    := $(BUILD)/lib/ctype.o $(BUILD)/lib/_exit.o $(BUILD)/lib/open.o \
               $(BUILD)/lib/close.o $(BUILD)/lib/errno.o $(BUILD)/lib/write.o \
               $(BUILD)/lib/dup.o $(BUILD)/lib/setsid.o $(BUILD)/lib/execve.o \
               $(BUILD)/lib/wait.o $(BUILD)/lib/string.o

OBJS := $(INIT_OBJS) $(KERNEL_OBJS) $(MM_OBJS) $(FS_OBJS) $(LIB_OBJS)

all: $(BUILD)/Image $(BUILD)/esp.img

# the bootable kernel: boot sector + system, concatenated by tools/build
$(BUILD)/Image: $(BUILD)/boot/boot $(BUILD)/tools/system $(BUILD)/tools/build
	$(BUILD)/tools/build $(BUILD)/boot/boot $(BUILD)/tools/system > $@

# boot sector: nasm binary with build-time constants (SYSSIZE and the
# FD_* staging values) prepended as equ's; a 32-byte Minix-style header
# is prepended because that is what tools/build expects - build strips
# it again, so the BIOS sees code at offset 0 of sector 0.
# (nasm 3.x no longer reads stdin, so a temp file is needed)
$(BUILD)/boot/boot: boot/boot.s $(BUILD)/tools/system
	@mkdir -p $(BUILD)/boot
	echo "SYSSIZE equ ($$(stat -c %s $(BUILD)/tools/system) + 15) / 16" > $(BUILD)/tmp.s
	echo "FD_ROOT_SECTOR equ $(FD_ROOT_SECTOR)" >> $(BUILD)/tmp.s
	echo "FD_FS_SECTORS equ $(FD_FS_SECTORS)" >> $(BUILD)/tmp.s
	echo "FD_FS_RAM_ADDR equ $(FD_FS_RAM_ADDR)" >> $(BUILD)/tmp.s
	cat boot/boot.s >> $(BUILD)/tmp.s
	$(NASM) -f bin $(BUILD)/tmp.s -o $(BUILD)/boot/boot.bin
	rm -f $(BUILD)/tmp.s
	{ printf '\001\003\020\004\040\000\000\000'; head -c 24 /dev/zero; \
	  cat $(BUILD)/boot/boot.bin; } > $@
	rm -f $(BUILD)/boot/boot.bin

# the system image: the kernel proper, linked flat at address 0
$(BUILD)/tools/system.elf: $(BUILD)/boot/head.o $(INIT_OBJS) \
		$(BUILD)/kernel/kernel.o $(BUILD)/mm/mm.o $(BUILD)/fs/fs.o \
		$(BUILD)/lib/lib.a
	@mkdir -p $(BUILD)/tools
	$(LD) $(LDFLAGS) -T tools/system.lds -Map=$(BUILD)/System.map $^ -o $@

# the kernel as a flat binary at address 0 (objcopy -O binary, padded
# to the end of bss; boot.s jumps to offset 0)
$(BUILD)/tools/system: $(BUILD)/tools/system.elf
	$(OBJCOPY) -O binary \
		--pad-to=$$(size -A $(BUILD)/tools/system.elf | awk '$$1==".bss" {print $$2+$$3}') \
		$(BUILD)/tools/system.elf $@

$(BUILD)/kernel/kernel.o: $(KERNEL_OBJS)
	@mkdir -p $(BUILD)/kernel
	$(LD) -r -o $@ $^

$(BUILD)/mm/mm.o: $(MM_OBJS)
	@mkdir -p $(BUILD)/mm
	$(LD) -r -o $@ $^

$(BUILD)/fs/fs.o: $(FS_OBJS)
	@mkdir -p $(BUILD)/fs
	$(LD) -r -o $@ $^

$(BUILD)/lib/lib.a: $(LIB_OBJS)
	@mkdir -p $(BUILD)/lib
	$(AR) rcs $@ $^

# host tool that concatenates the boot sector and the system.
# Compiled for 32-bit: the 1991 code casts the header to long *, and
# on a 64-bit host long is 8 bytes, which breaks the header checks.
$(BUILD)/tools/build: tools/build.c
	@mkdir -p $(BUILD)/tools
	$(CC) -m32 -O2 -Wall -o $@ $<

# host build tools (native 64-bit): they manipulate 32-bit on-disk data
# with explicit stdint types, so (unlike tools/build above) they do not
# need -m32. C replacements for the old Python build scripts.
$(BUILD)/tools/build_userland: tools/build_userland.c
	@mkdir -p $(BUILD)/tools
	$(CC) -O2 -Wall -o $@ $<

$(BUILD)/tools/build_floppy: tools/build_floppy.c
	@mkdir -p $(BUILD)/tools
	$(CC) -O2 -Wall -o $@ $<

# ---- UEFI boot path ----------------------------------------------------
# userland binaries (sh, update); build_userland builds both together,
# so sh is the make target and update is a byproduct (both are listed as
# prerequisites so either source change triggers a rebuild). It also
# depends on the debug-mode stamp and passes USERLAND_DEBUG so the
# <name>.elf files carry -g DWARF in a debug build (the a.out images
# written to <name> are byte-identical either way).
$(BUILD)/rootfs/obj/sh: rootfs/sh.c rootfs/update.c $(BUILD)/tools/build_userland $(DBGMODE)
	USERLAND_DEBUG=$(DEBUG) $(BUILD)/tools/build_userland

# raw root filesystem image, embedded in the UEFI loaders (build_floppy
# also writes build/floppy.img, the BIOS boot artifact)
$(BUILD)/fs.img: $(BUILD)/Image $(BUILD)/rootfs/obj/sh $(BUILD)/tools/build_floppy
	$(BUILD)/tools/build_floppy

# UEFI loader: boot/efi.s assembled and linked for 64-bit (PE32+) UEFI.
# The system and fs images are embedded via incbin, so the .efi is
# self-contained.
$(BUILD)/efi/BOOTX64.EFI: boot/efi.s $(BUILD)/tools/system $(BUILD)/fs.img tools/efi.lds
	@mkdir -p $(BUILD)/efi
	$(NASM) -f elf64 -o $(BUILD)/efi/efi64.o boot/efi.s
	$(LD64PE) -T tools/efi.lds --image-base $(EFI_BASE) \
		--section-alignment 0x1000 --subsystem 10 \
		$(BUILD)/efi/efi64.o -o $@

# the FAT16 ESP holding the loader at the standard fallback path
# (build_esp.sh chains sgdisk/mkfs.vfat/mtools; see its header)
$(BUILD)/esp.img: $(BUILD)/efi/BOOTX64.EFI rootfs/build_esp.sh
	sh rootfs/build_esp.sh

# C sources, header dependencies recorded in .d files for rebuilds.
# They also depend on the debug-mode stamp, so switching between `make`
# and `make dbg` rebuilds them with the right -g setting.
$(BUILD)/%.o: %.c $(DBGMODE)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(DEPFLAGS) -c -o $@ $<

# 1991 gas assembly (same debug-mode stamp dependency)
$(BUILD)/%.o: %.s $(DBGMODE)
	@mkdir -p $(dir $@)
	$(AS) -32 $(ASFLAGS) -o $@ $<

# convenience target: just the UEFI boot artifacts (loaders + ESP)
uefi: $(BUILD)/esp.img

clean:
	rm -rf $(BUILD)

.PHONY: all clean uefi dbg FORCE

-include $(OBJS:.o=.d)

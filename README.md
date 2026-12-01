# Linux 0.01 — a 1991 kernel that boots on modern hardware

The **first public release of the Linux kernel** (Linux 0.01, September 1991),
adapted to build with a modern 32-bit GNU toolchain and to boot three ways:
a classic BIOS floppy and 64-bit UEFI.

The whole operating system — kernel, root filesystem, and userland — is
**~115 KB** and fits on a single 1.44 MB floppy. It boots to a working
`sh` shell where you can `ls`, `echo`, and run the (tiny) `/bin` commands.

The headline feature is a **UEFI Graphics Output Protocol (GOP) console**:
the original kernel draws its screen by writing character cells to the
`0xb8000` VGA text buffer, which only exists in legacy VGA text mode. This
project adds a UEFI boot loader that hands the framebuffer geometry to the
kernel, and the kernel renders its console into the **linear framebuffer**
with an embedded 8×16 font — so the console is visible on whatever GPU the
UEFI firmware is driving, at the firmware's chosen resolution. When no GOP
is available (e.g. the BIOS floppy path), it falls back to the original
`0xb8000` text buffer.

The 64-bit UEFI path, rendering the console into the GOP linear framebuffer:

![Linux 0.01 under 64-bit UEFI, console in the GOP framebuffer](images/uefi64.png)

---

## Boot paths

| Path | Firmware | QEMU | Console | Run script |
|------|----------|------|---------|------------|
| BIOS floppy | SeaBIOS | `qemu-system-i386` | `0xb8000` VGA text | `rootfs/run.sh` |
| UEFI 64-bit | OVMF (X64) | `qemu-system-x86_64` | GOP linear framebuffer | `rootfs/run_uefi64.sh` |

The 64-bit UEFI path is the "real modern hardware" path: real UEFI firmware
is 64-bit and always exposes the GOP, so this is where the framebuffer
console shines.

---

## Requirements

The build is done entirely on the host with standard tools. You need:

- **gcc** with 32-bit support (`gcc -m32`) — the kernel and userland are
  compiled as 32-bit. On Debian/Ubuntu install `gcc-multilib`; on Fedora
  `glibc-devel.i686` and `libgcc.i686`.
- **binutils** — `ld`, `objcopy`, `ar`, `as`. The PE/COFF linker used for
  the UEFI loader (`ld -m i386pep`) is built in.
- **nasm** — assembles the real-mode boot sector and the UEFI loader.
- **gdisk** (`sgdisk`), **dosfstools** (`mkfs.vfat`), **mtools**
  (`mmd`, `mcopy`) — used by `rootfs/build_esp.sh` to build the GPT + FAT16
  UEFI system partition.
- **QEMU** — `qemu-system-i386` and `qemu-system-x86_64` to run it.

The UEFI firmware image (OVMF `.fd` files) is **vendored** in
`firmware/`, so there is nothing to download.

Debian/Ubuntu:

```sh
sudo apt install build-essential gcc-multilib binutils nasm \
    gdisk dosfstools mtools qemu-system
```

Fedora:

```sh
sudo dnf install gcc glibc-devel.i686 libgcc.i686 binutils nasm \
    gdisk dosfstools mtools qemu-system-x86
```

---

## Building

```sh
make
```

This produces, under `build/`:

| Artifact | What it is |
|----------|------------|
| `build/Image` | The bootable kernel: 512-byte boot sector + system image. |
| `build/floppy.img` | The single 1.44 MB boot floppy (BIOS path). |
| `build/esp.img` | A 16 MB GPT disk with a FAT16 EFI System Partition holding `BOOTX64.EFI` (the UEFI path). |
| `build/fs.img` | The raw root filesystem image (embedded in the UEFI loader). |
| `build/rootfs/obj/sh`, `build/rootfs/obj/update` | The userland executables. |
| `build/System.map` | Kernel symbol map. |

`make` is incremental; `make clean` wipes `build/`. There is also a
convenience target `make uefi` that builds just the UEFI artifacts.

### Debug build

`make dbg` (or `make DEBUG=1`) produces a debug build: the kernel and
userland are compiled with `-g` and an unstripped symbol file is written to
`build/tools/system.dbg.elf` for GDB. The bootable image (`floppy.img`,
`esp.img`) is **byte-identical** to a normal build — only the ELF symbol and
line info differ. The build mode is remembered in `build/.dbgmode`, so
switching between `make` and `make dbg` rebuilds with the right flags.

The `.vscode/` folder is wired up for this: the **"Build (debug symbols)"**
task runs `make dbg`, and the **"Debug kernel in QEMU"** launch config boots
the floppy halted, attaches GDB, loads `system.dbg.elf`, and stops at
`startup_32`/`main`/`panic`. A **"Debug shell (userland)"** config loads
`build/rootfs/obj/sh.elf` (also built with `-g`) for debugging the shell.

The build is driven by small host tools in `tools/` and `rootfs/`:

- **`tools/build_userland.c`** — compiles `sh` and `update` as 32-bit ELFs
  and converts them to the a.out layout the kernel's `exec` expects.
- **`tools/build_floppy.c`** — builds the Minix v1 root filesystem and
  assembles `floppy.img` (and `fs.img`).
- **`rootfs/build_esp.sh`** — builds the GPT + FAT16 UEFI system partition.

---

## Running

Each run script builds (incrementally), launches QEMU, drives the shell
through QEMU's monitor (typing `ls`, `ls dev`, `ls bin`, `echo hello 0.01`,
`help`), and saves screendumps to `build/tmp/`.

```sh
sh rootfs/run.sh          # BIOS floppy
sh rootfs/run_uefi64.sh   # UEFI 64-bit
```

To interact with the shell yourself, run QEMU with a display instead of
`-display none`. For example, the 64-bit UEFI path:

```sh
qemu-system-x86_64 -k us -m 64 \
  -drive if=pflash,format=raw,readonly=on,file=firmware/OVMF_CODE_4M.fd \
  -drive if=pflash,format=raw,file=/tmp/vars64.fd \
  -drive file=build/esp.img,if=ide,format=raw
```

(copy a fresh writable VARS file first, e.g.
`cp firmware/OVMF_VARS_4M.fd /tmp/vars64.fd`, so OVMF does a clean boot
scan). The BIOS path is simply:

```sh
qemu-system-i386 -k us -m 16 -fda build/floppy.img
```

---

## What you get once it's running

A root shell (`sh`) with a handful of builtins and a small `/bin`:

```
sh> ls
bin  dev  usr
sh> ls dev
tty0  tty1  tty2  tty
sh> ls bin
sh  update
sh> echo hello 0.01
hello 0.01
sh> help
builtins: help echo ls exit
commands: /bin/... (bare names try /bin)
sh>
```

The builtins are `help`, `echo`, `ls`, and `exit`; any other bare name is
looked up in `/bin`. The kernel implements the original Linux 0.01 system
call set (fork, execve, read/write, open/close, wait, pipes, signals, the
Minix v1 filesystem, a VGA/serial console, a floppy block driver, and a
tiny 8 MB memory manager).

The same session on the BIOS floppy path, using the `0xb8000` text console
(this shot also shows the boot sequence: hard-disk probe, floppy boot, and
the kernel's startup banner):

![Linux 0.01 on the BIOS floppy, 0xb8000 text console](images/bios.png)

---

## Project layout

```
boot/
  boot.s            Real-mode BIOS boot sector (nasm).
  efi.s             UEFI loader (PE32+), built once by the Makefile.
  head.s            Kernel entry: paging setup + GOP framebuffer mapping.
kernel/             Process management, console, tty, drivers, syscalls.
mm/                 Memory management (8 MB, 2-level paging).
fs/                 Minix v1 filesystem + file/pipe/char/block drivers.
lib/                Kernel C library (string, ctype, ...).
init/               init/main.c — the first process.
rootfs/
  sh.c              The shell.
  update.c          /bin/update (placeholder).
  aout.lds          Linker script placing userland text at address 0.
  build_esp.sh      Builds the GPT + FAT16 UEFI system partition.
  run*.sh           QEMU boot harnesses (BIOS / UEFI64).
  startup.nsh       UEFI shell fallback that launches the 64-bit loader.
include/            Kernel headers, incl. efifb.h (GOP handoff) and
                    vga_font.h (embedded 8x16 console font).
tools/
  build.c           Concatenates boot sector + system (1991 host tool).
  build_userland.c  ELF -> a.out converter for the userland.
  build_floppy.c    Minix v1 fs + floppy image builder.
  efi.lds           Linker script for the UEFI loader.
  system.lds        Linker script for the flat system image.
firmware/           Vendored OVMF firmware (.fd) images.
images/             Screenshots used in this README.
Makefile            Top-level build.
```

---

## How it works

### The single-floppy system

The BIOS path boots from one 1.44 MB floppy that carries the entire system.
Sector 0 is the real-mode boot sector (`boot/boot.s`); the rest holds the
kernel and, at a fixed sector offset, the Minix v1 root filesystem. The
staging constants (`FD_ROOT_SECTOR`, `FD_FS_SECTORS`, `FD_FS_RAM_ADDR`) live
in `include/linux/config.h` and are parsed by the kernel, the boot loader,
and `tools/build_floppy.c` so they cannot drift apart.

### The UEFI GOP console

1. `boot/efi.s` is loaded by the UEFI firmware as a PE/COFF image and
   `efi_main()` runs. It locates the **Graphics Output Protocol** and, if
   present, records the framebuffer geometry (base, size, width, height,
   pixel format) at a fixed physical address (`0x90200`, see
   `include/linux/efifb.h`).
2. It stages the system image at `0x0` and the root filesystem at
   `FD_FS_RAM_ADDR`, then jumps to the kernel's `startup_32`
   (`boot/head.s`).
3. `head.s` sets up paging and, if the GOP record is present, maps the
   framebuffer's 4 MB region into the kernel page table using a reserved
   page table (`setup_fb`).
4. `kernel/console.c` detects the record and renders the console into the
   linear framebuffer using the embedded 8×16 font (`include/linux/vga_font.h`).
   The font is embedded because the GOP path does not expose the VGA font
   ROM at `0xc0000` (it reads back as zeros in graphics mode). Because the
   framebuffer sits above the 8 MB identity map and is absent from a
   process's page table, each draw is done with `CR3=0` (the kernel page
   table) and the caller's `CR3` is restored afterwards.
5. If there is no GOP — or the framebuffer is above 4 GB, which a 32-bit
   kernel cannot map — the loader switches the VGA to 80×25 text mode and
   the console falls back to the original `0xb8000` text buffer.

### The UEFI system partition

`rootfs/build_esp.sh` creates a 16 MB GPT disk with a single EFI System
Partition (type `EF00`) and builds a FAT16 filesystem containing the standard
fallback boot path:

```
/EFI/BOOT/BOOTX64.EFI     64-bit UEFI loader
```

The `.efi` embeds the whole system (kernel + root filesystem) via `incbin`,
so the ESP is a single self-contained boot artifact — the UEFI analogue of
`build/floppy.img`. Because the build cannot use loop devices, the FAT
filesystem is built as a standalone file and spliced into the disk image at
the partition's start LBA.

---

## Notes & limitations

- This is the **authentic Linux 0.01 source**, with only the changes needed
  to build under a modern toolchain and to add the UEFI/GOP console. It is a
  historical artifact, not a security- or feature-complete OS.
- The 8 MB memory limit and the 0.01 feature set are inherent to the original
  kernel.
- The BIOS path and the UEFI fallback (no GOP / fb above 4 GB) require the
  **onboard VGA** to display the `0xb8000` console; on a machine whose
  primary display is a separate GPU, only the GOP framebuffer path will show
  output.
- The UEFI 64-bit path is the recommended one for modern hardware.

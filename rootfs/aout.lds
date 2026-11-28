/*
 * Linker script for 0.01-kernel userland.
 *
 * fs/exec.c loads the executable contiguously: text at address 0, data
 * right after it.  The a.out file is [header 1024][image], and the
 * kernel copies file->memory 1:1, so the linked image must be
 * file-offset == virtual-address.  The ALIGN before .data makes ld emit
 * a separate RW LOAD segment (the gap is just file padding).
 */
ENTRY(main)
SECTIONS
{
	. = 0;
	.text : { *(.text.startup) *(.text .text.*) }
	.rodata : { *(.rodata .rodata.*) *(.srodata .srodata.*) }
	. = ALIGN(4096);
	.data : { *(.data .data.*) *(.got.plt) *(.got) }
	.bss : { *(COMMON) *(.bss .bss.*) }
	/DISCARD/ : { *(.note.*) *(.eh_frame*) *(.comment) }
}

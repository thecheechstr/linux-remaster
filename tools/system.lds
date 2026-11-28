/*
 * system.lds - link script for the 0.01 system image.
 *
 * The 1991 a.out link put all kernel text in one section with head.o
 * first, so startup_32 ended up at 0 and nothing but the startup code
 * lived below 0x3000 (setup_paging overwrites 0x0-0x2FFF with the page
 * directory and the first two page tables). Modern gcc splits .text into
 * subsections and the default linker script puts .text.startup /
 * .text.unlikely before .text, which would place init's main() inside
 * that overwritten area. Keep .text first to match the 1991 layout.
 */
ENTRY(startup_32)
SECTIONS
{
	. = 0;
	.text : {
		*(.text)
		*(.text.unlikely .text.*_unlikely .text.unlikely.*)
		*(.text.exit .text.exit.*)
		*(.text.startup .text.startup.*)
		*(.text.hot .text.hot.*)
		*(SORT_BY_NAME(.text.sorted.*))
		*(.text .stub .text.* .gnu.linkonce.t.*)
	}
	.rodata : { *(.rodata .rodata.* .gnu.linkonce.r.*) }
	.eh_frame : { *(.eh_frame) }
	.data.rel.ro : { *(.data.rel.ro .data.rel.ro.*) }
	.got.plt : { *(.got.plt) }
	.data : { *(.data .data.* .gnu.linkonce.d.*) }
	.bss : { *(COMMON) *(.bss .bss.* .sbss .sbss.*) }
	/* a.out auto-symbol: one past the end of the whole data segment
	 * (data + bss). fs/buffer.c places the buffer-cache buffer_head
	 * array here, so it must sit above every kernel object - in
	 * particular above user_stack/mem_map/free_list in .bss - or the
	 * cache clobbers the kernel's main stack and paging tables. */
	PROVIDE(end = .);
}

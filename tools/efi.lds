/*
 * efi.lds - link script for the UEFI boot loader (boot/efi.s).
 *
 * Used with `ld -m i386pep` (PE32+/X64). The image base (0x400000) must
 * match the --image-base passed to ld; the image contains no relocations
 * (all references are RIP-relative), so the firmware must be able to load
 * it at that base - with 16MB of RAM it can.
 *
 * Each section starts on a 4kB boundary (the UEFI spec requires section
 * RVAs to be multiples of SectionAlignment).
 *
 * The first 0x400 bytes of the image are reserved for the PE headers
 * (SizeOfHeaders). The first section must not start at RVA 0: EDK II's
 * PeCoffLoaderGetPeHeader() rejects any section whose VirtualAddress is
 * below SizeOfHeaders with EFI_UNSUPPORTED, which the UEFI shell reports
 * as "Script Error Status: Unsupported".
 */
ENTRY(efi_main)
SECTIONS
{
	. = 0x400000 + 0x400;
	.text : {
		*(.text)
	}
	. = ALIGN(0x1000);
	.rodata : {
		*(.rodata .rodata.*)
	}
	. = ALIGN(0x1000);
	.data : {
		*(.data .data.*)
	}
	. = ALIGN(0x1000);
	/*
	 * BSS (the st/gop pointers). NOLOAD is deliberately NOT used here:
	 * GNU ld's PE backend emits SizeOfRawData = VirtualSize for a
	 * (NOLOAD) section, but OVMF's PE/COFF loader rejects any section
	 * whose SizeOfRawData is non-zero while PointerToRawData is 0
	 * (the whole image is then refused with EFI_UNSUPPORTED at boot).
	 * Leaving the section loadable makes ld emit SizeOfRawData = 0 for
	 * the NOBITS input - the correct BSS encoding, which loads fine.
	 */
	.bss : {
		*(.bss .bss.*)
	}
	. = ALIGN(0x1000);
	.sysimg : {
		KEEP(*(.sysimg))
	}
	. = ALIGN(0x1000);
	.fsimg : {
		KEEP(*(.fsimg))
	}
}

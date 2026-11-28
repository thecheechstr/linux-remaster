#ifndef _EFIFB_H
#define _EFIFB_H

/*
 * UEFI GOP framebuffer handoff.
 *
 * When the kernel is booted by the UEFI loader (boot/efi.s), the loader
 * queries the Graphics Output Protocol (GOP) and records the framebuffer
 * geometry at EFI_FB_INFO_ADDR. head.s maps the framebuffer's 4MB region
 * into the kernel page table (the reserved pg2 page table), and
 * kernel/console.c renders the console into the linear framebuffer using
 * the embedded 8x16 VGA font (vga_font.h).
 *
 * The BIOS path (boot/boot.s) never writes this structure, so the magic
 * stays 0 and the console falls back to the legacy 0xb8000 text buffer.
 *
 * NOTE: the framebuffer lives above the 8MB identity map that head.s
 * builds, and a process's page table (mm/memory.c copies only the first
 * 0xA0 pages of the kernel table on the first fork) does not include it.
 * console.c therefore performs each framebuffer draw with CR3=0 (the
 * kernel page table) and restores the caller's CR3 afterwards.
 */

#define EFI_FB_MAGIC     0x474F5031	/* "GOP1" */
#define EFI_FB_INFO_ADDR 0x90200	/* just past the 0x901FE cursor bytes */

struct efi_fb_info {
	unsigned int magic;		/* EFI_FB_MAGIC when valid */
	unsigned int base;		/* framebuffer physical base (low 32 bits) */
	unsigned int size;		/* framebuffer size in bytes */
	unsigned int width;		/* horizontal resolution, pixels */
	unsigned int height;		/* vertical resolution, pixels */
	unsigned int pixel_format;	/* EFI_GOP_PIXEL_FORMAT_* */
	unsigned int base_hi;	/* framebuffer base (high 32 bits); 0 when
					   the base is below 4GB. Non-zero
					   means the framebuffer is above 4GB
					   and a 32-bit kernel cannot map it,
					   so the console falls back to the
					   0xb8000 text buffer. */
};

#endif

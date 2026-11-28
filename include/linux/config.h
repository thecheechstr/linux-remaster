#ifndef _CONFIG_H
#define _CONFIG_H

/* #define LASU_HD */
#define LINUS_HD

/*
 * Amount of ram memory (in bytes, 640k-1M not discounted). Currently 8Mb.
 * Don't make this bigger without making sure that there are enough page
 * directory entries (boot/head.s)
 */
#if	defined(LINUS_HD)
#define HIGH_MEMORY (0x800000)
#elif	defined(LASU_HD)
#define HIGH_MEMORY (0x400000)
#else
#error "must define hd"
#endif

/* End of buffer memory. Must be 0xA0000, or > 0x100000, 4096-byte aligned */
#if (HIGH_MEMORY>=0x600000)
#define BUFFER_END 0x200000
#else
#define BUFFER_END 0xA0000
#endif

/*
 * Root device at bootup: the boot floppy itself (fd major 2, minor 0).
 * See kernel/floppy.c and tools/build_floppy.c.
 */
#define ROOT_DEV 0x200

/*
 * The whole system lives on one floppy, but a protected-mode kernel
 * cannot use the BIOS disk services: head.s overwrites the real-mode
 * IVT with the page tables, and trap_init() claims vectors 17-31 (so
 * int 0x13 from the kernel would hit its own "reserved" handler).
 * Instead, boot/boot.s loads the entire filesystem image into RAM at
 * FD_FS_RAM_ADDR while it still can (real mode), and kernel/floppy.c
 * serves block reads/writes as copies to/from that image.
 *
 * FD_ROOT_SECTOR: first disk sector of the fs image; must be a whole
 * track (multiple of 18) and past the end of the kernel Image.
 * FD_FS_SECTORS: size of the staged image in 512-byte sectors (= number
 * of filesystem zones times 2).  It must be a multiple of 128 so that
 * the staged size is a whole number of the loader's 64kB segments and
 * boot.s stops exactly at the end of the image.
 * FD_FS_RAM_ADDR: where boot.s stages the image.  It must be REAL RAM
 * (the 640k-1M region 0xA0000-0x100000 is the memory hole and is NOT
 * backed by RAM - staging there made the image unreadable), reachable
 * in real mode (segment = addr/16 fits in 16 bits, i.e. below ~1Mb),
 * clear of the kernel Image (0x0-end), the system's temporary home
 * (0x10000-0x10000+SYSSIZE) and the relocated boot code (0x90000), and
 * it must survive both do_move (boot.s) and buffer_init (fs/buffer.c).
 * buffer_init allocates buffer data downward from BUFFER_END and, when
 * it reaches 0x100000, jumps down to FD_FS_RAM_ADDR, so it never uses
 * [FD_FS_RAM_ADDR, 0x100000); being below LOW_MEM the page allocator
 * cannot hand it out either.  0x60000 gives a 128k window
 * (0x60000-0x80000) that satisfies all of the above.
 * tools/build_floppy.c parses all three from here so the kernel and
 * the image builder cannot drift apart.
 */
#define FD_ROOT_SECTOR	270
#define FD_FS_SECTORS	256
#define FD_FS_RAM_ADDR	0x60000

/*
 * HD type. If 2, put 2 structures with a comma. If just 1, put
 * only 1 struct. The structs are { HEAD, SECTOR, TRACKS, WPCOM, LZONE, CTL }
 *
 * NOTE. CTL is supposed to be 0 for drives with less than 8 heads, and
 * 8 if heads >= 8. Don't know why, and I haven't tested it on a drive with
 * more than 8 heads, but that is what the bios-listings seem to imply. I
 * just love not having a manual.
 */
#if	defined(LASU_HD)
#define HD_TYPE { 7,35,915,65536,920,0 }
#elif	defined(LINUS_HD)
#define HD_TYPE { 5,17,980,300,980,0 },{ 5,17,980,300,980,0 }
#else
#error "must define a hard-disk type"
#endif

#endif

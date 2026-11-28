/*
 * floppy.c - "floppy" block device for the root filesystem.
 *
 * The whole system (kernel + Minix v1 root fs) lives on one 1.44MB
 * boot floppy, but a protected-mode kernel cannot use the BIOS disk
 * services: head.s overwrites the real-mode IVT with the page
 * tables, and trap_init() claims vectors 17-31, so an int 0x13 from
 * here would dispatch to the kernel's own "reserved" handler instead
 * of the BIOS.  Instead, boot/boot.s loads the entire filesystem
 * image into RAM at FD_FS_RAM_ADDR while it still can (real mode),
 * and this driver serves block reads and writes as copies to/from
 * that image.  main() marks those pages used in mem_map via
 * reserve_pages() (mm/memory.c) so the page allocator never hands
 * them out.
 *
 * Only drive 0, minor 0 (the whole disk) is supported.  Filesystem
 * block b lives at byte b*BLOCK_SIZE of the image; on the floppy the
 * image starts at sector FD_ROOT_SECTOR (the sectors before it hold
 * the boot sector and the kernel).  The constants live in
 * include/linux/config.h; tools/build_floppy.c parses them from
 * there, so the kernel and the image builder cannot drift apart.
 */
#include <linux/config.h>
#include <linux/fs.h>
#include <linux/kernel.h>

static char * fd_fs = (char *) FD_FS_RAM_ADDR;

void rw_floppy(int rw, struct buffer_head * bh)
{
	long off;

	if (MINOR(bh->b_dev))
		return;			/* only the whole disk is supported */
	off = (long) bh->b_blocknr * BLOCK_SIZE;
	if (off + BLOCK_SIZE > FD_FS_SECTORS*512)
		return;			/* out of range: leave buffer stale */

	if (rw == WRITE) {
		__asm__ volatile ("cld;rep;movsl"
			:
			: "S" (bh->b_data), "D" (fd_fs+off), "c" (BLOCK_SIZE/4)
			: "memory");
		bh->b_dirt = 0;
	} else {
		__asm__ volatile ("cld;rep;movsl"
			:
			: "S" (fd_fs+off), "D" (bh->b_data), "c" (BLOCK_SIZE/4)
			: "memory");
		bh->b_uptodate = 1;
	}
}

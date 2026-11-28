/*
 * build_floppy.c
 *
 * Build the single boot floppy (build/floppy.img) for the 0.01 kernel, and
 * the raw root filesystem image (build/fs.img) that the UEFI loaders embed.
 *
 * The whole system lives on one 1.44MB floppy:
 *   sector 0 ..                the kernel Image from 'make'
 *                              (512-byte boot sector + system)
 *   sector FD_ROOT_SECTOR ..   the Minix v1 root filesystem
 *
 * The FD_* staging constants are parsed from include/linux/config.h - the
 * single source of truth shared with the kernel (kernel/floppy.c) and the
 * boot loader (boot/boot.s).
 *
 * Kernel requirements this must match (kernel/floppy.c, fs/super.c,
 * fs/inode.c):
 *   ROOT_DEV 0x200 (include/linux/config.h) -> floppy 0, minor 0
 *     (whole disk; fs block b at floppy sector FD_ROOT_SECTOR + 2b,
 *     1024-byte blocks)
 *   superblock at block 1, imap block 2, zmap block 3, inode table
 *     from block 4, 32 inodes/block, 32-byte d_inode
 *   directories are files of 16-byte entries {u16 inode; char name[14]}
 *   char devices carry their dev number in i_zone[0]
 *
 * Inputs  (relative to the tree root, run from there by the Makefile):
 *   build/Image, build/rootfs/obj/sh, build/rootfs/obj/update
 * Outputs:
 *   build/floppy.img (1.44MB), build/fs.img (the raw fs image)
 *
 * This is the C replacement for rootfs/build_floppy.py.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#define SECT   512
#define BLOCK  1024
#define MAGIC  0x137F		/* SUPER_MAGIC */
#define LOGZ   10		/* log2(1024) */

#define S_IFREG 0100000
#define S_IFDIR 0040000
#define S_IFCHR 0020000
#define INODE_TIME 0x657A0000

#define FS_INODES    32
#define IMAP         1
#define ZMAP         1
#define INODE_BLOCKS ((FS_INODES + 31) / 32)
#define FIRSTDATA    (2 + IMAP + ZMAP + INODE_BLOCKS)	/* = 5 */

#define FLOPPY_SECTS (80 * 2 * 18)	/* 2880 */
#define FLOPPY_SIZE  (FLOPPY_SECTS * SECT)

static long FD_ROOT_SECTOR, FD_FS_SECTORS, FD_FS_RAM_ADDR;
static int FS_ZONES;

static void die(const char *msg)
{
	fprintf(stderr, "build_floppy: %s\n", msg);
	exit(1);
}

static uint16_t le16(const unsigned char *p) { uint16_t v; memcpy(&v, p, 2); return v; }
static uint32_t le32(const unsigned char *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static void put16(unsigned char *p, uint16_t v) { memcpy(p, &v, 2); }
static void put32(unsigned char *p, uint32_t v) { memcpy(p, &v, 4); }

static unsigned char *read_file(const char *path, size_t *size)
{
	FILE *f = fopen(path, "rb");
	unsigned char *buf;
	long len;

	if (!f)
		die(path);
	if (fseek(f, 0, SEEK_END) < 0)
		die("fseek");
	len = ftell(f);
	if (len < 0)
		die("ftell");
	rewind(f);
	buf = malloc(len ? len : 1);
	if (!buf)
		die("malloc");
	if (fread(buf, 1, len, f) != (size_t)len)
		die("fread");
	fclose(f);
	*size = (size_t)len;
	return buf;
}

static void write_file(const char *path, const void *buf, size_t len)
{
	FILE *f = fopen(path, "wb");
	if (!f)
		die(path);
	if (fwrite(buf, 1, len, f) != len)
		die("fwrite");
	fclose(f);
}

/* read a #define value (decimal or 0x hex) from include/linux/config.h */
static long parse_define(const char *text, const char *name)
{
	char pat[128];
	const char *p;
	long v;

	snprintf(pat, sizeof pat, "#define %s", name);
	p = strstr(text, pat);
	if (!p)
		die(name);
	p += strlen(pat);
	if (*p != ' ' && *p != '\t')
		die(name);
	while (*p == ' ' || *p == '\t')
		p++;
	v = strtol(p, NULL, 0);
	return v;
}

static void parse_config(void)
{
	size_t len;
	unsigned char *text = read_file("include/linux/config.h", &len);

	FD_ROOT_SECTOR = parse_define((char *)text, "FD_ROOT_SECTOR");
	FD_FS_SECTORS  = parse_define((char *)text, "FD_FS_SECTORS");
	FD_FS_RAM_ADDR = parse_define((char *)text, "FD_FS_RAM_ADDR");
	free(text);

	FS_ZONES = FD_FS_SECTORS / 2;
	if (FS_ZONES * 2 != FD_FS_SECTORS)
		die("FD_FS_SECTORS must be even");
	if (FD_ROOT_SECTOR % 18 != 0)
		die("FD_ROOT_SECTOR must be a whole track");
	if (FD_FS_SECTORS % 128 != 0)
		die("staged size must be whole 64kB loader segments");
	if (FD_FS_RAM_ADDR / 16 > 0xFFFF)
		die("FD_FS_RAM_ADDR must be reachable by a segment register");
}

/* ---- the fixed file table -------------------------------------------- */
#define NINO 11
static uint32_t fmode[NINO + 1];
static uint32_t fsize[NINO + 1];
static const unsigned char *fdata[NINO + 1];
static uint32_t fdev[NINO + 1];
static int fvalid[NINO + 1];

struct dent { int ino; char name[15]; };
static struct dent fdir[NINO + 1][8];
static int fndir[NINO + 1];

static void add_dent(int ino, int child, const char *name)
{
	if (fndir[ino] >= 8)
		die("too many directory entries");
	fdir[ino][fndir[ino]].ino = child;
	snprintf(fdir[ino][fndir[ino]].name, 15, "%s", name);
	fndir[ino]++;
}

static void set_file(int ino, uint32_t mode, uint32_t size,
		     const unsigned char *data, uint32_t dev)
{
	fmode[ino] = mode;
	fsize[ino] = size;
	fdata[ino] = data;
	fdev[ino]  = dev;
	fvalid[ino] = 1;
}

static int zone_alloc[NINO + 1][9];
static int nzones[NINO + 1];

/* build the fs image; returns a malloc'd buffer of FS_ZONES*BLOCK bytes */
static unsigned char *build_fs(const unsigned char *sh, size_t shlen,
			       const unsigned char *upd, size_t updl)
{
	unsigned char *fs;
	int ino, i;

	set_file(1,  S_IFDIR | 0755, 3 * 16, NULL, 0);	/* / */
	set_file(2,  S_IFDIR | 0755, 2 * 16, NULL, 0);	/* /bin */
	set_file(3,  S_IFDIR | 0755, 4 * 16, NULL, 0);	/* /dev */
	set_file(4,  S_IFREG | 0755, shlen, sh, 0);		/* /bin/sh */
	set_file(5,  S_IFREG | 0755, updl, upd, 0);		/* /bin/update */
	set_file(6,  S_IFDIR | 0755, 1 * 16, NULL, 0);	/* /usr */
	set_file(7,  S_IFDIR | 0755, 0, NULL, 0);		/* /usr/root */
	set_file(8,  S_IFCHR | 0666, 0, NULL, (4 << 8) | 0);
	set_file(9,  S_IFCHR | 0666, 0, NULL, (4 << 8) | 1);
	set_file(10, S_IFCHR | 0666, 0, NULL, (4 << 8) | 2);
	set_file(11, S_IFCHR | 0666, 0, NULL, (5 << 8) | 0);

	add_dent(1, 2, "bin"); add_dent(1, 3, "dev"); add_dent(1, 6, "usr");
	add_dent(2, 4, "sh");  add_dent(2, 5, "update");
	add_dent(3, 8, "tty0"); add_dent(3, 9, "tty1");
	add_dent(3, 10, "tty2"); add_dent(3, 11, "tty");
	add_dent(6, 7, "root");

	/* allocate one data zone per 1024-byte block, in inode order */
	{
		int z = FIRSTDATA;
		for (ino = 1; ino <= NINO; ino++) {
			int nb = (int)((fsize[ino] + BLOCK - 1) / BLOCK);
			if (nb > 9)
				die("file too large for direct zones");
			nzones[ino] = nb;
			for (i = 0; i < nb; i++)
				zone_alloc[ino][i] = z++;
		}
		if (z - 1 >= FS_ZONES)
			die("filesystem full");
	}

	fs = calloc(1, (size_t)FS_ZONES * BLOCK);

	/* superblock (block 1) */
	put16(fs + BLOCK + 0,  FS_INODES);
	put16(fs + BLOCK + 2,  FS_ZONES);
	put16(fs + BLOCK + 4,  IMAP);
	put16(fs + BLOCK + 6,  ZMAP);
	put16(fs + BLOCK + 8,  FIRSTDATA);
	put16(fs + BLOCK + 10, LOGZ);
	put32(fs + BLOCK + 12, 0x100000);
	put16(fs + BLOCK + 16, MAGIC);

	/* inode table (blocks 2+IMAP+ZMAP ..) */
	{
		int itab = 2 + IMAP + ZMAP;
		for (ino = 1; ino <= NINO; ino++) {
			int blk = itab + (ino - 1) / 32;
			int off = ((ino - 1) % 32) * 32;
			unsigned char *p = fs + blk * BLOCK + off;
			int dev = fdev[ino];
			put16(p + 0, (uint16_t)fmode[ino]);
			put16(p + 2, 0);			/* uid */
			put32(p + 4, fsize[ino]);
			put32(p + 8, INODE_TIME);
			p[12] = 0;			/* gid */
			p[13] = 1;			/* nlinks */
			for (i = 0; i < 9; i++) {
				int zn = 0;
				if (dev)
					zn = (i == 0) ? dev : 0;
				else if (i < nzones[ino])
					zn = zone_alloc[ino][i];
				put16(p + 14 + i * 2, (uint16_t)zn);
			}
		}
	}

	/* bitmaps. imap: bit n = inode n. zmap: bit b = zone FIRSTDATA-1+b */
	{
		unsigned char *imap = fs + 2 * BLOCK;
		unsigned char *zmap = fs + (2 + IMAP) * BLOCK;
		for (ino = 0; ino <= NINO; ino++)
			if (ino == 0 || fvalid[ino])
				imap[ino >> 3] |= 1 << (ino & 7);
		zmap[(FIRSTDATA - 1) >> 3] |= 1 << ((FIRSTDATA - 1) & 7);
		for (ino = 1; ino <= NINO; ino++)
			for (i = 0; i < nzones[ino]; i++) {
				int bit = zone_alloc[ino][i] - FIRSTDATA + 1;
				if (bit < 0 || bit >= BLOCK * 8)
					die("zmap bit out of range");
				zmap[bit >> 3] |= 1 << (bit & 7);
			}
	}

	/* data blocks */
	for (ino = 1; ino <= NINO; ino++) {
		const unsigned char *blob;
		uint32_t blen;
		if (fdata[ino]) {
			blob = fdata[ino];
			blen = fsize[ino];
		} else if (fndir[ino] || fsize[ino]) {
			/* directory: build the entry blob in place */
			blob = fs + (size_t)zone_alloc[ino][0] * BLOCK;
			blen = 0;
			for (i = 0; i < fndir[ino]; i++) {
				unsigned char *e = (unsigned char *)blob + blen;
				put16(e + 0, (uint16_t)fdir[ino][i].ino);
				memset(e + 2, 0, 14);
				memcpy(e + 2, fdir[ino][i].name,
				       strlen(fdir[ino][i].name));
				blen += 16;
			}
			/* blen already equals fsize[ino] for dirs */
		} else {
			continue;		/* char device: no data */
		}
		for (i = 0; i < nzones[ino]; i++) {
			size_t chunk = blen - (size_t)i * BLOCK;
			if (chunk > BLOCK)
				chunk = BLOCK;
			if (chunk)
				memcpy(fs + (size_t)zone_alloc[ino][i] * BLOCK,
				       blob + (size_t)i * BLOCK, chunk);
		}
	}
	return fs;
}

/* re-parse the image the way the kernel does, and dump the tree */
static void verify(const unsigned char *fs)
{
	uint32_t magic, firstdata;

	magic = le16(fs + BLOCK + 16);
	firstdata = le16(fs + BLOCK + 8);
	if (magic != MAGIC || firstdata != FIRSTDATA)
		die("verify: bad superblock");

	/* print the root directory and one level down */
	{
		const unsigned char *itab = fs + (2 + IMAP + ZMAP) * BLOCK;
		int z0 = le16(itab + 14);		/* ino 1 data zone */
		int size = (int)le32(itab + 4);	/* ino 1 size */
		int o, j;

		printf("root:");
		for (o = 0; o < size; o += 16) {
			int cino = le16(fs + (size_t)z0 * BLOCK + o);
			char nm[15];
			const unsigned char *e = itab + ((cino - 1) % 32) * 32;
			memcpy(nm, fs + (size_t)z0 * BLOCK + o + 2, 14);
			nm[14] = 0;
			printf(" %s", nm);
			/* descend into subdirectories */
			if ((le16(e) & 0170000) == S_IFDIR) {
				int sz = (int)le32(e + 4);
				int cz = le16(e + 14);
				printf(" [%s/]", nm);
				for (j = 0; j < sz; j += 16) {
					memcpy(nm, fs + (size_t)cz * BLOCK + j + 2, 14);
					nm[14] = 0;
					printf(" %s", nm);
				}
				printf("]");
			}
		}
		printf("\n");
	}
}

int main(void)
{
	size_t imagelen, shlen, updl;
	unsigned char *image, *sh, *upd, *fs;
	unsigned char *floppy;

	parse_config();

	image = read_file("build/Image", &imagelen);
	sh   = read_file("build/rootfs/obj/sh", &shlen);
	upd  = read_file("build/rootfs/obj/update", &updl);

	fs = build_fs(sh, shlen, upd, updl);
	verify(fs);
	if ((size_t)FS_ZONES * BLOCK != (size_t)FD_FS_SECTORS * SECT)
		die("fs size mismatch");

	/* the raw fs image, embedded in the UEFI loaders (boot/efi.s) */
	write_file("build/fs.img", fs, (size_t)FS_ZONES * BLOCK);

	floppy = calloc(1, FLOPPY_SIZE);
	if (imagelen > (size_t)FD_ROOT_SECTOR * SECT)
		die("Image overruns the filesystem");
	memcpy(floppy, image, imagelen);
	if ((size_t)FD_ROOT_SECTOR * SECT + (size_t)FS_ZONES * BLOCK > FLOPPY_SIZE)
		die("filesystem overruns the floppy");
	memcpy(floppy + (size_t)FD_ROOT_SECTOR * SECT, fs,
	       (size_t)FS_ZONES * BLOCK);
	write_file("build/floppy.img", floppy, FLOPPY_SIZE);

	printf("floppy.img: %d bytes, Image %zu bytes, fs %d bytes at sector "
	       "%ld (staged in RAM at 0x%lx)\n",
	       FLOPPY_SIZE, imagelen, FS_ZONES * BLOCK,
	       FD_ROOT_SECTOR, FD_FS_RAM_ADDR);
	return 0;
}

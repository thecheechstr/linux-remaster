/*
 * build_userland.c
 *
 * Build the userland executables for the 0.01 kernel: sh and update.
 *
 * Outputs (relative to the tree root, run from there by the Makefile):
 *   build/rootfs/obj/sh
 *   build/rootfs/obj/update
 *
 * The kernel's exec (fs/exec.c) loads a.out files:
 *   - N_MAGIC == ZMAGIC (0x10B), a_trsize == a_drsize == 0, a_syms == 0
 *   - header in the first 1024 bytes, text at file offset 1024, data right
 *     after the text, text linked at address 0, entry point in a_entry
 *   - file i_size must be >= 1024 + a_text + a_data + a_syms
 *
 * For each program we compile a 32-bit ELF (text at VMA 0, entry = main)
 * with the same gcc flags the old Python script used, then convert it to
 * that a.out layout. This is the C replacement for rootfs/build_userland.py.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <errno.h>

#define OBJ_DIR "build/rootfs/obj"

#define PT_LOAD 1
#define PF_X    1
#define PF_W    2

static void die(const char *msg)
{
	fprintf(stderr, "build_userland: %s\n", msg);
	exit(1);
}

/* read a whole file into a malloc'd buffer; *size gets the length */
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

/* create each directory component of path, ignoring EEXIST */
static void mkdir_p(const char *path)
{
	char buf[4096];
	char *p;

	snprintf(buf, sizeof buf, "%s", path);
	for (p = buf + 1; *p; p++) {
		if (*p == '/') {
			*p = 0;
			mkdir(buf, 0755);
			*p = '/';
		}
	}
	mkdir(buf, 0755);
}

/* little-endian reads (host is x86, little-endian) */
static uint16_t le16(const unsigned char *p)
{
	uint16_t v;
	memcpy(&v, p, 2);
	return v;
}
static uint32_t le32(const unsigned char *p)
{
	uint32_t v;
	memcpy(&v, p, 4);
	return v;
}
static void put32(unsigned char *p, uint32_t v)
{
	memcpy(p, &v, 4);
}

/* one PT_LOAD segment, as parsed from the ELF program header */
struct seg {
	uint32_t p_type;
	uint32_t p_flags;
	uint32_t p_offset;
	uint32_t p_vaddr;
	uint32_t p_filesz;
	uint32_t p_memsz;
};

static void compile_elf(const char *name)
{
	char cmd[1024];
	int rc;

	mkdir_p(OBJ_DIR);
	/*
	 * -g (when USERLAND_DEBUG=1) is passed through to gcc: the resulting
	 * <name>.elf carries DWARF for GDB, while the a.out image written to
	 * <name> is byte-identical (the .debug_* sections are not covered by
	 * any PT_LOAD segment, so they never reach the kernel).
	 */
	snprintf(cmd, sizeof cmd,
		 "gcc -m32 -O2 -std=gnu89 -fno-builtin -fomit-frame-pointer "
		 "-fno-stack-protector -nostdlib -static -no-pie %s"
		 "-Wl,--build-id=none -Wl,-Trootfs/aout.lds "
		 "-o %s/%s.elf rootfs/%s.c",
		 getenv("USERLAND_DEBUG") ? "-g " : "",
		 OBJ_DIR, name, name);
	rc = system(cmd);
	if (rc != 0)
		die("gcc failed");
}

/*
 * Convert build/rootfs/obj/<name>.elf to the a.out layout the kernel's
 * exec expects, writing build/rootfs/obj/<name>.
 */
static void to_aout(const char *name)
{
	char elfpath[512], outpath[512];
	unsigned char *d;
	size_t dlen;
	uint32_t e_entry, e_phoff, e_phentsize, e_phnum;
	unsigned i;
	struct seg segs[32];
	int nseg = 0;
	const struct seg *ro = NULL, *rw = NULL;
	uint32_t a_text, a_data, a_bss;
	unsigned char *text, *data;
	size_t textlen, datalen;
	unsigned char hdr[32];
	unsigned char *img;

	snprintf(elfpath, sizeof elfpath, "%s/%s.elf", OBJ_DIR, name);
	snprintf(outpath, sizeof outpath, "%s/%s", OBJ_DIR, name);

	compile_elf(name);
	d = read_file(elfpath, &dlen);
	if (dlen < 0x30 || memcmp(d, "\x7f" "ELF", 4) != 0)
		die("not an ELF file");

	e_entry   = le32(d + 0x18);
	e_phoff   = le32(d + 0x1C);
	e_phentsize = le16(d + 0x2A);
	e_phnum   = le16(d + 0x2C);

	for (i = 0; i < e_phnum && nseg < (int)sizeof segs / sizeof segs[0]; i++) {
		const unsigned char *ph = d + e_phoff + (size_t)i * e_phentsize;
		struct seg *s = &segs[nseg++];
		s->p_type   = le32(ph + 0);
		s->p_flags  = le32(ph + 24);
		s->p_offset = le32(ph + 4);
		s->p_vaddr  = le32(ph + 8);
		s->p_filesz = le32(ph + 16);
		s->p_memsz  = le32(ph + 20);
	}

	for (i = 0; i < nseg; i++) {
		if (segs[i].p_type != PT_LOAD)
			continue;
		if (segs[i].p_flags & PF_W)
			rw = &segs[i];
		else
			ro = &segs[i];
	}
	if (!ro || (rw && ro == rw))
		die("unexpected segment layout");
	if (ro->p_vaddr != 0)
		die("text segment not at VMA 0");

	if (rw) {
		if (ro->p_filesz > rw->p_vaddr)
			die("text segment overlaps data");
		a_text = rw->p_vaddr;          /* data starts here in memory */
		text = calloc(1, a_text ? a_text : 1);
		memcpy(text, d + ro->p_offset, ro->p_filesz);
		textlen = a_text;
		data = d + rw->p_offset;
		datalen = rw->p_filesz;
		a_data = rw->p_filesz;
		a_bss  = rw->p_memsz - rw->p_filesz;
	} else {
		a_text = ro->p_memsz;
		text = malloc(a_text ? a_text : 1);
		memcpy(text, d + ro->p_offset, a_text);
		textlen = a_text;
		data = NULL;
		datalen = 0;
		a_data = 0;
		a_bss  = 0;
	}

	/* header: magic, a_text, a_data, a_bss, a_syms, a_entry, a_tr, a_dr */
	memset(hdr, 0, sizeof hdr);
	put32(hdr + 0, 0x10B);
	put32(hdr + 4, a_text);
	put32(hdr + 8, a_data);
	put32(hdr + 12, a_bss);
	put32(hdr + 16, 0);
	put32(hdr + 20, e_entry);

	img = calloc(1, 1024 + a_text + a_data);
	memcpy(img, hdr, 32);
	memcpy(img + 1024, text, textlen);
	if (datalen)
		memcpy(img + 1024 + a_text, data, datalen);
	write_file(outpath, img, 1024 + a_text + a_data);

	/* verify what the kernel will see */
	{
		unsigned char *v = read_file(outpath, &dlen);
		uint32_t vm = le32(v + 0), vt = le32(v + 4), vd = le32(v + 8);
		uint32_t vb = le32(v + 12), vs = le32(v + 16), ve = le32(v + 20);
		uint32_t vtr = le32(v + 24), vdr = le32(v + 28);
		if (vm != 0x10B || vtr != 0 || vdr != 0 || vs != 0)
			die("verify: bad magic/fields");
		if (vt != a_text || vd != a_data || vb != a_bss || ve != e_entry)
			die("verify: bad sizes/entry");
		if (dlen != 1024 + vt + vd)
			die("verify: bad file size");
		printf("%s: text=%u data=%u bss=%u entry=0x%x size=%zu  OK\n",
		       name, vt, vd, vb, ve, dlen);
		free(v);
	}

	free(img);
	free(text);
	free(d);
}

int main(void)
{
	to_aout("sh");
	to_aout("update");
	return 0;
}

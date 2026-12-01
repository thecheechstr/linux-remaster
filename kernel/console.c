/*
 *	console.c
 *
 * This module implements the console io functions
 *	'void con_init(void)'
 *	'void con_write(struct tty_queue * queue)'
 * Hopefully this will be a rather complete VT102 implementation.
 *
 */

/*
 *  NOTE!!! We sometimes disable and enable interrupts for a short while
 * (to put a word in video IO), but this will work even for keyboard
 * interrupts. We know interrupts aren't enabled when getting a keyboard
 * interrupt, as we use trap-gates. Hopefully all is well.
 */

#include <linux/sched.h>
#include <linux/tty.h>
#include <linux/efifb.h>
#include <linux/vga_font.h>
#include <string.h>
#include <asm/io.h>
#include <asm/system.h>

#define SCREEN_START 0xb8000
#define SCREEN_END   0xc0000
#define LINES 25
#define COLUMNS 80
#define NPAR 16

/*
 * UEFI GOP framebuffer console.
 *
 * When the kernel is booted by the UEFI loader (boot/efi.s), the loader
 * records the Graphics Output Protocol framebuffer geometry at
 * EFI_FB_INFO_ADDR and head.s maps the framebuffer's 4MB region into the
 * kernel page table (the reserved pg2 page table). We then render the
 * console into the linear framebuffer using the embedded 8x16 VGA font
 * (vga_font_8x16) instead of writing 0xb8000 text cells.
 *
 * The font is embedded rather than copied from the VGA font ROM at 0xc0000
 * because the UEFI GOP framebuffer path does not expose that ROM (it reads
 * back as all zeros in graphics mode), so the glyphs would be blank.
 *
 * The framebuffer sits above the 8MB identity map and is not present in a
 * process's page table (mm/memory.c copies only the first 0xA0 pages of the
 * kernel table on the first fork), so every framebuffer access is done with
 * CR3=0 (the kernel page table) and the caller's CR3 is restored after.
 *
 * The BIOS path never writes the record, so fb_active stays 0 and the
 * legacy 0xb8000 text buffer is used unchanged.
 */
static const unsigned char *fb_font = vga_font_8x16;
static int fb_active = 0;
static unsigned char *fb_base;
static unsigned int fb_pitch;

static void fb_draw_char(char c);
static void fb_scrup(void);

extern void keyboard_interrupt(void);

static unsigned long origin=SCREEN_START;
static unsigned long scr_end=SCREEN_START+LINES*COLUMNS*2;
static unsigned long pos;
static unsigned long x,y;
static unsigned long top=0,bottom=LINES;
static unsigned long lines=LINES,columns=COLUMNS;
static unsigned long state=0;
static unsigned long npar,par[NPAR];
static unsigned long ques=0;
static unsigned char attr=0x07;

/*
 * this is what the terminal answers to a ESC-Z or csi0c
 * query (= vt100 response).
 */
#define RESPONSE "\033[?1;2c"

static inline void gotoxy(unsigned int new_x,unsigned int new_y)
{
	if (new_x>=columns || new_y>=lines)
		return;
	x=new_x;
	y=new_y;
	pos=origin+((y*columns+x)<<1);
}

static inline void set_origin(void)
{
	cli();
	outb_p(12,0x3d4);
	outb_p(0xff&((origin-SCREEN_START)>>9),0x3d5);
	outb_p(13,0x3d4);
	outb_p(0xff&((origin-SCREEN_START)>>1),0x3d5);
	sti();
}

static void scrup(void)
{
	if (fb_active) {
		fb_scrup();
		return;
	}
	if (!top && bottom==lines) {
		origin += columns<<1;
		pos += columns<<1;
		scr_end += columns<<1;
		if (scr_end>SCREEN_END) {
			__asm__("cld\n\t"
				"rep\n\t"
				"movsl\n\t"
				"movl %3,%1\n\t"
				"rep\n\t"
				"stosw"
				::"a" (0x0720),
				"c" ((lines-1)*columns>>1),
				"D" (SCREEN_START),
				"S" (origin),
				"m" (columns)
				);
			scr_end -= origin-SCREEN_START;
			pos -= origin-SCREEN_START;
			origin = SCREEN_START;
		} else {
			__asm__("cld\n\t"
				"rep\n\t"
				"stosl"
				::"a" (0x07200720),
				"c" (columns>>1),
				"D" (scr_end-(columns<<1))
				);
		}
		set_origin();
	} else {
		__asm__("cld\n\t"
			"rep\n\t"
			"movsl\n\t"
			"movl %3,%%ecx\n\t"
			"rep\n\t"
			"stosw"
			::"a" (0x0720),
			"c" ((bottom-top-1)*columns>>1),
			"D" (origin+(columns<<1)*top),
			"S" (origin+(columns<<1)*(top+1)),
			"m" (columns)
			);
	}
}

static void scrdown(void)
{
	__asm__("std\n\t"
		"rep\n\t"
		"movsl\n\t"
		"addl $2,%%edi\n\t"	/* %edi has been decremented by 4 */
		"movl %3,%%ecx\n\t"
		"rep\n\t"
		"stosw\n\t"
		"cld"
		::"a" (0x0720),
		"c" ((bottom-top-1)*columns>>1),
		"D" (origin+(columns<<1)*bottom-4),
		"S" (origin+(columns<<1)*(bottom-1)-4),
		"m" (columns)
		);
}

static void lf(void)
{
	if (y+1<bottom) {
		y++;
		pos += columns<<1;
		return;
	}
	scrup();
}

static void ri(void)
{
	if (y>top) {
		y--;
		pos -= columns<<1;
		return;
	}
	scrdown();
}

static void cr(void)
{
	pos -= x<<1;
	x=0;
}

static void del(void)
{
	if (x) {
		pos -= 2;
		x--;
		if (fb_active)
			fb_draw_char(' ');
		else
			*(unsigned short *)pos = 0x0720;
	}
}

static void csi_J(int par)
{
	long count;
	long start;

	switch (par) {
		case 0:	/* erase from cursor to end of display */
			count = (scr_end-pos)>>1;
			start = pos;
			break;
		case 1:	/* erase from start to cursor */
			count = (pos-origin)>>1;
			start = origin;
			break;
		case 2: /* erase whole display */
			count = columns*lines;
			start = origin;
			break;
		default:
			return;
	}
	__asm__("cld\n\t"
		"rep\n\t"
		"stosw\n\t"
		::"c" (count),
		"D" (start),"a" (0x0720)
		);
}

static void csi_K(int par)
{
	long count;
	long start;

	switch (par) {
		case 0:	/* erase from cursor to end of line */
			if (x>=columns)
				return;
			count = columns-x;
			start = pos;
			break;
		case 1:	/* erase from start of line to cursor */
			start = pos - (x<<1);
			count = (x<columns)?x:columns;
			break;
		case 2: /* erase whole line */
			start = pos - (x<<1);
			count = columns;
			break;
		default:
			return;
	}
	__asm__("cld\n\t"
		"rep\n\t"
		"stosw\n\t"
		::"c" (count),
		"D" (start),"a" (0x0720)
		);
}

void csi_m(void)
{
	int i;

	for (i=0;i<=npar;i++)
		switch (par[i]) {
			case 0:attr=0x07;break;
			case 1:attr=0x0f;break;
			case 4:attr=0x0f;break;
			case 7:attr=0x70;break;
			case 27:attr=0x07;break;
		}
}

static inline void set_cursor(void)
{
	cli();
	outb_p(14,0x3d4);
	outb_p(0xff&((pos-SCREEN_START)>>9),0x3d5);
	outb_p(15,0x3d4);
	outb_p(0xff&((pos-SCREEN_START)>>1),0x3d5);
	sti();
}

static void respond(struct tty_struct * tty)
{
	char * p = RESPONSE;

	cli();
	while (*p) {
		PUTCH(*p,tty->read_q);
		p++;
	}
	sti();
	copy_to_cooked(tty);
}

static void insert_char(void)
{
	int i=x;
	unsigned short tmp,old=0x0720;
	unsigned short * p = (unsigned short *) pos;

	while (i++<columns) {
		tmp=*p;
		*p=old;
		old=tmp;
		p++;
	}
}

static void insert_line(void)
{
	int oldtop,oldbottom;

	oldtop=top;
	oldbottom=bottom;
	top=y;
	bottom=lines;
	scrdown();
	top=oldtop;
	bottom=oldbottom;
}

static void delete_char(void)
{
	int i;
	unsigned short * p = (unsigned short *) pos;

	if (x>=columns)
		return;
	i = x;
	while (++i < columns) {
		*p = *(p+1);
		p++;
	}
	*p=0x0720;
}

static void delete_line(void)
{
	int oldtop,oldbottom;

	oldtop=top;
	oldbottom=bottom;
	top=y;
	bottom=lines;
	scrup();
	top=oldtop;
	bottom=oldbottom;
}

static void csi_at(int nr)
{
	if (nr>columns)
		nr=columns;
	else if (!nr)
		nr=1;
	while (nr--)
		insert_char();
}

static void csi_L(int nr)
{
	if (nr>lines)
		nr=lines;
	else if (!nr)
		nr=1;
	while (nr--)
		insert_line();
}

static void csi_P(int nr)
{
	if (nr>columns)
		nr=columns;
	else if (!nr)
		nr=1;
	while (nr--)
		delete_char();
}

static void csi_M(int nr)
{
	if (nr>lines)
		nr=lines;
	else if (!nr)
		nr=1;
	while (nr--)
		delete_line();
}

static int saved_x=0;
static int saved_y=0;

static void save_cur(void)
{
	saved_x=x;
	saved_y=y;
}

static void restore_cur(void)
{
	x=saved_x;
	y=saved_y;
	pos=origin+((y*columns+x)<<1);
}

/*
 * Draw one character into the GOP framebuffer at (x, y) using the 8x16
 * font. The framebuffer is mapped only in the kernel page table, so run
 * the draw with CR3=0 and restore the caller's CR3 afterwards.
 */
static void fb_draw_char(char c)
{
	const unsigned char *glyph = fb_font + (c & 0xff) * 16;
	unsigned char *fb = fb_base + y * 16 * fb_pitch + x * 8 * 4;
	unsigned long cr3;
	int row, col;

	__asm__ volatile("movl %%cr3,%0" : "=r"(cr3));
	__asm__ volatile("movl %0,%%cr3" :: "r"(0) : "memory");
	for (row = 0; row < 16; row++) {
		unsigned char bits = glyph[row];
		for (col = 0; col < 8; col++)
			*(unsigned int *)(fb + row * fb_pitch + col * 4) =
				(bits & (0x80 >> col)) ? 0xFFFFFFFF : 0;
	}
	__asm__ volatile("movl %0,%%cr3" :: "r"(cr3) : "memory");
}

/*
 * Scroll the framebuffer console up by one line (16 pixels) and clear the
 * new bottom line. Only the 80x25 console area (640x400 px) is touched.
 */
static void fb_scrup(void)
{
	unsigned long cr3;
	int row;

	__asm__ volatile("movl %%cr3,%0" : "=r"(cr3));
	__asm__ volatile("movl %0,%%cr3" :: "r"(0) : "memory");
	for (row = 0; row < LINES - 1; row++)
		memcpy(fb_base + row * 16 * fb_pitch,
		       fb_base + (row + 1) * 16 * fb_pitch,
		       COLUMNS * 8 * 4);
	memset(fb_base + (LINES - 1) * 16 * fb_pitch, 0, COLUMNS * 8 * 4);
	__asm__ volatile("movl %0,%%cr3" :: "r"(cr3) : "memory");
}

void con_write(struct tty_struct * tty)
{
	int nr;
	char c;

	nr = CHARS(tty->write_q);
	while (nr--) {
		GETCH(tty->write_q,c);
		switch(state) {
			case 0:
				if (c>31 && c<127) {
					if (x>=columns) {
						x -= columns;
						pos -= columns<<1;
						lf();
					}
					if (fb_active)
						fb_draw_char(c);
					else
						__asm__("movb %2,%%ah\n\t"
							"movw %%ax,%1\n\t"
							::"a" (c),"m" (*(short *)pos),"r" (attr)
							);
					pos += 2;
					x++;
				} else if (c==27)
					state=1;
				else if (c==10 || c==11 || c==12) {
					lf();
				}
				else if (c==13)
					cr();
				else if (c==ERASE_CHAR(tty))
					del();
				else if (c==8) {
					if (x) {
						x--;
						pos -= 2;
					}
				} else if (c==9) {
					c=8-(x&7);
					x += c;
					pos += c<<1;
					if (x>columns) {
						x -= columns;
						pos -= columns<<1;
						lf();
					}
					c=9;
				}
				break;
			case 1:
				state=0;
				if (c=='[')
					state=2;
				else if (c=='E')
					gotoxy(0,y+1);
				else if (c=='M')
					ri();
				else if (c=='D')
					lf();
				else if (c=='Z')
					respond(tty);
				else if (x=='7')
					save_cur();
				else if (x=='8')
					restore_cur();
				break;
			case 2:
				for(npar=0;npar<NPAR;npar++)
					par[npar]=0;
				npar=0;
				state=3;
				if ((ques=(c=='?')))
					break;
			case 3:
				if (c==';' && npar<NPAR-1) {
					npar++;
					break;
				} else if (c>='0' && c<='9') {
					par[npar]=10*par[npar]+c-'0';
					break;
				} else state=4;
			case 4:
				state=0;
				switch(c) {
					case 'G': case '`':
						if (par[0]) par[0]--;
						gotoxy(par[0],y);
						break;
					case 'A':
						if (!par[0]) par[0]++;
						gotoxy(x,y-par[0]);
						break;
					case 'B': case 'e':
						if (!par[0]) par[0]++;
						gotoxy(x,y+par[0]);
						break;
					case 'C': case 'a':
						if (!par[0]) par[0]++;
						gotoxy(x+par[0],y);
						break;
					case 'D':
						if (!par[0]) par[0]++;
						gotoxy(x-par[0],y);
						break;
					case 'E':
						if (!par[0]) par[0]++;
						gotoxy(0,y+par[0]);
						break;
					case 'F':
						if (!par[0]) par[0]++;
						gotoxy(0,y-par[0]);
						break;
					case 'd':
						if (par[0]) par[0]--;
						gotoxy(x,par[0]);
						break;
					case 'H': case 'f':
						if (par[0]) par[0]--;
						if (par[1]) par[1]--;
						gotoxy(par[1],par[0]);
						break;
					case 'J':
						csi_J(par[0]);
						break;
					case 'K':
						csi_K(par[0]);
						break;
					case 'L':
						csi_L(par[0]);
						break;
					case 'M':
						csi_M(par[0]);
						break;
					case 'P':
						csi_P(par[0]);
						break;
					case '@':
						csi_at(par[0]);
						break;
					case 'm':
						csi_m();
						break;
					case 'r':
						if (par[0]) par[0]--;
						if (!par[1]) par[1]=lines;
						if (par[0] < par[1] &&
						    par[1] <= lines) {
							top=par[0];
							bottom=par[1];
						}
						break;
					case 's':
						save_cur();
						break;
					case 'u':
						restore_cur();
						break;
				}
		}
	}
	set_cursor();
}

/*
 *  void con_init(void);
 *
 * This routine initalizes console interrupts, and does nothing
 * else. If you want the screen to clear, call tty_write with
 * the appropriate escape-sequece.
 */
void con_init(void)
{
	register unsigned char a;
	struct efi_fb_info *fb = (struct efi_fb_info *) EFI_FB_INFO_ADDR;

	/*
	 * If the UEFI loader recorded a GOP framebuffer we can use, render into
	 * it. Accept the 32-bit pixel formats: 0 = RGB, 1 = BGR, 2 = BitMask
	 * (all 4 bytes per pixel). Reject 3 = BltOnly (no linear framebuffer)
	 * and anything above it. White-on-black text is channel-order
	 * independent, so the exact 32-bit format does not matter.
	 *
	 * base_hi must be 0: this is a 32-bit kernel and can only map the first
	 * 4GB of physical memory. If the firmware placed the framebuffer above
	 * 4GB we cannot reach it, so fall back to the 0xb8000 text buffer.
	 */
	if (fb->magic == EFI_FB_MAGIC && fb->pixel_format <= 2 &&
	    fb->base_hi == 0) {
		fb_active = 1;
		fb_base = (unsigned char *) fb->base;
		fb_pitch = fb->width * 4;
		/*
		 * Take over the display: clear the framebuffer to black so the
		 * UEFI firmware's boot-menu text and logo are gone. Done with
		 * CR3=0 because the framebuffer is only mapped in the kernel
		 * table.
		 *
		 * Only a single 4MB page-table region of the framebuffer is
		 * mapped (setup_fb). A real display's framebuffer is usually
		 * larger than that (1080p = 8MB, 4K = 32MB), so clearing the
		 * full height x width would write past the mapping and page
		 * fault. Clear only the rows that fit in the mapped region -
		 * that still covers the whole console and wipes the logo.
		 */
		{
			unsigned long cr3;
			unsigned int row, col;
			/* bytes of the mapped 4MB region that lie at/after fb_base */
			unsigned int mapped = 4u * 1024u * 1024u - (fb->base & 0x3fffffu);
			unsigned int maxrows = mapped / fb_pitch;
			unsigned int rows = fb->height < maxrows ? fb->height : maxrows;
			__asm__ volatile("movl %%cr3,%0" : "=r"(cr3));
			__asm__ volatile("movl %0,%%cr3" :: "r"(0) : "memory");
			for (row = 0; row < rows; row++)
				for (col = 0; col < fb->width; col++)
					*(unsigned int *)(fb_base + row * fb_pitch + col * 4) = 0;
			__asm__ volatile("movl %0,%%cr3" :: "r"(cr3) : "memory");
		}
	}

	gotoxy(*(unsigned char *)(0x90000+510),*(unsigned char *)(0x90000+511));
	set_trap_gate(0x21,&keyboard_interrupt);
	outb_p(inb_p(0x21)&0xfd,0x21);
	a=inb_p(0x61);
	outb_p(a|0x80,0x61);
	outb(a,0x61);
}

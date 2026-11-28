/*
 * dbgserial.h - minimal polled COM1 (0x3F8, 115200 8N1) output.
 *
 * The VGA console text is hard to read back out of a headless guest, so
 * the kernel mirrors the console (kernel/console.c) and panic messages
 * (kernel/panic.c) to the host serial port (qemu -serial file:...).
 *
 * NOTE: x86 I/O ports are a separate address space from memory; they
 * must be accessed with the in/out instructions (the outb/inb macros in
 * asm/io.h), not by dereferencing 0x3F8 as a pointer.
 */
#ifndef _DBG_SERIAL_H
#define _DBG_SERIAL_H

#include <asm/io.h>

#define DBG_COM1	0x3F8

static inline void dbg_serial_init(void)
{
	outb(0x00, DBG_COM1+1);	/* IER: disable interrupts */
	outb(0x80, DBG_COM1+3);	/* LCR: DLAB=1 (select divisor) */
	outb(0x01, DBG_COM1+0);	/* DLL: divisor low  (115200) */
	outb(0x00, DBG_COM1+1);	/* DLM: divisor high */
	outb(0x03, DBG_COM1+3);	/* LCR: 8N1, DLAB=0 */
	outb(0xC7, DBG_COM1+2);	/* FCR: enable + clear FIFO */
	outb(0x0B, DBG_COM1+4);	/* MCR: DTR|RTS */
}

static inline void dbg_serial_putc(char c)
{
	while (!(inb(DBG_COM1+5) & 0x20))	/* LSR bit5: THR empty */
		;
	outb(c, DBG_COM1);
}

static inline void dbg_serial_puts(const char *s)
{
	while (*s) {
		dbg_serial_putc(*s);
		s++;
	}
}

static inline void dbg_serial_hex(unsigned long v)
{
	static const char d[] = "0123456789abcdef";
	int i;
	dbg_serial_putc('0');
	dbg_serial_putc('x');
	for (i = 28; i >= 0; i -= 4)
		dbg_serial_putc(d[(v >> i) & 0xf]);
}

#endif

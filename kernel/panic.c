/*
 * This function is used through-out the kernel (includeinh mm and fs)
 * to indicate a major problem.
 */
#include <linux/kernel.h>
#include <asm/dbgserial.h>

volatile void panic(const char * s)
{
	printk("Kernel panic: %s\n\r",s);
	dbg_serial_init();
	dbg_serial_puts("Kernel panic: ");
	dbg_serial_puts(s);
	dbg_serial_puts("\r\n");
	for(;;);
}

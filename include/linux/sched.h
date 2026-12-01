#ifndef _SCHED_H
#define _SCHED_H

#define NR_TASKS 64
#define HZ 100

#define FIRST_TASK task[0]
#define LAST_TASK task[NR_TASKS-1]

#include <linux/head.h>
#include <linux/fs.h>
#include <linux/mm.h>

#if (NR_OPEN > 32)
#error "Currently the close-on-exec-flags are in one word, max 32 files/proc"
#endif

#define TASK_RUNNING		0
#define TASK_INTERRUPTIBLE	1
#define TASK_UNINTERRUPTIBLE	2
#define TASK_ZOMBIE		3
#define TASK_STOPPED		4

#ifndef NULL
#define NULL ((void *) 0)
#endif

extern int copy_page_tables(unsigned long from, unsigned long to, long size);
extern int free_page_tables(unsigned long from, long size);

extern void sched_init(void);
extern void schedule(void);
extern void trap_init(void);
extern void panic(const char * str);
extern int tty_write(unsigned minor,char * buf,int count);

typedef int (*fn_ptr)();

struct i387_struct {
	long	cwd;
	long	swd;
	long	twd;
	long	fip;
	long	fcs;
	long	foo;
	long	fos;
	long	st_space[20];	/* 8*10 bytes for each FP-reg = 80 bytes */
};

struct tss_struct {
	long	back_link;	/* 16 high bits zero */
	long	esp0;
	long	ss0;		/* 16 high bits zero */
	long	esp1;
	long	ss1;		/* 16 high bits zero */
	long	esp2;
	long	ss2;		/* 16 high bits zero */
	long	cr3;
	long	eip;
	long	eflags;
	long	eax,ecx,edx,ebx;
	long	esp;
	long	ebp;
	long	esi;
	long	edi;
	long	es;		/* 16 high bits zero */
	long	cs;		/* 16 high bits zero */
	long	ss;		/* 16 high bits zero */
	long	ds;		/* 16 high bits zero */
	long	fs;		/* 16 high bits zero */
	long	gs;		/* 16 high bits zero */
	long	ldt;		/* 16 high bits zero */
	long	trace_bitmap;	/* bits: trace 0, bitmap 16-31 */
	struct i387_struct i387;
};

struct task_struct {
/* these are hardcoded - don't touch */
	long state;	/* -1 unrunnable, 0 runnable, >0 stopped */
	long counter;
	long priority;
	long signal;
	fn_ptr sig_restorer;
	fn_ptr sig_fn[32];
/* various fields */
	int exit_code;
	unsigned long end_code,end_data,brk,start_stack;
	long pid,father,pgrp,session,leader;
	unsigned short uid,euid,suid;
	unsigned short gid,egid,sgid;
	long alarm;
	long utime,stime,cutime,cstime,start_time;
	unsigned short used_math;
/* file system info */
	int tty;		/* -1 if no tty, so it must be signed */
	unsigned short umask;
	struct m_inode * pwd;
	struct m_inode * root;
	unsigned long close_on_exec;
	struct file * filp[NR_OPEN];
/* ldt for this task 0 - zero 1 - cs 2 - ds&ss */
	struct desc_struct ldt[3];
/* tss for this task */
	struct tss_struct tss;
};

/*
 *  INIT_TASK is used to set up the first task table, touch at
 * your own risk!. Base=0, limit=0x9ffff (=640kB)
 */
#define INIT_TASK \
/* state etc */	{ 0,15,15, \
/* signals */	0,NULL,{(fn_ptr) 0,}, \
/* ec,brk... */	0,0,0,0,0, \
/* pid etc.. */	0,-1,0,0,0, \
/* uid etc */	0,0,0,0,0,0, \
/* alarm */	0,0,0,0,0,0, \
/* math */	0, \
/* fs info */	-1,0133,NULL,NULL,0, \
/* filp */	{NULL,}, \
	{ \
		{0,0}, \
/* ldt */	{0x9f,0xc0fa00}, \
		{0x9f,0xc0f200}, \
	}, \
/*tss*/	{0,PAGE_SIZE+(long)&init_task,0x10,0,0,0,0,(long)&pg_dir,\
	 0,0,0,0,0,0,0,0, \
	 0,0,0x17,0x17,0x17,0x17,0x17,0x17, \
	 _LDT(0),0x80000000, \
		{} \
	}, \
}

extern struct task_struct *task[NR_TASKS];
extern struct task_struct *last_task_used_math;
extern struct task_struct *current;
extern long volatile jiffies;
extern long startup_time;

#define CURRENT_TIME (startup_time+jiffies/HZ)

extern void sleep_on(struct task_struct ** p);
extern void interruptible_sleep_on(struct task_struct ** p);
extern void wake_up(struct task_struct ** p);

/*
 * Entry into gdt where to find first TSS. 0-nul, 1-cs, 2-ds, 3-syscall
 * 4-TSS0, 5-LDT0, 6-TSS1 etc ...
 */
#define FIRST_TSS_ENTRY 4
#define FIRST_LDT_ENTRY (FIRST_TSS_ENTRY+1)
#define _TSS(n) ((((unsigned long) n)<<4)+(FIRST_TSS_ENTRY<<3))
#define _LDT(n) ((((unsigned long) n)<<4)+(FIRST_LDT_ENTRY<<3))
#define ltr(n) __asm__("ltr %%ax"::"a" (_TSS(n)))
#define lldt(n) __asm__("lldt %%ax"::"a" (_LDT(n)))
#define str(n) \
__asm__("str %%ax\n\t" \
	"subl %2,%%eax\n\t" \
	"shrl $4,%%eax" \
	:"=a" (n) \
	:"a" (0),"i" (FIRST_TSS_ENTRY<<3))
/*
 *	switch_to(n) should switch tasks to task nr n, first
 * checking that n isn't the current task, in which case it does nothing.
 * This also clears the TS-flag if the task we switched to has used
 * tha math co-processor latest.
 */
#define switch_to(n) {\
struct {long a,b;} __tmp; \
__asm__("cmpl %%ecx,current\n\t" \
	"je 1f\n\t" \
	"xchgl %%ecx,current\n\t" \
	"movw %%dx,%1\n\t" \
	"ljmp *%0\n\t" \
	"cmpl %%ecx,%2\n\t" \
	"jne 1f\n\t" \
	"clts\n" \
	"1:" \
	::"m" (*&__tmp.a),"m" (*&__tmp.b), \
	"m" (last_task_used_math),"d" _TSS(n),"c" ((long) task[n])); \
}

#define PAGE_ALIGN(n) (((n)+0xfff)&0xfffff000)

/*
 * _set_base: write the 32-bit segment base into a descriptor.
 *
 * base[7:0] -> byte 2, base[15:8] -> byte 3, base[23:16] -> byte 4,
 * base[31:24] -> byte 7.
 *
 * The original 0.01 asm did
 *     movw %dx,[a+2] ; rorl $16,%edx ; movb %dl,[a+4] ; movb %dh,[a+7]
 * with %edx as an input-only operand ("d" (base)) and NO clobber list.
 * The rorl modifies %edx, but the compiler was not told, so it believed
 * %edx still held `base` afterwards.  When set_base() was called twice in
 * a row with the same value (fork: ldt[1] then ldt[2] = nr*0x4000000), the
 * compiler skipped reloading %edx for the second call and reused the stale
 * rotated value, writing a bogus base.  Write the bytes directly in C.
 */
#define _set_base(addr,base) \
do { \
	unsigned char *__b = (unsigned char *)(addr); \
	unsigned long __v = (unsigned long)(base); \
	__b[2] = (unsigned char)(__v); \
	__b[3] = (unsigned char)((__v >> 8) & 0xff); \
	__b[4] = (unsigned char)((__v >> 16) & 0xff); \
	__b[7] = (unsigned char)((__v >> 24) & 0xff); \
} while (0)

/*
 * _set_limit: write the 20-bit segment limit into a descriptor.
 *
 * limit[7:0] -> byte 0, limit[15:8] -> byte 1, limit[19:16] -> byte 6
 * bits 3:0 (the high nibble of byte 6 - G/DPL/type flags - is preserved).
 *
 * Like _set_base, the original asm used %edx as an input-only operand and
 * modified it (rorl) without a clobber, so back-to-back set_limit() calls
 * with equal arguments could reuse a stale register.  Write the bytes in C.
 */
#define _set_limit(addr,limit) \
do { \
	unsigned char *__b = (unsigned char *)(addr); \
	unsigned long __v = (unsigned long)(limit); \
	__b[0] = (unsigned char)(__v & 0xff); \
	__b[1] = (unsigned char)((__v >> 8) & 0xff); \
	__b[6] = (unsigned char)((__b[6] & 0xf0) | ((__v >> 16) & 0x0f)); \
} while (0)

#define set_base(ldt,base) _set_base( ((char *)&(ldt)) , base )
#define set_limit(ldt,limit) _set_limit( ((char *)&(ldt)) , (limit-1)>>12 )

/*
 * _get_base: read the 32-bit segment base out of a descriptor.
 *
 * base[15:0] is the word at offset 2, base[23:16] is byte 4,
 * base[31:24] is byte 7.
 *
 * The original 0.01 sequence
 *     movb byte7,%dh ; movb byte4,%dl ; shll $16,%edx ; movw word2,%dx
 * shifted byte7 OUT of the 32-bit register and left bits 24-31 holding the
 * undefined low byte of the incoming %edx.  The 1991 compiler happened to
 * leave %edx zero, so the high byte read back as 0 and the bug was invisible.
 * Modern gcc leaves arbitrary register garbage, so get_base() returned a
 * random high byte: two reads of the same (zero) descriptor disagreed
 * ("We don't support separate I&D") and the bogus base fed
 * copy_page_tables the wrong page-table address, corrupting memory.
 * Read the bytes directly in C so the result depends only on memory.
 */
#define _get_base(addr) ({\
unsigned long __base; \
const unsigned char *__b = (const unsigned char *)(addr); \
__base = (unsigned long)__b[2] | ((unsigned long)__b[3]<<8) | \
	((unsigned long)__b[4]<<16) | ((unsigned long)__b[7]<<24); \
__base;})

#define get_base(ldt) _get_base( ((char *)&(ldt)) )

#define get_limit(segment) ({ \
unsigned long __limit; \
__asm__("lsll %1,%0\n\tincl %0":"=r" (__limit):"r" (segment)); \
__limit;})

#endif

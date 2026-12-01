/*
 * sh.c -- minimal shell for the 0.01 kernel (root /bin/sh)
 *
 * The kernel (fs/exec.c) only executes stripped a.out files with a
 * ZMAGIC header, text starting at file offset 1024, and a text
 * segment smaller than 1024 bytes. build_userland.sh verifies this.
 *
 * Builtin: help, echo, ls [dir], exit
 * External commands are run as typed; a bare name is retried as
 * /bin/<name> before giving up.
 */

#define EXIT_N	1
#define FORK_N	2
#define READ_N	3
#define WRITE_N	4
#define OPEN_N	5
#define CLOSE_N	6
#define WAIT_N	7
#define EXEC_N	11
#define PAUSE_N	29

static long kcall(long n, long a, long b, long c)
{
	long r;

	__asm__ volatile ("int $0x80"
		: "=a" (r) : "0" (n), "b" (a), "c" (b), "d" (c) : "memory");
	return r;
}

static long len(const char * s)
{
	long n = 0;

	while (s[n])
		n++;
	return n;
}

static int streq(const char * a, const char * b)
{
	while (*a && *a == *b++)
		a++;
	return !*a;
}

static int has_slash(const char * s)
{
	while (*s && *s != '/')
		s++;
	return *s == '/';
}

static char line[128];
static char path[160];
static char help[] =
	"builtins: help echo ls exit\n"
	"commands: /bin/... (bare names try /bin)\n";

static void lsbuilt(const char * d)
{
	long fd, n, off;
	unsigned short ino;
	char db[1024];

	fd = kcall(OPEN_N, (long) d, 0, 0);
	if (fd < 0) {
		kcall(WRITE_N, 1, (long) "cannot open\n", 13);
		return;
	}
	n = kcall(READ_N, fd, (long) db, 1024);
	kcall(CLOSE_N, fd, 0, 0);
	if (n < 0)
		n = 0;
	for (off = 0; off + 16 <= n; off += 16) {
		ino = *(unsigned short *) (db + off);
		if (!ino)
			break;
		kcall(WRITE_N, 1, (long) (db + off + 2), 14);
		kcall(WRITE_N, 1, (long) "  ", 2);
	}
	kcall(WRITE_N, 1, (long) "\n", 1);
}

static char * envp[] = { "HOME=/usr/root", 0 };

int main(void)
{
	char * argv[9];
	int argc, i;
	long n, pid;

	for (;;) {
		kcall(WRITE_N, 1, (long) "sh> ", 4);
		n = kcall(READ_N, 0, (long) line, 128);
		if (n < 0)
			n = 0;
		if (n > 127)
			n = 127;		/* keep room for the NUL below */
		/*
		 * line[] is reused every iteration and READ only overwrites the
		 * first n bytes.  If this line is shorter than the previous one,
		 * the parser (which stops on a NUL) would run past the end of the
		 * new line into the stale bytes left behind.  Zero the tail so a
		 * short line can never see leftover data from a longer one.
		 */
		for (i = n; i < 128; i++)
			line[i] = 0;
		while (n > 0 && (line[n-1] == '\n' || line[n-1] == '\r'))
			line[--n] = 0;
		argc = 0;
		for (i = 0; i < 128 && line[i]; i++) {
			if (line[i] == ' ' || line[i] == '\t')
				continue;
			if (argc == 8)
				break;
			argv[argc++] = line + i;
			while (line[i] && line[i] != ' ' && line[i] != '\t')
				i++;
			if (line[i])
				line[i] = 0;
		}
		argv[argc] = 0;
		if (!argc)
			continue;
		if (streq(argv[0], "exit"))
			break;
		if (streq(argv[0], "help")) {
			kcall(WRITE_N, 1, (long) help, len(help));
			continue;
		}
		if (streq(argv[0], "echo")) {
			for (i = 1; i < argc; i++) {
				kcall(WRITE_N, 1, (long) argv[i], len(argv[i]));
				kcall(WRITE_N, 1, (long) " ", 1);
			}
			kcall(WRITE_N, 1, (long) "\n", 1);
			continue;
		}
		if (streq(argv[0], "ls")) {
			lsbuilt(argc > 1 ? argv[1] : "/");
			continue;
		}
		pid = kcall(FORK_N, 0, 0, 0);
		if (pid == 0) {
			if (kcall(EXEC_N, (long) argv[0], (long) argv,
				  (long) envp) < 0) {
				if (!has_slash(argv[0])) {
					path[0] = '/';
					path[1] = 'b';
					path[2] = 'i';
					path[3] = 'n';
					path[4] = '/';
					for (i = 0; argv[0][i]; i++)
						path[5 + i] = argv[0][i];
					path[5 + i] = 0;
					kcall(EXEC_N, (long) path, (long) argv,
					      (long) envp);
				}
				kcall(WRITE_N, 1, (long) "command not found\n",
				      19);
				kcall(EXIT_N, 1, 0, 0);
			}
		} else if (pid > 0)
			kcall(WAIT_N, -1, 0, 0);
	}
	/*
	 * main() IS the program entry point (there is no crt0), so there is
	 * no caller and no valid return address on the stack.  Returning from
	 * main would make the epilogue's `ret` pop the exec-setup area (argc /
	 * argv / envp) as a return address and jump into that data.  Exit via
	 * the syscall instead.
	 */
	kcall(EXIT_N, 0, 0, 0);
	for (;;)
		__asm__ volatile ("int $0x80" : : "a" ((long) PAUSE_N));
}

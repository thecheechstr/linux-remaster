/*
 * update.c -- /bin/update
 *
 * init (init/main.c) execs /bin/update as its first child before
 * starting the shell.  It must stay alive: init() calls wait(), which
 * reaps ANY child, so if this program exits, init prints "child ...
 * died", syncs and exits with the shell still running.
 *
 * This is a placeholder that parks itself in an endless pause loop
 * (zero CPU).  Replace main() with real update logic if needed.
 */
#define PAUSE_N	29

int main(void)
{
	for (;;)
		__asm__ volatile ("int $0x80" : : "a" ((long) PAUSE_N));
	return 0;
}

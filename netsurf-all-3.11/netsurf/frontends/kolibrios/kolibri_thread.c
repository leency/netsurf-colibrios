/*
 * Per-thread libc state for threads started with a bare sysfn 51.
 *
 * The kernel gives every new thread a fresh, ZEROED TLS page (taskman.inc,
 * create_thread: user_alloc PAGE_SIZE into APPDATA.tls_base). newlib's own
 * create_thread() goes through __thread_startup (crt2.c), which fills in the
 * two words libc lives on:
 *
 *   fs:8   the stack's low limit -- which gthr-kos32 uses as THE THREAD ID
 *          of a recursive mutex, the lock around every malloc;
 *   fs:16  this thread's struct _reent (errno, strtod's Balloc freelist,
 *          stdio) -- __getreent() is `movl %fs:16`.
 *
 * NetSurf's three threads (Web Workers, the disc-cache writer, the bytecode
 * cache writer) called _ksys_create_thread() directly and got neither. So
 * every one of them had thread id 0 -- two workers were "the same owner" to
 * the malloc lock and walked into dlmalloc together -- and _REENT was NULL,
 * i.e. libc kept its per-thread state at address 0, on top of the image's
 * header and the first functions of .text. nike.com (15 workers) died in
 * malloc on a worker stack; web.telegram.org in __Balloc under strtod;
 * netflix and forbes on a heap nobody could account for (2026-09-21).
 *
 * Call nsk_thread_init() first thing in the thread, before anything that can
 * reach libc; nsk_thread_fini() last, before the thread leaves.
 */

#include <stdlib.h>
#include <string.h>
#include <sys/reent.h>

#include "kolibrios/kolibri_thread.h"

extern void __sinit(struct _reent *);

void nsk_thread_init(void *stack_low, void *stack_high)
{
	struct _reent *ent;

	/* The id first: the calloc below takes the malloc lock. Any non-zero
	 * value unique to the thread will do, and the stack's base is both. */
	__asm__ __volatile__(
		"movl %0, %%fs:8\n\t"
		"movl %1, %%fs:12"
		:
		: "r"(stack_low), "r"(stack_high)
		: "memory");

	ent = calloc(1, sizeof(*ent));
	if (ent == NULL) {
		return;
	}
	_REENT_INIT_PTR_ZEROED(ent);
	__asm__ __volatile__("movl %0, %%fs:16" : : "r"(ent) : "memory");
	__sinit(ent);
}

void nsk_thread_fini(void)
{
	struct _reent *ent;

	__asm__ __volatile__("movl %%fs:16, %0" : "=r"(ent));
	if (ent == NULL || ent == _global_impure_ptr) {
		return;
	}
	/* free() through the global state: this thread's is going away. */
	__asm__ __volatile__("movl %0, %%fs:16"
			     : : "r"(_global_impure_ptr) : "memory");

	/* This newlib has no _reclaim_reent(). What a worker's own state can
	 * own is strtod/dtoa's bigints: the freelist table (mprec.c, _Kmax 15)
	 * and the chains hanging off it, each a separate calloc. */
	if (ent->_freelist != NULL) {
		int k;

		for (k = 0; k <= 15; k++) {
			struct _Bigint *b = ent->_freelist[k];

			while (b != NULL) {
				struct _Bigint *next = b->_next;

				free(b);
				b = next;
			}
		}
		free(ent->_freelist);
	}
	/* Two more bigints live outside the freelist: dtoa's last result
	 * (freed only by the next dtoa call) and pow5mult's cache of powers
	 * of five, a chain through _next. Every worker that ever printed or
	 * parsed a double left them behind. */
	if (ent->_result != NULL) {
		free(ent->_result);
	}
	{
		struct _Bigint *b = ent->_p5s;

		while (b != NULL) {
			struct _Bigint *next = b->_next;

			free(b);
			b = next;
		}
	}
	free(ent);
}

/*
 * Allocation counters and heap guard for the ColibriOS frontend.
 *
 * ColibriOS hands out memory a PAGE at a time: the smallest allocation the
 * kernel will make is 4 KiB and every size is rounded up to a multiple of it.
 * A code path that mallocs a dozen small blocks per call therefore does not
 * cost a dozen pointer bumps, it costs a dozen page operations -- which is
 * invisible to any measurement taken on a hosted libc, and is exactly the
 * shape of libcss selection (a class-chain array per stylesheet, a bloom
 * filter, a computed style, a custom-property set, per element).
 *
 * So the zone profiler needs allocation counts next to its cycle counts. The
 * four allocator entry points are wrapped at link time (--wrap=malloc etc. in
 * the frontend Makefile), which catches callers inside the C library and the
 * component libraries as well -- nothing has to be recompiled to be counted.
 *
 * The counters are only touched while the profiler is on, so an ordinary run
 * pays one predictable branch per allocation.
 *
 * THE HEAP GUARD (NSK_HEAP_GUARD, on by default)
 *
 * A page fault inside free() with a garbage chunk pointer says the heap
 * metadata was smashed, and says nothing whatever about who smashed it: the
 * overrunning write happened thousands of allocations earlier, and newlib's
 * dlmalloc only trips over the wreckage when it next has to unlink the chunk.
 * The stack dump at that point names the victim, never the culprit.
 *
 * The guard turns that into a report at (or near) the moment of damage. Every
 * wrapped allocation becomes
 *
 *     [ 32-byte header ][ ... caller's bytes ... ][ 8-byte tail ]
 *      ^ magic, size, serial,                      ^ fixed pattern
 *        allocation site, list links
 *
 * and the caller sees the middle. A write past the end of a block lands in
 * the tail, a write before it lands in the header, and both are checked
 * when the block is freed and by every sweep (nsk_heap_guard_check_all()),
 * which the allocator runs itself once per nsk_heap_guard_sweep_every
 * allocations. Freed blocks are not returned to the heap at once: they are
 * poisoned with 0xDD and held in a quarantine, so a use-after-free write is
 * caught the same way -- as a broken poison pattern rather than as a
 * mysterious fault later on.
 *
 * Each report carries the allocation site (and, for a quarantined block, the
 * free site) as a raw code address, which tools/sym.py turns into a function
 * and offset. That, not the fault address, is what identifies the bug.
 *
 * Two things to know before trusting it:
 *
 *  - The guard shifts the pointer the caller sees, so anything that allocates
 *    through the wrapped entry points and frees through an unwrapped one --
 *    a direct _free_r()/_realloc_r() on a wrapped malloc's pointer -- corrupts
 *    the heap by itself. Nothing in the tree does that today; if the guard
 *    ever makes a previously stable build fault immediately at startup, this
 *    is the first thing to suspect.
 *  - A pointer that arrives at free() without our magic is passed straight to
 *    the real free(), which is what makes the opposite mix (allocated inside
 *    the C library before/around the wrap, freed here) harmless.
 *
 * The cost is 40 bytes and a few stores per allocation, plus the sweeps, so
 * this is a hunting build, not a shipping one: set NSK_HEAP_GUARD=0 in the
 * frontend Makefile to compile every bit of it back out.
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * NetSurf is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; version 2 of the License.
 *
 * NetSurf is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "kolibrios/kolibri_alloc.h"
#include "kolibrios/kolibri_debug.h"
#include "kolibrios/kolibri_prof.h"

/* Kernel page granularity: see the note at the top of the file. */
#define NSK_ALLOC_PAGE 4096u

struct nsk_alloc_counters nsk_alloc;


/* How big a block really is, asked of the allocator's own chunk header.
 *
 * There is no malloc_usable_size() to call: the SDK's newlib is dlmalloc 2.8
 * (contrib/sdk/sources/newlib/libc/stdlib/mallocr.c) built without it. The
 * layout is fixed and public in that file, so read it directly --
 *
 *     mem2chunk(mem) = mem - TWO_SIZE_T_SIZES     (8 on this 32-bit target)
 *     chunk->head    = mem[-1]                    (size | flag bits)
 *     chunksize(p)   = head & ~FLAG_BITS          (FLAG_BITS = 7)
 *     usable         = chunksize(p) - overhead_for(p)
 *     overhead_for   = is_mmapped(p) ? 8 : 4      (is_mmapped: head & 3 == 0)
 *
 * -- which is exactly what dlmalloc's own usable_size does. Reading four
 * bytes below a live pointer is always mapped, so a wrong guess here would
 * show up as nonsense in the counter, never as a fault; the clamp below
 * refuses a size no real block can have rather than let one bad read poison
 * the running total. */
#define NSK_CHUNK_FLAG_BITS  ((size_t) 7)
#define NSK_CHUNK_INUSE_BITS ((size_t) 3)
#define NSK_CHUNK_SANE_MAX   ((size_t) 256u * 1024u * 1024u)

static inline size_t nsk_chunk_usable(const void *mem)
{
	size_t head = ((const size_t *) mem)[-1];
	size_t size = head & ~NSK_CHUNK_FLAG_BITS;
	size_t over = ((head & NSK_CHUNK_INUSE_BITS) == 0) ? 8u : 4u;

	if (size <= over || size > NSK_CHUNK_SANE_MAX)
		return 0;

	return size - over;
}

/* The live total is the allocator's own (kolibri_dlmalloc.c, NSK-LIVE): it
 * sees every block, newlib's included, in both builds. */
extern size_t nsk_dl_inuse;

unsigned int nsk_live_kb(void)
{
	return (unsigned int) (nsk_dl_inuse / 1024u);
}

/* The plain wrap set, used when the guard is compiled out. With the guard on,
 * the Makefile wraps the reentrant forms instead and these go unreferenced --
 * see the note at the top of the guard below. */
void *__real_malloc(size_t size);
void *__real_calloc(size_t n, size_t size);
void *__real_realloc(void *ptr, size_t size);
void __real_free(void *ptr);

/**
 * Charge one allocation of \a size bytes.
 *
 * Pages are what the kernel actually moves, so they are counted alongside the
 * bytes asked for: the gap between the two is the waste, and on a path that
 * allocates 16-byte nodes the gap is the whole story.
 */
static inline void nsk_alloc_charge(size_t size)
{
	if (nsk_prof_enabled == 0)
		return;

	nsk_alloc.calls++;
	nsk_alloc.bytes += size;
	nsk_alloc.pages += (size + NSK_ALLOC_PAGE - 1) / NSK_ALLOC_PAGE;
}

/* The allocator formats its own lines rather than calling snprintf(). The reports come
 * from inside the allocator, sometimes while holding the guard's lock, and newlib's
 * printf machinery is entitled to allocate -- which would come straight back
 * through __wrap_malloc and deadlock on a lock that is not recursive. These
 * two helpers append to a fixed buffer and never touch stdio. */
struct nskg_line {
	char buf[192];
	size_t len;
};

static void nskg_puts(struct nskg_line *l, const char *s)
{
	while (*s != '\0' && l->len + 1 < sizeof(l->buf))
		l->buf[l->len++] = *s++;
	l->buf[l->len] = '\0';
}

static void nskg_putnum(struct nskg_line *l, uint32_t v, int hex)
{
	static const char digits[] = "0123456789abcdef";
	char tmp[12];
	unsigned int base = hex ? 16u : 10u;
	int n = 0;

	do {
		tmp[n++] = digits[v % base];
		v /= base;
	} while (v != 0);

	while (n-- > 0 && l->len + 1 < sizeof(l->buf))
		l->buf[l->len++] = tmp[n];
	l->buf[l->len] = '\0';
}

static void nskg_field(struct nskg_line *l, const char *name, uint32_t v,
		int hex)
{
	nskg_puts(l, name);
	nskg_putnum(l, v, hex);
}


/* ------------------------------------------------------------------------ */
/* Big-allocation trace                                                     */
/* ------------------------------------------------------------------------ */

/*
 * ColibriOS reserves user memory lazily: fn 68.12 marks the pages
 * MEM_BLOCK_RESERVED and the page-fault handler commits them one at a time,
 * so a process can hold half a gigabyte of address space long before it has
 * touched -- and therefore paid for -- any of it. When alloc_page finally
 * comes up empty the fault is delivered to the app instead, at whatever
 * instruction happened to write the first uncommitted word.
 *
 * That is how docs.google.com killed the browser on 2026-08-31: a page fault
 * at __malloc_r+0x15b, which is dlmalloc storing the header of the new top
 * chunk after a split -- the first touch of a segment the kernel could not
 * back. The taskbar and Eolite followed a moment later with faults in KERNEL
 * mode, the usual sign that the machine, not the program, is out of memory.
 *
 * The trace on that run could say only that fn 9 climbed from 105 MB to 627
 * MB, and that one step of it was +299 MB against 256 MB of physical memory
 * handed back at the same instant -- a quarter-gigabyte block growing into a
 * half-gigabyte one. Nothing named the caller.
 *
 * So: every allocation of NSK_BIG_ALLOC_KB or more is logged with its return
 * address (tools/sym.py resolves it), and so is its free. Only big blocks are
 * remembered, in a directly-mapped table keyed on the pointer, so an ordinary
 * free pays one shift, one load and one compare -- there is no size lookup
 * and no accounting that can drift. A slot collision costs one unreported
 * free, never a wrong number.
 */

#ifndef NSK_BIG_ALLOC_KB
#define NSK_BIG_ALLOC_KB 4096
#endif

#define NSK_BIG_MIN   ((size_t) (NSK_BIG_ALLOC_KB) * 1024u)
#define NSK_BIG_SLOTS 256u

static struct nsk_big_slot {
	void *ptr;
	uint32_t size;
} nsk_big_tab[NSK_BIG_SLOTS];

static size_t nsk_big_bytes;		/**< held by the blocks in the table */
static unsigned int nsk_big_live;	/**< how many those are */
static int nsk_big_busy;		/**< re-entry guard for the report */

static inline unsigned int nsk_big_slot_of(const void *ptr)
{
	return (unsigned int) (((uintptr_t) ptr >> 12) & (NSK_BIG_SLOTS - 1u));
}

/**
 * Log one big-block event, with the memory picture as the kernel sees it.
 *
 * mem= is reserved address space and free= is physical RAM: the gap between
 * them is exactly the debt this process has not been asked to pay yet, and
 * watching the two together is what tells a legitimately large working set
 * apart from a buffer nobody ever released.
 */
static void nsk_big_say(const char *what, const void *ptr, size_t size,
		uint32_t site)
{
	struct nskg_line l;

	/* nsk_log() goes through stdio, which is entitled to allocate. */
	if (nsk_big_busy != 0)
		return;
	nsk_big_busy = 1;

	l.len = 0;
	l.buf[0] = '\0';
	nskg_puts(&l, "HEAPBIG ");
	nskg_puts(&l, what);
	/* A "grow" line reports the process total, not a block: it has no
	 * pointer and no size of its own, and printing `size=0K ptr=0x0` on
	 * every one of them (1399 of the 1420 lines in one ibm.com run) said
	 * nothing at all. */
	if (ptr != NULL) {
		nskg_field(&l, " size=", (uint32_t) (size / 1024u), 0);
		nskg_field(&l, "K ptr=0x", (uint32_t) (uintptr_t) ptr, 1);
	}
	nskg_field(&l, " site=0x", site, 1);
	nskg_field(&l, " big=", (uint32_t) (nsk_big_bytes / 1024u), 0);
	nskg_field(&l, "K/", nsk_big_live, 0);
	nskg_field(&l, " mem=", nsk_used_ram_kb(), 0);
	nskg_field(&l, "K free=", nsk_free_ram_kb(), 0);
	nskg_puts(&l, "K\n");
	nsk_log(l.buf);
	/* The run this is for ends in a page fault, so a line held in the
	 * buffer is a line that never happened. */
	nsk_log_flush();

	nsk_big_busy = 0;
}

/** Start watching \a ptr if it is big enough to matter. */
/*
 * The other shape of the same failure: no single allocation is large, the
 * reserved total just climbs. Sampling fn 9 on every allocation would be a
 * syscall per malloc, so it is read once every NSK_GROW_EVERY of them and a
 * line goes out whenever the total has passed a fresh NSK_GROW_STEP_KB mark.
 * The site on that line is whoever happened to be allocating at the sample,
 * which is a hint and not a verdict -- the surrounding trace says what the
 * browser was doing, and the spacing of the marks says how fast it costs.
 */
#define NSK_GROW_STEP_KB (16u * 1024u)
#define NSK_GROW_EVERY   1024u

static uint32_t nsk_big_ticks;
static unsigned int nsk_big_mark_kb;

/*
 * Running out is worth a line of its own.
 *
 * A guest that exhausts its RAM used to leave nothing behind: the allocation
 * returns NULL, whoever asked either handles it or does not, and the process
 * is gone moments later -- with no fault box (the kernel's own dtext OOM path
 * corrupts the caller before any exception is raised) and so nothing from the
 * crash handler either. 2026-09-06, -m 512, four tomshardware loads in one
 * process: 365 MB reserved, 47 MB left, then the window simply vanished and
 * the taskbar came back with unlabelled icons.
 *
 * So: a WARNING as the free RAM crosses down through a threshold, and a line
 * for every refused allocation. Both carry the caller (tools/sym.py resolves
 * it) and both flush, because whatever follows may not get the chance.
 */
#define NSK_LOWMEM_KB (48u * 1024u)	/* warn below this much free RAM */

unsigned int nsk_heapfail_hits;		/* allocations refused */

/* Raised here, acted on by the main loop (nsk_lowmem_relieve() in gui.c).
 * NOT acted on here: this runs inside malloc, and every cache this wants to
 * drop frees memory -- re-entering the allocator from the middle of an
 * allocation is how the heap guard's own lock deadlocks. */
volatile int nsk_lowmem_pending;

static int nsk_lowmem_warned;

static void nsk_big_watch(uint32_t site)
{
	unsigned int used, free_kb;

	if ((++nsk_big_ticks & (NSK_GROW_EVERY - 1u)) != 0)
		return;

	free_kb = nsk_free_ram_kb();
	if (free_kb < NSK_LOWMEM_KB) {
		/* Once per excursion below the line, not once per sample:
		 * a page that sits near the limit would otherwise fill the
		 * log with the very lines that are hardest to lose. */
		if (!nsk_lowmem_warned) {
			nsk_lowmem_warned = 1;
			nsk_lowmem_pending = 1;
			nsk_big_say("lowmem", NULL, 0, site);
		}
	} else if (free_kb > NSK_LOWMEM_KB + (8u * 1024u)) {
		nsk_lowmem_warned = 0;	/* hysteresis, so it can warn again */
	}

	used = nsk_used_ram_kb();
	if (used < nsk_big_mark_kb + NSK_GROW_STEP_KB)
		return;

	nsk_big_mark_kb = used - (used % NSK_GROW_STEP_KB);
	nsk_big_say("grow", NULL, 0, site);
}

/** An allocation came back NULL. Say so, with who asked and for how much. */
static void nsk_heap_fail(size_t size, uint32_t site)
{
	nsk_heapfail_hits++;

	/* Only the first few: past that the heap is gone and every caller is
	 * failing, which adds pages of identical lines to a log that is
	 * about to stop. */
	nsk_lowmem_pending = 1;

	if (nsk_heapfail_hits > 16)
		return;

	nsk_big_say("FAIL", (const void *) 1, size, site);
}

static void nsk_big_note(void *ptr, size_t size, uint32_t site)
{
	unsigned int s;

	nsk_big_watch(site);

	/* Every wrapper -- malloc, calloc, realloc, and the _r twins, in both
	 * the guarded and the plain build -- passes its result through here,
	 * so this is the one place that sees a refusal. */
	if (ptr == NULL && size != 0) {
		nsk_heap_fail(size, site);
		return;
	}

	if (ptr == NULL || size < NSK_BIG_MIN)
		return;

	s = nsk_big_slot_of(ptr);
	if (nsk_big_tab[s].ptr != NULL) {
		nsk_big_bytes -= nsk_big_tab[s].size;
		nsk_big_live--;
	}
	nsk_big_tab[s].ptr = ptr;
	nsk_big_tab[s].size = (uint32_t) size;
	nsk_big_bytes += size;
	nsk_big_live++;

	nsk_big_say("alloc", ptr, size, site);
}

/** Stop watching \a ptr, silently; returns its size, or 0 if untracked. */
static size_t nsk_big_take(void *ptr)
{
	unsigned int s;
	size_t size;

	if (ptr == NULL)
		return 0;

	s = nsk_big_slot_of(ptr);
	if (nsk_big_tab[s].ptr != ptr)
		return 0;

	size = nsk_big_tab[s].size;
	nsk_big_tab[s].ptr = NULL;
	nsk_big_bytes -= size;
	nsk_big_live--;

	return size;
}

/* --- the allocation that cannot fail, and therefore kills the process ------
 *
 * ColibriOS hands out address space and finds the pages when they are first
 * touched. A malloc for more RAM than the machine has therefore does not
 * fail: it returns a good-looking pointer, and the process takes a page
 * fault later, somewhere else entirely, in code that did nothing wrong.
 * Every out-of-memory death this port has had wears that disguise --
 * `CRASH exc=14 ... free=4K` in _fill under the F10 screenshot
 * (2026-09-08), in rp_child under the realm dump (2026-09-09) -- and each
 * was patched where it happened to land.
 *
 * So measure a big request against the RAM that exists BEFORE making it,
 * and refuse it with NULL when it does not fit. NULL is an answer the tree
 * already handles everywhere; a page fault is not. The low-memory relief is
 * raised on the way out, so the caches are trimmed and a later attempt has
 * room.
 *
 * Only big requests pay the two fn18 syscalls, and only when the
 * allocator's own free space cannot cover them anyway: this newlib almost
 * never returns memory to the kernel, so a browser that has peaked at
 * 200 MB carries tens of megabytes it can hand out without asking. */
#define NSK_HUGE_MIN        (1u * 1024u * 1024u)
#define NSK_HUGE_MARGIN_KB  (8u * 1024u)


static int nsk_ram_refuses(size_t size, uint32_t site)
{
	unsigned int need_kb, free_kb, owned_kb, live_kb;

	if (size < NSK_HUGE_MIN)
		return 0;

	/* A size this large is a corrupted length, not a request: rounding it
	 * up to KiB would wrap and read as small. */
	if (size > (size_t) 0xF0000000u) {
		nsk_heap_fail(size, site);
		return 1;
	}

	need_kb = (unsigned int) ((size + 1023u) / 1024u);

	/* Already ours: the gap between the process footprint and the live
	 * total is heap the allocator holds and is not using. It is an upper
	 * bound rather than a figure -- the reserve also covers the stack
	 * block, the image and every fragment too small to reuse -- so the
	 * request has to fit inside it with the same margin the kernel is
	 * asked for, not merely equal it. */
	live_kb = nsk_live_kb();
	owned_kb = nsk_used_ram_kb();
	owned_kb = (owned_kb > live_kb) ? owned_kb - live_kb : 0u;
	if (owned_kb >= need_kb + NSK_HUGE_MARGIN_KB)
		return 0;

	free_kb = nsk_free_ram_kb();
	if (free_kb >= need_kb + NSK_HUGE_MARGIN_KB)
		return 0;

	nsk_heap_fail(size, site);	/* logs, and raises the relief */

	return 1;
}

/** Stop watching \a ptr and say so. */
static void nsk_big_free(void *ptr, uint32_t site)
{
	size_t size = nsk_big_take(ptr);

	if (size != 0)
		nsk_big_say("free", ptr, size, site);
}

#ifndef NSK_HEAP_GUARD
#define NSK_HEAP_GUARD 1
#endif

#if NSK_HEAP_GUARD

/* ------------------------------------------------------------------------ */
/* Heap guard                                                               */
/* ------------------------------------------------------------------------ */

/*
 * The guard wraps BOTH the plain allocator and the reentrant one.
 *
 * `--wrap=malloc` catches everything that calls malloc() by name -- the whole
 * browser and every component library -- but not newlib itself. Its own
 * allocations go through the reentrant forms: strdup() is _strdup_r() calling
 * _malloc_r(), likewise strndup() and the rest of the C library. Those blocks
 * were invisible, so an overrun of a strdup buffer smashed its neighbour's
 * chunk header without tripping a single red zone -- which is what bing.com
 * produced on 2026-08-13: repeated aborts inside dlmalloc's own corruption
 * trap with the guard live and completely silent.
 *
 * Wrapping the reentrant forms INSTEAD of the plain ones was tried first, on
 * the theory that malloc() is itself a call to _malloc_r() and so one wrap
 * would catch both. That is FALSE on this libc, and dangerous: the call from
 * free() to _free_r() is resolved locally and is never wrapped. Disassemble
 * free() to see it -- 5 instructions, then `call` straight to the real
 * _free_r. So that build left malloc()/free() unguarded while strdup() blocks
 * were guarded on the way in and freed through the UNWRAPPED _free_r on the
 * way out, handing dlmalloc a pointer 32 bytes into a chunk. That is exactly
 * the mixed-allocation hazard warned about at the top of this file.
 *
 * So both sets are wrapped, and whether the plain->reentrant call is wrapped
 * or resolved locally stops mattering: either way the allocation is guarded
 * exactly once.
 *
 * That only holds because the guard's own allocations go to __real__malloc_r,
 * the RAW reentrant allocator, and never to __real_malloc. __real_malloc is
 * the real malloc(), whose body on this libc calls _malloc_r -- which is
 * wrapped -- so allocating through it would re-enter the guard and recurse
 * until the stack ran out. Verified by disassembly, not by reasoning: real
 * malloc() here is five instructions and a call straight to ___wrap__malloc_r.
 *
 * The reent comes from where newlib's own malloc() gets it, fs:[0x10]. Reading
 * it directly (rather than keeping the first one a wrapper was handed) means
 * the guard is never in the position of needing a reent it has not been given
 * yet -- __wrap_malloc() is handed none at all.
 */
void *__real__malloc_r(void *r, size_t size);
void *__real__realloc_r(void *r, void *ptr, size_t size);
void __real__free_r(void *r, void *ptr);

static inline void *nskg_reent(void)
{
	void *r;

	__asm__ __volatile__ ("mov %%fs:0x10, %0" : "=r" (r));

	return r;
}

static inline void *nskg_real_malloc(size_t size)
{
	return __real__malloc_r(nskg_reent(), size);
}

static inline void *nskg_real_realloc(void *ptr, size_t size)
{
	return __real__realloc_r(nskg_reent(), ptr, size);
}

static inline void nskg_real_free(void *ptr)
{
	__real__free_r(nskg_reent(), ptr);
}

/** Header magic of a block the caller still owns ("NSKH"). */
#define NSKG_LIVE   0x484B534Eu
/** Header magic of a block sitting in the quarantine ("NSKD"). */
#define NSKG_DEAD   0x444B534Eu
/* Quarantine drain found the block written to after its free; kept (leaked)
 * and in the table so a further free/realloc of it is reported by name. */
#define NSKG_DAMAGED 0x584B534Eu
/** The two words written immediately after the caller's bytes. */
#define NSKG_TAIL_A 0xA5C3F00Du
#define NSKG_TAIL_B 0x5A3C0FF2u
/** Filler for a freed block, and for the slack a realloc could not preserve. */
#define NSKG_POISON 0xDD

/** Bytes of freed memory held back to catch use-after-free. Held blocks are
 * pure overhead, so this is a compromise: large enough that a stale pointer
 * is usually still pointing at poison when it is written through, small
 * enough not to change how the browser behaves under memory pressure.
 *
 * Raised from 1MB on 2026-08-13, for the class of bug that had been getting
 * through. An over-released REFERENCE COUNT frees a block that other owners
 * still point at, and that free is perfectly well formed -- no red zone is
 * touched, so the guard has nothing to report at the time. It becomes visible
 * only when one of the surviving owners touches the block afterwards, and only
 * for as long as the block is still in quarantine: then the second free is
 * reported as a double-free carrying BOTH sites, and a write through the stale
 * pointer breaks the poison. At 1MB a busy page drains the quarantine in
 * milliseconds and the window was closing before the second owner ever ran.
 *
 * A hold-everything quarantine (512MB) was tried on 2026-08-13 and is
 * SELF-DEFEATING on this platform, do not repeat it: a bing load churns
 * hundreds of MB in its first seconds, so real OOM arrives almost at once,
 * and from then on allocations fail into the nskg_full path -- which hands
 * blocks out UNGUARDED. Coverage silently collapses exactly when the hunt
 * needs it. 8MB holds a stale pointer poisoned for a useful window without
 * pushing the guest into OOM. */
#define NSKG_QUARANTINE_MAX (8u * 1024u * 1024u)

/** After this many reports the guard goes quiet and only counts. One real bug
 * hit in a loop would otherwise fill the log with the same line. */
#define NSKG_REPORT_MAX 32

struct nskg_head {
	uint32_t magic;
	uint32_t size;			/**< caller's bytes */
	uint32_t seq;			/**< allocation serial */
	uint32_t site;			/**< return address of the allocator */
	struct nskg_head *prev;
	struct nskg_head *next;
	uint32_t free_site;		/**< return address of the free() */
	uint32_t pad;			/**< keeps the payload 8-byte aligned */
};

#define NSKG_HDR  ((size_t) sizeof(struct nskg_head))
#define NSKG_TAIL ((size_t) 8)

/* 5000 while hunting the bing over-release: with the quarantine never
 * draining, the sweep is what turns a stale write into a report, and 20000
 * allocations of latency between the write and its report is a lot of log to
 * read backwards. */
unsigned int nsk_heap_guard_sweep_every = 5000;
unsigned int nsk_heap_guard_errors;

/* Live blocks are a doubly linked list so free() can unlink in O(1); the
 * quarantine is a FIFO so the oldest free is the first one really released,
 * which is the order that keeps a stale pointer poisoned for longest. */
static struct nskg_head *nskg_live;
static struct nskg_head *nskg_quar_head, *nskg_quar_tail;
static size_t nskg_quar_bytes;
static uint32_t nskg_seq;
static unsigned int nskg_reports;
static unsigned int nskg_since_sweep;

/* The JS engine runs on a thread of its own, so two callers can be inside the
 * allocator at once and the lists need protecting. A spinlock is enough: the
 * critical sections are a handful of stores. */
static volatile int nskg_lock;

/* The span of header addresses the guard has ever handed out.
 *
 * "Is this pointer ours?" was answered by reading the magic at ptr - NSKG_HDR,
 * which is only safe for a pointer that IS ours: the header of a guarded block
 * belongs to the same allocation as its payload, so it is mapped by
 * construction. A FOREIGN pointer has no such guarantee, and newlib hands out
 * plenty of them -- its internals allocate through the reentrant forms
 * (_malloc_r et al), which link-time --wrap does not cover, so every
 * strdup()/strndup() block arrives at free() unguarded. dlmalloc puts an
 * 8-byte header on a large block taken straight from the kernel, so such a
 * payload sits at page+8 and ptr - 0x20 is in the PRECEDING page -- which is
 * not mapped. That is a page fault inside free(), with a stack that names
 * whoever happened to be freeing a big strndup: svgtiny_parse_svg() reading
 * redhat.com's SVG logos did it every load.
 *
 * A guarded header is always inside this span, so anything outside it can be
 * rejected without a read. It is a filter, not a proof -- a foreign pointer
 * whose header address happens to land inside the span is still read -- but
 * those addresses are in the region the guard itself allocates from and are
 * therefore mapped, which is the difference between a bogus report and a
 * dead process. */
static uintptr_t nskg_hdr_lo = (uintptr_t) -1;
static uintptr_t nskg_hdr_hi;

/** Is \a ptr inside the span at all? Cheap, and never dereferences. */
static inline bool nskg_in_span(const void *ptr)
{
	uintptr_t h = (uintptr_t) ptr - NSKG_HDR;

	return h >= nskg_hdr_lo && h <= nskg_hdr_hi;
}

/* Exact membership.
 *
 * The span above is a RANGE test, and a range test stops working the moment
 * the heap is big enough that foreign pointers land inside it -- which is
 * simply a matter of how long the browser has been running. The failure is
 * not a bogus report, it is a page fault at `mov eax, [eax - 0x20]` reading
 * the magic of a header that was never there (svgtiny_parse_svg() freeing a
 * large strndup, again).
 *
 * So the set of headers the guard has handed out is kept exactly, in an
 * open-addressed table of header addresses. A pointer is ours if and only if
 * it is in the table; nothing else is ever dereferenced. The table holds
 * quarantined headers too, since spotting a double-free means recognising a
 * block after it was freed.
 *
 * It is allocated through __real_malloc and never handed back. If it cannot
 * grow, the guard switches itself off for NEW allocations (nskg_full) rather
 * than start guessing: blocks already in the table stay tracked and the rest
 * become ordinary dlmalloc blocks. Losing an entry would be much worse than
 * losing coverage -- our own payload would then be read as foreign and given
 * to nskg_real_free() at the wrong offset, i.e. the guard would corrupt the heap
 * it is here to watch. */
#define NSKG_TOMB ((struct nskg_head *) 1)

static inline void nskg_enter(void);
static inline void nskg_leave(void);

static struct nskg_head **nskg_tab;
static size_t nskg_tab_cap;		/**< power of two, 0 until first use */
static size_t nskg_tab_live;		/**< entries in use, excluding tombs */
static size_t nskg_tab_fill;		/**< entries in use, including tombs */
static int nskg_full;			/**< table could not grow; stop adding */

static inline size_t nskg_tab_slot(const struct nskg_head *h, size_t cap)
{
	/* Header addresses are 8-aligned and strongly clustered, so the low
	 * bits are worthless as-is; Knuth's multiplicative hash spreads them. */
	uint32_t x = (uint32_t) ((uintptr_t) h >> 3) * 2654435761u;

	return (size_t) (x >> 8) & (cap - 1);
}

/** \return the slot holding \a h, or NULL. Caller holds the lock. */
static struct nskg_head **nskg_tab_find(const struct nskg_head *h)
{
	size_t i, probes;

	if (nskg_tab == NULL)
		return NULL;

	i = nskg_tab_slot(h, nskg_tab_cap);
	for (probes = 0; probes < nskg_tab_cap; probes++) {
		if (nskg_tab[i] == NULL)
			return NULL;
		if (nskg_tab[i] == h)
			return &nskg_tab[i];
		i = (i + 1) & (nskg_tab_cap - 1);
	}

	return NULL;
}

/** Insert into a table with a known free slot. Caller holds the lock. */
static void nskg_tab_put(struct nskg_head **tab, size_t cap,
		struct nskg_head *h)
{
	size_t i = nskg_tab_slot(h, cap);

	while (tab[i] != NULL && tab[i] != NSKG_TOMB)
		i = (i + 1) & (cap - 1);
	tab[i] = h;
}

/** \return false if the table is full and could not grow. Caller holds lock. */
static bool nskg_tab_grow(void)
{
	size_t ncap = nskg_tab_cap != 0 ? nskg_tab_cap * 2 : 8192;
	struct nskg_head **nt;
	size_t i;

	nt = nskg_real_malloc(ncap * sizeof(*nt));
	if (nt == NULL)
		return false;
	memset(nt, 0, ncap * sizeof(*nt));

	for (i = 0; i < nskg_tab_cap; i++) {
		if (nskg_tab[i] != NULL && nskg_tab[i] != NSKG_TOMB)
			nskg_tab_put(nt, ncap, nskg_tab[i]);
	}

	nskg_real_free(nskg_tab);
	nskg_tab = nt;
	nskg_tab_cap = ncap;
	nskg_tab_fill = nskg_tab_live;

	return true;
}

/** \return false if \a h could not be recorded. Caller holds the lock. */
static bool nskg_tab_add(struct nskg_head *h)
{
	/* Keep the load under 3/4: linear probing degrades sharply above it,
	 * and tombstones count towards the fill for exactly that reason. */
	if ((nskg_tab_fill + 1) * 4 >= nskg_tab_cap * 3) {
		if (nskg_tab_grow() == false)
			return false;
	}

	nskg_tab_put(nskg_tab, nskg_tab_cap, h);
	nskg_tab_live++;
	nskg_tab_fill++;

	return true;
}

/** Caller holds the lock. */
static void nskg_tab_del(const struct nskg_head *h)
{
	struct nskg_head **slot = nskg_tab_find(h);

	if (slot != NULL) {
		*slot = NSKG_TOMB;
		nskg_tab_live--;
	}
}

/**
 * Is \a ptr a payload the guard handed out?
 *
 * Never dereferences \a ptr, so it is safe to ask about any pointer at all.
 */
static bool nskg_ours(const void *ptr)
{
	bool ours;

	if (nskg_in_span(ptr) == false)
		return false;

	nskg_enter();
	ours = nskg_tab_find((const struct nskg_head *)
			((const char *) ptr - NSKG_HDR)) != NULL;
	nskg_leave();

	return ours;
}

static inline void nskg_enter(void)
{
	while (__sync_lock_test_and_set(&nskg_lock, 1) != 0) {
		/* Contention here is a few instructions long; there is no
		 * yield primitive worth the syscall at this scale. */
	}
}

static inline void nskg_leave(void)
{
	__sync_lock_release(&nskg_lock);
}

static inline void *nskg_payload(struct nskg_head *h)
{
	return (void *) ((char *) h + NSKG_HDR);
}

static inline struct nskg_head *nskg_header(void *ptr)
{
	return (struct nskg_head *) ((char *) ptr - NSKG_HDR);
}

static inline void nskg_write_tail(struct nskg_head *h)
{
	uint32_t tail[2] = { NSKG_TAIL_A, NSKG_TAIL_B };

	memcpy((char *) nskg_payload(h) + h->size, tail, NSKG_TAIL);
}

static inline int nskg_tail_ok(const struct nskg_head *h)
{
	uint32_t tail[2];

	memcpy(tail, (const char *) h + NSKG_HDR + h->size, NSKG_TAIL);

	return tail[0] == NSKG_TAIL_A && tail[1] == NSKG_TAIL_B;
}

/**
 * Report one finding.
 *
 * The log is flushed on the spot: the whole point of the guard is to leave a
 * record when the process is about to die, and the ordinary log buffer can
 * hold half a second of lines (see kolibri_debug.c).
 */
static void nskg_report(const char *what, const struct nskg_head *h,
		size_t off, const char *where, uint32_t now_site)
{
	struct nskg_line l;
	static int in_report;

	nsk_heap_guard_errors++;
	if (nskg_reports >= NSKG_REPORT_MAX)
		return;
	/* nsk_log() below is stdio, and stdio is entitled to allocate, which
	 * comes straight back through __wrap_malloc into the guard. A report
	 * raised from inside a report would recurse until the stack ran out
	 * (and would interleave two half-built lines); drop the inner one. */
	if (in_report)
		return;
	in_report = 1;
	nskg_reports++;

	l.len = 0;
	l.buf[0] = '\0';
	nskg_puts(&l, "HEAPGUARD ");
	nskg_puts(&l, what);
	nskg_field(&l, " seq=", h->seq, 0);
	nskg_field(&l, " size=", h->size, 0);
	nskg_field(&l, " ptr=0x", (uint32_t) (uintptr_t)
			((const char *) h + NSKG_HDR), 1);
	nskg_field(&l, " site=0x", h->site, 1);
	nskg_field(&l, " free=0x", h->free_site, 1);
	if (now_site != 0)
		nskg_field(&l, " now=0x", now_site, 1);
	nskg_field(&l, " off=", (uint32_t) off, 0);
	nskg_puts(&l, " at=");
	nskg_puts(&l, where != NULL ? where : "?");
	nskg_puts(&l, "\n");

	/* The board FIRST. It is one int-0x40 per character: no allocation, no
	 * stdio, nothing that can fault or re-enter the allocator, so the line
	 * is on screen before anything riskier is attempted. nsk_log() is the
	 * opposite -- it only fills a 32 KiB stdio buffer, and the flush that
	 * would put it on disk comes after. Reporting file-first cost us a
	 * finding: the process died between the fputs() and the fflush() and
	 * the whole line went with it. */
	debug_board_force_str(l.buf);
	nsk_log(l.buf);
	nsk_log_flush();

	if (nskg_reports == NSKG_REPORT_MAX) {
		debug_board_force_str("HEAPGUARD report limit reached\n");
		nsk_log("HEAPGUARD report limit reached; counting only\n");
		nsk_log_flush();
	}

	in_report = 0;
}

/**
 * Check a live block's red zones.
 *
 * \return 0 if the block is intact
 */
static int nskg_check_live(struct nskg_head *h, const char *where)
{
	if (h->magic != NSKG_LIVE) {
		nskg_report("badmagic", h, 0, where, 0);
		return 1;
	}
	if (!nskg_tail_ok(h)) {
		nskg_report("overflow", h, h->size, where, 0);
		return 1;
	}

	return 0;
}

/**
 * Check a quarantined block: the red zones as before, plus the poison that
 * was written over the caller's bytes when it was freed. A byte of poison
 * that is no longer 0xDD was written through a dangling pointer, and its
 * offset says which field of the dead object the writer still believes in.
 */
static int nskg_check_dead(struct nskg_head *h, const char *where)
{
	const unsigned char *p = (const unsigned char *) nskg_payload(h);
	size_t i;

	if (h->magic != NSKG_DEAD) {
		nskg_report("badmagic-freed", h, 0, where, 0);
		return 1;
	}
	if (!nskg_tail_ok(h)) {
		nskg_report("overflow-freed", h, h->size, where, 0);
		return 1;
	}
	for (i = 0; i < h->size; i++) {
		if (p[i] != NSKG_POISON) {
			nskg_report("use-after-free", h, i, where, 0);
			return 1;
		}
	}

	return 0;
}

/* See kolibri_alloc.h for documentation */
unsigned int nsk_heap_guard_check_all(const char *where)
{
	struct nskg_head *h;
	unsigned int bad = 0;
	unsigned int live = 0, dead = 0;
	struct nskg_line l;

	nskg_enter();

	for (h = nskg_live; h != NULL; h = h->next) {
		live++;
		bad += (unsigned int) nskg_check_live(h, where);
	}
	for (h = nskg_quar_head; h != NULL; h = h->next) {
		dead++;
		bad += (unsigned int) nskg_check_dead(h, where);
	}

	nskg_leave();

	if (bad != 0) {
		l.len = 0;
		l.buf[0] = '\0';
		nskg_puts(&l, "HEAPGUARD sweep at=");
		nskg_puts(&l, where != NULL ? where : "?");
		nskg_field(&l, " live=", live, 0);
		nskg_field(&l, " quarantined=", dead, 0);
		nskg_field(&l, " damaged=", bad, 0);
		nskg_puts(&l, "\n");
		nsk_log(l.buf);
		nsk_log_flush();
	}

	return bad;
}

/* See kolibri_alloc.h for documentation */
/*
 * The biggest holders of the live heap, by allocation site.
 *
 * "The guest ran out of memory" is not a diagnosis; this says whose bytes
 * they are. Sites are counted into a small fixed table -- no allocation, the
 * heap is the thing under examination -- and the top few go to the log, where
 * tools/sym.py turns each address into a function.
 *
 * A site that keeps growing across page loads while the pages themselves are
 * being discarded is a leak; one that is simply large is a working set. The
 * line prints both bytes and count, which is usually enough to tell them
 * apart.
 */
#define NSK_TOP_SLOTS 512u
#define NSK_TOP_SHOW  8u

void nsk_heap_top_sites(const char *where);

void nsk_heap_top_sites(const char *where)
{
	static struct nsk_top_ent {
		uint32_t site;
		uint32_t bytes;
		uint32_t count;
	} tab[NSK_TOP_SLOTS];
	struct nskg_head *h;
	struct nskg_line l;
	unsigned int i, k, used = 0;

	memset(tab, 0, sizeof(tab));

	nskg_enter();
	for (h = nskg_live; h != NULL; h = h->next) {
		unsigned int s = (h->site * 2654435761u) >> 23;

		for (i = 0; i < NSK_TOP_SLOTS; i++) {
			struct nsk_top_ent *e =
				&tab[(s + i) & (NSK_TOP_SLOTS - 1u)];

			if (e->count != 0 && e->site != h->site)
				continue;	/* someone else's slot */
			if (e->count == 0) {
				e->site = h->site;
				used++;
			}
			e->bytes += h->size;
			e->count++;
			break;
		}
		/* A table this size holds every site a real page uses; if it
		 * ever fills, the overflow is simply not counted rather than
		 * mis-attributed. */
	}
	nskg_leave();

	for (k = 0; k < NSK_TOP_SHOW; k++) {
		struct nsk_top_ent *best = NULL;

		for (i = 0; i < NSK_TOP_SLOTS; i++) {
			if (tab[i].count == 0)
				continue;
			if (best == NULL || tab[i].bytes > best->bytes)
				best = &tab[i];
		}
		if (best == NULL || best->bytes == 0)
			break;

		l.len = 0;
		l.buf[0] = '\0';
		nskg_puts(&l, "HEAPTOP ");
		nskg_puts(&l, where != NULL ? where : "?");
		nskg_field(&l, " site=0x", best->site, 1);
		nskg_field(&l, " bytes=", best->bytes / 1024u, 0);
		nskg_field(&l, "K n=", best->count, 0);
		nskg_puts(&l, "\n");
		nsk_log(l.buf);

		best->bytes = 0;	/* taken; look for the next one */
		best->count = 0;
	}

	(void) used;
	nsk_log_flush();
}

/**
 * Release quarantined blocks until the quarantine is back under its budget,
 * checking each one on the way out. This is the last chance to notice a
 * use-after-free on that block, so it is checked here as well as in a sweep.
 */
static void nskg_drain_quarantine_to(size_t target)
{
	while (nskg_quar_bytes > target &&
			nskg_quar_head != NULL) {
		struct nskg_head *h = nskg_quar_head;

		nskg_quar_head = h->next;
		if (nskg_quar_head == NULL)
			nskg_quar_tail = NULL;
		nskg_quar_bytes -= h->size + NSKG_HDR + NSKG_TAIL;

		if (nskg_check_dead(h, "drain") == 0) {
			/* Wipe the magic BEFORE dlmalloc can hand this memory
			 * out again. Left in place it becomes a landmine: an
			 * allocation the wrap does not cover (strdup(), and
			 * anything inside newlib that reaches malloc directly)
			 * returns a pointer whose [ptr - NSKG_HDR] can land on
			 * this stale "NSKD", and free()ing it is then reported
			 * as a double-free -- carrying the ORIGINAL block's
			 * size and allocation site, which reads as a precise
			 * accusation against innocent code. redhat.com
			 * produced seven of those in one load, blaming
			 * css_select_style() and css__stylesheet_selector_-
			 * create() for frees that were really nsurl's
			 * free(host) after a strdup() and svgtiny's cleanup.
			 * The give-away is a field holding NSKG_TAIL_B
			 * (0x5a3c0ff2) or a seq near 2^32: those headers were
			 * never headers. */
			h->magic = 0;
			nskg_tab_del(h);
			nskg_real_free(h);
		} else {
			/* Damaged: leaking it is deliberate. Handing a block
			 * whose header may be nonsense back to dlmalloc is
			 * exactly the fault we are here to diagnose. It STAYS
			 * in the table, under its own magic: a later free of
			 * the payload (the over-release that damaged it) is
			 * then reported, rather than classified "not ours"
			 * and passed to dlmalloc at the payload address. */
			h->magic = NSKG_DAMAGED;
		}
	}
}

static void *nskg_alloc(size_t size, uint32_t site)
{
	struct nskg_head *h;
	unsigned int sweep_now = 0;

	/* Refuse sizes that would wrap when the red zones are added; the
	 * caller sees the same NULL a failed allocation gives it. */
	if (size > (size_t) -1 - (NSKG_HDR + NSKG_TAIL))
		return NULL;

	/* The table is out of memory and cannot vouch for new blocks, so they
	 * go out unguarded rather than untracked (see NSKG_TOMB above). */
	if (nskg_full)
		return nskg_real_malloc(size);

	h = nskg_real_malloc(NSKG_HDR + size + NSKG_TAIL);
	if (h == NULL) {
		/* The hold-everything quarantine has eaten the heap. Give
		 * half of it back -- every block is checked on the way out,
		 * so nothing is lost silently -- and try once more. */
		nskg_enter();
		nskg_drain_quarantine_to(nskg_quar_bytes / 2);
		nskg_leave();
		h = nskg_real_malloc(NSKG_HDR + size + NSKG_TAIL);
	}
	if (h == NULL)
		return NULL;

	h->magic = NSKG_LIVE;
	h->size = (uint32_t) size;
	h->site = site;
	h->free_site = 0;
	h->pad = 0;
	nskg_write_tail(h);

	nskg_enter();
	if (nskg_tab_add(h) == false) {
		/* Give this one back whole and stop guarding from here on. */
		nskg_full = 1;
		nskg_leave();
		/* Say so, once and loudly: from this point every NEW block is
		 * unguarded, so a silent log stops meaning "no corruption"
		 * and starts meaning nothing at all. The hold-everything
		 * quarantine experiment died of exactly this, silently. */
		nsk_log("HEAPGUARD table full: new blocks now UNGUARDED\n");
		nsk_log_flush();
		nskg_real_free(h);
		return nskg_real_malloc(size);
	}
	h->seq = ++nskg_seq;
	if ((uintptr_t) h < nskg_hdr_lo)
		nskg_hdr_lo = (uintptr_t) h;
	if ((uintptr_t) h > nskg_hdr_hi)
		nskg_hdr_hi = (uintptr_t) h;
	h->prev = NULL;
	h->next = nskg_live;
	if (nskg_live != NULL)
		nskg_live->prev = h;
	nskg_live = h;
	if (nsk_heap_guard_sweep_every != 0 &&
			++nskg_since_sweep >= nsk_heap_guard_sweep_every) {
		nskg_since_sweep = 0;
		sweep_now = 1;
	}
	nskg_leave();

	/* Outside the lock: the sweep takes it itself. */
	if (sweep_now)
		nsk_heap_guard_check_all("auto");

	return nskg_payload(h);
}

static void nskg_release(void *ptr, uint32_t site)
{
	struct nskg_head *h;

	if (ptr == NULL)
		return;

	/* Not a header we handed out: the memory at ptr - NSKG_HDR may not even
	 * be mapped. Must come before any read. */
	if (nskg_ours(ptr) == false) {
		nskg_real_free(ptr);
		return;
	}

	h = nskg_header(ptr);

	/* The table has vouched for the header, so a magic that is neither
	 * LIVE nor DEAD is one that has been overwritten (a buffer underflow
	 * ran into it, or a drained-damaged block is being freed again).
	 * It used to go to the real free() at the PAYLOAD address as "not
	 * ours" -- dlmalloc then read its chunk head out of our header's
	 * tail and aborted or corrupted the arena, with no report. Report,
	 * and leak the block: the memory is the evidence. */
	if (h->magic != NSKG_LIVE) {
		if (h->magic == NSKG_DEAD) {
			nskg_report("double-free", h, 0, "free", site);
			return;
		}
		if (h->magic == NSKG_DAMAGED) {
			nskg_report("free-of-damaged", h, 0, "free", site);
			return;
		}
		nskg_report("badmagic", h, 0, "free", site);
		return;
	}

	nskg_check_live(h, "free");

	nskg_enter();
	if (h->prev != NULL)
		h->prev->next = h->next;
	else
		nskg_live = h->next;
	if (h->next != NULL)
		h->next->prev = h->prev;

	h->magic = NSKG_DEAD;
	h->free_site = site;
	memset(nskg_payload(h), NSKG_POISON, h->size);
	nskg_write_tail(h);

	h->prev = nskg_quar_tail;
	h->next = NULL;
	if (nskg_quar_tail != NULL)
		nskg_quar_tail->next = h;
	else
		nskg_quar_head = h;
	nskg_quar_tail = h;
	nskg_quar_bytes += h->size + NSKG_HDR + NSKG_TAIL;

	nskg_drain_quarantine_to(NSKG_QUARANTINE_MAX);
	nskg_leave();
}

static void *nskg_realloc(void *ptr, size_t size, uint32_t site);

void *__wrap_malloc(size_t size)
{
	uint32_t site = (uint32_t) (uintptr_t) __builtin_return_address(0);
	void *ptr;

	if (nsk_ram_refuses(size, site))
		return NULL;

	nsk_alloc_charge(size);
	ptr = nskg_alloc(size, site);
	nsk_big_note(ptr, size, site);

	return ptr;
}

void *__wrap_calloc(size_t n, size_t size)
{
	size_t total = n * size;
	void *ptr;

	if (n != 0 && total / n != size)
		return NULL;

	if (nsk_ram_refuses(total, (uint32_t) (uintptr_t)
			__builtin_return_address(0)))
		return NULL;

	nsk_alloc_charge(total);
	ptr = nskg_alloc(total, (uint32_t) (uintptr_t)
			__builtin_return_address(0));
	if (ptr != NULL)
		memset(ptr, 0, total);
	nsk_big_note(ptr, total, (uint32_t) (uintptr_t)
			__builtin_return_address(0));

	return ptr;
}

void *__wrap_realloc(void *ptr, size_t size)
{
	uint32_t site = (uint32_t) (uintptr_t) __builtin_return_address(0);
	void *fresh;

	/* Dropped silently: a block that grows is one event, not a free and
	 * an allocation, and the new line carries the new size. */
	nsk_big_take(ptr);
	fresh = nskg_realloc(ptr, size, site);
	nsk_big_note(fresh, size, site);

	return fresh;
}

void __wrap_free(void *ptr)
{
	uint32_t site = (uint32_t) (uintptr_t) __builtin_return_address(0);

	if (nsk_prof_enabled != 0 && ptr != NULL)
		nsk_alloc.frees++;

	nsk_big_free(ptr, site);
	nskg_release(ptr, site);
}

/* The reentrant set. Same guard, different entry point: these are what
 * newlib's own strdup()/strndup() and friends reach. The reent argument is
 * unused -- the guard allocates through __real_malloc, which supplies its
 * own. */
void *__wrap__malloc_r(void *r, size_t size)
{
	uint32_t site = (uint32_t) (uintptr_t) __builtin_return_address(0);
	void *ptr;

	(void) r;
	nsk_alloc_charge(size);
	ptr = nskg_alloc(size, site);
	nsk_big_note(ptr, size, site);

	return ptr;
}

/* Built here rather than passed to __real__calloc_r: newlib's _calloc_r
 * reaches _malloc_r, and whether that call is wrapped depends on how its
 * object file was linked. Doing the zeroing ourselves makes the question
 * moot -- there is exactly one guarded allocation either way. */
void *__wrap__calloc_r(void *r, size_t n, size_t size)
{
	size_t total = n * size;
	void *ptr;

	(void) r;

	if (n != 0 && total / n != size)
		return NULL;

	nsk_alloc_charge(total);
	ptr = nskg_alloc(total, (uint32_t) (uintptr_t)
			__builtin_return_address(0));
	if (ptr != NULL)
		memset(ptr, 0, total);
	nsk_big_note(ptr, total, (uint32_t) (uintptr_t)
			__builtin_return_address(0));

	return ptr;
}

static void *nskg_realloc(void *ptr, size_t size, uint32_t site)
{
	struct nskg_head *h;
	void *fresh;

	/* A realloc that grows in place is not free either -- it is the same
	 * kernel round trip as a fresh block -- so it is charged like one. */
	nsk_alloc_charge(size);

	if (ptr == NULL)
		return nskg_alloc(size, site);

	/* Same rule as nskg_release(): no read before the address is proven. */
	if (nskg_ours(ptr) == false)
		return nskg_real_realloc(ptr, size);

	h = nskg_header(ptr);
	if (h->magic != NSKG_LIVE) {
		if (h->magic == NSKG_DEAD) {
			nskg_report("realloc-after-free", h, 0, "realloc", site);
			return NULL;
		}
		/* A smashed or damaged header (see nskg_release()): never
		 * the real realloc at the payload address. */
		nskg_report(h->magic == NSKG_DAMAGED ? "realloc-of-damaged"
						      : "badmagic",
			    h, 0, "realloc", site);
		return NULL;
	}

	if (size == 0) {
		nskg_release(ptr, site);
		return NULL;
	}

	/* Always a fresh block: growing in place would mean moving the tail
	 * red zone behind dlmalloc's back, and the copy is what lets the old
	 * block go into quarantine and keep watching for stale pointers. */
	fresh = nskg_alloc(size, site);
	if (fresh == NULL)
		return NULL;
	memcpy(fresh, ptr, h->size < size ? h->size : size);
	nskg_release(ptr, site);

	return fresh;
}

void *__wrap__realloc_r(void *r, void *ptr, size_t size)
{
	uint32_t site = (uint32_t) (uintptr_t) __builtin_return_address(0);
	void *fresh;

	(void) r;
	nsk_big_take(ptr);
	fresh = nskg_realloc(ptr, size, site);
	nsk_big_note(fresh, size, site);

	return fresh;
}

void __wrap__free_r(void *r, void *ptr)
{
	uint32_t site = (uint32_t) (uintptr_t) __builtin_return_address(0);

	(void) r;

	if (nsk_prof_enabled != 0 && ptr != NULL)
		nsk_alloc.frees++;

	nsk_big_free(ptr, site);
	nskg_release(ptr, site);
}

/* Look up a payload pointer in the guard's tables for an external diagnostic
 * (the refcount tripwire in kolibri_debug.c): 0 = not a guarded block, 1 =
 * live, 2 = quarantined. On 1/2 the sequence number and the allocation/free
 * sites come back for the log -- for a use-after-free, free_site IS the
 * killer's return address. */
int nsk_heap_guard_query(void *ptr, uint32_t *seq, uint32_t *site,
		uint32_t *free_site)
{
	struct nskg_head *h;

	if (ptr == NULL || nskg_ours(ptr) == false)
		return 0;
	h = nskg_header(ptr);
	if (seq != NULL)
		*seq = h->seq;
	if (site != NULL)
		*site = h->site;
	if (free_site != NULL)
		*free_site = h->free_site;
	if (h->magic == NSKG_LIVE)
		return 1;
	if (h->magic == NSKG_DEAD)
		return 2;
	return 0;
}

#else /* !NSK_HEAP_GUARD */

unsigned int nsk_heap_guard_sweep_every;
unsigned int nsk_heap_guard_errors;

int nsk_heap_guard_query(void *ptr, uint32_t *seq, uint32_t *site,
		uint32_t *free_site)
{
	(void) ptr; (void) seq; (void) site; (void) free_site;
	return 0;
}

unsigned int nsk_heap_guard_check_all(const char *where)
{
	(void) where;
	return 0;
}

void nsk_heap_top_sites(const char *where);

void nsk_heap_top_sites(const char *where)
{
	/* No block list without the guard, so nothing to attribute. */
	(void) where;
}

void *__wrap_malloc(size_t size)
{
	uint32_t site = (uint32_t) (uintptr_t) __builtin_return_address(0);
	void *ptr;

	if (nsk_ram_refuses(size, site))
		return NULL;

	nsk_alloc_charge(size);
	ptr = __real_malloc(size);
	nsk_big_note(ptr, size, site);

	return ptr;
}

void *__wrap_calloc(size_t n, size_t size)
{
	uint32_t site = (uint32_t) (uintptr_t) __builtin_return_address(0);
	size_t total = n * size;
	void *ptr;

	/* newlib's calloc refuses an overflowing n*size with NULL; charged
	 * and noted under the WRAPPED size that NULL read as heap
	 * exhaustion, and the low-memory relief then purged every cache and
	 * halved their limits for good. The guarded build checks first. */
	if (n != 0 && total / n != size)
		return NULL;

	if (nsk_ram_refuses(total, site))
		return NULL;

	nsk_alloc_charge(total);
	ptr = __real_calloc(n, size);
	nsk_big_note(ptr, total, site);

	return ptr;
}

void *__wrap_realloc(void *ptr, size_t size)
{
	uint32_t site = (uint32_t) (uintptr_t) __builtin_return_address(0);
	void *fresh;

	/* Only the GROWTH is measured, and only for a block that exists:
	 * realloc(NULL, n) is malloc, and nsk_chunk_usable() would read
	 * the header four bytes below the null pointer. */
	{
		size_t was = (ptr != NULL) ? nsk_chunk_usable(ptr) : 0;

		if (size > was && nsk_ram_refuses(size - was, site))
			return NULL;
	}

	nsk_alloc_charge(size);
	/* Dropped silently: a block that grows is one event, not a free and
	 * an allocation, and the new line carries the new size. On failure
	 * the old block survives untracked, which costs a line and no more. */
	nsk_big_take(ptr);
	fresh = __real_realloc(ptr, size);
	nsk_big_note(fresh, size, site);

	return fresh;
}

void __wrap_free(void *ptr)
{
	if (nsk_prof_enabled != 0 && ptr != NULL)
		nsk_alloc.frees++;
	nsk_big_free(ptr, (uint32_t) (uintptr_t) __builtin_return_address(0));
	__real_free(ptr);
}

#endif /* NSK_HEAP_GUARD */

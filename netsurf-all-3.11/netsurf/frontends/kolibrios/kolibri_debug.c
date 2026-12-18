#include "kolibrios/kolibri_debug.h"
#include "kolibrios/kolibri_prof.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* Persistent on-disk log. The debug board is a fixed-size ring buffer that
   wraps (losing early lines) and is truncated when the app crashes, which
   makes it useless for diagnosing crashes/large-page behaviour. Writing to a
   file on the same disk the exe runs from gives a complete record.

   Writes are BUFFERED (32 KiB, stdio full buffering) since 2026-08-07: the
   per-line fflush this file used to do cost 8-12% of every profiled load
   (each flush is a FAT16 write whose seek walk is O(position), and the per-
   line write rate is also what trips the kernel's fat_Write stack bug). The
   flush policy that keeps the log usable for crash diagnosis:
     - the main event loop calls nsk_log_maybe_flush() once per wakeup,
       rate-limited to one flush per 500 ms;
     - a full buffer flushes by itself (stdio);
     - __assert_func() and nsk_prof_dump() flush explicitly, and a normal
       exit() flushes stdio streams as usual.
   So a hard crash (page fault) can lose up to the last 500 ms of lines --
   that is the price of the 8-12%. When chasing a crash whose final lines
   matter, set nsk_log_unbuffered = 1 below to get the old behaviour. */
static FILE *nsk_log_fp = NULL;
static char nsk_log_buf[32768];
static int nsk_log_dirty;
static uint64_t nsk_log_last_flush;
/* Where nsk_log_open() was asked to write. Kept so that logging switched off
   at startup (settings.cfg enable_log:0) can be turned back on with F2 without
   the file having been created -- and, importantly, so that a run that never
   enables it leaves no nsdbg.txt behind at all. */
static char nsk_log_path[256];

/* Set to 1 (temporary edit / debugger) to restore flush-per-line. */
int nsk_log_unbuffered = 0;

static void nsk_log_really_open(const char *path)
{
	/* Truncate per launch. Append mode was tried for cross-launch traces but
	 * is fatal here: ColibriOS file writes are O(position) (the FAT driver
	 * walks the cluster chain from the start every write), so appending +
	 * per-line fflush to a growing log turns into O(N^2) disk I/O and stalls
	 * the whole system on a busy page. Each fresh process's own trace is
	 * enough; the last (hung) launch's trace is simply the current file. */
	nsk_log_fp = fopen(path, "w");
	if (nsk_log_fp == NULL) {
		/* Exe's disk unavailable (e.g. read-only or missing): fall back
		 * to the RAM tmpdisk so the trace is not lost entirely. */
		nsk_log_fp = fopen("/tmp0/1/nsdbg.txt", "w");
	}
	if (nsk_log_fp != NULL) {
		if (nsk_log_unbuffered) {
			/* Truly unbuffered, not "buffered plus a flush per
			 * line": a fault PART WAY through a line then still
			 * leaves what was written before it on disk, which is
			 * the half-formatted line that says where we died. */
			setvbuf(nsk_log_fp, NULL, _IONBF, 0);
		} else {
			setvbuf(nsk_log_fp, nsk_log_buf, _IOFBF,
					sizeof(nsk_log_buf));
		}
	}
}

void nsk_log_open(const char *path)
{
	if (path != NULL && path != nsk_log_path) {
		strncpy(nsk_log_path, path, sizeof(nsk_log_path) - 1);
		nsk_log_path[sizeof(nsk_log_path) - 1] = '\0';
	}
	/* Logging off at startup means no file at all: opening it would truncate
	 * the previous run's trace and leave an empty nsdbg.txt claiming this
	 * run said nothing. nsk_log_set_enabled() opens it later if asked. */
	if (!nsk_log_enabled || nsk_log_fp != NULL)
		return;
	nsk_log_really_open(nsk_log_path);
}

/* Master switch, used by settings.cfg (enable_log) at startup and F2 at
   runtime. Turning it on opens the file if the startup setting kept it shut. */
void nsk_log_set_enabled(int on)
{
	nsk_log_enabled = on ? 1 : 0;
	if (nsk_log_enabled && nsk_log_fp == NULL && nsk_log_path[0] != '\0')
		nsk_log_really_open(nsk_log_path);
}

/* Always-on total of wall time spent writing the trace itself (fputs and
 * fflush), nanoseconds. The F12 LOGIO zone covers the same sites but is off
 * in a normal run, and the trace cost lands in whatever phase is open --
 * NETCPU prints this so a load summary can say how much of itself the log
 * ate. */
unsigned long long nsk_log_ns;

void nsk_log_flush(void)
{
	if (nsk_log_fp != NULL && nsk_log_dirty) {
		uint64_t t0 = nsk_prof_begin();
		uint64_t nt0 = nsk_prof_now();

		fflush(nsk_log_fp);
		nsk_log_dirty = 0;
		nsk_log_ns += nsk_prof_now() - nt0;
		nsk_prof_end(NSK_PROF_LOGIO, t0);
	}
}

void nsk_log_maybe_flush(void)
{
	uint64_t now;

	if (nsk_log_fp == NULL || !nsk_log_dirty)
		return;

	now = nsk_prof_now();
	if (now - nsk_log_last_flush >= 500u * 1000u * 1000u) {
		nsk_log_last_flush = now;
		nsk_log_flush();
	}
}

/* Master switch. Every trace in the frontend funnels through nsk_log(), and
   each line costs a flushed FAT16 write whose cost grows with the file size
   (see nsk_log_open()). Clearing this stops all of it at once -- useful when
   measuring real page performance rather than diagnosing a fault. Toggled
   from the UI with F2. */
int nsk_log_enabled = 1;

void nsk_log(const char *str)
{
	/* File only. Deliberately NOT mirrored to the debug board: the board is
	 * a small shared ring, and browser chatter drowns out kernel messages
	 * (e.g. the K:SR socket-reaper diagnostics) being watched there. */
	if (!nsk_log_enabled)
		return;
	if (nsk_log_fp != NULL) {
		/* Timed: the trace is expensive enough to distort the zones it
		 * appears in, so it gets a zone of its own to be subtracted.
		 * nsk_prof_end() only accumulates -- it cannot log -- so this
		 * does not recurse. */
		uint64_t t0 = nsk_prof_begin();
		uint64_t nt0 = nsk_prof_now();

		fputs(str, nsk_log_fp);
		nsk_log_dirty = 1;
		if (nsk_log_unbuffered)
			fflush(nsk_log_fp);
		nsk_log_ns += nsk_prof_now() - nt0;
		nsk_prof_end(NSK_PROF_LOGIO, t0);
	}
}

/* Hot-path trace. Same sink as nsk_log(), but off by default: call sites in
   per-draw-op paths (invalidate, redraw) would otherwise cost one flushed
   FAT16 write each. Since writes here are O(position) and the log only grows,
   a canvas page issuing thousands of fills per frame turns those traces into
   seconds of disk I/O per frame -- the log becomes the bottleneck it was
   supposed to diagnose. Set to 1 when tracing redraw behaviour. */
int nsk_log_hot_enabled = 0;

void nsk_log_hot(const char *str)
{
	if (nsk_log_hot_enabled)
		nsk_log(str);
}

/* Write a printf() like function (variable argument list) for
   writing to debug board TODO*/

void debug_board_write_byte(const char ch){
    __asm__ __volatile__(
    "int $0x40"
    :
    :"a"(63), "b"(1), "c"(ch));
}

/* Debug board output costs one int-0x40 per character, which is very
   expensive when called on every fetch/redraw. Off by default; set
   debug_board_enabled = 1 (temporary edit / debugger) to re-enable it. */
int debug_board_enabled = 0;

void debug_board_write_str(const char* str){
  if (!debug_board_enabled || !nsk_log_enabled)
    return;
  while(*str)
    debug_board_write_byte(*str++);
}

/* Always writes, regardless of debug_board_enabled. Use only for rare events
   (e.g. diagnosing a specific failing path) so it doesn't hurt performance. */
void debug_board_force_str(const char* str){
  while(*str)
    debug_board_write_byte(*str++);
}

/* Override newlib's assert reporter (we link our objects before libc.a, so
 * this definition wins). Stock newlib aborts silently on ColibriOS: the
 * process just vanishes with no kernel fault and no message, which cost us
 * hours of guessing. Log the exact location to both channels, then exit. */
void __assert_func(const char *file, int line, const char *func,
		   const char *failedexpr)
{
	char b[300];
	sprintf(b, "ASSERT %s:%d (%s): %s\n",
		file ? file : "?", line,
		func ? func : "?",
		failedexpr ? failedexpr : "?");
	/* Board first: asserts often fire with the heap already corrupt,
	 * and opening/writing the log file can then crash before anything
	 * is said (dailymotion 2026-08-27: died inside nsk_log's fwrite,
	 * the ASSERT line lost). The board write touches no allocator. */
	debug_board_force_str(b);
	/* A fatal assert must be recorded even if logging was switched off. */
	nsk_log_set_enabled(1);
	nsk_log(b);

	/* Who called: the assert names its own line but not the path there,
	 * and -O2 has no frame pointers to walk -- so scan the stack upward
	 * for anything that lies in .text and let tools/sym.py sort return
	 * addresses from spilled data. */
	nsk_log_stack("ASSTK", 1);

	nsk_log_flush();
	exit(110);
}

/* Scan this thread's stack upward for anything that lies in the image and
 * log it under the given tag, 8 words per line -- the non-fatal sibling of
 * the __assert_func() dump, for diagnostics that carry on afterwards. The
 * upper bound is ___iend read out of our own MENUET02 header (offset 16,
 * image base 0 -- see app-stack.lds): end of code+data, no linker symbol
 * needed. The low bound just skips NULLs and small integers. Return
 * addresses mix with spilled data; read the set, not any single line. */
void nsk_log_stack(const char *tag, int board)
{
	unsigned int iend = *(volatile unsigned int *) 16;
	unsigned int anchor;
	unsigned int *sp = &anchor;
	uintptr_t top = nsk_stack_top();
	char line_buf[96];
	int i, n = 4096, found = 0, len = 0;

	/* Never read past the stack block: from a frame within 16 KiB of
	 * its top (main, gui_init, the top-level loop turn) the scan ran
	 * into whatever the kernel placed after it, and a fault THERE, inside
	 * the crash handler, lost the flush the handler exists for. A thread
	 * whose fs:[0xc] is 0 (a fn51 worker) gets a modest default. */
	if (top != 0 && top > (uintptr_t) sp) {
		if ((top - (uintptr_t) sp) / sizeof(*sp) < (size_t) n)
			n = (int) ((top - (uintptr_t) sp) / sizeof(*sp));
	} else if (top == 0) {
		n = 1024;
	}

	len = sprintf(line_buf, "%s", tag);
	/* 64 words to the log, 24 to the board. The 2026-09-09 speedtest
	 * fault (__JS_FindAtom on a freed JSContext) spent its 24 on the
	 * handler's own frames and the faulting function's spills, and the
	 * caller that held the dead pointer was never named. */
	for (i = 0; i < n && found < 64; i++) {
		unsigned int v = sp[i];

		if (v < 0x1000 || v >= iend) {
			continue;
		}
		len += sprintf(line_buf + len, " %08x", v);
		found++;
		if (found % 8 == 0) {
			line_buf[len++] = '\n';
			line_buf[len] = 0;
			nsk_log(line_buf);
			if (board && found <= 24)
				debug_board_force_str(line_buf);
			len = sprintf(line_buf, "%s", tag);
		}
	}
	if (found % 8 != 0 || found == 0) {
		line_buf[len++] = '\n';
		line_buf[len] = 0;
		nsk_log(line_buf);
		if (board)
			debug_board_force_str(line_buf);
	}
}

/* libdom's ref/unref sanity hook (see libdom string.h): a refcount word that
 * is plainly a pointer means someone handed a non-string to
 * dom_string_unref() (or a non-node to dom_node_unref()) -- which is how the
 * doctype's vtable came back decremented on x.com. Log the victim and the
 * caller's stack, non-fatally, and leave the object untouched. */
static void nsk_refcnt_bogus_report(void *obj, void *from, const char *what)
{
	/* Separate budgets: the destroy_pen tracer (every teardown of the
	 * victim-pattern string, most of them legitimate) must not starve the
	 * actual corruption reports. */
	static int budget = 40;
	static int trace_budget = 80;
	int *bp = (what[0] == 'd') ? &trace_budget : &budget;
	char b[160];

	if (*bp <= 0)
		return;
	(*bp)--;

	/* Corruption evidence beats a quiet perf run. */
	nsk_log_set_enabled(1);
	sprintf(b, "REFBOGUS %s obj=%p word0=%08x word1=%08x from=%p\n",
		what, obj,
		((unsigned int *) obj)[0], ((unsigned int *) obj)[1],
		from);
	nsk_log(b);

	/* In an NSK_HEAP_GUARD=1 build the guard knows this block's history:
	 * for a use-after-free, free= is the killer's return address. */
	{
		extern int nsk_heap_guard_query(void *ptr, uint32_t *seq,
				uint32_t *site, uint32_t *free_site);
		uint32_t seq = 0, site = 0, fsite = 0;
		int state = nsk_heap_guard_query(obj, &seq, &site, &fsite);

		if (state != 0) {
			sprintf(b, "REFBLOCK state=%s seq=%u site=%08x "
				"free=%08x\n",
				state == 1 ? "live" : "quarantined",
				(unsigned int) seq, (unsigned int) site,
				(unsigned int) fsite);
			nsk_log(b);
		}
	}
	nsk_log_stack("REFSTK", 0);
	nsk_log_flush();
}

void nsk_install_refcnt_tripwire(void)
{
	extern void (*dom_refcnt_bogus_report)(void *obj, void *from,
			const char *what);

	dom_refcnt_bogus_report = nsk_refcnt_bogus_report;
}

/* ---- memory footprint ---------------------------------------------------
 *
 * A page fault INSIDE __malloc_r, on the store that writes the header of the
 * freshly split top chunk, is not a corrupt free list: the arena is walking
 * memory the kernel agreed to give it. It means the write touched a page the
 * kernel could not back -- i.e. the system is out of physical RAM. The
 * gameLive Game-of-Life page in table mode (2026-08-17) took NetSurf, the
 * taskbar and the kernel down together, which is the same story from three
 * places.
 *
 * Nothing in the trace showed how much memory the run was using, so the
 * question could only be argued, not answered. These two report it:
 *   fn 9 (process info, slot -1) +26 -> bytes this process has been given;
 *   fn 18.16 -> free system RAM in KiB.
 * Both are cheap (one int 0x40) and are read once per re-box, not per frame.
 */
/* Both syscalls below take their arguments in eax/ebx/ecx and hand at least
 * eax back changed. Declaring those registers as INPUTS only tells the
 * compiler they survive the `int $0x40`, which they do not: gcc is then free
 * to keep a live value in one of them across the call, and to believe the
 * constant it loaded is still there afterwards.
 *
 * Nothing has been traced to it -- these were read a handful of times per
 * re-box and behaved -- but nsk_ram_refuses() now calls them from inside the
 * malloc wrapper, which is hot, inlined, and register-starved. Declare every
 * register the syscall touches read-write before that bill arrives. */
unsigned int nsk_used_ram_kb(void)
{
	/* fn 9 wants a 1 KiB buffer; only the used-memory field is read. */
	static unsigned char pi[1024] __attribute__((aligned(16)));
	unsigned int used;
	unsigned int a = 9;
	unsigned int b = (unsigned int) (uintptr_t) pi;
	unsigned int c = (unsigned int) -1;

	__asm__ __volatile__ ("int $0x40"
			      : "+a"(a), "+b"(b), "+c"(c)
			      : : "memory");
	used = *(volatile unsigned int *)(pi + 26);

	return used / 1024u;
}

unsigned int nsk_free_ram_kb(void)
{
	unsigned int a = 18;
	unsigned int b = 16;

	__asm__ __volatile__ ("int $0x40"
			      : "+a"(a), "+b"(b)
			      : : "memory");

	return a;
}

unsigned int nsk_total_ram_kb(void)
{
	unsigned int a = 18;
	unsigned int b = 17;

	__asm__ __volatile__ ("int $0x40"
			      : "+a"(a), "+b"(b)
			      : : "memory");

	return a;
}

/* ---- stack headroom -----------------------------------------------------
 *
 * The stack is NOT the region the linker script reserves. `app-stack.lds`
 * parks ___stacktop at the end of BSS and sizes an 8 MiB reserve there, but
 * __crt_start (start.S in libapp.a) ignores it: it asks the kernel for
 * __size_of_stack_reserve__ bytes with fn 68.12, parks the block's base at
 * fs:[8] and its top at fs:[0xc], and points ESP at the top. So the live
 * stack is an 8 MiB heap block, and the BSS reserve is 8 MiB of address space
 * nothing ever touches. Symbolising a page fault against ___stacktop
 * therefore says "ESP is above the top of the stack", which is nonsense, and
 * sends the reader looking for pointer corruption that is not there.
 *
 * Nothing was watching that block. Running off the bottom of it is a plain
 * page fault at whatever instruction happens to touch the first unmapped
 * word -- for the git.kolibrios.org crash of 2026-08-15 that was an argument
 * store inside JS_CallInternal, so the dump accused the JS engine of a
 * recursion that had happened entirely in native code.
 *
 * nsk_stack_base()/nsk_stack_top() read that block's bounds back, and
 * _malloc_r's low-stack check (nsk_stack_low_note) uses them.
 */
uintptr_t nsk_stack_base(void)
{
	uintptr_t base;

	__asm__ __volatile__ ("mov %%fs:0x8, %0" : "=r" (base));

	return base;
}

uintptr_t nsk_stack_top(void)
{
	uintptr_t top;

	__asm__ __volatile__ ("mov %%fs:0xc, %0" : "=r" (top));

	return top;
}

/* Called from _malloc_r when fewer than 256 KiB of stack are left: log it
 * once with a stack scan, and flush, because what usually follows is the
 * kernel killing the process with no chance to run the crash handler. */
void nsk_stack_low_note(uintptr_t room)
{
	static int noted;
	char b[96];

	if (noted) {
		return;
	}
	noted = 1;
	snprintf(b, sizeof(b), "STKLOW room=%uK base=%08x\n",
		 (unsigned) (room >> 10), (unsigned) nsk_stack_base());
	debug_board_force_str(b);
	nsk_log(b);
	nsk_log_stack("STKLOWSTK", 1);
	nsk_log_flush();
}


/* ---- crash handler ------------------------------------------------------
 *
 * The board's fault box carries the registers and nine words of stack, and
 * that is not always enough to say where the code was: a jump through a junk
 * function pointer leaves EIP pointing at nothing and no return address
 * among those nine words. tomshardware.com, 2026-09-05: EIP=0x2C, every
 * stack word either heap or stack, nothing to feed tools/sym.py.
 *
 * ColibriOS offers the process the exception first (sysfn 68.24) and only
 * terminates when it comes back. Two things are worth doing in that window:
 *
 *   - the faulting EIP. The kernel pushes it onto our stack where a return
 *     address goes and the exception number above it, so a stdcall function
 *     of one argument sees the number as its parameter and the EIP as its
 *     return address -- __builtin_return_address(0) IS the faulting
 *     instruction (core/sys32.inc, IRetToUserHook.nostack).
 *   - the log. It is buffered and flushed at most every 500 ms, so a hard
 *     fault otherwise loses the last half second -- which is the half that
 *     matters. Flushing here is the difference between a log that ends where
 *     the crash happened and one that ends wherever the last flush landed.
 *
 * Then RETURN. The kernel cleared our bit in the exception mask before
 * calling, so re-running the faulting instruction faults again and takes the
 * default path: the same register box on the board, then termination. The
 * dump is added to what already happens, not put in its place.
 *
 * The price is that the box's REGISTERS are no longer the ones the fault
 * had: the kernel restores them before entering here, and this function's
 * prologue then writes over them, so what the second fault prints is our
 * leftovers (2026-09-06: EAX read 0 where the faulting call had a live
 * pointer in it). EIP and ESP still stand, and the CRASH/CRSTK lines are
 * taken before anything is touched. Read those; treat the box's general
 * registers as a hint only. Recovering them would mean an asm trampoline
 * doing pushal before this is called.
 *
 * A page fault the kernel can satisfy never arrives here -- page_fault_handler()
 * returns straight to the faulting instruction (core/memory.inc, .exit) and
 * never reaches the mask check -- so this fires only on the real ones.
 */

static int nsk_exc_entered;

/* The registers as of the fault, in PUSHA order.
 *
 * The comment above explains why the board's own box no longer carries them.
 * This is the asm trampoline it asks for: PUSHA runs before anything else
 * touches a register, the block is copied out, POPA puts them back, and the
 * jump into the C handler leaves the stack exactly as the kernel built it --
 * so __builtin_return_address(0) there is still the faulting EIP.
 *
 * The one register worth the trouble is whichever one held the bad pointer.
 * redhat.com died at `duk_def_prop + 0x370` on the first URL of the
 * 2026-09-06 sweep with a page fault and nothing to say what it dereferenced;
 * three words of stack and an EIP is not enough to tell a NULL from a freed
 * block from a wild index, and that page had loaded in 36 s on every previous
 * run. Next time the answer is in this line.
 *
 * ESP here is the value PUSHA saw, which is two words below the fault's own:
 * the kernel pushed the exception number and the faulting EIP on our stack
 * before calling. */
enum { NSK_EXC_EDI, NSK_EXC_ESI, NSK_EXC_EBP, NSK_EXC_ESP,
       NSK_EXC_EBX, NSK_EXC_EDX, NSK_EXC_ECX, NSK_EXC_EAX };
static unsigned int nsk_exc_regs[8];
static int nsk_exc_regs_valid;

void nsk_exc_save_regs(unsigned int *frame);
void __attribute__((stdcall)) nsk_exc_handler(unsigned int code);
extern void nsk_exc_trampoline(void);

/* Not static, and not inlined into the trampoline: the asm below names both
 * symbols, and a static one is free to be renamed or dropped by the compiler.
 */
void nsk_exc_save_regs(unsigned int *frame)
{
	int i;

	for (i = 0; i < 8; i++) {
		nsk_exc_regs[i] = frame[i];
	}
	nsk_exc_regs_valid = 1;
}

__asm__(
	".text\n"
	".globl _nsk_exc_trampoline\n"
	"_nsk_exc_trampoline:\n"
	"	pushal\n"
	"	pushl %esp\n"
	"	call _nsk_exc_save_regs\n"
	"	addl $4, %esp\n"
	"	popal\n"
	/* The decorated name: the handler is stdcall, so kos32-gcc emits it
	 * as _nsk_exc_handler@4. Naming it undecorated here still links --
	 * ld's stdcall-fixup quietly matches it -- but on a warning, which is
	 * not a thing to build on. */
	"	jmp _nsk_exc_handler@4\n"
);

void __attribute__((stdcall)) nsk_exc_handler(unsigned int code)
{
	char b[160];

	/* A fault inside the handler falls through to the kernel rather than
	 * recursing. Never cleared: one dump is the whole point. */
	if (nsk_exc_entered)
		return;
	nsk_exc_entered = 1;

	/* Which ring we were called in. exc_c (core/sys32.inc) checks the
	 * slot's exception mask but not the faulting CS, so a kernel fault
	 * taken while this process is current -- 2026-09-11, inside the
	 * teardown after exit() -- arrives here in ring 0, on the kernel
	 * stack, with a frame that describes nothing of ours. Say so in the
	 * line, or the sp/eip/stack below get read as a user crash. */
	unsigned int cs;
	__asm__ __volatile__ ("movl %%cs, %0" : "=r"(cs));

	snprintf(b, sizeof(b), "CRASH exc=%u eip=%08x sp=%08x cs=%x%s "
		 "free=%uK\n",
		 code,
		 (unsigned int) (uintptr_t) __builtin_return_address(0),
		 (unsigned int) (uintptr_t) __builtin_frame_address(0),
		 cs, (cs & 3) == 0 ? " RING0" : "",
		 nsk_free_ram_kb());

	/* Board first: it survives a disk that will not take the write. */
	debug_board_force_str(b);

	/* A crash must be recorded even if logging was switched off. */
	nsk_log_set_enabled(1);
	nsk_log(b);

	/* The faulting registers, if the trampoline ran. One of them is the
	 * pointer that was dereferenced; sym.py resolves the ones that look
	 * like code. */
	if (nsk_exc_regs_valid) {
		snprintf(b, sizeof(b),
			 "CRREG eax=%08x ecx=%08x edx=%08x ebx=%08x "
			 "esp=%08x ebp=%08x esi=%08x edi=%08x\n",
			 nsk_exc_regs[NSK_EXC_EAX], nsk_exc_regs[NSK_EXC_ECX],
			 nsk_exc_regs[NSK_EXC_EDX], nsk_exc_regs[NSK_EXC_EBX],
			 nsk_exc_regs[NSK_EXC_ESP] + 8,
			 nsk_exc_regs[NSK_EXC_EBP], nsk_exc_regs[NSK_EXC_ESI],
			 nsk_exc_regs[NSK_EXC_EDI]);
		debug_board_force_str(b);
		nsk_log(b);
	}

	/* Same scan __assert_func() uses: anything on the stack that lies
	 * inside the image, for tools/sym.py. Return addresses mix with
	 * spilled data -- read the set, not any single line. */
	nsk_log_stack("CRSTK", 1);

	nsk_log_flush();
}

/* exported interface documented in kolibri_debug.h */
void nsk_install_crash_handler(void)
{
	/* #DE #OF #BR #UD #DF #TS #NP #SS #GP #PF #MF #AC #XF. Not #DB/#BP,
	 * which belong to a debugger, and not #NM -- the kernel says it
	 * ignores a request for that one and handles it itself. */
	unsigned int mask =
		(1u << 0) | (1u << 4) | (1u << 5) | (1u << 6) |
		(1u << 8) | (1u << 10) | (1u << 11) | (1u << 12) |
		(1u << 13) | (1u << 14) | (1u << 16) | (1u << 17) |
		(1u << 19);
	unsigned int fn = 68, sub = 24;

	/* ESI is an undocumented fourth parameter: the kernel (68.24 in
	 * core/memory.inc) does `xchg esi, [APPDATA.exc_reserve_stack]`, and
	 * IRetToUserHook uses a non-zero value as a reserve stack for #SS and
	 * for a #PF within a page below ESP -- it writes an EXCEPT_STACK
	 * record just under that address and runs the handler there. Left
	 * unset it was whatever main() had in ESI, so a stack-guard fault
	 * would have scribbled 20 bytes into a random object and handed us a
	 * frame from it. Zero means "no reserve stack", the documented path. */
	__asm__ __volatile__("int $0x40"
			     : "+a"(fn), "+b"(sub)
			     : "c"((unsigned int) (uintptr_t)
				   nsk_exc_trampoline),
			       "d"(mask), "S"(0u)
			     : "memory");
}

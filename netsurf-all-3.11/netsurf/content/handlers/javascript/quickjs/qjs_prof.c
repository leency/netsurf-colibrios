/*
 * Copyright 2026 NetSurf ColibriOS port
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * Released under the terms of the MIT License,
 *         http://www.opensource.org/licenses/mit-license
 */

/**
 * \file
 * Engine services that are not bindings: the flat JS sampling profiler fed
 * by the interrupt handler, the querySelector census, and the script
 * bytecode caches (on disc for network scripts, in memory for the built-in
 * bundles).
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quickjs.h"

#include "javascript/quickjs/qjs_internal.h"
#include "kolibrios/kolibri_debug.h"
#ifdef _KOLIBRIOS
#include <sys/ksys.h>
#endif

extern uint64_t JS_NSK_call_total, JS_NSK_call_empty;	/* quickjs.c */

/** F12: the zone profiler's switch, which also arms the JSPROFSTK caller
 * chains below (frontends/kolibrios/gui.c flips it). */
int nsq_prof_enabled = 0;

/* exported interface documented in qjs_internal.h */
uint64_t nsq_now_ns(void)
{
#ifdef _KOLIBRIOS
	return _ksys_get_ns_count();
#else
	return 0;	/* host builds; see nsk_gc_clock */
#endif
}

/* ---- flat JS sampling profiler ------------------------------------------
 *
 * The interrupt handler (nsq_interrupt_handler) is the only place that sees
 * the engine at a steady cadence while page JS runs, so it doubles as a
 * sampling profiler:
 * each poll takes the innermost bytecode frame's filename:line (via
 * JS_SampleCurrentSite, allocation-free) and bumps a bucket. Sample counts
 * are proportional to CPU time, which is exactly the question the JSTIMER
 * garland could not answer: 90 of a bbc.com reload's 110 seconds sat in
 * anonymous MessageChannel-polyfill deliveries, and WHAT React was doing in
 * there is invisible to every entry/exit instrument. Reset per load; dumped
 * as JSPROF lines next to the other tables. */
#define NSK_JSPROF_TOP 48
static struct {
	char site[72];		/* filename tail + :line */
	unsigned int n;
	/* Source of the frame, kept per slot: the JSPROFSRC budget ran out
	 * on amazon before its hot VM ops were ever sampled. */
	char src[200];
	bool src_logged;
} nsk_jsprof[NSK_JSPROF_TOP];
static unsigned int nsk_jsprof_samples;
static unsigned int nsk_jsprof_nojs;
static unsigned int nsk_jsprof_evict;	/* slots recycled; see nsk_jsprof_note */
static unsigned int nsk_jsprof_srcs;	/* JSPROFSRC lines emitted */

/* The kernel ns clock (26.10), installed into QuickJS so the cycle
 * collector can time itself: GC runs synchronously inside allocation while
 * bytecode executes, where neither the sampler (no interrupts fire during a
 * collection) nor any binding counter can see it. nsq_now_ns() has the host
 * stub: int 0x40 off ColibriOS is a straight segfault. */
static uint64_t nsk_gc_clock(void)
{
	return nsq_now_ns();
}

void nsk_jsprof_reset(void)
{
	uint64_t ns;
	uint32_t runs;

	memset(nsk_jsprof, 0, sizeof(nsk_jsprof));
	nsk_jsprof_samples = 0;
	nsk_jsprof_nojs = 0;
	nsk_jsprof_evict = 0;
	nsk_jsprof_srcs = 0;
	JS_ReadGCStats(&ns, &runs, true);	/* discard: per-load window */
}

/* The runtime the sampler last saw: what nsk_jsprof_dump() measures. It is a
 * BORROWED pointer, so whoever frees a runtime has to say so -- see
 * nsk_jsprof_forget(), called from nsq_heap_destroy(). */
static JSRuntime *nsk_jsprof_last_rt;

/**
 * Drop \a rt from the sampler's state, because it is about to be freed.
 */
void nsk_jsprof_forget(JSRuntime *rt)
{
	if (nsk_jsprof_last_rt == rt) {
		nsk_jsprof_last_rt = NULL;
	}
}

void nsk_jsprof_dump(void)
{
	char b[140];
	uint64_t gc_ns;
	uint32_t gc_runs;
	int i;

	JS_ReadGCStats(&gc_ns, &gc_runs, false);
	snprintf(b, sizeof b,
		 "JSPROF samples=%u nojs=%u evict=%u | JSGC runs=%u ms=%u\n",
		 nsk_jsprof_samples, nsk_jsprof_nojs, nsk_jsprof_evict,
		 gc_runs, (unsigned int) (gc_ns / 1000000ull));
	nsk_log(b);

	/* What the collector is walking: the live heap of the runtime the
	 * sampler last saw. One walk, at F12 only. */
	if (nsk_jsprof_last_rt != NULL) {
		JSMemoryUsage mu;

		JS_ComputeMemoryUsage(nsk_jsprof_last_rt, &mu);
		snprintf(b, sizeof b,
			 "JSHEAP now objs=%lld funcs=%lld code=%lldK strs=%lld "
			 "atoms=%lld malloc=%lldK\n",
			 (long long) mu.obj_count, (long long) mu.js_func_count,
			 (long long) (mu.js_func_code_size >> 10),
			 (long long) mu.str_count, (long long) mu.atom_count,
			 (long long) (mu.malloc_size >> 10));
		nsk_log(b);
	}

	for (i = 0; i < NSK_JSPROF_TOP; i++) {
		if (nsk_jsprof[i].n == 0)
			continue;
		snprintf(b, sizeof b, "JSPROF %6u  %s\n",
			 nsk_jsprof[i].n,
			 (i == NSK_JSPROF_TOP - 1) ?
				"[overflow: everything past the named sites]" :
				nsk_jsprof[i].site);
		nsk_log(b);
	}

	/* Sources the per-load JSPROFSRC budget did not print. */
	for (i = 0; i < NSK_JSPROF_TOP - 1; i++) {
		char sb[300];

		if (nsk_jsprof[i].n == 0 || nsk_jsprof[i].src_logged ||
				nsk_jsprof[i].src[0] == '\0')
			continue;
		snprintf(sb, sizeof sb, "JSPROFSRC %s  %s\n",
			 nsk_jsprof[i].site, nsk_jsprof[i].src);
		nsk_log(sb);
	}

	{
		snprintf(b, sizeof b, "JSCALL bytecode=%llu empty=%llu (%u%%)\n",
			 (unsigned long long) JS_NSK_call_total,
			 (unsigned long long) JS_NSK_call_empty,
			 (unsigned int) (JS_NSK_call_total ?
				100ull * JS_NSK_call_empty / JS_NSK_call_total
				: 0));
		nsk_log(b);
	}
}

/* The same table, narrowed to a single dispatch.
 *
 * nsk_jsprof_dump() answers "what did this page spend its load on". It
 * cannot answer "what did THAT click spend twelve seconds on", which is the
 * question thegoodocs.com asks: on the loaded page every click froze the
 * browser for 10-25 s (2026-08-30), and the whole-page table taken with F12
 * afterwards described an idle browser. The buckets never move and never
 * evict -- nsk_jsprof_note() claims slot i and keeps it -- so the difference
 * between two snapshots of the counters is exactly the samples taken in
 * between, and a snapshot is a memcpy of NSK_JSPROF_TOP unsigned ints,
 * plus the sample totals and the bytecode-call counter.
 *
 * \a out must have room for NSK_JSPROF_TOP + 3 entries.
 */
void nsk_jsprof_snap(unsigned int *out)
{
	int i;

	for (i = 0; i < NSK_JSPROF_TOP; i++) {
		out[i] = nsk_jsprof[i].n;
	}
	out[NSK_JSPROF_TOP] = nsk_jsprof_samples;
	out[NSK_JSPROF_TOP + 1] = nsk_jsprof_nojs;
	/* Bytecode calls, so the window can be read as "N calls at M ns"
	 * instead of "a lot of time in function F". The low 32 bits are
	 * enough: a window that made four billion calls has other problems,
	 * and the subtraction wraps correctly for anything shorter. */
	out[NSK_JSPROF_TOP + 2] = (unsigned int) JS_NSK_call_total;
}

/**
 * Print the sites that grew since \a snap, most samples first.
 *
 * A reset in between (a new load) zeroes the table under the snapshot; every
 * subtraction is guarded so that reads as no growth rather than as four
 * billion samples.
 */
void nsk_jsprof_since(const unsigned int *snap, const char *tag, int top)
{
	unsigned int seen[NSK_JSPROF_TOP];
	char b[180];
	unsigned int grew, nojs, calls;
	int i, j;

	grew = (nsk_jsprof_samples >= snap[NSK_JSPROF_TOP]) ?
			nsk_jsprof_samples - snap[NSK_JSPROF_TOP] : 0;
	nojs = (nsk_jsprof_nojs >= snap[NSK_JSPROF_TOP + 1]) ?
			nsk_jsprof_nojs - snap[NSK_JSPROF_TOP + 1] : 0;

	/* Unsigned wraparound is the right subtraction here: the counter is
	 * 64-bit and only its low half was snapshotted. */
	calls = (unsigned int) JS_NSK_call_total - snap[NSK_JSPROF_TOP + 2];

	/* samples=0 nojs=0 is itself an answer: nothing was executing
	 * bytecode, so the time went into ONE binding call and the place to
	 * look is the JSFUNC histogram, not here.
	 *
	 * `calls` is the other half of the question, and the half that was
	 * missing. The samples are TIME (nsk_jsprof_note takes at most one
	 * per 5 ms), so a window that names one function for 84% of them has
	 * said where the seconds went and nothing about why: a call that is
	 * slow and a call that is made a million times look identical.
	 * discuss.codemirror.net delivers one message-bus push through a
	 * MessagePort and spends 6.7 s in Glimmer's tag-graph walk; whether
	 * that is a thousand computes at 6 ms or a million at 6 us decides
	 * whether to look at the engine or at the site, and nothing in the
	 * log could tell them apart. */
	snprintf(b, sizeof b, "JSWHERE [%s] samples=%u nojs=%u calls=%u\n",
		 tag, grew, nojs, calls);
	nsk_log(b);
	if (grew == 0) {
		return;
	}

	/* A slot whose count went DOWN was recycled between the snapshot and
	 * now (nsk_jsprof_note decays and reclaims cold slots), so its whole
	 * count belongs to the new tenant and is growth -- and it is exactly
	 * the interesting case, because a frame that only becomes hot during
	 * the dispatch being measured is the one that claims a slot mid-run.
	 * The one other way a count goes down is a reset for a new load, and
	 * there `grew` is already 0 and this loop is not reached; the test is
	 * kept anyway so a stale snapshot cannot invent samples. */
	for (i = 0; i < NSK_JSPROF_TOP; i++) {
		if (nsk_jsprof[i].n >= snap[i]) {
			seen[i] = nsk_jsprof[i].n - snap[i];
		} else {
			seen[i] = (nsk_jsprof_samples < snap[NSK_JSPROF_TOP]) ?
					0 : nsk_jsprof[i].n;
		}
	}

	/* Selection rather than a sort: 48 entries, once per slow event. */
	for (j = 0; j < top; j++) {
		unsigned int best = 0;
		int bi = -1;

		for (i = 0; i < NSK_JSPROF_TOP; i++) {
			if (seen[i] > best) {
				best = seen[i];
				bi = i;
			}
		}
		if (bi < 0) {
			break;
		}
		snprintf(b, sizeof b, "JSWHERE %6u  %s\n",
			 seen[bi],
			 (bi == NSK_JSPROF_TOP - 1) ?
				"[overflow: everything past the named sites]" :
				nsk_jsprof[bi].site);
		nsk_log(b);
		seen[bi] = 0;
	}
}

/* Name a bucket by what it actually runs, once, when the bucket is claimed.
 *
 * accounts.google.com spent 74 of its 75 seconds in "<input>:1:2" and
 * "<input>:1:3" (2026-08-30). Both are eval'd code, and every function a
 * new Function() builds reports 1:2 -- the site distinguishes nothing, so
 * the profile named the freeze without naming the code. The source does.
 * At most NSK_JSPROF_TOP lines per load, off the sampling path after the
 * first hit on each bucket. */
static void nsk_jsprof_source(JSRuntime *rt, int slot)
{
	char b[300];

	if (!JS_SampleCurrentSource(rt, nsk_jsprof[slot].src,
				sizeof(nsk_jsprof[slot].src)))
		nsk_jsprof[slot].src[0] = '\0';
	if (nsk_jsprof[slot].src[0] == '\0' || nsk_jsprof_srcs >= 64)
		return;
	nsk_jsprof_srcs++;
	nsk_jsprof[slot].src_logged = true;
	snprintf(b, sizeof b, "JSPROFSRC %s  %s\n",
		 nsk_jsprof[slot].site, nsk_jsprof[slot].src);
	nsk_log(b);
}

/* Wall-clock gate on the sampler, so a sample means TIME and not calls.
 *
 * QuickJS polls the interrupt handler from two places: the top of
 * JS_CallInternal, i.e. every function call, and the backward-jump opcodes.
 * The counter is a fixed 10000 of those EVENTS, so a one-line function that
 * makes two calls collects samples in proportion to how often it is called,
 * and a long computation that neither calls nor loops collects none at all.
 *
 * That is not a subtlety -- it produced a confident wrong answer. airbnb's
 * profile put 1496 of 1646 samples in
 * `client.15e649effb.js:418:365`, which is
 *     function f(t){const l=n.default(t),c=o.default(l);
 *                   return c&&c.language||u.DEFAULT_LANGUAGE}
 * a locale lookup whose entire body is two calls. It was top of the profile
 * because it CALLS twice, not because it costs anything.
 *
 * So: take a sample only when the clock has moved on. The guest clock steps
 * 10 ms without a HPET (the F12 dump says so), and the gate is below that,
 * so in practice this is one sample per tick -- which is exactly what a
 * time profile wants. The clock is a syscall, but it is one per 10000
 * bytecode events, not one per call.
 */
#define NSK_JSPROF_MIN_NS 5000000ull

uint64_t nsk_jsprof_last_ns;

void nsk_jsprof_note(JSRuntime *rt)
{
	char name[192];
	char site[72];
	const char *tail;
	size_t len;
	int line = 0, col = 0;
	int i, freei = -1, weak = -1;
	uint64_t now;

	nsk_jsprof_last_rt = rt;

	now = nsq_now_ns();
	if (now != 0) {
		if (nsk_jsprof_last_ns != 0 &&
				now - nsk_jsprof_last_ns < NSK_JSPROF_MIN_NS)
			return;
		nsk_jsprof_last_ns = now;
	}

	if (!JS_SampleCurrentSite(rt, name, sizeof(name), &line, &col)) {
		nsk_jsprof_nojs++;
		return;
	}
	nsk_jsprof_samples++;

	/* Caller chains, every 4th sample, F12 only. The flat table cannot
	 * say WHO runs the hot helper: samples land on whichever frame is
	 * executing at a call/branch poll, and on Sheets that spread over
	 * thousands of J2CL sites with no chain context. A periodic 16-frame
	 * walk makes the chains explicit; tools-side aggregation
	 * (stkagg) turns them into a caller profile. */
	if (nsq_prof_enabled && (nsk_jsprof_samples & 3) == 0) {
		char stk[1400];
		char lb[1440];

		/* 16 deep: four frames stopped inside reCAPTCHA's generator
		 * runner and never reached the code that drove it. */
		if (JS_SampleStack(rt, stk, sizeof(stk), 16) > 0) {
			snprintf(lb, sizeof lb, "JSPROFSTK %s\n", stk);
			nsk_log(lb);
		}
	}

	/* Keep the tail of the URL: the CDN prefix is identical for every
	 * bundle chunk and would eat the whole buffer. (The buffer above must
	 * hold the FULL url first -- at 64 bytes every bbcdotcom chunk was
	 * cut to the same 63-char prefix and the whole profile collapsed
	 * into one bucket.) */
	len = strlen(name);
	tail = (len > 44) ? name + len - 44 : name;
	snprintf(site, sizeof(site), "%s:%d:%d", tail, line, col);

	/* The last slot is the overflow bucket and is never claimed by a
	 * site: before this bound was TOP, whoever claimed slot 47 first
	 * lent its NAME to every overflowed sample after it, and two Sheets
	 * profiles each announced a two-line helper as ~90% of the page's
	 * JS. There was no such function; it was this bucket. */
	for (i = 0; i < NSK_JSPROF_TOP - 1; i++) {
		if (nsk_jsprof[i].n == 0) {
			if (freei < 0)
				freei = i;
			continue;
		}
		if (strcmp(nsk_jsprof[i].site, site) == 0) {
			nsk_jsprof[i].n++;
			return;
		}
		if (weak < 0 || nsk_jsprof[i].n < nsk_jsprof[weak].n)
			weak = i;
	}

	/* Full, and this site is not in it. Claiming the first 47 sites a
	 * load ever samples names the WRONG 47: the polyfill and the
	 * generics run at heap setup, so on a real page the table is full
	 * before the page has executed a line of its own, and the frame that
	 * actually costs the load goes to the overflow bucket. cnn.com's
	 * 2026-09-04 load put all 476 samples of a 129 s ResizeObserver
	 * callback there -- the whole answer, in the one bucket with no name.
	 *
	 * So decay instead: a miss takes one sample off the weakest named
	 * site, and the slot goes to the next miss once it reaches zero. A
	 * site that is genuinely hot outruns the decay within a few samples
	 * and then never loses its slot; a one-shot setup frame is gone
	 * after one miss. The overflow bucket still counts every displaced
	 * sample, so `evict=` in the JSPROF header is the warning that the
	 * named counts below it are lower bounds. */
	if (freei < 0) {
		nsk_jsprof[NSK_JSPROF_TOP - 1].n++;	/* overflow bucket */
		if (weak < 0 || --nsk_jsprof[weak].n != 0)
			return;
		nsk_jsprof_evict++;
		freei = weak;
	}

	snprintf(nsk_jsprof[freei].site, sizeof(nsk_jsprof[freei].site),
		 "%s", site);
	nsk_jsprof[freei].n = 1;
	nsk_jsprof[freei].src_logged = false;
	/* Log budgeted: with decay a churning page can claim slots hundreds
	 * of times over. The slot keeps its source for the F12 dump anyway. */
	nsk_jsprof_source(rt, freei);
}


/* exported interface documented in qjs_internal.h */
void nsq_prof_install(void)
{
	JS_SetGCClock(nsk_gc_clock);
}

/* Which selector a page runs MOST OFTEN -- the companion to netsurf.bnd's
 * QSASLOW, which names any single call over 20 ms and is blind to the other
 * shape of the same bill: cnn.com's 2026-09-04 load spent 129 s inside ONE
 * ResizeObserver callback that made 468k querySelectorAll calls of ~0.1 ms
 * each. Not one of them was slow; together they were half the load, and
 * nothing in the log said what any of them asked for.
 *
 * Counting only, no clock: the JSFUNC table already has the milliseconds for
 * ELEMENT.querySelectorAll as a whole, and a timestamp pair at that call rate
 * would be its own cost. Slots are claimed first-come and then DECAY -- a
 * miss with the table full takes one off the weakest entry and claims the
 * slot when it reaches zero -- so a selector run half a million times
 * displaces the handful of one-shot lookups that happened to run first,
 * which a plain first-come table never would.
 *
 * Here rather than in qjs_dom.c's callers because a binding prologue is
 * copied into every generated file: one table, one place.
 */
#define NSK_QSAC_SLOTS 24
static struct {
	char sel[100];
	unsigned int calls;
	unsigned int hits;
	unsigned char first;
} nsk_qsac[NSK_QSAC_SLOTS];
static unsigned int nsk_qsac_displaced;
static unsigned int nsk_qsac_evict;

void nsk_qsa_census(const char *sel, size_t sel_len, int first_only,
		    unsigned int hits)
{
	char key[100];
	unsigned char fo = first_only ? 1 : 0;
	int i, freei = -1, weak = -1;

	if (sel == NULL)
		return;
	snprintf(key, sizeof(key), "%.*s",
		 (int) (sel_len > sizeof(key) - 4 ? sizeof(key) - 4 : sel_len),
		 sel);

	for (i = 0; i < NSK_QSAC_SLOTS; i++) {
		if (nsk_qsac[i].calls == 0) {
			if (freei < 0)
				freei = i;
			continue;
		}
		if (nsk_qsac[i].first == fo &&
		    strcmp(nsk_qsac[i].sel, key) == 0) {
			nsk_qsac[i].calls++;
			nsk_qsac[i].hits += hits;
			return;
		}
		if (weak < 0 || nsk_qsac[i].calls < nsk_qsac[weak].calls)
			weak = i;
	}

	if (freei < 0) {
		nsk_qsac_displaced++;
		if (weak < 0 || --nsk_qsac[weak].calls != 0)
			return;
		nsk_qsac_evict++;
		freei = weak;
	}

	snprintf(nsk_qsac[freei].sel, sizeof(nsk_qsac[freei].sel), "%s", key);
	nsk_qsac[freei].calls = 1;
	nsk_qsac[freei].hits = hits;
	nsk_qsac[freei].first = fo;
}

/* Top 8 by call count, printed next to the JSFUNC table that says what they
 * cost. Consumes the table, so a slow
 * timer and a slow job drain each get their own selector list rather than
 * the page's running total. */
void nsk_qsa_census_dump(void (*emit)(const char *line))
{
	char b[200];
	int i, j;

	for (j = 0; j < 8; j++) {
		unsigned int best = 0;
		int bi = -1;

		for (i = 0; i < NSK_QSAC_SLOTS; i++) {
			if (nsk_qsac[i].calls > best) {
				best = nsk_qsac[i].calls;
				bi = i;
			}
		}
		if (bi < 0)
			break;
		snprintf(b, sizeof(b),
			 "QSATOP calls=%u hits=%u first=%u sel=%s\n",
			 nsk_qsac[bi].calls, nsk_qsac[bi].hits,
			 (unsigned int) nsk_qsac[bi].first, nsk_qsac[bi].sel);
		emit(b);
		nsk_qsac[bi].calls = 0;
	}
	if (nsk_qsac_displaced != 0) {
		snprintf(b, sizeof(b), "QSATOP displaced=%u recycled=%u\n",
			 nsk_qsac_displaced, nsk_qsac_evict);
		emit(b);
	}
	memset(nsk_qsac, 0, sizeof(nsk_qsac));
	nsk_qsac_displaced = 0;
	nsk_qsac_evict = 0;
}

/* ------------------------------------------------------------------ */
/* bytecode cache                                                       */
/*                                                                      */
/* Compiling seznam.cz's 3.4 MB bundle costs 7.5s of a ~20s load, every */
/* visit, for a file that has not changed. QuickJS can serialise the    */
/* compiled form (JS_WriteObject/JS_ReadObject with the BYTECODE flag,  */
/* the same machinery qjsc uses), and JS_EvalFunction() executes a      */
/* JS_TAG_FUNCTION_BYTECODE value -- which is                           */
/* exactly what JS_ReadObject returns. So: big http(s) scripts are      */
/* cached by URL in the disc cache directory, keyed on a hash of the    */
/* source; a changed bundle misses on the hash and overwrites.          */
/*                                                                      */
/* Integrity is belt and braces: the header carries source length and   */
/* hash (a stale or truncated file fails these), and JS_ReadObject      */
/* itself versions its stream, so a quickjs upgrade invalidates every   */
/* entry instead of misreading it.                                      */
/* ------------------------------------------------------------------ */

#ifdef _KOLIBRIOS
#include "utils/nsoption.h"
#include <sys/ksys.h>
#else
/* Off ColibriOS there is no disc cache (the writer is a raw _ksys_file_*
 * worker): the option reads as "no directory configured" and every jsbc
 * path bows out the way it does in the browser before the option is set. */
#define nsoption_charp(x) ((const char *) NULL)
#endif

#define NSK_JSBC_MAGIC 0x4342534eu	/* "NSBC" */
#define NSK_JSBC_VER 3u	/* v2: origin_hash in the header; v3: drop
			   entries with overflowed short jumps (ic_growth) */
/* Where a hit stops paying. The CPU side would take everything: reading
 * bytecode beats compiling by 7-10x at every size tried, down to 4 KB
 * (hosttools/jsbcbench.c, 2026-08-20). What this floor really prices is
 * the device's per-file FAT round trip, which the host cannot show.
 * 32 KB covers the top of a real page's chunk set (bbc: 237 chunks,
 * median 12 KB, p90 35 KB, none anywhere near the old 256 KB -- that
 * threshold cached nothing but megabyte bundles) while leaving the long
 * tail of loader stubs to the compiler. */
#define NSK_JSBC_MIN_SRC (32u * 1024u)

struct nsk_jsbc_hdr {
	uint32_t magic;
	uint32_t ver;
	uint64_t src_hash;
	uint64_t src_len;
	uint64_t bc_len;
	uint64_t origin_hash;	/* nsk_jsbc_hash of scheme://host[:port] */
};

static uint64_t nsk_jsbc_hash(const void *p, size_t n)
{
	const uint8_t *b = p;
	uint64_t h = 1469598103934665603ULL;	/* FNV-1a 64 */
	size_t i;

	for (i = 0; i < n; i++) {
		h ^= b[i];
		h *= 1099511628211ULL;
	}
	return h;
}

/* The compile-time URL is baked into the bytecode (QuickJS keeps the
 * filename for stack traces) and REPLAYED on a cache hit -- verified with
 * hosttools/jsbcfunc.c: after a round trip in a fresh runtime the stack
 * still names the URL that compiled the bytes. Content addressing would
 * therefore serve origin A's compile to origin B whenever the bytes
 * match: error stacks blame the wrong site, and code that derives its
 * base path from `new Error().stack` (several bundlers do) would fetch
 * its chunks cross-origin. So the header carries a hash of the compiling
 * ORIGIN and a hit demands it match. Same-origin URL churn (youtube's
 * per-load experiment mask) stays a hit; only cross-origin sharing is
 * given up. It also blunts a deliberate FNV collision: src_hash+len can
 * be forged by a hostile page, but its entry is stamped with its own
 * origin, which no other origin will load. */
static uint64_t nsk_jsbc_origin_hash(const char *url)
{
	const char *host = strstr(url, "://");
	const char *end;

	if (host == NULL) {
		return nsk_jsbc_hash(url, strlen(url));
	}
	end = host + 3 + strcspn(host + 3, "/?#");
	return nsk_jsbc_hash(url, (size_t) (end - url));
}

/* One file per SOURCE, not per URL.
 *
 * Keyed on the URL, this cache could not serve the one script that matters.
 * Google serves its bundles from a URL that carries the experiment mask and
 * the module list -- `.../k=ytmainappweb.kevlar_base.../am=AAAAIAAAEAA/d=1/
 * .../m=kevlar_base_module,...` -- and those change from load to load while
 * the BYTES stay the same. youtube's 10.7 MB kevlar bundle therefore wrote a
 * fresh 31 MB entry under a fresh name on every visit and read none of them:
 * 42 s of the 190 s search-results load is `content convert [by type] js`,
 * i.e. compiling that bundle over again (F12, 2026-08-15).
 *
 * Content-addressing also makes the entry shared rather than per-URL: the
 * same bundle reached through www.youtube.com and through m.youtube.com is
 * one file. The header's src_len/src_hash check stays -- it is what rejects
 * a truncated write -- and the length in the name keeps two sources of
 * different size out of each other's way even on a hash collision.
 */
/* Where: <cache>/j/XXXXXXXX.YYY, an 8.3 name from 40 bits of the hash
 * and 15 bits of the length. The entries used to be jsbc-<16 hex>-<8
 * hex>.bin in the cache root: 30 characters is a short entry plus three
 * LFN entries each, so fifty of them made the root some 200 directory
 * entries -- and the kernel scans that root linearly on EVERY fn 70 to
 * anything below it (the object files, the block files, the index).
 * An 8.3 name in uppercase base32 takes one entry and no LFN, and the
 * subdirectory keeps them out of every other lookup's way. The header's
 * src_len/src_hash check is what really tells entries apart; the name
 * only has to keep collisions rare, and 55 bits do. */
static bool nsk_jsbc_path(char *out, size_t outsz, uint64_t h, size_t len)
{
	static const char b32[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
	const char *dir = nsoption_charp(disc_cache_path);
	char name[13];
	uint64_t v;
	unsigned lv;
	int i;

	if (dir == NULL || len == 0) {
		return false;
	}
	v = h ^ (h >> 40);
	for (i = 0; i < 8; i++) {
		name[i] = b32[v & 31];
		v >>= 5;
	}
	name[8] = '.';
	lv = (unsigned) (len ^ (len >> 15));
	for (i = 9; i < 12; i++) {
		name[i] = b32[lv & 31];
		lv >>= 5;
	}
	name[12] = '\0';
	snprintf(out, outsz, "%s/j/%s", dir, name);
	return true;
}



static void nsk_jsbc_log(const char *what, const char *url, unsigned kb)
{
	char b[200];

	snprintf(b, sizeof(b), "JSBC %s %uK %.130s\n", what, kb,
		 url ? url : "?");
	nsk_log(b);
}

/* Read exactly n bytes at off. 0 on success, 1 when the file does not
 * exist, -1 for anything else (short file, I/O error).
 *
 * ColibriOS: one raw fn 70.0 per call, so a cache hit is two syscalls --
 * the header, then the bytecode straight into its own buffer. Through
 * stdio it was fopen() (an fn 70.5) and then fread() in 4 KB pieces:
 * newlib's fstat() reports st_blksize 4096 and the buffered path refills
 * at that size, and every refill is an fn 70.0 by path, i.e. a directory
 * walk plus a cluster-chain walk from the start of the file. A 2.5 MB
 * bundle was some 620 syscalls, youtube's 31 MB entry about 7700. */
/* What the kernel actually said on the last read, for the miss log. A cache
 * that never hits is indistinguishable from a cold one in the log -- vimeo
 * recompiled 25.7 s of bundles on its third visit with the entries sitting
 * on disc under exactly the names this computed -- and the only thing that
 * tells the two apart is the status code and the path that produced it. */
static unsigned nsk_jsbc_last_status, nsk_jsbc_last_rw;

#ifdef _KOLIBRIOS
static int nsk_jsbc_pread(const char *path, uint64_t off, void *buf,
			  size_t n)
{
	ksys_file_status_t st = _ksys_file_read(path, off, (uint32_t) n, buf);

	nsk_jsbc_last_status = (unsigned) st.status;
	nsk_jsbc_last_rw = (unsigned) st.rw_bytes;

	if (st.status == KSYS_FS_ERR_5) {	/* file not found */
		return 1;
	}
	if ((st.status != 0 && st.status != KSYS_FS_ERR_EOF) ||
	    st.rw_bytes != n) {
		return -1;
	}
	return 0;
}
#else
#include <errno.h>
static int nsk_jsbc_pread(const char *path, uint64_t off, void *buf,
			  size_t n)
{
	FILE *f = fopen(path, "rb");
	int ok;

	nsk_jsbc_last_status = 0;
	nsk_jsbc_last_rw = 0;

	if (f == NULL) {
		nsk_jsbc_last_status = (unsigned) errno;
		return (errno == ENOENT) ? 1 : -1;
	}
	ok = fseek(f, (long) off, SEEK_SET) == 0 && fread(buf, 1, n, f) == n;
	fclose(f);
	return ok ? 0 : -1;
}
#endif

/* Try the cache. JS_UNDEFINED means "no usable entry"; any failure mode
 * (missing file, stale hash, bytecode version mismatch) lands there and the
 * caller compiles from source as before. */
static JSValue nsk_jsbc_load(JSContext *jctx, const char *url,
			     const char *src, size_t len)
{
	char path[512];
	struct nsk_jsbc_hdr h;
	uint8_t *bc;
	JSValue v;
	int rc;
	/* One pass over the source; the same value keys the file name and is
	 * what the header is checked against. A second full hash of a 10 MB
	 * bundle is not free on this machine. */
	uint64_t src_hash = nsk_jsbc_hash(src, len);

	if (!nsk_jsbc_path(path, sizeof(path), src_hash, len)) {
		return JS_UNDEFINED;
	}
	rc = nsk_jsbc_pread(path, 0, &h, sizeof(h));
	if (rc > 0) {
		nsk_jsbc_log("miss", url, (unsigned) (len >> 10));
		{
			char b[600];

			snprintf(b, sizeof(b),
				 "JSBCMISS st=%u rw=%u want=%u %s\n",
				 nsk_jsbc_last_status, nsk_jsbc_last_rw,
				 (unsigned) sizeof(h), path);
			nsk_log(b);
		}
		return JS_UNDEFINED;
	}
	if (rc < 0 ||
	    h.magic != NSK_JSBC_MAGIC || h.ver != NSK_JSBC_VER ||
	    h.src_len != (uint64_t) len ||
	    h.src_hash != src_hash ||
	    h.bc_len == 0 || h.bc_len > (64u << 20)) {
		/* A file under this name whose header disagrees can only be a
		 * truncated write or a format change -- worth a line, because
		 * silently recompiling looks exactly like a cold cache. */
		nsk_jsbc_log("bad", url, (unsigned) (len >> 10));
		return JS_UNDEFINED;
	}
	if (h.origin_hash != nsk_jsbc_origin_hash(url)) {
		/* Same bytes, another site. The recompile below re-stamps the
		 * entry with this origin, so two origins sharing one bundle
		 * take turns owning it -- correct, merely unshared. */
		nsk_jsbc_log("xorig", url, (unsigned) (len >> 10));
		return JS_UNDEFINED;
	}
	bc = malloc(h.bc_len);
	if (bc == NULL) {
		nsk_jsbc_log("nomem", url, (unsigned) (h.bc_len >> 10));
		return JS_UNDEFINED;
	}
	if (nsk_jsbc_pread(path, sizeof(h), bc, h.bc_len) != 0) {
		free(bc);
		nsk_jsbc_log("short", url, (unsigned) (h.bc_len >> 10));
		return JS_UNDEFINED;
	}

	v = JS_ReadObject(jctx, bc, h.bc_len, JS_READ_OBJ_BYTECODE);
	free(bc);
	if (JS_IsException(v)) {
		JS_FreeValue(jctx, JS_GetException(jctx));
		nsk_jsbc_log("stale", url, (unsigned) (len >> 10));
		return JS_UNDEFINED;
	}

	nsk_jsbc_log("hit", url, (unsigned) (len >> 10));
	return v;
}

/* The disk write is DEFERRED to after the page load, and runs on its own
 * KERNEL THREAD. Writing the bundle's 15 MB of bytecode inline doubled the
 * cold-visit compile phase (7.5s -> 16s), right in the middle of the load,
 * while the fetchers went unpolled. Serialisation itself stays synchronous --
 * the JSValue only lives while the script runs -- but the bytes then sit on
 * a queue until nsq_jsbc_flush() (called when the load event fires,
 * with a scheduled fallback in case it never does) hands the whole queue to
 * a worker thread.
 *
 * The worker is deliberately dumb: raw _ksys_file_* syscalls only, 1 MB per
 * call so the kernel's fs lock is released between chunks, one volatile done
 * flag at the end. No stdio, no malloc, no free -- ColibriOS newlib has no
 * thread locks, so the worker must not touch anything the main thread
 * allocates with. A scheduled reaper on the main thread watches the flag and
 * does all the freeing and the logging.
 *
 * The bytecode an entry carries is a plain malloc copy, taken at queue time.
 * It used to be the block JS_WriteObject returned, on the assumption that
 * the runtime outlives every per-page context -- which is false: a document
 * teardown frees one, and an iframe unloading is a document teardown. See
 * the bc field of struct nsk_jsbc_pending.
 *
 * A crash or navigation mid-write leaves a file whose header promises more
 * bytes than exist; the loader's short read rejects it and the next visit
 * rewrites it. */

/* The whole write side -- queue, worker, reaper, flush -- is ColibriOS-only:
 * it schedules through guit->misc and writes with raw _ksys_file_* calls,
 * neither of which the host harnesses link. The read side above stays
 * common (with no cache directory configured it bows out), so the harnesses
 * exercise the same load path the browser runs on a cache miss. */
#ifdef _KOLIBRIOS
#include "netsurf/misc.h"
#include "desktop/gui_internal.h"
#include <sys/ksys.h>
#include <dirent.h>

#define NSK_JSBC_CHUNK (1024u * 1024u)
#define NSK_JSBC_STACK (64u * 1024u)
/* Free RAM below which a store is skipped outright -- see nsk_jsbc_store().
 * The same 8 MiB margin nsk_ram_refuses() keeps, doubled: this side knows
 * it is about to make two copies of the block, not one. */
#define NSK_JSBC_FREE_MIN_KB (16u * 1024u)

/* The per-URL index: which content entry each URL last compiled to. It is
 * what keeps a content-addressed cache from growing without bound -- when a
 * URL's bytes change, the entry it produced last time is unlinked, unless
 * another URL still maps to it (the sharing working, not a leak).
 *
 * This used to be one 48-byte file per URL (jsbc-u<hash>.txt holding a
 * path): on FAT16 every one of them costs a directory entry and a whole
 * 8 KB cluster, the cache directory grew to hundreds of entries the kernel
 * scans linearly on EVERY open in it, and each store cost a read, an unlink
 * and a create+write. Now it is one file, jsbc-index.txt, read once into
 * this table, appended (43 bytes, by the writer thread) per store, and
 * rewritten at load when it has more dead lines than live ones. */
struct nsk_jsbc_idx {
	uint64_t url;		/* nsk_jsbc_hash of the URL */
	uint64_t h;		/* content entry: src hash ... */
	uint32_t len;		/* ... and src length, as in the file name */
};

#define NSK_JSBC_IDX_LINE 43	/* "%016llx %016llx %08x\n" */

static struct nsk_jsbc_idx *nsk_jsbc_idx;
static size_t nsk_jsbc_idx_n, nsk_jsbc_idx_cap;
static uint64_t nsk_jsbc_idx_size;	/* bytes on disc: the append offset */
static int nsk_jsbc_idx_loaded;
static char nsk_jsbc_idx_path[512];

static struct nsk_jsbc_idx *nsk_jsbc_idx_find(uint64_t url)
{
	size_t i;

	for (i = 0; i < nsk_jsbc_idx_n; i++) {
		if (nsk_jsbc_idx[i].url == url) {
			return &nsk_jsbc_idx[i];
		}
	}
	return NULL;
}

static size_t nsk_jsbc_idx_refs(uint64_t h, uint32_t len)
{
	size_t i, n = 0;

	for (i = 0; i < nsk_jsbc_idx_n; i++) {
		if (nsk_jsbc_idx[i].h == h && nsk_jsbc_idx[i].len == len) {
			n++;
		}
	}
	return n;
}

static struct nsk_jsbc_idx *nsk_jsbc_idx_set(uint64_t url, uint64_t h,
					     uint32_t len)
{
	struct nsk_jsbc_idx *e = nsk_jsbc_idx_find(url);

	if (e == NULL) {
		if (nsk_jsbc_idx_n == nsk_jsbc_idx_cap) {
			size_t ncap = nsk_jsbc_idx_cap ? nsk_jsbc_idx_cap * 2 : 256;
			void *g = realloc(nsk_jsbc_idx, ncap * sizeof(*nsk_jsbc_idx));

			if (g == NULL) {
				return NULL;
			}
			nsk_jsbc_idx = g;
			nsk_jsbc_idx_cap = ncap;
		}
		e = &nsk_jsbc_idx[nsk_jsbc_idx_n++];
		e->url = url;
	}
	e->h = h;
	e->len = len;
	return e;
}

static void nsk_jsbc_idx_line(char *out, const struct nsk_jsbc_idx *e)
{
	snprintf(out, NSK_JSBC_IDX_LINE + 1, "%016llx %016llx %08x\n",
		 (unsigned long long) e->url, (unsigned long long) e->h,
		 (unsigned) e->len);
}

/* Rewrite the whole file from the table: one write. */
static void nsk_jsbc_idx_compact(void)
{
	char *buf = malloc(nsk_jsbc_idx_n * NSK_JSBC_IDX_LINE + 1);
	FILE *f;
	size_t i;

	if (buf == NULL) {
		return;
	}
	for (i = 0; i < nsk_jsbc_idx_n; i++) {
		nsk_jsbc_idx_line(buf + i * NSK_JSBC_IDX_LINE, &nsk_jsbc_idx[i]);
	}
	f = fopen(nsk_jsbc_idx_path, "wb");
	if (f != NULL) {
		fwrite(buf, 1, nsk_jsbc_idx_n * NSK_JSBC_IDX_LINE, f);
		fclose(f);
		nsk_jsbc_idx_size = nsk_jsbc_idx_n * NSK_JSBC_IDX_LINE;
	}
	free(buf);
}

/* First use: read the file, absorb and delete any alias files left by the
 * previous scheme, compact if the file is mostly dead lines. Main thread,
 * once per session, stdio is fine here. */
static bool nsk_jsbc_idx_load(void)
{
	const char *dir = nsoption_charp(disc_cache_path);
	FILE *f;
	char line[128];
	size_t lines = 0, migrated = 0, purged = 0;
	DIR *d;

	if (nsk_jsbc_idx_loaded) {
		return nsk_jsbc_idx_path[0] != '\0';
	}
	nsk_jsbc_idx_loaded = 1;
	if (dir == NULL) {
		return false;
	}
	snprintf(nsk_jsbc_idx_path, sizeof(nsk_jsbc_idx_path),
		 "%s/jsbc-index.txt", dir);

#ifdef _KOLIBRIOS
	/* The entries' subdirectory (nsk_jsbc_path); fn 70.2 does not
	 * create directories, and the worker cannot. */
	{
		char jdir[512];

		snprintf(jdir, sizeof(jdir), "%s/j", dir);
		_ksys_mkdir(jdir);
	}
#endif

	f = fopen(nsk_jsbc_idx_path, "rb");
	if (f != NULL) {
		while (fgets(line, sizeof(line), f) != NULL) {
			unsigned long long u, h;
			unsigned len;

			lines++;
			if (sscanf(line, "%llx %llx %x", &u, &h, &len) == 3) {
				nsk_jsbc_idx_set(u, h, len);
			}
		}
		nsk_jsbc_idx_size = (uint64_t) ftell(f);
		fclose(f);
	}

	/* The old per-URL alias files: read each into the table (a URL the
	 * index already knows wins), then delete it. One-time. The old
	 * content entries in the root (jsbc-*.bin, before the j/ layout)
	 * are deleted too: their index lines now point at names in j/ that
	 * do not exist, so they miss, recompile and get stored afresh. */
	d = opendir(dir);
	if (d != NULL) {
		struct dirent *ent;
		char **names = NULL;
		size_t n = 0, cap = 0, i;

		/* readdir here is index based: delete after listing. */
		while ((ent = readdir(d)) != NULL) {
			if (strncmp(ent->d_name, "jsbc-", 5) != 0 ||
			    strcmp(ent->d_name, "jsbc-index.txt") == 0) {
				continue;
			}
			if (n == cap) {
				char **g = realloc(names, (cap = cap ? cap * 2 : 64) *
						   sizeof(*names));

				if (g == NULL) {
					break;
				}
				names = g;
			}
			names[n] = strdup(ent->d_name);
			if (names[n] != NULL) {
				n++;
			}
		}
		closedir(d);
		for (i = 0; i < n; i++) {
			char apath[512], old[512];
			unsigned long long u = 0;
			unsigned hi, lo, len;
			const char *leaf;
			FILE *af;

			snprintf(apath, sizeof(apath), "%s/%s", dir, names[i]);
			if (strncmp(names[i], "jsbc-u", 6) != 0) {
				/* an old content entry in the root */
				remove(apath);
				free(names[i]);
				purged++;
				continue;
			}
			af = fopen(apath, "rb");
			old[0] = '\0';
			if (af != NULL) {
				size_t got = fread(old, 1, sizeof(old) - 1, af);

				old[got] = '\0';
				fclose(af);
			}
			leaf = strrchr(old, '/');
			if (sscanf(names[i], "jsbc-u%8x%8x.txt", &hi, &lo) == 2 &&
			    leaf != NULL &&
			    sscanf(leaf, "/jsbc-%8x%8x-%8x.bin", &hi, &lo, &len) == 3) {
				unsigned uhi, ulo;

				sscanf(names[i], "jsbc-u%8x%8x.txt", &uhi, &ulo);
				u = ((unsigned long long) uhi << 32) | ulo;
				if (nsk_jsbc_idx_find(u) == NULL) {
					nsk_jsbc_idx_set(u, ((uint64_t) hi << 32) | lo, len);
				}
				migrated++;
			}
			remove(apath);
			free(names[i]);
		}
		free(names);
	}

	if (f == NULL || migrated > 0 || lines > 2 * nsk_jsbc_idx_n + 16) {
		nsk_jsbc_idx_compact();
	}
	if (purged > 0) {
		nsk_jsbc_log("purged-root", "", (unsigned) purged);
	}
	if (migrated > 0 || lines > 0) {
		nsk_jsbc_log(migrated > 0 ? "index-migrated" : "index", "",
			     (unsigned) nsk_jsbc_idx_n);
	}
	return true;
}

struct nsk_jsbc_pending {
	struct nsk_jsbc_pending *next;
	char path[512];
	char evict[512];	/* previous entry of this URL to unlink; "" none */
	char evicted[512];	/* what was unlinked, for the reaper's log */
	char idxline[NSK_JSBC_IDX_LINE + 1];	/* index line; "" none */
	uint64_t idx_off;	/* where the worker writes it */
	struct nsk_jsbc_hdr h;
	/* A PLAIN malloc COPY of the serialised bytecode, not the block
	 * JS_WriteObject returned.
	 *
	 * That block lives in the runtime's arena, and this queue outlives
	 * runtimes: the entry is written by a worker thread and freed by the
	 * reaper several hundred ms later, while a document teardown --
	 * every iframe that unloads is one -- calls JS_FreeRuntime in
	 * between. tomshardware.com, 2026-09-06: chargebee's iframe went
	 * away (JSDESTROY/JSHEAPGONE in the log), the reaper then called
	 * js_free_rt() on the freed runtime and jumped through
	 * rt->mf.js_malloc_usable_size, which by then was heap contents.
	 * The worker had also been writing the files out of arena memory
	 * that was already back on the free list.
	 *
	 * So the copy is made while the runtime is still alive and the
	 * arena block handed back immediately; from here on the entry owns
	 * ordinary memory and depends on nothing. */
	uint8_t *bc;
	int wrote_ok;		/* set by the worker, read by the reaper */
};

/* Waiting to be written. Owned by the main thread. */
static struct nsk_jsbc_pending *nsk_jsbc_pending_list;

/* In the worker's hands. Untouchable from the main thread until
 * nsk_jsbc_worker_done reads non-zero. */
static struct nsk_jsbc_pending *nsk_jsbc_active_list;
static void *nsk_jsbc_worker_stack;
static volatile int nsk_jsbc_worker_done;

#ifdef _KOLIBRIOS
/* frontends/kolibrios/kolibri_thread.h */
void nsk_thread_init(void *stack_low, void *stack_high);
void nsk_thread_fini(void);

static void nsk_jsbc_worker(void)
{
	struct nsk_jsbc_pending *e;

	/* frontends/kolibrios/kolibri_thread.c: the malloc lock's thread id
	 * and a struct _reent of its own, before anything reaches libc. */
	nsk_thread_init(nsk_jsbc_worker_stack,
			(uint8_t *) nsk_jsbc_worker_stack + NSK_JSBC_STACK);

	for (e = nsk_jsbc_active_list; e != NULL; e = e->next) {
		uint64_t off = sizeof(e->h);
		size_t done = 0;
		int ok = 1;

		if (_ksys_file_create(e->path).status != 0) {
			continue;
		}
		if (_ksys_file_write(e->path, 0, sizeof(e->h),
				     &e->h).status != 0) {
			_ksys_file_delete(e->path);
			continue;
		}
		while (done < (size_t) e->h.bc_len) {
			size_t left = (size_t) e->h.bc_len - done;
			size_t n = left > NSK_JSBC_CHUNK ?
					NSK_JSBC_CHUNK : left;

			if (_ksys_file_write(e->path, off + done, n,
					     e->bc + done).status != 0) {
				ok = 0;
				break;
			}
			done += n;
		}
		if (!ok) {
			_ksys_file_delete(e->path);
			continue;
		}
		e->wrote_ok = 1;

		/* Retire the entry this URL produced last time (decided on
		 * the main thread against the index, so no read-back here)
		 * and append the URL's new index line at the offset the
		 * flush assigned. After the entry is safely on disc; raw
		 * syscalls only, like the rest of this thread. */
		if (e->evict[0] != '\0' &&
		    _ksys_file_delete(e->evict) == 0) {
			strcpy(e->evicted, e->evict);
		}
		if (e->idxline[0] != '\0') {
			_ksys_file_write(nsk_jsbc_idx_path, e->idx_off,
					 NSK_JSBC_IDX_LINE, e->idxline);
		}
	}

	nsk_thread_fini();
	nsk_jsbc_worker_done = 1;
	_ksys_exit();
}
#endif

void nsq_jsbc_flush(void);

/* The stdio flavour of the worker's evict-and-index step, for the
 * threadless fallback below. Post-load, main thread, plain files. */
static void nsk_jsbc_alias_commit(struct nsk_jsbc_pending *e)
{
	FILE *af;

	if (e->evict[0] != '\0' && remove(e->evict) == 0) {
		strcpy(e->evicted, e->evict);
	}
	if (e->idxline[0] != '\0') {
		af = fopen(nsk_jsbc_idx_path, "ab");
		if (af != NULL) {
			fputs(e->idxline, af);
			fclose(af);
			nsk_jsbc_idx_size += NSK_JSBC_IDX_LINE;
		}
	}
}

/* Main thread: reap a finished worker, free its entries, start the next
 * batch if more got queued meanwhile. */
static void nsk_jsbc_reaper_cb(void *p)
{
	struct nsk_jsbc_pending *e, *next;

	(void)p;

	if (nsk_jsbc_active_list != NULL && nsk_jsbc_worker_done == 0) {
		guit->misc->schedule(200, nsk_jsbc_reaper_cb, NULL);
		return;
	}

	for (e = nsk_jsbc_active_list; e != NULL; e = next) {
		next = e->next;
		if (e->evicted[0] != '\0') {
			nsk_jsbc_log("evict", e->evicted, 0);
		}
		nsk_jsbc_log(e->wrote_ok ? "store" : "store-fail", e->path,
			     (unsigned) (e->h.bc_len >> 10));
		free(e->bc);
		free(e);
	}
	nsk_jsbc_active_list = NULL;
	free(nsk_jsbc_worker_stack);
	nsk_jsbc_worker_stack = NULL;

	if (nsk_jsbc_pending_list != NULL) {
		nsq_jsbc_flush();
	}
}

/* Hand the queue to a worker thread. Called from html.c when the page's load
 * event fires; also armed as a delayed fallback from the queueing site so a
 * page that never fires load (stopped, errored) still gets its cache. */
void nsq_jsbc_flush(void)
{
	if (nsk_jsbc_pending_list == NULL ||
	    nsk_jsbc_active_list != NULL) {
		/* Nothing to do, or a worker is already out: the reaper
		 * re-flushes when it comes home. */
		return;
	}

#ifdef _KOLIBRIOS
	nsk_jsbc_worker_stack = malloc(NSK_JSBC_STACK);
	if (nsk_jsbc_worker_stack != NULL) {
		struct nsk_jsbc_pending *it;

		/* Each entry's index line gets its own slot in the file, in
		 * queue order, so the worker never has to know the size. A
		 * slot whose entry failed to write stays a hole; the loader
		 * skips what it cannot parse. */
		for (it = nsk_jsbc_pending_list; it != NULL; it = it->next) {
			if (it->idxline[0] != '\0') {
				it->idx_off = nsk_jsbc_idx_size;
				nsk_jsbc_idx_size += NSK_JSBC_IDX_LINE;
			}
		}
		nsk_jsbc_active_list = nsk_jsbc_pending_list;
		nsk_jsbc_pending_list = NULL;
		nsk_jsbc_worker_done = 0;

		if (_ksys_create_thread(nsk_jsbc_worker,
				(uint8_t *) nsk_jsbc_worker_stack +
					NSK_JSBC_STACK) > 0) {
			guit->misc->schedule(200, nsk_jsbc_reaper_cb, NULL);
			return;
		}

		/* Thread refused: put the batch back, fall through. */
		nsk_jsbc_pending_list = nsk_jsbc_active_list;
		nsk_jsbc_active_list = NULL;
		free(nsk_jsbc_worker_stack);
		nsk_jsbc_worker_stack = NULL;
	}
#endif

	/* No threads to be had: write in place. Post-load, so the stall no
	 * longer sits in the middle of the critical path. */
	{
		struct nsk_jsbc_pending *e, *next;

		for (e = nsk_jsbc_pending_list; e != NULL; e = next) {
			FILE *f = fopen(e->path, "wb");
			bool ok = false;

			next = e->next;
			if (f != NULL) {
				ok = fwrite(&e->h, sizeof(e->h), 1, f) == 1 &&
				     fwrite(e->bc, 1, e->h.bc_len, f) ==
						e->h.bc_len;
				fclose(f);
				if (!ok) {
					remove(e->path);
				}
			}
			if (ok) {
				nsk_jsbc_alias_commit(e);
				if (e->evicted[0] != '\0') {
					nsk_jsbc_log("evict", e->evicted, 0);
				}
			}
			nsk_jsbc_log(ok ? "store" : "store-fail", e->path,
				     (unsigned) (e->h.bc_len >> 10));
			free(e->bc);
			free(e);
		}
		nsk_jsbc_pending_list = NULL;
	}
}

static void nsk_jsbc_flush_cb(void *p)
{
	(void)p;
	nsq_jsbc_flush();
}

static void nsk_jsbc_store(JSContext *jctx, const char *url,
			   const char *src, size_t len, JSValueConst fn)
{
	struct nsk_jsbc_pending *e, *it;
	uint8_t *bc;
	size_t bclen = 0;
	uint64_t src_hash;

	/* The disc cache is an optimisation, and it is the single most
	 * expensive one in the tree at exactly the wrong moment: storing
	 * one script costs a JS_WriteObject serialisation in the runtime
	 * arena PLUS a full malloc'd copy of it, at the end of a page load,
	 * when the heap is at its peak. On 2026-09-12 that copy was the
	 * allocation that ran the machine out of RAM -- a page fault inside
	 * the memcpy below, writing across the first page the kernel could
	 * not find (`CRASH exc=14 ... free=4K`, nsk_jsbc_store+0x127).
	 *
	 * nsk_ram_refuses() did not catch it: it only measures requests of
	 * a megabyte or more, and a bytecode block is usually smaller. So
	 * measure here instead, before either copy is made. A skipped store
	 * costs one cold compile on the next visit; the fault costs the
	 * process. */
	if (nsk_free_ram_kb() < NSK_JSBC_FREE_MIN_KB) {
		nsk_jsbc_log("lowmem", url, nsk_free_ram_kb());
		return;
	}

	src_hash = nsk_jsbc_hash(src, len);

	e = calloc(1, sizeof(*e));
	if (e == NULL) {
		return;
	}
	if (!nsk_jsbc_path(e->path, sizeof(e->path), src_hash, len)) {
		free(e);
		return;
	}

	/* Already queued or being written (a reload racing the worker):
	 * keep the first. */
	for (it = nsk_jsbc_pending_list; it != NULL; it = it->next) {
		if (strcmp(it->path, e->path) == 0) {
			free(e);
			return;
		}
	}
	for (it = nsk_jsbc_active_list; it != NULL; it = it->next) {
		if (strcmp(it->path, e->path) == 0) {
			free(e);
			return;
		}
	}

	bc = JS_WriteObject(jctx, &bclen, fn, JS_WRITE_OBJ_BYTECODE);
	if (bc == NULL || bclen == 0) {
		/* Not serialisable; clear the exception and move on. */
		JS_FreeValue(jctx, JS_GetException(jctx));
		free(e);
		return;
	}

	/* Out of the arena and into memory of our own, right now -- see the
	 * bc field's comment. The peak cost is one extra copy of this one
	 * block; the runtime's copy goes back before the queue is touched. */
	e->bc = malloc(bclen);
	if (e->bc != NULL) {
		memcpy(e->bc, bc, bclen);
	}
	js_free_rt(JS_GetRuntime(jctx), bc);
	if (e->bc == NULL) {
		nsk_jsbc_log("nomem", url, (unsigned) (bclen >> 10));
		free(e);
		return;
	}

	e->h.magic = NSK_JSBC_MAGIC;
	e->h.ver = NSK_JSBC_VER;
	e->h.src_hash = src_hash;
	e->h.src_len = len;
	e->h.bc_len = bclen;
	e->h.origin_hash = nsk_jsbc_origin_hash(url);

	/* Decide here, against the in-memory index, what the worker will
	 * unlink and what line it will append; the disc work itself is
	 * deferred with the bytecode. The table is updated now so a later
	 * store of the same URL in the same batch retires THIS entry rather
	 * than the one before it. A shared entry (another URL still maps to
	 * it) is left alone. */
	if (nsk_jsbc_idx_load()) {
		uint64_t uh = nsk_jsbc_hash(url, strlen(url));
		struct nsk_jsbc_idx *old = nsk_jsbc_idx_find(uh);

		if (old != NULL && (old->h != src_hash || old->len != len) &&
		    nsk_jsbc_idx_refs(old->h, old->len) == 1) {
			nsk_jsbc_path(e->evict, sizeof(e->evict), old->h,
				      old->len);
		}
		if (old == NULL || old->h != src_hash || old->len != len) {
			struct nsk_jsbc_idx *ne = nsk_jsbc_idx_set(uh, src_hash,
								   (uint32_t) len);

			if (ne != NULL) {
				nsk_jsbc_idx_line(e->idxline, ne);
			}
		}
	}

	/* Append, not prepend: the writers walk in queue order, so a later
	 * store to the same URL retires the earlier one's entry through the
	 * alias read-back chain instead of the reverse. */
	e->next = NULL;
	if (nsk_jsbc_pending_list == NULL) {
		nsk_jsbc_pending_list = e;
	} else {
		for (it = nsk_jsbc_pending_list; it->next != NULL;
		     it = it->next)
			;
		it->next = e;
	}
	nsk_jsbc_log("queued", url, (unsigned) (bclen >> 10));

	/* Fallback flush for pages that never reach their load event. The
	 * real trigger is html.c calling nsq_jsbc_flush() from the
	 * load fire; this only has to be late enough not to precede it. */
	guit->misc->schedule(30000, nsk_jsbc_flush_cb, NULL);
}

#else /* !_KOLIBRIOS: host harnesses -- no scheduler, no disc cache */

void nsq_jsbc_flush(void)
{
}

static void nsk_jsbc_store(JSContext *jctx, const char *url,
			   const char *src, size_t len, JSValueConst fn)
{
	(void) jctx;
	(void) url;
	(void) src;
	(void) len;
	(void) fn;
}

#endif /* _KOLIBRIOS */

/* ES-module compiles (qjs_modules.c) go through the same cache: same key,
 * same header, same store queue. A URL loaded both as a classic script and
 * as a module shares a slot, so the CALLER checks the tag of what load
 * returns (JS_IsModule) and compiles when the slot holds the other kind.
 * The gate mirrors `cacheable` in nsq_compile_script(): network scripts
 * big enough to matter. Load returns JS_UNDEFINED on any miss. */
JSValue nsq_jsbc_module_load(JSContext *jctx, const char *url,
				    const char *src, size_t len)
{
	if (url == NULL || len < NSK_JSBC_MIN_SRC ||
	    strncmp(url, "http", 4) != 0) {
		return JS_UNDEFINED;
	}
	return nsk_jsbc_load(jctx, url, src, len);
}

void nsq_jsbc_module_store(JSContext *jctx, const char *url,
				  const char *src, size_t len,
				  JSValueConst mod)
{
	if (url == NULL || len < NSK_JSBC_MIN_SRC ||
	    strncmp(url, "http", 4) != 0) {
		return;
	}
	nsk_jsbc_store(jctx, url, src, len, mod);
}

/* ------------------------------------------------------------------ */
/* the built-in bundles: bytecode kept in memory, not on disk           */
/*                                                                      */
/* js_newthread() compiles polyfill.js (450 KiB) and generics.js from   */
/* source for EVERY document -- and a document here means every frame,  */
/* not just every page. The disk cache above cannot serve them: it is   */
/* keyed on an http(s) URL and these have none, they are byte arrays    */
/* linked into the binary.                                              */
/*                                                                      */
/* So serialise the compiled form once per process and re-read it per   */
/* context. Bytecode is runtime-agnostic (that is what makes the disk   */
/* cache work at all), so one blob serves every tab.                    */
/*                                                                      */
/* Keyed on the SOURCE POINTER: both bundles are static arrays, so the  */
/* address is stable and unique for the life of the process. The length */
/* is checked too, so nothing can match on a recycled address.          */
/*                                                                      */
/* Stored WITHOUT function sources: quickjs keeps every function's text, */
/* nested ones again inside their parents -- 3.6 MB for polyfill.js,     */
/* +4.2 MB of heap per document vs 1.25 MB stripped. Nothing reads it:  */
/* toString() of these functions answers native anyway.                 */
/*                                                                      */
/* polyfill.js's sections (polyfill/<name>.js) are bundles too, one    */
/* entry each: ~100 files, so the table has room for more. A full table */
/* is not an error, but every bundle past it compiles per document.     */
/* ------------------------------------------------------------------ */

#define NSK_BCMEM_MAX 192

static struct nsk_bcmem_entry {
	const char *src;	/* identity only, never dereferenced */
	size_t len;
	uint8_t *bc;		/* plain malloc: outlives every runtime */
	size_t bc_len;
} nsk_bcmem[NSK_BCMEM_MAX];

/* exported interface documented in qjs_internal.h */
void nsq_bcmem_drop(void)
{
	int i;

	/* Plain malloc copies (see the struct), so this owes nothing to any
	 * runtime and can run at any moment. The next thread that wants one
	 * of these bundles compiles it again -- slower, but only once, and
	 * only if it is still wanted. */
	for (i = 0; i < NSK_BCMEM_MAX; i++) {
		free(nsk_bcmem[i].bc);
		nsk_bcmem[i].bc = NULL;
		nsk_bcmem[i].bc_len = 0;
		nsk_bcmem[i].src = NULL;
		nsk_bcmem[i].len = 0;
	}
}

/* Worth serialising? Only the bundles every thread pays for. Matching on
 * the filename rather than the size keeps a page script that happens to be
 * large out of a table with no eviction. */
static bool nsk_bcmem_wanted(const char *filename)
{
	if (filename == NULL) {
		return false;
	}
	return strcmp(filename, "polyfill.js") == 0 ||
	       strcmp(filename, "generics.js") == 0 ||
	       strncmp(filename, "polyfill/", 9) == 0;
}

static JSValue nsk_bcmem_load(JSContext *jctx, const char *src, size_t len)
{
	int i;

	for (i = 0; i < NSK_BCMEM_MAX; i++) {
		struct nsk_bcmem_entry *e = &nsk_bcmem[i];
		JSValue v;

		if (e->bc == NULL || e->src != src || e->len != len) {
			continue;
		}

		v = JS_ReadObject(jctx, e->bc, e->bc_len,
				  JS_READ_OBJ_BYTECODE);
		if (JS_IsException(v)) {
			/* Should not happen -- same process, same engine --
			 * but a bad read must fall back to the source rather
			 * than take the document down. */
			JS_FreeValue(jctx, JS_GetException(jctx));
			return JS_UNDEFINED;
		}
		return v;
	}

	return JS_UNDEFINED;
}

static void nsk_bcmem_store(JSContext *jctx, const char *filename,
			    const char *src, size_t len, JSValue fn)
{
	JSRuntime *rt = JS_GetRuntime(jctx);
	size_t bclen = 0;
	uint8_t *bc, *copy;
	int i;

	for (i = 0; i < NSK_BCMEM_MAX; i++) {
		if (nsk_bcmem[i].bc == NULL) {
			break;
		}
	}
	if (i == NSK_BCMEM_MAX) {
		return;		/* full: sized for the bundles, never fires */
	}

	bc = JS_WriteObject(jctx, &bclen, fn,
			    JS_WRITE_OBJ_BYTECODE | JS_WRITE_OBJ_STRIP_SOURCE);
	if (bc == NULL || bclen == 0) {
		JS_FreeValue(jctx, JS_GetException(jctx));
		return;
	}

	/* Take a plain copy and give the engine's block straight back. The
	 * entry has to outlive the runtime it was serialised in -- a later
	 * tab is a different runtime -- and js_malloc'd memory belongs to
	 * the runtime's allocator, so keeping the original would be a
	 * dangling read the moment this tab closes. */
	copy = malloc(bclen);
	if (copy != NULL) {
		memcpy(copy, bc, bclen);
	}
	js_free_rt(rt, bc);
	if (copy == NULL) {
		return;
	}

	nsk_bcmem[i].src = src;
	nsk_bcmem[i].len = len;
	nsk_bcmem[i].bc = copy;
	nsk_bcmem[i].bc_len = bclen;

	nsk_jsbc_log("mem", filename, (unsigned) (bclen >> 10));
}

/* The document an inline script belongs to, set by the HTML script runner
 * before it executes one (script.c). The bytecode cache is content-addressed,
 * so an inline script needs no URL of its own to be cached -- only an origin
 * for the entry's header and a key for the per-URL index, and both come from
 * the document. cnn.com's 2 MB inline bundle compiled for 3.7 s on every
 * load while every external script on the page came out of the cache. */
char nsk_jsbc_inline_origin[300];

/* The document URL an inline script is shown under (script.c sets it next
 * to the origin above). Firefox names an inline script after its document:
 * "@https://host/page:3:9" in a stack, the same in error.fileName. The name
 * the rest of this port keys on stays "?inline script?" -- the compile
 * in nsq_compile_script() only prefixes the URL with \x01, which quickjs.c
 * (nsk_display_filename) strips when a name is shown to page code, and
 * which keeps it from passing as a script URL anywhere it is parsed. */
char nsk_inline_doc_url[400];
/* ...and the document line its text starts on (html/script.c), so that
 * error.lineNumber and stack lines count from the top of the page as in
 * Firefox, not from the <script> tag. */
int nsk_inline_line = 1;


/* exported interface documented in qjs_internal.h */
JSValue nsq_compile_script(JSContext *ctx, const char *src, size_t len,
			   const char *filename)
{
	int eval_flags = JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY;
	JSValue fn;
	char *buf;
	char inline_url[400];
	char shown[sizeof(nsk_inline_doc_url) + 2];
	const char *cfile = filename != NULL ? filename : "<compile>";
	/* Cache only scripts big enough to matter: those fetched over the
	 * network (a file:// fixture recompiles in the noise), and inline
	 * ones on a network document, keyed by document plus length so two
	 * bundles on one page do not evict each other in the URL index. */
	bool cacheable = len >= NSK_JSBC_MIN_SRC && filename != NULL &&
			 strncmp(filename, "http", 4) == 0;
	const char *cache_url = filename;
	bool bcmem = nsk_bcmem_wanted(filename);

	if (!cacheable && len >= NSK_JSBC_MIN_SRC && filename != NULL &&
	    strcmp(filename, "?inline script?") == 0 &&
	    strncmp(nsk_jsbc_inline_origin, "http", 4) == 0) {
		snprintf(inline_url, sizeof(inline_url), "%s#inline-%u-L%d",
			 nsk_jsbc_inline_origin, (unsigned) len,
			 nsk_inline_line);
		cache_url = inline_url;
		cacheable = true;
	}

	if (bcmem) {
		fn = nsk_bcmem_load(ctx, src, len);
		if (!JS_IsUndefined(fn)) {
			return fn;
		}
	}
	if (cacheable) {
		fn = nsk_jsbc_load(ctx, cache_url, src, len);
		/* The slot may hold the MODULE compile of the same source
		 * (see nsq_jsbc_module_load): a module would be executed as
		 * a script. Recompile instead. */
		if (!JS_IsUndefined(fn) && JS_IsModule(fn)) {
			JS_FreeValue(ctx, fn);
			fn = JS_UNDEFINED;
		}
		if (!JS_IsUndefined(fn)) {
			return fn;
		}
	}

	/* JS_Eval reads input[len] as its end: the built-in bundles are
	 * xxd byte arrays with no terminator and page scripts are a pointer
	 * into a fetch buffer, so the compiler gets a terminated copy. */
	buf = malloc(len + 1);
	if (buf == NULL) {
		return JS_ThrowOutOfMemory(ctx);
	}
	memcpy(buf, src, len);
	buf[len] = '\0';

	if (filename != NULL && strcmp(filename, "?inline script?") == 0 &&
	    nsk_inline_doc_url[0] != '\0') {
		snprintf(shown, sizeof(shown), "\x01%s", nsk_inline_doc_url);
		cfile = shown;
	}
	if (cfile == shown && nsk_inline_line > 1) {
		JSEvalOptions eo = { JS_EVAL_OPTIONS_VERSION, eval_flags,
				     cfile, nsk_inline_line };

		fn = JS_Eval2(ctx, buf, len, &eo);
	} else {
		fn = JS_Eval(ctx, buf, len, cfile, eval_flags);
	}
	free(buf);
	if (JS_IsException(fn)) {
		return fn;
	}

	/* A fresh compile of a cacheable script goes to disc for next time,
	 * a built-in bundle to memory. */
	if (cacheable) {
		nsk_jsbc_store(ctx, cache_url, src, len, fn);
	}
	if (bcmem) {
		JSValue lean;

		nsk_bcmem_store(ctx, filename, src, len, fn);
		/* the first document too gets the copy without sources */
		lean = nsk_bcmem_load(ctx, src, len);
		if (!JS_IsUndefined(lean)) {
			JS_FreeValue(ctx, fn);
			fn = lean;
		}
	}
	return fn;
}

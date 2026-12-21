/*
 * Cycle-accurate zone profiler for the ColibriOS frontend.
 *
 * The port has no profiler of its own and the platform offers nothing usable:
 * the kernel clock is 1/100 s, which cannot resolve a single redraw, and there
 * is no sampling profiler to attach. So the hot paths are instrumented by hand
 * with RDTSC counters and the totals are dumped to the on-disk log on demand
 * (F12) and at exit.
 *
 * Zones are INCLUSIVE: NSK_PROF_REDRAW covers the plot zones nested inside it.
 * The dump prints the nesting so the numbers read correctly; keeping them
 * inclusive avoids a shadow stack in the hot path.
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

#ifndef NETSURF_KOLIBRIOS_PROF_H
#define NETSURF_KOLIBRIOS_PROF_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

enum nsk_prof_zone {
	/* Top level, measured around the main event loop. */
	NSK_PROF_SCHEDULE,	/* scheduler callbacks: fetch, decode, reflow */

	/* Inside NSK_PROF_SCHEDULE. */
	NSK_PROF_PARSE,		/* html_process_data: tokeniser + tree build */

	/*
	 * Inside NSK_PROF_PARSE -- what the parse is actually spending its
	 * time on. libdom fires a mutation event for every node the tree
	 * builder creates, and our default actions on those events do real
	 * work (style-cache invalidation, a scheduled re-box, an <img>/<link>
	 * fetch start). So "html parse" is only PARTLY hubbub: subtract these
	 * and the remainder is the tokeniser plus libdom's own tree building.
	 *
	 * They also fire outside the parse, from scripted DOM mutation; the
	 * call counts say which, since during a parse there is one insert per
	 * element and the document's element count is known.
	 */
	NSK_PROF_DOM_INSERT,	/* DOMNodeInserted default action */
	/*
	 * Inside NSK_PROF_DOM_INSERT. The insert action is the whole of the
	 * parse on some pages (board.kolibrios.org's viewtopic: 8.2 s of an
	 * 8.4 s parse, 6850 events), and the body reads as a handful of O(1)
	 * steps, so these carve it up to say which step that actually is.
	 * They cover the body end to end: whatever DOM_INSERT has over their
	 * sum is the prologue/epilogue -- dom_event_get_target() and the
	 * closing dom_node_unref(), i.e. libdom refcounting.
	 */
	NSK_PROF_INS_TARGET,	/* event target, node type, tag type */
	NSK_PROF_INS_TAGSW,	/* the per-tag switch (img/link/style/...) */
	/*
	 * Inside NSK_PROF_INS_TAGSW, one per case that does work. The switch
	 * came out at 7.3 s over 2454 element inserts, but only a couple of
	 * dozen of those are tags it handles at all -- so read the n column
	 * first: this is a few calls costing hundreds of ms each, not a
	 * per-element tax. Everything else falls to `default` and is free.
	 */
	NSK_PROF_INS_IMG,	/* html_process_inserted_img: speculative fetch */
	NSK_PROF_INS_LINK,	/* html_process_inserted_link */
	NSK_PROF_INS_STYLE,	/* html_css_process_style */
	NSK_PROF_INS_SCRIPT,	/* dom_SCRIPT_showed_up */
	NSK_PROF_INS_MISC,	/* base, meta, title */
	NSK_PROF_INS_TRACE,	/* the bounded INSERTED trace line */
	NSK_PROF_INS_PARENT,	/* parent lookup + the style-cache note */
	NSK_PROF_INS_REBOX,	/* html_kos_schedule_reconvert() */
	NSK_PROF_INS_JS,	/* the scripting hooks (nil with JS off) */
	NSK_PROF_INS_JS_NEW,	/* js_handle_new_element: the on* sweep */
	NSK_PROF_INS_JS_FILT,	/* js_element_may_react: the cheap rejection */
	NSK_PROF_INS_JS_CONN,	/* the CE reaction itself; n = elements kept */
	NSK_PROF_DOM_INSERTDOC,	/* DOMNodeInsertedIntoDocument default action */
	NSK_PROF_DOM_SUBMOD,	/* DOMSubtreeModified default action */
	NSK_PROF_DOM_ATTRMOD,	/* DOMAttrModified default action */
	NSK_PROF_STYLE_CACHE,	/* the style-cache invalidation those do */
	/*
	 * The debug log itself. Every nsk_log() line is a flushed FAT16 write
	 * whose cost grows with the file's size (see nsk_log_open()), and the
	 * bounded per-node traces put 400 of them inside the parse. A zone of
	 * its own so the measurement can be told apart from the thing being
	 * measured -- if this is large, re-read the numbers with F2 (logging
	 * off) before believing any of them.
	 */
	NSK_PROF_LOGIO,

	NSK_PROF_LAYOUT,	/* html_reformat: box tree + layout */
	/*
	 * WHICH TRIGGER asked for that layout. These wrap the content__reformat()
	 * call sites, so they CONTAIN the layout zone rather than nest inside it,
	 * and summed they should come to the layout zone's own time and n. Read
	 * the n column first: the layout zone says a page was laid out 82 times,
	 * these say who asked for the other 80. Each site has a different fix --
	 * a limiter that is not coalescing, a no-op reflow for an object that
	 * arrived at the size it was already given, or a script reading geometry
	 * between two style writes.
	 */
	NSK_PROF_RFL_OBJSIZE,	/* object reached READY at a new size (SVG) */
	NSK_PROF_RFL_LATE,	/* a reflow the limiter deferred, now running */
	NSK_PROF_RFL_INCR,	/* object DONE, incremental reflow (the default) */
	NSK_PROF_RFL_AUTOSZ,	/* object DONE, AUTO-sized replaced box */
	NSK_PROF_RFL_ALLDONE,	/* last outstanding object arrived: final layout */
	NSK_PROF_RFL_MUTATE,	/* after a DOM mutation rebuilt the box tree */
	NSK_PROF_RFL_WINDOW,	/* window opened or resized */
	NSK_PROF_RFL_OBJECT,	/* a child object, not the page (SVG re-render) */
	/* Count only, and the one to read against NSK_PROF_RFL_LATE: every time
	 * the limiter held a reflow back. Many holds collapsing into one late run
	 * is the limiter working; holds and late runs in step is it merely adding
	 * latency to the same number of layouts. */
	NSK_PROF_RFL_HELD,
	/* Count only: a reflow asked for from INSIDE a box conversion, and
	 * therefore deferred (html_reflow_held_by_conversion()). Running one
	 * there lays out a half-built, not-yet-normalised box tree, which is
	 * what "Bad flex item back type" was on brave.com. Non-zero means the
	 * window is real on this page; it should stay in step with the late
	 * runs above, not with the layouts. */
	NSK_PROF_RFL_INCONV,
	/* A DOM mutation (a script writing .style, className, textContent...)
	 * rebuilds the whole box tree from the document. The call count is the
	 * interesting half: one interaction that re-boxes ten times is a
	 * debounce failure, not a slow layout. */
	NSK_PROF_REBOX,		/* html_kos_reconvert: dom_to_box after a mutation */
	NSK_PROF_SELECT,	/* nscss_get_style: CSS selection, per element */
	/*
	 * Inside NSK_PROF_SELECT: which phase of one css_select_style() call
	 * the time went to, via libcss's css_prof_now/css_prof_note hooks
	 * (enum css_select_prof_phase; the mapping lives in
	 * nsk_css_prof_note()). They partition the libcss call; compose is
	 * the port's own work on top and has a zone of its own. A
	 * style-sharing hit exits after the share zone, so share n vs init n
	 * is the hit rate.
	 */
	NSK_PROF_SEL_INIT,	/* state init: parent, node bloom, scope walk */
	NSK_PROF_SEL_SHARE,	/* style-sharing candidate check */
	NSK_PROF_SEL_MATCH,	/* sheet loop: hash, chain match, cascade */
	NSK_PROF_SEL_CUSTOM,	/* custom-prop env finalise/intern */
	NSK_PROF_SEL_PENDING,	/* var() substitution + reparse + recascade */
	NSK_PROF_SEL_FIXUP,	/* unset/initial/revert fixup, all props */
	NSK_PROF_SEL_INTERN,	/* computed-style arena interning */
	NSK_PROF_SEL_FINISH,	/* node data write-back + state finalise */
	NSK_PROF_SEL_COMPOSE,	/* css_computed_style_compose, port side */
	/*
	 * Inside NSK_PROF_LAYOUT. These overlap rather than partition: a
	 * table lays its cells out through the block/inline path, so the
	 * table zone contains the line zone. Read them as "how much of the
	 * reflow passes through here", not as a breakdown that sums.
	 */
	NSK_PROF_LAY_MINMAX,	/* layout_minmax_block: intrinsic widths */
	NSK_PROF_LAY_LINE,	/* layout_line: inline line breaking */
	NSK_PROF_LAY_TABLE,	/* layout_table */
	NSK_PROF_LAY_FLEX,	/* layout_flex */
	/* Time the flex zone spends laying its ITEMS out, i.e. the recursive
	 * block/table/flex/grid layout under layout_flex_item(). Everything a
	 * flex container's descendants cost goes through there, so
	 * flex - flex items is the flex algorithm's own time. Without this
	 * split the flex zone reads as 63% on a page like redhat.com/en for
	 * the trivial reason that the whole box tree hangs off a flex root. */
	NSK_PROF_LAY_FLEXITEM,	/* layout_flex_item: descendants of a flex box */
	/* Same cycles as the flex zone; the useful field is n, which counts
	 * only OUTERMOST entries. Against the flex zone's n (every entry,
	 * nested included) it says whether 24088 flex layouts on
	 * redhat.com/en are one deep tree walked once or a handful of
	 * containers laid out over and over. */
	NSK_PROF_LAY_FLEXTOP,	/* layout_flex, outermost entries only */
	/* Counts only. The stretch pass relays an item out when align-self
	 * stretch changes its cross size; the skip counter is the times the
	 * size came out unchanged and the relayout was avoided. Their ratio
	 * says how much of the flex relayout multiplier that one branch was
	 * responsible for. */
	NSK_PROF_FLEX_STRETCH,		/* stretch relayouts actually run */
	NSK_PROF_FLEX_STRETCH_SKIP,	/* ... and ones skipped as no-ops */
	/* Counts only, one per layout_flex_item() call site. The item zone's n
	 * says how many subtree layouts the flex code asks for, but not which
	 * of the four asks for them -- and each site has a different escape:
	 * base and main are the algorithm proper, clamp and stretch are
	 * corrections that only some items need. Summed they must equal the
	 * item zone's n PLUS the memo hits, which answer a request without
	 * entering the zone. */
	NSK_PROF_FLEX_L_BASE,		/* sizing pass: find the item's base size */
	NSK_PROF_FLEX_L_CLAMP,		/* re-run after max-main clamped it */
	NSK_PROF_FLEX_L_MAIN,		/* placement pass: resolved main size */
	/* Items entered by the sizing pass, i.e. the denominator: layouts per
	 * item is the multiplier worth attacking. */
	NSK_PROF_FLEX_ITEMS,
	/* Count only: requests answered from the layout memo in
	 * layout_flex_item() -- identical inputs, subtree walk skipped. The
	 * multiplier the memo removed is (hits + item zone n) / item zone n. */
	NSK_PROF_FLEX_MEMO,
	/* Count only: flex or grid containers whose child list had to be put
	 * back in shape before layout could collect its items
	 * (layout_flex__repair_items()). Anything but zero means a box tree
	 * reached layout before box_normalise_flex() had visited it -- read it
	 * with NSK_PROF_RFL_INCONV, which is how that happens. */
	NSK_PROF_FLEX_REPAIR,
	/* Count only: items laid out through layout_flex__item_stray_box(), the
	 * last line of defence -- a box type a flex or grid item may not have,
	 * where upstream asserts. Should be zero: the repair above runs first
	 * and covers the case it can. */
	NSK_PROF_FLEX_STRAY,
	NSK_PROF_LAY_GRID,	/* layout_grid */
	/* Count only: grid_layout_item() requests answered from the shared
	 * subtree-layout memo (see NSK_PROF_FLEX_MEMO). */
	NSK_PROF_GRID_MEMO,
	NSK_PROF_LAY_ABS,	/* layout_position_absolute */
	NSK_PROF_CONVERT,	/* content_convert, i.e. image decode and friends */

	/* Inside NSK_PROF_CONVERT: which decoder. The call counts matter as
	 * much as the cycles -- the image cache re-runs these when it has
	 * discarded a bitmap, so n well above the number of images on the page
	 * means work is being repeated. */
	NSK_PROF_DEC_PNG,
	NSK_PROF_DEC_JPEG,
	NSK_PROF_DEC_WEBP,
	NSK_PROF_DEC_AVIF,
	NSK_PROF_DEC_GIF,
	NSK_PROF_CSS_CONVERT,	/* nscss_convert: stylesheet compile */
	NSK_PROF_CSS_PARSE,	/* nscss_process_css_data: tokenise + build */
	/* The document's own rebuild of each author sheet, which runs nested
	 * inside the convert of whichever sheet finished last. Splitting it
	 * out answers the only question that matters here: is the time in our
	 * text rewrites or in libcss parsing the result a second time? */
	NSK_PROF_CSS_REWRITE,	/* html_css_rewrite_sheet: the text passes */
	NSK_PROF_CSS_REBUILD,	/* nscss_create_sheet_from_data: reparse */

	/* The same content_convert time, split by content type, so the zone is
	 * fully attributed instead of leaving three quarters unexplained. */
	NSK_PROF_CONV_HTML,
	NSK_PROF_CONV_CSS,
	NSK_PROF_CONV_IMAGE,
	NSK_PROF_CONV_JS,
	NSK_PROF_CONV_OTHER,
	/*
	 * What a script's convert actually consiststed of. javascript_convert()
	 * itself is two broadcasts and nothing else; the cost is whatever the
	 * listeners do with them -- executing the script (the zone below) and,
	 * when it was the last thing the document waited for, finishing the
	 * whole page inside the same call: html_begin_conversion(), whose
	 * first act (dom_hubbub_parser_completed) flushes every byte of HTML
	 * the tokeniser held back while the script was outstanding. That is
	 * how "[by type] js" comes to dwarf every JSEXEC on the page.
	 *
	 * Both recurse into themselves via paused-parse round trips, so the
	 * _once pair guards them; both also run on script-free pages (called
	 * from html_convert), where they attribute the same cost under
	 * "[by type] html" instead. n counts every call.
	 */
	NSK_PROF_PARSE_FINISH,	/* dom_hubbub_parser_completed: deferred flush */
	NSK_PROF_BEGIN_CONV,	/* html_begin_conversion, CONTAINS the above */
	NSK_PROF_JS,		/* script execution */
	NSK_PROF_FETCH,		/* fetch_poll: sockets, TLS, http */

	/* Inside NSK_PROF_FETCH. */
	NSK_PROF_TLS_HS,	/* mbedtls_ssl_handshake */
	NSK_PROF_TLS_READ,	/* mbedtls_ssl_read: socket + record decrypt */
	/* The share of the above that returned WANT_READ, i.e. found the
	 * socket empty and did nothing but pay for the kernel round trip.
	 * Every poll ends its read loop this way (the loop breaks on
	 * WANT_READ), so with ~20 live connections a poll cannot cost less
	 * than ~20 empty recvs. This zone says whether that is the whole of
	 * the read cost or a footnote to the record decryption. */
	NSK_PROF_TLS_READ_IDLE,
	NSK_PROF_H2,		/* nghttp2 frame processing */
	NSK_PROF_GZIP,		/* content-encoding inflate */

	NSK_PROF_EVENT,		/* blocked waiting for input (idle, not cost) */
	NSK_PROF_REDRAW,	/* fbtk_redraw: widget repaint + page raster */

	/* Inside NSK_PROF_REDRAW. */
	NSK_PROF_PAGE,		/* browser_window_redraw for the page widget */
	NSK_PROF_PLOT_TEXT,	/* text plotter, including glyph rasterisation */
	NSK_PROF_PLOT_BITMAP,	/* image plotter, all paths */
	NSK_PROF_BITMAP_SCALE,	/* the resampling part of the image plotter */
	NSK_PROF_PLOT_FILL,	/* rectangle fills: backgrounds, borders, clear */
	NSK_PROF_PLOT_LINE,	/* line plotter (dotted/dashed borders go here) */
	NSK_PROF_PLOT_CLIP,	/* clip plotter: one per box that clips */
	NSK_PROF_PLOT_PATH,	/* vector paths: SVG, via the plutovg rasteriser */
	NSK_PROF_REDRAW_BORDER,	/* html_redraw_borders(): the border-drawing
				 * decisions, INCLUDING the plots they make */
	NSK_PROF_REDRAW_BOX,	/* html_redraw_box entries (n only: recursive,
				 * time is the page raster's) */
	NSK_PROF_REDRAW_SELF,	/* html_redraw_box's own work per box, children
				 * and text excluded (summed by hand) */
	NSK_PROF_REDRAW_TEXTBOX,/* html_redraw_text_box(), incl. its plots */
	NSK_PROF_BLIT,		/* f65 push of the framebuffer to the window */

	/* Text metrics, called from layout (not from redraw). */
	NSK_PROF_FONT_WIDTH,
	NSK_PROF_FONT_SPLIT,
	NSK_PROF_FONT_POS,
	NSK_PROF_GLYPH,		/* fb_getglyph, inside all four text zones */

	NSK_PROF_COUNT
};

/* Off until asked for: the clock read is a kernel call, and the per-glyph
 * zone is entered millions of times on a text-heavy page. */
extern int nsk_prof_enabled;

/* Nanoseconds, not cycles: see nsk_prof_now(). The array keeps its historic
 * name so the diff stays readable; every consumer treats the values as ns. */
extern uint64_t nsk_prof_cycles[NSK_PROF_COUNT];
extern uint32_t nsk_prof_calls[NSK_PROF_COUNT];

/* Kept for the F12 toggle's gate; always true now that the clock is the
 * kernel's (26.10), which every kernel this port runs on provides. */
extern int nsk_prof_have_tsc;

void nsk_prof_init(void);

/* Out-of-line pair for callers that cannot include this header (libnsfb). */
uint64_t nsk_prof_blit_begin(void);
void nsk_prof_blit_end(uint64_t t0);

/* Dump the counters to the log with \a tag as the heading, then zero them. */
void nsk_prof_dump(const char *tag);

/* libcss css_select_style() phase hooks: assigned to libcss's
 * css_prof_now/css_prof_note pointers (include/libcss/select.h) by
 * nscss_get_style() on first use. The now-hook reads the clock only while
 * the profiler is on, so a disabled profiler costs libcss one branch and
 * one call per phase boundary. */
uint64_t nsk_css_prof_now(void);

/* Ungated nanosecond clock for core code; see the definition. */
uint64_t nsk_clock_now(void);
void nsk_css_prof_note(int phase, uint64_t t0);

/* Monotonic wall clock: kernel function 26.10, nanoseconds since boot.
 * Chosen over RDTSC deliberately -- under QEMU/TCG the TSC ticks with the
 * HOST's wall clock even while this guest is descheduled, so a busy host
 * inflated whatever zone happened to be open (git.kolibrios.org once showed
 * "CSS 9.1s" that was really a host-side parallel build). 26.10 is the
 * kernel's own time base and needs no frequency calibration to print as ms. */
static inline uint64_t nsk_prof_now(void)
{
	uint32_t lo, hi;
	__asm__ __volatile__ ("int $0x40"
			      : "=a"(lo), "=d"(hi)
			      : "a"(26), "b"(10));
	return ((uint64_t) hi << 32) | lo;
}

/* Historic name; callers that predate the ns clock still use it. */
static inline uint64_t nsk_prof_tsc(void)
{
	return nsk_prof_now();
}

/* Self-armed zone profile: set by nsk_prof_auto_arm() from the JS engine
 * once one JS entry has run for a second (no caller arms it at present), cleared by
 * nsk_prof_auto_dump() at that entry's end, which prints the zones' deltas
 * since arming as ZONEAUTO lines. The zones then time themselves exactly as
 * under F12, into the same totals -- so an F12 dump taken later includes
 * the armed windows -- but nothing else keyed on nsk_prof_enabled (the
 * allocation counters, the redraw traces) changes state mid-run. */
extern int nsk_prof_auto;
void nsk_prof_auto_arm(void);
void nsk_prof_auto_dump(void (*emit)(const char *line));

static inline uint64_t nsk_prof_begin(void)
{
	return (nsk_prof_enabled | nsk_prof_auto) ? nsk_prof_tsc() : 0;
}

static inline void nsk_prof_end(enum nsk_prof_zone zone, uint64_t t0)
{
	/* t0 == 0 is a zone entered before the profile was armed (the
	 * self-arming one switches on INSIDE a JS entry, so every zone open
	 * around it -- javascript, schedule -- ends this way): charging
	 * `now - 0` credited it with the absolute clock, 561 s on a 2.8 s
	 * window. Count the call, skip the time. */
	if ((nsk_prof_enabled | nsk_prof_auto) && t0 != 0) {
		nsk_prof_cycles[zone] += nsk_prof_tsc() - t0;
		nsk_prof_calls[zone]++;
	}
}

/*
 * Re-entrant pair, for zones whose function recurses into itself. The plain
 * pair above just accumulates, so wrapping a recursive function with it
 * charges the same cycles once per stack level -- layout_block_context nests
 * as deep as the box tree, which would report several times the wall time.
 * Only the outermost span is timed; the call count still counts every call,
 * which is the half of the number worth having (how many lines, how many
 * tables).
 */
extern int nsk_prof_depth[NSK_PROF_COUNT];

static inline uint64_t nsk_prof_begin_once(enum nsk_prof_zone zone)
{
	uint64_t t0 = 0;

	if (nsk_prof_enabled | nsk_prof_auto) {
		if (nsk_prof_depth[zone] == 0)
			t0 = nsk_prof_tsc();
		nsk_prof_depth[zone]++;
	}
	return t0;
}

static inline void nsk_prof_end_once(enum nsk_prof_zone zone, uint64_t t0)
{
	if (nsk_prof_enabled | nsk_prof_auto) {
		/* Guard the decrement: the profiler can be switched on part
		 * way down a recursion, so an end may have no begin. */
		if (nsk_prof_depth[zone] > 0)
			nsk_prof_depth[zone]--;
		if (nsk_prof_depth[zone] == 0 && t0 != 0)
			nsk_prof_cycles[zone] += nsk_prof_tsc() - t0;
		nsk_prof_calls[zone]++;
	}
}

/* ------------------------------------------------------------------ *
 * Allocation counters (kolibri_alloc.c)
 *
 * ColibriOS allocates in whole 4 KiB pages, so "how many mallocs" is a first
 * class cost on this platform, not a footnote to the cycle count. The wrappers
 * keep a running total while the profiler is on; a zone that wants its own
 * share brackets itself with nsk_alloc_mark()/nsk_alloc_since() and adds the
 * delta to a per-zone accumulator.
 */
struct nsk_alloc_counters {
	uint32_t calls;		/* malloc + calloc + realloc */
	uint32_t frees;
	uint64_t bytes;		/* as asked for */
	uint64_t pages;		/* as the kernel rounds it: bytes -> 4 KiB */
};

/* KiB the program is holding RIGHT NOW: every chunk handed out and not yet
 * handed back, counted by the allocator itself (kolibri_dlmalloc.c,
 * NSK-LIVE) at chunk size.
 *
 * `mem=` on the REBOX line is the process footprint, and dlmalloc almost
 * never gives a segment back to the kernel ([[kolibrios-newlib-heap-ratchet]])
 * -- so a footprint that only climbs proves nothing on its own: it is equally
 * the signature of a leak and of a heap that fragments and re-grows. This is
 * the number that separates them. Unlike the counters above it is NOT gated
 * on the zone profiler: a leak has to be visible in an ordinary run. */

unsigned int nsk_live_kb(void);

extern struct nsk_alloc_counters nsk_alloc;

/* Allocations charged to a single zone, indexed by enum nsk_prof_zone. Only
 * the zones that bracket themselves are ever non-zero. */
extern struct nsk_alloc_counters nsk_alloc_zone[NSK_PROF_COUNT];

static inline struct nsk_alloc_counters nsk_alloc_mark(void)
{
	return nsk_alloc;
}

static inline void nsk_alloc_since(enum nsk_prof_zone zone,
		struct nsk_alloc_counters mark)
{
	if (nsk_prof_enabled) {
		nsk_alloc_zone[zone].calls += nsk_alloc.calls - mark.calls;
		nsk_alloc_zone[zone].frees += nsk_alloc.frees - mark.frees;
		nsk_alloc_zone[zone].bytes += nsk_alloc.bytes - mark.bytes;
		nsk_alloc_zone[zone].pages += nsk_alloc.pages - mark.pages;
	}
}

/**
 * Bump a zone's call count without timing anything.
 *
 * For zones that exist to answer "how often does this branch run", where the
 * cycles are meaningless but the ratio between two counters is the whole
 * point. Such a zone dumps as a bare n.
 */
static inline void nsk_prof_count(enum nsk_prof_zone zone)
{
	if (nsk_prof_enabled) {
		nsk_prof_calls[zone]++;
	}
}

/* ------------------------------------------------------------------ *
 * Per-load phase accounting
 *
 * The zone profiler above answers "where did the browser spend its cycles
 * since I pressed F12", which is a developer's question and costs enough that
 * it is off by default. The status bar wants a smaller, cheaper answer to a
 * user's question: this page took 4 seconds -- doing what?
 *
 * So a second, always-on set of counters runs over one load only, and unlike
 * the zones it PARTITIONS the time instead of nesting: entering a phase
 * charges everything since the last switch to whichever phase was current,
 * then makes the new one current. Leaving puts the old one back. That makes
 * the phases exclusive by construction, however deeply the call sites nest
 * (CSS selection inside layout, layout inside a script, ...), and the sum is
 * the wall time of the load. Anything not claimed by a phase -- idle waiting
 * on a socket, the scheduler, the core's own bookkeeping -- lands in the base
 * phase, Net, which is where a browser waiting on nothing in particular
 * genuinely is.
 * ------------------------------------------------------------------ */

enum nsk_load_phase {
	NSK_LOAD_NET,		/* base: fetch_poll, TLS, and idle waiting */
	NSK_LOAD_HTML,		/* tokeniser + tree construction */
	NSK_LOAD_CSS,		/* stylesheet parse/compile and selection */
	NSK_LOAD_LAYOUT,	/* box tree + reflow */
	NSK_LOAD_IMAGE,	/* image decode */
	NSK_LOAD_JS,		/* script execution */
	NSK_LOAD_DRAW,		/* repaint */
	NSK_LOAD_COUNT
};

extern int nsk_load_running;		/* a load is being measured */
extern int nsk_load_cur;		/* current phase */
extern uint64_t nsk_load_cycles[NSK_LOAD_COUNT];

/* Opportunistic-drain time by the load phase it interrupted (DRAINPH line):
 * a drain inside CSS selection is network work charged to CSS. */
extern uint64_t nsk_drain_phase_ns[NSK_LOAD_COUNT];

/* Turns of the main event loop, and the total wait schedule_run() asked for
 * across them. Bumped by framebuffer_run(); reported per load by NETIDLE
 * alongside the fetcher poll count. See the comment at the increment. */
extern unsigned int nsk_loop_turns;
extern unsigned int nsk_loop_wait_ms;
extern unsigned int nsk_loop_redraw_forced;

/* Wall-clock ms a turn spends in each of its three parts. See the comment at
 * the samples in framebuffer_run(). */
extern unsigned int nsk_loop_sched_ms;
extern unsigned int nsk_loop_evt_ms;
extern unsigned int nsk_loop_draw_ms;

/* Charge the time since the last switch to the current phase and make \a p
 * current. Out of line: the fast path is the two inline tests below. */
void nsk_load_switch(int p);

void nsk_load_begin(void);
void nsk_load_end(void);

/**
 * Render the last completed load as "Download 12s (1234 Kb), CSS 0.4s, ...".
 *
 * \return true iff a measured load is available and \a buf was filled.
 */
bool nsk_load_summary(char *buf, size_t len);

/* Wall time of the last completed load, in tenths of a second. */
unsigned int nsk_load_total_ds(void);

/**
 * Render a byte count the way the UI spells sizes: "842 KB", "12345 KB",
 * and below a kilobyte "%u B". Kilobytes throughout -- one unit is easier to
 * compare than a mix of KB and MB.
 */
void nsk_size_str(unsigned long long bytes, char *buf, size_t len);

/**
 * The same, in kilobytes and without the unit ("12 345"), for the places that
 * put two sizes next to each other: "772 / 1440 KB".
 */
void nsk_kb_str(unsigned long long bytes, char *buf, size_t len);

static inline int nsk_load_enter(enum nsk_load_phase p)
{
	int prev = nsk_load_cur;

	if (nsk_load_running && (int) p != prev)
		nsk_load_switch(p);
	return prev;
}

static inline void nsk_load_leave(int prev)
{
	if (nsk_load_running && prev != nsk_load_cur)
		nsk_load_switch(prev);
}

#endif /* NETSURF_KOLIBRIOS_PROF_H */

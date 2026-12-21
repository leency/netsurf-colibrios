/*
 * Copyright 2004 James Bursa <bursa@users.sourceforge.net>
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

/**
 * \file
 * Private data for text/html content.
 */

#ifndef NETSURF_HTML_PRIVATE_H
#define NETSURF_HTML_PRIVATE_H

#include <dom/bindings/hubbub/parser.h>

#include "netsurf/types.h"
#include "content/content_protected.h"
#include "content/handlers/css/utils.h"


struct gui_layout_table;
struct scrollbar_msg_data;
struct content_redraw_data;
struct selection;

typedef enum {
	HTML_DRAG_NONE,			/** No drag */
	HTML_DRAG_SELECTION,		/** Own; Text selection */
	HTML_DRAG_SCROLLBAR,		/** Not own; drag in scrollbar widget */
	HTML_DRAG_TEXTAREA_SELECTION,	/** Not own; drag in textarea widget */
	HTML_DRAG_TEXTAREA_SCROLLBAR,	/** Not own; drag in textarea widget */
	HTML_DRAG_CONTENT_SELECTION,	/** Not own; drag in child content */
	HTML_DRAG_CONTENT_SCROLL	/** Not own; drag in child content */
} html_drag_type;

/**
 * For drags we don't own
 */
union html_drag_owner {
	bool no_owner;
	struct box *content;
	struct scrollbar *scrollbar;
	struct box *textarea;
};

typedef enum {
	HTML_SELECTION_NONE,		/** No selection */
	HTML_SELECTION_TEXTAREA,	/** Selection in one of our textareas */
	HTML_SELECTION_SELF,		/** Selection in this html content */
	HTML_SELECTION_CONTENT		/** Selection in child content */
} html_selection_type;

/**
 * For getting at selections in this content or things in this content
 */
union html_selection_owner {
	bool none;
	struct box *textarea;
	struct box *content;
};

typedef enum {
	HTML_FOCUS_SELF,		/**< Focus is our own */
	HTML_FOCUS_CONTENT,		/**< Focus belongs to child content */
	HTML_FOCUS_TEXTAREA		/**< Focus belongs to textarea */
} html_focus_type;

/**
 * For directing input
 */
union html_focus_owner {
	bool self;
	struct box *textarea;
	struct box *content;
};

/**
 * Data specific to CONTENT_HTML.
 */
typedef struct html_content {
	struct content base;

	dom_hubbub_parser *parser; /**< Parser object handle */
	bool parse_completed; /**< Whether the parse has been completed */
	/** Inside dom_hubbub_parser_parse_chunk()/_completed() for this
	 * content. hubbub is not re-entrant, and a synchronous script can
	 * get us called again from underneath itself (getComputedStyle ->
	 * html_css_flush_pending_styles -> fetch_sync_poll delivers the rest
	 * of our own document). Feeding the tokeniser then, while it is
	 * parked in the script-data state on the very <script> being run,
	 * appends the remainder of the document to that script's text. */
	bool parse_in_progress;
	char *parse_deferred; /**< Source held back from a re-entrant feed */
	size_t parse_deferred_len;
	size_t parse_deferred_alloc;
	bool parse_complete_deferred; /**< A completion was asked for re-entrantly */
	bool conversion_begun; /**< Whether or not the conversion has begun */

	/** Document tree */
	dom_document *document;
	/** Quirkyness of document */
	dom_document_quirks_mode quirks;

	/** Encoding of source, NULL if unknown. */
	char *encoding;
	/** Source of encoding information. */
	dom_hubbub_encoding_source encoding_source;

	/** Base URL (may be a copy of content->url). */
	struct nsurl *base_url;
	/** Base target */
	char *base_target;

	/** Content has been aborted in the LOADING state */
	bool aborted;

	/** This document loaded a resource from a known anti-adblock
	 * circumvention vendor (html-load / error-report), which we blocked.
	 * Such vendors ship a matching OBFUSCATED INLINE bootstrap with no
	 * src -- unreachable by a domain block -- that detects the block and
	 * blanks the page. The flag scopes the inline-bootstrap neutraliser
	 * in script.c to pages that actually carry the SDK, so an obfuscated
	 * script on an innocent site is never touched. See
	 * nsk_defuse_adblocked_script(). */
	bool kos_saw_antiadblock;

	/** Whether a meta refresh has been handled */
	bool refresh;

	/** Whether a layout (reflow) is in progress */
	bool reflowing;

	/** Whether an initial layout has been done */
	bool had_initial_layout;

	/** Whether ANY layout has ever been done. had_initial_layout is
	 * cleared for the duration of every re-box (the half-built tree has
	 * no geometry), so it cannot distinguish "the initial conversion is
	 * still ahead and will pick this mutation up" from "a re-box is
	 * merely in flight". Gating mutation-driven re-box requests on the
	 * former dropped every mutation made while a re-box ran during page
	 * LOADING -- bbc.com's placeholder removals land exactly there, and
	 * the screen kept painting nodes React had removed. This flag is set
	 * by the first reformat and never cleared. */
	bool kos_ever_had_layout;

	/** A script measured an element before any layout existed.
	 *
	 * NetSurf lays out only after the conversion, so a script running at
	 * parse time -- an inline <script> in the middle of <body> -- measures
	 * a box tree that is not there yet and reads 0. A real browser lays
	 * out on demand and answers with a number. The page then keeps the 0
	 * forever, because nothing tells it to measure again: vetka publishes
	 * its header height as a custom property and sizes an absolutely
	 * positioned panel from it, so with 0 the panel covered the header and
	 * swallowed every click on the buttons drawn underneath it.
	 *
	 * Noted here and answered with a `resize` at the window once the first
	 * layout is real, which is the event such code already listens to. */
	bool kos_premature_measure;

	/** A first layout was run early, on a document still being parsed.
	 *
	 * The `resize` above is a consolation prize: it only helps code that
	 * listens for one. React's ordinary idiom does not --
	 *
	 *     useEffect(() => { const h = ref.current.offsetHeight;
	 *                       if (h > shown) setShown(h) })
	 *
	 * -- and once a 0 has been latched into state nothing measures again.
	 * airbnb's price dialog publishes exactly that as
	 * `--text-height: 0px`, which collapses the heading to its 0.25em
	 * min-height and drops the button on top of the text.
	 *
	 * So: the first geometry read that finds no box, on a document whose
	 * body already has content, lays the document out THEN, the way a
	 * real browser does on demand. \a select_ctx is built early for it
	 * and this flag says so, because html_finish_conversion() reads a
	 * non-NULL select_ctx as "already converted"; it rebuilds the
	 * context and runs the real conversion when the parse does finish.
	 *
	 * \a kos_provisional_tried is separate and one-shot: a document that
	 * cannot be laid out early (no window, no root, aborted) must not be
	 * asked again on every one of the thousands of reads that follow. */
	bool kos_provisional_layout;
	bool kos_provisional_tried;
	/** A long-running script's tick is finishing the FIRST dom_to_box()
	 * on this content right now (html_kos_ensure_layout). Re-entry guard
	 * only: the walk pumps the fetchers, and anything that comes back up
	 * asking for a layout must not start a second unwind of the same
	 * conversion context. */
	bool kos_finishing_conversion;
	/** \a kos_sheet_generation as of the last selection-context build
	 * (provisional or late-sheet rebuild). html_finish_conversion()
	 * adopts the provisional tree instead of rebuilding it when this
	 * still matches: the styles it carries were selected against the
	 * sheet set the document has now. */
	unsigned int kos_prov_sheet_gen;

	/** Re-box time this document has been made to spend by geometry reads
	 * that found no box at all, as a LEAKY BUCKET: it drains with the wall
	 * clock, so the cap below limits the rate rather than the lifetime.
	 *
	 * It was a lifetime total until the log said `spent=11940ms status=2`
	 * -- drained during the load, after which every such read on a page
	 * that stays open is answered with a zero for ever.
	 *
	 * See html_kos_flush_reconvert_nobox(). */
	unsigned int kos_nobox_force_ms;
	uint64_t kos_nobox_last_ms;

	/** Nodes a forced rebuild has already run for and STILL not boxed.
	 *
	 * The leaky bucket above limits the rate, not the repetition, and a
	 * page can ask about a node the rebuild will never box: ibm.com's
	 * Marketo form reads geometry on a `<form class="mktoForm">` that
	 * gets no box, so every read forced a full re-box (4.1-4.8s) that
	 * reported `built=0`, the bucket drained over exactly that long, and
	 * the next read forced again -- half the machine, for ever
	 * (2026-09-05).
	 *
	 * A completed rebuild that produced no box for a node is an ANSWER:
	 * the node is display:none, detached, or otherwise legitimately
	 * outside the flow. So the failures are counted per node and the
	 * forcing stops after KOS_NOBOX_FAILS_MAX of them. Nothing is hidden
	 * by that: the scheduled re-box still runs on its own clock, and a
	 * read whose node HAS a box never consults this at all -- so the most
	 * it can cost is one debounce of latency, where the alternative was a
	 * livelock.
	 *
	 * A ring rather than one slot, so two elements measured in turn
	 * cannot keep evicting each other's count. Refs are held, both
	 * because a freed node's address could be reused by one this must not
	 * silence, and to keep the comparison honest; released in
	 * html_destroy(). */
#define HTML_NOBOX_PROVEN_MAX 4
	struct dom_node *kos_nobox_proven[HTML_NOBOX_PROVEN_MAX];
	unsigned int kos_nobox_proven_fails[HTML_NOBOX_PROVEN_MAX];

	/** Which generation of the box tree is current.
	 *
	 * Bumped once per DOM->box conversion. Old generations are not freed
	 * -- they stay in \a bctx until the page closes -- so a pointer to a
	 * superseded box is readable but describes the page as it was several
	 * re-boxes ago. Anything that caches a box off a DOM node stamps the
	 * generation alongside it and throws the cache away when the stamp no
	 * longer matches; see the text-box registration in box_construct.c,
	 * which is what Range geometry measures characters through. */
	unsigned int kos_box_generation;

	/** Bumped every time a DOM mutation schedules a re-box. Only used
	 * to tell distinct mutations apart; see kos_flush_seen_mut. */
	unsigned int kos_mut_seq;

	/** Whether the window "load" event has been fired at the document.
	 * It is deferred until after the first layout so that scripts run
	 * from a load handler see real geometry (offsetWidth, clientHeight,
	 * getBoundingClientRect) instead of zeroes. */
	bool jsload_fired;

	/** How many times the load event has been put off waiting for an
	 * iframe to finish loading; bounds html_fire_load_cb()'s retry. */
	unsigned int jsload_iframe_waits;

	/** How many times the load event has been put off waiting for the
	 * content's own fetches (scripts, images, stylesheets) to go quiet;
	 * bounds html_fire_load_cb()'s retry so a hung fetch cannot cost the
	 * page its load event altogether. */
	unsigned int jsload_res_waits;

	/** Consecutive html_fire_load_cb() ticks that saw no active fetch.
	 * A script that has just finished (base.active momentarily zero) may
	 * synchronously insert the next fetch of its cascade, so quiet must
	 * hold for a few ticks before load is believed due. */
	unsigned int jsload_quiet_ticks;

	/** Whether DOMContentLoaded has been fired at the document.  The
	 * conversion entry point can be re-entered (a late async script
	 * completing runs it again), and the event must be delivered once. */
	bool jsdcl_fired;

	/** ColibriOS dynamic-DOM: monotonic ms of the last post-mutation
	 * DOM->box reconversion, to rate-limit re-boxing storms. */
	uint64_t kos_last_reconvert_ms;
	/** A debounced re-box is scheduled but has not run yet. */
	bool kos_reconvert_pending;

	/** Elements whose inline style changed the CASCADE in a way only a
	 * re-box can apply, and whose box therefore still carries the style
	 * from before the write.  getComputedStyle() on one of these must not
	 * answer off the box: the re-box is debounced, and its flush can be
	 * refused outright by the burst budget, so the write stays invisible
	 * to the script that made it for as long as the page keeps the budget
	 * drained.  linux.org's article masonry is the case -- it sets
	 * `grid-auto-rows: 0` on the container, reads it back a few
	 * milliseconds later to size each card's row span, got the pre-write
	 * `auto`, and computed `span NaN` for all eight cards, which piled
	 * them on top of each other.
	 *
	 * Pointers only, never dereferenced: a node that has been freed and
	 * its address reused merely earns one honest re-cascade.  Cleared by
	 * the re-box that applies the writes. */
#define HTML_STALE_STYLE_MAX 32
	struct dom_node *kos_stale_style[HTML_STALE_STYLE_MAX];
	unsigned int kos_stale_style_count;
	/** One-entry memo for the fresh cascade those reads get, so a script
	 * walking a dozen properties off one CSSStyleDeclaration pays for one
	 * selection rather than a dozen. */
	struct dom_node *kos_stale_style_node;
	struct css_select_results *kos_stale_style_results;

	/** A `scroll` event is scheduled but has not been delivered yet.
	 * The viewport moves in many small steps -- a wheel notch is several
	 * -- and each one would otherwise queue its own event; the listeners
	 * that matter (lazy loaders) only care that it moved. */
	bool kos_scroll_event_pending;

	/** Elements whose OWN scrollbox moved and still owe a `scroll` event.
	 * A scroll event at an element does not bubble, so the document-level
	 * one above never reaches a listener on an overflow container -- and
	 * every windowed list (react-window, react-virtualized) hangs its
	 * onScroll directly on that container. Coalesced per element and
	 * delivered from a timer, like the document one. */
#define HTML_SCROLL_TARGETS_MAX 8
	struct dom_node *kos_scroll_targets[HTML_SCROLL_TARGETS_MAX];
	unsigned int kos_scroll_target_count;

	/** Script has asked to hear about layout (Window::___nsLayoutNotify).
	 * ResizeObserver and paint timing need to know when boxes moved, and
	 * the only truthful moment is the tail of a reflow. Off unless asked:
	 * building and dispatching an event after every layout is a real cost
	 * on the vast majority of pages, which never observe anything. */
	bool kos_layout_notify;
	/** A `__nsreflow` event is scheduled but has not been delivered yet.
	 * A resize is several reflows and an observer only needs the last. */
	bool kos_layout_event_pending;

	/** Monotonic ms at which the first layout of this document finished,
	 * or 0 if none has. It is the first moment anything could have been
	 * painted, and paint timing on the performance timeline is built from
	 * it (Window::__nsFirstPaintAgo). */
	uint64_t kos_first_layout_ms;
	/** Monotonic ms of the mutation that started the pending debounce, so
	 * a stream of mutations cannot postpone the re-box indefinitely. */
	uint64_t kos_reconvert_since_ms;
	/** How long the last re-box actually took, in ms. A re-box rebuilds
	 * the whole box tree, so on a big document it costs far more than the
	 * fixed debounce -- and scheduling the next one 40ms after a 2s
	 * rebuild is what live-locks a page whose script mutates
	 * continuously. The debounce scales with this. */
	uint64_t kos_last_reconvert_cost_ms;
	/** Monotonic ms at which the in-flight re-box began, so its cost can
	 * be measured when it completes. */
	uint64_t kos_reconvert_started_ms;

	/** Cumulative cost of the geometry-flush re-boxes in the current
	 * burst, in ms. A script that mutates and then measures needs a
	 * synchronous re-box per read to see its own change -- zero wall-clock
	 * passes between the write and the read, so any time-based window
	 * answers every such read from stale layout. The burst budget lets a
	 * finite run of them through at full fidelity and only then starts
	 * answering stale; an animation loop drains it once and stays
	 * throttled, because the budget refills only after the flush requests
	 * go quiet (see html_kos_flush_reconvert_full()). */
	uint64_t kos_flush_burst_ms;
	/** Monotonic ms of the last rate-limited flush request (whether it
	 * was honoured or throttled), for the quiet-period refill above. */
	uint64_t kos_flush_req_ms;

	/** The uninterrupted JS run the counters below belong to; see
	 * nsk_js_run_seq. Zero means "no run recorded yet". */
	unsigned int kos_flush_run_seq;
	/** Geometry flushes this JS run has asked for, and the re-box time it
	 * has been granted past the burst budget.
	 *
	 * The burst budget refills only after the requests go quiet, which is
	 * right for an animation -- it asks once per frame, from a fresh JS
	 * run each time, and can afford to be answered from the last layout.
	 * It is wrong for a loop that mutates and re-measures INSIDE one run:
	 * that script cannot return to the event loop to let the scheduled
	 * re-box happen, so a stale answer is not a delay, it is a value it
	 * will never see change. cnn.com's header narrows its nav with
	 * `for (; left > max;) { hideOneMore(); left = measure(); }` and spun
	 * until the 120 s watchdog killed it. The request count separates the
	 * two shapes: one flush per run is a frame, dozens is a loop. */
	unsigned int kos_flush_run_reqs;
	uint64_t kos_flush_run_ms;
	/** When a run last crossed KOS_FLUSH_LOOP_REQS. While that is recent
	 * the loop exemption applies from a run's FIRST read: the count-based
	 * exemption alone answered the first four reads of every pass stale
	 * and the rest fresh, and cnn.com's header-fit pass then reached a
	 * different answer each time (see html_kos_flush_reconvert_full). */
	uint64_t kos_flush_loop_ms;
	/** The mutation the last counted request was for, so that one
	 * mutation measured twenty times counts once. A frame that
	 * writes style and then reads twenty elements back is one
	 * request; a loop that writes and re-reads is twenty. */
	unsigned int kos_flush_seen_mut;
	/** The last real key/button press (nsk_user_input_seq) seen by a
	 * flush, and the JS run that handles it: that run's reads are exempt
	 * from the burst budget. See html_kos_flush_reconvert_full(). */
	unsigned int kos_flush_input_seq;
	unsigned int kos_flush_press_run;

	/** Generation of the per-element style cache (box_construct.c). Any
	 * mutation that could change which selectors match somewhere other
	 * than the mutated element's own box bumps this, retiring every
	 * cached selection result at once. */
	uint32_t style_cache_generation;
	/** The in-flight stylesheet set (xor of handles + count) whose last
	 * synchronous completion attempt in html_css_flush_pending_styles()
	 * completed nothing: those sheets are crossing the network, and
	 * cranking the fetchers for them again on the next computed-style
	 * read is a busy-wait (Google Sheets' boot reads burned ~6s that
	 * way). Cleared implicitly: a sheet completing or a new one arriving
	 * changes the hash. */
	uint32_t kos_spin_failed_hash;

	/** A selection-context rebuild has been scheduled but has not run
	 * yet: a synchronous style flush must perform it itself. */
	bool kos_late_sheet_pending;
	/** A sheet-set change since the last selection-context rebuild that
	 * was NOT a provably append-only class-led edit: the rebuild's
	 * re-box must then be a full one. Cleared by the rebuild. */
	bool kos_sheet_unsafe_change;
	/** Subject keys of the sheets a late-sheet context rebuild found
	 * changed, so the unsafe path can invalidate only the elements that
	 * carry one of them. Allocated on demand; see nsk_sheet_delta in
	 * css.c. */
	struct nsk_sheet_delta *kos_sheet_delta;
	/** The subset of the above the changed sheets ADDED -- keys the
	 * outgoing sheet did not carry. The append-safe path invalidates on
	 * these alone, so a slot that grows six times over a mount wave does
	 * not re-select everything its classes reach six times over. */
	struct nsk_sheet_delta *kos_sheet_delta_new;
	/** Slots whose contribution to the selection context changed in
	 * the last rebuild, and whether EVERY one of them belongs to a
	 * shadow tree. A scoped sheet's rules cannot reach outside that
	 * tree, so the re-box the rebuild asks for can be noted on the
	 * hosts instead of being the document-wide one. More changed
	 * slots than fit clears kos_changed_all_scoped and the wide path
	 * is taken. */
#define KOS_CHANGED_SLOT_CAP 16
	unsigned int kos_changed_slot[KOS_CHANGED_SLOT_CAP];
	unsigned int kos_changed_slot_n;
	bool kos_changed_all_scoped;
	/** The DOCUMENT-scope slots among those, which are the ones that
	 * force the whole-document path. Diagnostic only. */
	unsigned int kos_changed_doc[KOS_CHANGED_SLOT_CAP];
	unsigned int kos_changed_doc_n;
	/** The element whose `style` attribute was just modified, if the very
	 * last mutation was exactly that. Borrowed and only ever compared by
	 * pointer: it tells the DOMSubtreeModified that follows a
	 * DOMAttrModified that it has already been accounted for. */
	struct dom_node *style_cache_attr_token;

	/* ---- re-box redraw band ------------------------------------- *
	 * What a re-box repaints used to be the whole document; on a page
	 * that mounts content below the fold as you scroll (weather.com's
	 * virtualized cards) that was a full viewport raster per tick for
	 * pixels that never changed. Instead, mutations accumulate the
	 * lowest y they can have disturbed, the conversion records which
	 * elements really re-selected, and the redraw after the reformat
	 * covers [min-y .. document bottom]. The frontend clips it to the
	 * viewport, so a band wholly below the fold paints nothing.
	 * Anything unbounded (sheet change, overflow, a mutation whose
	 * reach cannot be located) sets kos_dirty_all instead. */
#define NSK_KOS_FRESH_CAP 640
	/** Elements freshly selected during the current re-box conversion:
	 * the nodes whose boxes locate the band once layout has run. */
	struct dom_node *kos_fresh[NSK_KOS_FRESH_CAP];
	int kos_fresh_n;
	/** Lowest absolute y a mutation may have disturbed (old box tree
	 * coordinates), or INT_MAX. Fed by removals, text edits and
	 * attribute changes at mutation time, while their boxes exist. */
	int kos_dirty_min_y;
	/** Lowest edge a mutation may have disturbed, or INT_MIN. The
	 * document's own height is not an answer on its own: an out-of-flow
	 * overlay -- a modal dialog, a dropped-down menu -- paints far below
	 * a document that is only as tall as its (empty) body, and a band
	 * that stopped at the document bottom left it half drawn. YouTube's
	 * cookie dialog is 605px of content over a 99px document. */
	int kos_dirty_max_y;
	/** Give up and repaint everything. */
	bool kos_dirty_all;
	/** A re-box conversion is running: html_box_get_style() records
	 * cache misses into kos_fresh (initial loads must not). */
	bool kos_in_reconvert;
	/* ---- incremental re-box -------------------------------------- *
	 * Which elements a full re-box would actually be FOR. Mutation
	 * handlers note the affected element here; when a re-box comes due
	 * and every request since the last one carried a note, only these
	 * subtrees are reconverted and spliced (dom_to_box_subtree_sync)
	 * instead of rebuilding the whole document -- ~2s and 35k selects
	 * per mutation batch on bbc.com, which is what made its post-load
	 * lazy mounting sit at 100% CPU. Anything unaccounted (a sheet
	 * change, an overflow, any scheduler that does not know its node)
	 * sets kos_inc_all and the re-box is a full one, exactly as before.
	 *
	 * 256, not 16: once fragment insertions stopped vetoing every cycle
	 * (see html_kos_fragment_template()), youtube's search results
	 * overflowed 16 notes in 26 of 41 cycles and 64 in 15 of 42 --
	 * Polymer stamps each row as its own subtree and stamps attributes
	 * onto its leaves one by one -- and every overflow was a full re-box
	 * again. The resolution pass dedups targets by ancestry, so the
	 * rebuild never exceeds the full one; the note-time cost is pointer
	 * compares along one ancestor chain, and the resolution's pairwise
	 * ancestry dedup is a few ms at this size against the second a full
	 * rebuild costs. */
#define NSK_KOS_INC_CAP 256
	/** Dirty elements (refs held), deduped by ancestry. */
	struct dom_node *kos_inc[NSK_KOS_INC_CAP];
	int kos_inc_n;
	/** Fall back to a full rebuild. */
	bool kos_inc_all;
	/** The targets the LAST incremental re-box rebuilt (refs held). A
	 * CSS-in-JS mount wave lands as DOM inserts first and the sheet
	 * append a beat later; by the time the append's re-box comes due the
	 * insert notes have been consumed by the previous one -- but the new
	 * rules can only match the subtrees it just rebuilt, so these ARE
	 * the notes for the sheet wave. Cleared by any full re-box. */
	struct dom_node *kos_inc_recent[NSK_KOS_INC_CAP];
	int kos_inc_recent_n;
	/** Removals queued for the box-unlink splice (refs held). A removed
	 * child used to note its PARENT, and when the parent is <body> the
	 * "incremental" re-box is a whole-document reconvert -- Google
	 * Sheets removing its loading screen cost three 13-14s full-body
	 * rebuilds of ~3000 selections each. When the style invalidation
	 * convicted nobody (no positional/sibling fallout, no :empty flip,
	 * no :has in the sheets), removing the BOX SUBTREE in place is the
	 * whole honest job; these are the nodes whose boxes are due that.
	 * Consumed at the head of every incremental pass; a full rebuild
	 * makes them moot (the tree is discarded) and just drops the refs. */
	/** Inline <svg> elements whose `<use href="#id">` found no target
	 * when their icon was serialised (refs held).
	 *
	 * A sprite icon is `<svg><use href="#bars"></svg>`, and the symbols
	 * it names arrive in their own file: discuss.codemirror.net loads
	 * `svg-sprite/....js` and injects it into `<div id="svg-sprites">`,
	 * which on a cold DNS took 8.2 s -- long after the header was boxed.
	 * The serialisation that ran first produced a 212-byte <svg> with no
	 * shapes, and nothing ever asked again: the search and hamburger
	 * icons stayed blank for the life of the page.
	 *
	 * So remember who could not resolve, and re-box them when a symbol
	 * they might have wanted turns up. Bounded and dropped wholesale on
	 * the retry -- a second failure re-registers only if the second
	 * serialisation asks again.
	 *
	 * 64 was one icon set: a masthead plus a footer plus a sprite-driven
	 * product grid runs past it easily, and past the cap an icon is
	 * dropped for good with no trace. 256 pointers is 1 KB against the
	 * page's whole box tree, and a page that wants more than that says
	 * so now (SVGUSE cap). */
#define NSK_KOS_SVGUSE_CAP 256
	struct dom_node *kos_svg_use[NSK_KOS_SVGUSE_CAP];
	int kos_svg_use_n;
	/** Set by the serialiser for the icon being built right now; read
	 * and cleared by nsk_box_svg(), which owns the registration. */
	bool kos_svg_use_missed;

#define NSK_KOS_REMOVED_CAP 64
	struct dom_node *kos_removed[NSK_KOS_REMOVED_CAP];
	/** Non-NULL (a held ref): the removal could intersect a subject-side
	 * :has() argument, and this parent must pass a post-detach recheck
	 * before the splice counts as the whole answer; a failed recheck
	 * notes the parent for a restyle instead. */
	struct dom_node *kos_removed_parent[NSK_KOS_REMOVED_CAP];
	int kos_removed_n;
	/** REBOXLATE trace budget. Per CONTENT deliberately: the file-static
	 * budgets on REBOXWHY and friends are spent by whatever page loaded
	 * first in the process, so they say nothing about the page actually
	 * being debugged. Zeroed by the calloc that makes the content. */
	unsigned short kos_dbg_late_n;

	/** The band the deferred (post-task) redraw should use.
	 * kos_redraw_band_h == 0 means full extent. */
	int kos_redraw_band_y, kos_redraw_band_h;
	/** Document height going into the re-box's reformat: the band must
	 * reach the taller of the old and new heights. */
	int kos_reformat_oldh;
	/** Set beside the token when that attribute mutation PROVABLY needs
	 * no re-box: nothing renderable changed (the fresh selection came
	 * back identical, or the attribute is data- or aria- state that no
	 * selector references and no layout consumer reads). The paired
	 * DOMSubtreeModified then skips its schedule -- which is the gate
	 * that makes a scroll handler stamping state attributes cost nothing
	 * instead of a full re-box/reformat/repaint per tick. */
	bool style_cache_attr_quiet;
	/** Set beside the token when the mutation was an INSERTION, whose own
	 * handler has already noted the inserted node for the re-box and
	 * invalidated the style cache around it. The paired
	 * DOMSubtreeModified then skips only its own (redundant, and much
	 * wider) note on the PARENT -- it still invalidates and still runs
	 * the <style>/<textarea>/<input> updates, which the blanket quiet
	 * flag above swallowed along with everything else. */
	bool style_cache_attr_rebox_quiet;
	/** The node of the token above, when the mutation that left it was an
	 * ATTRIBUTE change (as opposed to a text edit or an insertion) that
	 * still owes a re-box. Compared by pointer, never dereferenced.
	 *
	 * Only <textarea>/<input> read it: the paired DOMSubtreeModified
	 * routes those to html_texty_element_update() and returns, so an
	 * attribute that changes the CONTROL'S OWN BOX -- `style.display`
	 * above all -- was applied to the widget's text and to nothing else.
	 * This says the re-box is owed anyway, while a `.value` write (which
	 * arrives with no attribute token) still rebuilds nothing. */
	struct dom_node *style_cache_attr_from_attr;
	/** Rule feature set: class/id/attribute names the active sheets'
	 * selectors reference (style_features.c). NULL means unknown, which
	 * every query answers conservatively. */
	struct nsk_style_features *style_features;
	/** @font-face state: what the sheets declare, what the page has
	 * asked for, and what has been downloaded and handed to the font
	 * system (webfont.c). NULL until the first declaration is seen, which
	 * is the test every hot path uses to cost nothing on a page with no
	 * web fonts. */
	struct html_webfonts *webfonts;
	/** The re-box currently running was forced by a script reading
	 * geometry, so it must not repaint: the script is mid-task and the
	 * tree it is looking at is an intermediate state. */
	bool kos_sync_reconvert;
	/** A repaint owed to such a re-box, to be issued once the script has
	 * returned to the event loop. */
	bool kos_redraw_deferred;
	/** One or more objects finished while parked in the re-box pool and
	 * owe a load/error event to the element that has just re-claimed
	 * them. Replayed from the scheduler, not from the conversion. */
	bool kos_object_loads_deferred;

	/** ColibriOS dynamic-DOM: objects (images) detached from the previous
	 * box generation during a re-box. html_fetch_object() reuses a loaded
	 * entry from here (matching URL) instead of re-fetching, so a class or
	 * style toggle doesn't reload/flicker every image. Leftovers are freed
	 * once the reconversion completes. */
	struct content_html_object *kos_object_pool;

	/** Whether scripts are enabled for this content */
	bool enable_scripting;

	/* Title element node */
	dom_node *title;

	/** A talloc context for the render box tree -- the CURRENT
	 * generation of it.
	 *
	 * Every full re-box builds a whole new tree, and the superseded one
	 * used to stay allocated until the page closed: one generation per
	 * mutation storm. meta.com, 2026-09-09: 311 full re-boxes and 170 MB
	 * more live memory at the end than at the start, ~570 KB a
	 * generation, most of it the computed styles each box references.
	 *
	 * So a generation is a talloc context of its own under ::bctx_root,
	 * and this field names the one being built into -- which is what
	 * every existing `content->bctx` allocation wants, box text and
	 * attributes and the anonymous boxes box_normalise() splices in
	 * included. Freeing the superseded generation is then one
	 * talloc_free() at the moment the new tree is installed.
	 *
	 * What makes that safe is box_talloc_destructor(): it retires the
	 * node -> box mapping that names the dying box (and only that one),
	 * releases the styles, the scrollbars, the gadget and the rasters.
	 */
	int *bctx;
	/** Parent of every box generation, and home of the few things that
	 * must outlive one: the text registrations, which hang off DOM nodes
	 * and carry a generation number precisely because the box they name
	 * can be several trees out of date. Freed once, with the content. */
	int *bctx_root;
	/** A context pointer for the box conversion, NULL if no conversion
	 * is in progress.
	 */
	void *box_conversion_context;
	/** Detached subtrees waiting to be freed.
	 *
	 * An incremental re-box splices a new subtree in and takes the old
	 * one out; the old one used to stay allocated until the page closed.
	 * It is freed at the start of a later re-box instead of on the spot,
	 * because an incremental re-box can run inside html_redraw()'s
	 * pre-paint flush. Threaded through box::next. */
	struct box *kos_dead_boxes;
	/** Box tree, or NULL. */
	struct box *layout;
	/** Document background colour. */
	colour background_colour;

	/** Font callback table */
	const struct gui_layout_table *font_func;

	/** Number of entries in scripts */
	unsigned int scripts_count;
	/** Scripts */
	struct html_script *scripts;
	/** javascript thread in use */
	struct jsthread *jsthread;
	/** The document's current script element, or NULL.
	 *
	 * Set while a classic script element is being executed and restored
	 * afterwards, per "execute the script element"; NULL at every other
	 * time, module scripts and event handlers included.  Read by
	 * document.currentScript.  Borrowed: the matching html_script entry
	 * holds the reference, and outlives every execution of it.
	 */
	struct dom_node *current_script;

	/** Number of entries in modules */
	unsigned int modules_count;
	/** ES modules fetched for this document, entry points and imports
	 * alike.  Holds the handles open so the JS module loader can read a
	 * source back out synchronously at link time. */
	struct html_module *modules;
	/** Module fetches still outstanding.  Module scripts wait for this to
	 * reach zero: their import graph has to be complete before the engine
	 * starts linking it. */
	unsigned int modules_pending;
	/** Dynamic imports parked until modules_pending reaches zero. */
	struct html_module_waiter *module_waiters;
	/** `<script type="importmap">`'s `imports`, in source order. */
	struct html_import_map_entry *import_map;
	/** Number of entries in import_map. */
	unsigned int import_map_count;
	/** One map per document: a second `<script type="importmap">` is
	 * ignored, which is what the spec says to do. */
	bool import_map_seen;

	/** Number of entries in stylesheet_content. */
	unsigned int stylesheet_count;
	/** How many of those a script added after the parse finished.
	 *
	 * Capped separately and much lower: a document that ships two hundred
	 * <style> blocks in its markup is doing something ordinary, whereas a
	 * CSS-in-JS runtime appending one <style> per rule is the failure mode
	 * the cap exists for, and it only ever does that from script. */
	unsigned int script_stylesheet_count;
	/** Stylesheets. Each may be NULL. */
	struct html_stylesheet *stylesheets;
	/** Conditions the custom-property scan of \a stylesheets was last run
	 * under. The per-slot cp_collected marks are only meaningful while
	 * these hold; see html_css_new_selection_context(). */
	int kos_cp_scan_vw;
	int kos_cp_scan_vh;
	bool kos_cp_scan_script;
	unsigned int kos_cp_scan_gen;
	/** Colour scheme the document declared on its root at the last
	 * palette scan (html_css_document_scheme: 0 none, 1 light, 2 dark).
	 * A change restarts the map, every scan and every compiled sheet. */
	int kos_cp_doc_scheme;
	/** Tree scope of the sheet whose rewrite is in progress, so that an
	 * @import'ed child is rewritten as part of the same tree. 0 is the
	 * document, which is what a `:host` rule must never address. */
	uint32_t css_rewrite_scope;
	/** Number of entries in rebuilt_imports. */
	unsigned int rebuilt_import_count;
	/** @import'ed sheets rebuilt with the author rewrites applied. */
	struct html_rebuilt_import *rebuilt_imports;
	/** Number of entries in retired_sheets. */
	unsigned int retired_sheet_count;
	/** Resolved sheets a slot has given up while \a select_ctx still
	 * referenced them. libcss keeps the bare pointer, so releasing one
	 * here would leave selection walking a destroyed sheet; they are
	 * released once the context has been rebuilt without them. */
	struct css_stylesheet **retired_sheets;
	/** Number of entries in retired_handles. */
	unsigned int retired_handle_count;
	/** Sheet content handles a slot has replaced while \a select_ctx
	 * still referenced the content's own sheet. */
	struct hlcache_handle **retired_handles;
	/**< Style selection context */
	css_select_ctx *select_ctx;
	/** Provisional selection context, for a computed-style read that
	 * arrives before \a select_ctx exists.
	 *
	 * The real one is not built until every stylesheet has been fetched,
	 * which is long after an inline script can ask; and it cannot be
	 * built early into \a select_ctx, because html_finish_conversion()
	 * reads a non-NULL select_ctx as "already converted" and would skip
	 * building the box tree.  Discarded as soon as the real context
	 * exists. */
	css_select_ctx *kos_probe_select_ctx;
	/** TEMPORARY (parse-time cascade survey, 2026-08-26): how often a real
	 * page reads computed style or geometry while the document is still
	 * parsing, and how often the cascade it was answered from was EMPTY --
	 * on a fast page every stylesheet, the UA sheet included, can still be
	 * in flight for the whole parse, so the provisional context above is
	 * built with nothing in it. Dumped once per page as PARSECSS. */
	unsigned int kos_pt_style_reads;
	unsigned int kos_pt_style_empty;
	unsigned int kos_pt_var_reads;
	unsigned int kos_pt_var_empty;
	unsigned int kos_pt_geo_reads;
	unsigned int kos_pt_geo_synth;
	/** Sheets that went into the last selection context built for this
	 * content, provisional or real. */
	unsigned int kos_selctx_built;
	/** Value of \a kos_sheet_generation when \a kos_probe_select_ctx was
	 * built, so a sheet arriving mid-parse rebuilds it rather than being
	 * missed. */
	unsigned int kos_probe_sheet_gen;
	/** Whether the UA sheet was DONE when \a kos_probe_select_ctx was
	 * built. Its completion before conversion moves no generation, and a
	 * provisional cascade without default.css puts every block element
	 * at display:inline. */
	bool kos_probe_had_base;
	/** Bumped by every change to the sheet SET: one arriving, one
	 * removed, one recompiled in place after a CSSOM edit, one enabled or
	 * disabled.
	 *
	 * This used to be a sheet COUNT, and the three changes that keep the
	 * count still were exactly the three that a script makes: toggling
	 * sheet.disabled, and editing a rule (which recompiles the slot in
	 * place). The provisional context went on answering from the sheet it
	 * had -- and after a recompile that sheet has been retired, so the
	 * stale context is not merely out of date, it is holding a pointer to
	 * a sheet nobody owns. */
	unsigned int kos_sheet_generation;
	/**< Style selection media specification */
	css_media media;
	/** CSS length conversion context for document. */
	css_unit_ctx unit_len_ctx;
	/**
	 * Viewport height in device px, as passed to the last
	 * layout_document(). The containing block of a `position: fixed` box
	 * is the viewport, and the root box -- which layout uses as that
	 * containing block -- is as tall as the whole document by then.
	 */
	int layout_viewport_height;
	/**
	 * Where the viewport was scrolled to at the last paint, in target px,
	 * and the scale that paint ran at.
	 *
	 * Layout leaves a `position: fixed` box at the document origin (plus
	 * its insets); paint and hit testing add this back so it lands on the
	 * viewport instead. See html_redraw_stacked_ent() and html_hit_box().
	 */
	int fixed_ox;
	int fixed_oy;
	float fixed_scale;
	/**
	 * The whole rect that paint was asked for, before any ancestor's
	 * overflow narrowed it.
	 *
	 * A `position: fixed` box takes the VIEWPORT as its containing
	 * block, so no ancestor's overflow is in its clip chain and none of
	 * them may clip it -- but it is painted from the stacking pass of
	 * some enclosing box, whose clip is already narrowed by then. This is
	 * what html_redraw_stacked_ent() puts back for such a box.
	 */
	struct rect fixed_clip;
	/**
	 * Does the last layout hold any `position: fixed` box? The front end
	 * asks, because such a page cannot be scrolled by blitting the old
	 * pixels: the fixed boxes must not move with them.
	 */
	bool has_fixed_boxes;
	/**
	 * Census from the same layout pass, for redraw.c's stacking gates:
	 * every `position: fixed` box (zero-area ones included, unlike
	 * has_fixed_boxes -- a collapsed portal wrapper still paints its
	 * overflowing subtree) and every out-of-flow box with an
	 * author-written negative z-index. Both are zero on most pages, and
	 * the stacking passes skip whole tree walks on that.
	 */
	int nsk_nfixed;
	int nsk_nnegz;
	/** This document holds llcache's disc writeout until it has loaded. */
	bool nsk_persist_hold;
	/**< Universal selector */
	lwc_string *universal;

	/** Number of entries in object_list. */
	unsigned int num_objects;
	/** List of objects. */
	struct content_html_object *object_list;
	/** Forms, in reverse order to document. */
	struct form *forms;
	/** Controls whose element is not inside any <form>.
	 *
	 * They belong to no form's control list, so without a home of their own
	 * html_forms_get_control_for_node() could never find them again and
	 * built a fresh control (and a fresh textarea widget) on every re-box.
	 * Linked through the same prev/next fields a form's list uses.
	 */
	struct form_control *formless_controls;
	/** Hash table of imagemaps. */
	struct imagemap **imagemaps;

	/** Pending deferred `transitionend` dispatches (dom_event.c). */
	struct nsk_transition_pending *transition_pending;

	/** Browser window containing this document, or NULL if not open. */
	struct browser_window *bw;

	/** HANDLE of the window this document is loading INTO, noted at
	 * CONTENT_MSG_LOADING -- long before \a bw, which html_open() sets at
	 * READY.
	 *
	 * Only html_kos_owner_window() reads it, for the one lookup that
	 * cannot wait: an <iframe> a script creates during the parse needs
	 * browser_window_sync_iframes(), which takes the parent's window.
	 * Never a substitute for \a bw, which still means "on display".
	 *
	 * A HANDLE (browser_window_get_id()) rather than a pointer, because
	 * the window does NOT reliably outlive the content. html_close()
	 * clears this field -- but a content that never opened is closed by
	 * nobody, and browser_window_destroy_internal() merely aborts and
	 * releases ::loading_content. Such a content can outlive its window
	 * in the cache, and the next contentWindow read on one of its
	 * <iframe>s then handed browser_window_sync_iframes() a freed window:
	 * content_get_type(bw->current_content) on garbage, which is
	 * nike.com's page fault inside hlcache_handle_get_content
	 * (eax=esi=6a130000, 2026-09-07). browser_window_from_id() answers
	 * NULL once the window is gone, and ids are never reused. */
	uint32_t kos_owner_bw_id;

	/** Frameset information */
	struct content_html_frames *frameset;

	/** Inline frame information */
	struct content_html_iframe *iframe;

	/** Content of type CONTENT_HTML containing this, or NULL if not an
	 * object within a page. */
	struct html_content *page;

	/** Current drag type */
	html_drag_type drag_type;
	/** Widget capturing all mouse events */
	union html_drag_owner drag_owner;

	/** Current selection state */
	html_selection_type selection_type;
	/** Current selection owner */
	union html_selection_owner selection_owner;

	/** Current input focus target type */
	html_focus_type focus_type;
	/** Current input focus target */
	union html_focus_owner focus_owner;

	/**
	 * The ELEMENT the core's caret is in, or NULL. Holds a reference.
	 *
	 * \a focus_owner is a raw box pointer, and a box does not survive a
	 * re-box: the tree is rebuilt from the DOM and the old boxes are
	 * unlinked (and their form controls retired) while this still names
	 * one of them. The re-box is not a rare event either -- it can happen
	 * inside the very keystroke that is about to use the focus, because
	 * dispatching keydown runs the page's listeners and any geometry read
	 * they make flushes a pending rebuild synchronously.
	 * support.google.com died exactly there (2026-08-30): typing the
	 * first character into the search box faulted in textarea_keypress()
	 * on a `ta` read out of a retired control.
	 *
	 * The element, unlike its box, is stable across a re-box, so the
	 * focus is anchored to it and the box is looked back up through
	 * box_for_node() at each use; see html_focused_textarea_box().
	 */
	struct dom_node *focus_node;

	/**
	 * Element focused by script rather than by the user.
	 *
	 * The core only models focus for things it can put a caret in, so a
	 * button, a link or a `tabindex` div has nowhere to be recorded --
	 * yet `element.focus()` on one of those must still be visible to
	 * `document.activeElement` and must still have fired focus/blur.
	 * This is that slot: a counted reference, cleared whenever the core's
	 * own focus moves (a real click always wins over a stale script one).
	 */
	struct dom_node *script_focus;

	/** HTML content's own text selection object */
	struct selection *sel;

	/**
	 * Where the caret is inside a contenteditable region: the DOM node it
	 * sits in (a counted reference) and the offset within that node's
	 * text. NULL when there is no caret.
	 *
	 * A DOM position rather than a byte offset into the selection's
	 * textual representation, which is what this was at first and what
	 * cost two rounds of debugging. box->byte_offset is written only by
	 * selection_label_subtree() and every re-box renumbers the tree from
	 * scratch -- and the editor that owns the region re-renders on every
	 * keystroke, so an index recorded by the click named nothing by the
	 * time the page asked for it. window.getSelection() answered with a
	 * null anchorNode, Lexical kept its own stale selection, and every
	 * character went to the end of the document.
	 *
	 * The node survives all of that: layout is rebuilt from the DOM, not
	 * the other way round. Reported straight to scripts by
	 * Window::__nsSelectionInfo() with no index in the path at all.
	 */
	struct dom_node *caret_node;
	/** Offset within caret_node. */
	size_t caret_offset;

	/**
	 * Where that caret is on screen, in document coordinates, and how
	 * tall. Only meaningful while caret_node is set.
	 *
	 * Recomputed from the DOM position whenever the caret is placed, so a
	 * re-box that moves the text moves the drawn caret with it.
	 */
	int caret_x;
	int caret_y;
	int caret_h;

	/**
	 * Open core-handled form SELECT menu, or NULL if none
	 *  currently open.
	 */
	struct form_control *visible_select_menu;

	/** Node the pointer was over when mouse events were last dispatched,
	 * so that mouseover/mouseout can be paired. Holds a reference. */
	struct dom_node *mouse_over_node;

	/** A mousedown handler called preventDefault(), which cancels the
	 * text selection or page drag the press would otherwise have
	 * started -- that is what lets a script run a drag of its own. */
	bool mouse_default_prevented;

	/** Buttons a script-owned drag is holding, as a MouseEvent.buttons
	 * mask, or 0 when no such drag is in progress. The front end reports
	 * the release that ends a drag as a bare move, never as a CLICK, so
	 * the DOM pointerup/mouseup pair is synthesized when the held
	 * buttons vanish from the move stream. */
	unsigned short drag_buttons;

	/** Element that called setPointerCapture(), or NULL. Holds a
	 * reference. While set, every pointer event is retargeted here
	 * regardless of what the pointer is actually over -- which is the
	 * entire reason a drag handle works once the pointer leaves it. */
	struct dom_node *pointer_capture_node;

	/** setPointerCapture() takes effect at the next pointer event, not
	 * immediately, so the gotpointercapture notification is deferred to
	 * the same point. */
	bool pointer_capture_pending;

	/** Element of the button currently held down, or NULL. Holds a
	 * reference. The node rather than the box, so a re-box between the
	 * press and the release cannot leave a dangling pointer; redraw
	 * looks the box back up through box_for_node(). :active is not
	 * implemented -- there is no restyle on a press -- so the pressed
	 * look is painted from this rather than cascaded. */
	struct dom_node *pressed_node;

	/** Element of the button the pointer is over, or NULL. Holds a
	 * reference; same reasoning as pressed_node above. */
	struct dom_node *hovered_node;

	/** DOM event target of the mousedown that began the gesture in
	 * progress, or NULL. Holds a reference.
	 *
	 * A `click` is not dispatched at whatever the pointer happens to be
	 * over when the button comes back up: its target is the nearest
	 * inclusive ancestor of BOTH the press and the release (UI Events 3,
	 * "click"). Kept as a node rather than a box because the press
	 * handler is free to rebuild the page underneath. */
	struct dom_node *mousedown_node;

	/** Innermost element under the pointer, or NULL: the element `:hover`
	 * matches, along with all of its ancestors (CSS 2.1 5.11.3). Holds a
	 * reference. Distinct from mouse_over_node, which is the DOM event
	 * target and therefore follows pointer capture -- :hover must not.
	 * Updated on every mouse action, whether or not the page runs
	 * scripts. */
	struct dom_node *hover_node;

#define HTML_POPOVER_STACK_MAX 8
	/** The showing popovers, outermost first -- HTML's top layer, as
	 * much of it as this engine keeps. Each holds a reference and
	 * carries the `__ns_key_popover_open` user data that answers
	 * `:popover-open`. Bounded because the stack only ever nests as
	 * deep as a menu inside a menu; a show that would overflow it
	 * closes the oldest entry instead of growing. */
	struct dom_node *popover_stack[HTML_POPOVER_STACK_MAX];
	unsigned int popover_count;

} html_content;

/**
 * Render padding and margin box outlines in html_redraw().
 */
extern bool html_redraw_debug;


/* in html/html.c */

/**
 * redraw a box
 *
 * \param htmlc HTML content
 * \param box The box to redraw.
 */
void html__redraw_a_box(html_content *htmlc, struct box *box);


/**
 * The iframe descriptor for an <iframe> element, or NULL if it has none.
 *
 * \param htmlc HTML content owning the descriptor list
 * \param node  The <iframe> element
 */
struct content_html_iframe *html_iframe_for_node(html_content *htmlc,
						 struct dom_node *node);

/**
 * Give an <iframe> element a browsing context, now that it is in a document.
 *
 * Idempotent: an element that already has a descriptor only has its
 * attributes re-read, which is what makes it safe to call for every
 * insertion event a node collects (it may be moved, or inserted as part of a
 * subtree that is itself walked).
 *
 * A descriptor is deliberately made for frames that will never be painted --
 * `display: none`, no src at all -- because the browsing context, and the JS
 * context in it, is a property of the element being in the document.
 *
 * \param htmlc HTML content the element belongs to
 * \param node  The <iframe> element
 */
void html_iframe_element_inserted(html_content *htmlc, struct dom_node *node);

/**
 * Whether a node currently hangs off the document.
 *
 * An element inside a detached fragment is neither connected nor
 * disconnected; Node.isConnected is not available at this level, so the
 * ancestor chain is walked.
 *
 * \param node  The node to test
 * \return true iff the node's ancestor chain reaches the Document
 */
bool dom_node_in_document(struct dom_node *node);

/**
 * Re-read an iframe element's attributes after one of them was written.
 *
 * A changed src navigates the existing child window rather than replacing it,
 * which is what keeps the frame's history and its JS context alive.
 *
 * \param htmlc HTML content the element belongs to
 * \param node  The <iframe> element
 */
void html_iframe_src_changed(html_content *htmlc, struct dom_node *node);

/**
 * Forget which boxes the iframe descriptors were painting.
 *
 * Called at the start of a box-tree conversion, when the boxes the
 * descriptors point at are about to be freed. The descriptors themselves
 * survive: they belong to the elements.
 *
 * \param htmlc HTML content owning the descriptor list
 */
void html_iframes_unlink_boxes(html_content *htmlc);


/**
 * Forget one box, for whichever iframe descriptor was pointing at it.
 *
 * For a box that is being abandoned rather than laid out, so that the
 * descriptor does not keep handing out its geometry -- which, never having
 * been through layout, is still box_create()'s UNKNOWN_WIDTH placeholder.
 *
 * \param htmlc HTML content owning the descriptor list
 * \param box   The box being dropped
 */
void html_iframe_unlink_box(html_content *htmlc, struct box *box);

/**
 * Sever every object -> box link that points into \a subtree.
 *
 * Called wherever a box tree stops being reachable and is about to be
 * freed: an object that still names one of its boxes would be walked
 * through freed memory by the next parking pass.
 */
void html_kos_sever_object_boxes(html_content *c, struct box *subtree);

/**
 * Park every boxed object in the reuse pool and unlink the iframe
 * descriptors from their boxes, ahead of a full rebuild that frees the
 * generation those boxes are in. See dom_event.c.
 */
void html_kos_park_objects_for_rebuild(html_content *c);

/**
 * Forget a TEXTAREA/CONTENT selection whose owner box is inside \a subtree,
 * ahead of freeing it. See dom_event.c.
 */
void html_kos_forget_selection_in(html_content *c, struct box *subtree);


/**
 * Complete conversion of an HTML document
 *
 * \param htmlc Content to convert
 */
void html_finish_conversion(html_content *htmlc);


/**
 * Lay the document out now, mid-parse, because a script has asked where
 * something is.
 *
 * Builds the selection context and the box tree from the DOM as it stands and
 * reformats, so that the geometry APIs answer with numbers instead of zeros
 * for the rest of the parse. Runs at most once per document (see
 * html_content::kos_provisional_layout); every mutation after it is picked up
 * by the ordinary re-box machinery, which \a kos_ever_had_layout enables.
 *
 * \param htmlc Content to lay out
 * \return true if a layout actually happened
 */
bool html_kos_provisional_layout(html_content *htmlc);

/**
 * Finish a first conversion that a long-running script has parked.
 *
 * The incremental dom_to_box() walk yields to the scheduler between steps, so
 * a script that never returns to the event loop stops it where it is. This
 * takes the next step back off the scheduler and runs the rest inline.
 *
 * \param htmlc Content whose conversion to finish
 * \return true if the conversion was taken over (so the caller must not also
 *         attempt a provisional layout), false if it was refused
 */
bool html_kos_finish_conversion_now(html_content *htmlc);

/**
 * A script finished an open()/write()/close() stream on this document.
 *
 * That is the end of a parse, so the document owes a `load` event: markup
 * written this way is routinely nothing but a load handler (see the comment
 * at Document::close()). Re-arms the deferred window/body load for the
 * content behind \a doc; a no-op for a document with no content or no JS.
 *
 * \param doc The document node that was closed
 */
void html_kos_document_written(dom_node *doc);


/**
 * (Re)compute the viewport/media dimensions for a content.
 *
 * Broadcasts CONTENT_MSG_GETDIMS and fills in htmlc->media and
 * htmlc->unit_len_ctx (800x600 fallback when no window responds).
 * Normally run from html_finish_conversion(); also callable earlier,
 * e.g. by the JS Window binding when an inline script asks for
 * innerWidth before conversion has finished.
 *
 * \param htmlc Content to measure
 * \return true if the viewport changed size, so every @media query and every
 *         viewport-relative unit has to be evaluated again
 */
bool html_get_dimensions(html_content *htmlc);


/**
 * Test if an HTML content conversion can begin
 *
 * \param htmlc		html content to test
 * \return true iff the html content conversion can begin
 */
bool html_can_begin_conversion(html_content *htmlc);


/**
 * Begin conversion of an HTML document
 *
 * \param htmlc Content to convert
 */
bool html_begin_conversion(html_content *htmlc);


/**
 * execute some text as a script element
 */
bool html_exec(struct content *c, const char *src, size_t srclen);


/**
 * Attempt script execution for defer and async scripts
 *
 * execute scripts using algorithm found in:
 * http://www.whatwg.org/specs/web-apps/current-work/multipage/scripting-1.html#the-script-element
 *
 * \param htmlc html content.
 * \param allow_defer allow deferred execution, if not, only async scripts.
 * \return NSERROR_OK error code.
 */
nserror html_script_exec(html_content *htmlc, bool allow_defer);


/**
 * Free all script resources and references for a html content.
 *
 * \param htmlc html content.
 * \return NSERROR_OK or error code.
 */
nserror html_script_free(html_content *htmlc);


/**
 * The document's current script element, or NULL.
 *
 * Only non-NULL while a classic script element is executing.
 *
 * \param htmlc html content.
 * \return the script element, borrowed, or NULL.
 */
struct dom_node *html_script_current(html_content *htmlc);


/**
 * Set the document's current script element, returning the previous one.
 *
 * The two halves of the save/restore around "execute the script element":
 * the caller passes the element (NULL for a module script, which the spec
 * runs with no current script) and hands the returned value straight back
 * once execution finishes.  Script execution nests -- an inline script can
 * insert another one -- so restoring the saved value rather than clearing is
 * what keeps the outer script's answer correct.
 *
 * \param htmlc html content.
 * \param node script element, or NULL.  Borrowed, so it must stay alive
 *             until the value is restored.
 * \return the previous element, borrowed, or NULL.
 */
struct dom_node *html_script_set_current(html_content *htmlc,
					 struct dom_node *node);


/**
 * Fetch the import graph reachable from a module source.
 *
 * Scans the source for import specifiers, resolves each against \a base and
 * starts fetching the ones not already known, repeating for each module as it
 * arrives until the graph closes.  Must complete before the owning module
 * script is executed: QuickJS resolves imports through a synchronous callback
 * and cannot wait for a fetch.
 *
 * \param htmlc html content.
 * \param base URL the specifiers in \a src are relative to.
 * \param src module source text.
 * \param len length of \a src in bytes.
 * \return NSERROR_OK or error code.
 */
/**
 * One `imports` entry of a `<script type="importmap">`.
 *
 * A key ending in '/' maps a whole prefix; anything else is an exact match.
 * Both are stored exactly as written -- the longest matching key wins, and
 * that is decided at lookup.
 */
struct html_import_map_entry {
	char *key;		/**< specifier, or prefix ending in '/' */
	char *value;		/**< what it is rewritten to */
};

/**
 * Take an import map from a `<script type="importmap">`.
 *
 * \param htmlc  the document the map belongs to
 * \param json   the element's text content
 * \param len    its length in bytes
 * \return NSERROR_OK whether or not anything usable was found -- a malformed
 *         map is not an error the document should hear about
 */
nserror html_import_map_take(html_content *htmlc, const char *json,
			     size_t len);

/**
 * Rewrite an import specifier through the document's import map.
 *
 * \param htmlc      the importing document
 * \param specifier  the specifier as written in the source
 * \return a malloc()ed replacement the caller frees, or NULL when no entry
 *         applies -- the usual answer, and it means "resolve as before"
 */
char *html_import_map_resolve(html_content *htmlc, const char *specifier);

/**
 * js_module_map_fn over html_import_map_resolve().
 *
 * \param pw         the importing document, as html_module_source() takes it
 * \param specifier  the specifier as written in the source
 * \return a malloc()ed replacement, or NULL
 */
char *html_import_map_for_js(void *pw, const char *specifier);

/**
 * Point this document's JS thread at this document's module loader.
 *
 * Called as soon as the thread exists, because import() is not the exclusive
 * property of module scripts: a plain `<script>` can contain one, and with no
 * loader installed the engine rejects it without so much as a fetch. Safe to
 * call repeatedly and with no thread.
 *
 * \param htmlc the document
 */
void html_module_bind(html_content *htmlc);

nserror html_module_graph_fetch(html_content *htmlc, struct nsurl *base,
				const uint8_t *src, size_t len);


/**
 * Is every module fetch started for this content finished?
 *
 * \param htmlc html content.
 * \return true when no module fetch is outstanding.
 */
bool html_module_graph_complete(html_content *htmlc);


/**
 * Look up the source of an already-fetched module by URL.
 *
 * This is the JS engine's module loader: the signature matches
 * js_module_source_fn and \a pw is the html_content.
 *
 * \param pw html content, as void.
 * \param url absolute URL of the module.
 * \param len_out updated with the source length in bytes.
 * \return source text, or NULL if that URL was never fetched.
 */
const uint8_t *html_module_source(void *pw, const char *url, size_t *len_out);


/**
 * Fetch a module the engine asked for at runtime.
 *
 * This is the way out of the synchronous module loader: a dynamic import with
 * a specifier that could not be seen statically lands here instead of failing.
 * The signature matches js_module_request_fn and \a pw is the html_content.
 *
 * \param pw html content, as void.
 * \param url absolute URL of the wanted module.
 * \param ready called once no module fetch is outstanding.
 * \param ready_pw private data for \a ready, and the key for
 *                 html_module_cancel().
 * \return true if \a ready will be called; false if there is nothing to wait
 *         for, in which case the caller should proceed immediately.
 */
bool html_module_request(void *pw, const char *url,
			 void (*ready)(void *ready_pw), void *ready_pw);


/**
 * Drop every parked import belonging to \a ready_pw.
 *
 * Called by the JS heap as it is destroyed, so that a fetch still in flight
 * does not call back into it.  The signature matches js_module_cancel_fn.
 *
 * \param pw html content, as void.
 * \param ready_pw the ready_pw given to html_module_request().
 */
void html_module_cancel(void *pw, void *ready_pw);


/**
 * Free all module resources and references for a html content.
 *
 * \param htmlc html content.
 * \return NSERROR_OK or error code.
 */
nserror html_module_free(html_content *htmlc);


/**
 * Check if any of the scripts loaded were insecure
 */
bool html_saw_insecure_scripts(html_content *htmlc);


/**
 * Complete the HTML content state machine *iff* all scripts are finished
 */
nserror html_proceed_to_done(html_content *html);


/**
 * Install \a style as the content's root style, holding a reference to it.
 *
 * `unit_len_ctx.root_style` is what every `rem` in the document resolves
 * against, and it used to be a borrowed pointer: assigned from a box's style
 * and cleared only when a FULL re-box threw the whole box tree away. Two
 * things this port added then began outliving that assumption -- the
 * incremental re-box, which rebuilds a subtree WITHOUT bumping the generation
 * or clearing this, and the in-place restyle (hover.c:hover_install), which
 * swaps a box's selection results and destroys the old ones. Restyle the root
 * element and the pointer is left on a freed style.
 *
 * A dangling READ would only have produced wrong `rem` sizes. The bite is that
 * the per-element style cache takes a REFERENCE to whatever root style it was
 * selected against (box_style_cache_put), so `css_computed_style_ref()` then
 * incremented a counter inside freed memory, and dropping that reference later
 * freed the block a second time -- surfacing as an abort in dlmalloc's own
 * corruption check under an unrelated free().
 *
 * Holding a reference here costs one style kept alive per document and makes
 * the pointer valid by construction. Passing NULL releases it.
 */
void html_set_root_style(html_content *c, const css_computed_style *style);


/* in html/redraw.c */
bool html_redraw(struct content *c, struct content_redraw_data *data,
		const struct rect *clip, const struct redraw_context *ctx);

/* Composite a possibly-translucent colour over an opaque one (ColibriOS
 * framebuffer fill ignores alpha); returns an opaque colour. */
colour nsk_blend_bg(colour fg, colour bg);

/**
 * Undo, for one point, the `transform: scale()` of \a box and its ancestors.
 *
 * `transform` is not a layout property: layout places a scaled box at its
 * untransformed size and position, and html_redraw_box() applies the factor
 * when painting. So the pixels the user aims at are not where the box thinks it
 * is, and the hit test -- which works entirely in layout coordinates -- has to
 * map the pointer back before comparing. (`translate()` needs none of this: it
 * is baked into box->x/y by layout_apply_transforms(), which is why dragging a
 * translated element has always worked.)
 *
 * The scale factor and the point it scales about come from exactly the same
 * helper redraw uses, so the two cannot drift apart.
 *
 * \param html  content the box belongs to, for the unit context
 * \param box   box the point is about to be tested against
 * \param x     document x, updated in place
 * \param y     document y, updated in place
 */
void html_hit_untransform_point(const html_content *html, struct box *box,
		int *x, int *y);

/**
 * The topmost box under a document-coordinate point.
 *
 * Runs html_redraw_box_children()'s passes in reverse -- same collection, same
 * hoist/in-place decisions, same sort -- so the answer is by construction the
 * box the paint order puts on top. This is the CSS 2.1 Appendix E order to
 * exactly the extent the painter honours it, which is the property that
 * matters: hit and paint cannot disagree.
 *
 * \param html  content to hit test
 * \param x     point, in global document coordinates
 * \param y     point, in global document coordinates
 * \return the deepest box of the topmost hit subtree, or NULL if none
 */
struct box *html_hit_test_box(const html_content *html, int x, int y);

/**
 * How far a `position: fixed` box is painted from where layout left it.
 *
 * Layout has no scroll position to work with, so it leaves every fixed box
 * at the document origin plus its insets and paint puts it back on the
 * viewport. Anything reasoning in document coordinates about a box flagged
 * FIXED_HIT has to take this off the point first.
 *
 * In document px; the offset is kept in the target px paint works in.
 */
void html_fixed_offset(const html_content *html, int *ox, int *oy);


/**
 * Scale a border width for redraw without letting it vanish.
 *
 * A border the author asked for is a hairline at worst: it must stay visible
 * at every zoom level. Plain `width * scale` is an integer truncation, so at
 * any scale below 1.0 every 1px border became 0 and was not plotted at all --
 * the separators between bbc.com's masthead links (`border-right: 1px solid
 * #ccc`) disappeared the moment the page was zoomed out one step, and came
 * back on Ctrl+. Layout keeps reserving the space either way, so only the
 * painting was missing.
 */
static inline int nsk_scaled_border(int width, float scale)
{
	int scaled = width * scale;

	return (scaled == 0 && width != 0) ? 1 : scaled;
}

/**
 * Scale one padding edge exactly the way html_redraw_box() scales the left and
 * top ones -- untouched at 1.0, and zero staying zero without the FP round
 * trip. Unlike a border, a padding of 0 is the common case and a padding that
 * scales away to nothing has nothing to keep visible.
 */
static inline int nsk_scaled_padding(int pad, float scale)
{
	if (scale == 1.0)
		return pad;

	return pad ? (int) (pad * scale) : 0;
}


/* in html/redraw_border.c */
bool html_redraw_borders(struct box *box, int x_parent, int y_parent,
		int p_width, int p_height, const struct rect *clip, float scale,
		colour current_background_color,
		const struct redraw_context *ctx);


bool html_redraw_inline_borders(struct box *box, struct rect b,
		const struct rect *clip, float scale, bool first, bool last,
		colour current_background_color,
		const struct redraw_context *ctx);


/* in html/script.c */
dom_hubbub_error html_process_script(void *ctx, dom_node *node);


/* in html/forms.c */
struct form *html_forms_get_forms(const char *docenc, dom_html_document *doc);
/** The control for \a node, created on first ask and reused after that.
 *
 * Takes the content rather than just its form list because a control whose
 * element has no <form> has to be remembered somewhere too; see
 * html_content::formless_controls. */
struct form_control *html_forms_get_control_for_node(struct html_content *htmlc,
		dom_node *node);
/** The core form behind a <form> element, created on first ask.
 *
 * The parse-time list only holds forms the box builder walked, so a form a
 * script builds and submits in one go -- `f = createElement("form");
 * body.appendChild(f); f.submit()` -- is not in it: the element is appended
 * and submitted before any re-box has run, and a hidden one never gets a box
 * at all. Looking the node up and giving up on a miss meant those submissions
 * silently did nothing, which is how Google Sheets' "Download as PDF" ended:
 * the exporter frame loaded, the form went in, and no request ever left. */
struct form *nsk_form_for_node(struct html_content *htmlc,
		struct dom_html_form_element *node);
/** Undirty every control listed by a <form> element.
 *
 * The DOM half of a form reset, and the only half that exists for a control
 * with no box: html_content::forms is filled at box construction, so a form
 * reset while the page is still parsing -- or one over a `display: none`
 * control -- has no form_control to put back, and undirtying the value,
 * checkedness and selectedness is the whole of the reset. Idempotent, so
 * form_reset() can run it and then undirty again as it restores the widgets.
 */
void nsk_form_reset_dom(struct dom_node *node);


/* in html/css_fetcher.c */
/**
 * Register the fetcher for the pseudo x-ns-css scheme.
 *
 * \return NSERROR_OK on successful registration or error code on failure.
 */
nserror html_css_fetcher_register(void);
nserror html_css_fetcher_add_item(dom_string *data, struct nsurl *base_url,
		uint32_t *key);


/* Events */
/**
 * Construct an event and fire it at the DOM
 *
 */
bool fire_generic_dom_event(dom_string *type, dom_node *target,
		    bool bubbles, bool cancelable);

/**
 * Cancel every pending deferred transitionend dispatch (dom_event.c).
 * Called on content teardown; the schedules hold node refs.
 */
void nsk_transition_abort(struct html_content *htmlc);


/**
 * Construct a mouse event and fire it at the DOM.
 *
 * \param page_x, page_y      pointer position in document coordinates
 * \param client_x, client_y  pointer position in viewport coordinates
 * \param detail              click count, 0 for events that have none
 * \param button              button that changed state (0 left, 1 middle,
 *                            2 right), 0 when none did
 * \param buttons             bitmask of the buttons currently held
 * \param related_target      the node being left or entered, or NULL
 * \param jsthread            when non-NULL the event is also handed to
 *                            window-level listeners, which bubbling cannot
 *                            reach (Window is not a dom node)
 * \return false if a handler cancelled the event
 */
bool fire_dom_mouse_event(dom_string *type, dom_node *target,
		bool bubbles, bool cancelable,
		int page_x, int page_y, int client_x, int client_y,
		int detail, unsigned short button, unsigned short buttons,
		bool ctrl, bool shift, bool alt,
		dom_node *related_target, struct jsthread *jsthread);

/**
 * Fire the click that HTMLElement.click() fires: a bubbling, cancelable
 * MouseEvent with every coordinate and button zero and isTrusted false.
 *
 * \param target the element clicked
 * \return false if a handler cancelled the event
 */
bool fire_dom_synthetic_click(dom_node *target);

/**
 * Retarget every subsequent pointer event at \a node.
 *
 * Takes effect from the next pointer event, per the Pointer Events spec, so
 * that a call made from inside a pointerdown handler covers the moves that
 * follow it. Released implicitly on the next pointer release.
 *
 * \return false if \a node cannot take the capture
 */
bool html_pointer_capture_set(html_content *html, struct dom_node *node);

/**
 * Drop any pointer capture, optionally firing lostpointercapture at the
 * element that held it.
 */
void html_pointer_capture_release(html_content *html, bool notify);

/** Whether \a node currently holds the pointer capture. */
bool html_pointer_capture_has(html_content *html, struct dom_node *node);

/**
 * Construct a keyboard event and fire it at the DOM.
 *
 * When jsthread is non-NULL the event is also handed to window-level JS
 * listeners after the libdom dispatch (Window is not a dom node, so
 * bubbling never reaches window.addEventListener otherwise).
 */
bool fire_dom_keyboard_event(dom_string *type, dom_node *target,
		bool bubbles, bool cancelable, uint32_t key,
		struct jsthread *jsthread);

/* Useful dom_string pointers */
struct dom_string;

extern struct dom_string *html_dom_string_map;
extern struct dom_string *html_dom_string_id;
extern struct dom_string *html_dom_string_name;
extern struct dom_string *html_dom_string_area;
extern struct dom_string *html_dom_string_a;
extern struct dom_string *html_dom_string_nohref;
extern struct dom_string *html_dom_string_href;
extern struct dom_string *html_dom_string_target;
extern struct dom_string *html_dom_string_shape;
extern struct dom_string *html_dom_string_default;
extern struct dom_string *html_dom_string_rect;
extern struct dom_string *html_dom_string_rectangle;
extern struct dom_string *html_dom_string_coords;
extern struct dom_string *html_dom_string_circle;
extern struct dom_string *html_dom_string_poly;
extern struct dom_string *html_dom_string_polygon;
extern struct dom_string *html_dom_string_text_javascript;
extern struct dom_string *html_dom_string_type;
extern struct dom_string *html_dom_string_src;

void html_redraw_pins_reset(const html_content *html);
extern bool nsk_hit_trace;
extern unsigned int nsk_paint_boxes;
extern unsigned int nsk_paint_boxes_hwm;
void nsk_redraw_clip_trace_arm(int on);
void nsk_redraw_trace_boxes(struct box *);
extern uint32_t nsk_stack_cache_gen;
void nsk_stacked_trace_arm(void);

#endif

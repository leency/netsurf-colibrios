/*
 * Copyright 2020 Vincent Sanders <vince@netsurf-browser.org>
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
 * HTML content DOM event handling interface
 */

#ifndef NETSURF_HTML_DOM_EVENT_H
#define NETSURF_HTML_DOM_EVENT_H

#include <dom/dom.h>

struct html_content;
struct dom_node;

/**
 * html content DOM action callback function selector
 *
 * selects a callback function for libdom to call based on the type and phase.
 * dom_default_action_phase from events/document_event.h
 *
 * The principle events are:
 *   DOMSubtreeModified
 *   DOMAttrModified
 *   DOMNodeInserted
 *   DOMNodeInsertedIntoDocument
 *
 * @return callback function pointer or NULL for none
 */
dom_default_action_callback html_dom_event_fetcher(dom_string *type, dom_default_action_phase phase, void **pw);

/**
 * ColibriOS dynamic-DOM: cancel any pending post-mutation reconversion.
 * Must be called on content destruction.
 */
/**
 * Run any pending re-box now, rather than when the debounce timer fires.
 *
 * A DOM or style mutation only schedules a re-box, so the box tree a script
 * reads geometry from is the one from before its own change. Real browsers
 * flush layout at that point; this is that flush, and it is called from the
 * geometry accessors rather than from the mutation, so a burst of changes
 * still costs one re-box.
 *
 * Does nothing when no re-box is pending, or when one is already in flight.
 */
void html_kos_flush_reconvert(struct html_content *c);

/**
 * The same flush, without the 100ms rate limit -- for getComputedStyle().
 *
 * Geometry can afford to be one frame stale: it is a number that was true
 * very recently, and the throttle is what keeps a rAF mutate-and-measure
 * loop from re-boxing 60 times a second. A computed VALUE cannot. The read
 * that matters is the script's own write read straight back --
 * `root.style.setProperty("--theme-bg", c); getComputedStyle(root)
 * .getPropertyValue("--theme-bg")` -- and inside the throttle window that
 * answers with the cascade from before the write, i.e. the empty string.
 * A stale pixel is a rounding error; a stale value is a wrong answer.
 */
void html_kos_flush_reconvert_style(struct html_content *c);

/**
 * The flush a read that found NO box makes, past the burst budget.
 *
 * The budget above exists so that a mutate-and-measure animation loop is
 * answered from slightly stale layout instead of re-boxing every tick. That is
 * a fair trade for a box that EXISTS: its geometry was true a moment ago. It
 * is not a fair trade for a node with no box at all, where the only other
 * answer is zero -- and a zero is what React latches into state and never
 * measures again (airbnb's price dialog: `--text-height: 0px`, heading
 * collapsed to its 3px min-height, button painted over the text).
 *
 * Runs only when a re-box is actually pending, and stops after
 * KOS_NOBOX_FORCE_BUDGET_MS of such work on one document.
 *
 * \return true if a flush was run (the caller should look for the box again)
 */
bool html_kos_flush_reconvert_nobox(struct html_content *c);

/**
 * Whether forcing a rebuild for \a node is known to be pointless.
 *
 * True once completed rebuilds have failed to box this node often enough
 * that the failure is the answer rather than a race: display:none, detached,
 * or otherwise out of the flow. Callers must check this BEFORE
 * html_kos_flush_reconvert_nobox(), or a page that measures such a node in a
 * loop makes the browser rebuild the whole document for ever -- ibm.com's
 * Marketo form is exactly that.
 *
 * The scheduled re-box is untouched by this, and a node that HAS a box never
 * reaches the question, so nothing becomes permanently unmeasurable.
 */
bool html_kos_nobox_hopeless(struct html_content *c, struct dom_node *node);

/**
 * Record what a forced rebuild did for \a node: \a boxed says whether the
 * node had a box afterwards. Feeds html_kos_nobox_hopeless().
 */
void html_kos_nobox_result(struct html_content *c, struct dom_node *node,
			   bool boxed);

/**
 * Drop every "cannot be boxed" verdict and the node references behind them.
 */
void html_kos_nobox_forget_all(struct html_content *c);

/**
 * Build the box tree and lay it out NOW, past every gate.
 *
 * Only html_kos_provisional_layout() has any business calling this: the
 * ordinary flushes are debounced, budgeted and refuse to run before the first
 * conversion, all of which is right for a mutation and wrong for the one
 * moment a document with no layout at all is asked where something is.
 */
void html_kos_reconvert_now(struct html_content *c);

void html_kos_reconvert_cancel(struct html_content *c);

/**
 * Schedule a re-box because the applicable STYLES changed, not the DOM.
 *
 * The debounced scheduler the DOM mutation handlers use, exported for the
 * stylesheet machinery: a sheet that finishes loading after conversion has
 * rebuilt the selection context, and every box in the tree may now select
 * differently.
 */
void html_kos_schedule_style_reconvert(struct html_content *c);

/**
 * Drop the cached CSS selection of  n and of everything below it.
 *
 * The scoped alternative to html_style_cache_flush(): a change whose reach
 * is one subtree does not have to retire the document's every cached
 * selection.
 */
void html_style_cache_drop_tree(struct dom_node *n);

/**
 * The same, following the FLAT tree.
 *
 * html_style_cache_drop_tree() walks firstChild/nextSibling, which stops at a
 * shadow host: the shadow tree hangs off the host's template CONTENT
 * fragment, not off its children. This walks the tree box construction
 * actually renders -- into the shadow root, and through each `<slot>` to the
 * light children assigned to it -- which is exactly the set of elements a
 * sheet scoped to that root can match (its own tree, the host it hangs off
 * via `:host`, and what is slotted into it).
 */
void html_style_cache_drop_flat_tree(struct dom_node *n);

/**
 * Retire \a n's own cached selection and those of the following siblings a
 * sibling combinator reads it from -- html_style_cache_invalidate_scope()
 * without the subtree. For a state change the caller has shown cannot reach
 * the element's descendants (no `X:hover Y` rule can take \a n as its X);
 * the children still miss on their parent's style identity if something
 * they inherit changed.
 */
void html_style_cache_invalidate_self(struct html_content *c,
		struct dom_node *n);

/**
 * Restyle for a change of ELEMENT STATE, not of the DOM.
 *
 * Checkedness, and anything else a selector can test but no attribute
 * records, fires no mutation event -- so the cached selections it
 * invalidates have to be retired by hand. What it reaches is the element
 * itself and, through a sibling combinator, its following siblings'
 * subtrees; the document-wide flush is kept only for what that cannot
 * bound (:has(), or more siblings than the re-box notes hold).
 */
void html_note_element_state_change(struct html_content *c,
		struct dom_node *node);
/** As above, for an append-only class-led sheet edit: keeps the pending
 * re-box eligible for the incremental path (see css.c). */
void html_kos_schedule_reconvert_sheet_noted(struct html_content *c);

/**
 * As html_kos_schedule_style_reconvert(), for a style change whose scope is
 * KNOWN: the two subtrees a hover or focus move restyled (either may be
 * NULL). Naming them keeps the pending re-box eligible for the incremental
 * path -- an un-noted request vetoes it for the whole cycle, and the veto is
 * sticky, so one focus restyle per click was enough to make every re-box on
 * the page a full one.
 */
void html_kos_schedule_style_reconvert_noted(struct html_content *c,
		struct dom_node *a, struct dom_node *b);

/**
 * Schedule a re-box for a change the user just made, at the debounce floor.
 *
 * The ordinary scheduler will not start a rebuild sooner than the last one
 * took, so that a script mutating on every tick cannot spend the whole
 * machine on rebuilds. A user activation is not a storm: it is one discrete
 * event, and the reader is watching for its result. Use this for changes
 * that a click makes directly -- ticking a checkbox, opening a `<details>`
 * -- so the wait is the rebuild alone and not the rebuild twice over.
 */
void html_kos_schedule_reconvert_urgent(struct html_content *c);

/**
 * As above, for a user-made change whose scope is KNOWN -- the control whose
 * live state moved. Same reason as the noted style variant: the re-box a
 * click asks for must not have to rebuild the whole document to find the
 * checkbox that changed.
 */
void html_kos_schedule_reconvert_urgent_noted(struct html_content *c,
		struct dom_node *scope);

/**
 * Invalidate for, and note the re-box of, a LIVE STATE change on \a n that
 * no mutation event announces -- checkedness, indeterminate, popover state.
 *
 * html_style_cache_invalidate_scope() retires the following siblings' cached
 * selections when they depend on a sibling combinator, but a note on \a n
 * alone rebuilds only \a n's subtree: the `.panel` in a `:checked ~ .panel`
 * lost its style and kept its (missing) box. brave.com's menu is a
 * display:none checkbox, a <label> and a `nav` behind exactly that rule; the
 * label toggled the checkbox, `BUILT <INPUT#nav-control>` built nothing, and
 * the menu never appeared. The siblings the invalidation convicts are noted
 * here alongside \a n (the parent on overflow), as the attribute path
 * already does for a reaching name.
 */
void html_kos_state_change_noted(struct html_content *c, struct dom_node *n,
		bool urgent);

/**
 * Non-zero while a user gesture (a click) is being dispatched.
 *
 * Everything the handlers of that gesture mutate is a direct consequence of
 * something the reader just did, so it earns the same debounce floor as the
 * no-script activations above. Without this a scripted click paid the
 * cost-scaled debounce -- 790ms of dead time before a 1s rebuild on the
 * rpground carousel -- for the one event the reader was waiting on.
 */
extern int html_kos_user_gesture;

/**
 * Drop every pending incremental re-box note.
 *
 * For the caller that has just built the WHOLE box tree and so has
 * satisfied all of them. The full-rebuild path does this for itself; the
 * FIRST layout is the other such caller, and it did not.
 */
void html_kos_inc_notes_clear(struct html_content *c);

/**
 * Monotonic ms of the last hardware pointer event dispatched to the DOM.
 *
 * A hover is a user activation too, but the mutation it causes is often not
 * synchronous with the dispatch: a Material ripple / hover state is written
 * from a requestAnimationFrame or a timeout a few ms later, outside the
 * html_kos_user_gesture window. Within KOS_POINTER_GRACE_MS of a real pointer
 * event a re-box request is still treated as activation-driven and goes at
 * the debounce floor instead of through the storm control.
 */
extern uint64_t html_kos_last_pointer_ms;

/**
 * Bumped once for every REAL input event from the hardware -- a key, a mouse
 * button. Never by anything a script synthesises.
 *
 * It exists so code that wants to distinguish "the reader is doing something"
 * from "a script is talking to itself" can do so without a clock: compare the
 * value you last saw against the value now. Used by HTMLElement.click() to cap
 * a synthetic click storm (see HTMLElement.bnd), where the whole question is
 * whether any of the clicks trace back to a person.
 */
extern unsigned int nsk_user_input_seq;

/**
 * Retire the cached CSS selection results a mutation on \a n can reach.
 *
 * That is \a n's own subtree, plus the following siblings' subtrees when the
 * document's sheets use sibling combinators at all. Exported for the
 * interaction code, whose no-script activations (a `<label>` toggling the
 * checkbox it labels) change what `:checked` matches without touching an
 * attribute, so no mutation event goes out to invalidate on their behalf.
 */
void html_style_cache_invalidate_scope(struct html_content *c,
		struct dom_node *n);

/**
 * Retire every cached CSS selection result for this document.
 *
 * The per-element style cache lives in box_construct.c; this is the coarse
 * invalidation for anything that can change which selectors match somewhere
 * the mutation did not touch -- a node appearing or disappearing, an
 * attribute other than `style`, a new stylesheet, a viewport resize.
 */
void html_style_cache_flush(struct html_content *c);

/**
 * What the attribute-mutation path did, since the last reset:
 * { fresh-skipped, reached wide, proven no-op, painted in place, re-boxed,
 *   re-boxed for want of a box, re-boxed because layout differed }.
 *
 * A script that writes attributes in a loop -- a game toggling a class on
 * table cells every tick -- is fast or slow entirely according to whether
 * these land on `painted` or `re-boxed`.
 */
void nsk_attr_stats_get(unsigned int out[8]);
void nsk_attr_stats_reset(void);

extern unsigned int nsk_attr_class_inert;
extern unsigned int nsk_attr_fresh_skipped;
extern unsigned int nsk_attr_noop_recheck;
extern unsigned int nsk_attr_paint;
extern unsigned int nsk_attr_reach_wide;
extern unsigned int nsk_attr_rebox;
extern unsigned int nsk_attr_rebox_diff;
extern unsigned int nsk_attr_rebox_nobox;
extern unsigned int nsk_dom_mut_seq;
extern bool nsk_dom_replacing_same_tag;
extern int nsk_dom_trace;
void nsk_dom_trace_always(const char *, const char *);
extern int nsk_dom_trace_arm;
extern int nsk_dom_trace_ever;
extern unsigned int nsk_textpatch_ok, nsk_textpatch_same,
	nsk_textpatch_width;
void nsk_dom_trace_node(const char *, dom_node *);
void nsk_drop_root_trace(struct dom_node *n, const char *via, void *from);
extern unsigned int nsk_inc_dropped_detached;
extern const char *nsk_inc_why;
extern unsigned int nsk_incnote_calls;
extern unsigned long long nsk_incnote_ns;
extern unsigned int nsk_js_run_seq;
extern bool nsk_rebox_from_lca;
extern bool nsk_rebox_full_active;
extern unsigned int nsk_rebox_full_sel0;

#endif

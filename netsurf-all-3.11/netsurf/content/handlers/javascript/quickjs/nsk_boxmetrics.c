/*
 * Copyright 2026 NetSurf KolibriOS port
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * Released under the terms of the MIT License,
 *         http://www.opensource.org/licenses/mit-license
 */

/**
 * \file
 * CSSOM-view box metrics shared by the Element and HTMLElement bindings.
 *
 * See nsk_boxmetrics.h for why these are a compiled unit rather than statics
 * in one binding's prologue.
 */

#include <ctype.h>
#include <limits.h>
#include <string.h>

#include <utils/corestrings.h>

#include "netsurf/browser_window.h"
#include "css/utils.h"
#include "html/html.h"
#include "html/box.h"
#include "html/box_construct.h"
#include "html/box_manipulate.h"
#include "html/box_inspect.h"
#include "html/private.h"
#include "html/css.h"
#include "html/dom_event.h"
#include "html/interaction.h"
#include "desktop/scrollbar.h"

#include "content/content.h"
#include "javascript/quickjs/qjs_internal.h"
#include "javascript/quickjs/nsk_boxmetrics.h"

/* ColibriOS: viewport scroll offset of the document this node belongs to.
 *
 * The box tree works in document coordinates; getBoundingClientRect() is
 * defined in viewport coordinates, and the two differ by exactly the scroll
 * offset. That offset is owned by the front end, reachable only through the
 * browser window, which in turn hangs off the html_content stashed as user
 * data on the document node.
 */
void nsk_node_scroll(dom_node *node, int *sx, int *sy)
{
	html_content *htmlc = NULL;

	*sx = 0;
	*sy = 0;

	if (node == NULL) {
		return;
	}

	htmlc = nsk_node_content(node);
	if (htmlc == NULL || htmlc->bw == NULL) {
		return;
	}

	browser_window_get_scroll(htmlc->bw, sx, sy);
}

/* A box that exists but has never been through layout.
 *
 * box->width is UNKNOWN_WIDTH until layout resolves it, and UNKNOWN_WIDTH is
 * INT_MAX -- so adding padding and borders to it handed script 2147483647 as
 * an element's width. It happens whenever a fresh box is visible before the
 * reformat has run: a re-box that was flushed but not yet laid out, or one
 * that was already in flight so the flush stood aside (`REBOXSKIP in-flight`).
 *
 * paypal.com is the case in hand. Its motion wrappers measure themselves on
 * mount, every one of them read w=2147483647, and the page answered by
 * re-mounting the subtree -- ~1775 SVG nodes for the sticky QR badge -- every
 * 1.3 s, for ever, at 100% CPU.
 *
 * "Not laid out yet" and "not rendered" are the same answer to a measurement:
 * zeros. CSSOM-view says an element with no box measures empty, and a number
 * that is one frame late is a rounding error where INT_MAX is a wrong answer
 * that propagates into every calculation the script does with it.
 */
static void nsk_rootchild_trace(dom_node *node, const char *what,
				struct box *box);
static bool nsk_box_unlaid(const struct box *box)
{
	const struct box *b;

	/* AUTO is INT_MIN, but it is defined in layout_internal.h, which is
	 * private to layout -- spell the sentinel rather than reach in. */
	if (box->width == UNKNOWN_WIDTH || box->width == INT_MIN ||
	    box->height == INT_MIN)
		return true;

	/* The measured box may be an old one the incremental re-box kept,
	 * sizes and all, inside a float wrapper the re-box has just made and
	 * layout has not placed (float_container NULL). Its own numbers then
	 * pass the test above while its position is unknowable, and
	 * box_coords_safe() below refused it: zeros, a BOXUNPLACED line, and
	 * no reflow asked for -- 41 of them across nine sites in the
	 * 2026-09-06 sweep (bbc, roblox, soundcloud, nike...). Walk the
	 * containing chain the way box_coords() does, so such a box takes
	 * the unlaid path: the budgeted flush, then a real answer. */
	for (b = box; b->parent != NULL; ) {
		if (b->type == BOX_FLOAT_LEFT || b->type == BOX_FLOAT_RIGHT) {
			if (b->float_container == NULL)
				return true;
			b = b->float_container;
		} else {
			b = b->parent;
		}
	}

	return false;
}


/* ColibriOS: bring the box tree up to date before measuring \a node.
 *
 * The ordinary flush is rate-limited, and answering from stale layout is the
 * right trade for a mutate-and-measure animation loop: the numbers are one
 * frame old and the frame is about to be redrawn anyway.
 *
 * It is the wrong trade when the node has no box at all. "One frame old" and
 * "does not exist" are different answers, and only the second one makes
 * getBoundingClientRect() return 0x0 for an element the script can see in
 * the DOM. So: measure, and if the node turns out to have no box or an
 * unlaid one while a re-box is still pending, ask for the flush again and
 * look again. Every flush here goes through the burst budget -- these paths
 * used to bypass it, and paypal.com's QR animation turned that into a
 * 3-7s unbudgeted rebuild per measurement, every round, for ever. A burst
 * (Popper positioning, a load handler's checks) fits the budget and sees
 * fresh layout; a page that never stops asking gets zeros for what is not
 * laid out, which is what "not rendered" answers anyway.
 */
/* Does the node's own style attribute end up saying `display: none`?
 *
 * Only consulted when the box tree is known to be stale -- a re-box still
 * pending after the budgeted flush declined to run (budget spent, or a
 * conversion already in flight). The box found for the node then predates
 * the mutation, and a script that has just hidden an element and now
 * measures it reads the old size: jQuery's `:visible` is offsetWidth>0, and
 * fancybox decides "is a gallery already open" with exactly that read, so a
 * stale box sent it down the reopen-over-a-live-box path and into a
 * TypeError that jammed the whole gallery. Dynamic hides are written to the
 * inline attribute, which is current whatever the box tree says.
 *
 * The last `display` declaration in the text wins, like the parser. An
 * author rule overriding inline display with !important is out of reach
 * here, but such a box would not go stale through a hide() either.
 */
static bool nsk_inline_display_none(dom_node *node)
{
	dom_string *attr = NULL;
	dom_node_type type;
	const char *s, *end;
	bool none = false;

	if (dom_node_get_node_type(node, &type) != DOM_NO_ERR ||
	    type != DOM_ELEMENT_NODE)
		return false;
	if (dom_element_get_attribute((dom_element *)node,
			corestring_dom_style, &attr) != DOM_NO_ERR ||
	    attr == NULL)
		return false;

	s = dom_string_data(attr);
	end = s + dom_string_byte_length(attr);

	while (s < end) {
		const char *semi = memchr(s, ';', end - s);
		const char *colon;
		const char *n, *v, *ne, *ve;

		if (semi == NULL)
			semi = end;

		colon = memchr(s, ':', semi - s);
		if (colon != NULL) {
			n = s;
			ne = colon;
			while (n < ne && isspace((unsigned char)*n))
				n++;
			while (ne > n && isspace((unsigned char)ne[-1]))
				ne--;

			if (ne - n == 7 &&
			    strncasecmp(n, "display", 7) == 0) {
				v = colon + 1;
				ve = semi;
				while (v < ve && isspace((unsigned char)*v))
					v++;
				none = (ve - v >= 4 &&
					strncasecmp(v, "none", 4) == 0);
			}
		}

		s = (semi < end) ? semi + 1 : end;
	}

	dom_string_unref(attr);
	return none;
}

/* Observer sweeps measure PASSIVELY: they read whatever box tree exists and
 * never force a re-box to freshen it.
 *
 * The forcing below exists for site code -- Popper inserts a popup and
 * measures it in the same tick, and a stale or missing answer there is a
 * mispositioned menu. The IntersectionObserver/ResizeObserver polyfills are
 * the opposite case: they measure EVERY observed element on every sweep,
 * they already hold back an entry that answers "no box" and re-measure it
 * later, and their spec model is asynchronous anyway (a real browser reports
 * from the last completed layout). Yet each sweep that caught the document
 * mid-hydration was paying the full forced path -- airbnb's load ran 15 such
 * forced synchronous re-boxes for 22 s, all triggered from inside sweeps
 * whose callers would have been content to wait for the scheduled one.
 *
 * Set only around __nsRects()'s loop (Window.bnd); everything a page calls
 * directly keeps the forcing semantics. */
int nsk_measure_passive = 0;

struct box *nsk_box_for_measure(dom_node *node)
{
	struct html_content *htmlc;
	struct box *box;

	/* Every one of the CSSOM-view getters reaches this with whatever
	 * `this`'s private holds, and that is NULL for a receiver which is not
	 * a node -- an unmeasurable thing measures zero, it is not an error.
	 * box_for_node() answers NULL for it too; this saves the two calls. */
	if (node == NULL) {
		return NULL;
	}

	htmlc = nsk_node_content(node);

	/* A passive caller reads the tree as it stands: no flush, no forced
	 * rebuild, no provisional layout. "No box" and "unlaid" both come
	 * back NULL, which is the observers' hold-this-entry-back signal;
	 * the scheduled re-box freshens the tree on its own clock and the
	 * post-layout `__nsreflow` prompts the next sweep. */
	if (nsk_measure_passive) {
		box = box_for_node(node);
		if (box == NULL)
			return NULL;
		if (htmlc != NULL && htmlc->kos_reconvert_pending &&
		    nsk_inline_display_none(node))
			return NULL;
		if (nsk_box_unlaid(box))
			return NULL;
		return box;
	}

	html_kos_flush_reconvert(htmlc);

	box = box_for_node(node);

	/* A box in a tree the flush could not bring up to date may already
	 * be hidden in the DOM; see nsk_inline_display_none(). */
	if (box != NULL && htmlc != NULL && htmlc->kos_reconvert_pending &&
	    nsk_inline_display_none(node)) {
		return NULL;
	}

	if (box != NULL && nsk_box_unlaid(box)) {
		/* The box is brand new, so this is a script measuring what it
		 * just inserted: ask again (budgeted) and re-check. */
		if (htmlc != NULL) {
			html_kos_flush_reconvert(htmlc);
			box = box_for_node(node);
			if (box != NULL && nsk_box_unlaid(box)) {
				box = NULL;
			}
			/* Still unlaid means the budgeted flush declined; an
			 * unlaid box is no more measurable than none at all,
			 * so it gets the same forced rebuild -- unless
			 * rebuilds have already proved they cannot box this
			 * node, in which case forcing again only burns the
			 * document. */
			if (box == NULL &&
			    !html_kos_nobox_hopeless(htmlc, node) &&
			    html_kos_flush_reconvert_nobox(htmlc)) {
				box = box_for_node(node);
				if (box != NULL && nsk_box_unlaid(box)) {
					box = NULL;
				}
				html_kos_nobox_result(htmlc, node,
						      box != NULL);
			}
		} else {
			box = NULL;
		}
		return box;
	}
	if (box != NULL || htmlc == NULL) {
		return box;
	}

	html_kos_flush_reconvert(htmlc);
	box = box_for_node(node);

	/* Still nothing, and nothing has ever been laid out: this is a script
	 * running at parse time measuring the document it is sitting in. The
	 * honest answer is 0, but a real browser would lay out on demand and
	 * hand back a number, and the page has no reason to ask twice. Note
	 * it; the first real layout answers with a `resize`. */
	if (box == NULL && htmlc->kos_ever_had_layout == false) {
		/* A real browser lays out on demand rather than answering 0,
		 * and the answer matters: the React idiom latches whatever it
		 * reads into state and never asks again (airbnb's price
		 * dialog publishes the 0 as `--text-height: 0px` and collapses
		 * its own heading). So lay the document out now, once, and
		 * ask again -- everything after this is answered by real
		 * boxes through the ordinary flush. */
		if (html_kos_provisional_layout(htmlc)) {
			html_kos_flush_reconvert(htmlc);
			box = box_for_node(node);
			if (box != NULL && nsk_box_unlaid(box)) {
				box = NULL;
			}
		}

		/* The provisional layout refuses (`PROVSKIP busy`) while the
		 * document's own FIRST conversion is already in flight, and it
		 * is right to: building a second selection context beside that
		 * one is what took khanacademy.org down. But refusing is not
		 * the same as answering, and the conversion in flight is the
		 * very thing that would box this node -- so run IT to the end
		 * instead, exactly as the re-box case does, and ask again.
		 *
		 * beautifier.io (2026-09-16) is why. CodeMirror is built from
		 * the page's ready handler, which the conversion's own yield
		 * lets run, and its first act is to append a probe <div> to
		 * .CodeMirror-measure and read offsetWidth to size the
		 * line-number gutter. Twelve such reads, every one answered 0
		 * (`geo=31 synth=0`), and CodeMirror latched the result as
		 * `width: 1px` on .CodeMirror-linenumbers -- for good, because
		 * it only re-measures when the line COUNT changes digits. The
		 * gutter was one pixel wide for the life of the page. */
		if (box == NULL && htmlc->box_conversion_context != NULL &&
		    html_kos_nobox_hopeless(htmlc, node) == false &&
		    html_kos_flush_reconvert_nobox(htmlc)) {
			box = box_for_node(node);
			if (box != NULL && nsk_box_unlaid(box)) {
				box = NULL;
			}
			html_kos_nobox_result(htmlc, node, box != NULL);
		}

		if (box == NULL) {
			htmlc->kos_premature_measure = true;
		}
	} else if (box == NULL) {
		/* There IS a layout, and this node is not in it: a script has
		 * inserted something and is measuring it, and the flush above
		 * was refused by the burst budget. Stale geometry would have
		 * been a fair answer; "no box" is not, because the only number
		 * left is 0 and the page keeps it. Force one.
		 *
		 * This is the airbnb price dialog on a fast machine: the
		 * provisional layout ran at 260 ms on a nearly empty document,
		 * the modal mounted 10 000 log lines later, and the re-box that
		 * would have boxed it was still on a 6.8 s debounce.
		 *
		 * ...but only while the rebuild can still be the thing that
		 * boxes it. Once one has run to the end and left the node
		 * boxless, that IS the answer, and repeating it turns a page
		 * that measures in a loop into a livelock -- ibm.com's Marketo
		 * form, 4.2 s of full re-box per read, for ever. */
		if (!html_kos_nobox_hopeless(htmlc, node)) {
			bool tried = html_kos_flush_reconvert_nobox(htmlc);

			if (tried) {
				box = box_for_node(node);
				if (box != NULL && nsk_box_unlaid(box)) {
					box = NULL;
				}
			}

			/* DIAGNOSTIC (apple.com 2026-09-08): the read that got
			 * 0 for a node the page had just inserted. Twice the
			 * forced flush at www.apple.com's viewport probe (a
			 * fixed 100vh div appended to documentElement and read
			 * at once) rebuilt only an unrelated pending <VIDEO>
			 * and left the probe boxless -- and the lines that
			 * would say why were behind per-process budgets the
			 * previous sites had spent. Name the node, whether a
			 * flush ran at all, and whether its parent is boxed. */
			if (box == NULL) {
				extern void nsk_log(const char *);
				static int budget = 60;

				if (budget > 0) {
					dom_string *nm = NULL;
					dom_string *cls = NULL;
					dom_node_type nt = DOM_ELEMENT_NODE;
					dom_node *par = NULL;
					bool pboxed = false;
					char b[224];

					budget--;
					dom_node_get_node_name(node, &nm);
					/* The class: on beautifier.io every boxless
					 * node is a <DIV>, and only the class says
					 * WHICH of CodeMirror's divs measured 0. */
					if (dom_node_get_node_type(node, &nt) ==
							DOM_NO_ERR &&
					    nt == DOM_ELEMENT_NODE) {
						dom_element_get_attribute(
							(dom_element *) node,
							corestring_dom_class, &cls);
					}
					if (dom_node_get_parent_node(node, &par)
							== DOM_NO_ERR &&
					    par != NULL) {
						pboxed = box_for_node(par) !=
							NULL;
						dom_node_unref(par);
					}
					snprintf(b, sizeof(b),
						 "NOBOXSTILL <%.24s cls=[%.48s]> "
						 "tried=%d "
						 "pending=%d parentboxed=%d "
						 "inconv=%d\n",
						 nm ? dom_string_data(nm) : "?",
						 cls ? dom_string_data(cls) : "",
						 (int) tried,
						 (int) htmlc->kos_reconvert_pending,
						 (int) pboxed,
						 (int) (htmlc->box_conversion_context != NULL));
					nsk_log(b);
					if (cls != NULL)
						dom_string_unref(cls);
					if (nm != NULL)
						dom_string_unref(nm);
				}
			}

			if (tried) {
				html_kos_nobox_result(htmlc, node,
						      box != NULL);
			}
		}
	}

	return box;
}

/* ColibriOS: the html_content a node belongs to, or NULL. */
struct html_content *nsk_node_content(dom_node *node)
{
	dom_document *doc = NULL;
	html_content *htmlc = NULL;
	dom_exception err;

	if (node == NULL) {
		return NULL;
	}

	err = dom_node_get_owner_document(node, &doc);
	if ((err != DOM_NO_ERR) || (doc == NULL)) {
		return NULL;
	}

	err = dom_node_get_user_data((dom_node *)doc,
				     corestring_dom___ns_key_html_content_data,
				     &htmlc);
	dom_node_unref(doc);

	if (err != DOM_NO_ERR) {
		return NULL;
	}

	return htmlc;
}

/* ColibriOS: the border edges of one box, in document coordinates.
 *
 * struct box keeps x/y at the PADDING edge and width/height as the CONTENT
 * size (see html/box.h), so neither pair is directly reportable: the border
 * edge is one border-width further out, and the border-box size is content
 * plus padding plus border on each axis.
 *
 * False when the walk to the root crosses a float layout has not placed yet
 * (float_container NULL). nsk_box_unlaid() below tests the MEASURED box, and
 * an ancestor is not it: roblox.com's signup panel removed a <div> from
 * inside a floated container and the very next measurement asserted in
 * box_coords() -- ASSERT box_inspect.c (box_coords): placed, with no BOXDEAD
 * before it, which is the float arm of box_coords_safe() and nothing else.
 * See box_inspect.h: a caller that can run between a re-box and its reflow
 * must take the refusal, and "not placeable yet" is "not rendered" to a
 * script -- the same zeros an unlaid box already answers with.
 */
static bool nsk_box_border_edges(struct box *box,
				 int *x0, int *y0, int *x1, int *y1)
{
	int px = 0, py = 0;

	if (box_coords_safe(box, &px, &py) == false) {
		*x0 = *y0 = *x1 = *y1 = 0;
		return false;
	}

	*x0 = px - box->border[LEFT].width;
	*y0 = py - box->border[TOP].width;
	*x1 = px + box->padding[LEFT] + box->width +
		box->padding[RIGHT] + box->border[RIGHT].width;
	*y1 = py + box->padding[TOP] + box->height +
		box->padding[BOTTOM] + box->border[BOTTOM].width;

	return true;
}

/* ColibriOS: border box of an INLINE element's whole fragment run.
 *
 * NetSurf does not give an inline element one box the way it gives a block
 * one. The element becomes a BOX_INLINE marker of its own width 0; its text,
 * and any nested inline, follow as SIBLINGS in the inline container; and a
 * matching BOX_INLINE_END closes the run, the two linked by `inline_end`.
 * The left padding is carried by the INLINE box and the right padding by the
 * INLINE_END one. So `box->width == 0` on a BOX_INLINE does not mean "this
 * element is empty", it means "the size is not kept here".
 *
 * Reporting that 0 broke every page that measures an inline. coffee-stream's
 * menu is `#main-menu li { display: inline }` and its slider copies the
 * active item's offsetWidth into the highlight's width: the highlight came
 * out 0 wide, so its two bracket images -- one pinned to each edge --
 * collapsed onto each other into a single glyph that no hover ever moved.
 *
 * What a real browser reports for both offsetWidth and gBCR() on an inline
 * is the union of the border boxes of the fragments, so union the run. Their
 * OWN border boxes, not their descendant bboxes: those also carry whatever
 * overflows an inline-block nested in the run, which is not part of the
 * inline's own extent. Floats are out of flow and skipped for the same
 * reason (layout's own walk over this run skips them too).
 *
 * Returns false when \a box is not an inline run, leaving the caller to
 * measure the box itself.
 */
/* Union the border boxes of an element's rendered descendants.
 *
 * The fallback for an inline whose run the BOX TREE cannot delimit: with no
 * BOX_INLINE_END there is no way to tell, from the sibling chain alone, where
 * this element's fragments stop and the next element's begin. The DOM knows,
 * and every fragment of an inline is a box of something inside it -- so ask
 * the DOM for the children and the box tree for each child's extent.
 *
 * Recurses through children that have no box of their own (display: contents,
 * an unmapped wrapper), with a depth cap so a deep subtree cannot turn a
 * measurement into a tree walk.
 */
static void nsk_dom_run_union(dom_node *node, int *x0, int *y0, int *x1,
			      int *y1, bool *any, int depth)
{
	dom_node *child = NULL;

	if (depth > 6 || node == NULL ||
	    dom_node_get_first_child(node, &child) != DOM_NO_ERR) {
		return;
	}

	while (child != NULL) {
		dom_node *next = NULL;
		struct box *cb = box_for_node(child);
		int bx0, by0, bx1, by1;

		if (cb != NULL && cb->type != BOX_FLOAT_LEFT &&
		    cb->type != BOX_FLOAT_RIGHT &&
		    nsk_box_unlaid(cb) == false &&
		    nsk_box_border_edges(cb, &bx0, &by0, &bx1, &by1)) {
			if (*any == false) {
				*x0 = bx0;
				*y0 = by0;
				*x1 = bx1;
				*y1 = by1;
				*any = true;
			} else {
				if (bx0 < *x0)
					*x0 = bx0;
				if (by0 < *y0)
					*y0 = by0;
				if (bx1 > *x1)
					*x1 = bx1;
				if (by1 > *y1)
					*y1 = by1;
			}
		} else if (cb == NULL) {
			nsk_dom_run_union(child, x0, y0, x1, y1, any,
					  depth + 1);
		}

		if (dom_node_get_next_sibling(child, &next) != DOM_NO_ERR) {
			next = NULL;
		}
		dom_node_unref(child);
		child = next;
	}
}

/* Does this element have element children, none of which has a box?
 *
 * "The box tree has not caught up with the DOM here", asked without relying on
 * any pending flag: the children are in the document and the tree has nothing
 * for them.
 */
static bool nsk_dom_child_boxes_missing(dom_node *node)
{
	dom_node *child = NULL;
	bool any_element = false;

	if (node == NULL ||
	    dom_node_get_first_child(node, &child) != DOM_NO_ERR) {
		return false;
	}

	while (child != NULL) {
		dom_node *next = NULL;
		dom_node_type type;

		if (dom_node_get_node_type(child, &type) == DOM_NO_ERR &&
		    type == DOM_ELEMENT_NODE) {
			any_element = true;
			if (box_for_node(child) != NULL) {
				dom_node_unref(child);
				return false;	/* the tree has them */
			}
		}

		if (dom_node_get_next_sibling(child, &next) != DOM_NO_ERR) {
			next = NULL;
		}
		dom_node_unref(child);
		child = next;
	}

	return any_element;
}

static bool nsk_inline_run_box(struct box *box, int *x, int *y, int *w, int *h)
{
	struct box *b;
	int rx0 = 0, ry0 = 0, rx1 = 0, ry1 = 0;
	bool any = false;
	bool split;

	if (box->type != BOX_INLINE) {
		return false;
	}

	if (box->inline_end == NULL) {
		/* Construction closes an inline's run when the walk LEAVES
		 * the element, and leaves `inline_end` unset for one that had
		 * no children at the time. An element filled in afterwards
		 * whose children were spliced into the box tree in place --
		 * the incremental path builds each new child and appends it
		 * (`BUILT <BUTTON.fitem>`), it does not rebuild the parent --
		 * keeps that unclosed marker, and the marker's own width is
		 * 0. Reporting it says "this element is empty", which is a
		 * lie the page then acts on rather than a number one frame
		 * late.
		 *
		 * photopea.com's menu bar is the case: `<span>` created
		 * empty, appended to the top bar, its nine menu buttons put
		 * in afterwards -- and the bar decides whether About /
		 * Report a bug / Learn / Blog / API fit beside the menus from
		 * this one width. Zero means "all the room in the world", so
		 * all five stayed on a bar with no space for them.
		 *
		 * The DOM has what the box tree lost. */
		if (box->node == NULL) {
			return false;
		}

		nsk_dom_run_union(box->node, &rx0, &ry0, &rx1, &ry1, &any, 0);
		if (any == false) {
			return false;	/* genuinely empty: the caller's 0 */
		}

		*x = rx0;
		*y = ry0;
		*w = rx1 - rx0;
		*h = ry1 - ry0;

		return true;
	}

	/* A block inside the inline splits the run: the rest of it, tail
	 * text and inline-end, is in a later inline container. The block
	 * itself is not one of the inline's fragments -- Chrome leaves it
	 * out of the rect -- so box_inline_run_next() stepping over it is
	 * exactly right. Edges are absolute: no offsets needed. */
	split = box_inline_run_is_split(box);
	for (b = box; b != NULL;
	     b = split ? box_inline_run_next(b, NULL, NULL) : b->next) {
		int bx0, by0, bx1, by1;

		if (b->type != BOX_FLOAT_LEFT && b->type != BOX_FLOAT_RIGHT &&
		    nsk_box_unlaid(b) == false &&
		    nsk_box_border_edges(b, &bx0, &by0, &bx1, &by1)) {
			if (any == false) {
				rx0 = bx0;
				ry0 = by0;
				rx1 = bx1;
				ry1 = by1;
				any = true;
			} else {
				if (bx0 < rx0)
					rx0 = bx0;
				if (by0 < ry0)
					ry0 = by0;
				if (bx1 > rx1)
					rx1 = bx1;
				if (by1 > ry1)
					ry1 = by1;
			}
		}

		if (b == box->inline_end) {
			break;
		}
	}

	if (any == false) {
		return false;
	}

	*x = rx0;
	*y = ry0;
	*w = rx1 - rx0;
	*h = ry1 - ry0;

	return true;
}

/* An absolute CSS length in whole device px, or refusal.
 *
 * The synthesiser below answers only when the number is beyond doubt, so
 * anything that needs more context than the style itself -- %, em-family,
 * viewport units, keywords -- returns false and the caller falls back to the
 * honest zeros.
 */
static bool nsk_abs_px(const css_computed_style *style,
		       const css_unit_ctx *uctx,
		       css_fixed len, css_unit unit, int *out)
{
	switch (unit) {
	case CSS_UNIT_PX:
	case CSS_UNIT_IN:
	case CSS_UNIT_CM:
	case CSS_UNIT_MM:
	case CSS_UNIT_PT:
	case CSS_UNIT_PC:
	case CSS_UNIT_Q:
		*out = FIXTOINT(css_unit_len2device_px(style, uctx,
						       len, unit));
		return true;
	default:
		return false;
	}
}

/* One edge's padding + border contribution to the border box, in px. */
static bool nsk_pad_border_px(const css_computed_style *cs,
	const css_unit_ctx *uctx,
	uint8_t (*pad)(const css_computed_style *, css_fixed *, css_unit *),
	uint8_t (*bstyle)(const css_computed_style *),
	uint8_t (*bwidth)(const css_computed_style *, css_fixed *, css_unit *),
	int *out)
{
	css_fixed len;
	css_unit unit;
	int px, b = 0;
	uint8_t t;

	if (pad(cs, &len, &unit) != CSS_PADDING_SET ||
	    !nsk_abs_px(cs, uctx, len, unit, &px) || px < 0)
		return false;

	t = bstyle(cs);
	if (t != CSS_BORDER_STYLE_NONE && t != CSS_BORDER_STYLE_HIDDEN) {
		if (bwidth(cs, &len, &unit) != CSS_BORDER_WIDTH_WIDTH ||
		    !nsk_abs_px(cs, uctx, len, unit, &b) || b < 0)
			return false;
	}

	*out = px + b;
	return true;
}

/* ColibriOS: answer a parse-time measurement from computed style alone,
 * without any layout.
 *
 * techpowerup.com's bot wall appends `position:fixed;top:10px;left:10px;
 * width:50px;height:50px` to the body from an inline script, reads the
 * element's boundingClientRect through an IntersectionObserver, and POSTs the
 * numbers to /verify BEFORE the document finishes loading. The port does not
 * box anything until CONTENT_STATUS_READY, so that read came back all zeros
 * and the wall called us a bot. The premature-measure resize re-fire does not
 * help it: the probe is one-shot and the answer has left the machine before
 * the first layout runs.
 *
 * An element whose width and height are explicit absolute lengths is
 * measurable without layout, and a fixed one's top/left are too (they are
 * viewport offsets). So -- only before the first layout has ever run, when
 * the alternative answer is a known-wrong zero -- run the ordinary style
 * selection for the node (html_box_get_style: author sheets present so far
 * plus the inline attribute) and compute the border box from the computed
 * values. Anything that would need layout after all bails back to zeros:
 * auto/%/em/keyword sizes, absolute positioning (containing block unknown),
 * transforms, inline display (width does not apply). For an in-flow element
 * the OFFSET still needs layout, so x/y stay 0 -- exactly what was reported
 * before; only the size is new information. A conservative bail is
 * invisible, a wrong number is a lie. Everything after the first layout is
 * answered by real boxes and never reaches this.
 *
 * The style comes from html_computed_style_for_node(): before conversion it
 * selects against the provisional probe context (the sheets that HAVE
 * arrived), resolves the parent and root chain, checks the node is actually
 * connected, and caches the result on the node -- the same answer a
 * getComputedStyle() at this moment gives. The content's real select_ctx
 * does not exist until conversion, which is why selecting against it here
 * answered nothing at all.
 *
 * tests/fixedrect.html's two DURING PARSE rows are this synthesis.
 */
/* A replaced element: width/height apply to it even at display:inline, which
 * is what an <svg width=42 height=42> or an <img width= height=> is when a
 * script measures it straight after inserting it. Tag name only -- what the
 * box tree would do with it is exactly the layout this path exists to avoid. */
/* Case-insensitive tag-name test. */
static bool nsk_node_name_is(dom_node *node, const char *tag)
{
	dom_string *name = NULL;
	size_t len = strlen(tag);
	bool hit;

	if (dom_node_get_node_name(node, &name) != DOM_NO_ERR || name == NULL)
		return false;
	hit = dom_string_byte_length(name) == len &&
		strncasecmp(dom_string_data(name), tag, len) == 0;
	dom_string_unref(name);
	return hit;
}

static bool nsk_is_replaced_tag(dom_node *node)
{
	static const char *const tags[] = {
		"svg", "img", "canvas", "video", "iframe", "embed", "object"
	};
	dom_string *name = NULL;
	const char *nm;
	size_t i, len;
	bool hit = false;

	if (dom_node_get_node_name(node, &name) != DOM_NO_ERR || name == NULL)
		return false;
	nm = dom_string_data(name);
	len = dom_string_byte_length(name);
	for (i = 0; i < sizeof(tags) / sizeof(tags[0]); i++) {
		if (len == strlen(tags[i]) && strncasecmp(nm, tags[i], len) == 0) {
			hit = true;
			break;
		}
	}
	dom_string_unref(name);
	return hit;
}

static bool nsk_parse_time_style_rect(dom_node *node,
				      int *x, int *y, int *w, int *h);

/* ColibriOS: the viewBox aspect ratio of an <svg>, if it states one.
 *
 * An svg with a viewBox and only one stated length gets the other from the
 * ratio -- that is the whole of CSS sizing's "intrinsic aspect ratio" rule for
 * this case, and it needs no layout. */
static bool nsk_svg_viewbox_ratio(dom_node *node, double *vw, double *vh)
{
	dom_string *name = NULL, *attr = NULL;
	double v[4];
	const char *s, *end;
	int i = 0;
	bool ok = false;

	if (dom_string_create((const uint8_t *)"viewBox", 7, &name) != DOM_NO_ERR)
		return false;
	if (dom_element_get_attribute((dom_element *)node, name, &attr) !=
			DOM_NO_ERR || attr == NULL) {
		dom_string_unref(name);
		return false;
	}

	s = dom_string_data(attr);
	end = s + dom_string_byte_length(attr);
	while (i < 4 && s < end) {
		char *stop = NULL;
		char buf[64];
		size_t n = (size_t) (end - s);

		if (n >= sizeof(buf))
			n = sizeof(buf) - 1;
		memcpy(buf, s, n);
		buf[n] = '\0';
		v[i] = strtod(buf, &stop);
		if (stop == buf)
			break;
		s += (stop - buf);
		while (s < end && (isspace((unsigned char)*s) || *s == ','))
			s++;
		i++;
	}

	if (i == 4 && v[2] > 0.0 && v[3] > 0.0) {
		/* As doubles: a viewBox of "0 0 0.5 1" truncated to a 0
		 * width and divided by it; "1.5 1" came out square. */
		*vw = v[2];
		*vh = v[3];
		ok = true;
	}

	dom_string_unref(attr);
	dom_string_unref(name);
	return ok;
}

/* ColibriOS: content box of this node's PARENT, derived the same style-only
 * way, so a child sized as a fraction of it can be answered without layout.
 *
 * Depth-capped rather than unbounded: this climbs the DOM, and a page that
 * measures in a loop must not pay for the whole ancestry on every read. */
static bool nsk_pt_parent_content(dom_node *node, int *cw, int *ch)
{
	static int depth = 0;
	dom_node *parent = NULL;
	const css_computed_style *pcs;
	html_content *htmlc;
	int px, py, pw, ph, e1, e2;
	bool ok;

	if (depth >= 8)
		return false;
	if (dom_node_get_parent_node(node, &parent) != DOM_NO_ERR ||
	    parent == NULL)
		return false;

	depth++;
	ok = nsk_parse_time_style_rect(parent, &px, &py, &pw, &ph);
	depth--;

	if (!ok) {
		/* A wrapper with a stated width and an auto height -- the
		 * commonest icon shape there is -- has no full rect, but its
		 * WIDTH is still stated, and an svg with a viewBox needs only
		 * that. Height stays unknown (-1) and the caller fills it in
		 * from the ratio. */
		const css_computed_style *wcs = html_computed_style_for_node(parent);
		html_content *whtmlc = nsk_node_content(parent);
		css_fixed wlen;
		css_unit wunit;
		int wpx;

		if (wcs == NULL || whtmlc == NULL ||
		    css_computed_width(wcs, &wlen, &wunit) != CSS_WIDTH_SET ||
		    !nsk_abs_px(wcs, &whtmlc->unit_len_ctx, wlen, wunit, &wpx) ||
		    wpx < 0) {
			dom_node_unref(parent);
			return false;
		}

		if (css_computed_box_sizing(wcs) == CSS_BOX_SIZING_BORDER_BOX) {
			int b1, b2;

			if (!nsk_pad_border_px(wcs, &whtmlc->unit_len_ctx,
					css_computed_padding_left,
					css_computed_border_left_style,
					css_computed_border_left_width, &b1) ||
			    !nsk_pad_border_px(wcs, &whtmlc->unit_len_ctx,
					css_computed_padding_right,
					css_computed_border_right_style,
					css_computed_border_right_width, &b2)) {
				dom_node_unref(parent);
				return false;
			}
			wpx -= b1 + b2;
			if (wpx < 0) {
				dom_node_unref(parent);
				return false;
			}
		}

		dom_node_unref(parent);
		*cw = wpx;
		*ch = -1;
		return true;
	}

	/* nsk_parse_time_style_rect() hands back a BORDER box; a child's
	 * percentage or `auto` resolves against the CONTENT box. */
	pcs = html_computed_style_for_node(parent);
	htmlc = nsk_node_content(parent);
	if (pcs == NULL || htmlc == NULL) {
		dom_node_unref(parent);
		return false;
	}

	if (!nsk_pad_border_px(pcs, &htmlc->unit_len_ctx,
			css_computed_padding_left,
			css_computed_border_left_style,
			css_computed_border_left_width, &e1) ||
	    !nsk_pad_border_px(pcs, &htmlc->unit_len_ctx,
			css_computed_padding_right,
			css_computed_border_right_style,
			css_computed_border_right_width, &e2)) {
		dom_node_unref(parent);
		return false;
	}
	pw -= e1 + e2;

	if (!nsk_pad_border_px(pcs, &htmlc->unit_len_ctx,
			css_computed_padding_top,
			css_computed_border_top_style,
			css_computed_border_top_width, &e1) ||
	    !nsk_pad_border_px(pcs, &htmlc->unit_len_ctx,
			css_computed_padding_bottom,
			css_computed_border_bottom_style,
			css_computed_border_bottom_width, &e2)) {
		dom_node_unref(parent);
		return false;
	}
	ph -= e1 + e2;

	dom_node_unref(parent);

	if (pw < 0 || ph < 0)
		return false;

	*cw = pw;
	*ch = ph;
	return true;
}

static bool nsk_parse_time_style_rect(dom_node *node,
				      int *x, int *y, int *w, int *h)
{
	html_content *htmlc;
	const css_computed_style *cs;
	const css_unit_ctx *uctx;
	css_fixed len;
	css_unit unit;
	uint8_t pos, t;
	int width = 0, height = 0, left = 0, top = 0, tmp;

	htmlc = nsk_node_content(node);
	if (htmlc == NULL || htmlc->kos_ever_had_layout) {
		return false;
	}

	/* TEMPORARY (parse-time cascade survey). */
	htmlc->kos_pt_geo_reads++;

	{
		dom_node_type type;

		if (dom_node_get_node_type(node, &type) != DOM_NO_ERR ||
		    type != DOM_ELEMENT_NODE)
			return false;
	}

	/* An ancestor hidden by its inline style takes the subtree with it;
	 * a sheet-hidden ancestor is out of reach here -- one more
	 * conservative-in-the-wrong-direction miss, not a lie. Detached
	 * nodes are html_computed_style_for_node()'s own gate. */
	{
		dom_node *cur = NULL, *parent = NULL;

		if (dom_node_get_parent_node(node, &cur) != DOM_NO_ERR)
			return false;
		while (cur != NULL) {
			if (nsk_inline_display_none(cur)) {
				dom_node_unref(cur);
				return false;
			}
			if (dom_node_get_parent_node(cur, &parent) != DOM_NO_ERR)
				parent = NULL;
			dom_node_unref(cur);
			cur = parent;
			parent = NULL;
		}
	}

	cs = html_computed_style_for_node(node);
	if (cs == NULL)
		return false;

	uctx = &htmlc->unit_len_ctx;

	/* display:none is unrendered (zeros are right); a plain inline
	 * ignores width/height entirely -- unless it is replaced, where they
	 * are the whole story: html5test's svg.inline probe appends
	 * <svg width=42 height=42> and reads gBCR at once (tests/svginline.html
	 * rows 5-11), and the presentational hint has already put 42px into
	 * the computed width/height by the time this selects. */
	switch (css_computed_display(cs, nsk_is_root_element(node))) {
	case CSS_DISPLAY_BLOCK:
	case CSS_DISPLAY_INLINE_BLOCK:
	case CSS_DISPLAY_FLEX:
	case CSS_DISPLAY_INLINE_FLEX:
	case CSS_DISPLAY_GRID:
	case CSS_DISPLAY_INLINE_GRID:
		break;
	case CSS_DISPLAY_INLINE:
		if (!nsk_is_replaced_tag(node))
			return false;
		break;
	default:
		return false;
	}

	{
		const css_computed_transform_item *items;

		if (css_computed_transform(cs, &items) != CSS_TRANSFORM_NONE)
			return false;
	}

	/* An <svg> states its size far less often than it inherits one: the
	 * microsoft.com/tests/svgicon.html shape is `<span style=18x18><svg
	 * viewBox=...>`, where the svg is `auto` -- which for a replaced
	 * element with no intrinsic size means 100% of its containing block,
	 * not zero. Resolving that against the parent's own style-derived
	 * content box needs no layout, so the icon measures 18x18 at parse
	 * time instead of 0x0 (which a page then latches; see the airbnb note
	 * in nsk_box_for_measure). Everything else still bails to zeros.
	 *
	 * Only <svg>: for an ordinary block `auto` means "fill the line box
	 * after margins", and that IS layout. */
	{
		bool is_svg = nsk_node_name_is(node, "svg");
		bool wset = false, hset = false, have_cb = false;
		int cw = 0, ch = 0;
		double vbw = 0, vbh = 0;

		if (css_computed_width(cs, &len, &unit) == CSS_WIDTH_SET) {
			if (nsk_abs_px(cs, uctx, len, unit, &width) &&
			    width >= 0) {
				wset = true;
			} else if (is_svg && unit == CSS_UNIT_PCT) {
				have_cb = have_cb ||
					nsk_pt_parent_content(node, &cw, &ch);
				if (have_cb) {
					width = (int) (FIXTOFLT(len) * cw / 100);
					wset = width >= 0;
				}
			}
		} else if (is_svg) {
			have_cb = have_cb ||
				nsk_pt_parent_content(node, &cw, &ch);
			if (have_cb) {
				width = cw;
				wset = true;
			}
		}

		if (css_computed_height(cs, &len, &unit) == CSS_HEIGHT_SET) {
			if (nsk_abs_px(cs, uctx, len, unit, &height) &&
			    height >= 0) {
				hset = true;
			} else if (is_svg && unit == CSS_UNIT_PCT) {
				have_cb = have_cb ||
					nsk_pt_parent_content(node, &cw, &ch);
				/* ch < 0: the parent's height is auto, so a
				 * percentage of it is not a number yet. */
				if (have_cb && ch >= 0) {
					height = (int) (FIXTOFLT(len) * ch / 100);
					hset = height >= 0;
				}
			}
		} else if (is_svg) {
			have_cb = have_cb ||
				nsk_pt_parent_content(node, &cw, &ch);
			if (have_cb && ch >= 0) {
				height = ch;
				hset = true;
			}
		}

		/* One side known and a viewBox: the other follows from the
		 * ratio. */
		if (is_svg && wset != hset &&
		    nsk_svg_viewbox_ratio(node, &vbw, &vbh)) {
			if (wset)
				height = (int) (width * vbh / vbw);
			else
				width = (int) (height * vbw / vbh);
			wset = hset = true;
		}

		if (!wset || !hset)
			return false;
	}

	t = css_computed_max_width(cs, &len, &unit);
	if (t == CSS_MAX_WIDTH_SET) {
		if (!nsk_abs_px(cs, uctx, len, unit, &tmp))
			return false;
		if (width > tmp)
			width = tmp;
	} else if (t != CSS_MAX_WIDTH_NONE) {
		return false;
	}
	t = css_computed_max_height(cs, &len, &unit);
	if (t == CSS_MAX_HEIGHT_SET) {
		if (!nsk_abs_px(cs, uctx, len, unit, &tmp))
			return false;
		if (height > tmp)
			height = tmp;
	} else if (t != CSS_MAX_HEIGHT_NONE) {
		return false;
	}
	t = css_computed_min_width(cs, &len, &unit);
	if (t == CSS_MIN_WIDTH_SET) {
		if (!nsk_abs_px(cs, uctx, len, unit, &tmp))
			return false;
		if (width < tmp)
			width = tmp;
	} else if (t != CSS_MIN_WIDTH_AUTO) {
		return false;
	}
	t = css_computed_min_height(cs, &len, &unit);
	if (t == CSS_MIN_HEIGHT_SET) {
		if (!nsk_abs_px(cs, uctx, len, unit, &tmp))
			return false;
		if (height < tmp)
			height = tmp;
	} else if (t != CSS_MIN_HEIGHT_AUTO) {
		return false;
	}

	/* The computed width/height are the content box unless box-sizing
	 * says otherwise; gBCR reports the border box. */
	if (css_computed_box_sizing(cs) != CSS_BOX_SIZING_BORDER_BOX) {
		int e1, e2;

		if (!nsk_pad_border_px(cs, uctx, css_computed_padding_left,
				css_computed_border_left_style,
				css_computed_border_left_width, &e1) ||
		    !nsk_pad_border_px(cs, uctx, css_computed_padding_right,
				css_computed_border_right_style,
				css_computed_border_right_width, &e2))
			return false;
		width += e1 + e2;

		if (!nsk_pad_border_px(cs, uctx, css_computed_padding_top,
				css_computed_border_top_style,
				css_computed_border_top_width, &e1) ||
		    !nsk_pad_border_px(cs, uctx, css_computed_padding_bottom,
				css_computed_border_bottom_style,
				css_computed_border_bottom_width, &e2))
			return false;
		height += e1 + e2;
	}

	pos = css_computed_position(cs);
	if (pos == CSS_POSITION_FIXED) {
		/* Border box top-left = specified inset + margin, from the
		 * viewport. auto insets need the static position, i.e. a
		 * layout. */
		if (css_computed_top(cs, &len, &unit) != CSS_TOP_SET ||
		    !nsk_abs_px(cs, uctx, len, unit, &top))
			return false;
		if (css_computed_left(cs, &len, &unit) != CSS_LEFT_SET ||
		    !nsk_abs_px(cs, uctx, len, unit, &left))
			return false;
		if (css_computed_margin_top(cs, &len, &unit) != CSS_MARGIN_SET ||
		    !nsk_abs_px(cs, uctx, len, unit, &tmp))
			return false;
		top += tmp;
		if (css_computed_margin_left(cs, &len, &unit) != CSS_MARGIN_SET ||
		    !nsk_abs_px(cs, uctx, len, unit, &tmp))
			return false;
		left += tmp;
	} else if (pos == CSS_POSITION_ABSOLUTE) {
		/* The containing block is unknown without layout. */
		return false;
	}
	/* else in-flow: the offset genuinely needs layout, so 0,0 -- the
	 * same numbers as before this synthesis; the size is what's new. */

	/* HUNTING (techpowerup bot wall): prove on the device that the probe
	 * was answered from here rather than by a real box. */
	{
		extern void nsk_log(const char *);
		static int budget = 8;

		if (budget > 0) {
			char b[96];

			budget--;
			snprintf(b, sizeof(b),
				 "SYNTHRECT pos=%d %d,%d %dx%d\n",
				 (int) pos, left, top, width, height);
			nsk_log(b);
		}
	}

	*x = left;
	*y = top;
	*w = width;
	*h = height;
	htmlc->kos_pt_geo_synth++;

	return true;
}

/* ColibriOS: border box of a node's box, in document coordinates.
 *
 * See nsk_box_border_edges() for the conversion out of struct box, and
 * nsk_inline_run_box() for why an inline element needs more than one box.
 *
 * Everything the CSSOM-view getters expose is this box -- offsetLeft/offsetTop
 * are measured from the border edge and offsetWidth/offsetHeight are the
 * border-box size, which is what makes offsetWidth === gBCR().width in a real
 * browser -- so the conversion lives here once and all of them share it.
 *
 * Returns false when the node has no box: not laid out yet, or display:none.
 * All four outputs are zero then, which is the right answer for an element
 * that is not rendered.
 */
bool nsk_border_box(dom_node *node, int *x, int *y, int *w, int *h)
{
	struct box *box;
	int x0, y0, x1, y1;

	*x = 0;
	*y = 0;
	*w = 0;
	*h = 0;

	/* Asking where something is is the point at which the box tree has to
	 * agree with the DOM. A mutation only schedules a re-box, so without
	 * this the answer describes the page as it was before the script's own
	 * change -- and an element the script has just inserted has no box at
	 * all, so every measurement of it reads back zero.
	 *
	 * Popper measures the popup it has just appended and positions it from
	 * those numbers, which is why Gitea's dropdowns and the clone panel
	 * opened in the wrong place: the offsets were computed against a
	 * zero-sized popup. */
	{
		/* Before the first layout the answer may come from a style
		 * selection with no box behind it (nsk_parse_time_style_rect
		 * below), and that selection sees only the sheets that have
		 * COMPILED. An inline <style> the parser has just closed has
		 * not: html_css_update_style() marks its slot modified and
		 * schedules the compile on a 0 ms timer, which cannot fire
		 * while the inline <script> asking is still on the stack. So
		 * tests/fixedrect.html's `#static{width:50px;height:50px}`
		 * was absent from the cascade, the width came back auto, and
		 * the synthesis bailed to 0x0 while the fixed div next to it
		 * -- sized by its style ATTRIBUTE, which needs no sheet --
		 * measured fine. getComputedStyle() already pays this same
		 * synchronous flush (CSSStyleDeclaration.bnd); a geometry
		 * read at parse time is the same question. Cheap once nothing
		 * is pending: one pass over the slot table. */
		struct html_content *pre = nsk_node_content(node);

		if (pre != NULL && pre->kos_ever_had_layout == false)
			html_css_flush_pending_styles(pre);
	}
	box = nsk_box_for_measure(node);
	nsk_rootchild_trace(node, "border", box);

	if (box == NULL) {
		/* No box because nothing has been boxed yet? An element with
		 * explicit absolute geometry can still be answered from its
		 * computed style -- see nsk_parse_time_style_rect(). */
		return nsk_parse_time_style_rect(node, x, y, w, h);
	}

	if (nsk_inline_run_box(box, x, y, w, h)) {
		return true;
	}

	/* An inline whose run has no end marker, whose element HAS children,
	 * and not one of those children is boxed. The box tree is behind the
	 * DOM -- and nothing in it says so: the flush above found
	 * `kos_reconvert_pending` clear and returned `nopend`, while the
	 * notes for those children were sitting in the incremental queue and
	 * were serviced (`BUILT <BUTTON.fitem>` x8) the moment this read
	 * returned.
	 *
	 * Answering from the marker means answering 0 for an element that is
	 * about to be 449px wide, and 0 is not a stale number the page will
	 * correct on the next frame -- photopea.com's top bar reads it once,
	 * decides About/Report a bug/Learn/Blog/API fit, and never asks
	 * again.
	 *
	 * So force the rebuild, through the same budgeted path and the same
	 * livelock guard the no-box case already uses, and ask again. */
	if (box->type == BOX_INLINE && box->inline_end == NULL &&
	    box->node != NULL && nsk_measure_passive == false &&
	    nsk_dom_child_boxes_missing(box->node)) {
		html_content *htmlc = nsk_node_content(node);

		if (htmlc != NULL &&
		    html_kos_nobox_hopeless(htmlc, node) == false) {
			struct box *fresh;

			if (html_kos_flush_reconvert_nobox(htmlc) == false) {
				/* It refuses when nothing is PENDING, and
				 * nothing is: the notes for those children
				 * were taken and answered by BUILDING each of
				 * them in place, which puts their boxes in the
				 * tree without ever rebuilding this inline --
				 * so the run stays unclosed and, on the read
				 * that matters, the children are not boxed
				 * yet either. The tree is behind the DOM with
				 * nothing in it saying so, which is the one
				 * case the pending flag cannot answer.
				 * Rebuild now; the per-node failure cap above
				 * is what keeps a page that measures in a
				 * loop from living here. */
				html_kos_reconvert_now(htmlc);
			}

			fresh = box_for_node(node);
			html_kos_nobox_result(htmlc, node, fresh != NULL &&
					fresh->inline_end != NULL);

			if (fresh != NULL &&
			    nsk_inline_run_box(fresh, x, y, w, h)) {
				return true;
			}
			if (fresh != NULL) {
				box = fresh;
			}
		}
	}

	if (nsk_box_border_edges(box, &x0, &y0, &x1, &y1) == false) {
		/* Placeable only once the pending reflow has run; until then
		 * this element is as unrendered as one with no box. */
		return false;
	}

	*x = x0;
	*y = y0;
	*w = x1 - x0;
	*h = y1 - y0;

	return true;
}

/* ColibriOS: a DOMRect, shared by getBoundingClientRect() and
 * getClientRects(). The eight members are own properties, on the polyfill's
 * DOMRect prototype: `r instanceof DOMRect` is what positioning libraries
 * branch on, and toJSON()/structuredClone() reach it through the prototype. */
JSValue nsk_dom_rect(JSContext *ctx, int left, int top, int width, int height)
{
	jsthread *t = nsq_thread(ctx);
	JSValue o;

	if (t != NULL && JS_IsObject(t->domrect_proto)) {
		o = JS_NewObjectProto(ctx, t->domrect_proto);
	} else {
		o = JS_NewObject(ctx);
	}
	if (JS_IsException(o)) {
		return o;
	}
	JS_DefinePropertyValueStr(ctx, o, "left", JS_NewInt32(ctx, left),
				  JS_PROP_C_W_E);
	JS_DefinePropertyValueStr(ctx, o, "top", JS_NewInt32(ctx, top),
				  JS_PROP_C_W_E);
	JS_DefinePropertyValueStr(ctx, o, "right",
				  JS_NewInt32(ctx, left + width), JS_PROP_C_W_E);
	JS_DefinePropertyValueStr(ctx, o, "bottom",
				  JS_NewInt32(ctx, top + height), JS_PROP_C_W_E);
	JS_DefinePropertyValueStr(ctx, o, "width", JS_NewInt32(ctx, width),
				  JS_PROP_C_W_E);
	JS_DefinePropertyValueStr(ctx, o, "height", JS_NewInt32(ctx, height),
				  JS_PROP_C_W_E);
	JS_DefinePropertyValueStr(ctx, o, "x", JS_NewInt32(ctx, left),
				  JS_PROP_C_W_E);
	JS_DefinePropertyValueStr(ctx, o, "y", JS_NewInt32(ctx, top),
				  JS_PROP_C_W_E);
	return o;
}

/* ColibriOS: the padding box, which is what the client* getters report.
 *
 * clientWidth/clientHeight are content plus padding, borders excluded, MINUS
 * any scrollbar: layout does not draw the bar outside the box, it takes the
 * strip out of the box by adding SCROLLBAR_WIDTH to padding[RIGHT] /
 * padding[BOTTOM] (layout_block_add_scrollbar()), so the raw padding sum
 * includes the bar and has to give it back here.
 *
 * Reporting it was not a rounding matter: offsetWidth comes from the same
 * padding sum plus borders, so `offsetWidth - clientWidth` -- the way every
 * script on the web asks how wide a scrollbar is -- answered 0 on a browser
 * whose bars are 16px wide and take space. A page that believes it has
 * overlay scrollbars leaves out the compensation it would otherwise make for
 * them; linux.org's nav is one, and the 16px it did not subtract from the
 * nav strip's margin pushed Log in / Register / Search a scrollbar below the
 * menu they sit beside.
 *
 * clientTop/clientLeft are the top and left border widths, which is what makes
 * the classic gBCR().top + clientTop conversion work.
 *
 * Returns false when the node has no box (display:none, or not laid out),
 * leaving every output zero: the correct answer for an unrendered element.
 */
/* DIAGNOSTIC (apple.com 2026-09-09): a geometry read on a direct child of
 * <html>. Its viewport probe -- a fixed 100vh div appended to
 * documentElement -- measured 0 in the guest with the document still
 * LOADING (its first conversion never finishing behind a held data: object)
 * and every re-box going through the provisional branch; the same read
 * after DONE gives 637. Root-child reads are rare, so this is unbudgeted
 * apart from a per-process cap that no ordinary page approaches: it names
 * the box the measurement got, or that it got none, with the content state
 * around it. */
static void nsk_rootchild_trace(dom_node *node, const char *what,
				struct box *box)
{
	extern void nsk_log(const char *);
	static int budget = 400;
	dom_node *parent = NULL;
	dom_string *nm = NULL;
	html_content *htmlc;
	bool root_child = false;
	char b[224];

	if (budget <= 0 || node == NULL) {
		return;
	}
	if (dom_node_get_parent_node(node, &parent) != DOM_NO_ERR ||
	    parent == NULL) {
		return;
	}
	root_child = nsk_is_root_element(parent);
	dom_node_unref(parent);
	if (!root_child) {
		return;
	}

	budget--;
	htmlc = nsk_node_content(node);
	dom_node_get_node_name(node, &nm);
	if (box == NULL) {
		snprintf(b, sizeof(b),
			 "ROOTMEAS %s <%.16s> box=NULL raw=%p status=%d "
			 "pending=%d inconv=%d reflow=%d prov=%d ever=%d "
			 "avail=%dx%d vpH=%d\n",
			 what, nm ? dom_string_data(nm) : "?",
			 (void *) box_for_node(node),
			 htmlc ? (int) content__get_status(&htmlc->base) : -1,
			 htmlc ? (int) htmlc->kos_reconvert_pending : -1,
			 htmlc ? (int) (htmlc->box_conversion_context != NULL) : -1,
			 htmlc ? (int) htmlc->reflowing : -1,
			 htmlc ? (int) htmlc->kos_provisional_layout : -1,
			 htmlc ? (int) htmlc->kos_ever_had_layout : -1,
			 htmlc ? htmlc->base.available_width : -1,
			 htmlc ? htmlc->base.available_height : -1,
			 htmlc ? htmlc->layout_viewport_height : -1);
	} else {
		snprintf(b, sizeof(b),
			 "ROOTMEAS %s <%.16s> box=%p type=%d x=%d y=%d w=%d "
			 "h=%d pad=%d/%d unlaid=%d status=%d pending=%d "
			 "prov=%d avail=%dx%d vpH=%d\n",
			 what, nm ? dom_string_data(nm) : "?",
			 (void *) box, (int) box->type, box->x, box->y,
			 box->width, box->height, box->padding[TOP],
			 box->padding[BOTTOM], (int) nsk_box_unlaid(box),
			 htmlc ? (int) content__get_status(&htmlc->base) : -1,
			 htmlc ? (int) htmlc->kos_reconvert_pending : -1,
			 htmlc ? (int) htmlc->kos_provisional_layout : -1,
			 htmlc ? htmlc->base.available_width : -1,
			 htmlc ? htmlc->base.available_height : -1,
			 htmlc ? htmlc->layout_viewport_height : -1);
	}
	nsk_log(b);
	if (nm != NULL) {
		dom_string_unref(nm);
	}
}

/* The strip layout took out of this box for one of its own scrollbars, on the
 * axis that bar runs across: SCROLLBAR_WIDTH of width for a vertical bar,
 * SCROLLBAR_WIDTH of height for a horizontal one, and 0 when the box has no
 * such bar. Mirrors html_box_scrollbar_gutter() in redraw.c, which takes the
 * same strip off the clip rectangle -- the two have to agree, or a script
 * measures a box the paint does not draw. */
static int nsk_box_scrollbar_gutter(const struct box *box, bool vertical)
{
	if (box_scrollbars_hidden(box)) {
		return 0;
	}
	return (vertical ? box->scroll_y : box->scroll_x) != NULL ?
			SCROLLBAR_WIDTH : 0;
}

bool nsk_padding_box(dom_node *node, int *left, int *top, int *w, int *h)
{
	struct box *box;

	*left = 0;
	*top = 0;
	*w = 0;
	*h = 0;

	box = nsk_box_for_measure(node);
	nsk_rootchild_trace(node, "padding", box);
	if (box == NULL) {
		return false;
	}

	/* The bars are made at the first redraw of the box, and the scrollbar
	 * probe below is younger than that: the page appends an offscreen
	 * `overflow: scroll` div, reads it, and removes it again without ever
	 * yielding to a paint. Make them here the same way nsk_box_scrollbar()
	 * does for scrollTop, and only for a box that could have one -- both
	 * axes visible is the overwhelming majority, and answers instantly. */
	if (box->scroll_x == NULL && box->scroll_y == NULL &&
			box->style != NULL) {
		enum css_overflow_e ox = box_used_overflow_x(box);
		enum css_overflow_e oy = box_used_overflow_y(box);

		if (ox == CSS_OVERFLOW_SCROLL || ox == CSS_OVERFLOW_AUTO ||
				oy == CSS_OVERFLOW_SCROLL ||
				oy == CSS_OVERFLOW_AUTO) {
			html_content *htmlc = nsk_node_content(node);

			if (htmlc != NULL) {
				box_ensure_scrollbars((struct content *) htmlc,
						box);
			}
		}
	}

	*left = box->border[LEFT].width;
	*top = box->border[TOP].width;
	*w = box->padding[LEFT] + box->width + box->padding[RIGHT] -
			nsk_box_scrollbar_gutter(box, true);
	*h = box->padding[TOP] + box->height + box->padding[BOTTOM] -
			nsk_box_scrollbar_gutter(box, false);

	return true;
}

/* The root element's client metrics are the VIEWPORT, not its own box: CSSOM
 * view special-cases it, and `document.documentElement.clientWidth` is the
 * single most common way a script asks how wide the window is. Reporting the
 * <html> box there instead would answer with the document height on a long
 * page -- so a lazy-loader comparing rect.top against it would decide every
 * image on the page was already on screen.
 *
 * Quirks mode moves the special case to <body>; NetSurf's box tree gives the
 * same answer for both here, so this does not distinguish them. */
bool nsk_is_root_element(dom_node *node)
{
	dom_document *doc = NULL;
	dom_element *root = NULL;
	bool is_root;
	dom_exception err;

	if (node == NULL) {
		return false;
	}

	err = dom_node_get_owner_document(node, &doc);
	if ((err != DOM_NO_ERR) || (doc == NULL)) {
		return false;
	}

	err = dom_document_get_document_element(doc, &root);
	dom_node_unref(doc);

	if ((err != DOM_NO_ERR) || (root == NULL)) {
		return false;
	}

	is_root = ((dom_node *)root == node);
	dom_node_unref(root);

	return is_root;
}

/* Is this node the document's <body>? */
bool nsk_is_body(dom_node *node)
{
	dom_string *name = NULL;
	bool is_body;

	if (node == NULL ||
	    dom_node_get_node_name(node, &name) != DOM_NO_ERR ||
	    name == NULL) {
		return false;
	}

	is_body = dom_string_caseless_isequal(name, corestring_dom_BODY);
	dom_string_unref(name);

	return is_body;
}

/* Viewport size in CSS pixels: the dimensions the last layout ran against,
 * the same source window.innerWidth/innerHeight use. */
int nsk_viewport(dom_node *node, bool vertical)
{
	html_content *htmlc = nsk_node_content(node);
	int v;

	if (htmlc == NULL) {
		return 0;
	}

	v = vertical ? htmlc->base.available_height
		     : htmlc->base.available_width;
	if (v <= 0) {
		v = FIXTOINT(vertical ? htmlc->media.height
				      : htmlc->media.width);
	}

	return v > 0 ? v : 0;
}

/* ColibriOS: the browser window a node belongs to, or NULL. */
struct browser_window *nsk_node_bw(dom_node *node)
{
	html_content *htmlc = nsk_node_content(node);

	return (htmlc == NULL) ? NULL : htmlc->bw;
}

/* ColibriOS: the scrollbar of a node's own box, or NULL if it does not scroll.
 *
 * Only a box with overflow:scroll/auto and something to scroll has one. Every
 * other element reports a scroll offset of zero and ignores writes, which is
 * what a browser does too.
 */
struct scrollbar *nsk_box_scrollbar(dom_node *node, bool vertical)
{
	html_content *htmlc = nsk_node_content(node);
	struct box *box;

	html_kos_flush_reconvert(htmlc);

	box = box_for_node(node);
	if (box == NULL) {
		return NULL;
	}

	/* The bars are normally made during the first redraw of the box, but a
	 * script can read and set scrollTop before the page has ever been
	 * painted -- a carousel setting its initial position at load time does
	 * exactly that -- and it would find nothing to scroll. */
	if (htmlc != NULL &&
	    ((vertical && box->scroll_y == NULL) ||
	     (!vertical && box->scroll_x == NULL))) {
		box_ensure_scrollbars((struct content *)htmlc, box);
	}

	return vertical ? box->scroll_y : box->scroll_x;
}

/* ColibriOS: the scrollable extent of a node's box, i.e. scrollWidth/Height.
 *
 * The descendant_* fields are the bounding box of everything painted inside,
 * relative to the box's content origin, so overflowing content shows up there
 * even when it is clipped. CSSOM-view defines the answer as at least the
 * padding box, which is what an element with nothing to scroll reports.
 *
 * Only the FAR edge counts. Content that overflows the near edge -- left in
 * ltr, top always -- cannot be scrolled to, so including it would report an
 * extent the scrollbar can never reach: a row of cards whose descendants
 * started 4px left of the content origin reported a scrollWidth 4px longer
 * than `max scrollLeft + clientWidth`. This is deliberately the same
 * expression box_handle_scrollbars() uses for the scrollbar's full size, so
 * the two cannot drift apart again.
 *
 * On an axis the box clips (overflow hidden/clip) its descendant_* hull stops
 * at its own border edge -- layout keeps clipped content out of every
 * ancestor's hull -- but scrollHeight still has to count that content:
 * see nsk_clipped_reach().
 */
/* ColibriOS: how far a clipping box's children reach along one axis, in the
 * frame of descendant_*1.
 *
 * Mirrors layout_update_descendant_bbox() for the one level that layout
 * skips on a clipped axis: a child that does not clip contributes its scroll
 * extent, a child that does contributes its border edge, fixed and unplaced
 * children nothing.
 *
 * OverlayScrollbars decides whether a viewport scrolls at all by reading
 * scrollHeight while the viewport is still `overflow-y: hidden`, and only
 * then switches it to `scroll`. open.spotify.com's main view (2263px of
 * shelves in a 483px viewport) measured 483, stayed hidden, and never got a
 * scrollbar or wheel scrolling.
 */
static int nsk_clipped_reach(const struct box *box, bool vertical)
{
	const struct box *child;
	int reach = vertical ? box->descendant_y1 : box->descendant_x1;
	int pass;

	for (pass = 0; pass < 2; pass++) {
		child = (pass == 0) ? box->children : box->float_children;
		for (; child != NULL;
		     child = (pass == 0) ? child->next : child->next_float) {
			int far;

			if (pass == 0 && (child->type == BOX_FLOAT_LEFT ||
					  child->type == BOX_FLOAT_RIGHT))
				continue;
			/* AUTO (INT_MIN): laid out but never placed */
			if (child->x == INT_MIN || child->y == INT_MIN)
				continue;
			if (child->style != NULL &&
			    css_computed_position(child->style) ==
					CSS_POSITION_FIXED)
				continue;

			if (vertical) {
				far = child->y;
				if (box_used_overflow_y(child) ==
						CSS_OVERFLOW_VISIBLE)
					far += child->scroll_y1;
				else
					far += child->height +
						child->padding[BOTTOM] +
						child->border[BOTTOM].width;
			} else {
				far = child->x;
				if (box_used_overflow_x(child) ==
						CSS_OVERFLOW_VISIBLE)
					far += child->scroll_x1;
				else
					far += child->width +
						child->padding[RIGHT] +
						child->border[RIGHT].width;
			}

			if (reach < far)
				reach = far;
		}
	}

	return reach;
}

int nsk_scroll_extent(dom_node *node, bool vertical)
{
	struct box *box;
	int padding, own, descendant, reach;
	enum css_overflow_e overflow;

	box = nsk_box_for_measure(node);
	if (box == NULL) {
		return 0;
	}

	overflow = vertical ? box_used_overflow_y(box) :
			box_used_overflow_x(box);
	if (overflow == CSS_OVERFLOW_HIDDEN || overflow == CSS_OVERFLOW_CLIP)
		reach = nsk_clipped_reach(box, vertical);
	else
		reach = vertical ? box->descendant_y1 : box->descendant_x1;

	/* descendant_*1 is seeded by layout_get_box_bbox() with the box's OWN
	 * border edge -- padding + content + padding + border -- and only
	 * grows past that when a child genuinely reaches further. So it is
	 * never smaller than `own`, and comparing it against the padding box
	 * (or adding the far padding again, which is already inside it) calls
	 * every bordered element overflowing: a plain 90px column with a 2px
	 * border and 4px paddings reported scrollWidth 104 against a
	 * clientWidth of 98, and scrollWidth > clientWidth is exactly the
	 * "does this scroll?" probe carousels and overflow detectors use.
	 * Only an extent beyond the border edge is real overflow; then the
	 * far padding scrolls into view after the content, per CSSOM. */
	if (vertical) {
		padding = box->padding[TOP] + box->height + box->padding[BOTTOM];
		own = padding + box->border[BOTTOM].width;
		descendant = reach + box->padding[BOTTOM];
	} else {
		padding = box->padding[LEFT] + box->width + box->padding[RIGHT];
		own = padding + box->border[RIGHT].width;
		descendant = reach + box->padding[RIGHT];
	}

	if (reach <= own)
		return padding;

	return (descendant > padding) ? descendant : padding;
}

/* ColibriOS: how much scrolling sits between a node and an ancestor.
 *
 * box_coords() answers in PAINTED coordinates: every ancestor's scrollbar
 * offset is subtracted, which is right for hit testing and for
 * getBoundingClientRect(). offsetLeft/offsetTop are not painted coordinates
 * -- CSSOM-view measures them from the offset parent's padding edge in the
 * layout frame, where scrolling a container in between has moved nothing.
 *
 * The two subtractions normally cancel, because the element and its offset
 * parent share the same scrolled ancestors. They do not when a scroll
 * container sits BETWEEN them, and that is exactly a carousel: Firework's
 * video strip on tomshardware.com is an `overflow-x` div inside the
 * positioned card, so once the strip was scrolled every tile reported
 * offsetLeft near zero. The widget's "next" arrow does
 * `strip.scrollLeft = tile.offsetLeft`, so it scrolled back to the start.
 *
 * Sums the offsets that have to be added back: those of the boxes from the
 * node's parent up to and including \a ancestor (to the root when \a ancestor
 * has no box, which is the "no offset parent" case).
 *
 * \param node      the element being measured
 * \param ancestor  its offset parent, or NULL for the document origin
 * \param dx,dy     receive the correction, 0 if either has no box
 */
void nsk_scroll_between(dom_node *node, dom_node *ancestor, int *dx, int *dy)
{
	struct box *box = box_for_node(node);
	struct box *stop = (ancestor != NULL) ? box_for_node(ancestor) : NULL;
	struct box *b;

	*dx = 0;
	*dy = 0;

	if (box == NULL) {
		return;
	}

	for (b = box->parent; b != NULL; b = b->parent) {
		*dx += scrollbar_get_offset(b->scroll_x);
		*dy += scrollbar_get_offset(b->scroll_y);
		if (b == stop) {
			break;
		}
	}
}

/* ColibriOS: read one axis of a node's scroll offset.
 *
 * The root element scrolls the VIEWPORT -- documentElement.scrollTop is the
 * page scroll, and that is how nearly every script reads it. <body> is not
 * special-cased: in standards mode a browser reports 0 for it and ignores
 * writes, and the common `body.scrollTop || documentElement.scrollTop` idiom
 * still lands on the right one.
 */
int nsk_scroll_offset(dom_node *node, bool vertical)
{
	struct scrollbar *bar;
	int sx = 0, sy = 0;

	if (nsk_is_root_element(node)) {
		struct browser_window *bw = nsk_node_bw(node);

		if (bw != NULL) {
			browser_window_get_scroll(bw, &sx, &sy);
		}
		return vertical ? sy : sx;
	}

	bar = nsk_box_scrollbar(node, vertical);

	return (bar == NULL) ? 0 : scrollbar_get_offset(bar);
}

/* ColibriOS: write one axis of a node's scroll offset. */
void nsk_scroll_to(dom_node *node, bool vertical, int value)
{
	struct scrollbar *bar;

	if (value < 0) {
		value = 0;
	}

	if (nsk_is_root_element(node)) {
		struct browser_window *bw = nsk_node_bw(node);
		int sx = 0, sy = 0;

		if (bw == NULL) {
			return;
		}
		browser_window_get_scroll(bw, &sx, &sy);
		if (vertical) {
			sy = value;
		} else {
			sx = value;
		}
		browser_window_set_scroll_offset(bw, sx, sy);
		return;
	}

	bar = nsk_box_scrollbar(node, vertical);

	/* HUNTING (paypal country selector: the region list does not scroll).
	 * A script scroll that finds no scrollbar is a silent no-op, and so is
	 * one aimed at an offset the box cannot reach -- both look identical
	 * from the page. Say which happened, and with what number.
	 *
	 * The list's scrollbar is missing because its box is 4728px tall, i.e.
	 * the full height of its content. In a real browser the same element is
	 * 24px: the chain is `<dialog class=glnv-modal-container>` with
	 * `height:90vh; display:flex` > `.glnv-modal-content{display:flex;
	 * flex-direction:column; overflow:hidden}` >
	 * `.glnv-country-selector-group{flex:1; overflow-y:auto}`, so the
	 * dialog's 90vh has to reach the group through a cross-axis stretch and
	 * then a flex-basis-0 shrink. One of those links is not passing the
	 * constraint on, and only the ancestors' used heights say which -- so
	 * walk them out, once, when a scroll finds nothing to move. */
	{
		extern void nsk_log(const char *);
		struct box *b = box_for_node(node);
		char s[220];

		snprintf(s, sizeof(s),
			 "SCRLSET axis=%c value=%d bar=%d box=%d h=%d sh=%d\n",
			 vertical ? 'y' : 'x', value, bar != NULL ? 1 : 0,
			 b != NULL ? 1 : 0,
			 b != NULL ? b->height : -1,
			 nsk_scroll_extent(node, vertical));
		nsk_log(s);

		if (bar == NULL) {
			struct box *anc = b;
			int level;

			for (level = 0; anc != NULL && level < 8;
			     anc = anc->parent, level++) {
				char cls[40] = "";
				char tag[16] = "";

				if (anc->node != NULL) {
					dom_string *v = NULL;

					if (dom_node_get_node_name(anc->node,
							&v) == DOM_NO_ERR &&
					    v != NULL) {
						snprintf(tag, sizeof(tag),
							 "%.15s",
							 dom_string_data(v));
						dom_string_unref(v);
						v = NULL;
					}
					if (dom_element_get_attribute(
						(dom_element *) anc->node,
						corestring_dom_class, &v) ==
						    DOM_NO_ERR && v != NULL) {
						snprintf(cls, sizeof(cls),
							 "%.39s",
							 dom_string_data(v));
						dom_string_unref(v);
					}
				}

				snprintf(s, sizeof(s),
					 "SCRLANC %d <%s> h=%d w=%d ovy=%d "
					 "type=%d cls=%s\n",
					 level, tag, anc->height, anc->width,
					 (int) box_used_overflow_y(anc),
					 (int) anc->type, cls);
				nsk_log(s);
			}
		}
	}

	if (bar != NULL) {
		struct box *box;

		scrollbar_set(bar, value, false);

		/* CSS Scroll Snap 1: a scroll ends at a snap position however
		 * it was started, script included. */
		box = box_for_node(node);
		if (box != NULL) {
			html_scroll_snap(box);
		}
	}
}

/* ColibriOS: one axis of scrollIntoView().
 *
 * \param  pos       near edge of the element, in document coordinates
 * \param  size      its size along this axis
 * \param  viewport  the viewport size along this axis
 * \param  scroll    the current scroll offset
 * \param  align     's'tart, 'c'enter, 'e'nd or 'n'earest
 * \return the scroll offset to move to
 */
int nsk_align_scroll(int pos, int size, int viewport, int scroll, char align)
{
	switch (align) {
	case 's':
		return pos;
	case 'e':
		return pos + size - viewport;
	case 'c':
		return pos + (size / 2) - (viewport / 2);
	default:
		/* nearest: scroll only as far as it takes to get the element
		 * on screen, and not at all if it already is. */
		if (pos < scroll) {
			return pos;
		}
		if (pos + size > scroll + viewport) {
			return pos + size - viewport;
		}
		return scroll;
	}
}

/* ColibriOS: read a scrollIntoView()/scrollTo() alignment out of an options
 * object property, defaulting to `dflt`. */
char nsk_align_option(JSContext *ctx, JSValueConst opts, const char *name,
		      char dflt)
{
	const char *s;
	char align = dflt;
	JSValue v;

	if (!JS_IsObject(opts)) {
		return dflt;
	}
	v = JS_GetPropertyStr(ctx, opts, name);
	if (JS_IsException(v)) {
		JS_FreeValue(ctx, JS_GetException(ctx));
		return dflt;
	}
	if (JS_IsString(v) && (s = JS_ToCString(ctx, v)) != NULL) {
		if (strcmp(s, "start") == 0) {
			align = 's';
		} else if (strcmp(s, "end") == 0) {
			align = 'e';
		} else if (strcmp(s, "center") == 0) {
			align = 'c';
		} else if (strcmp(s, "nearest") == 0) {
			align = 'n';
		}
		JS_FreeCString(ctx, s);
	}
	JS_FreeValue(ctx, v);
	return align;
}

/* Exported function, documented in nsk_boxmetrics.h */
void nsk_scroll_margins(dom_node *node, int margins[4])
{
	const css_computed_style *cs;
	struct html_content *htmlc;
	int side;

	margins[0] = margins[1] = margins[2] = margins[3] = 0;

	htmlc = nsk_node_content(node);
	cs = html_computed_style_for_node(node);
	if (htmlc == NULL || cs == NULL)
		return;

	for (side = 0; side < 4; side++) {
		css_fixed len = 0;
		css_unit unit = CSS_UNIT_PX;

		if (css_computed_scroll_margin(cs, side, &len, &unit) !=
				CSS_SCROLL_MARGIN_SET)
			continue;
		margins[side] = nscss_len2px_pct(cs, &htmlc->unit_len_ctx,
				len, unit, 0);
	}
}

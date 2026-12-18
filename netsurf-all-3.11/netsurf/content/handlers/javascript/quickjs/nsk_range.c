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
 * DOM Range geometry and text. See nsk_range.h for why this exists.
 */

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include <dom/dom.h>

#include "utils/log.h"
#include "utils/utf8.h"
#include "netsurf/layout.h"
#include "netsurf/plot_style.h"

#include "html/box.h"
#include "html/box_construct.h"
#include "html/box_inspect.h"
#include "html/font.h"
#include "html/private.h"

#include "javascript/quickjs/nsk_boxmetrics.h"
#include "javascript/quickjs/nsk_range.h"

/** deepest tree this will reason about; a boundary below it compares equal */
#define NSK_RANGE_MAX_DEPTH 256


/* exported function documented in nsk_range.h */
uint32_t nsk_node_length(dom_node *node)
{
	dom_node_type type = DOM_ELEMENT_NODE;
	dom_string *value = NULL;
	dom_node *child = NULL;
	uint32_t n = 0;

	if (node == NULL) {
		return 0;
	}

	if (dom_node_get_node_type(node, &type) != DOM_NO_ERR) {
		return 0;
	}

	if (type == DOM_TEXT_NODE || type == DOM_COMMENT_NODE ||
	    type == DOM_CDATA_SECTION_NODE ||
	    type == DOM_PROCESSING_INSTRUCTION_NODE) {
		if (dom_node_get_node_value(node, &value) != DOM_NO_ERR ||
		    value == NULL) {
			return 0;
		}
		n = (uint32_t)dom_string_length(value);
		dom_string_unref(value);
		return n;
	}

	if (dom_node_get_first_child(node, &child) != DOM_NO_ERR) {
		return 0;
	}
	while (child != NULL) {
		dom_node *next = NULL;

		n++;
		if (dom_node_get_next_sibling(child, &next) != DOM_NO_ERR) {
			next = NULL;
		}
		dom_node_unref(child);
		child = next;
	}

	return n;
}


/* Is this node one whose characters a range can address? */
static bool nsk_is_chardata(dom_node *node)
{
	dom_node_type type = DOM_ELEMENT_NODE;

	if (node == NULL ||
	    dom_node_get_node_type(node, &type) != DOM_NO_ERR) {
		return false;
	}

	return type == DOM_TEXT_NODE || type == DOM_CDATA_SECTION_NODE;
}


/* Index of \a node among its parent's children, or 0 if it has no parent. */
static uint32_t nsk_child_index(dom_node *node)
{
	dom_node *parent = NULL, *child = NULL;
	uint32_t idx = 0;

	if (dom_node_get_parent_node(node, &parent) != DOM_NO_ERR ||
	    parent == NULL) {
		return 0;
	}

	if (dom_node_get_first_child(parent, &child) != DOM_NO_ERR) {
		child = NULL;
	}
	while (child != NULL) {
		dom_node *next = NULL;

		if (child == node) {
			dom_node_unref(child);
			break;
		}
		idx++;
		if (dom_node_get_next_sibling(child, &next) != DOM_NO_ERR) {
			next = NULL;
		}
		dom_node_unref(child);
		child = next;
	}

	dom_node_unref(parent);
	return idx;
}


/* Fill \a path with node, parent, grandparent... and return the depth.
 *
 * Every entry is a borrowed pointer: the walk holds a reference only while it
 * climbs, and the chain is alive for as long as the caller's node is. Zero
 * means the tree is deeper than this cares to reason about. */
static size_t nsk_ancestor_path(dom_node *node, dom_node **path, size_t max)
{
	size_t depth = 0;
	dom_node *n = node;

	dom_node_ref(n);

	while (n != NULL) {
		dom_node *parent = NULL;

		if (depth == max) {
			dom_node_unref(n);
			return 0;
		}
		path[depth++] = n;

		if (dom_node_get_parent_node(n, &parent) != DOM_NO_ERR) {
			parent = NULL;
		}
		/* The path entry is borrowed: a parent owns its children, and
		 * the caller owns the node the climb started from, so every
		 * entry outlives the call. Only the climb itself holds a
		 * reference, and it holds exactly one -- the one just handed
		 * over by get_parent_node(). */
		dom_node_unref(n);
		n = parent;
	}

	return depth;
}


/* exported function documented in nsk_range.h */
dom_node *nsk_range_common_ancestor(dom_node *a, dom_node *b)
{
	dom_node *pa[NSK_RANGE_MAX_DEPTH], *pb[NSK_RANGE_MAX_DEPTH];
	size_t da, db, i;

	if (a == NULL || b == NULL) {
		return NULL;
	}

	da = nsk_ancestor_path(a, pa, NSK_RANGE_MAX_DEPTH);
	db = nsk_ancestor_path(b, pb, NSK_RANGE_MAX_DEPTH);
	if (da == 0 || db == 0) {
		return NULL;
	}

	/* Both paths run leaf -> root, so walk them from the root end and
	 * keep the last entry they agree on. */
	for (i = 0; i < da && i < db; i++) {
		if (pa[da - 1 - i] != pb[db - 1 - i]) {
			break;
		}
	}

	if (i == 0) {
		return NULL; /* unrelated trees */
	}

	dom_node_ref(pa[da - i]);
	return pa[da - i];
}


/* exported function documented in nsk_range.h */
int nsk_range_compare_points(dom_node *an, uint32_t ao,
			     dom_node *bn, uint32_t bo)
{
	dom_node *pa[NSK_RANGE_MAX_DEPTH], *pb[NSK_RANGE_MAX_DEPTH];
	size_t da, db, i;
	uint32_t ia, ib;

	if (an == NULL || bn == NULL) {
		return 0;
	}
	if (an == bn) {
		if (ao < bo) {
			return -1;
		}
		return ao > bo ? 1 : 0;
	}

	da = nsk_ancestor_path(an, pa, NSK_RANGE_MAX_DEPTH);
	db = nsk_ancestor_path(bn, pb, NSK_RANGE_MAX_DEPTH);
	if (da == 0 || db == 0) {
		return 0;
	}

	for (i = 0; i < da && i < db; i++) {
		if (pa[da - 1 - i] != pb[db - 1 - i]) {
			break;
		}
	}

	if (i == 0) {
		return 0; /* unrelated trees */
	}

	/* One boundary's node is an ancestor of the other's: compare the
	 * offset against the index of the child that leads down to it. */
	if (i == da) {
		ib = nsk_child_index(pb[db - 1 - i]);
		return ao <= ib ? -1 : 1;
	}
	if (i == db) {
		ia = nsk_child_index(pa[da - 1 - i]);
		return ia < bo ? -1 : 1;
	}

	/* They diverge at a common parent: sibling order decides. */
	ia = nsk_child_index(pa[da - 1 - i]);
	ib = nsk_child_index(pb[db - 1 - i]);
	if (ia < ib) {
		return -1;
	}
	return ia > ib ? 1 : 0;
}


/*
 * The walk.
 *
 * Every piece of a range -- its rects, its text -- is "the character runs and
 * the leaf boxes between two boundary points", so the traversal is written
 * once and the callers differ only in what they do with each piece.
 */

struct nsk_range_walk {
	dom_node *sc;
	uint32_t so;
	dom_node *ec;
	uint32_t eo;

	/** a run of characters inside a text node that is in range */
	void (*text)(dom_node *node, uint32_t from, uint32_t to, void *pw);
	/** a wholly contained node that has no text of its own (img, input) */
	void (*leaf)(dom_node *node, void *pw);

	void *pw;
	bool done;
};


/* Does the subtree rooted at \a node end before the range starts, so that the
 * whole of it can be skipped? */
static bool nsk_walk_before(struct nsk_range_walk *w, dom_node *node)
{
	return nsk_range_compare_points(node, nsk_node_length(node),
					w->sc, w->so) < 0;
}


static void nsk_walk_node(struct nsk_range_walk *w, dom_node *node)
{
	dom_node *child = NULL;

	if (w->done || node == NULL) {
		return;
	}

	/* Past the end: nothing further in document order can be in range. */
	if (nsk_range_compare_points(node, 0, w->ec, w->eo) >= 0) {
		w->done = true;
		return;
	}

	if (nsk_is_chardata(node)) {
		uint32_t len = nsk_node_length(node);
		uint32_t from, to;

		if (nsk_walk_before(w, node)) {
			return;
		}

		/* A boundary can only fall inside this node if the node IS a
		 * boundary container; anything else that overlaps at all is
		 * covered whole. */
		from = (node == w->sc) ? w->so : 0;
		to = (node == w->ec) ? w->eo : len;
		if (from > len) {
			from = len;
		}
		if (to > len) {
			to = len;
		}
		if (to >= from && w->text != NULL) {
			w->text(node, from, to, w->pw);
		}
		return;
	}

	if (dom_node_get_first_child(node, &child) != DOM_NO_ERR) {
		child = NULL;
	}

	if (child == NULL) {
		/* A childless element -- an <img>, an <input>, a <br>. It has
		 * no characters to measure, so it is reported as a leaf when
		 * the range swallows it whole. */
		if (w->leaf != NULL && nsk_walk_before(w, node) == false &&
		    nsk_range_compare_points(node, 0, w->sc, w->so) >= 0) {
			w->leaf(node, w->pw);
		}
		return;
	}

	while (child != NULL) {
		dom_node *next = NULL;

		nsk_walk_node(w, child);

		if (dom_node_get_next_sibling(child, &next) != DOM_NO_ERR) {
			next = NULL;
		}
		dom_node_unref(child);
		if (w->done) {
			if (next != NULL) {
				dom_node_unref(next);
			}
			return;
		}
		child = next;
	}
}


static void nsk_range_walk(struct nsk_range_walk *w)
{
	dom_node *root;

	if (w->sc == NULL || w->ec == NULL) {
		return;
	}

	/* A collapsed range has no content; only the geometry caller cares
	 * about it, and it handles that case itself. */
	if (nsk_range_compare_points(w->sc, w->so, w->ec, w->eo) >= 0) {
		return;
	}

	root = nsk_range_common_ancestor(w->sc, w->ec);
	if (root == NULL) {
		return;
	}

	w->done = false;
	nsk_walk_node(w, root);

	dom_node_unref(root);
}


/*
 * Geometry.
 */

struct nsk_rect_collect {
	struct nsk_rect *out;
	size_t count;
	size_t max;
};


static void nsk_collect_rect(struct nsk_rect_collect *c,
			     int x, int y, int w, int h)
{
	if (c->count >= c->max) {
		return;
	}
	c->out[c->count].x = x;
	c->out[c->count].y = y;
	c->out[c->count].w = w;
	c->out[c->count].h = h;
	c->count++;
}


/* Is \a b one of the line fragments \a first was split into?
 *
 * layout_text_box_split() clones the box, flags the clone, points its text
 * into the original's buffer past the break and links it in as the very next
 * sibling. So a fragment is a flagged BOX_TEXT immediately following, whose
 * text lies inside the first fragment's string -- and its offset within the
 * node's text is exactly the distance between the two pointers, which is what
 * makes a per-line rect possible without measuring the node again.
 */
static bool nsk_text_fragment(const struct box *b, const char *base,
			      size_t total)
{
	return b != NULL && b->type == BOX_TEXT && (b->flags & CLONE) != 0 &&
		b->text != NULL && b->text > base && b->text <= base + total;
}


/* DIAGNOSTIC (beautifier.io 2026-09-16): why a character measured to
 * nothing. Range.getClientRects() over a rendered CodeMirror token comes
 * back with no rects at all, so CodeMirror puts its caret at
 * `0 - lineRect.left` = -39px and it is never seen. Every exit from the
 * fragment loop says which one it took, with the numbers it took it on. */
static void nsk_range_run_log(const char *why, const struct box *b,
			      size_t sb, size_t eb, size_t fs, size_t fe,
			      int x, int w)
{
	extern void nsk_log(const char *);
	static int budget = 60;
	char t[24];
	char buf[176];
	size_t i, n;

	if (budget <= 0) {
		return;
	}
	budget--;

	/* The fragment's own text, so a space and a word are told apart. */
	n = b != NULL && b->text != NULL ? b->length : 0;
	if (n > sizeof(t) - 1) {
		n = sizeof(t) - 1;
	}
	for (i = 0; i < n; i++) {
		t[i] = b->text[i] >= 32 ? b->text[i] : '.';
	}
	t[n] = '\0';

	snprintf(buf, sizeof(buf),
		 "RANGERUN %.10s sb=%u eb=%u frag=%u..%u len=%u x=%d w=%d "
		 "text=[%s]\n",
		 why, (unsigned) sb, (unsigned) eb, (unsigned) fs,
		 (unsigned) fe, (unsigned) (b != NULL ? b->length : 0),
		 x, w, t);
	nsk_log(buf);
}


/* Measure a character run inside one text node.
 *
 * The offsets a range carries are character offsets into the DOM string, while
 * a box holds bytes of collapsed text. The two agree exactly when nothing was
 * collapsed, which is the case for the scratch nodes an editor measures with;
 * where whitespace WAS collapsed the run is off by the runs dropped before it,
 * and a rect that is a space too wide beats no rect at all.
 */
static void nsk_text_run_rects(dom_node *node, uint32_t from, uint32_t to,
			       void *pw)
{
	struct nsk_rect_collect *c = pw;
	struct html_content *htmlc = nsk_node_content(node);
	struct box *first, *b;
	plot_font_style_t fstyle;
	const char *base;
	size_t total, sb, eb;

	if (htmlc == NULL || htmlc->font_func == NULL ||
	    htmlc->font_func->width == NULL) {
		return;
	}

	/* Bring the box tree up to date first. A range measured right after
	 * the script inserted the text it is measuring -- which is exactly
	 * what a scratch measuring node is -- otherwise finds no box at all.
	 * The element path already pays for this; the return value is
	 * unused here because a text node's box is not under that key. */
	(void) nsk_box_for_measure(node);

	first = box_text_for_node(node, htmlc->kos_box_generation);
	if (first == NULL || first->type != BOX_TEXT || first->text == NULL) {
		/* DIAGNOSTIC (beautifier.io 2026-09-16): no rect means a zero
		 * rect to the caller, and CodeMirror turns that into a caret
		 * off the left edge. Which of the three it was decides the
		 * fix: no box at all, the wrong box kind, or a box from a
		 * superseded generation. */
		{
			extern void nsk_log(const char *);
			static int budget = 20;

			if (budget > 0) {
				char b[128];

				budget--;
				snprintf(b, sizeof(b),
					 "RANGENOBOX first=%p type=%d "
					 "text=%d gen=%u from=%u to=%u\n",
					 (void *) first,
					 first != NULL ? (int) first->type : -1,
					 first != NULL && first->text != NULL,
					 (unsigned) htmlc->kos_box_generation,
					 (unsigned) from, (unsigned) to);
				nsk_log(b);
			}
		}
		return;
	}

	/* The buffer is talloc_strdup'd whole and only ever sliced by moving
	 * pointers into it, so its NUL still marks the end of the node's text
	 * however many fragments layout has since cut it into. */
	base = first->text;
	total = strlen(base);

	nsk_range_run_log("enter", first, from, to, 0, total, 0, 0);

	sb = utf8_bounded_byte_length(base, total, from);
	eb = utf8_bounded_byte_length(base, total, to);

	for (b = first; b != NULL; b = b->next) {
		size_t fs, fe, s, e;
		int x0 = 0, x1 = 0, px = 0, py = 0;

		if (b != first && !nsk_text_fragment(b, base, total)) {
			break;
		}

		fs = (size_t)(b->text - base);
		fe = fs + b->length;

		s = sb > fs ? sb : fs;
		e = eb < fe ? eb : fe;

		if (s > e) {
			nsk_range_run_log("s>e", b, sb, eb, fs, fe, 0, 0);
			continue;
		}
		if (s == e) {
			/* Collapsed, or clipped to nothing. A caret rect
			 * belongs here only if the boundary really falls in
			 * this fragment; a zero-width rect at the far edge of
			 * every other one would stretch the range's union
			 * across the whole paragraph. */
			if (sb != eb || sb < fs || sb > fe) {
				nsk_range_run_log("collapsed", b, sb, eb, fs,
						  fe, 0, 0);
				continue;
			}
		}

		font_plot_style_from_css(&htmlc->unit_len_ctx, b->style,
					 &fstyle);

		if (htmlc->font_func->width(&fstyle, b->text, s - fs,
					    &x0) != NSERROR_OK) {
			x0 = 0;
		}
		if (htmlc->font_func->width(&fstyle, b->text, e - fs,
					    &x1) != NSERROR_OK) {
			x1 = x0;
		}

		/* Safe, not box_coords(): this walks text fragments a re-box
		 * may have just rebuilt, and a float on the way up that
		 * layout has not placed yet is the one thing box_coords()
		 * asserts on. A fragment that cannot be placed contributes no
		 * rect -- the reflow already scheduled answers properly. */
		if (box_coords_safe(b, &px, &py) == false) {
			nsk_range_run_log("unplaced", b, sb, eb, fs, fe, 0, 0);
			continue;
		}
		nsk_range_run_log("rect", b, sb, eb, fs, fe, px + x0, x1 - x0);
		nsk_collect_rect(c, px + x0, py, x1 - x0, b->height);

		if (sb == eb) {
			break; /* one caret, not one per fragment */
		}
	}
}


static void nsk_leaf_rect(dom_node *node, void *pw)
{
	struct nsk_rect_collect *c = pw;
	int x, y, w, h;

	if (nsk_border_box(node, &x, &y, &w, &h)) {
		nsk_collect_rect(c, x, y, w, h);
	}
}


/* exported function documented in nsk_range.h */
size_t nsk_range_rects(dom_node *sc, uint32_t so,
		       dom_node *ec, uint32_t eo,
		       struct nsk_rect *out, size_t max)
{
	struct nsk_rect_collect c = { out, 0, max };
	struct nsk_range_walk w;

	if (sc == NULL || ec == NULL || max == 0) {
		return 0;
	}

	/* A collapsed range measures to a caret: one zero-width rect at the
	 * boundary. The walk deliberately reports nothing for an empty range,
	 * so the text case is measured directly. */
	if (sc == ec && so == eo) {
		if (nsk_is_chardata(sc)) {
			nsk_text_run_rects(sc, so, eo, &c);
		}
		return c.count;
	}

	w.sc = sc;
	w.so = so;
	w.ec = ec;
	w.eo = eo;
	w.text = nsk_text_run_rects;
	w.leaf = nsk_leaf_rect;
	w.pw = &c;
	w.done = false;

	nsk_range_walk(&w);

	return c.count;
}


/* exported function documented in nsk_range.h */
bool nsk_range_bounds(dom_node *sc, uint32_t so,
		      dom_node *ec, uint32_t eo,
		      struct nsk_rect *out)
{
	struct nsk_rect rects[NSK_RANGE_MAX_RECTS];
	size_t n, i;
	int left, top, right, bottom;

	out->x = 0;
	out->y = 0;
	out->w = 0;
	out->h = 0;

	n = nsk_range_rects(sc, so, ec, eo, rects, NSK_RANGE_MAX_RECTS);
	if (n == 0) {
		return false;
	}

	left = rects[0].x;
	top = rects[0].y;
	right = rects[0].x + rects[0].w;
	bottom = rects[0].y + rects[0].h;

	for (i = 1; i < n; i++) {
		if (rects[i].x < left) {
			left = rects[i].x;
		}
		if (rects[i].y < top) {
			top = rects[i].y;
		}
		if (rects[i].x + rects[i].w > right) {
			right = rects[i].x + rects[i].w;
		}
		if (rects[i].y + rects[i].h > bottom) {
			bottom = rects[i].y + rects[i].h;
		}
	}

	out->x = left;
	out->y = top;
	out->w = right - left;
	out->h = bottom - top;

	return true;
}


/*
 * The stringifier.
 */

struct nsk_range_text {
	char *buf;
	size_t len;
	size_t alloc;
	bool failed;
};


static void nsk_text_append(struct nsk_range_text *t,
			    const char *data, size_t len)
{
	if (t->failed || len == 0) {
		return;
	}

	if (t->len + len + 1 > t->alloc) {
		size_t want = (t->len + len + 1) * 2;
		char *grown = realloc(t->buf, want);

		if (grown == NULL) {
			t->failed = true;
			return;
		}
		t->buf = grown;
		t->alloc = want;
	}

	memcpy(t->buf + t->len, data, len);
	t->len += len;
	t->buf[t->len] = '\0';
}


static void nsk_text_run_string(dom_node *node, uint32_t from, uint32_t to,
				void *pw)
{
	struct nsk_range_text *t = pw;
	dom_string *value = NULL;
	dom_string *part = NULL;

	if (to <= from) {
		return;
	}

	if (dom_node_get_node_value(node, &value) != DOM_NO_ERR ||
	    value == NULL) {
		return;
	}

	if (dom_string_substr(value, from, to, &part) == DOM_NO_ERR &&
	    part != NULL) {
		nsk_text_append(t, dom_string_data(part),
				dom_string_byte_length(part));
		dom_string_unref(part);
	}

	dom_string_unref(value);
}


/* exported function documented in nsk_range.h */
char *nsk_range_to_string(dom_node *sc, uint32_t so,
			  dom_node *ec, uint32_t eo)
{
	struct nsk_range_text t = { NULL, 0, 0, false };
	struct nsk_range_walk w;

	w.sc = sc;
	w.so = so;
	w.ec = ec;
	w.eo = eo;
	w.text = nsk_text_run_string;
	w.leaf = NULL;
	w.pw = &t;
	w.done = false;

	nsk_range_walk(&w);

	if (t.failed) {
		free(t.buf);
		return NULL;
	}
	if (t.buf == NULL) {
		return strdup("");
	}

	return t.buf;
}

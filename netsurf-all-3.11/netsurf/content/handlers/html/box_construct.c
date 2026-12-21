/*
 * Copyright 2005 James Bursa <bursa@users.sourceforge.net>
 * Copyright 2003 Phil Mellor <monkeyson@users.sourceforge.net>
 * Copyright 2005 John M Bell <jmb202@ecs.soton.ac.uk>
 * Copyright 2006 Richard Wilson <info@tinct.net>
 * Copyright 2008 Michael Drake <tlsa@netsurf-browser.org>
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
 * Implementation of conversion from DOM tree to box tree.
 */

#include <string.h>
#include <stdio.h>
#include <stdint.h>
#include <dom/dom.h>
#include <nsutils/time.h>

#include "utils/errors.h"
#include "utils/nsoption.h"
#include "utils/corestrings.h"
#include "utils/talloc.h"
#include "utils/string.h"
#include "utils/ascii.h"
#include "utils/nsurl.h"
#include "netsurf/misc.h"
#include "css/select.h"
#include "css/customprops.h"
#include "desktop/gui_internal.h"

#include "html/private.h"
#include "html/object.h"
#include "html/box.h"
#include "html/box_manipulate.h"
#include "html/box_construct.h"
#include "utils/utf8.h"
#include <libutf8proc/utf8proc.h>
#include "html/box_counters.h"
#include "html/box_special.h"
#include "html/shadow.h"
#include <libcss/gradient.h>
#include "html/gradient.h"
#include "html/box_normalise.h"
#include "html/dom_event.h"
#include "html/webfont.h"
#include "html/form_internal.h"
#include "html/interaction.h"
#include "kolibrios/kolibri_prof.h"
#include "content/fetchers/https_kolibri.h"
#include "kolibrios/kolibri_debug.h"

/**
 * Context for box tree construction
 */
struct box_construct_ctx {
	html_content *content;		/**< Content we're constructing for */

	dom_node *n;			/**< Current node to process */

	struct box *root_box;		/**< Root box in the tree */

	box_construct_complete_cb cb;	/**< Callback to invoke on completion */

	int *bctx;			/**< talloc context */
	/** The generation this walk superseded, or NULL.
	 *
	 * A full conversion builds into a generation of its own and points
	 * html_content::bctx at it for the duration, so everything the walk
	 * allocates -- box text, attributes, the anonymous boxes normalise
	 * splices in -- lands in the right tree. This remembers the one that
	 * was current when the walk started: on success it is the tree being
	 * replaced and is freed; on an abandoned walk it is the tree that is
	 * still live, and html_content::bctx is put back to it. */
	int *prev_bctx;

	/** Run to completion without yielding.
	 *
	 * The conversion normally converts a handful of elements and then
	 * reschedules itself, so a long document does not lock the browser
	 * up. A conversion a script is waiting on cannot do that: it has to
	 * be finished before the geometry it asked for is read back. */
	bool no_yield;
	/** The counter state has been brought up to this conversion's
	 *  starting point. Always true for a full conversion, which
	 *  starts at the document root and so starts from nothing; set
	 *  lazily for a subtree, the first time a counter is touched. */
	bool counters_seeded;

	/** Quote nesting depth (CSS 2.1 12.3.2): open-quote and
	 *  no-open-quote raise it, the close pair lowers it. */
	int quote_depth;
	/** As counters_seeded, for quote_depth. */
	bool quotes_seeded;

	/** Flat-tree depth of \ref n, with the root at 0.
	 *
	 * Maintained by next_node(). CSS counters are scoped by element
	 * nesting, so the walk has to know how deep it is. */
	unsigned depth;

	/** Live CSS counters, or NULL if the state could not be allocated */
	struct box_counters *counters;

	/** Convert only this subtree, or NULL for the whole document.
	 *
	 * When set, next_node() treats this node as the walk's horizon: it
	 * never takes its siblings and never climbs past it, and the
	 * completion path leaves content->layout alone (the caller splices
	 * the freshly built box in). Owns a ref. */
	dom_node *subtree_root;

	/** Monotonic ms at which this walk was armed. Read only by the
	 *  starvation deadline below. */
	uint64_t start_ms;
	/** Scheduler turns this walk has had, and elements it converted in
	 *  them. Only for the deadline's one log line -- "19 turns in 60s"
	 *  is the whole diagnosis, and it is invisible otherwise. */
	unsigned slices;
	unsigned elements;
	/** The deadline has already been taken (and logged) for this walk. */
	bool starved;

	/** A block whose ::first-letter is still to be found: the next text
	 *  run inside it gives up its first letter, unless a replaced or
	 *  atomic inline comes first. NULL when there is none. */
	struct box *fl_owner;
	const css_computed_style *fl_style;
};

static bool box_counters_style_uses(const css_computed_style *style);
static void box_counters_need_seed(struct box_construct_ctx *ctx);
static void box_quotes_need_seed(struct box_construct_ctx *ctx);

/**
 * The quote mark an open-quote / close-quote stands for.
 *
 * `quotes` is a list of open/close pairs, one per nesting level; a depth past
 * the end of the list reuses the last pair. No list (`quotes: none`) draws
 * nothing.
 */
static lwc_string *box_quote_mark(const css_computed_style *style,
		int depth, bool close)
{
	lwc_string **quotes = NULL;
	int pairs = 0;

	if (css_computed_quotes(style, &quotes) == CSS_QUOTES_INHERIT ||
			quotes == NULL)
		return NULL;

	while (quotes[pairs * 2] != NULL && quotes[pairs * 2 + 1] != NULL)
		pairs++;
	if (pairs == 0)
		return NULL;

	if (depth < 0)
		depth = 0;
	if (depth >= pairs)
		depth = pairs - 1;

	return quotes[depth * 2 + (close ? 1 : 0)];
}

/**
 * Transient properties for construction of current node
 */
struct box_construct_props {
	/** Style from which to inherit, or NULL if none */
	const css_computed_style *parent_style;
	/** Current link target, or NULL if none */
	struct nsurl *href;
	/** Current frame target, or NULL if none */
	const char *target;
	/** Current title attribute, or NULL if none */
	const char *title;
	/** Identity of the current block-level container */
	struct box *containing_block;
	/** Current container for inlines, or NULL if none
	 * \note If non-NULL, will be the last child of containing_block */
	struct box *inline_container;
	/** Whether the current node is the root of the DOM tree */
	bool node_is_root;
};

static const content_type image_types = CONTENT_IMAGE;

/* mapping from CSS display to box type
 * this table must be in sync with libcss' css_display enum */
static const box_type box_map[] = {
	BOX_BLOCK,           /* CSS_DISPLAY_INHERIT */
	BOX_INLINE,          /* CSS_DISPLAY_INLINE */
	BOX_BLOCK,           /* CSS_DISPLAY_BLOCK */
	BOX_BLOCK,           /* CSS_DISPLAY_LIST_ITEM */
	BOX_INLINE,          /* CSS_DISPLAY_RUN_IN */
	BOX_INLINE_BLOCK,    /* CSS_DISPLAY_INLINE_BLOCK */
	BOX_TABLE,           /* CSS_DISPLAY_TABLE */
	BOX_TABLE,           /* CSS_DISPLAY_INLINE_TABLE */
	BOX_TABLE_ROW_GROUP, /* CSS_DISPLAY_TABLE_ROW_GROUP */
	BOX_TABLE_ROW_GROUP, /* CSS_DISPLAY_TABLE_HEADER_GROUP */
	BOX_TABLE_ROW_GROUP, /* CSS_DISPLAY_TABLE_FOOTER_GROUP */
	BOX_TABLE_ROW,       /* CSS_DISPLAY_TABLE_ROW */
	BOX_NONE,            /* CSS_DISPLAY_TABLE_COLUMN_GROUP */
	BOX_NONE,            /* CSS_DISPLAY_TABLE_COLUMN */
	BOX_TABLE_CELL,      /* CSS_DISPLAY_TABLE_CELL */
	BOX_BLOCK,           /* CSS_DISPLAY_TABLE_CAPTION */
	BOX_NONE,            /* CSS_DISPLAY_NONE */
	BOX_FLEX,            /* CSS_DISPLAY_FLEX */
	BOX_INLINE_FLEX,     /* CSS_DISPLAY_INLINE_FLEX */
	BOX_GRID,            /* CSS_DISPLAY_GRID */
	BOX_INLINE_GRID,     /* CSS_DISPLAY_INLINE_GRID */
	BOX_BLOCK,           /* CSS_DISPLAY_CONTENTS (intercepted earlier) */
	BOX_BLOCK,           /* CSS_DISPLAY_FLOW_ROOT */
};


/**
 * determine if a box is the root node
 *
 * \param n node to check
 * \return true if node is root else false.
 */
static inline bool box_is_root(dom_node *n)
{
	dom_node *parent;
	dom_node_type type;
	dom_exception err;

	err = dom_node_get_parent_node(n, &parent);
	if (err != DOM_NO_ERR)
		return false;

	if (parent != NULL) {
		err = dom_node_get_node_type(parent, &type);

		dom_node_unref(parent);

		if (err != DOM_NO_ERR)
			return false;

		if (type != DOM_DOCUMENT_NODE)
			return false;
	}

	return true;
}

/**
 * The retained style of a `display: contents` element.
 *
 * Such an element generates no box, so box_for_node() returns NULL for it --
 * but it still takes part in inheritance (CSS Display 3 3.1: "the element
 * itself does not generate any boxes, but its children ... do"). Its computed
 * style is kept on a box that is never linked into the tree, registered here
 * so the parent-style walk below can find it.
 *
 * \param n  DOM node to look up
 * \return the boxless style carrier, or NULL if \a n is not display:contents
 */
/**
 * Free the select results of a boxless `display: contents` style carrier.
 *
 * The carrier never enters the box tree, so box_free_box() never reaches it;
 * it is talloc'd off the content's box context, and this runs when that
 * context is freed (reformat or destroy).
 */
static int box_contents_style_destructor(struct box *box)
{
	if (box->styles != NULL) {
		css_select_results_destroy(box->styles);
		box->styles = NULL;
		box->style = NULL;
	}

	/* Same retirement as box_talloc_destructor() gives the node -> box
	 * mapping: the carrier is registered on its node under its own key,
	 * and an element that is not converted again (removed from the DOM
	 * before a full re-box) would otherwise keep naming this freed box,
	 * which box_parent_style_for_node() then reads a style out of. */
	if (box->node != NULL) {
		void *mapped = NULL;

		if (dom_node_get_user_data(box->node,
				corestring_dom___ns_key_contents_style_node_data,
				&mapped) == DOM_NO_ERR && mapped == box) {
			void *old = NULL;

			dom_node_set_user_data(box->node,
				corestring_dom___ns_key_contents_style_node_data,
				NULL, NULL, &old);
		}
		dom_node_unref(box->node);
		box->node = NULL;
	}

	return 0;
}


static struct box *box_contents_style_for_node(dom_node *n)
{
	struct box *box = NULL;

	if (dom_node_get_user_data(n,
			corestring_dom___ns_key_contents_style_node_data,
			(void *) &box) != DOM_NO_ERR)
		return NULL;

	return box;
}


/* exported interface documented in html/box_construct.h */
const css_computed_style *box_contents_style_of_node(dom_node *n)
{
	struct box *box = box_contents_style_for_node(n);

	return (box != NULL) ? box->style : NULL;
}


/* exported interface documented in html/box_construct.h */
const css_computed_style *box_parent_style_for_node(dom_node *n)
{
	dom_node *current_node = n;
	const css_computed_style *style = NULL;

	while (true) {
		dom_node *parent_node = html_shadow_parent(current_node);
		struct box *parent_box;

		if (parent_node == NULL) {
			break;
		}

		parent_box = box_for_node(parent_node);
		if (parent_box == NULL) {
			/* Inheritance still runs through a `display: contents`
			 * element, which keeps its style on a boxless carrier
			 * (see box_contents_style_for_node()). */
			parent_box = box_contents_style_for_node(parent_node);
		}

		if (parent_box != NULL) {
			style = parent_box->style;
			dom_node_unref(parent_node);
			break;
		}

		if (current_node != n) {
			dom_node_unref(current_node);
		}
		current_node = parent_node;
	}

	if (current_node != n) {
		dom_node_unref(current_node);
	}

	return style;
}


/**
 * Extract transient construction properties
 *
 * \param n      Current DOM node to convert
 * \param props  Property object to populate
 */
static void
box_extract_properties(dom_node *n, struct box_construct_props *props)
{
	memset(props, 0, sizeof(*props));

	props->node_is_root = box_is_root(n);

	/* Extract properties from containing DOM node */
	if (props->node_is_root == false) {
		dom_node *current_node = n;
		dom_node *parent_node = NULL;
		struct box *parent_box;

		/* Find ancestor node containing parent box.
		 *
		 * Up the FLAT tree: a slotted light child is rendered inside
		 * the slot, so it must inherit from -- and be attached under --
		 * the slot's ancestors, not the host it is written under in the
		 * DOM. */
		while (true) {
			parent_node = html_shadow_parent(current_node);
			if (parent_node == NULL)
				break;

			parent_box = box_for_node(parent_node);

			if (parent_box != NULL) {
				if (props->parent_style == NULL)
					props->parent_style = parent_box->style;
				props->href = parent_box->href;
				props->target = parent_box->target;
				props->title = parent_box->title;

				dom_node_unref(parent_node);
				break;
			} else {
				/* A `display: contents` ancestor generates no
				 * box, but inheritance still runs through it,
				 * so the NEAREST one owns the style -- keep
				 * climbing only for href/target/title, which
				 * do come from the nearest real box.
				 *
				 * meta.com themes its navbar by declaring
				 * `--xeh2i4f: #FFFFFF` on a
				 * `display: contents` wrapper. Skipping it
				 * left the icons on the default dark token and
				 * painted them near-black over the hero
				 * image. */
				if (props->parent_style == NULL) {
					struct box *cs =
						box_contents_style_for_node(
							parent_node);

					if (cs != NULL)
						props->parent_style = cs->style;
				}

				if (current_node != n)
					dom_node_unref(current_node);
				current_node = parent_node;
				parent_node = NULL;
			}
		}

		/* Find containing block (may be parent) */
		while (true) {
			struct box *b;

			parent_node = html_shadow_parent(current_node);
			if (parent_node == NULL) {
				if (current_node != n)
					dom_node_unref(current_node);
				break;
			}

			if (current_node != n)
				dom_node_unref(current_node);

			b = box_for_node(parent_node);

			/* Children of nodes that created an inline box
			 * will generate boxes which are attached as
			 * _siblings_ of the box generated for their
			 * parent node. Note, however, that we'll still
			 * use the parent node's styling as the parent
			 * style, above. */
			if (b != NULL && b->type != BOX_INLINE &&
					b->type != BOX_BR) {
				props->containing_block = b;

				dom_node_unref(parent_node);
				break;
			} else {
				current_node = parent_node;
				parent_node = NULL;
			}
		}
	}

	/* Compute current inline container, if any.
	 *
	 * An out-of-flow box takes no part in the inline formatting context,
	 * so it must not end one. It is still appended to the containing block
	 * -- that is where layout_position_absolute() goes looking for it --
	 * which leaves it sitting after the open inline container, and taking
	 * `last` at face value would start a fresh container for whatever
	 * follows. A fresh container is a fresh line: on the ColibriOS board's
	 * post editor, opening the smiley dropdown pushed every toolbar button
	 * after it onto a second row, because the `<ul class="dropdown-menu">`
	 * had cut the line in half. Skip back over such boxes instead. */
	if (props->containing_block != NULL) {
		struct box *b = props->containing_block->last;

		while (b != NULL && b->style != NULL &&
				(css_computed_position(b->style) ==
					CSS_POSITION_ABSOLUTE ||
				 css_computed_position(b->style) ==
					CSS_POSITION_FIXED)) {
			b = b->prev;
		}

		if (b != NULL && b->type == BOX_INLINE_CONTAINER) {
			props->inline_container = b;
		}
	}
}




/* --- per-element style cache ------------------------------------------- *
 *
 * A DOM mutation rebuilds the whole box tree from the document, which used to
 * mean re-running CSS selection for every element in it. Measured on
 * kolibrios.org's language menu (F12 profile, 2026-08-05): 73 selections per
 * re-box at ~1900 kcyc each, 16% of all non-idle time, and a script that
 * writes .style.opacity from a timer causes several re-boxes per click.
 *
 * Nothing about that work depends on the box tree, so the result is cached on
 * the DOM element and reused by the next re-box. An entry is valid while:
 *
 *   - the generation counter has not moved. It bumps only for mutations
 *     whose reach cannot be bounded (stylesheet changes, selection-context
 *     rebuilds, untrusted events). Ordinary mutations are invalidated
 *     narrowly in dom_event.c against the rule feature set
 *     (style_features.c): a `style` write drops one element, a referenced
 *     class/attr change drops the element's reachable scope, an
 *     insertion/removal drops the repositioned siblings.
 *
 *   - the parent and root computed styles are the same objects as when the
 *     entry was made. Computed styles are interned by libcss's arena, so an
 *     element whose style recomputes to the same value keeps the same pointer
 *     and its descendants stay valid; one that genuinely changes gets a new
 *     pointer, which invalidates its descendants' entries automatically. That
 *     is what carries inheritance through the cache without walking subtrees.
 *
 * The known gap is an `[style]` attribute selector, which would let one
 * element's inline style affect another's match. No real sheet does that, and
 * the alternative is flushing on every style write, i.e. no cache at all.
 */

struct box_style_cache {
	css_select_results *styles;	/**< cached results, owned here */
	/* Referenced, not merely remembered: an entry outlives the box tree
	 * that made it, and a style freed in between could be replaced in the
	 * arena by a different style at the same address -- which would read
	 * as a hit. Holding the reference makes the pointer comparison below
	 * mean what it says. */
	css_computed_style *parent_style;
	css_computed_style *root_style;
	uint32_t generation;		/**< content's generation when made */
};

/* What the engine is doing when a style is touched, for the STYLEHAZARD
 * report (gui.c). The hook gives the toucher's address, which names the
 * FUNCTION but not which of its three releases fired, nor what preceded it.
 * A bare pointer assignment costs nothing on the hot path. */
const char *nsk_style_ctx = "-";
unsigned int nsk_style_ctx_gen;

static void box_style_cache_free(struct box_style_cache *entry)
{
	if (entry == NULL)
		return;

	nsk_style_ctx_gen = entry->generation;

	if (entry->styles != NULL) {
		nsk_style_ctx = "cache.styles";
		css_select_results_destroy(entry->styles);
	}
	if (entry->parent_style != NULL) {
		nsk_style_ctx = "cache.parent_style";
		css_computed_style_destroy(entry->parent_style);
	}
	if (entry->root_style != NULL) {
		nsk_style_ctx = "cache.root_style";
		css_computed_style_destroy(entry->root_style);
	}
	nsk_style_ctx = "-";

	free(entry);
}

/**
 * DOM user data handler for the style cache: the node is going away (or being
 * copied, in which case the copy must not inherit a pointer it does not own).
 */
static void
box_style_cache_user_data_handler(dom_node_operation operation,
				  dom_string *key,
				  void *data,
				  struct dom_node *src,
				  struct dom_node *dst)
{
	if (key == NULL || data == NULL ||
	    !dom_string_isequal(corestring_dom___ns_key_style_cache_node_data,
				key))
		return;

	switch (operation) {
	case DOM_NODE_CLONED:
	case DOM_NODE_RENAMED:
	case DOM_NODE_IMPORTED:
	case DOM_NODE_ADOPTED:
		/* The clone/target gets no entry; it will select its own. */
		break;

	case DOM_NODE_DELETED:
		box_style_cache_free((struct box_style_cache *) data);
		break;

	default:
		break;
	}

	(void) src;
	(void) dst;
}

static struct box_style_cache *box_style_cache_get(dom_node *n)
{
	struct box_style_cache *entry = NULL;

	if (dom_node_get_user_data(n,
			corestring_dom___ns_key_style_cache_node_data,
			(void *) &entry) != DOM_NO_ERR)
		return NULL;

	return entry;
}

/* Entries dropped since the counter was last read; the invalidation-scope
 * log in dom_event.c reads and resets it to attribute a cost to a mutation. */
unsigned int nsk_style_cache_dropped;

/* TEMPORARY (airbnb hydration re-selects): SELMISS's line budget runs out on
 * the first load of a session, so the interesting loads go uncounted. Tally
 * every consult instead; dumped and reset beside the SELCB census (see
 * nsk_selmiss_dump(), called from the Done path in kolibri_prof.c).
 * Index: 0 no-entry, 1 stale generation, 2 parent-style identity,
 * 3 root-style identity. */
unsigned int nsk_selmiss[4];
unsigned int nsk_selhit;

/* Lines the per-miss SELMISS trace may still write. Re-armed by the dump
 * below, so each window between two dumps gets its own budget: with a single
 * session-long budget the parse spent all 600 on `no-entry` before the
 * interesting part of the session began, which is how a window reporting
 * 17129 `gen=` misses had not one line saying WHICH nodes or which
 * generations. */
int nsk_selmiss_lines = 600;

void nsk_selmiss_dump(void)
{
	char b[128];

	if (nsk_selhit + nsk_selmiss[0] + nsk_selmiss[1] +
	    nsk_selmiss[2] + nsk_selmiss[3] == 0)
		return;

	snprintf(b, sizeof(b),
		 "SELMISS2 hit=%u none=%u gen=%u parent=%u root=%u\n",
		 nsk_selhit, nsk_selmiss[0], nsk_selmiss[1],
		 nsk_selmiss[2], nsk_selmiss[3]);
	nsk_log(b);
	nsk_selhit = 0;
	memset(nsk_selmiss, 0, sizeof(nsk_selmiss));
	nsk_selmiss_lines = 600;
}

/* exported interface documented in html/box_construct.h */
bool html_style_cache_has_entry(struct dom_node *n)
{
	return box_style_cache_get(n) != NULL;
}

/* exported interface documented in html/box_construct.h */
bool html_style_cache_entry_current(html_content *c, struct dom_node *n)
{
	struct box_style_cache *entry = box_style_cache_get(n);

	return entry != NULL && entry->generation == c->style_cache_generation;
}

/* exported interface documented in html/box_construct.h */
bool box_text_reregister(html_content *c, dom_node *node, struct box *box)
{
	struct box_text_reg *reg, *old = NULL;

	/* From bctx itself, NOT from the box generation: this record hangs
	 * off a DOM node and is read back long after the tree that made it
	 * has been freed -- which is exactly what its generation field is
	 * for. Put in the generation, it would die with that tree and every
	 * later box_text_for_node() would read the generation out of dead
	 * memory. */
	reg = talloc(c->bctx_root, struct box_text_reg);
	if (reg == NULL)
		return false;

	reg->box = box;
	reg->generation = c->kos_box_generation;

	if (dom_node_set_user_data(node,
			corestring_dom___ns_key_text_box_node_data,
			reg, NULL, (void *) &old) != DOM_NO_ERR) {
		talloc_free(reg);
		return false;
	}
	if (old != NULL && old != reg) {
		talloc_free(old);
	}
	return true;
}

/* Drop only our cache entry (libcss's node data untouched). */
static void html_style_cache_drop_entry(struct dom_node *n)
{
	struct box_style_cache *entry = box_style_cache_get(n);
	void *old = NULL;

	if (entry == NULL)
		return;

	nsk_style_cache_dropped++;

	dom_node_set_user_data(n, corestring_dom___ns_key_style_cache_node_data,
			       NULL, NULL, (void *) &old);
	box_style_cache_free(entry);
}

/* exported interface documented in html/box_construct.h */
void html_style_cache_drop(struct dom_node *n)
{
	/* TEMPORARY: see nsk_drop_root_trace() in dom_event.c. The walkers
	 * trace their own entry; this catches the single-node drops (hover,
	 * attribute paths) that reach <HEAD>/<BODY> directly. */

	nsk_drop_root_trace(n, "leaf", __builtin_return_address(0));

	/* libcss's own per-node data goes with ours: style sharing reads a
	 * candidate's stored style off it, and an element whose selection
	 * this invalidation retires must not lend that stale style to a
	 * sibling. Unconditional, because a node can hold libcss data (from
	 * an in-place restyle) with no cache entry of ours. */
	nscss_node_data_drop(n);
	html_style_cache_drop_entry(n);

	/* And the selection made for this element while it had NO box, which
	 * lives on the node under its own key and is validated against
	 * style_cache_generation -- a counter every narrowed invalidation
	 * deliberately leaves alone. Nothing retired it per node, so a script
	 * that rewrote `el.style` and read getComputedStyle(el) back before
	 * the element was ever boxed kept getting the FIRST write's answer:
	 * that is every measurement made from a parse-time <script> (there is
	 * no layout at all until the parse ends), and anything inside a
	 * display:none subtree afterwards. tests/measafter.html writes 33
	 * different margin-lefts and used to read the first one back 33
	 * times. */
	html_unboxed_style_drop(n);
}

/* --- cqw font-size: second pass ------------------------------------------ */

/** A box that can give its children a width (block container or cell). */
static bool html_cq_blockish(const struct box *b)
{
	if (b->styles == NULL || b->style == NULL)
		return false;

	switch (b->type) {
	case BOX_BLOCK:
	case BOX_FLEX:
	case BOX_GRID:
	case BOX_INLINE_BLOCK:
	case BOX_INLINE_FLEX:
	case BOX_INLINE_GRID:
	case BOX_TABLE_CELL:
		return true;
	default:
		return false;
	}
}

static const struct box *html_cq_block_parent(const struct box *b)
{
	for (b = b->parent; b != NULL; b = b->parent) {
		if (html_cq_blockish(b))
			return b;
	}
	return NULL;
}

/**
 * Is an auto-width box as wide as its containing block \a cb, whatever it
 * holds? Floats, inline-blocks, cells and abspos boxes shrink to fit.
 */
static bool html_cq_stretches(const struct box *p, const struct box *cb)
{
	const css_computed_style *s = p->style;
	css_fixed len = 0;
	css_unit unit = CSS_UNIT_PX;
	uint8_t pos;

	if (p->type != BOX_BLOCK && p->type != BOX_FLEX &&
			p->type != BOX_GRID)
		return false;
	if (css_computed_float(s) != CSS_FLOAT_NONE)
		return false;
	pos = css_computed_position(s);
	if (pos == CSS_POSITION_ABSOLUTE || pos == CSS_POSITION_FIXED)
		return false;
	if (cb == NULL)
		return true;

	if (cb->type == BOX_FLEX || cb->type == BOX_INLINE_FLEX) {
		uint8_t dir = css_computed_flex_direction(cb->style);

		if (dir == CSS_FLEX_DIRECTION_COLUMN ||
				dir == CSS_FLEX_DIRECTION_COLUMN_REVERSE)
			return true;
		/* A row item is as wide as its basis says; `auto` means its
		 * content. */
		return css_computed_flex_basis(s, &len, &unit) ==
				CSS_FLEX_BASIS_SET;
	}

	/* Block flow, or a grid area. */
	return true;
}

/**
 * Is \a p's width settled without its content? This is the property a query
 * container gets from `container-type: inline-size`, and the one that keeps
 * the second pass from feeding the text size back into its own basis.
 */
static bool html_cq_independent(const struct box *p)
{
	while (p != NULL) {
		const struct box *cb = html_cq_block_parent(p);
		css_fixed len = 0;
		css_unit unit = CSS_UNIT_PX;
		uint8_t wt = css_computed_width(p->style, &len, &unit);

		if (wt == CSS_WIDTH_SET) {
			if (unit != CSS_UNIT_PCT && unit != CSS_UNIT_CALC &&
					unit != CSS_UNIT_CQW &&
					unit != CSS_UNIT_CALC_CQW)
				return true;
			/* A share of the containing block. */
		} else if (wt != CSS_WIDTH_AUTO && wt != CSS_WIDTH_STRETCH) {
			return false;
		} else if (!html_cq_stretches(p, cb)) {
			return false;
		}
		p = cb;
	}

	/* Up to the root: as wide as the viewport. */
	return true;
}

/** The width of the nearest content-independent ancestor, in CSS px. */
static bool html_cq_container_width(const html_content *c,
		const struct box *b, css_fixed *out)
{
	const struct box *p;

	for (p = html_cq_block_parent(b); p != NULL;
			p = html_cq_block_parent(p)) {
		if (!html_cq_independent(p))
			continue;
		if (p->width <= 0 || p->width == UNKNOWN_WIDTH)
			return false;
		*out = css_unit_device2css_px(INTTOFIX(p->width),
				c->unit_len_ctx.device_dpi);
		return true;
	}
	return false;
}

static struct box *html_cq_next(struct box *b, const struct box *root)
{
	if (b->children != NULL)
		return b->children;

	while (b != NULL && b != root) {
		if (b->next != NULL)
			return b->next;
		b = b->parent;
	}
	return NULL;
}

/* Re-bases per element at one viewport width. Without containment a
 * container's width can still follow its text; this ends the chase. */
#define HTML_CQ_MAX_REBASES 3

/* exported interface documented in html/box_construct.h */
void html_cq_font_check(html_content *c)
{
	css_fixed vw = c->unit_len_ctx.viewport_width;
	dom_node *pend = NULL;
	unsigned int n = 0;
	struct box *b;

	if (nscss_cq_records == 0 || c->layout == NULL)
		return;

	for (b = c->layout; b != NULL; b = html_cq_next(b, c->layout)) {
		struct nscss_cq_basis *rec;
		css_fixed w, used, d;

		if (b->styles == NULL || b->node == NULL)
			continue;
		rec = nscss_cq_basis_get(b->node);
		if (rec == NULL || !rec->depends)
			continue;
		if (!html_cq_container_width(c, b, &w))
			continue;

		/* With no basis the font was sized by the viewport. */
		used = (rec->basis > 0) ? rec->basis : vw;
		d = (w > used) ? w - used : used - w;
		if (d < F_1)
			continue;

		if (rec->viewport != vw) {
			rec->viewport = vw;
			rec->rebases = 0;
		}
		if (rec->rebases >= HTML_CQ_MAX_REBASES)
			continue;
		rec->rebases++;
		rec->basis = w;

		html_style_cache_drop(b->node);
		if (pend == NULL) {
			pend = b->node;
		} else {
			html_kos_schedule_style_reconvert_noted(c, pend,
					b->node);
			pend = NULL;
		}
		n++;
	}

	if (pend != NULL)
		html_kos_schedule_style_reconvert_noted(c, pend, NULL);

	if (n > 0) {
		char msg[64];

		snprintf(msg, sizeof(msg), "CQFONT rebased=%u vw=%d\n", n,
				FIXTOINT(vw));
		nsk_log(msg);
	}
}

/**
 * Store a selection result for an element, replacing any previous entry.
 *
 * Failure is not an error: the cache is an optimisation, and a miss next time
 * costs only the selection it was meant to save.
 */
static void
box_style_cache_put(html_content *c,
		    dom_node *n,
		    const css_select_results *styles,
		    const css_computed_style *parent_style,
		    const css_computed_style *root_style)
{
	struct box_style_cache *entry;
	css_select_results *copy = NULL;
	void *old = NULL;

	if (css_select_results_clone(styles, &copy) != CSS_OK)
		return;

	entry = malloc(sizeof(*entry));
	if (entry == NULL) {
		css_select_results_destroy(copy);
		return;
	}

	entry->styles = copy;
	entry->parent_style = css_computed_style_ref(
			(css_computed_style *) parent_style);
	entry->root_style = css_computed_style_ref(
			(css_computed_style *) root_style);
	entry->generation = c->style_cache_generation;

	/* Replace our own entry only. html_style_cache_drop() also retires
	 * libcss's node data, and this is called right after a selection
	 * that has just written that data -- retiring it here made every
	 * freshly selected element useless as a sharing candidate for the
	 * sibling that followed (10165 full cascades for 10171 cells). */
	html_style_cache_drop_entry(n);

	if (dom_node_set_user_data(n,
			corestring_dom___ns_key_style_cache_node_data,
			entry, box_style_cache_user_data_handler,
			(void *) &old) != DOM_NO_ERR) {
		box_style_cache_free(entry);
	}
}

/* exported interface documented in html/box_construct.h */
bool html_style_cache_recheck(html_content *c, struct dom_node *n)
{
	struct box_style_cache *entry = box_style_cache_get(n);
	css_select_results *fresh;
	bool same = true;
	int i;

	if (entry == NULL || entry->generation != c->style_cache_generation)
		return false;

	if (c->select_ctx == NULL)
		return false;

	/* Select against the parent and root styles the entry was made with:
	 * identity against ITS OWN baseline is what proves the mutation
	 * changed nothing. (If an ancestor is changing too, that mutation
	 * runs its own invalidation; this one need not stand in for it.) */
	{ nsk_selsrc[1]++; }
	fresh = html_box_get_style(c, entry->parent_style, entry->root_style,
			n, false);
	if (fresh == NULL)
		return false;

	/* Computed styles are interned in libcss's arena, so "the same
	 * style" and "the same pointer" are one question -- the identity the
	 * cache's own validity checks already lean on. All pseudo styles
	 * must agree: a mutation that only changes ::before still needs its
	 * re-box. */
	for (i = 0; i < CSS_PSEUDO_ELEMENT_COUNT; i++) {
		if (fresh->styles[i] != entry->styles->styles[i]) {
			same = false;
			break;
		}
	}

	css_select_results_destroy(fresh);

	/* A changed outcome retires the entry here and now: the caller is
	 * about to schedule the re-box that will re-select it. */
	if (!same)
		html_style_cache_drop(n);

	return same;
}

/**
 * Get the style for an element.
 *
 * \param  c               content of type CONTENT_HTML that is being processed
 * \param  parent_style    style at this point in xml tree, or NULL for root
 * \param  root_style      root node's style, or NULL for root
 * \param  n               node in xml tree
 * \param  cache           consult and populate the per-element style cache
 * \return  the new style, or NULL on memory exhaustion
 */
css_select_results *
html_box_get_style(html_content *c,
	      const css_computed_style *parent_style,
	      const css_computed_style *root_style,
	      dom_node *n,
	      bool cache)
{
	dom_string *s = NULL;
	css_stylesheet *inline_style = NULL;
	css_select_results *styles;
	nscss_select_ctx ctx;
	struct box_style_cache *cached;

	/* A cache hit skips the selection AND the parse of the style
	 * attribute below, which is a whole stylesheet compile per element
	 * that has one. */
	cached = cache ? box_style_cache_get(n) : NULL;
	if (cached != NULL &&
	    cached->generation == c->style_cache_generation &&
	    cached->parent_style == parent_style &&
	    cached->root_style == root_style) {
		css_select_results *copy = NULL;

		if (css_select_results_clone(cached->styles, &copy) == CSS_OK) {
			nsk_selhit++;
			return copy;
		}
	}
	if (cache) {
		nsk_selmiss[cached == NULL ? 0 :
			    cached->generation != c->style_cache_generation ? 1 :
			    cached->parent_style != parent_style ? 2 : 3]++;
	}

	/* TEMPORARY (weather.com scroll): a settled page still re-selects
	 * ~450 elements per re-box with next to nothing invalidated. Name
	 * the misses: no entry at all, a stale generation, or a parent/root
	 * style whose identity broke (the inheritance chain re-styling).
	 * No longer gated on DONE: the monster re-boxes on Google Sheets
	 * run during LOADING, and whether their thousands of selections
	 * are generation flushes or identity breaks is this line's whole
	 * question. */
	if (cache) {
		if (nsk_selmiss_lines > 0) {
			dom_string *tag = NULL;
			char b[190];

			nsk_selmiss_lines--;
			dom_node_get_node_name(n, &tag);
			/* The two generations and the content, because the
			 * counter cannot be read on its own any more: the
			 * generation moves ONLY in html_style_cache_flush(),
			 * and a whole session now takes four of those (all at
			 * startup, `SCFLUSH n=4`) -- yet one post-load window
			 * counted 17129 stale-generation misses. Either the
			 * entries are older than the fourth bump and are not
			 * being rewritten by the miss that reads them, or
			 * they belong to a DIFFERENT html_content (an iframe
			 * has its own counter, starting again at zero). The
			 * numbers tell those apart; guessing cannot. */
			snprintf(b, sizeof(b),
			  "SELMISS <%.20s> %s g=%u/%u c=%p\n",
			  tag ? dom_string_data(tag) : "?",
			  cached == NULL ? "no-entry" :
			  cached->generation != c->style_cache_generation ?
			  "generation" :
			  cached->parent_style != parent_style ?
			  "parent-style" : "root-style",
			  cached != NULL ? cached->generation : 0u,
			  c->style_cache_generation, (void *) c);
			nsk_log(b);
			if (tag != NULL)
				dom_string_unref(tag);
		}
	}

	/* Firstly, construct inline stylesheet, if any */
	if (nsoption_bool(author_level_css)) {
		dom_exception err;
		err = dom_element_get_attribute(n, corestring_dom_style, &s);
		if (err != DOM_NO_ERR) {
			return NULL;
		}
	}

	if (s != NULL) {
		inline_style = nscss_create_inline_style(
				(const uint8_t *) dom_string_data(s),
				dom_string_byte_length(s),
				c->encoding,
				nsurl_access(c->base_url),
				c->quirks != DOM_DOCUMENT_QUIRKS_MODE_NONE);

		dom_string_unref(s);

		if (inline_style == NULL)
			return NULL;
	}

	/* Populate selection context */
	ctx.ctx = c->select_ctx;
	ctx.quirks = (c->quirks == DOM_DOCUMENT_QUIRKS_MODE_FULL);
	ctx.base_url = c->base_url;
	ctx.universal = c->universal;
	ctx.root_style = root_style;
	ctx.parent_style = parent_style;
	ctx.hover_node = c->hover_node;
	ctx.focus_node = html_get_focused_node(c);

	/* Select style for element */
	styles = nscss_get_style(&ctx, n, &c->media, &c->unit_len_ctx,
			inline_style);

	/* No longer need inline style */
	if (inline_style != NULL)
		css_stylesheet_destroy(inline_style);

	if (styles != NULL && cache)
		box_style_cache_put(c, n, styles, parent_style, root_style);

	/* Whatever font this element and its pseudo elements ask for, this is
	 * where the document first learns that it is asked for at all. A page
	 * that declares no @font-face rules gets one NULL test per style out
	 * of this; one that does gets its fonts fetched here, and only the
	 * weights and styles something on the page actually uses.
	 *
	 * A cache hit skips this, which is correct: the same style was noted
	 * when it was computed. A face declared later, by a stylesheet that
	 * arrives after the styles are cached, is picked up by the rescan in
	 * html_webfont_scan() instead. */
	if (styles != NULL && c->webfonts != NULL) {
		unsigned int p;

		for (p = 0; p < CSS_PSEUDO_ELEMENT_COUNT; p++) {
			html_webfont_note_style(c, styles->styles[p]);
		}
	}

	return styles;
}


/**
 * The image a `content: url(...)` declaration names, if any.
 *
 * A `content` whose list holds a URI makes the box a replaced element showing
 * that image, on an ordinary element (CSS Content 3 2.1) as much as on a
 * pseudo element. This is not an exotic corner: it is how Google's whole
 * Material icon set is delivered -- docs.google.com ships
 * `.docs-icon-img { content: url(material_common_sprite1031_gm3_grey_medium.svg) }`
 * with the icon picked out of the sprite by a negative `left` on the same
 * element and an `overflow: hidden` parent -- so with the URI ignored every
 * icon on the page was simply missing: no Sheets logo, no save indicator, no
 * menu or toolbar glyphs.
 *
 * Only the first URI counts; anything else in the list (a string, a counter)
 * is the text path's business and is left to box_generate_text().
 *
 * \param style  Computed style to read
 * \return the interned URI, or NULL if the content declares none
 */
static lwc_string *box_content_uri(const css_computed_style *style)
{
	const css_computed_content_item *item;

	if (style == NULL)
		return NULL;

	if (css_computed_content(style, &item) != CSS_CONTENT_SET)
		return NULL;

	for (; item != NULL && item->type != CSS_COMPUTED_CONTENT_NONE;
			item++) {
		if (item->type == CSS_COMPUTED_CONTENT_URI &&
				item->data.uri != NULL)
			return item->data.uri;
	}

	return NULL;
}


/**
 * Make a box the replaced element its `content: url(...)` asks for.
 *
 * Same shape as box_image(): start the fetch, mark the box replaced, and say
 * the used dimensions are known ahead of the image when the style declares
 * both of them -- which the sprite idiom always does, because the element has
 * to be the size of the whole sprite sheet for the negative offset to pick a
 * glyph out of it.
 *
 * \param content  Content the box belongs to
 * \param box      Box to replace; its style must be set
 * \return true if the box now has an image fetch under way
 */
static bool box_content_image(html_content *content, struct box *box)
{
	lwc_string *uri;
	nsurl *url;
	bool ok;

	if (box->style == NULL || box->object != NULL ||
			(box->flags & IS_REPLACED) != 0 ||
			box->gadget != NULL || (box->flags & IFRAME) != 0)
		return false;

	if (nsoption_bool(foreground_images) == false)
		return false;

	uri = box_content_uri(box->style);
	if (uri == NULL)
		return false;

	if (nsurl_create(lwc_string_data(uri), &url) != NSERROR_OK)
		return false;

	box->flags |= IS_REPLACED;

	ok = html_fetch_object(content, url, box, image_types,
			HTML_OBJECT_CONTENT);
	nsurl_unref(url);

	{
		enum css_width_e wtype;
		enum css_height_e htype;
		css_fixed value = 0;
		css_unit wunit = CSS_UNIT_PX;
		css_unit hunit = CSS_UNIT_PX;

		wtype = css_computed_width(box->style, &value, &wunit);
		htype = css_computed_height(box->style, &value, &hunit);

		if (wtype == CSS_WIDTH_SET &&
		    nscss_len_is_relative_to_box(wunit) == false &&
		    htype == CSS_HEIGHT_SET &&
		    nscss_len_is_relative_to_box(hunit) == false &&
		    (box->flags & INTRINSIC_DIM) == 0)
			box->flags |= REPLACE_DIM;
	}

	{ char b[160];
	  snprintf(b, sizeof b, "CONTENTIMG ok=%d dim=%d '%.72s'\n",
		   (int) ok, (box->flags & REPLACE_DIM) ? 1 : 0,
		   lwc_string_data(uri));
	  nsk_log(b); }

	return ok;
}


/**
 * Build the text of a generated element's `content` property.
 *
 * Strings, attr(), counter(), counters() and the quote keywords are resolved;
 * uri() still contributes nothing.
 *
 * \param ctx      Box construction context (holds the counter state)
 * \param n        Element the pseudo element hangs off
 * \param content  Content being processed (owns the talloc context)
 * \param style    Computed style of the pseudo element
 * \return talloc'd string, or NULL if there is no text to generate
 */
static char *
box_generate_text(struct box_construct_ctx *ctx,
		  dom_node *n,
		  html_content *content,
		  const css_computed_style *style)
{
	const css_computed_content_item *item;
	char *text = NULL;

	if (css_computed_content(style, &item) != CSS_CONTENT_SET)
		return NULL;

	for (; item != NULL && item->type != CSS_COMPUTED_CONTENT_NONE;
			item++) {
		const char *add = NULL;
		size_t add_len = 0;
		dom_string *attr_name = NULL;
		dom_string *attr_val = NULL;
		char *counter_text = NULL;

		switch (item->type) {
		case CSS_COMPUTED_CONTENT_COUNTER:
			box_counters_need_seed(ctx);
			if (ctx->counters == NULL)
				break;
			counter_text = box_counters_format(ctx->counters,
					item->data.counter.name,
					item->data.counter.style, NULL, 0);
			if (counter_text != NULL) {
				add = counter_text;
				add_len = strlen(counter_text);
			}
			break;

		case CSS_COMPUTED_CONTENT_COUNTERS:
			box_counters_need_seed(ctx);
			if (ctx->counters == NULL)
				break;
			counter_text = box_counters_format(ctx->counters,
					item->data.counters.name,
					item->data.counters.style,
					lwc_string_data(item->data.counters.sep),
					lwc_string_length(
						item->data.counters.sep));
			if (counter_text != NULL) {
				add = counter_text;
				add_len = strlen(counter_text);
			}
			break;

		case CSS_COMPUTED_CONTENT_STRING:
			add = lwc_string_data(item->data.string);
			add_len = lwc_string_length(item->data.string);
			break;

		case CSS_COMPUTED_CONTENT_ATTR:
			if (dom_string_create(
					(const uint8_t *) lwc_string_data(
							item->data.attr),
					lwc_string_length(item->data.attr),
					&attr_name) != DOM_NO_ERR)
				break;
			if (dom_element_get_attribute(n, attr_name,
					&attr_val) == DOM_NO_ERR &&
					attr_val != NULL) {
				add = dom_string_data(attr_val);
				add_len = dom_string_byte_length(attr_val);
			}
			dom_string_unref(attr_name);
			break;

		case CSS_COMPUTED_CONTENT_OPEN_QUOTE:
		case CSS_COMPUTED_CONTENT_NO_OPEN_QUOTE:
			box_quotes_need_seed(ctx);
			if (item->type == CSS_COMPUTED_CONTENT_OPEN_QUOTE) {
				lwc_string *q = box_quote_mark(style,
						ctx->quote_depth, false);

				if (q != NULL) {
					add = lwc_string_data(q);
					add_len = lwc_string_length(q);
				}
			}
			ctx->quote_depth++;
			break;

		case CSS_COMPUTED_CONTENT_CLOSE_QUOTE:
		case CSS_COMPUTED_CONTENT_NO_CLOSE_QUOTE:
			box_quotes_need_seed(ctx);
			/* a close with nothing open is ignored outright */
			if (ctx->quote_depth <= 0)
				break;
			ctx->quote_depth--;
			if (item->type == CSS_COMPUTED_CONTENT_CLOSE_QUOTE) {
				lwc_string *q = box_quote_mark(style,
						ctx->quote_depth, true);

				if (q != NULL) {
					add = lwc_string_data(q);
					add_len = lwc_string_length(q);
				}
			}
			break;

		default:
			/* uri: unsupported */
			break;
		}

		/* dom strings are not guaranteed NUL terminated, so append
		 * by explicit length rather than as a C string. */
		if (add_len > 0) {
			if (text == NULL) {
				text = talloc_asprintf(content->bctx, "%.*s",
						(int) add_len, add);
			} else {
				text = talloc_asprintf_append(text, "%.*s",
						(int) add_len, add);
			}
		}

		if (attr_val != NULL)
			dom_string_unref(attr_val);

		free(counter_text);

		if (add_len > 0 && text == NULL)
			return NULL;	/* allocation failed */
	}

	return text;
}


static bool box_start_style_fetches(html_content *content, struct box *box,
		void *bctx);
static void box_generate_add_text(struct box *box,
		const css_computed_style *style, char *text,
		html_content *content, bool own_box);

/**
 * Generate a pseudo element hanging off an INLINE box.
 *
 * box_construct_generate() below cannot serve these: an inline box holds no
 * children of its own, so the generated boxes have to be laid into the inline
 * container the element itself sits in, as siblings either just after its
 * BOX_INLINE (::before, whose content precedes the element's children) or
 * just before its BOX_INLINE_END (::after). Both call sites append to the
 * container at exactly the moment those positions are the end of it.
 *
 * Without this the icon-font idiom drew nothing at all: slashdot.org's
 * social links are `<i class="icon-rss-squared"></i>`, an empty inline whose
 * whole content is a Private Use Area glyph from `:before`.
 *
 * \param ctx        Box construction context (holds the counter state)
 * \param n          Element the pseudo element hangs off
 * \param depth      Depth of n in the tree, for counter scoping
 * \param content    Content being processed
 * \param box        The element's own BOX_INLINE
 * \param container  Inline container to append to
 * \param style      Computed style of the pseudo element, or NULL for none
 */
/**
 * Move the collapsible spaces at the edges of a generated text run out of its
 * text and into the box tree's break-opportunity representation.
 *
 * A line may only break where a box carries a trailing `space`; a space left
 * sitting inside box->text is just another glyph, and it glues the run to
 * whatever follows.  `content: ", "` after every item of a link list --
 * olx.ua's footer categories -- therefore made the entire list one
 * unbreakable word: layout found no legal break, forced the tail in, and the
 * last link overflowed its grid column into the next one.
 *
 * Mirrors what box_construct_text() does for a real text node.
 *
 * \param inl  The generated run's BOX_INLINE, which carries a leading space
 * \param txt  The generated BOX_TEXT
 */
static void box_generate_text_spaces(struct box *inl, struct box *txt);

/**
 * Record that a collapsible space follows \a b in its line.
 *
 * Floats are out of the line: layout_line() skips them in both passes and
 * never reads their space, so a space parked on one vanished. Acid3's
 * `To pass the test,<span></span> a browser` floats that span and read
 * "test,a". Hand the space to the last in-flow box before the floats.
 */
static void box_mark_space_before(struct box *b)
{
	while (b != NULL && (b->type == BOX_FLOAT_LEFT ||
			b->type == BOX_FLOAT_RIGHT))
		b = b->prev;
	if (b != NULL)
		b->space = UNKNOWN_WIDTH;
}

static void box_generate_text_spaces(struct box *inl, struct box *txt)
{
	if (txt->length > 1 && txt->text[txt->length - 1] == ' ') {
		txt->space = UNKNOWN_WIDTH;
		txt->length--;
	}

	if (txt->length > 1 && txt->text[0] == ' ') {
		txt->length--;
		memmove(txt->text, &txt->text[1], txt->length);
		inl->space = UNKNOWN_WIDTH;
	}
}


static void
box_generate_inline_pseudo(struct box_construct_ctx *ctx,
			   dom_node *n,
			   unsigned depth,
			   html_content *content,
			   struct box *box,
			   struct box *container,
			   const css_computed_style *style);

/**
 * Create a box for a pseudo element that holds its OWN reference to \a style.
 *
 * The style belongs to the originating element's select results, and the
 * boxes of an inline element's ::before/::after run are SIBLINGS of that
 * element's box, not children -- nothing that retires or restyles the element
 * reliably reaches them. web.telegram.org, 2026-09-13: such a run (INLINE,
 * TEXT, INLINE_END, no node) was left on a style whose count had gone to
 * 0xffffffff, and the next paint and the layout after it faulted reading it.
 * A reference of their own makes the run outlive whatever released it.
 */
static struct box *
box_create_pseudo(struct box *box, const css_computed_style *style,
		  html_content *content)
{
	struct box *b = box_create(NULL, (css_computed_style *) style, false,
			box->href, box->target, NULL, NULL, content->bctx);

	if (b != NULL) {
		b->style = css_computed_style_ref((css_computed_style *) style);
		b->flags |= STYLE_OWNED | GENERATED_CONTENT;
	}
	return b;
}

static void
box_generate_inline_pseudo(struct box_construct_ctx *ctx,
			   dom_node *n,
			   unsigned depth,
			   html_content *content,
			   struct box *box,
			   struct box *container,
			   const css_computed_style *style)
{
	const css_computed_content_item *c_item;
	struct box *inl, *txt, *inl_end;
	char *text;

	if (style == NULL || container == NULL)
		return;

	switch (css_computed_content(style, &c_item)) {
	case CSS_CONTENT_NORMAL:
	case CSS_CONTENT_NONE:
		return;
	default:
		break;
	}

	/* `display: none` suppresses the pseudo element outright -- it
	 * generates no box, and no counters either (CSS 2.1 12.5).  Nothing
	 * below tested for it, so a run of text was emitted anyway, and an
	 * icon-font pair drawn as
	 * `::before,::after { content:<icon glyph> }` with
	 * `::before { display:none }`
	 * -- the shape every Apple design-system control ships -- painted the
	 * glyph TWICE: apple.com's locale switcher showed two check marks
	 * over the country name plus a stray chevron at the field's left edge,
	 * from the same idiom on `.ac-ls-dropdown-select`. */
	if (ns_computed_display(style, false) == CSS_DISPLAY_NONE)
		return;

	if (ctx->counters != NULL) {
		if (box_counters_style_uses(style))
			box_counters_need_seed(ctx);
		box_counters_apply(ctx->counters, style, depth + 1);
	}

	text = box_generate_text(ctx, n, content, style);

	/* An out-of-flow pseudo element leaves the line: emit it as an
	 * inline-block, the same shape box_construct_element() gives an
	 * absolutely positioned inline element -- layout_line() records its
	 * static position and layout_absolute() then takes it out of the
	 * flow. As a bare text run it would both sit in the line (shoving
	 * the element's own content along) and never be positioned: Acid3's
	 * `map::after { position:absolute; top:18px; left:638px }` marker
	 * drew at the map's spot in the paragraph instead of the page's
	 * top-right corner. */
	/* An inline-level pseudo element that is not a bare text run wants a
	 * box of its own for the same reason: `width`, `height` and the rest
	 * only exist on a box, and as a text run they are simply dropped.
	 *
	 * support.google.com marks every `target="_blank"` link with
	 * `a[target=_blank]:after { content:"Opens in new window";
	 * display:inline-block; width:.8125rem; height:1rem;
	 * text-indent:-500vw; background-image:url(...) }` -- an icon drawn
	 * as a background, with the label pushed off screen for the screen
	 * reader. Emitted as a text run it took no width and lost its indent,
	 * so "Opens in new window" was printed in the middle of the sentence
	 * with the icon painted over its first letter. */
	if (css_computed_position(style) == CSS_POSITION_ABSOLUTE ||
	    css_computed_position(style) == CSS_POSITION_FIXED ||
	    ns_computed_display(style, false) == CSS_DISPLAY_INLINE_BLOCK) {
		inl = box_create_pseudo(box, style, content);
		if (inl == NULL)
			return;

		inl->type = BOX_INLINE_BLOCK;
		box_add_child(container, inl);

		box_start_style_fetches(content, inl, content->bctx);

		if (box_content_image(content, inl) == false && text != NULL)
			box_generate_add_text(inl, style, text, content, true);
		return;
	}

	/* An inline pseudo element whose content is a url() is a replaced
	 * box, and a replaced box is not a text run: give it the same
	 * inline-block treatment as the out-of-flow case above, or the image
	 * has nowhere to be drawn. */
	if (box_content_uri(style) != NULL) {
		inl = box_create_pseudo(box, style, content);
		if (inl == NULL)
			return;

		inl->type = BOX_INLINE_BLOCK;
		/* The pseudo element itself is still `display: inline`, so
		 * its width and height do not apply -- see INTRINSIC_DIM. */
		if (ns_computed_display(style, false) == CSS_DISPLAY_INLINE)
			inl->flags |= INTRINSIC_DIM;
		box_add_child(container, inl);

		box_start_style_fetches(content, inl, content->bctx);
		box_content_image(content, inl);
		return;
	}

	if (text == NULL)
		return;

	inl = box_create_pseudo(box, style, content);
	txt = box_create_pseudo(box, style, content);
	inl_end = box_create_pseudo(box, style, content);
	if (inl == NULL || txt == NULL || inl_end == NULL)
		return;

	inl->type = BOX_INLINE;
	txt->type = BOX_TEXT;
	txt->text = text;
	txt->length = strlen(text);
	inl_end->type = BOX_INLINE_END;
	inl->inline_end = inl_end;
	inl_end->inline_end = inl;

	box_generate_text_spaces(inl, txt);

	box_add_child(container, inl);
	box_add_child(container, txt);
	box_add_child(container, inl_end);

	box_start_style_fetches(content, inl, content->bctx);
}


/**
 * Attach a generated element's text to a box as an inline text run.
 *
 * \param box      Box to hang the text off
 * \param style    Computed style of the pseudo element
 * \param text     talloc'd text, ownership passes to the new box
 * \param content  Content being processed
 * \param own_box  \a box IS the pseudo element's own box (it already carries
 *                 \a style), rather than the originating element's
 */
static void
box_generate_add_text(struct box *box,
		      const css_computed_style *style,
		      char *text,
		      html_content *content,
		      bool own_box)
{
	struct box *container;
	struct box *inl;
	struct box *txt;
	struct box *inl_end;

	/* Join the inline formatting context that is already open, if any.
	 * A fresh container is a fresh line, and for an `::after` separator
	 * that put the separator UNDER the content it follows: habr.com's
	 * article hub list is
	 * `.tm-publication-hub__link-container:after{content:", "}` over an
	 * `inline-flex` link, so every hub box came out 41px tall with its
	 * comma on a second line -- and, the comma being the only thing
	 * between them, the hub names ran together.
	 *
	 * Only `::after` can find a container open: `::before` is generated
	 * before the element's children exist, so it creates the container
	 * and the children then join IT via box_extract_properties(). */
	container = (box->last != NULL &&
			box->last->type == BOX_INLINE_CONTAINER) ?
			box->last : NULL;

	if (container == NULL) {
		container = box_create(NULL, NULL, false, NULL, NULL, NULL,
				NULL, content->bctx);
		if (container == NULL)
			return;
		container->type = BOX_INLINE_CONTAINER;
	}

	/* When the pseudo element has NO box of its own, the text is wrapped
	 * in a proper BOX_INLINE/BOX_INLINE_END pair rather than being
	 * emitted bare: inline layout takes the pseudo element's own
	 * margin/padding/border from that pair, and without it they were
	 * dropped -- Bootstrap's breadcrumb divider sat hard against the
	 * following label instead of keeping its `padding-right: .5rem`.
	 *
	 * When it HAS one, that box already carries them, and the pair is
	 * not merely redundant -- it is wrong. Both halves are built from the
	 * pseudo element's style, so each claims the `position: absolute`
	 * that belongs to the box around them. html_box_is_stacked() reads
	 * that and defers the BOX_INLINE to the stacking pass, which runs
	 * AFTER the in-flow text: the inline's background was painted over
	 * its own glyph. That is Acid3's `map::after { content:"X";
	 * position:absolute; background:fuchsia; color:white; font:20px/1
	 * <Ahem> }` -- the white block that should cover the fuchsia exactly
	 * was painted first and then buried, leaving a fuchsia rectangle near
	 * the top of the page. (Not a web-font bug: the same happens in the
	 * fallback face, and the box is the right size either way.)
	 *
	 * A real absolutely positioned inline element builds
	 * BOX_INLINE_BLOCK > BOX_INLINE_CONTAINER > BOX_TEXT, with no pair;
	 * this makes the generated one identical. */
	if (own_box) {
		/* Collapsible white space alone makes no line box (CSS 2.1
		 * 9.4.2, 16.6.1): it is removed at the start of the line and
		 * nothing is left to lay out. Emitting it as a BOX_TEXT made
		 * layout_line() hand the block a full strut, and Webflow's
		 * clearfix -- `.w-embed:before,:after { content:" ";
		 * display:table }` -- opened two 24px blank lines around
		 * every embedded <style> on discord.com: 96px of nothing
		 * above the page, the header shoved down off its hero. */
		if (css_computed_white_space(style) == CSS_WHITE_SPACE_NORMAL ||
		    css_computed_white_space(style) == CSS_WHITE_SPACE_NOWRAP) {
			const char *t = text;

			while (*t == ' ' || *t == '\t' || *t == '\n' ||
					*t == '\r' || *t == '\f')
				t++;
			if (*t == 0) {
				if (container->parent == NULL)
					box_free(container);
				return;
			}
		}

		txt = box_create_pseudo(box, style, content);
		if (txt == NULL)
			return;
		txt->type = BOX_TEXT;
		txt->text = text;
		txt->length = strlen(text);

		/* Same trim as box_generate_text_spaces(), minus the half
		 * that marks a leading space on the opening inline: there is
		 * no opening inline here, and the box of its own is what
		 * separates this run from its neighbours. */
		if (txt->length > 1 && txt->text[txt->length - 1] == ' ') {
			txt->space = UNKNOWN_WIDTH;
			txt->length--;
		}
		if (txt->length > 1 && txt->text[0] == ' ') {
			txt->length--;
			memmove(txt->text, &txt->text[1], txt->length);
		}

		box_add_child(container, txt);
		if (container->parent == NULL)
			box_add_child(box, container);
		return;
	}

	inl = box_create_pseudo(box, style, content);
	if (inl == NULL)
		return;
	inl->type = BOX_INLINE;

	txt = box_create_pseudo(box, style, content);
	if (txt == NULL)
		return;
	txt->type = BOX_TEXT;
	txt->text = text;
	txt->length = strlen(text);

	inl_end = box_create_pseudo(box, style, content);
	if (inl_end == NULL)
		return;
	inl_end->type = BOX_INLINE_END;
	inl->inline_end = inl_end;
	inl_end->inline_end = inl;

	box_generate_text_spaces(inl, txt);

	box_add_child(container, inl);
	box_add_child(container, txt);
	box_add_child(container, inl_end);

	if (container->parent == NULL)
		box_add_child(box, container);
}


/**
 * Kick off the fetches a box's computed style asks for: its background image
 * (or the decode of a rewritten gradient) and its mask image.
 *
 * Split out of box_construct_element() so that generated (::before/::after)
 * boxes get the same treatment. They did not, and the icon idiom every modern
 * design system uses -- a pseudo element filled with a flat colour and clipped
 * to an SVG through `mask-image` -- therefore painted as a solid rectangle:
 * netflix.com's FAQ "+" toggles came out as white squares because the mask
 * lives on `::before` and nothing ever fetched it.
 *
 * \param content  Content the box belongs to
 * \param box      Box to start fetches for; its style must be set
 * \param bctx     Talloc context for box allocations
 * 
eturn true on success, false on memory exhaustion
 */
static bool box_start_style_fetches(html_content *content, struct box *box,
		void *bctx)
{
	lwc_string *bgimage_uri = NULL;
	lwc_string *mask_uri = NULL;

	if (box->style == NULL || nsoption_fast_off(background_images) == false)
		return true;

	/* A gradient libcss parsed for itself. The source rewrite only sees
	 * gradients whose arguments are literal text; one assembled out of
	 * var() references (every Tailwind v4 gradient) reaches libcss whole
	 * and comes back as an interned descriptor instead of an x-grad url. */
	{
		uint32_t gi = css_computed_background_gradient(box->style);
		const css_gradient *cg = NULL;

		if (gi != 0 && css_gradient_get(gi, &cg) == CSS_OK)
			box->gradient = nsk_gradient_from_css(cg, bctx);
	}

	/* A `border-image` gradient. Never rewritten to an x-grad url (the
	 * rewrite skips border-image declarations), so it always arrives as
	 * an interned descriptor. */
	{
		uint32_t gi = css_computed_border_gradient(box->style);
		const css_gradient *cg = NULL;

		if (gi != 0 && css_gradient_get(gi, &cg) == CSS_OK)
			box->border_gradient = nsk_gradient_from_css(cg, bctx);
	}

	/* Kick off fetch for any background image */
	if (css_computed_background_image(box->style, &bgimage_uri) ==
			CSS_BACKGROUND_IMAGE_IMAGE && bgimage_uri != NULL) {
		nsurl *url;
		const char *bgstr = lwc_string_data(bgimage_uri);
		size_t bglen = lwc_string_length(bgimage_uri);

		{ char b[120];
		  sprintf(b, "BGIMG id=%.20s '%.48s'\n",
		    box->id ? lwc_string_data(box->id) : "-", bgstr);
		  nsk_log(b); }

		/* ColibriOS extension: linear-gradient() was rewritten to an
		 * "x-grad:<hex>" url by the CSS preprocessor. Decode it into a
		 * gradient descriptor on the box instead of fetching. */
		if (bglen >= 7 && strncmp(bgstr, "x-grad:", 7) == 0) {
			box->gradient = nsk_gradient_decode(bgstr, bglen, bctx);
		} else {
			nserror error = nsurl_create(bgstr, &url);

			if (error == NSERROR_OK) {
				if (html_fetch_object(content, url, box,
						image_types,
						HTML_OBJECT_BACKGROUND) == false) {
					nsurl_unref(url);
					return false;
				}
				nsurl_unref(url);
			}
		}
	}

	/* And for each layer beneath it. Same two cases as above -- a
	 * rewritten gradient decodes in place, a URL is fetched -- but the
	 * result lands in a per-layer slot rather than box->background,
	 * because CSS paints them all and the first one is only the top. */
	{
		const css_computed_bg_layer *layers = NULL;
		unsigned int n = 0, i;

		if (css_computed_background_layers(box->style, &layers) ==
				CSS_BACKGROUND_LAYERS_SET) {
			while (layers[n].set != 0)
				n++;
		}

		if (n > 0) {
			box->bg_layers = talloc_zero_array(bctx,
					struct box_bg_layer, n);
			if (box->bg_layers == NULL)
				return false;
			box->n_bg_layers = n;
		}

		for (i = 0; i < n; i++) {
			const char *bgstr;
			size_t bglen;
			nsurl *url;

			/* A gradient libcss interned for itself, exactly as
			 * box->gradient above does for the top layer. Only a
			 * gradient whose arguments are literal text becomes
			 * an x-grad url; one built out of var() references
			 * reaches libcss whole and arrives as an index. */
			if (layers[i].gradient != 0) {
				const css_gradient *cg = NULL;

				if (css_gradient_get(layers[i].gradient,
						&cg) == CSS_OK) {
					box->bg_layers[i].gradient =
						nsk_gradient_from_css(cg,
								bctx);
				}
				continue;
			}

			if ((layers[i].set & CSS_BG_LAYER_IMAGE) == 0 ||
			    layers[i].image_type !=
					CSS_BACKGROUND_IMAGE_IMAGE ||
			    layers[i].image == NULL) {
				continue;
			}

			bgstr = lwc_string_data(layers[i].image);
			bglen = lwc_string_length(layers[i].image);

			if (bglen >= 7 && strncmp(bgstr, "x-grad:", 7) == 0) {
				box->bg_layers[i].gradient =
						nsk_gradient_decode(bgstr,
								bglen, bctx);
				continue;
			}

			if (nsurl_create(bgstr, &url) != NSERROR_OK)
				continue;

			if (html_fetch_object_bg_layer(content, url, box,
					image_types, i) == false) {
				nsurl_unref(url);
				return false;
			}
			nsurl_unref(url);
		}
	}

	/* Kick off fetch for any mask image. The icon idiom this exists for
	 * is a box filled with currentColor and clipped to the shape of an
	 * SVG (brave.com's `.icon` FAQ chevrons, netflix.com's FAQ toggles,
	 * and every Tailwind-style icon set); without the mask those boxes
	 * paint as solid squares. */
	if (css_computed_mask_image(box->style, &mask_uri) ==
			CSS_MASK_IMAGE_IMAGE && mask_uri != NULL) {
		nsurl *url;

		{ char b[120];
		  sprintf(b, "MASKIMG id=%.20s '%.48s'\n",
		    box->id ? lwc_string_data(box->id) : "-",
		    lwc_string_data(mask_uri));
		  nsk_log(b); }

		if (nsurl_create(lwc_string_data(mask_uri), &url) == NSERROR_OK) {
			if (html_fetch_object(content, url, box, image_types,
					HTML_OBJECT_MASK) == false) {
				nsurl_unref(url);
				return false;
			}
			nsurl_unref(url);
		}
	}

	/* CSS Masking 1: the full mask-image list. Gradient layers are
	 * decoded here; the first url() layer is the fetch above (redraw
	 * reads it off box->mask), later url() layers stay empty. */
	{
		const css_computed_mask *m = css_computed_mask_get(box->style);

		if (m != NULL && m->n_image > 0) {
			unsigned int i;

			box->mask_layers = talloc_zero_array(bctx,
					struct box_bg_layer, m->n_image);
			if (box->mask_layers == NULL)
				return false;
			box->n_mask_layers = m->n_image;

			for (i = 0; i < m->n_image; i++) {
				const css_gradient *cg = NULL;

				if (m->image[i].gradient != 0 &&
				    css_gradient_get(m->image[i].gradient,
						&cg) == CSS_OK) {
					box->mask_layers[i].gradient =
						nsk_gradient_from_css(cg, bctx);
				}
			}
		}
	}

	/* The port's own button face.
	 *
	 * The UA sheet asks for `linear-gradient(#f4f4f4, #cfcfcf)`, but the
	 * gradient rewrite that turns that into an x-grad url only ever runs
	 * over AUTHOR sheets (html_css_rewrite_sheet is gated on
	 * i >= STYLESHEET_START), so a gradient written in default.css is
	 * dropped by libcss and paints nothing. Build the ramp here instead.
	 *
	 * The gate is the flat colour the UA sheet pairs it with: a page that
	 * gives its buttons a background of their own does not get the face
	 * painted over it, and one that happens to pick a face colour gets a
	 * ramp centred on the colour it asked for. The three the port ships are
	 * UA_FACE_GREY (default.css, every button), UA_FACE_BLUE (internal.css,
	 * `input.default-action`) and UA_FACE_RED (about:settings' Save) -- an
	 * accented button is the same button, painted in the accent instead of
	 * the system grey. */
	if (box->gadget != NULL && box->gradient == NULL &&
			(box->gadget->type == GADGET_SUBMIT ||
			 box->gadget->type == GADGET_RESET ||
			 box->gadget->type == GADGET_BUTTON ||
			 box->gadget->type == GADGET_FILE)) {
		css_color bg;

		if (css_computed_background_color(box->style, &bg) ==
				CSS_BACKGROUND_COLOR_COLOR &&
				((bg & 0xffffff) == UA_FACE_GREY ||
				 (bg & 0xffffff) == UA_FACE_BLUE ||
				 (bg & 0xffffff) == UA_FACE_RED)) {
			unsigned int face = bg & 0xffffff;

			/* Centred on the face, and deep enough that the white
			 * bevel line redraw puts above it has something to
			 * stand out against. */
			box->gradient = nsk_gradient_vertical(
					ua_face_shade(face, 13),
					ua_face_shade(face, -18), bctx);
			/* Redraw finishes the face with the two bevel lines;
			 * the flag is how it knows this button is still
			 * wearing it, without repeating the colour test. */
			box->flags |= UA_BUTTON_FACE;
		}
	}

	return true;
}


/**
 * Construct the box required for a generated element.
 *
 * \param ctx      Box construction context
 * \param n        XML node of type XML_ELEMENT_NODE
 * \param depth    Flat-tree depth of \a n
 * \param content  Content of type CONTENT_HTML that is being processed
 * \param box      Box which may have generated content
 * \param style    Complete computed style for pseudo element, or NULL
 *
 * \todo This is currently incomplete. It just does enough to support
 * the clearfix hack. (http://www.positioniseverything.net/easyclearing.html )
 */
static bool box_construct_marker(struct box *box, const char *title,
		struct box_construct_ctx *ctx, struct box *parent);
static struct box *box_create_pseudo(struct box *box,
		const css_computed_style *style, html_content *content);

/**
 * Byte length of the ::first-letter of \a text (CSS 2.1 5.12.2): any
 * punctuation before the first letter or digit, that character, and any
 * punctuation straight after it. 0 when the text holds no such character.
 */
static size_t box_first_letter_len(const char *text, size_t len)
{
	size_t i = 0, n;
	bool got = false;

	while (i < len) {
		uint32_t c;

		n = utf8_next(text, len, i) - i;
		c = utf8_to_ucs4(text + i, n);
		if (c == ' ')
			return got ? i : 0;
		switch (utf8proc_category((utf8proc_int32_t) c)) {
		case UTF8PROC_CATEGORY_PS:
		case UTF8PROC_CATEGORY_PE:
		case UTF8PROC_CATEGORY_PI:
		case UTF8PROC_CATEGORY_PF:
		case UTF8PROC_CATEGORY_PO:
			/* punctuation belongs to the letter it hugs */
			i += n;
			continue;
		default:
			break;
		}
		if (got)
			return i;
		got = true;
		i += n;
	}
	return got ? i : 0;
}


/**
 * Give the first letter of a block its ::first-letter style.
 *
 * \a box is a freshly built text box, the last child of its inline
 * container. Its leading letter is moved into a BOX_INLINE / BOX_TEXT /
 * BOX_INLINE_END trio of its own, styled from the block's ::first-letter
 * (so background, border and padding work), or into a float when that
 * style floats -- the drop-cap idiom.
 */
static void box_split_first_letter(struct box_construct_ctx *ctx,
		struct box *box, const css_computed_style *fl)
{
	struct box *container = box->parent;
	struct box *ft, *inl, *end;
	size_t n = box_first_letter_len(box->text, box->length);
	enum css_float_e fl_float;

	if (n == 0 || container == NULL || container->last != box)
		return;

	/* take `box` off the end of the container again */
	container->last = box->prev;
	if (box->prev != NULL)
		box->prev->next = NULL;
	else
		container->children = NULL;
	box->prev = NULL;
	box->parent = NULL;

	ft = box_create_pseudo(box, fl, ctx->content);
	if (ft == NULL) {
		box_add_child(container, box);
		return;
	}
	/* Styled as a pseudo element, but its text is the DOM's. */
	ft->flags &= ~GENERATED_CONTENT;
	ft->type = BOX_TEXT;
	ft->text = talloc_strndup(ctx->bctx, box->text, n);
	ft->length = (ft->text != NULL) ? n : 0;

	fl_float = css_computed_float(fl);
	if (fl_float == CSS_FLOAT_LEFT || fl_float == CSS_FLOAT_RIGHT) {
		struct box *flt, *blk, *ic;

		flt = box_create(NULL, NULL, false, NULL, NULL, NULL, NULL,
				ctx->bctx);
		blk = box_create_pseudo(box, fl, ctx->content);
		ic = box_create(NULL, NULL, false, NULL, NULL, NULL, NULL,
				ctx->bctx);
		if (flt == NULL || blk == NULL || ic == NULL) {
			box_add_child(container, box);
			return;
		}
		flt->type = (fl_float == CSS_FLOAT_LEFT) ?
				BOX_FLOAT_LEFT : BOX_FLOAT_RIGHT;
		blk->type = BOX_BLOCK;
		ic->type = BOX_INLINE_CONTAINER;
		box_add_child(container, flt);
		box_add_child(flt, blk);
		box_add_child(blk, ic);
		box_add_child(ic, ft);
	} else {
		inl = box_create_pseudo(box, fl, ctx->content);
		end = box_create_pseudo(box, fl, ctx->content);
		if (inl == NULL || end == NULL) {
			box_add_child(container, box);
			return;
		}
		inl->type = BOX_INLINE;
		end->type = BOX_INLINE_END;
		inl->inline_end = end;
		end->inline_end = inl;
		box_add_child(container, inl);
		box_add_child(container, ft);
		box_add_child(container, end);
	}

	/* the rest of the run, if any */
	if (n < box->length) {
		memmove(box->text, box->text + n, box->length - n);
		box->length -= n;
		box_add_child(container, box);
	} else if (box->space != 0 && fl_float != CSS_FLOAT_LEFT &&
			fl_float != CSS_FLOAT_RIGHT) {
		/* the letter was the whole word: its trailing space goes
		 * after the letter's box now */
		container->last->space = box->space;
	}
}


/**
 * Append \a span columns to a table's column-style record.
 *
 * \return false on memory exhaustion (the record is left as it was)
 */
static bool box_table_cols_add(struct box *table,
		const css_computed_style *col,
		const css_computed_style *group,
		unsigned int span, bool starts_group, bool ends_group)
{
	struct box_table_cols *tc = table->table_cols;
	unsigned int i;

	if (span == 0)
		return true;
	if (span > 1000)
		span = 1000;	/* HTML caps span at 1000 too */

	if (tc == NULL) {
		tc = calloc(1, sizeof(*tc));
		if (tc == NULL)
			return false;
		table->table_cols = tc;
	}

	if (tc->n + span > tc->cap) {
		unsigned int cap = (tc->n + span) * 2;
		const css_computed_style **c2, **g2;
		unsigned char *s2, *e2;

		c2 = realloc(tc->col, cap * sizeof(*c2));
		if (c2 == NULL)
			return false;
		tc->col = c2;
		g2 = realloc(tc->group, cap * sizeof(*g2));
		if (g2 == NULL)
			return false;
		tc->group = g2;
		s2 = realloc(tc->group_start, cap);
		if (s2 == NULL)
			return false;
		tc->group_start = s2;
		e2 = realloc(tc->group_end, cap);
		if (e2 == NULL)
			return false;
		tc->group_end = e2;
		tc->cap = cap;
	}

	for (i = 0; i < span; i++) {
		tc->col[tc->n] = col;
		tc->group[tc->n] = group;
		tc->group_start[tc->n] = (starts_group && i == 0);
		tc->group_end[tc->n] = (ends_group && i == span - 1);
		tc->n++;
	}
	return true;
}


/** Keep a selection result alive for as long as the table's record. */
static bool box_table_cols_keep(struct box *table, css_select_results *r)
{
	struct box_table_cols *tc = table->table_cols;
	void **k;

	if (tc == NULL) {
		tc = calloc(1, sizeof(*tc));
		if (tc == NULL)
			return false;
		table->table_cols = tc;
	}
	k = realloc(tc->keep, (tc->nkeep + 1) * sizeof(*k));
	if (k == NULL)
		return false;
	tc->keep = k;
	tc->keep[tc->nkeep++] = r;
	return true;
}


/** The `span` attribute of a <col>/<colgroup>, 1 when absent or bad. */
static unsigned int box_table_col_span(dom_node *n)
{
	dom_string *name = NULL, *s = NULL;
	unsigned int span = 1;

	if (dom_string_create((const uint8_t *) "span", 4, &name) != DOM_NO_ERR)
		return 1;
	if (dom_element_get_attribute(n, name, &s) == DOM_NO_ERR && s != NULL) {
		int v = atoi(dom_string_data(s));

		if (v >= 1)
			span = v;
		dom_string_unref(s);
	}
	dom_string_unref(name);
	return span;
}


/**
 * Record a table-column or table-column-group element on its table.
 *
 * The element itself builds no box and its subtree is never walked, so the
 * columns inside a group are selected here, against the group's style.
 */
static void box_table_record_cols(html_content *content, struct box *table,
		dom_node *n, enum css_display_e disp,
		const css_computed_style *parent_style,
		const css_computed_style *root_style)
{
	css_select_results *own;
	const css_computed_style *st;

	{ nsk_selsrc[2]++; }
	own = html_box_get_style(content, parent_style, root_style, n, false);
	if (own == NULL)
		return;
	st = own->styles[CSS_PSEUDO_ELEMENT_NONE];
	if (st == NULL || box_table_cols_keep(table, own) == false) {
		css_select_results_destroy(own);
		return;
	}

	if (disp == CSS_DISPLAY_TABLE_COLUMN) {
		box_table_cols_add(table, st, NULL, box_table_col_span(n),
				false, false);
		return;
	} else {
		/* A column group: its column children, or `span` columns of
		 * its own when it has none. */
		dom_node *c = NULL, *next;
		unsigned int before = table->table_cols->n;
		unsigned int first = before;

		if (dom_node_get_first_child(n, &c) != DOM_NO_ERR)
			c = NULL;
		while (c != NULL) {
			dom_node_type type;

			if (dom_node_get_node_type(c, &type) == DOM_NO_ERR &&
					type == DOM_ELEMENT_NODE) {
				css_select_results *cr;

				{
				  nsk_selsrc[2]++; }
				cr = html_box_get_style(content, st, root_style,
						c, false);
				if (cr != NULL && cr->styles[
						CSS_PSEUDO_ELEMENT_NONE] != NULL &&
						ns_computed_display(cr->styles[
						CSS_PSEUDO_ELEMENT_NONE], false) ==
						CSS_DISPLAY_TABLE_COLUMN &&
						box_table_cols_keep(table, cr)) {
					box_table_cols_add(table, cr->styles[
						CSS_PSEUDO_ELEMENT_NONE], st,
						box_table_col_span(c),
						false, false);
				} else if (cr != NULL) {
					css_select_results_destroy(cr);
				}
			}
			if (dom_node_get_next_sibling(c, &next) != DOM_NO_ERR)
				next = NULL;
			dom_node_unref(c);
			c = next;
		}

		if (table->table_cols->n == before)
			box_table_cols_add(table, NULL, st,
					box_table_col_span(n), false, false);
		if (table->table_cols->n > first) {
			table->table_cols->group_start[first] = 1;
			table->table_cols->group_end[
					table->table_cols->n - 1] = 1;
		}
	}
}


static void
box_construct_generate(struct box_construct_ctx *ctx,
		       dom_node *n,
		       unsigned depth,
		       html_content *content,
		       struct box *box,
		       const css_computed_style *style)
{
	struct box *gen = NULL;
	enum css_display_e computed_display;
	const css_computed_content_item *c_item;
	bool gen_float;
	bool url_inline = false;
	bool gen_list_item = false;
	char *text;

	/* To determine if an element has a pseudo element, we select
	 * for it and test to see if the returned style's content
	 * property is set to normal.
	 *
	 * `content: none` suppresses the pseudo element just as firmly, and
	 * that is how a design system turns an underline off: bbc.com/sport's
	 * nav gives every ::after a 4px black bar and only the current item
	 * gets `content: ""`, the rest being `content: none`. Treating none
	 * as "generate anyway" underlined the whole menu. */
	if (style == NULL) {
		/* No pseudo element */
		return;
	}
	switch (css_computed_content(style, &c_item)) {
	case CSS_CONTENT_NORMAL:
	case CSS_CONTENT_NONE:
		/* No pseudo element */
		return;
	default:
		break;
	}

	/* `display: none` suppresses the pseudo element outright -- it
	 * generates no box, and no counters either (CSS 2.1 12.5).  Nothing
	 * below tested for it, so a run of text was emitted anyway, and an
	 * icon-font pair drawn as
	 * `::before,::after { content:<icon glyph> }` with
	 * `::before { display:none }`
	 * -- the shape every Apple design-system control ships -- painted the
	 * glyph TWICE.  See box_generate_inline_pseudo() above. */
	if (ns_computed_display(style, false) == CSS_DISPLAY_NONE)
		return;

	{
	  static int genlog;
	  if (genlog < 40) {
		char b[160];
		sprintf(b, "GEN parent_type=%d pseudo_display=%d static=%d pos=%d\n",
			(int) box->type,
			(int) ns_computed_display(style, box_is_root(n)),
			(int) ns_computed_display_static(style),
			(int) css_computed_position(style));
		nsk_log(b);
		genlog++;
	  } }

	/* Nothing to generate unless the parent box can hold a block child.
	 * BOX_BLOCK alone was too strict: the ::after scrim/badge idiom hangs
	 * off containers that are themselves flex or inline-block (CNN's card
	 * image wrapper is `display:flex`), so the generated box -- and with
	 * it the gradient overlay behind the card caption -- was never
	 * created. */
	if (box->type != BOX_BLOCK &&
	    box->type != BOX_FLEX &&
	    box->type != BOX_INLINE_BLOCK &&
	    box->type != BOX_INLINE_FLEX &&
	    box->type != BOX_GRID &&
	    box->type != BOX_INLINE_GRID &&
	    box->type != BOX_TABLE_CELL)
		return;

	/* A pseudo element is a child of its originating element for counter
	 * purposes: its own counter-reset is scoped to the element's contents,
	 * and its counter-increment lands before its own content is read. */
	if (ctx->counters != NULL) {
		if (box_counters_style_uses(style))
			box_counters_need_seed(ctx);
		box_counters_apply(ctx->counters, style, depth + 1);
	}

	text = box_generate_text(ctx, n, content, style);

	/* create box for this element */
	computed_display = ns_computed_display(style, box_is_root(n));

	/* A pseudo element of a flex or grid container is an item of that
	 * container, so it is blockified exactly as a real child is (CSS
	 * Flexbox 1 4, CSS Grid 1 6.1 -- box_construct_element() does the same
	 * for elements). Without this the default `display: inline` sent it
	 * down the text-only path below, where it can only contribute a text
	 * run: git.kolibrios.org's login form draws the rules either side of
	 * the "or" with
	 * `.divider-text::before/::after { content:""; flex:1; border-top:1px }`
	 * and the content is empty, so both lines were simply absent. */
	if (box->type == BOX_FLEX || box->type == BOX_INLINE_FLEX ||
			box->type == BOX_GRID || box->type == BOX_INLINE_GRID) {
		switch (computed_display) {
		case CSS_DISPLAY_INLINE:
		case CSS_DISPLAY_INLINE_BLOCK:
			computed_display = CSS_DISPLAY_BLOCK;
			break;
		case CSS_DISPLAY_INLINE_FLEX:
			computed_display = CSS_DISPLAY_FLEX;
			break;
		case CSS_DISPLAY_INLINE_GRID:
			computed_display = CSS_DISPLAY_GRID;
			break;
		case CSS_DISPLAY_INLINE_TABLE:
			computed_display = CSS_DISPLAY_TABLE;
			break;
		default:
			break;
		}
	}

	/* The block-level displays this path has no box of its own for.
	 *
	 * A table part on a pseudo element is wrapped in an anonymous table
	 * (CSS 2.1 17.2.1), and with nothing but a run of text inside, that
	 * table draws exactly as a block does. A `list-item` is a block with
	 * a marker. Left alone, all of these fell through to the inline text
	 * path, so `div::after { display: table; content: "x" }` ran on at
	 * the end of the div's last line instead of taking a line of its own
	 * (WPT CSS2 after/before-content-display-003, -006 .. -015). The two
	 * column types are never rendered at all (17.2). */
	switch (computed_display) {
	case CSS_DISPLAY_LIST_ITEM:
		gen_list_item = true;
		computed_display = CSS_DISPLAY_BLOCK;
		break;
	case CSS_DISPLAY_TABLE:
	case CSS_DISPLAY_TABLE_ROW_GROUP:
	case CSS_DISPLAY_TABLE_HEADER_GROUP:
	case CSS_DISPLAY_TABLE_FOOTER_GROUP:
	case CSS_DISPLAY_TABLE_ROW:
	case CSS_DISPLAY_TABLE_CELL:
	case CSS_DISPLAY_TABLE_CAPTION:
		computed_display = CSS_DISPLAY_BLOCK;
		break;
	case CSS_DISPLAY_TABLE_COLUMN:
	case CSS_DISPLAY_TABLE_COLUMN_GROUP:
		(void) text;
		return;
	default:
		break;
	}

	/* A `content: url()` pseudo element is a replaced box, and a replaced
	 * box cannot be a bare text run: the default `display: inline` still
	 * needs a box of its own for the image to be drawn in, exactly as an
	 * <img> is inline-level and still has one. box_generate_inline_pseudo()
	 * does this for a pseudo element of an INLINE parent; this is the same
	 * thing for a block one, and docs.google.com needs both -- its Sheets
	 * logo is `.docs-branding-icon-img:before { content: url(sprite.svg) }`
	 * on a `position: absolute` block, so without this the icon in the
	 * top-left corner of the document stayed missing while the rest came
	 * back. */
	if (box_content_uri(style) != NULL &&
			computed_display == CSS_DISPLAY_INLINE) {
		computed_display = CSS_DISPLAY_INLINE_BLOCK;
		/* ...but it is still an inline as far as `width` and
		 * `height` go -- see INTRINSIC_DIM. */
		url_inline = true;
	}

	if (computed_display == CSS_DISPLAY_BLOCK ||
			computed_display == CSS_DISPLAY_TABLE ||
			computed_display == CSS_DISPLAY_FLEX ||
			computed_display == CSS_DISPLAY_GRID ||
			computed_display == CSS_DISPLAY_INLINE_BLOCK ||
			computed_display == CSS_DISPLAY_INLINE_FLEX ||
			computed_display == CSS_DISPLAY_INLINE_GRID) {
		/* An author-declared `display: inline-block` is a box in its
		 * own right whatever its content says, and the reason to
		 * declare it on a pseudo element is almost always to get one:
		 * width, height, a background and a border-radius, with
		 * `content: ''` because there is no text to show. Requiring a
		 * `content: url()` before making the box meant the whole
		 * idiom drew nothing.
		 *
		 * css3test.com's "Specs tested" list is exactly it --
		 * `#specsTested li::before { content:''; display:inline-block;
		 * width:1.2em; height:1.2em; border-radius:50% }` with the
		 * colour from the score class -- so all 150 status dots were
		 * missing (2026-09-08). inline-flex and inline-grid are here
		 * for the same reason; a bare `display: inline` still takes
		 * the text-only path below, where an empty content really
		 * does mean nothing to draw. */
		/* Block-level boxes only -- but `flex` and `grid` are block
		 * level too, and a design system reaches for them on a pseudo
		 * element as readily as on an element. theguardian.com draws
		 * the dividers between its footer pillars with
		 * `li::after { content:''; display:flex; position:absolute;
		 * right:0; top:0; bottom:0; border-left:1px solid }`; with
		 * only BLOCK and TABLE accepted no box was generated at all,
		 * so News/Opinion/Sport/Culture ran together with nothing
		 * between them. */

		/** \todo Not wise to drop const from the computed style */
		gen = box_create(NULL, (css_computed_style *) style,
				false, NULL, NULL, NULL, NULL, content->bctx);
		if (gen == NULL) {
			return;
		}

		/* set box type from computed display (blockified above when
		 * the parent is a flex or grid container) */
		gen->type = box_map[computed_display];

		if (url_inline)
			gen->flags |= INTRINSIC_DIM;

		/* An out-of-flow pseudo element is blockified by
		 * ns_computed_display(), but its static position is still the
		 * one it would have had in flow -- and for the usual
		 * `display:inline` pseudo that is a spot on the line, not a
		 * block below it. Emit it as an inline-block, exactly as
		 * box_construct_element() does for absolute inlines: it then
		 * lands in the inline container and layout_line() records the
		 * static x/y before layout_absolute() takes over.
		 *
		 * apple.com's footer separates the legal links with
		 * `li::after { position:absolute; width:1px; height:10px }`
		 * and no offsets, so it is placed purely by static position:
		 * as a block child every pipe dropped onto its own line under
		 * the link instead of sitting between the items.
		 *
		 * Not inside a flex or grid container: there the inline
		 * container is a trap (box_normalise wraps it in an anonymous
		 * in-flow item), which is why the element path excludes it
		 * too. */
		if ((css_computed_position(style) == CSS_POSITION_ABSOLUTE ||
		     css_computed_position(style) == CSS_POSITION_FIXED) &&
		    gen->type == BOX_BLOCK &&
		    box->type != BOX_FLEX && box->type != BOX_INLINE_FLEX &&
		    box->type != BOX_GRID && box->type != BOX_INLINE_GRID) {
			enum css_display_e sd =
					ns_computed_display_static(style);

			if (sd == CSS_DISPLAY_INLINE ||
			    sd == CSS_DISPLAY_INLINE_BLOCK ||
			    sd == CSS_DISPLAY_INLINE_TABLE ||
			    sd == CSS_DISPLAY_INLINE_FLEX) {
				gen->type = box_map[CSS_DISPLAY_INLINE_BLOCK];
			}
		}

		/* A generated box floats exactly as an element does: it is
		 * blockified above (float does that, and ns_computed_display()
		 * applies it), and then a BOX_FLOAT_* wrapper in the inline
		 * container is what takes it out of the flow so the content
		 * beside it can wrap around.
		 *
		 * Added as a plain block child instead, it was a line of its
		 * own. support.google.com writes its bullets as
		 * `li::before { content:"\2022"; float:left; margin-left:-14px }`
		 * over `li { list-style:none; padding-left:16px }`, so every
		 * item in every list came out two lines tall with a lone
		 * bullet above its text.
		 *
		 * Not inside a flex or grid container: a float is not a thing
		 * there (CSS Flexbox 1 3), which is why the element path
		 * excludes it too. */
		gen_float = (box->type != BOX_FLEX &&
				box->type != BOX_INLINE_FLEX &&
				box->type != BOX_GRID &&
				box->type != BOX_INLINE_GRID &&
				gen->type == BOX_BLOCK &&
				(css_computed_float(style) == CSS_FLOAT_LEFT ||
				 css_computed_float(style) == CSS_FLOAT_RIGHT));

		/* inline-flex and inline-grid are inline-level as well: they
		 * keep their own box type (see box_map), so testing for
		 * INLINE_BLOCK alone put theporndude.com's site icon, an
		 * `.icon-site::before { display:inline-flex }` disc, on a line
		 * of its own above the site name in every category list. */
		if (gen->type == BOX_INLINE_BLOCK ||
				gen->type == BOX_INLINE_FLEX ||
				gen->type == BOX_INLINE_GRID || gen_float) {
			/* Inline-level: it belongs in the inline formatting
			 * context, not in a block of its own. Join the
			 * container that is already open (an `::after` follows
			 * the element's own content) or open one the children
			 * will then join (an `::before` is generated before
			 * they exist) -- box_normalise would otherwise leave
			 * each generated box in its own anonymous container,
			 * which is a separate line. A float lives in the
			 * container too, wrapped, for the same reason. */
			struct box *container = (box->last != NULL &&
					box->last->type ==
						BOX_INLINE_CONTAINER) ?
					box->last : NULL;

			if (container == NULL) {
				container = box_create(NULL, NULL, false, NULL,
						NULL, NULL, NULL,
						content->bctx);
				if (container == NULL) {
					return;
				}
				container->type = BOX_INLINE_CONTAINER;
				box_add_child(box, container);
			}

			if (gen_float) {
				struct box *flt = box_create(NULL, NULL, false,
						NULL, NULL, NULL, NULL,
						content->bctx);
				if (flt == NULL) {
					return;
				}

				flt->type = (css_computed_float(style) ==
						CSS_FLOAT_LEFT) ?
						BOX_FLOAT_LEFT :
						BOX_FLOAT_RIGHT;

				box_add_child(container, flt);
				box_add_child(flt, gen);
			} else {
				box_add_child(container, gen);
			}
		} else {
			box_add_child(box, gen);
		}

		if (gen_list_item)
			box_construct_marker(gen, NULL, ctx, box);

		/* A generated box carries a full computed style, so it can ask
		 * for a background image or a mask exactly like a real element
		 * -- and the masked-icon idiom always does. */
		box_start_style_fetches(content, gen, content->bctx);

		/* ...and a `content` that is a url() makes it a replaced box
		 * showing that image, the same as on an element. */
		box_content_image(content, gen);

		/* Flex and grid too, not just the two block types. A
		 * `content` that is a COUNTER is drawn inside a disc the
		 * pseudo element centres with its own flex box -- the shape
		 * every numbered-steps component ships -- and dropping the
		 * text there left www.firefox.com's carousel with three
		 * white circles and no 01/02/03 in them. The run becomes an
		 * anonymous item of the container, which is what a stray
		 * inline child of a flex or grid box always becomes
		 * (box_normalise_flex()/_grid() wrap it).
		 *
		 * BOX_TABLE is deliberately not here: text in a table box
		 * needs an anonymous row and cell around it, and no pseudo
		 * element in the wild has asked for one. */
		if (text != NULL && (gen->type == BOX_BLOCK ||
				gen->type == BOX_INLINE_BLOCK ||
				gen->type == BOX_FLEX ||
				gen->type == BOX_INLINE_FLEX ||
				gen->type == BOX_GRID ||
				gen->type == BOX_INLINE_GRID))
			box_generate_add_text(gen, style, text, content, true);
	} else if (text != NULL) {
		/* An inline pseudo element with text: no box of its own is
		 * needed, the text run carries the pseudo element's style.
		 * This is what puts back separators drawn with content --
		 * e.g. Bootstrap's breadcrumb "/" divider, which lives in
		 * `.breadcrumb-item + .breadcrumb-item::before`. */
		box_generate_add_text(box, style, text, content, false);
	}
}


/**
 * Construct a list marker box
 *
 * \param box      Box to attach marker to
 * \param title    Current title attribute
 * \param ctx      Box construction context
 * \param parent   Current block-level container
 * \return true on success, false on memory exhaustion
 */
static bool
box_construct_marker(struct box *box,
		     const char *title,
		     struct box_construct_ctx *ctx,
		     struct box *parent)
{
	lwc_string *image_uri;
	struct box *marker;
	enum css_list_style_type_e list_style_type;

	marker = box_create(NULL, box->style, false, NULL, NULL, title,
			NULL, ctx->bctx);
	if (marker == false)
		return false;

	marker->type = BOX_BLOCK;

	list_style_type = css_computed_list_style_type(box->style);

	/** \todo marker content (list-style-type) */
	switch (list_style_type) {
	case CSS_LIST_STYLE_TYPE_DISC:
		/* 2022 BULLET */
		marker->text = (char *) "\342\200\242";
		marker->length = 3;
		break;

	case CSS_LIST_STYLE_TYPE_CIRCLE:
		/* 25CB WHITE CIRCLE */
		marker->text = (char *) "\342\227\213";
		marker->length = 3;
		break;

	case CSS_LIST_STYLE_TYPE_SQUARE:
		/* 25AA BLACK SMALL SQUARE */
		marker->text = (char *) "\342\226\252";
		marker->length = 3;
		break;

	default:
		/* Numerical list counters get handled in layout. */
		/* Fall through. */
	case CSS_LIST_STYLE_TYPE_NONE:
		marker->text = NULL;
		marker->length = 0;
		break;
	}

	if (css_computed_list_style_image(box->style, &image_uri) == CSS_LIST_STYLE_IMAGE_URI &&
	    (image_uri != NULL) &&
	    (nsoption_bool(foreground_images) == true)) {
		nsurl *url;
		nserror error;

		/* TODO: we get a url out of libcss as a lwc string, but
		 *       earlier we already had it as a nsurl after we
		 *       nsurl_joined it.  Can this be improved?
		 *       For now, just making another nsurl. */
		error = nsurl_create(lwc_string_data(image_uri), &url);
		if (error != NSERROR_OK)
			return false;

		if (html_fetch_object(ctx->content,
				      url,
				      marker,
				      image_types,
				      HTML_OBJECT_CONTENT) == false) {
			nsurl_unref(url);
			return false;
		}
		nsurl_unref(url);
	}

	box->list_marker = marker;
	marker->parent = box;

	return true;
}

/**
 * Does an element have this (upper case) HTML tag name?
 *
 * HTML uppercases its element names in the DOM, and a foreign element keeps
 * its own case, so an exact comparison is what is wanted here.
 */
static bool box_node_name_is(dom_node *n, const char *upper)
{
	dom_string *name = NULL;
	dom_node_type type;
	bool match;

	if (dom_node_get_node_type(n, &type) != DOM_NO_ERR ||
			type != DOM_ELEMENT_NODE)
		return false;

	if (dom_node_get_node_name(n, &name) != DOM_NO_ERR || name == NULL)
		return false;

	match = strcmp(dom_string_data(name), upper) == 0;
	dom_string_unref(name);

	return match;
}


/**
 * Is this node hidden because it is inside a closed `<details>`?
 *
 * A closed details shows its first `<summary>` and nothing else. The UA sheet
 * used to say so (`details:not([open]) > *:not(summary){display:none}`), but a
 * UA rule loses to any author rule that gives the child a display of its own,
 * and design systems do exactly that: on www.redhat.com every mega-menu panel
 * is a custom element whose shadow sheet opens with `:host{display:block}`, so
 * the whole navigation rendered permanently expanded across the page. Real
 * browsers do not hide the content with a display of its own either -- it is
 * the details element that declines to render it -- so neither can we.
 *
 * \param n  Element to test
 * \return true if \a n generates no box
 */
/**
 * Is this element a child of the root that this port declines to render?
 *
 * The only children <html> ever has from parsing are <head> and <body> (or
 * <frameset>); anything else in the source is moved into <body>. A script
 * can still append straight to document.documentElement, and two very
 * different things arrive that way.
 *
 * The first is a throwaway probe. airbnb measures the default font size by
 * inserting a <browser-font-size> element there and taking it out again, and
 * building a box for it did more than draw something invisible: every one of
 * those mutations then refused the incremental re-box -- a note on the node,
 * or on <html> when the node is removed, resolves onto the root box, which
 * has no parent to splice against -- and bought a full rebuild instead: 9 of
 * airbnb's 16 full re-boxes, 2100-2500 selections each, logged as
 * `INCDRY BROWSER-FONT-S:inlinecont` and `INCDRY HTML:noparent`. With no box,
 * the "boxless child of the root" filters in dom_event.c drop those notes by
 * themselves.
 *
 * The second is a real, rendered element, and browsers do render it -- the
 * root element's box is an ordinary block container, not a two-slot fixture.
 * www.apple.com's scroll-animation system is built on one: it appends a
 * `position: fixed; width: 100%; height: 100vh; visibility: hidden` <div> to
 * documentElement and reads its clientWidth/clientHeight as the viewport
 * ("cssDimensionsTracker"), because that is a CSS-pixel measure a zoomed or
 * scrollbar-bearing window cannot skew. With no box it measured 0x0, so the
 * homepage ran its whole lazy-image and scroll-keyframe model with
 * `windowHeight = 0`: every `t - 200vh` band collapsed onto the element
 * itself, and the "College, sorted." hero -- display:none behind its inline
 * video until the video is torn down -- never entered its band, so its
 * <picture> kept the 1x1 GIF placeholder Apple ships and the tile drew empty.
 *
 * So the shortcut is kept for exactly the probe idiom and nothing else:
 * unknown (custom) elements, which is what a probe is, plus the metadata
 * elements that build no box wherever they sit -- a loader appending its
 * <script> to <html> is the other case the note filters were written for.
 *
 * <head> is deliberately NOT covered: it is `display: none` in default.css
 * and already builds nothing, so including it would only move which code
 * decides that.
 *
 * \param n  Element to test
 * \return true if \a n is outside the rendered tree entirely
 */
bool box_root_child_unrendered(dom_node *n)
{
	dom_node *parent = NULL;
	dom_node *grand = NULL;
	dom_html_element_type tag = DOM_HTML_ELEMENT_TYPE__UNKNOWN;
	dom_node_type nt = DOM_NODE_TYPE_COUNT;
	bool outside = false;

	if (box_node_name_is(n, "BODY") || box_node_name_is(n, "FRAMESET") ||
			box_node_name_is(n, "HEAD"))
		return false;

	/* A tag type is only meaningful on an element node, and a non-element
	 * child of the root (a stray text node, a comment) never made a box
	 * anyway. */
	if (dom_node_get_node_type(n, &nt) != DOM_NO_ERR ||
			nt != DOM_ELEMENT_NODE)
		return false;

	if (dom_html_element_get_tag_type(n, &tag) != DOM_NO_ERR)
		tag = DOM_HTML_ELEMENT_TYPE__UNKNOWN;

	switch (tag) {
	case DOM_HTML_ELEMENT_TYPE__UNKNOWN:
	case DOM_HTML_ELEMENT_TYPE_SCRIPT:
	case DOM_HTML_ELEMENT_TYPE_STYLE:
	case DOM_HTML_ELEMENT_TYPE_LINK:
	case DOM_HTML_ELEMENT_TYPE_META:
	case DOM_HTML_ELEMENT_TYPE_BASE:
	case DOM_HTML_ELEMENT_TYPE_TITLE:
	case DOM_HTML_ELEMENT_TYPE_NOSCRIPT:
	case DOM_HTML_ELEMENT_TYPE_TEMPLATE:
		break;
	default:
		/* An ordinary element: render it, as a browser does.
		 *
		 * HUNTING (apple.com's cssDimensionsTracker): name the ones
		 * that used to be dropped here. The parent walk costs nothing
		 * once the budget is spent, which matters -- this runs for
		 * every element of every conversion. */
		{
		  static int budget = 64;

		  if (budget > 0) {
			dom_node *p = NULL;

			if (dom_node_get_parent_node(n, &p) == DOM_NO_ERR &&
					p != NULL) {
				if (box_node_name_is(p, "HTML")) {
					dom_string *nm = NULL;
					char b[80];

					budget--;
					dom_node_get_node_name(n, &nm);
					snprintf(b, sizeof(b),
						 "ROOTCHILD render <%.20s>\n",
						 nm ? dom_string_data(nm) : "?");
					if (nm != NULL)
						dom_string_unref(nm);
					nsk_log(b);
				}
				dom_node_unref(p);
			}
		  } }
		return false;
	}

	if (dom_node_get_parent_node(n, &parent) != DOM_NO_ERR ||
			parent == NULL)
		return false;

	/* The parent is the root element iff ITS parent is the document.
	 * Asked of the tree rather than of the document, because this runs
	 * once per element of every box conversion.
	 *
	 * The <html> test is not decoration: the root of an SVG or XML
	 * document is <svg>, or whatever the markup says, and ALL of its
	 * children are ordinary rendered content -- without it the rule
	 * blanks the whole document. */
	if (box_node_name_is(parent, "HTML") &&
	    dom_node_get_parent_node(parent, &grand) == DOM_NO_ERR &&
	    grand != NULL) {
		dom_node_type gt;

		if (dom_node_get_node_type(grand, &gt) == DOM_NO_ERR &&
				gt == DOM_DOCUMENT_NODE)
			outside = true;
		dom_node_unref(grand);
	}

	dom_node_unref(parent);

	return outside;
}


static bool box_in_closed_details(dom_node *n)
{
	dom_node *parent;
	dom_node *child;
	dom_string *open = NULL;
	bool hidden = true;

	parent = html_shadow_parent(n);
	if (parent == NULL)
		return false;

	if (box_node_name_is(parent, "DETAILS") == false) {
		dom_node_unref(parent);
		return false;
	}

	if (dom_element_get_attribute(parent, corestring_dom_open,
			&open) == DOM_NO_ERR && open != NULL) {
		dom_string_unref(open);
		dom_node_unref(parent);
		return false;
	}

	/* The first summary is the disclosure widget itself. A second one is
	 * ordinary content, and stays hidden with the rest. */
	child = html_shadow_first_child(parent);
	while (child != NULL) {
		dom_node *next;

		if (box_node_name_is(child, "SUMMARY")) {
			hidden = (child != n);
			dom_node_unref(child);
			break;
		}

		next = html_shadow_next_sibling(child);
		dom_node_unref(child);
		child = next;
	}

	dom_node_unref(parent);

	return hidden;
}


static inline bool box__style_is_float(const struct box *box)
{
	return css_computed_float(box->style) == CSS_FLOAT_LEFT ||
	       css_computed_float(box->style) == CSS_FLOAT_RIGHT;
}

static inline bool box__is_flex(const struct box *box)
{
	return box->type == BOX_FLEX || box->type == BOX_INLINE_FLEX ||
	       box->type == BOX_GRID || box->type == BOX_INLINE_GRID;
}

static inline bool box__containing_block_is_flex(
		const struct box_construct_props *props)
{
	return props->containing_block != NULL &&
	       box__is_flex(props->containing_block);
}

/* A box that convert_special_elements() gave a form control, and that is
 * now being abandoned instead of attached to the tree.
 *
 * Only the control's back-pointer to THIS box goes. It used to be cleared
 * outright, and the control is shared with every other build of the same
 * element (html_forms_get_control_for_node), so an abandoned duplicate build
 * left the LIVE box's control with gadget->box == NULL: the next caret
 * update in chatgpt.com's composer then handed html_set_focus() a NULL box
 * and box_coords() asserted (2026-09-11). Same rule as box_retire_gadgets().
 *
 * Logged while the duplicate build is still unexplained: the line names the
 * element and says whether the control had already moved on. */
static void box_construct_drop_gadget(struct box *box, const char *why)
{
	struct form_control *g = box->gadget;

	if (g == NULL)
		return;

	{ static int budget = 30;
	  if (budget > 0) { budget--; char lb[160]; dom_string *nm = NULL;
		if (box->node != NULL)
			(void) dom_node_get_node_name(box->node, &nm);
		snprintf(lb, sizeof(lb),
			 "GADGETDROP why=%s <%.16s> box=%p gadget->box=%p\n",
			 why, nm != NULL ? dom_string_data(nm) : "-",
			 (void *) box, (void *) g->box);
		nsk_log(lb);
		if (nm != NULL) dom_string_unref(nm); } }

	if (g->box == box)
		g->box = NULL;
	box->gadget = NULL;
}

/**
 * Construct the box tree for an XML element.
 *
 * \param ctx               Tree construction context
 * \param convert_children  Whether to convert children
 * \return  true on success, false on memory exhaustion
 */
static bool
box_construct_element(struct box_construct_ctx *ctx, bool *convert_children)
{
	dom_string *title0, *s;
	lwc_string *id = NULL;
	enum css_display_e css_display;
	struct box *box = NULL, *old_box, *old_contents_box;
	css_select_results *styles = NULL;
	dom_exception err;
	struct box_construct_props props;
	const css_computed_style *root_style = NULL;
	bool grid_contents_promote = false;

	assert(ctx->n != NULL);

	box_extract_properties(ctx->n, &props);

	if (box_root_child_unrendered(ctx->n)) {
		/* Not rendered, and its children are not reached either.
		 * Same shape as the closed-<details> case below: drop any
		 * box an earlier conversion left, and stop. */
		dom_node_set_user_data(ctx->n,
				corestring_dom___ns_key_box_node_data, NULL,
				NULL, (void *) &old_box);

		*convert_children = false;

		return true;
	}

	if (box_in_closed_details(ctx->n)) {
		/* No box, and no style: nothing here can be reached without
		 * the details being opened, which this port cannot do. Any
		 * box left over from an earlier conversion has to go, or the
		 * ::after pass would walk into a box the tree no longer
		 * holds. */
		dom_node_set_user_data(ctx->n,
				corestring_dom___ns_key_box_node_data, NULL,
				NULL, (void *) &old_box);

		*convert_children = false;

		return true;
	}

	if (props.node_is_root == false && props.containing_block == NULL) {
		/* No ancestor of this element generated a box, so there is
		 * nothing for its own box to hang under.
		 *
		 * box_construct_text() has answered this the same way since
		 * youtube.com/watch first produced it: the walk is over the
		 * FLAT tree, and a node whose slot assignment points into a
		 * shadow tree the page has since discarded (html/shadow.c)
		 * climbs out of the document rather than into it. The element
		 * path kept the upstream assertion -- "Box must have
		 * containing block." -- which holds only for a document that
		 * does not change under the walk. youtube.com's home page
		 * took the browser down there: the <ytd-*> customs around the
		 * discarded fragment compute to inline, so they reach the
		 * inline-container branch below, which asserts.
		 *
		 * Drop the subtree. A box built here could only be attached to
		 * nothing -- the code below already skips box_add_child() when
		 * the containing block is missing, i.e. it built an orphan
		 * that nothing lays out or paints -- and the children would
		 * climb to the same missing ancestor. Any box an earlier
		 * conversion left on the node has to go with it, or the
		 * ::after pass walks into a box this tree no longer holds. */
		{
			static int budget = 20;
			dom_string *nn = NULL;
			char b[160];

			if (budget > 0) {
				budget--;
				if (dom_node_get_node_name(ctx->n,
						&nn) != DOM_NO_ERR) {
					nn = NULL;
				}
				snprintf(b, sizeof b,
					 "NOCB elem=%s style=%d\n",
					 nn != NULL ? dom_string_data(nn) :
						"(none)",
					 props.parent_style != NULL);
				nsk_log(b);
				if (nn != NULL) {
					dom_string_unref(nn);
				}
			}
		}

		dom_node_set_user_data(ctx->n,
				corestring_dom___ns_key_box_node_data, NULL,
				NULL, (void *) &old_box);

		*convert_children = false;

		return true;
	}

	if (props.containing_block != NULL) {
		/* In case the containing block is a pre block, we clear
		 * the PRE_STRIP flag since it is not used if we follow
		 * the pre with a tag */
		props.containing_block->flags &= ~PRE_STRIP;
	}

	if (props.node_is_root == false) {
		if (ctx->root_box != NULL) {
			root_style = ctx->root_box->style;
		} else {
			/* A SUBTREE conversion never meets the root element,
			 * so ctx->root_box stays NULL -- and on ColibriOS
			 * reading through that NULL did not even fault:
			 * address 0 is the app image, so every incremental
			 * re-box quietly selected against a constant garbage
			 * "root style" pointing into the binary, and the
			 * style cache then took a reference on it
			 * (STYLEHAZARD ref count=0x72703866 -- ASCII "rp8f",
			 * string bytes where a refcount should be). Use the
			 * published root style instead; it is the same
			 * pointer a full conversion would have handed over,
			 * so the cache's identity checks keep meaning what
			 * they say. */
			root_style = ctx->content->unit_len_ctx.root_style;
		}
	}

	{ nsk_selsrc[0]++; }
	styles = html_box_get_style(ctx->content, props.parent_style,
			root_style, ctx->n, true);
	if (styles == NULL)
		return false;

	/* Extract title attribute, if present */
	err = dom_element_get_attribute(ctx->n, corestring_dom_title, &title0);
	if (err != DOM_NO_ERR)
		return false;

	if (title0 != NULL) {
		char *t = squash_whitespace(dom_string_data(title0));

		dom_string_unref(title0);

		if (t == NULL)
			return false;

		props.title = talloc_strdup(ctx->bctx, t);

		free(t);

		if (props.title == NULL)
			return false;
	}

	/* Extract id attribute, if present */
	err = dom_element_get_attribute(ctx->n, corestring_dom_id, &s);
	if (err != DOM_NO_ERR)
		return false;

	if (s != NULL) {
		err = dom_string_intern(s, &id);
		if (err != DOM_NO_ERR)
			id = NULL;

		dom_string_unref(s);
	}

	box = box_create(styles, styles->styles[CSS_PSEUDO_ELEMENT_NONE], false,
			props.href, props.target, props.title, id,
			ctx->bctx);
	if (box == NULL)
		return false;

	/* If this is the root box, add it to the context */
	if (props.node_is_root) {
		ctx->root_box = box;

		/* Publish the root style to the unit conversion context now,
		 * not in html_reformat_inner(): `rem` resolves against the
		 * root element's computed font-size, and every descendant's
		 * font-size is computed here, during selection, long before
		 * the first reformat. With root_style still NULL libcss falls
		 * back to font_size_default, so the near-universal
		 * `html { font-size: 62.5% } ... { font-size: 1.6rem }` idiom
		 * came out 1.6x too large -- webkit.org rendered at 23.5px
		 * body text instead of 14.7px, and so did every other site
		 * using that pattern.
		 *
		 * The root element's own `rem` lengths still resolve against
		 * the default, which is what CSS Values 3 asks for: it is set
		 * only after this element's style has been selected. */
		html_set_root_style(ctx->content, box->style);
	}

	/* Deal with colspan/rowspan */
	err = dom_element_get_attribute(ctx->n, corestring_dom_colspan, &s);
	if (err != DOM_NO_ERR)
		return false;

	if (s != NULL) {
		const char *val = dom_string_data(s);

		if ('0' <= val[0] && val[0] <= '9')
			box->columns = strtol(val, NULL, 10);

		dom_string_unref(s);
	}

	err = dom_element_get_attribute(ctx->n, corestring_dom_rowspan, &s);
	if (err != DOM_NO_ERR)
		return false;

	if (s != NULL) {
		const char *val = dom_string_data(s);

		if ('0' <= val[0] && val[0] <= '9')
			box->rows = strtol(val, NULL, 10);

		dom_string_unref(s);
	}

	css_display = ns_computed_display_static(box->style);

	/* Set box type from computed display.
	 *
	 * Not for the root: it is forced to BLOCK below, and this arm ran
	 * FIRST, so a root that computes to `position:absolute; display:
	 * inline` came out INLINE_BLOCK -- an inline-level box with nowhere
	 * to put it (the container is only made for non-roots), and the
	 * assertion further down ended the browser. music.youtube.com
	 * (2026-09-11): the `.html5-main-video` element, absolute inline,
	 * reached box_construct_element() as the root of a subtree build. */
	if (props.node_is_root == false &&
			(css_computed_position(box->style) == CSS_POSITION_ABSOLUTE ||
			 css_computed_position(box->style) == CSS_POSITION_FIXED) &&
			(css_display == CSS_DISPLAY_INLINE ||
			 css_display == CSS_DISPLAY_INLINE_BLOCK ||
			 css_display == CSS_DISPLAY_INLINE_TABLE ||
			 css_display == CSS_DISPLAY_INLINE_FLEX) &&
			(props.containing_block == NULL ||
			 (props.containing_block->type != BOX_FLEX &&
			  props.containing_block->type != BOX_INLINE_FLEX &&
			  props.containing_block->type != BOX_GRID &&
			  props.containing_block->type != BOX_INLINE_GRID))) {
		/* Special case for absolute positioning: make absolute inlines
		 * into inline block so that the boxes are constructed in an
		 * inline container as if they were not absolutely positioned.
		 * Layout expects and handles this.
		 *
		 * NOT inside a flex container: there the inline container is a
		 * trap. box_normalise_flex() wraps any inline-container child
		 * in an implied BOX_BLOCK flex item, and that anonymous
		 * wrapper has a blank (static) style -- so the out-of-flow box
		 * came back as a real flex item and consumed main-axis space.
		 * That is what put a gap in Gitea's sidebar search field: its
		 * `.global-shortcut-wrapper>kbd{position:absolute;right:6px}`
		 * shortcut hint should sit ON the field's right edge, but the
		 * wrapper it was buried in pushed the field aside instead.
		 * Fall through to the blockification below, which makes it a
		 * BOX_BLOCK child that layout_flex() correctly skips.
		 *
		 * `inline-flex` keeps its flex-ness: an INLINE_FLEX box is
		 * inline-level exactly as an inline-block is -- it sits in the
		 * inline container and layout_line() records its static
		 * position the same way -- but it still lays its children out
		 * as flex items. Flattening it to INLINE_BLOCK threw the flex
		 * container away, so the children stacked as blocks:
		 * dockapps.net draws the page's fake Window Maker title bar
		 * with `#titlebar{position:absolute;display:inline-flex}` and
		 * the minimise button, the title and the close button came out
		 * on three separate rows instead of one. */
		box->type = (css_display == CSS_DISPLAY_INLINE_FLEX) ?
				box_map[CSS_DISPLAY_INLINE_FLEX] :
				box_map[CSS_DISPLAY_INLINE_BLOCK];
	} else if (props.node_is_root) {
		/* Special case for root element: force it to BLOCK, or the
		 * rest of the layout will break. */
		box->type = BOX_BLOCK;
	} else {
		/* Normal mapping */
		box->type = box_map[ns_computed_display(box->style,
				props.node_is_root)];

		/* No containing block means no ancestor generated a box; the
		 * whole blockification question is then moot. Reading the type
		 * through the NULL was not caught here: address 0 is mapped on
		 * ColibriOS, so it quietly answered with whatever byte of the
		 * app image sits at that offset. */
		if (props.containing_block != NULL &&
		    (props.containing_block->type == BOX_FLEX ||
		     props.containing_block->type == BOX_INLINE_FLEX ||
		     props.containing_block->type == BOX_GRID ||
		     props.containing_block->type == BOX_INLINE_GRID)) {
			/* Blockification (CSS Flexbox 1 §4, CSS Grid 1 §6.1):
			 * the display of an in-flow child of a flex or grid
			 * container is blockified, so each inline-level
			 * element child becomes its own block-level item.
			 * Without blockifying plain inline elements they were
			 * instead collected into a single shared inline
			 * container -- which box_normalise then wrapped as
			 * ONE anonymous item, so e.g.
			 * `<a>Leency</a><span>and</span><a>Burer</a>` rendered
			 * as one run with no column-gap between the elements
			 * (git.kolibrios.org commit author line). */
			switch (box->type) {
			case BOX_INLINE_FLEX:
				box->type = BOX_FLEX;
				break;
			case BOX_INLINE_GRID:
				box->type = BOX_GRID;
				break;
			case BOX_INLINE_BLOCK:
				box->type = BOX_BLOCK;
				break;
			case BOX_INLINE:
				box->type = BOX_BLOCK;
				break;
			default:
				break;
			}
		}
	}

	/*
	 * A display:contents element generates no box at all -- its children
	 * are promoted to the nearest ancestor that does have a box (see
	 * box_extract_properties()). Inside a grid container that is exactly
	 * the CSS Grid behaviour: the promoted children become grid items.
	 */
	if (props.node_is_root == false) {
		uint8_t raw_display = css_computed_display(box->style, false);

		if ((raw_display == CSS_DISPLAY_BLOCK ||
				raw_display == CSS_DISPLAY_INLINE_BLOCK ||
				raw_display == CSS_DISPLAY_LIST_ITEM) &&
				box->object == NULL) {
			/* CSS multi-column (`column-count:N`): netsurf has no
			 * fragmentation, so the content collapses into one
			 * column (BBC's footer nav `<ul class=Columns>` with
			 * column-count:5). Proxy the container onto the grid
			 * engine, which gives multicol the two things it needs
			 * and a table cannot express: N columns of EQUAL width,
			 * and a real `column-gap` between them. The items are
			 * placed COLUMN-FIRST -- multicol fills each column
			 * top-to-bottom before the next -- in layout_grid.c.
			 *
			 * Being a grid container also blockifies the children
			 * (CSS Grid 1 6.1), so each becomes its own item:
			 * wired.com's footer nav is a `column-count: 2` list of
			 * `display: inline-block` items, which as table content
			 * were all collected into one anonymous inline
			 * container and so shared a single cell. */
			int32_t ncol = 0;
			css_fixed cw = 0;
			css_unit cwu = CSS_UNIT_PX;
			/* `column-width` (or the `columns` shorthand with a
			 * length, BBC's footer at narrow viewports) also makes
			 * a multicol container; the used count is derived from
			 * the available width in layout_grid.c. */
			if ((css_computed_column_count(box->style, &ncol) ==
					CSS_COLUMN_COUNT_SET &&
					FIXTOINT(ncol) > 1) ||
					css_computed_column_width(box->style,
						&cw, &cwu) ==
						CSS_COLUMN_WIDTH_SET) {
				box->type = BOX_GRID;
				box->flags |= IS_MULTICOL;
			}
		}

		if (raw_display == CSS_DISPLAY_CONTENTS) {
			grid_contents_promote = true;
		}
	}

	if (convert_special_elements(ctx->n,
				     ctx->content,
				     box,
				     convert_children) == false) {
		return false;
	}

	/* CSS counters (CSS 2.1 12.4). The element's own counter-reset and
	 * counter-increment take effect before anything reads a counter, and
	 * that includes its own ::before. `display: none` elements are skipped:
	 * they neither reset nor increment, and *convert_children below stops
	 * the walk from reaching their subtree at all. */
	/* ::first-letter: a block container with the pseudo element starts
	 * looking for its letter; a replaced or atomic inline met first ends
	 * the search (the first thing on the line is not a letter). */
	if (box->styles != NULL &&
			box->styles->styles[CSS_PSEUDO_ELEMENT_FIRST_LETTER] !=
				NULL &&
			(box->type == BOX_BLOCK || box->type == BOX_TABLE_CELL ||
			 box->type == BOX_INLINE_BLOCK)) {
		ctx->fl_owner = box;
		ctx->fl_style =
			box->styles->styles[CSS_PSEUDO_ELEMENT_FIRST_LETTER];
	} else if (ctx->fl_owner != NULL &&
			((box->flags & IS_REPLACED) ||
			 box->type == BOX_INLINE_BLOCK ||
			 box->type == BOX_TABLE)) {
		ctx->fl_owner = NULL;
	}

	/* Table columns build no box (BOX_NONE) but ARE rendered elements, so
	 * their counter properties count (WPT counter-increment-applies-to-005
	 * and -006 read 0 instead of 5). */
	if (ctx->counters != NULL && box->style != NULL &&
			(box->type != BOX_NONE ||
			 ns_computed_display(box->style, props.node_is_root) ==
				CSS_DISPLAY_TABLE_COLUMN ||
			 ns_computed_display(box->style, props.node_is_root) ==
				CSS_DISPLAY_TABLE_COLUMN_GROUP) &&
			ns_computed_display(box->style, props.node_is_root) !=
				CSS_DISPLAY_NONE) {
		if (box_counters_style_uses(box->style))
			box_counters_need_seed(ctx);
		box_counters_apply(ctx->counters, box->style, ctx->depth);
	}

	/* `content: url(...)` on an ordinary element: the element IS that
	 * image, so it becomes a replaced box and its own children are not
	 * rendered (CSS Content 3 2.1). Answered before the pseudo elements
	 * below, because a replaced element has none -- which is exactly what
	 * docs.google.com relies on: it declares the sprite on both
	 * `.docs-icon-img` and `.docs-icon-img:before`, and only one of them
	 * may draw. */
	if (ns_computed_display(box->style, props.node_is_root) !=
			CSS_DISPLAY_NONE &&
			box_content_image(ctx->content, box))
		*convert_children = false;

	/* Handle the :before pseudo element */
	if (!(box->flags & IS_REPLACED)) {
		box_construct_generate(ctx, ctx->n, ctx->depth, ctx->content, box,
				box->styles->styles[CSS_PSEUDO_ELEMENT_BEFORE]);
	}

	if (box->type == BOX_NONE || (ns_computed_display(box->style,
			props.node_is_root) == CSS_DISPLAY_NONE &&
			props.node_is_root == false)) {
		/* TEMPORARY: part of the dynamic-DOM trace armed by a click
		 * (see nsk_dom_trace in dom_event.c). Says which elements the
		 * re-box dropped, so a menu that stayed display:none after its
		 * class was toggled shows up in the log. */
		{
			if (nsk_dom_trace > 0)
				nsk_dom_trace_node("nobox", ctx->n);
		}
		/* A table column records its style on the table before
		 * the box goes: backgrounds and collapsed borders come
		 * from it (see struct box_table_cols). */
		if (props.containing_block != NULL &&
				props.containing_block->type == BOX_TABLE &&
				box->style != NULL &&
				(ns_computed_display(box->style, false) ==
					CSS_DISPLAY_TABLE_COLUMN ||
				 ns_computed_display(box->style, false) ==
					CSS_DISPLAY_TABLE_COLUMN_GROUP)) {
			box_table_record_cols(ctx->content,
					props.containing_block, ctx->n,
					ns_computed_display(box->style, false),
					props.parent_style, root_style);
		}

		css_select_results_destroy(styles);
		box->styles = NULL;
		box->style = NULL;

		/* Invalidate associated gadget, if any */
		box_construct_drop_gadget(box, "nobox");

		/* Same for an iframe descriptor. convert_special_elements()
		 * above has already run box_iframe(), which pointed the
		 * descriptor at this box -- and only now do we know the box is
		 * being abandoned rather than attached to the tree. That is
		 * not a rare corner: a frame that nothing paints is exactly
		 * how cross-domain storage, payment and OAuth frames are
		 * written (box_iframe() says so itself), so on a real page it
		 * is most of them.
		 *
		 * Left linked, the descriptor kept handing browser_window_
		 * iframe_link_box() a box that layout never reaches, whose
		 * width is therefore still box_create()'s UNKNOWN_WIDTH --
		 * INT_MAX. box_bounds() passes that on as a real width, so the
		 * frame was sized 2147483647x0 and its document laid out at
		 * 2147483631px; and because browser_window_set_dimensions()
		 * only reformats on a CHANGE, the wrong size then stuck for
		 * the life of the page. bbc.com article pages carried three
		 * such frames (Optimizely's client_storage plus two
		 * about:blank). */
		if (box->flags & IFRAME) {
			html_iframe_unlink_box(ctx->content, box);
			box->flags &= ~IFRAME;
		}

		/* Can't do this, because the lifetimes of boxes and gadgets
		 * are inextricably linked. Fortunately, talloc will save us
		 * (for now) */
		/* box_free_box(box); */

		/* The node -> box mapping is only written for elements that
		 * keep a box, so an element that HAD one and is reconverted
		 * as display:none kept its old pointer -- into the previous
		 * tree. box_for_node() then answered every measurement of
		 * the hidden element from that stale box: offsetWidth of a
		 * closed fancybox wrap stayed 880, jQuery's :visible stayed
		 * true, and reopening the gallery ran the is-already-open
		 * path into a TypeError. Same clear as box_in_closed_details
		 * above. */
		dom_node_set_user_data(ctx->n,
				corestring_dom___ns_key_box_node_data, NULL,
				NULL, (void *) &old_box);

		*convert_children = false;

		return true;
	}

	if (grid_contents_promote) {
		/* display:contents: this element generates no box.  We leave it
		 * unregistered (no DOM node -> box mapping) so its children
		 * attach to the nearest ancestor with a box, but -- unlike
		 * display:none -- we still convert those children.
		 *
		 * Its computed style must survive even so: inheritance runs
		 * through a display:contents element (CSS Display 3 3.1), and
		 * destroying the style here made the children inherit from the
		 * nearest BOXED ancestor instead, losing every inherited
		 * property and every custom property the element declared.
		 * meta.com puts the navbar's white colour token on exactly
		 * such a wrapper. So keep the box purely as a style carrier,
		 * under its own key; box_extract_properties() reads it, and
		 * the destructor frees the select results with the box
		 * context. */
		box->flags |= CLONE;	/* box_free_box() must not double-free */
		talloc_set_destructor(box, box_contents_style_destructor);

		/* Same stale-mapping clear as the display:none path above, and
		 * for a worse reason. An element that HAD a box -- bbc.com's
		 * SC sheet is an inline <style>, so the first conversions run
		 * before it is parsed and the wrapper computes plain block --
		 * and is reconverted as display:contents kept its old pointer
		 * into the previous generation's tree. box_for_node() then
		 * fed that dead box to box_extract_properties() as the
		 * CHILDREN'S containing block, so the whole subtree was built
		 * attached to a tree nothing lays out or paints: bbc.com's
		 * vermont-grid (the entire top news block) was in the DOM,
		 * computed display:grid, and never got a visible box. With
		 * the mapping cleared the children climb to the nearest live
		 * ancestor box, which is what display:contents means. */
		dom_node_set_user_data(ctx->n,
				corestring_dom___ns_key_box_node_data, NULL,
				NULL, (void *) &old_box);

		if (dom_node_set_user_data(ctx->n,
				corestring_dom___ns_key_contents_style_node_data,
				box, NULL, (void *) &old_contents_box) !=
				DOM_NO_ERR) {
			/* Without the mapping the style is unreachable, so it
			 * would only be a leak waiting for the box context. */
			talloc_set_destructor(box, NULL);
			css_select_results_destroy(styles);
			box->styles = NULL;
			box->style = NULL;
		} else if (box->node == NULL) {
			/* So the destructor can find, and retire, the
			 * mapping above when the carrier dies. */
			box->node = dom_node_ref(ctx->n);
		}

		box_construct_drop_gadget(box, "contents");

		*convert_children = true;

		return true;
	}

	/* Attach DOM node to box */
	err = dom_node_set_user_data(ctx->n,
			corestring_dom___ns_key_box_node_data, box, NULL,
			(void *) &old_box);
	if (err != DOM_NO_ERR)
		return false;

	/* Attach box to DOM node */
	box->node = dom_node_ref(ctx->n);

	if (props.inline_container == NULL &&
			(box->type == BOX_INLINE ||
			 box->type == BOX_BR ||
			 box->type == BOX_INLINE_BLOCK ||
			 box->type == BOX_INLINE_FLEX ||
			 box->type == BOX_INLINE_GRID ||
			 (box__style_is_float(box) &&
			  !box__containing_block_is_flex(&props))) &&
			props.node_is_root == false) {
		/* Found an inline child of a block without a current container
		 * (i.e. this box is the first child of its parent, or was
		 * preceded by block-level siblings) */
		assert(props.containing_block != NULL &&
				"Box must have containing block.");

		props.inline_container = box_create(NULL, NULL, false, NULL,
				NULL, NULL, NULL, ctx->bctx);
		if (props.inline_container == NULL)
			return false;

		props.inline_container->type = BOX_INLINE_CONTAINER;

		box_add_child(props.containing_block, props.inline_container);
	}

	if (box_start_style_fetches(ctx->content, box, ctx->bctx) == false)
		return false;

	if (*convert_children)
		box->flags |= CONVERT_CHILDREN;

	if (box->type == BOX_INLINE || box->type == BOX_BR ||
			box->type == BOX_INLINE_FLEX ||
			box->type == BOX_INLINE_GRID ||
			box->type == BOX_INLINE_BLOCK) {
		/* Inline container must exist, as we'll have created it above
		 * if it didn't -- unless this is a root (the creation above
		 * skips roots) that some special-element path turned inline.
		 * That used to be an assert(), and an assert here is the
		 * whole browser gone for one element nothing can lay out
		 * anyway. Name it and drop the box instead, the same way the
		 * missing-containing-block case above does. */
		if (props.inline_container == NULL) {
			static int budget = 20;
			dom_string *nn = NULL;
			dom_node *par = NULL;
			char b[200];

			if (budget > 0) {
				budget--;
				if (dom_node_get_node_name(ctx->n, &nn) !=
						DOM_NO_ERR)
					nn = NULL;
				if (dom_node_get_parent_node(ctx->n, &par) !=
						DOM_NO_ERR)
					par = NULL;
				snprintf(b, sizeof b,
					 "INLNOCONT elem=%s type=%d root=%d "
					 "parent=%d cb=%d\n",
					 nn != NULL ? dom_string_data(nn) :
						"(none)",
					 (int) box->type,
					 props.node_is_root ? 1 : 0,
					 par != NULL ? 1 : 0,
					 props.containing_block != NULL ? 1 : 0);
				nsk_log(b);
				if (nn != NULL)
					dom_string_unref(nn);
				if (par != NULL)
					dom_node_unref(par);
			}

			dom_node_set_user_data(ctx->n,
					corestring_dom___ns_key_box_node_data,
					NULL, NULL, (void *) &old_box);
			dom_node_unref(box->node);
			box->node = NULL;

			box_construct_drop_gadget(box, "noparent");

			*convert_children = false;

			return true;
		}

		box_add_child(props.inline_container, box);

		/* ::before of an inline element: it goes into the same
		 * container, right after the element's own BOX_INLINE, which
		 * is where the container ends at this moment. The ::before
		 * handled above generates nothing for an inline parent. */
		if (box->type == BOX_INLINE && !(box->flags & IS_REPLACED)) {
			box_generate_inline_pseudo(ctx, ctx->n, ctx->depth,
					ctx->content, box,
					props.inline_container,
					box->styles->styles[
						CSS_PSEUDO_ELEMENT_BEFORE]);
		}
	} else {
		if (ns_computed_display(box->style, props.node_is_root) ==
				CSS_DISPLAY_LIST_ITEM) {
			/* List item: compute marker */
			if (box_construct_marker(box, props.title, ctx,
					props.containing_block) == false)
				return false;
		}

		if (props.node_is_root == false &&
				box__containing_block_is_flex(&props) == false &&
				(css_computed_float(box->style) ==
				CSS_FLOAT_LEFT ||
				css_computed_float(box->style) ==
				CSS_FLOAT_RIGHT)) {
			/* Float: insert a float between the parent and box. */
			struct box *flt = box_create(NULL, NULL, false,
					props.href, props.target, props.title,
					NULL, ctx->bctx);
			if (flt == NULL)
				return false;

			if (css_computed_float(box->style) == CSS_FLOAT_LEFT)
				flt->type = BOX_FLOAT_LEFT;
			else
				flt->type = BOX_FLOAT_RIGHT;

			box_add_child(props.inline_container, flt);
			box_add_child(flt, box);
		} else if (props.containing_block != NULL &&
				props.containing_block->type == BOX_TABLE &&
				props.containing_block->parent != NULL &&
				ns_computed_display(box->style,
					props.node_is_root) ==
					CSS_DISPLAY_TABLE_CAPTION) {
			/* <caption>: there is no caption box type, so lift it
			 * out as a plain block immediately before the table.
			 * Left inside, box_normalise wraps it in an anonymous
			 * cell, which shrink-wraps the caption text and shunts
			 * the whole table to its right. */
			struct box *table = props.containing_block;
			struct box *host = table->parent;

			/* A FLOATED table's parent is its float box, which
			 * lays out exactly one child. Lifted in there, the
			 * caption became that child and the table was never
			 * laid out at all (w0 h0) while the float took the
			 * caption's width -- en.wikipedia's infobox title
			 * sat alone at the line end, and every
			 * `figure{display:table;float:right}` became a
			 * full-width figcaption band that squeezed the text
			 * beside it into 150px lines. Give the float an
			 * anonymous block to hold caption and table; its
			 * width follows the table (the float branch of
			 * layout.c's inline min/max pass). */
			if ((host->type == BOX_FLOAT_LEFT ||
			     host->type == BOX_FLOAT_RIGHT) &&
			    host->children == table && table->next == NULL) {
				nscss_select_ctx sctx;
				css_computed_style *ws;
				struct box *wrap;

				sctx.ctx = ctx->content->select_ctx;
				sctx.quirks = (ctx->content->quirks ==
						DOM_DOCUMENT_QUIRKS_MODE_FULL);
				sctx.base_url = ctx->content->base_url;
				sctx.universal = ctx->content->universal;
				ws = nscss_get_blank_style(&sctx,
						&ctx->content->unit_len_ctx,
						table->style);
				if (ws == NULL)
					return false;
				wrap = box_create(NULL, ws, true, NULL, NULL,
						NULL, NULL, ctx->bctx);
				if (wrap == NULL) {
					css_computed_style_destroy(ws);
					return false;
				}
				wrap->type = BOX_BLOCK;
				wrap->parent = host;
				host->children = host->last = wrap;
				wrap->children = wrap->last = table;
				table->parent = wrap;
				table->prev = NULL;
				host = wrap;
			}

			box->parent = host;
			box->next = table;
			box->prev = table->prev;
			if (table->prev != NULL)
				table->prev->next = box;
			else
				table->parent->children = box;
			table->prev = box;
		} else {
			/* Non-floated block-level box: add to containing block
			 * if there is one. If we're the root box, then there
			 * won't be. */
			if (props.containing_block != NULL)
				box_add_child(props.containing_block, box);
		}
	}

	return true;
}


/**
 * Complete construction of the box tree for an element.
 *
 * \param ctx      Box construction context
 * \param n        DOM node to construct for
 * \param depth    Flat-tree depth of \a n
 *
 * This will be called after all children of an element have been processed
 */
/**
 * Whether \a b is an inline container holding nothing but whitespace text.
 */
static bool box_is_blank_inline_container(const struct box *b)
{
	const struct box *c;
	size_t i;

	if (b->type != BOX_INLINE_CONTAINER)
		return false;
	for (c = b->children; c != NULL; c = c->next) {
		if (c->type != BOX_TEXT)
			return false;
		for (i = 0; i < c->length; i++) {
			char ch = c->text[i];
			if (ch != ' ' && ch != '\t' && ch != '\n' && ch != '\r')
				return false;
		}
	}
	return true;
}


/**
 * Move a multicol proxy (box.h IS_MULTICOL) from a container down onto its
 * sole block child.
 *
 * The grid proxy distributes the container's ITEMS over the columns, but
 * the common shape wraps the real items in one list: Wikipedia's notes are
 * `<div class="mw-references-columns" style="column-width:30em"><ol>`, so
 * the whole `<ol>` was one item and filled the first column, leaving the
 * second empty. Real multicol fragments the flow, so it is the `<li>`s that
 * end up in the columns; making the `<ol>` the grid gets the same result.
 * The child has no column-* of its own -- layout_grid.c reads them from the
 * parent (grid_multicol_style()).
 */
static void box_multicol_descend(struct box *box)
{
	struct box *c, *only = NULL;
	unsigned n_items = 0;

	if (box->type != BOX_GRID || (box->flags & IS_MULTICOL) == 0)
		return;

	for (c = box->children; c != NULL; c = c->next) {
		if (box_is_blank_inline_container(c))
			continue;
		if (c->type != BOX_BLOCK || only != NULL)
			return;
		only = c;
	}
	if (only == NULL || only->object != NULL || only->style == NULL ||
			(only->flags & (IS_REPLACED | IS_MULTICOL)) != 0)
		return;

	for (c = only->children; c != NULL; c = c->next)
		if (!box_is_blank_inline_container(c))
			n_items++;
	if (n_items < 2)
		return;

	box->type = BOX_BLOCK;	/* keeps IS_MULTICOL: the style source */
	only->type = BOX_GRID;
	only->flags |= IS_MULTICOL;
}


static void box_construct_element_after(struct box_construct_ctx *ctx,
		dom_node *n, unsigned depth)
{
	html_content *content = ctx->content;
	struct box_construct_props props;
	struct box *box = box_for_node(n);

	assert(box != NULL);

	box_extract_properties(n, &props);

	if (box == ctx->fl_owner)
		ctx->fl_owner = NULL;

	if (box->type == BOX_INLINE || box->type == BOX_BR) {
		/* Insert INLINE_END into containing block */
		struct box *inline_end;
		bool has_children;
		dom_exception err;

		err = dom_node_has_child_nodes(n, &has_children);
		if (err != DOM_NO_ERR)
			return;

		if (has_children == false ||
				(box->flags & CONVERT_CHILDREN) == 0) {
			/* No children, or didn't want children converted: no
			 * BOX_INLINE_END to close -- but the ::after still
			 * generates, and returning here dropped it.
			 *
			 * The icon idiom is exactly this shape. ventusky.com's
			 * map buttons are `<a class="ii"><span></span></a>`
			 * with `menu a span:after{content:"";
			 * position:absolute; background-image:url(icon.svg)}`,
			 * so every one of the search/menu/settings glyphs was
			 * missing and the buttons painted as bare white pills.
			 *
			 * props.inline_container is the container the empty
			 * inline was itself added to, which is where its
			 * ::after belongs -- and it is already open, since the
			 * inline is in it. */
			if (!(box->flags & IS_REPLACED) &&
					props.inline_container != NULL &&
					box->styles != NULL) {
				box_generate_inline_pseudo(ctx, n, depth,
					content, box,
					props.inline_container,
					box->styles->styles[
						CSS_PSEUDO_ELEMENT_AFTER]);
			}
			return;
		}

		if (props.inline_container == NULL) {
			/* Create inline container if we don't have one */
			props.inline_container = box_create(NULL, NULL, false,
					NULL, NULL, NULL, NULL, content->bctx);
			if (props.inline_container == NULL)
				return;

			props.inline_container->type = BOX_INLINE_CONTAINER;

			box_add_child(props.containing_block,
					props.inline_container);
		}

		/* ::after of an inline element, before its BOX_INLINE_END so
		 * the generated text falls inside the pair. */
		if (!(box->flags & IS_REPLACED)) {
			box_generate_inline_pseudo(ctx, n, depth, content, box,
					props.inline_container,
					box->styles->styles[
						CSS_PSEUDO_ELEMENT_AFTER]);
		}

		inline_end = box_create(NULL, box->style, false,
				box->href, box->target, box->title,
				box->id == NULL ? NULL :
				lwc_string_ref(box->id), content->bctx);
		if (inline_end != NULL) {
			inline_end->type = BOX_INLINE_END;

			assert(props.inline_container != NULL);

			box_add_child(props.inline_container, inline_end);

			box->inline_end = inline_end;
			inline_end->inline_end = box;
		}
	} else if (!(box->flags & IS_REPLACED)) {
		/* Handle the :after pseudo element */
		box_construct_generate(ctx, n, depth, content, box,
				box->styles->styles[CSS_PSEUDO_ELEMENT_AFTER]);
		box_multicol_descend(box);
	}
}


/**
 * Find the next node in the flat tree, completing element construction
 * where appropriate.
 *
 * The walk goes over the flat tree rather than the DOM tree, so that a shadow
 * host renders its shadow content and each `<slot>` renders the light children
 * assigned to it (html/shadow.c). With no declarative shadow DOM on the page
 * the html_shadow_*() accessors are the plain DOM ones.
 *
 * \param ctx               Box construction context; its depth is updated
 * \param n                 Current node
 * \param convert_children  Whether to consider children of \a n
 * \return Next node to process, or NULL if complete
 *
 * \note \a n will be unreferenced
 */
static dom_node *
next_node(struct box_construct_ctx *ctx, dom_node *n, bool convert_children)
{
	html_content *content = ctx->content;
	dom_node *next = NULL;

	if (convert_children) {
		next = html_shadow_first_child(n);
	}

	if (next != NULL) {
		ctx->depth++;
		dom_node_unref(n);
	} else {
		/* The subtree horizon: never take the subtree root's own
		 * siblings -- reaching here with n == subtree_root (either
		 * childless or with its children done) is the end of the
		 * walk. Falling through with next == NULL runs the ::after
		 * and counter-leave below and then stops in the climb. */
		next = (ctx->subtree_root != NULL && n == ctx->subtree_root)
			? NULL : html_shadow_next_sibling(n);

		if (next != NULL) {
			/* The ::after pseudo element is the last child, so it
			 * still sees the counters the real children created;
			 * leaving the element is what discards them. */
			if (box_for_node(n) != NULL)
				box_construct_element_after(ctx, n, ctx->depth);
			box_counters_leave(ctx->counters, ctx->depth);
			dom_node_unref(n);
		} else {
			if (box_for_node(n) != NULL)
				box_construct_element_after(ctx, n, ctx->depth);
			box_counters_leave(ctx->counters, ctx->depth);

			while (box_is_root(n) == false &&
			       (ctx->subtree_root == NULL ||
				n != ctx->subtree_root)) {
				dom_node *parent = NULL;
				dom_node *parent_next = NULL;

				parent = html_shadow_parent(n);
				if (parent == NULL) {
					dom_node_unref(n);
					return NULL;
				}

				parent_next = html_shadow_next_sibling(parent);

				/* A sibling of the subtree root's ancestors
				 * -- or of the root itself -- is outside the
				 * horizon: keep climbing INTO the root so its
				 * ::after and counter scope close, and stop
				 * there. */
				if (parent_next != NULL &&
				    (ctx->subtree_root == NULL ||
				     parent != ctx->subtree_root)) {
					dom_node_unref(parent_next);
					dom_node_unref(parent);
					break;
				}
				if (parent_next != NULL)
					dom_node_unref(parent_next);

				dom_node_unref(n);
				n = parent;
				parent = NULL;

				ctx->depth--;

				if (box_for_node(n) != NULL) {
					box_construct_element_after(
							ctx, n, ctx->depth);
				}
				box_counters_leave(ctx->counters, ctx->depth);
			}

			if (box_is_root(n) == false &&
			    (ctx->subtree_root == NULL ||
			     n != ctx->subtree_root)) {
				dom_node *parent = NULL;

				parent = html_shadow_parent(n);
				if (parent == NULL) {
					dom_node_unref(n);
					return NULL;
				}

				next = html_shadow_next_sibling(parent);

				ctx->depth--;

				if (box_for_node(parent) != NULL) {
					box_construct_element_after(ctx,
							parent, ctx->depth);
				}
				box_counters_leave(ctx->counters, ctx->depth);

				dom_node_unref(parent);
			}

			dom_node_unref(n);
		}
	}

	return next;
}


/**
 * Convert a code point to upper case.
 *
 * Handles ASCII and the Cyrillic block (U+0400..U+045F); other code points
 * are returned unchanged.  The mapping never changes the UTF-8 encoded
 * length, so it may be applied in place.
 */
static uint32_t box_char_to_upper(uint32_t c)
{
	if (c < 0x80)
		return (unsigned char) ascii_to_upper((char) c);
	if (c >= 0x430 && c <= 0x44F)	/* а..я -> А..Я */
		return c - 0x20;
	if (c >= 0x450 && c <= 0x45F)	/* ѐ..џ -> Ѐ..Џ */
		return c - 0x50;
	return c;
}


/**
 * Convert a code point to lower case.  See box_char_to_upper().
 */
static uint32_t box_char_to_lower(uint32_t c)
{
	if (c < 0x80)
		return (unsigned char) ascii_to_lower((char) c);
	if (c >= 0x410 && c <= 0x42F)	/* А..Я -> а..я */
		return c + 0x20;
	if (c >= 0x400 && c <= 0x40F)	/* Ѐ..Џ -> ѐ..џ */
		return c + 0x50;
	return c;
}


/**
 * Apply the CSS text-transform property to given text.
 *
 * ASCII and Cyrillic characters are transformed; other characters are left
 * alone.  As no supported mapping changes the UTF-8 encoded length of a
 * character, the transform is done in place.
 *
 * \param  s	string to transform
 * \param  len  length of s
 * \param  tt	transform type
 */
static void
box_text_transform(char *s, unsigned int len, enum css_text_transform_e tt)
{
	unsigned int i = 0;
	bool word_start = true;

	while (i < len) {
		unsigned char b = (unsigned char) s[i];
		unsigned int clen;
		uint32_t c;

		if (b < 0x80) {
			c = b;
			clen = 1;
		} else if ((b == 0xD0 || b == 0xD1) && i + 1 < len &&
				((unsigned char) s[i + 1] & 0xC0) == 0x80) {
			/* Cyrillic: two byte sequence */
			c = ((uint32_t) (b & 0x1F) << 6) |
					((unsigned char) s[i + 1] & 0x3F);
			clen = 2;
		} else {
			/* some other multi-byte sequence: skip it whole */
			i++;
			while (i < len &&
					((unsigned char) s[i] & 0xC0) == 0x80)
				i++;
			word_start = false;
			continue;
		}

		switch (tt) {
		case CSS_TEXT_TRANSFORM_UPPERCASE:
			c = box_char_to_upper(c);
			break;
		case CSS_TEXT_TRANSFORM_LOWERCASE:
			c = box_char_to_lower(c);
			break;
		case CSS_TEXT_TRANSFORM_CAPITALIZE:
			if (word_start)
				c = box_char_to_upper(c);
			break;
		default:
			break;
		}

		if (clen == 1) {
			s[i] = (char) c;
			word_start = ascii_is_space((char) c);
		} else {
			s[i] = (char) (0xC0 | (c >> 6));
			s[i + 1] = (char) (0x80 | (c & 0x3F));
			word_start = false;
		}

		i += clen;
	}
}


/**
 * Record which box holds a text node's first character.
 *
 * See box_text_for_node() for why this is a key of its own rather than the
 * one box_for_node() uses. The record is allocated in the box context, so it
 * dies with the tree that made it, and it carries the generation because that
 * tree is not freed on a re-box -- the old boxes stay in bctx until the page
 * closes, so a superseded pointer reads fine and answers with the geometry of
 * a page several mutations ago.
 *
 * Only the first box a node produces is registered. Under `white-space: pre`
 * a node with newlines is split into one box per line at construction time,
 * each with its own buffer and its own inline container, and those later
 * lines are not reachable from the first -- a range spanning them measures
 * only its first line. Every other case (including every wrapped line, which
 * is split at layout time and does share the buffer) is exact.
 */
static void box_text_register(struct box_construct_ctx *ctx, struct box *box)
{
	struct box_text_reg *reg, *old = NULL;

	/* bctx, not ctx->bctx -- see box_text_reregister(). The record has to
	 * outlive the generation whose box it names, and its generation
	 * field is how a reader learns the box is stale. */
	reg = talloc(ctx->content->bctx_root, struct box_text_reg);
	if (reg == NULL) {
		return;
	}

	reg->box = box;
	reg->generation = ctx->content->kos_box_generation;

	if (dom_node_set_user_data(ctx->n,
			corestring_dom___ns_key_text_box_node_data,
			reg, NULL, (void *) &old) != DOM_NO_ERR) {
		talloc_free(reg);
		return;
	}
	/* One of these is displaced per text node per re-box, and nothing
	 * can reach the old one once the node names the new. */
	if (old != NULL && old != reg) {
		talloc_free(old);
	}
}


/* exported function documented in html/box_construct.h */
struct box *box_text_for_node(dom_node *node, unsigned int generation)
{
	struct box_text_reg *reg = NULL;

	if (dom_node_get_user_data(node,
			corestring_dom___ns_key_text_box_node_data,
			(void *) &reg) != DOM_NO_ERR) {
		return NULL;
	}

	if (reg == NULL || reg->generation != generation) {
		return NULL;
	}

	return reg->box;
}


/**
 * Construct the box tree for an XML text node.
 *
 * \param  ctx  Tree construction context
 * \return  true on success, false on memory exhaustion
 */
static bool box_construct_text(struct box_construct_ctx *ctx)
{
	struct box_construct_props props;
	struct box *box = NULL;
	dom_string *content;
	dom_exception err;

	assert(ctx->n != NULL);

	box_extract_properties(ctx->n, &props);

	if (props.containing_block == NULL || props.parent_style == NULL) {
		/* Nothing to attach the text to: no ancestor of it generated a
		 * box. Upstream asserts here, on the reasoning that the walk
		 * only ever descends through boxed elements -- which holds for
		 * a document that does not change under it, and this one does.
		 * A flat-tree walk can be handed a node whose slot assignment
		 * points into a shadow tree the page has since discarded
		 * (html/shadow.c), and the climb then ends outside the
		 * document. youtube.com/watch killed the browser this way.
		 *
		 * Dropping the text is what the tree can express: there is no
		 * parent box to hold it and no parent style to shape it. Say
		 * which node it was -- a page losing text silently is a bug
		 * report with nothing in it. */
		{
			static int budget = 20;
			dom_node *p = NULL;
			dom_string *pn = NULL;
			char b[160];

			if (budget > 0) {
				budget--;
				if (dom_node_get_parent_node(ctx->n,
						&p) == DOM_NO_ERR && p != NULL) {
					if (dom_node_get_node_name(p,
							&pn) != DOM_NO_ERR) {
						pn = NULL;
					}
					dom_node_unref(p);
				}
				snprintf(b, sizeof b,
					 "NOCB text parent=%s style=%d\n",
					 pn != NULL ? dom_string_data(pn) :
						"(none)",
					 props.parent_style != NULL);
				nsk_log(b);
				if (pn != NULL) {
					dom_string_unref(pn);
				}
			}
		}

		return true;
	}

	err = dom_characterdata_get_data(ctx->n, &content);
	if (err != DOM_NO_ERR || content == NULL)
		return false;

	/* An EMPTY text node generates no box at all.  It holds no text, no
	 * preserved white space and nothing else a line can hold, so CSS 2.1
	 * 9.4.2 gives it no line box; the code below would instead hand it a
	 * zero-length BOX_TEXT, and layout_line() takes any BOX_TEXT as
	 * evidence that the line is a line of text and gives it the block's
	 * full strut.
	 *
	 * Client-side frameworks create these by the hundred as anchors for
	 * content they insert later -- eBay's Marko-hydrated header and
	 * footer carried 481 of them, and each one opened an 11-19px blank
	 * line: 76px of nothing inside `.gh-categories` alone, which is what
	 * stretched the masthead row from 48px to 113px, and 48px between the
	 * footer's `eBay Sites` heading and its country picker.
	 *
	 * A whitespace-ONLY node is already dropped further down (it squashes
	 * to a lone space, which merges into the preceding text or vanishes),
	 * so a text node without a box is a state the rest of the build
	 * already copes with. */
	if (dom_string_byte_length(content) == 0) {
		dom_string_unref(content);
		return true;
	}

	/* Whitespace-only text directly inside table internals generates no
	 * box, whatever white-space says.  The NORMAL path below drops it as
	 * a stray space, but under pre-line the newlines between </tr> and
	 * <tr> survived and box_normalise wrapped each one in an anonymous
	 * row, spacing every row of the table apart (aspero.pro/juniorqa,
	 * whose `article` is white-space: pre-line). */
	if (props.containing_block != NULL &&
			(props.containing_block->type == BOX_TABLE ||
			 props.containing_block->type == BOX_TABLE_ROW ||
			 props.containing_block->type ==
					BOX_TABLE_ROW_GROUP)) {
		const char *s = dom_string_data(content);
		size_t len = dom_string_byte_length(content);
		size_t i;

		for (i = 0; i < len; i++) {
			if (s[i] != ' ' && s[i] != '\t' && s[i] != '\n' &&
					s[i] != '\r' && s[i] != '\f')
				break;
		}

		if (i == len) {
			dom_string_unref(content);
			return true;
		}
	}

	if (css_computed_white_space(props.parent_style) ==
			CSS_WHITE_SPACE_NORMAL ||
			css_computed_white_space(props.parent_style) ==
			CSS_WHITE_SPACE_NOWRAP) {
		char *text;

		text = squash_whitespace(dom_string_data(content));

		dom_string_unref(content);

		if (text == NULL)
			return false;

		/* if the text is just a space, combine it with the preceding
		 * text node, if any */
		if (text[0] == ' ' && text[1] == 0) {
			if (props.inline_container != NULL) {
				assert(props.inline_container->last != NULL);

				box_mark_space_before(
						props.inline_container->last);
			}

			free(text);

			return true;
		}

		if (props.inline_container == NULL) {
			/* Child of a block without a current container
			 * (i.e. this box is the first child of its parent, or
			 * was preceded by block-level siblings) */
			props.inline_container = box_create(NULL, NULL, false,
					NULL, NULL, NULL, NULL, ctx->bctx);
			if (props.inline_container == NULL) {
				free(text);
				return false;
			}

			props.inline_container->type = BOX_INLINE_CONTAINER;

			box_add_child(props.containing_block,
					props.inline_container);
		}

		/** \todo Dropping const here is not clever */
		box = box_create(NULL,
				(css_computed_style *) props.parent_style,
				false, props.href, props.target, props.title,
				NULL, ctx->bctx);
		if (box == NULL) {
			free(text);
			return false;
		}

		box->type = BOX_TEXT;

		box->text = talloc_strdup(ctx->bctx, text);
		free(text);
		if (box->text == NULL)
			return false;

		box->length = strlen(box->text);

		box_text_register(ctx, box);

		/* strip ending space char off */
		if (box->length > 1 && box->text[box->length - 1] == ' ') {
			box->space = UNKNOWN_WIDTH;
			box->length--;
		}

		if (css_computed_text_transform(props.parent_style) !=
				CSS_TEXT_TRANSFORM_NONE)
			box_text_transform(box->text, box->length,
				css_computed_text_transform(
					props.parent_style));

		box_add_child(props.inline_container, box);

		if (box->text[0] == ' ') {
			box->length--;

			memmove(box->text, &box->text[1], box->length);

			box_mark_space_before(box->prev);
		}

		if (ctx->fl_owner != NULL && box->length > 0) {
			const css_computed_style *fl = ctx->fl_style;

			ctx->fl_owner = NULL;
			box_split_first_letter(ctx, box, fl);
		}
	} else {
		/* white-space: pre */
		char *text;
		size_t text_len = dom_string_byte_length(content);
		size_t i;
		char *current;
		bool first_line = true;
		enum css_white_space_e white_space =
				css_computed_white_space(props.parent_style);

		/* pre-wrap, pre-line and break-spaces keep their spaces here
		 * and wrap in layout_line(), which breaks at any preserved
		 * space; break-spaces differs from pre-wrap only in that its
		 * trailing spaces are never hung, and this engine hangs none. */
		assert(white_space == CSS_WHITE_SPACE_PRE ||
				white_space == CSS_WHITE_SPACE_PRE_LINE ||
				white_space == CSS_WHITE_SPACE_PRE_WRAP ||
				white_space == CSS_WHITE_SPACE_BREAK_SPACES);

		text = malloc(text_len + 1);
		dom_string_unref(content);

		if (text == NULL)
			return false;

		memcpy(text, dom_string_data(content), text_len);
		text[text_len] = '\0';

		/* TODO: Handle tabs properly */
		for (i = 0; i < text_len; i++)
			if (text[i] == '\t')
				text[i] = ' ';

		if (css_computed_text_transform(props.parent_style) !=
				CSS_TEXT_TRANSFORM_NONE)
			box_text_transform(text, strlen(text),
				css_computed_text_transform(
						props.parent_style));

		current = text;

		/* swallow a single leading new line */
		if (props.containing_block->flags & PRE_STRIP) {
			switch (*current) {
			case '\n':
				current++;
				break;
			case '\r':
				current++;
				if (*current == '\n')
					current++;
				break;
			}
			props.containing_block->flags &= ~PRE_STRIP;
		}

		do {
			size_t len = strcspn(current, "\r\n");

			char old = current[len];

			current[len] = 0;

			if (props.inline_container == NULL) {
				/* Child of a block without a current container
				 * (i.e. this box is the first child of its
				 * parent, or was preceded by block-level
				 * siblings) */
				props.inline_container = box_create(NULL, NULL,
						false, NULL, NULL, NULL, NULL,
						ctx->bctx);
				if (props.inline_container == NULL) {
					free(text);
					return false;
				}

				props.inline_container->type =
						BOX_INLINE_CONTAINER;

				box_add_child(props.containing_block,
						props.inline_container);
			}

			/** \todo Dropping const isn't clever */
			box = box_create(NULL,
				(css_computed_style *) props.parent_style,
				false, props.href, props.target, props.title,
				NULL, ctx->bctx);
			if (box == NULL) {
				free(text);
				return false;
			}

			box->type = BOX_TEXT;

			box->text = talloc_strdup(ctx->bctx, current);
			if (box->text == NULL) {
				free(text);
				return false;
			}

			box->length = strlen(box->text);

			if (first_line) {
				box_text_register(ctx, box);
				first_line = false;
			}

			box_add_child(props.inline_container, box);

			current[len] = old;

			current += len;

			if (current[0] != '\0') {
				/* Linebreak: create new inline container */
				props.inline_container = box_create(NULL, NULL,
						false, NULL, NULL, NULL, NULL,
						ctx->bctx);
				if (props.inline_container == NULL) {
					free(text);
					return false;
				}

				props.inline_container->type =
						BOX_INLINE_CONTAINER;

				box_add_child(props.containing_block,
						props.inline_container);

				if (current[0] == '\r' && current[1] == '\n')
					current += 2;
				else
					current++;
			}
		} while (*current);

		free(text);
	}

	return true;
}


/**
 * Release a box construction context and everything hanging off it.
 *
 * \param ctx  Context to destroy
 */
static void box_construct_ctx_destroy(struct box_construct_ctx *ctx)
{
	/* An abandoned full conversion -- normalise failed, the walk was
	 * truncated mid re-box, or a later walk orphaned this one -- leaves
	 * a generation nothing will ever paint, and the live tree is still
	 * the one this walk superseded. Put the content's pointer back so
	 * that further allocations land in the tree that is actually on
	 * screen.
	 *
	 * Only if this walk still owns the pointer: an ORPHANED walk is by
	 * definition one a later walk overtook, and that later walk has
	 * already installed its own generation here.
	 *
	 * The abandoned generation itself is NOT freed. It is rare (see the
	 * BOXCONV orphan/truncated traces), and between the walk starting
	 * and being abandoned the LIVE tree may have allocated into it --
	 * dom_event.c swaps a text node's string through content->bctx, for
	 * one -- so freeing it here would take memory the live tree is
	 * using. Leaking a rare half-tree is the cheaper mistake. */
	if (ctx->subtree_root == NULL && ctx->content != NULL &&
	    ctx->prev_bctx != NULL && ctx->content->bctx == ctx->bctx) {
		ctx->content->bctx = ctx->prev_bctx;
	}

	box_counters_destroy(ctx->counters);
	if (ctx->subtree_root != NULL)
		dom_node_unref(ctx->subtree_root);
	free(ctx);
}


/**
 * Convert an ELEMENT node to a box tree fragment,
 * then schedule conversion of the next ELEMENT node
 */
static void convert_xml_to_box_inner(struct box_construct_ctx *ctx);

/* The incremental box build, and the load phase it belongs to.
 *
 * It is a scheduler callback, so nothing above it declares a phase and its
 * time fell into NSK_LOAD_NET -- the residual the status line prints as
 * "Download". 4.2s of one tv.apple.com load was this. Script run from
 * inside the conversion (box_construct_element does dispatch into JS) enters
 * the JS phase over the top of this one and is billed there, the phases
 * being a stack. */
static void convert_xml_to_box(struct box_construct_ctx *ctx)
{
	int nsk_ph = nsk_load_enter(NSK_LOAD_LAYOUT);

	ctx->slices++;
	convert_xml_to_box_inner(ctx);
	nsk_load_leave(nsk_ph);
}

/* Wall-clock ceiling on the FIRST box tree of a document, in milliseconds.
 *
 * The walk converts ten elements and reschedules, so a document of N
 * elements needs N/10 scheduler turns -- and a turn only comes when the main
 * loop is not somewhere else. One long JS callback takes them all. bbc.com's
 * 2026-09-04 load spent 58.5s of its 60s inside a single setTimeout handler
 * (SCHEDTOP window_schedule_callback ms=58470 worst=43250), which left
 * convert_xml_to_box 19 turns and ~190 elements; the conversion was still
 * open when the run ended, content->layout was never built, nothing was ever
 * reformatted and the window stayed white for the whole minute. bbc.com/sport
 * -- same build, minutes earlier -- got 291 turns and rendered.
 *
 * That was 23 of 138 sites in the sweep, every one of them a blank
 * screenshot or a hang, and scheduler fairness cannot fix it: on bbc.com
 * there were 2.3 seconds of non-JS time in the entire run to be fair with.
 *
 * So put a floor under it. Past this deadline the walk stops yielding and
 * finishes in one go: it costs a freeze of whatever the rest of the document
 * is worth, and buys the page its first paint. Only the first ever tree of a
 * document is treated this way -- a re-box of a page that is already on
 * screen must never freeze the UI, because there the yielding is doing
 * exactly its job.
 *
 * 10s is comfortably longer than a conversion that is merely slow (a working
 * bbc.com/sport spends ~2.2s of walker time all told) and short enough to
 * leave the completion, the reformat and the paint well inside the 60s the
 * autotest waits.
 */
#define BOX_CONVERT_FIRST_TREE_DEADLINE_MS 10000

/**
 * Has this walk been starved past the deadline above?
 *
 * \param ctx  Conversion to test; \a no_yield is set by the caller if so.
 * \return true if the walk must now run to completion without yielding.
 */
static bool box_convert_starved(struct box_construct_ctx *ctx)
{
	html_content *c = ctx->content;
	uint64_t now;

	/* Only the document's own current FULL walk, only once, and only
	 * while nothing has ever been painted for this document. A subtree
	 * walk is synchronous already; an orphaned walk (the pointer has
	 * moved on) is about to stop anyway; a page that has had a layout
	 * has something on screen and must keep its responsiveness. */
	if (ctx->subtree_root != NULL || ctx->no_yield || ctx->starved ||
	    c->box_conversion_context != ctx ||
	    c->kos_ever_had_layout) {
		return false;
	}

	nsu_getmonotonic_ms(&now);
	if (now - ctx->start_ms < BOX_CONVERT_FIRST_TREE_DEADLINE_MS) {
		return false;
	}

	/* One line, once per document: how long the first tree waited and how
	 * little of it got built in that time. "19 turns in 60s" is the whole
	 * diagnosis and nothing else in the log says it. */
	{ char b[140];
	  snprintf(b, sizeof(b),
		   "BOXCONV starved ms=%u slices=%u elements=%u"
		   " -> finishing without yielding\n",
		   (unsigned) (now - ctx->start_ms), ctx->slices,
		   ctx->elements);
	  nsk_log(b); }

	return true;
}

static void convert_xml_to_box_inner(struct box_construct_ctx *ctx)
{
	dom_node *next;
	bool convert_children;
	uint32_t num_processed = 0;
	uint32_t since_drain = 0;
	const uint32_t max_processed_before_yield = 10;

	do {
		convert_children = true;

		/* A no-yield walk never comes back to the scheduler, so for its
		 * whole length nothing polls the fetcher and every socket sits
		 * unread. On www.ibm.com/us-en that is not a detail: nineteen
		 * full re-boxes come to 67.6 s of one load, and the site gives
		 * its own image-crop probe eight seconds
		 * (`AbortSignal.timeout(8000)`) before falling back to URLs that
		 * really do 404. Its `.../smartCrops` fetches showed dns=8950,
		 * 11860, 12120, 12260 ms where the DNS query itself answers in
		 * 110 ms -- all of it spent frozen behind a re-box.
		 *
		 * So breathe. nsk_net_drain_maybe() reads and writes established
		 * connections and dials pending ones; it emits nothing and runs
		 * no callback, so it cannot mutate the DOM under this walk, and
		 * it refuses outright while the fetcher poll is on the stack.
		 * It also rate-limits itself to one pass per 30 ms, so the only
		 * cost per element is the clock read inside it -- which is why
		 * this asks every 32nd element rather than every one.
		 *
		 * The yielding walk needs none of this: its yield IS the poll.
		 */
		if (ctx->no_yield && ++since_drain >= 32) {
			since_drain = 0;
			nsk_net_drain_maybe();
		}

		/* Orphan guard: is this walk still the content's conversion?
		 *
		 * A full walk yields every ten elements, and whatever runs in
		 * between may start ANOTHER conversion of the same document:
		 * html_finish_conversion() ran the initial (sync) conversion
		 * over an async re-box that the provisional layout had
		 * started, and its completion cleared the pointer. From then
		 * on the re-box walker was nobody's: it kept re-arming itself
		 * and building boxes into a generation nothing would ever
		 * paint, overwriting the node->box mappings the LIVE walker
		 * relied on (box_extract_properties() hangs a child under
		 * whatever box its parent node currently names), and when it
		 * finally finished -- 100 s later on bbc.com -- its completion
		 * swapped content->layout to that tree and cleared the pointer
		 * again, orphaning the next walker in turn. Three walks ran
		 * over each other, and the last one's tree held the header
		 * and nothing below it: the page went white until a mutation
		 * bought a fourth, solitary, re-box 4 s later (2026-09-03).
		 *
		 * The pointer is the single source of truth for "current", so
		 * a walker that no longer owns it stops here, without calling
		 * back: its completion would only clobber the current walk's
		 * state. Its boxes stay in bctx like any superseded
		 * generation; objects it started are on object_list and the
		 * next re-box parks and reclaims them by URL as usual.
		 *
		 * Subtree walks keep their context in a local of the caller,
		 * so the content pointer never names them; they are also
		 * synchronous, so nothing can run over them. */
		if (ctx->subtree_root == NULL &&
		    ctx->content->box_conversion_context != ctx) {
			{
			  static int budget = 20;
			  if (budget > 0) { budget--; char b[96];
				snprintf(b, sizeof(b),
					 "BOXCONV orphan ctx=%p cur=%p "
					 "depth=%u\n",
					 (void *) ctx,
					 ctx->content->box_conversion_context,
					 ctx->depth);
				nsk_log(b); } }
			dom_node_unref(ctx->n);
			box_construct_ctx_destroy(ctx);
			return;
		}

		assert(ctx->n != NULL);

		ctx->elements++;

		if (box_construct_element(ctx, &convert_children) == false) {
			ctx->cb(ctx->content, false);
			dom_node_unref(ctx->n);
			box_construct_ctx_destroy(ctx);
			return;
		}

		/* Find next element to process, converting text nodes as we go */
		next = next_node(ctx, ctx->n, convert_children);
		while (next != NULL) {
			dom_node_type type;
			dom_exception err;

			err = dom_node_get_node_type(next, &type);
			if (err != DOM_NO_ERR) {
				ctx->cb(ctx->content, false);
				dom_node_unref(next);
				box_construct_ctx_destroy(ctx);
				return;
			}

			if (type == DOM_ELEMENT_NODE)
				break;

			if (type == DOM_TEXT_NODE) {
				ctx->n = next;
				if (box_construct_text(ctx) == false) {
					ctx->cb(ctx->content, false);
					dom_node_unref(ctx->n);
					box_construct_ctx_destroy(ctx);
					return;
				}
			}

			next = next_node(ctx, next, true);
		}

		ctx->n = next;

		if (next == NULL) {
			/* Conversion complete */
			struct box root;
			bool truncated = false;

			if (ctx->subtree_root != NULL) {
				/* Subtree mode: the new box hangs off the
				 * live tree already (appended under the
				 * nearest boxed ancestor); the caller owns
				 * the splice and the normalise, and
				 * content->layout must not be touched --
				 * that is the whole point. */
				ctx->cb(ctx->content, true);
				box_construct_ctx_destroy(ctx);
				return;
			}

			memset(&root, 0, sizeof(root));

			/* A full walk ends where it began, at the document
			 * element, so next_node() has climbed back to depth
			 * 0. Ending anywhere deeper means the walk ran out of
			 * parents part way down: script yielded to between
			 * two steps and detached the subtree the walker was
			 * standing in (React stripping its server markup does
			 * exactly that during hydration), so the climb hit a
			 * node with no parent and stopped. The boxes built so
			 * far are a document cut off at that point -- for a
			 * re-box, one that would replace a complete tree with
			 * the top of the page and white below it. Keep the
			 * tree the page has; the mutation that detached the
			 * subtree has already asked for the re-box that will
			 * walk the new one. The initial conversion has no
			 * previous tree to keep and must go READY, so it
			 * completes as before -- and then asks for the full
			 * re-box that a mutation behind the cursor never
			 * requested, because at parse time nothing was
			 * listening. Without it the cut-off tree was the
			 * page: tripadvisor.com sat at four boxes and one.com
			 * lost two thirds of its content (2026-09-06). */
			truncated = (ctx->depth != 0);
			if (ctx->depth != 0) {
				{
				  static int budget = 20;
				  if (budget > 0) { budget--; char b[96];
					snprintf(b, sizeof(b),
						 "BOXCONV truncated depth=%u "
						 "rebox=%d\n", ctx->depth,
						 (int) ctx->content->
							kos_in_reconvert);
					nsk_log(b); } }
				if (ctx->content->kos_in_reconvert) {
					ctx->cb(ctx->content, false);
					box_construct_ctx_destroy(ctx);
					return;
				}
			}

			root.type = BOX_BLOCK;
			root.children = root.last = ctx->root_box;
			root.children->parent = &root;
			/* `root` is an uninitialised local, and the line
			 * above puts it at the top of the new tree's parent
			 * chain -- so anything that climbs `->parent` from a
			 * box built by this walk lands on it and then reads
			 * whatever the stack happened to hold. Nothing did
			 * until html_kos_sever_object_boxes() below started
			 * climbing from every object's box, at a moment when
			 * some of those boxes are already in the NEW tree.
			 * Terminate the chain. */
			root.parent = NULL;
			root.next = NULL;
			root.prev = NULL;

			/** \todo Remove box_normalise_block */
			if (box_normalise_block(&root, ctx->root_box,
					ctx->content) == false) {
				ctx->cb(ctx->content, false);
			} else {
				/* Its paint rasters go now rather than with
				 * the generation below: a re-box can be
				 * reached from inside a redraw and the
				 * knockout plotter may still hold the
				 * pointer, so they are RETIRED (13 MB apiece
				 * on docs.google.com's icon sprite). */
				box_retire_rasters(ctx->content->layout);
				/* ...and the control back-pointers, while the
				 * controls are certainly still there: they
				 * belong to the form list, not to the tree
				 * being freed below. */
				box_retire_gadgets(ctx->content->layout);
				/* ...and the iframe windows' cached boxes,
				 * for the same reason and on the same terms:
				 * the window belongs to the parent browser
				 * window, not to this tree, and the next
				 * sync clears the OLD box's back-pointer
				 * through the cache before replacing it. */
				box_retire_iframes(ctx->content->layout);
				/* ...and any object still naming a box of the
				 * outgoing tree. The parking pass above keeps
				 * the objects that own an element, and those
				 * keep o->box until the element is boxed again
				 * -- which never happens for one the script
				 * removed from the DOM in between. */
				html_kos_sever_object_boxes(ctx->content,
						ctx->content->layout);
				/* ...and the selection, whose owner box
				 * is a raw pointer into that tree. */
				html_kos_forget_selection_in(ctx->content,
						ctx->content->layout);

				ctx->content->layout = root.children;
				ctx->content->layout->parent = NULL;

				/* The superseded generation, freed the moment
				 * nothing names it: `layout` has moved, and
				 * every box in the old tree runs
				 * box_talloc_destructor() on the way out --
				 * which retires its own node -> box mapping
				 * (and only its own), drops its styles, and
				 * kills its scrollbars, gadget and rasters.
				 *
				 * Before this the old tree stayed until the
				 * page closed: meta.com 2026-09-09, 311
				 * re-boxes for 170 MB of live memory, ~570 KB
				 * a generation.
				 *
				 * Freed HERE, ahead of the completion
				 * callback, so anything still holding a
				 * superseded box faults in the reformat that
				 * follows instead of quietly measuring a tree
				 * several mutations old. */
				if (ctx->prev_bctx != NULL &&
				    ctx->prev_bctx != ctx->bctx &&
				    ctx->prev_bctx != ctx->content->bctx_root) {
					/* Anything an incremental splice
					 * retired came out of the generation
					 * about to go, so it goes with it --
					 * draining the list afterwards would
					 * be a second free of every box on
					 * it. The re-box that got here
					 * drained the list on entry, so this
					 * is belt and braces. */
					ctx->content->kos_dead_boxes = NULL;
					talloc_free(ctx->prev_bctx);
				}
				ctx->prev_bctx = NULL;

				ctx->cb(ctx->content, true);
				if (truncated)
					html_kos_schedule_reconvert_urgent(
							ctx->content);
			}

			assert(ctx->n == NULL);

			box_construct_ctx_destroy(ctx);
			return;
		}
	} while (ctx->no_yield ||
		 ++num_processed < max_processed_before_yield);

	/* Starved past the deadline: stop yielding and finish here. The loop
	 * above can only leave with no_yield CLEAR -- with it set the
	 * condition is true and the only way out is one of the returns
	 * inside -- so the call below cannot come back to this line, and the
	 * recursion is exactly one deep. */
	if (box_convert_starved(ctx)) {
		ctx->starved = true;
		ctx->no_yield = true;
		convert_xml_to_box_inner(ctx);
		return;
	}

	/* More work to do: schedule a continuation */
	guit->misc->schedule(0, (void *)convert_xml_to_box, ctx);
}


/**
 * Re-establish the counter state a SUBTREE conversion starts in.
 *
 * A counter's value is a function of document order, so a conversion that
 * begins part-way down the tree starts with none of it. box_counters_increment()
 * then treats every counter as out of scope and resets it first, which is why
 * www.firefox.com's carousel -- three `<li>`s whose `::before` is
 * `content: counter(items, decimal-leading-zero)` -- read 01, 01, 01 the moment
 * its script started toggling the `active` class on them and each `<li>` became
 * an incremental re-box of its own. Without script it read 01, 02, 03.
 *
 * The state is recoverable because everything OUTSIDE the subtree still has its
 * boxes and its computed styles: walking those in tree order and replaying
 * their `counter-reset`/`counter-increment` reproduces exactly what the last
 * full construction had when it reached this point. Only element boxes carry a
 * select result, and it holds the pseudo elements' styles too, so the walk sees
 * every declaration the real construction saw -- in the same order:
 * the element's own, then `::before`, then its children, then `::after`.
 *
 * \param ctrs   Counter state to seed
 * \param b      Box to walk
 * \param stop   DOM node the conversion is rooted at; the walk ends there
 * \param depth  Scope depth of \a b
 * \return true if \a stop was reached, so the caller stops walking too
 */
static bool box_counters_seed(struct box_counters *ctrs, struct box *b,
		dom_node *stop, unsigned depth)
{
	struct box *ch;
	css_select_results *st;

	if (b == NULL)
		return false;

	if (b->node != NULL && b->node == stop)
		return true;

	st = b->styles;

	if (st != NULL) {
		box_counters_apply(ctrs, st->styles[CSS_PSEUDO_ELEMENT_NONE],
				depth);
		box_counters_apply(ctrs, st->styles[CSS_PSEUDO_ELEMENT_BEFORE],
				depth + 1);
	}

	for (ch = b->children; ch != NULL; ch = ch->next) {
		if (box_counters_seed(ctrs, ch, stop, depth + 1))
			return true;
	}

	if (st != NULL) {
		box_counters_apply(ctrs, st->styles[CSS_PSEUDO_ELEMENT_AFTER],
				depth + 1);
	}

	/* Leaving the element ends the scope of the counters it created. */
	box_counters_leave(ctrs, depth);

	return false;
}

/**
 * Does this style move or create a counter?
 *
 * CSS_COUNTER_*_NAMED and CSS_COUNTER_*_NONE are the same enum value, so the
 * array pointer is the only thing that answers.
 */
static bool box_counters_style_uses(const css_computed_style *style)
{
	const css_computed_counter *c;

	if (style == NULL)
		return false;

	css_computed_counter_reset(style, &c);
	if (c != NULL)
		return true;

	css_computed_counter_increment(style, &c);

	return c != NULL;
}

/**
 * Bring the counter state up to a subtree conversion's starting point, once.
 *
 * Seeding is a walk over every box before the subtree, so it must not happen
 * per conversion: a script-heavy page re-boxes subtrees hundreds of times a
 * load and www.firefox.com spent 45 seconds of a 97-second load doing it
 * eagerly. It is also almost never needed -- a subtree has to actually read or
 * move a counter for the state to matter -- so it is deferred to the first
 * counter this conversion touches, and pages that use none never pay.
 */
static void box_counters_need_seed(struct box_construct_ctx *ctx)
{
	if (ctx->counters_seeded || ctx->counters == NULL)
		return;

	ctx->counters_seeded = true;

	if (ctx->content == NULL || ctx->content->layout == NULL ||
			ctx->subtree_root == NULL)
		return;

	(void) box_counters_seed(ctx->counters, ctx->content->layout,
			ctx->subtree_root, 0);
}

/**
 * Bring the quote depth up to a subtree conversion's starting point.
 *
 * The walk that built the rest of the tree is gone, so the depth is taken
 * from what nearly always sets it: the <q> elements the subtree sits in.
 */
static void box_quotes_need_seed(struct box_construct_ctx *ctx)
{
	dom_node *n, *parent;

	if (ctx->quotes_seeded)
		return;

	ctx->quotes_seeded = true;
	ctx->quote_depth = 0;

	if (ctx->subtree_root == NULL)
		return;

	n = dom_node_ref(ctx->subtree_root);
	while (n != NULL) {
		dom_string *name = NULL;

		parent = NULL;
		if (dom_node_get_parent_node(n, &parent) != DOM_NO_ERR)
			parent = NULL;
		dom_node_unref(n);
		n = parent;
		if (n == NULL)
			break;

		if (dom_node_get_node_name(n, &name) == DOM_NO_ERR &&
				name != NULL) {
			if (dom_string_byte_length(name) == 1 &&
					(dom_string_data(name)[0] | 0x20) == 'q')
				ctx->quote_depth++;
			dom_string_unref(name);
		}
	}
}

static nserror
dom_to_box_flags(dom_node *n,
	   html_content *c,
	   box_construct_complete_cb cb,
	   void **box_conversion_context,
	   bool subtree)
{
	struct box_construct_ctx *ctx;

	assert(box_conversion_context != NULL);

	if (c->bctx_root == NULL) {
		/* create a context allocation for this box tree */
		c->bctx_root = talloc_zero(0, int);
		if (c->bctx_root == NULL) {
			return NSERROR_NOMEM;
		}
		/* Until the first full conversion makes one, the root IS the
		 * generation: a subtree walk before then (there is none, but
		 * the invariant is cheap) must still have somewhere to go. */
		c->bctx = c->bctx_root;
	}

	ctx = malloc(sizeof(*ctx));
	if (ctx == NULL) {
		return NSERROR_NOMEM;
	}
	ctx->fl_owner = NULL;
	ctx->fl_style = NULL;

	if (subtree == false) {
		/* A new generation of boxes starts here. The old one is not
		 * freed -- it stays in bctx until the page closes -- so
		 * anything holding a box off a DOM node needs this to tell
		 * "current" from "still readable".
		 *
		 * A SUBTREE conversion is the opposite deal: every box
		 * outside the subtree stays current, so the generation must
		 * NOT move, and the root style stays borrowed. */
		c->kos_box_generation++;

		/* The previous box tree (and the styles it owned) is about
		 * to go away; drop our reference to the root style with it. */
		html_set_root_style(c, NULL);
	}

	/* Resolve declarative shadow roots and slot assignments before the
	 * walk, so that next_node() has a flat tree to walk. Re-run on every
	 * conversion: a re-box after a DOM mutation must see the new
	 * assignment, and the pass is cheap next to box construction. */
	html_shadow_attach(n);

	ctx->content = c;
	ctx->n = dom_node_ref(n);
	ctx->root_box = NULL;
	ctx->cb = cb;
	/* A full conversion builds a whole new tree, so it gets a generation
	 * of its own and c->bctx points there until it finishes -- every
	 * allocation the walk makes through the content then lands in the
	 * tree it belongs to. A SUBTREE conversion splices into the tree
	 * that is already installed and simply keeps using its context. */
	ctx->prev_bctx = c->bctx;
	if (subtree == false) {
		ctx->bctx = talloc_zero(c->bctx_root, int);
		if (ctx->bctx == NULL) {
			free(ctx);
			return NSERROR_NOMEM;
		}
		c->bctx = ctx->bctx;
	} else {
		ctx->bctx = c->bctx;
	}
	ctx->no_yield = false;
	ctx->depth = 0;
	ctx->subtree_root = subtree ? dom_node_ref(n) : NULL;
	/* A failure here is not fatal: counter() then contributes nothing,
	 * exactly as it did before there was a counter engine. */
	ctx->counters = box_counters_create();
	/* A full conversion starts at the document root, where the
	 * counter state is empty by definition. */
	ctx->counters_seeded = (subtree == false);
	ctx->quote_depth = 0;
	ctx->quotes_seeded = (subtree == false);
	ctx->slices = 0;
	ctx->elements = 0;
	ctx->starved = false;
	nsu_getmonotonic_ms(&ctx->start_ms);

	*box_conversion_context = ctx;

	return guit->misc->schedule(0, (void *)convert_xml_to_box, ctx);
}

/* exported function documented in html/box_construct.h */
nserror
dom_to_box(dom_node *n,
	   html_content *c,
	   box_construct_complete_cb cb,
	   void **box_conversion_context)
{
	return dom_to_box_flags(n, c, cb, box_conversion_context, false);
}


/* exported function documented in html/box_construct.h */
nserror
dom_to_box_sync(dom_node *n,
		html_content *c,
		box_construct_complete_cb cb,
		void **box_conversion_context)
{
	struct box_construct_ctx *ctx;
	nserror err;

	err = dom_to_box(n, c, cb, box_conversion_context);
	if (err != NSERROR_OK) {
		return err;
	}

	/* Take the scheduled first step back and run the whole conversion
	 * here instead. The completion callback has fired by the time this
	 * returns, so *box_conversion_context is dangling -- the caller's
	 * copy is cleared by that callback. */
	ctx = *box_conversion_context;
	ctx->no_yield = true;
	guit->misc->schedule(-1, (void *)convert_xml_to_box, ctx);
	convert_xml_to_box(ctx);

	return NSERROR_OK;
}


/* exported function documented in html/box_construct.h */
nserror
dom_to_box_subtree_sync(dom_node *n,
		html_content *c,
		box_construct_complete_cb cb,
		void **box_conversion_context)
{
	struct box_construct_ctx *ctx;
	nserror err;

	err = dom_to_box_flags(n, c, cb, box_conversion_context, true);
	if (err != NSERROR_OK) {
		return err;
	}

	/* Same synchronous unwind as dom_to_box_sync(): the caller is about
	 * to splice the result and cannot proceed until it exists. */
	ctx = *box_conversion_context;
	ctx->no_yield = true;
	guit->misc->schedule(-1, (void *)convert_xml_to_box, ctx);
	convert_xml_to_box(ctx);

	return NSERROR_OK;
}


/* exported function documented in html/box_construct.h */
nserror finish_dom_to_box(void *box_conversion_context)
{
	struct box_construct_ctx *ctx = box_conversion_context;

	if (ctx == NULL) {
		return NSERROR_BAD_PARAMETER;
	}

	/* The same unwind as dom_to_box_sync(), applied to a walk that is
	 * already part way down the tree: reclaim its scheduled next step and
	 * run the rest from here. */
	ctx->no_yield = true;
	guit->misc->schedule(-1, (void *)convert_xml_to_box, ctx);
	convert_xml_to_box(ctx);

	return NSERROR_OK;
}


/* exported function documented in html/box_construct.h */
nserror cancel_dom_to_box(void *box_conversion_context)
{
	struct box_construct_ctx *ctx = box_conversion_context;
	nserror err;

	err = guit->misc->schedule(-1, (void *)convert_xml_to_box, ctx);
	if (err != NSERROR_OK) {
		return err;
	}

	dom_node_unref(ctx->n);
	box_construct_ctx_destroy(ctx);

	return NSERROR_OK;
}


/* exported function documented in html/box_construct.h */
struct box *box_for_node(dom_node *n)
{
	struct box *box = NULL;
	dom_exception err;

	/* No node, no box -- and there is no caller for whom that is not the
	 * right answer. It has to be said HERE because the miss comes in from
	 * script, several frames down a path that never sees a node it could
	 * check: the CSSOM-view getters (clientWidth, scrollHeight, ...) are
	 * defined on Element.prototype and take their node straight out of
	 * `this`'s private, which is NULL whenever the receiver is not a node
	 * -- a page calling one of those getters on the wrong object gets
	 * there in one hop, and several of this port's own privates
	 * (CSSStyleDeclaration, CSSRule, CSSStyleSheet) hold a NULL node by
	 * design.
	 *
	 * Dereferencing it killed the browser on neocities.org (2026-08-22).
	 * The crash box reads oddly and is worth recognising: ColibriOS maps
	 * the executable at address 0, so `n->vtable` did not trap -- it read
	 * the MENUET02 header and came back with EDX : 554E454D, 'MENU', and
	 * the fault landed on the indirect call through it.
	 */
	if (n == NULL) {
		static int budget = 8;

		if (budget > 0) {
			char b[64];

			budget--;
			snprintf(b, sizeof b, "BOXNODE0 ret=%p\n",
				 __builtin_return_address(0));
			nsk_log(b);
		}
		return NULL;
	}

	err = dom_node_get_user_data(n, corestring_dom___ns_key_box_node_data,
			(void *) &box);
	if (err != DOM_NO_ERR)
		return NULL;

	return box;
}

/* exported function documented in html/box_construct.h */
bool
box_extract_link(const html_content *content,
		 const dom_string *dsrel,
		 nsurl *base,
		 nsurl **result)
{
	char *s, *s1, *apos0 = 0, *apos1 = 0, *quot0 = 0, *quot1 = 0;
	unsigned int i, j, end;
	nserror error;
	const char *rel;

	rel = dom_string_data(dsrel);

	s1 = s = malloc(3 * strlen(rel) + 1);
	if (!s)
		return false;

	/* copy to s, removing white space and control characters */
	for (i = 0; rel[i] && ascii_is_space(rel[i]); i++)
		;
	for (end = strlen(rel);
	     (end != i) && ascii_is_space(rel[end - 1]);
	     end--)
		;
	for (j = 0; i != end; i++) {
		if ((unsigned char) rel[i] < 0x20) {
			; /* skip control characters */
		} else if (rel[i] == ' ') {
			s[j++] = '%';
			s[j++] = '2';
			s[j++] = '0';
		} else {
			s[j++] = rel[i];
		}
	}
	s[j] = 0;

	if (content->enable_scripting == false) {
		/* extract first quoted string out of "javascript:" link */
		if (strncmp(s, "javascript:", 11) == 0) {
			apos0 = strchr(s, '\'');
			if (apos0)
				apos1 = strchr(apos0 + 1, '\'');
			quot0 = strchr(s, '"');
			if (quot0)
				quot1 = strchr(quot0 + 1, '"');
			if (apos0 && apos1 &&
					(!quot0 || !quot1 || apos0 < quot0)) {
				*apos1 = 0;
				s1 = apos0 + 1;
			} else if (quot0 && quot1) {
				*quot1 = 0;
				s1 = quot0 + 1;
			}
		}
	}

	/* construct absolute URL */
	error = nsurl_join(base, s1, result);
	free(s);
	if (error != NSERROR_OK) {
		*result = NULL;
		return false;
	}

	return true;
}

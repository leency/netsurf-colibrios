/*
 * Copyright 2013 Vincent Sanders <vince@netsurf-browser.org>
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
 * Processing for html content css operations.
 */

#include "utils/config.h"

#include <assert.h>
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>

#include <nsutils/time.h>
#include "utils/nsoption.h"
#include "utils/corestrings.h"
#include "utils/log.h"
#include "utils/nsurl.h"
#include "netsurf/inttypes.h"
#include "netsurf/misc.h"
#include "netsurf/content.h"
#include "content/fetch.h"
#include "content/llcache.h"
#include "content/hlcache.h"
#include "content/content_protected.h"
#include <dom/bindings/hubbub/parser.h>

#include "css/css.h"
#include "css/select.h"
#include "css/customprops.h"
#include "kolibrios/kolibri_prof.h"
#include "desktop/gui_internal.h"

#include <dom/dom.h>

#include "html/html.h"
#include "html/private.h"
#include "html/css.h"
#include "html/dom_event.h"

/* The debug log's master switch (frontends/kolibrios/kolibri_debug.c).
 *
 * nsk_log() checks it itself, but every call site here formats its line into
 * a local buffer FIRST, so the sprintf ran whether or not anything would
 * read it -- once per sheet per document on the SHEETOWN/SHEETKEY paths, and
 * ibm.com reaches 78 live sheets. The blocks below test it before they
 * format. */
extern int nsk_log_enabled;

/* box_construct.h needs types this file has no other business with; the one
 * thing the late-sheet delta wants from it is the entry drop. */
void html_style_cache_drop(struct dom_node *n);
struct box *box_for_node(struct dom_node *n);
#include "html/shadow.h"
static bool html_css_node_in_document(dom_node *node);
#include "html/gradient.h"
#include "html/style_features.h"
#include "html/webfont.h"

/** Hard ceiling on stylesheets attached to one document. */
/* 4096, not 1024: a Lit page with no adoptedStyleSheets (this port) puts one
 * <style> into EVERY shadow root instance, and reddit.com's feed page is 28
 * posts of a dozen components each -- 1020 author sheets by the time the
 * posts' <rpl-popper> menus stamp theirs, so those were dropped (STYLECAP
 * count=1024 shadow=1, 111-162 times a load, 2026-09-10) and every "..."
 * menu laid out with no `.popup{position:absolute}`: as a static block
 * beside its button. The copies are byte-identical and the duplicate pass
 * at context build folds them (dup-dropped=366 live=98 on that page), so
 * the slots cost the scan, not compiled sheets. */
#define HTML_MAX_STYLESHEETS 4096u
/* ...of which this many may be added by a script after the parse. */
#define HTML_MAX_SCRIPT_STYLESHEETS 256u

/* ---- late-sheet delta: what a context rebuild actually changed ---------- *
 *
 * A stylesheet arriving after conversion used to cost a whole-cache
 * html_style_cache_flush() plus a full-document re-select -- airbnb's
 * hydration adds a 38-byte and a 1005-byte inline sheet late, and each one
 * re-selected ~2800 cached elements. But a new rule can only newly match an
 * element that carries one of its SUBJECT keys (the same id/class/element
 * preference the selector hash buckets by, reported per selector as
 * CSS_SELECTOR_FEATURE_SUBJECT_KEY). So the rebuild records which compiled
 * sheets changed since the previous context, collects the changed sheets'
 * subject keys -- both the arriving sheet's and the departing one's, a
 * replacement changes matches in both directions -- and the unsafe path
 * drops only the elements that carry one of them. Inherited effects need no
 * wider net: a re-selected element whose style really changed gets a new
 * (arena-interned) style object, and its children's cached parent-style
 * identity check re-selects them in turn.
 *
 * Fail-safe throughout: a subject with no usable key (bare universal,
 * attribute-only), an overflowing table, quirks mode, or any scan failure
 * marks the delta WIDE and the old full flush runs unchanged.
 */
/* Sized for a CSS-in-JS slot: emotion on nytimes.com carries ~800 class
 * keys after its first mount wave, and the append-safe path scans BOTH the
 * old and the new compile of the slot into sets of this size before it can
 * name what was added. At 1024/768 either side went wide on that sheet, and
 * wide is a full re-box of 2500 elements (2026-09-07). 16 KB of pointers
 * per set. */
#define NSK_SHEET_DELTA_SLOTS 4096u	/* power of two */
#define NSK_SHEET_DELTA_MAX 3072u	/* fill cap; past it, go wide */

struct nsk_sheet_delta {
	lwc_string *names[NSK_SHEET_DELTA_SLOTS];	/* refs held */
	unsigned int n;
	bool wide;
	bool tracking;		/* capture enabled for this rebuild */
};

static void nsk_sheet_delta_clear(struct nsk_sheet_delta *d)
{
	unsigned int i;

	if (d == NULL)
		return;
	for (i = 0; i < NSK_SHEET_DELTA_SLOTS; i++) {
		if (d->names[i] != NULL) {
			lwc_string_unref(d->names[i]);
			d->names[i] = NULL;
		}
	}
	d->n = 0;
	d->wide = false;
	d->tracking = false;
}

/* exported for html.c's content teardown */
void html_css_sheet_delta_fini(html_content *c)
{
	if (c->kos_sheet_delta != NULL) {
		nsk_sheet_delta_clear(c->kos_sheet_delta);
		free(c->kos_sheet_delta);
		c->kos_sheet_delta = NULL;
	}
	if (c->kos_sheet_delta_new != NULL) {
		nsk_sheet_delta_clear(c->kos_sheet_delta_new);
		free(c->kos_sheet_delta_new);
		c->kos_sheet_delta_new = NULL;
	}
}

static void nsk_sheet_delta_add(struct nsk_sheet_delta *d, lwc_string *name)
{
	lwc_hash hash;
	unsigned int i, probe;

	if (d->wide)
		return;
	if (name == NULL ||
	    lwc_string_caseless_hash_value(name, &hash) != lwc_error_ok) {
		d->wide = true;
		return;
	}

	for (probe = 0; probe < NSK_SHEET_DELTA_SLOTS; probe++) {
		i = (hash + probe) & (NSK_SHEET_DELTA_SLOTS - 1);
		if (d->names[i] == NULL) {
			if (d->n >= NSK_SHEET_DELTA_MAX) {
				d->wide = true;
				return;
			}
			d->names[i] = lwc_string_ref(name);
			d->n++;
			return;
		}
		{
			bool eq = false;

			if (lwc_string_caseless_isequal(d->names[i], name,
					&eq) == lwc_error_ok && eq)
				return;	/* already present */
		}
	}
	d->wide = true;
}

static bool nsk_sheet_delta_has(const struct nsk_sheet_delta *d,
		lwc_string *name)
{
	lwc_hash hash;
	unsigned int i, probe;

	if (name == NULL ||
	    lwc_string_caseless_hash_value(name, &hash) != lwc_error_ok)
		return false;

	for (probe = 0; probe < NSK_SHEET_DELTA_SLOTS; probe++) {
		i = (hash + probe) & (NSK_SHEET_DELTA_SLOTS - 1);
		if (d->names[i] == NULL)
			return false;
		{
			bool eq = false;

			if (lwc_string_caseless_isequal(d->names[i], name,
					&eq) == lwc_error_ok && eq)
				return true;
		}
	}
	return false;
}

static css_error nsk_sheet_delta_cb(void *pw, css_selector_feature feature,
		lwc_string *name, int32_t nth_a, int32_t nth_b)
{
	struct nsk_sheet_delta *d = pw;

	(void) nth_a; (void) nth_b;

	if (feature != CSS_SELECTOR_FEATURE_SUBJECT_KEY)
		return CSS_OK;

	if (name == NULL)
		d->wide = true;
	else
		nsk_sheet_delta_add(d, name);

	return CSS_OK;
}

static void nsk_sheet_delta_scan(struct nsk_sheet_delta *d,
		struct css_stylesheet *sheet)
{
	if (d == NULL || d->wide || sheet == NULL)
		return;
	if (css_stylesheet_scan_features(sheet, nsk_sheet_delta_cb, d) !=
			CSS_OK)
		d->wide = true;
}

/**
 * The keys a slot's new sheet ADDED, into  dn.
 *
 * The delta above is the union of both sides of a slot change, which is what
 * the unsafe path wants: anything that could start OR stop matching. The
 * append-safe path wants the narrower question -- which keys did not exist
 * before -- because an append-only CSS-in-JS slot is recompiled once per
 * mount wave, and using the union there would re-select everything the
 * sheet's classes reach on every one of those waves.
 *
 * A slot that lost its sheet outright cannot be answered this way (the
 * rules that stop matching are not in the arriving key set at all), so it
 * goes wide and the caller falls back.
 */
static void nsk_sheet_delta_scan_new(struct nsk_sheet_delta *dn,
		struct css_stylesheet *was, struct css_stylesheet *now)
{
	struct nsk_sheet_delta *a, *b;
	unsigned int i;

	if (dn == NULL || dn->wide)
		return;
	if (now == NULL) {
		dn->wide = true;
		return;
	}

	a = calloc(1, sizeof(*a));
	b = calloc(1, sizeof(*b));
	if (a == NULL || b == NULL) {
		free(a);
		free(b);
		dn->wide = true;
		return;
	}

	nsk_sheet_delta_scan(a, was);	/* was == NULL leaves it empty */
	nsk_sheet_delta_scan(b, now);

	if (a->wide || b->wide) {
		dn->wide = true;
	} else {
		for (i = 0; i < NSK_SHEET_DELTA_SLOTS; i++) {
			if (b->names[i] == NULL)
				continue;
			if (nsk_sheet_delta_has(a, b->names[i]))
				continue;
			nsk_sheet_delta_add(dn, b->names[i]);
		}
	}

	nsk_sheet_delta_clear(a);
	nsk_sheet_delta_clear(b);
	free(a);
	free(b);
}

static bool css_node_is_element(dom_node *n);
static bool css_node_is_template(dom_node *n);
static bool css_template_is_shadow_root(dom_node *tmpl);

/**
 * Drop the cached selection of every element carrying one of the delta's
 * subject keys (its tag name, id, or any of its classes). Only the element's
 * OWN entry: inheritance flows through the parent-style identity check, and
 * a re-select that lands on the identical (arena-interned) style leaves the
 * children's entries valid.
 */
static unsigned int nsk_sheet_delta_drop_walk(html_content *c,
		const struct nsk_sheet_delta *d, dom_node *n, bool only_boxed)
{
	dom_node *child = NULL;
	dom_node_type type;
	unsigned int dropped = 0;

	if (dom_node_get_node_type(n, &type) == DOM_NO_ERR &&
	    type == DOM_ELEMENT_NODE) {
		bool hit = false;
		dom_string *ds = NULL;
		lwc_string **classes = NULL;
		uint32_t n_classes = 0, i;

		/* Tag name (comparison is caseless, so the HTML DOM's
		 * uppercase names meet the selectors' lowercase ones). */
		if (dom_node_get_node_name(n, &ds) == DOM_NO_ERR &&
		    ds != NULL) {
			lwc_string *tag = NULL;

			if (dom_string_intern(ds, &tag) == DOM_NO_ERR) {
				hit = nsk_sheet_delta_has(d, tag);
				lwc_string_unref(tag);
			}
			dom_string_unref(ds);
		}

		if (!hit &&
		    dom_element_get_classes(n, &classes, &n_classes) ==
				DOM_NO_ERR) {
			/* The array is libdom's, the REFS are ours: every
			 * entry has been ref'd for this call. Released for
			 * all of them, not just up to the match -- this walk
			 * covers the whole document on every late-sheet
			 * burst, and the CSS-in-JS pages that drive those
			 * mint a fresh class per component, so the leaked
			 * refs pinned every generated name in the intern
			 * table for the session. */
			for (i = 0; i < n_classes; i++) {
				if (!hit)
					hit = nsk_sheet_delta_has(d,
							classes[i]);
				lwc_string_unref(classes[i]);
			}
		}

		if (!hit) {
			dom_string *idv = NULL;

			if (dom_html_element_get_id(n, &idv) == DOM_NO_ERR &&
			    idv != NULL) {
				lwc_string *idl = NULL;

				if (dom_string_intern(idv, &idl) ==
						DOM_NO_ERR) {
					hit = nsk_sheet_delta_has(d, idl);
					lwc_string_unref(idl);
				}
				dom_string_unref(idv);
			}
		}

		/* only_boxed: the append-safe caller is repairing elements
		 * that were ALREADY selected without the arriving rules. An
		 * element with no box yet has nothing stale to keep -- it is
		 * about to be selected against the new context for the first
		 * time -- and noting it would only widen the re-box. */
		if (hit && only_boxed && box_for_node(n) == NULL)
			hit = false;

		if (hit) {
			html_style_cache_drop(n);

			/* Note it for the re-box as well. Dropping the cached
			 * selection only says the answer is stale; the box tree
			 * has to be told separately, and an UN-noted request is
			 * what vetoes the incremental path for the whole cycle.
			 * The delta already knows the change reaches nobody else,
			 * so naming these keeps the rebuild the size of the
			 * invalidation rather than the size of the document
			 * (apple.com: 3.6 s over 1557 elements per late sheet).
			 * More notes than NSK_KOS_INC_CAP fall back to the full
			 * rebuild by themselves. */
			html_kos_schedule_style_reconvert_noted(c, n, NULL);
			dropped++;
		}
	}

	if (dom_node_get_first_child(n, &child) != DOM_NO_ERR)
		return dropped;
	while (child != NULL) {
		dom_node *next = NULL;

		dropped += nsk_sheet_delta_drop_walk(c, d, child, only_boxed);
		if (dom_node_get_next_sibling(child, &next) != DOM_NO_ERR)
			next = NULL;
		dom_node_unref(child);
		child = next;
	}

	/* A shadow tree's elements are not children of anything this walk
	 * has visited: they live in the content DocumentFragment of the
	 * `<template shadowrootmode>` under the host, and get_first_child()
	 * on the template answers with nothing. So a late SCOPED sheet --
	 * one appended by the component itself, which is where every
	 * framework puts a component's styles -- named 28 subject keys and
	 * dropped nobody, the re-box it should have noted never ran, and
	 * the elements it styles kept the selection they got before it
	 * existed. DPG Media's privacy gate (willy.radio, 2026-09-11) mounts
	 * a svelte dialog into attachShadow() and then appends its four
	 * <style>s: `#pg-modal{position:fixed;...}` arrived, matched
	 * nothing, and the dialog was laid out as an unstyled column of
	 * blocks below the viewport -- a page with no dialog on it. Step
	 * into the fragment the same way html/shadow.c's flat-tree walk
	 * does; a plain <template> (no shadow root) still keeps its inert
	 * content out. */
	if (css_node_is_element(n) && css_node_is_template(n) &&
	    css_template_is_shadow_root(n)) {
		dom_node *frag = html_shadow_template_content(n);

		if (frag != NULL) {
			if (frag != n) {
				dropped += nsk_sheet_delta_drop_walk(c, d,
						frag, only_boxed);
			}
			dom_node_unref(frag);
		}
	}

	return dropped;
}

static unsigned int nsk_sheet_delta_drop(html_content *c,
		const struct nsk_sheet_delta *d, bool only_boxed)
{
	dom_node *root = NULL;
	unsigned int dropped;

	if (c->document == NULL ||
	    dom_document_get_document_element(c->document, &root) !=
			DOM_NO_ERR || root == NULL)
		return 0;

	dropped = nsk_sheet_delta_drop_walk(c, d, root, only_boxed);
	dom_node_unref(root);
	return dropped;
}

static nsurl *html_default_stylesheet_url;
static nsurl *html_adblock_stylesheet_url;
static nsurl *html_quirks_stylesheet_url;
static nsurl *html_user_stylesheet_url;

/**
 * Convert css error to netsurf error.
 */
static nserror css_error_to_nserror(css_error error)
{
	switch (error) {
	case CSS_OK:
		return NSERROR_OK;

	case CSS_NOMEM:
		return NSERROR_NOMEM;

	case CSS_BADPARM:
		return NSERROR_BAD_PARAMETER;

	case CSS_INVALID:
		return NSERROR_INVALID;

	case CSS_FILENOTFOUND:
		return NSERROR_NOT_FOUND;

	case CSS_NEEDDATA:
		return NSERROR_NEED_DATA;

	case CSS_BADCHARSET:
		return NSERROR_BAD_ENCODING;

	case CSS_EOF:
	case CSS_IMPORTS_PENDING:
	case CSS_PROPERTY_NOT_SET:
	default:
		break;
	}
	return NSERROR_CSS;
}


/**
 * Fire "load" or "error" at the <link> (or <style>) a sheet slot belongs to.
 *
 * The port fired neither, which is invisible right up until a page loads its
 * stylesheets itself and waits for them. bing.com's RMS loader does exactly
 * that: it injects <link rel=stylesheet> for each bundle and reveals the UI
 * that bundle styles from the link's load handler. Four of its seven sheets
 * arrive that way, so the AI tool buttons under the search box (which the
 * static markup ships as `display:none`) and the Sign in / Mobile controls
 * in the masthead were never switched on -- the fetch completed, the sheet
 * applied, and nothing was told about it.
 *
 * Slots below STYLESHEET_START are the UA and quirks sheets and carry no
 * node, so they fall out here.
 */
static void html_css_fire_load(struct html_stylesheet *s, bool ok)
{
	/* Logged because "the sheet loaded and the page disagrees" and "the
	 * sheet never loaded" look identical from outside. temu.com throws
	 * `css_link_error` for seven of its bundles and then refetches them
	 * from a second CDN host (2026-09-04 sweep: blank page), and none of
	 * the CSSERR/CSSHTTPERR paths had fired -- so either the load event
	 * did not reach the <link>, or it did and the page rejected what it
	 * found. One line per slot, once, says which. */
	if (nsk_log_enabled) { extern void nsk_log(const char *); char b[64];
	  snprintf(b, sizeof b, "LINKEV ok=%d node=%d fired=%d\n",
		   (int) ok, s->node != NULL, (int) s->load_event_fired);
	  nsk_log(b); }

	if (s->node == NULL || s->load_event_fired) {
		return;
	}

	s->load_event_fired = true;
	fire_generic_dom_event(ok ? corestring_dom_load : corestring_dom_error,
			       s->node, false, false);
}


/**
 * Rebuild the selection context because a stylesheet arrived late.
 *
 * The context is built once, at conversion, from the sheets that are in by
 * then; anything completing afterwards was parsed, cached and then never
 * consulted -- the "NS layout is static" assumption in html_begin_conversion.
 * The dynamic-DOM re-box machinery has outgrown that assumption everywhere
 * else, so honour late sheets too: rebuild the context and re-box.
 *
 * bing.com made the gap visible end to end: its RMS loader repoints three
 * bundle <link>s after onload, all six sheets fetched and parsed -- and the
 * AI tool buttons they reveal (`.aitools{display:flex}` over the markup's
 * `display:none`) stayed hidden because selection never saw the new rules.
 *
 * Scheduled with a short delay rather than run from the fetch callback: the
 * bundles complete in a burst, and one rebuild for the burst is enough.
 */
static void html_css_drain_retired_sheets(html_content *c);

/**
 * Say what the last context rebuild changed, and how it is scoped.
 *
 * REVERTED 2026-09-06. This used to take over the re-box when every changed
 * slot was scoped: note the shadow hosts, return, and skip the caller's
 * document-wide request. The premise -- a scoped sheet's rules cannot match
 * outside its own tree -- is true of the RULES and false of what the call it
 * replaced was actually buying. `html_kos_schedule_style_reconvert()` is
 * un-noted, so it sets kos_inc_all and the next re-box rebuilds the whole
 * document from the DOM; that rebuild is also the backstop for every element
 * the incremental splices did not manage to keep, and this branch has just
 * flushed the entire style cache on the grounds that "nothing cached
 * survives".
 *
 * It was reverted on the strength of tomshardware.com's "Quick Takes" strip
 * going empty, and THAT WAS A MISREADING -- recorded here because the
 * reasoning is the trap, not the code. The Firework carousel's strip came out
 * childless, the last thing to touch it was `REBOXINC ok targets=1 ...
 * first=<DIV.fwn-1p47pej e1nuer042> sel=1 convert_ms=5`, and "one selection"
 * was read as "the conversion visited one element and built nothing". It is
 * not: `sel` counts style-cache MISSES (nsk_select_calls, bumped inside
 * nscss_get_style_inner, which box_construct_element only reaches when
 * box_style_cache_get() misses), and convert_ms has a 10 ms tread. A subtree
 * rebuilt entirely from cache reads `sel=0 convert_ms=0` however big it is.
 * The strip was empty because its DOM subtree was: the widget's own JS threw
 * (one Sentry envelope per broken run, none in the runs that worked) and
 * never built the tile contents. `cy-thumbnail` appears 159 times in the
 * working run's log and 0 in both broken ones.
 *
 * So this shortcut is not known to have broken anything. It stays out anyway,
 * on the two grounds that survive: it did not achieve what it was for (the
 * ibm.com window it was meant to fit inside stayed at 16 s), and narrowing a
 * catch-all whose other users are unknown needs a reason better than "the
 * rules cannot reach outside the tree".
 *
 * Kept for the trace, which is what found this: `CSSLATE wide` names the
 * document-scope slots that force the expensive path, and `CSSLATE
 * scoped-hosts` says the burst was shadow-only (i.e. what the shortcut would
 * have fired on).
 */
/**
 * Retire the cached selections a burst of SCOPED late sheets can reach.
 *
 * \return true if every changed slot was scoped and its host's flat subtree
 *         has been dropped, false to fall back to the document-wide flush
 */
/* A/B switch for the narrowed late-sheet invalidation, so the same tree can
 * be built both ways while another session is editing it. */
static const bool nsk_scoped_drop_enabled = true;

static bool html_css_late_drop_scoped(html_content *c)
{
	unsigned int k;
	unsigned int hosts = 0;

	if (c->kos_changed_all_scoped == false ||
			c->kos_changed_slot_n == 0)
		return false;

	/* Both halves have to hold for every slot: a host we cannot find is a
	 * scope we cannot bound, and then the flush is the honest answer. */
	for (k = 0; k < c->kos_changed_slot_n; k++) {
		unsigned int i = c->kos_changed_slot[k];
		dom_node *host = NULL;

		if (i >= c->stylesheet_count ||
		    c->stylesheets[i].node == NULL ||
		    html_css_shadow_host(c->stylesheets[i].node, &host) ==
				false || host == NULL)
			return false;

		dom_node_unref(host);
	}

	for (k = 0; k < c->kos_changed_slot_n; k++) {
		unsigned int i = c->kos_changed_slot[k];
		dom_node *host = NULL;

		if (html_css_shadow_host(c->stylesheets[i].node, &host) ==
				false || host == NULL)
			continue;

		html_style_cache_drop_flat_tree(host);

		/* And the host's own light children, which the flat walk
		 * reaches only through a <slot>. An UNSLOTTED one renders
		 * nothing, so nothing on screen depends on its cached style --
		 * but getComputedStyle() on it still answers from that cache,
		 * and the flush this replaces covered it. */
		html_style_cache_drop_tree(host);
		dom_node_unref(host);
		hosts++;
	}

	/* The attribute token is a pointer into the LAST mutation, and the
	 * flush clears it. A narrowed invalidation has to as well: leaving it
	 * set lets the next `style` mutation on that element decide it has
	 * already been accounted for. */
	c->style_cache_attr_token = NULL;

	if (nsk_log_enabled) { extern void nsk_log(const char *); char b[80];
	  snprintf(b, sizeof(b),
		   "CSSLATE scoped-drop slots=%u hosts=%u\n",
		   c->kos_changed_slot_n, hosts);
	  nsk_log(b); }

	return hosts > 0;
}

static void html_css_late_trace_sheet_scopes(html_content *c)
{
	unsigned int k;
	unsigned int hosts = 0;

	/* When the answer is "not all of them are scoped", say which
	 * slots were not: the whole-document rebuild that follows is the
	 * most expensive thing a late sheet can buy, and the slot number
	 * names the sheet against the RESSHEET/SHEETAPPEND lines just
	 * above it in the log. */
	if (c->kos_changed_all_scoped == false) {
		extern void nsk_log(const char *);
		static int budget = 20;

		if (budget > 0) {
			char b[200];
			size_t o = 0;

			budget--;
			o += snprintf(b + o, sizeof(b) - o,
				      "CSSLATE wide scoped=%u doc=%u:",
				      c->kos_changed_slot_n,
				      c->kos_changed_doc_n);
			for (k = 0; k < c->kos_changed_doc_n &&
					o + 12 < sizeof(b); k++)
				o += snprintf(b + o, sizeof(b) - o,
					      "%u,", c->kos_changed_doc[k]);
			snprintf(b + o, sizeof(b) - o, "\n");
			nsk_log(b);
		}
	}

	if (c->kos_changed_all_scoped == false ||
			c->kos_changed_slot_n == 0)
		return;

	for (k = 0; k < c->kos_changed_slot_n; k++) {
		unsigned int i = c->kos_changed_slot[k];
		dom_node *host = NULL;

		if (i >= c->stylesheet_count)
			continue;
		if (c->stylesheets[i].node == NULL)
			continue;
		if (html_css_shadow_host(c->stylesheets[i].node, &host) ==
				false || host == NULL)
			continue;

		dom_node_unref(host);
		hosts++;
	}

	if (nsk_log_enabled) { extern void nsk_log(const char *); char b[80];
	  snprintf(b, sizeof(b),
		   "CSSLATE scoped-hosts changed=%u hosts=%u (trace only)\n",
		   c->kos_changed_slot_n, hosts);
	  nsk_log(b); }
}

static void html_css_late_sheet_cb(void *pw)
{
	html_content *c = pw;
	css_select_ctx *fresh = NULL;
	struct nsk_sheet_delta *delta;
	struct nsk_sheet_delta *added;

	c->kos_late_sheet_pending = false;

	if (c->select_ctx == NULL) {
		/* Not converted yet: the initial build will pick it up. */
		return;
	}

	/* Arm delta capture: the rebuild records which slots changed their
	 * compiled sheet and collects those sheets' subject keys, so the
	 * unsafe path below can invalidate elements that might care instead
	 * of everything. Allocation failure just means wide. */
	if (c->kos_sheet_delta == NULL)
		c->kos_sheet_delta = calloc(1, sizeof(*c->kos_sheet_delta));
	delta = c->kos_sheet_delta;
	if (delta != NULL) {
		nsk_sheet_delta_clear(delta);
		delta->tracking = true;
	}
	if (c->kos_sheet_delta_new == NULL)
		c->kos_sheet_delta_new =
			calloc(1, sizeof(*c->kos_sheet_delta_new));
	added = c->kos_sheet_delta_new;
	if (added != NULL) {
		nsk_sheet_delta_clear(added);
		added->tracking = true;
	}

	if (html_css_new_selection_context(c, &fresh) != NSERROR_OK ||
	    fresh == NULL) {
		if (delta != NULL)
			nsk_sheet_delta_clear(delta);
		if (added != NULL)
			nsk_sheet_delta_clear(added);
		return;
	}

	css_select_ctx_destroy(c->select_ctx);
	c->select_ctx = fresh;

	/* The old context was the last thing referencing anything a slot
	 * retired; now it is gone, the references can go too. */
	html_css_drain_retired_sheets(c);

	if (c->kos_sheet_unsafe_change == false) {
		/* Every change in this burst was an append-only class-led
		 * edit (a CSS-in-JS mount wave): the new rules can only
		 * match elements carrying the appended classes, which the
		 * mutation notes cover. The style cache stays -- cached
		 * results for untouched elements are still right -- and the
		 * re-box stays incremental. */
		unsigned int added_n = 0, dropped = 0;

		/* ...with one hole, and speedtest.net fell straight through
		 * it. The premise holds only while the mount wave's nodes are
		 * still UNBOXED. Once the wave's own re-box has run -- and on
		 * a busy page it usually has, well before the recompiled slot
		 * lands 20ms later -- those elements carry a cached style
		 * chosen without the arriving rules, and nothing names them
		 * any more: kos_inc_recent holds the targets of the LAST
		 * re-box, which by then is some other subtree's.
		 *
		 * The end-of-test survey landed exactly there. Its 1..5 scale
		 * is a <ul class="... css-qgrsir"> whose only rule,
		 * `.css-qgrsir{display:flex}`, is appended to the emotion
		 * slot in the same wave that mounts it; the wave re-boxed, a
		 * Highcharts re-box then overwrote the recent list, and the
		 * sheet-noted re-box that followed rebuilt the chart instead.
		 * The <ul> kept `display:block` and the scale rendered as a
		 * vertical column of digits.
		 *
		 * So repair them explicitly: elements carrying a key the
		 * append INTRODUCED -- not merely one the sheet already had,
		 * or a slot recompiled six times over a wave would re-select
		 * everything its classes reach six times over -- and that
		 * already have a box. Both halves keep this the size of the
		 * mistake rather than the size of the document, which is the
		 * full flush this path exists to avoid. */
		if (added == NULL || added->wide) {
			/* The delta could not be bounded (a subject-less
			 * selector, or more distinct keys than it holds --
			 * a CSS-in-JS slot crosses that within a few mount
			 * waves). Repairing nothing left exactly the stale
			 * styles this path exists to fix, silently and for
			 * the rest of the document's life; the honest answer
			 * is the wide invalidation the unsafe path takes. */
			added_n = (unsigned int) -1;
			html_style_cache_flush(c);
			if (delta != NULL)
				nsk_sheet_delta_clear(delta);
			if (added != NULL)
				nsk_sheet_delta_clear(added);
			{ extern void nsk_log(const char *);
			  nsk_log("CSSLATE append-safe delta wide -> flush\n"); }
			html_kos_schedule_style_reconvert(c);
			return;
		} else if (added->n > 0) {
			added_n = added->n;
			dropped = nsk_sheet_delta_drop(c, added, true);
		}

		{ extern void nsk_log(const char *); char b[96];
		  snprintf(b, sizeof(b),
			   "CSSLATE rebuilt (append-safe) added=%u dropped=%u\n",
			   added_n, dropped);
		  nsk_log(b); }
		if (delta != NULL)
			nsk_sheet_delta_clear(delta);
		if (added != NULL)
			nsk_sheet_delta_clear(added);
		html_kos_schedule_reconvert_sheet_noted(c);
		return;
	}
	c->kos_sheet_unsafe_change = false;

	if (delta != NULL && delta->wide == false) {
		/* Only elements carrying one of the changed sheets' subject
		 * keys can match (or stop matching) their rules; everyone
		 * else's cached selection is still right. Inherited effects
		 * follow through the parent-style identity check. n == 0 --
		 * a delta of @font-face/@keyframes and nothing else -- drops
		 * nothing at all. */
		unsigned int dropped = (delta->n > 0) ?
				nsk_sheet_delta_drop(c, delta, false) : 0;

		if (nsk_log_enabled) { extern void nsk_log(const char *); char b[96];
		  snprintf(b, sizeof(b),
			   "CSSLATE scoped keys=%u dropped=%u\n",
			   delta->n, dropped);
		  nsk_log(b); }
		c->kos_prov_sheet_gen = c->kos_sheet_generation;
		nsk_sheet_delta_clear(delta);
		if (added != NULL)
			nsk_sheet_delta_clear(added);

		/* Everything the new rules can reach has been named above, so
		 * the re-box those notes schedule IS the work; asking for the
		 * document-wide one here as well would only put the veto back.
		 *
		 * dropped == 0 means it reaches NOBODY, and that is a real
		 * answer, not a missing one: a narrow delta knows every subject
		 * key its sheets carry (anything it could not key on -- a bare
		 * `*`, a selector with no subject -- sets `wide` and lands in
		 * the branch below). apple.com finishes four late sheets with
		 * `CSSLATE scoped keys=0 dropped=0` -- @font-face and
		 * @keyframes, which no element selects on -- and each of them
		 * used to buy a full document rebuild. Web fonts have their own
		 * reflow path (webfont_reflow) and do not need this one. */
		return;
	} else {
		/* Different sheets, different matches -- and no usable
		 * bound on which: nothing cached survives.
		 *
		 * ...unless every sheet that changed is SCOPED, and then the
		 * bound is the scope. libcss's own selection loop enforces it:
		 * an author sheet whose scope is not the node's is skipped
		 * outright, admitted for `:host` business only when the node is
		 * that tree's host, or through a `<slot>` for a node rendered
		 * into it. Every one of those sits inside the host's FLAT
		 * subtree, so retiring that subtree's cached selections retires
		 * everything the new rules can reach -- and the several thousand
		 * elsewhere keep theirs.
		 *
		 * That is the whole cost of this branch. A late sheet on
		 * ibm.com bought `REBOXFULL ms=3530 sel=1425` -- the milliseconds
		 * ARE the selections -- where the same rebuild over a warm cache
		 * costs `ms=95 sel=1`. Six of those a load.
		 *
		 * Measured on tomshardware.com, same tree built both ways, one
		 * load each: 11 full re-boxes either way, 8974 -> 7262 selections
		 * and 16.8 s -> 7.3 s. (The seconds flatter it -- the host was
		 * running six VMs -- but the selection count does not depend on
		 * that.) The remaining flushes are the other callers of
		 * html_style_cache_flush(): four of them a load, and each one
		 * throws the cache away again.
		 *
		 * The document-wide re-box below is NOT skipped. An earlier
		 * version of this replaced it with notes on the hosts and that
		 * is the part that is unsafe: it is also the backstop for
		 * anything the incremental splices failed to keep. Narrowing
		 * the flush leaves it exactly where it was; the rebuild simply
		 * finds its answers in the cache. */
		if (nsk_scoped_drop_enabled == false ||
				html_css_late_drop_scoped(c) == false)
			html_style_cache_flush(c);

		if (nsk_log_enabled) { extern void nsk_log(const char *);
		  nsk_log("CSSLATE selection context rebuilt\n"); }
		c->kos_prov_sheet_gen = c->kos_sheet_generation;
		if (delta != NULL)
			nsk_sheet_delta_clear(delta);
		if (added != NULL)
			nsk_sheet_delta_clear(added);

		/* What changed, and whether it was shadow-only. A page of web
		 * components pays dearly here -- ibm.com mounts ~200 of them and
		 * six land late enough to come through, each buying a 2.5-3.5 s
		 * whole-document rebuild -- and narrowing it to the shadow hosts
		 * looks obvious and is not; see
		 * html_css_late_trace_sheet_scopes(). */
		html_css_late_trace_sheet_scopes(c);
	}

	html_kos_schedule_style_reconvert(c);
}


/* Both defined further down; the completion callback above them has to
 * decide whether a finished sheet can be absorbed incrementally. */
static void html_css_note_sheets_appended(html_content *c);
static bool html_css_new_sheet_append_safe(struct html_stylesheet *s);
static void html_css_drop_import_rebuilds(html_content *c);

/**
 * Callback for fetchcache() for stylesheets.
 */
static nserror
html_convert_css_callback(hlcache_handle *css,
			  const hlcache_event *event,
			  void *pw)
{
	html_content *parent = pw;
	unsigned int i;
	struct html_stylesheet *s;
	bool fire = false, fire_ok = false;

	/* Find sheet */
	for (i = 0, s = parent->stylesheets;
	     i != parent->stylesheet_count;
	     i++, s++) {
		if (s->sheet == css)
			break;
	}

	assert(i != parent->stylesheet_count);

	switch (event->type) {

	case CONTENT_MSG_DONE:
		NSLOG(netsurf, INFO, "done stylesheet slot %d '%s'", i,
		      nsurl_access(hlcache_handle_get_url(css)));
		parent->base.active--;
		NSLOG(netsurf, INFO, "%d fetches active", parent->base.active);
		if (nsk_log_enabled) { extern void nsk_log(const char *); char b[64];
		  sprintf(b, "CSSDONE slot=%u active=%d\n", i,
		    parent->base.active); nsk_log(b); }

		if (content_get_http_code(css) >= 400) {
			/* Completed, but as an HTTP error: the body parsed as
			 * CSS, yet it is the server's error page and must not
			 * style the document. (An error page is usually HTML,
			 * which parses as a stylesheet of zero rules -- but a
			 * catch-all route that answers with text/css, or one
			 * whose HTML happens to contain a brace, would apply.)
			 * Drop it the way an errored sheet is dropped; no
			 * retry, the status is deterministic. Same rule as
			 * html_object_callback() uses for images. */
			{ extern void nsk_log(const char *); char b[240];
			  snprintf(b, sizeof b,
			    "CSSHTTPERR slot=%u code=%ld url=%.180s\n", i,
			    content_get_http_code(css),
			    nsurl_access(hlcache_handle_get_url(css)));
			  nsk_log(b); }

			hlcache_handle_release(css);
			s->sheet = NULL;

			fire = true;	/* fire_ok stays false: link.onerror */
			break;
		}

		fire = true;
		fire_ok = true;
		break;

	case CONTENT_MSG_ERROR:
		NSLOG(netsurf, INFO, "stylesheet %s failed: %s",
		      nsurl_access(hlcache_handle_get_url(css)),
		      event->data.errordata.errormsg);

		/* Give the sheet one more chance before rendering without it.
		 * These failures are not all deterministic: the ColibriOS
		 * http fetcher can refuse to build a request outright (see the
		 * GETFAIL/GETRETRY logging in http_kolibri.c), and losing one
		 * sheet costs the whole page's layout. Exactly one retry --
		 * a loop here would spin forever on a genuine 404 and hold
		 * base.active above zero, which blocks conversion. */
		/* ...but only for failures that might not repeat. A server
		 * that answered with the wrong Content-Type answers with it
		 * again, so the retry is a guaranteed-wasted round trip and
		 * one more CSSERR in the log: acid3's empty.css (served as
		 * text/html) and two of tomshardware's sheets each paid for
		 * one in the 2026-09-04 sweep. */
		if (s->retried == false && i >= STYLESHEET_START &&
		    event->data.errordata.errorcode != NSERROR_BAD_CONTENT) {
			nsurl *url = nsurl_ref(hlcache_handle_get_url(css));
			hlcache_child_context child;
			hlcache_handle *again = NULL;
			nserror err;

			s->retried = true;

			child.charset = parent->encoding;
			child.quirks = parent->base.quirks;

			hlcache_handle_release(css);
			s->sheet = NULL;

			err = hlcache_handle_retrieve(url, 0,
					content_get_url(&parent->base), NULL,
					html_convert_css_callback, parent,
					&child, CONTENT_CSS, &again);
			nsurl_unref(url);

			if (nsk_log_enabled) { extern void nsk_log(const char *); char b[96];
			  sprintf(b, "CSSRETRY slot=%u err=%d\n", i,
			    (int) err); nsk_log(b); }

			if (err == NSERROR_OK) {
				/* base.active stays as it is: this slot still
				 * has a fetch outstanding, just a new one. */
				s->sheet = again;
				/* Different fetch, so the source fingerprint
				 * is about bytes this slot no longer has. */
				s->kos_fp_handle = NULL;
				s->kos_fp_src = NULL;
				s->kos_fp_len = 0;
				s->kos_fp_flags = 0;
				break;
			}
			/* Retrieve refused outright -- fall through to the
			 * normal give-up path below. */
		} else {
			hlcache_handle_release(css);
			s->sheet = NULL;
		}

		parent->base.active--;
		NSLOG(netsurf, INFO, "%d fetches active", parent->base.active);
		if (nsk_log_enabled) { extern void nsk_log(const char *); char b[96];
		  sprintf(b, "CSSERR slot=%u active=%d msg=%.32s\n", i,
		    parent->base.active, event->data.errordata.errormsg
		      ? event->data.errordata.errormsg : "?"); nsk_log(b); }
		fire = true;
		break;

	case CONTENT_MSG_CSSIMPORT:
		/* An @import in this sheet (or in something it imports)
		 * arrived after the sheet itself was already complete and
		 * compiled. Every rebuild this document made from it was
		 * made with an empty sheet standing in for that import, so
		 * they have to go; the rebuild the restyle below asks for
		 * picks the real one up.
		 *
		 * Nothing about the FETCH changed -- base.active is not
		 * touched, and no load event is due; the sheet fired its one
		 * when it completed. */
		if (nsk_log_enabled) { extern void nsk_log(const char *);
		  char b[64];
		  sprintf(b, "CSSIMPORT slot=%u\n", i); nsk_log(b); }

		html_css_drop_import_rebuilds(parent);
		html_css_note_sheets_changed(parent);
		return NSERROR_OK;

	case CONTENT_MSG_POINTER:
		/* Really don't want this to continue after the switch */
		return NSERROR_OK;

	default:
		break;
	}

	/* A sheet completing after conversion is invisible to the selection
	 * context built back then; queue one rebuild for the burst. Scheduled
	 * BEFORE the load event fires so a handler chaining the next bundle
	 * cannot indefinitely postpone the restyle for this one. */
	if (fire) {
		/* Decided here, while `s` is still valid: the load handler
		 * below can append further <link>s and reallocate the slot
		 * array. */
		if (html_css_new_sheet_append_safe(s)) {
			if (nsk_log_enabled) { extern void nsk_log(const char *);
			  nsk_log("CSSDONE append-safe\n"); }
			html_css_note_sheets_appended(parent);
		} else {
			html_css_note_sheets_changed(parent);
		}
	}

	/* Last, and re-resolved by index: a load handler can append further
	 * <link>s, which reallocates parent->stylesheets and leaves `s`
	 * dangling. Nothing below touches the slot again. */
	if (fire) {
		html_css_fire_load(&parent->stylesheets[i], fire_ok);
	}

	if (html_can_begin_conversion(parent)) {
		html_begin_conversion(parent);
	}

	return NSERROR_OK;
}


/**
 * One step up the parent chain, stepping fragment -> owning template.
 *
 * A template's children live in its content DocumentFragment, so a climb from
 * shadow content reaches the FRAGMENT, which has no parent -- the chain would
 * dead-end below the template. Worse, a fragment has no element vtable:
 * calling dom_element_get_attribute() on one is a call through whatever
 * happens to sit past the end of df_vtable, which is how redhat.com page
 *-faulted at EIP=0x10 the moment the shadow masthead was styled. Swap the
 * fragment for its template here, and the callers' template logic holds.
 *
 * \return Referenced parent (never a fragment), or NULL at the top
 */
static dom_node *css_parent_or_template(dom_node *n)
{
	dom_node *parent = NULL;
	dom_node *tmpl = NULL;

	if (dom_node_get_parent_node(n, &parent) != DOM_NO_ERR) {
		return NULL;
	}
	if (parent == NULL) {
		return NULL;
	}

	if (dom_html_template_get_element(parent, &tmpl) == DOM_NO_ERR &&
			tmpl != NULL) {
		dom_node_unref(parent);
		return tmpl;
	}

	return parent;
}


/** Is this node an element? (dom_element_* calls are only safe on those.) */
static bool css_node_is_element(dom_node *n)
{
	dom_node_type type;

	return dom_node_get_node_type(n, &type) == DOM_NO_ERR &&
			type == DOM_ELEMENT_NODE;
}

/** Is this ELEMENT a <template>? (Caller has checked it is an element.)
 *
 * The stored tag-type enum, not the node name: this gates the shadow-root
 * test on every ancestor of every element the scope walks below visit --
 * per element, per style selection, on any page with a scoped sheet -- and
 * a name read refs a dom_string per ancestor where this reads one int.
 * Only a template can be a shadow root (declarative markup is
 * `<template shadowrootmode>`, and the attachShadow polyfill builds the
 * same element), so the two attribute lookups need only run on templates.
 */
static bool css_node_is_template(dom_node *n)
{
	dom_html_element_type tag = DOM_HTML_ELEMENT_TYPE__UNKNOWN;

	return dom_html_element_get_tag_type(n, &tag) == DOM_NO_ERR &&
			tag == DOM_HTML_ELEMENT_TYPE_TEMPLATE;
}

/** Is this TEMPLATE a shadow root (declarative, or built by attachShadow)?
 * Caller has checked it is a template element. */
static bool css_template_is_shadow_root(dom_node *tmpl)
{
	dom_string *val = NULL;

	if (dom_element_get_attribute(tmpl, corestring_dom_shadowrootmode,
			&val) == DOM_NO_ERR && val != NULL) {
		dom_string_unref(val);
		return true;
	}
	if (dom_element_get_attribute(tmpl, corestring_dom_shadowroot,
			&val) == DOM_NO_ERR && val != NULL) {
		dom_string_unref(val);
		return true;
	}
	return false;
}


/**
 * Find the shadow host of a node, if it is inside a declarative shadow root.
 *
 * The shadow content sits in a `<template shadowrootmode>` whose parent is the
 * host (html/shadow.c walks the flat tree over exactly that arrangement).
 *
 * \param node  Node to look up from
 * \param host  Receives a referenced host element, or NULL if not wanted
 * \return true if \a node is inside a declarative shadow root
 */
bool html_css_shadow_host(dom_node *node, dom_node **host)
{
	dom_node *anc = NULL;

	if (host != NULL) {
		*host = NULL;
	}

	anc = css_parent_or_template(node);
	while (anc != NULL) {
		dom_node *next = NULL;
		bool is_template = css_node_is_element(anc) &&
				css_node_is_template(anc);

		if (is_template) {
			dom_string *val = NULL;
			bool declarative = false;

			if (dom_element_get_attribute(anc,
					corestring_dom_shadowrootmode,
					&val) == DOM_NO_ERR && val != NULL) {
				dom_string_unref(val);
				declarative = true;
			} else if (dom_element_get_attribute(anc,
					corestring_dom_shadowroot,
					&val) == DOM_NO_ERR && val != NULL) {
				dom_string_unref(val);
				declarative = true;
			}

			if (declarative && host != NULL) {
				(void) dom_node_get_parent_node(anc, host);
			}
			dom_node_unref(anc);

			return declarative;
		}

		next = css_parent_or_template(anc);
		dom_node_unref(anc);
		anc = next;
	}

	return false;
}


/**
 * Build the scope selector for a node's shadow tree, tagging the host.
 *
 * The host gets a `data-ns-shadow` attribute the first time it is asked for,
 * and the scope selector matches on it. A document-wide counter is enough:
 * only uniqueness matters, and re-conversion reuses the attribute already
 * present rather than allocating a new number.
 *
 * \param node  Node inside the shadow tree
 * \param buf   Receives the scope selector
 * \param len   Size of \a buf
 * \return true if \a buf was filled in
 */
/**
 * Scope id for a shadow sheet: FNV-1a over the host's tag name and the sheet
 * text.
 *
 * Deliberately NOT a per-instance counter. A page built from web components
 * repeats the same component -- and therefore the same <style> -- once per
 * instance: redhat.com/en ships 133 of them, 59 copies of one 340-byte sheet
 * and 49 of another. A per-instance token made every copy textually unique,
 * so all 133 went into the selection context separately and each of the 2142
 * elements was matched against all of them (CSS selection was 40% of that
 * page's load). Keyed on content, every instance of a component shares one
 * scope, the copies come out byte-identical, and the duplicate pass in
 * html_css_new_selection_context() collapses them to one.
 *
 * The tag name is in the hash so that two different components cannot share a
 * scope by having identical stylesheets -- shadow encapsulation is per
 * component, and folding instances together is exactly that, but folding
 * distinct components together would leak rules between them.
 */
static unsigned int html_css_shadow_id(dom_node *host, dom_string *style)
{
	unsigned int h = 2166136261u;	/* FNV-1a offset basis */
	dom_string *name = NULL;
	const char *p;
	size_t n, i;

	if (dom_node_get_node_name(host, &name) == DOM_NO_ERR &&
			name != NULL) {
		p = dom_string_data(name);
		n = dom_string_byte_length(name);
		for (i = 0; i < n; i++)
			h = (h ^ (unsigned char) p[i]) * 16777619u;
		dom_string_unref(name);
	}

	p = dom_string_data(style);
	n = dom_string_byte_length(style);
	for (i = 0; i < n; i++)
		h = (h ^ (unsigned char) p[i]) * 16777619u;

	/* 0 means "the document" and the sentinel below belongs to shadow
	 * trees that have no sheet at all; neither may be handed to one. */
	if (h == 0 || h == HTML_CSS_SHADOW_SCOPE_BARE)
		h = 1;

	return h;
}

static bool html_css_shadow_scope(dom_node *node, dom_string *style,
		unsigned int *id_out)
{
	dom_node *host = NULL;
	dom_string *val = NULL;
	unsigned int id;

	if (html_css_shadow_host(node, &host) == false || host == NULL) {
		return false;
	}

	if (dom_element_get_attribute(host, corestring_dom_data_ns_shadow,
			&val) == DOM_NO_ERR && val != NULL) {
		id = (unsigned int) strtoul(dom_string_data(val), NULL, 10);
		dom_string_unref(val);
	} else {
		char idbuf[16];
		dom_string *idstr = NULL;

		id = html_css_shadow_id(host, style);
		snprintf(idbuf, sizeof(idbuf), "%u", id);

		if (dom_string_create((const uint8_t *) idbuf, strlen(idbuf),
				&idstr) != DOM_NO_ERR) {
			dom_node_unref(host);
			return false;
		}
		(void) dom_element_set_attribute(host,
				corestring_dom_data_ns_shadow, idstr);
		dom_string_unref(idstr);
	}

	dom_node_unref(host);

	*id_out = id;

	return true;
}


/* Tree scope enclosing \a start, 0 for the document tree.
 *
 * Walk out to the enclosing declarative shadow root. Tested by the
 * TEMPLATE tag type first -- one stored int, no allocation -- and only
 * then by the shadowrootmode/shadowroot attributes, so the common
 * non-template ancestor costs no attribute-list walk. This walk runs
 * once per element per selection, over every ancestor.
 *
 * The id lives on the host as `data-ns-shadow`, and it is html_css_shadow_scope()
 * -- the sheet path -- that puts it there. A shadow root with no <style> and no
 * <link> never goes through it, so there is nothing to read; returning 0 there
 * would say "this node is in the document" and hand the whole document sheet
 * to shadow content. HTML_CSS_SHADOW_SCOPE_BARE is the answer instead: a real
 * scope, so the gate closes, and one no sheet can ever carry, so nothing is
 * admitted by it. Every unstyled shadow tree on the page shares it, which
 * costs nothing precisely because no sheet is bound to it. */
static uint32_t html_css_enclosing_scope(dom_node *start)
{
	dom_node *anc = NULL;
	dom_string *val = NULL;
	uint32_t scope = HTML_CSS_SHADOW_SCOPE_BARE;

	anc = css_parent_or_template(start);
	while (anc != NULL) {
		dom_node *next = NULL;
		bool is_root = false;

		if (css_node_is_element(anc) == false) {
			/* Documents and fragments carry no attributes, and
			 * the element call is not even safe on them. */
		} else if (css_node_is_template(anc) == false) {
			/* Only a template can be a shadow root, and the
			 * tag check is one int against two attribute-list
			 * walks on every ancestor of every element. */
		} else if (dom_element_get_attribute(anc,
				corestring_dom_shadowrootmode,
				&val) == DOM_NO_ERR && val != NULL) {
			dom_string_unref(val);
			is_root = true;
		} else if (dom_element_get_attribute(anc,
				corestring_dom_shadowroot,
				&val) == DOM_NO_ERR && val != NULL) {
			dom_string_unref(val);
			is_root = true;
		}

		if (is_root) {
			dom_node *host = NULL;

			if (dom_node_get_parent_node(anc, &host) ==
					DOM_NO_ERR && host != NULL) {
				if (dom_element_get_attribute(host,
						corestring_dom_data_ns_shadow,
						&val) == DOM_NO_ERR &&
						val != NULL) {
					scope = (uint32_t) strtoul(
						dom_string_data(val), NULL, 10);
					dom_string_unref(val);
				}
				dom_node_unref(host);
			}
			dom_node_unref(anc);
			return scope;
		}

		next = css_parent_or_template(anc);
		dom_node_unref(anc);
		anc = next;
	}

	return 0;
}


/* exported interface documented in html/css.h */
uint32_t html_css_tree_scope(dom_node *node)
{
	return html_css_enclosing_scope(node);
}


/* exported interface documented in html/css.h */
void html_css_node_scope(dom_node *node, uint32_t *scope, uint32_t *host_scope,
		uint32_t *slot_scopes, uint32_t *n_slot_scopes)
{
	dom_string *val = NULL;
	dom_node *cur;

	*scope = html_css_enclosing_scope(node);
	*host_scope = 0;
	*n_slot_scopes = 0;

	/* A shadow host carries the id of the tree it hosts; it is itself in
	 * the outer tree, so this is host_scope and not scope. */
	if (dom_element_get_attribute(node, corestring_dom_data_ns_shadow,
			&val) == DOM_NO_ERR && val != NULL) {
		*host_scope = (uint32_t) strtoul(dom_string_data(val),
				NULL, 10);
		dom_string_unref(val);
	}

	/* A slotted light node renders inside the slot's tree, and the shadow
	 * sheet's `::slotted()` rules (rewritten to `slot > x` by
	 * nscss_scope_shadow_sheet) name it there. Like the host, the node
	 * stays in the outer tree -- document rules keep applying -- but it is
	 * additionally reachable from the tree it was slotted into, which is
	 * exactly what a slot scope grants. www.redhat.com's hero CTA is an
	 * `<a>` slotted into `<rh-cta>`: without this the container painted
	 * brand red but the link kept the document's blue-underline style.
	 *
	 * Only those sheets' `::slotted()` rules may match (slotted_only in
	 * libcss), and the ancestor walk differs per sheet -- see
	 * flat_parent_element().
	 *
	 * Asked SEPARATELY from the host case, never instead of it: a
	 * component slotted into another component is both, and on
	 * microsoft.com every carousel column is exactly that. Returning
	 * early on the host reading left `store-layout-column` -- whose
	 * display, flex-basis and width all come from the enclosing
	 * `store-layout`'s `::slotted(store-layout-column)` rule -- as an
	 * unstyled inline of zero width, and the hero slider under the menu
	 * painted as an empty band with the arrows below it.
	 *
	 * And it is a CHAIN, not one tree: a `<slot>` is itself slottable, so
	 * where a component renders `<other-component><slot></slot></...>`
	 * the light child passes through both trees and BOTH style it with
	 * `::slotted()` -- verified against Chrome, which applies the rules of
	 * every tree in the chain. `<store-carousel>` renders exactly that
	 * (`<store-layout><slot name=carousel__window></slot></store-layout>`),
	 * and the rule that sizes the columns lives in the second tree, so
	 * stopping at the first left the carousel empty even once the host and
	 * slot readings had been separated. */
	cur = node;
	dom_node_ref(cur);
	while (*n_slot_scopes < CSS_MAX_SLOT_SCOPES) {
		dom_node *slot = html_shadow_assigned_slot(cur);

		if (slot == NULL)
			break;

		slot_scopes[(*n_slot_scopes)++] =
				html_css_enclosing_scope(slot);

		dom_node_unref(cur);
		cur = slot;		/* the slot may be slotted in turn */
	}
	dom_node_unref(cur);
}


static nserror
html_stylesheet_from_domnode(html_content *c,
			     dom_node *node,
			     hlcache_handle **sheet,
			     uint32_t *scope_out)
{
	hlcache_child_context child;
	dom_string *style;
	nsurl *url;
	dom_exception exc;
	nserror error;
	uint32_t key;
	char urlbuf[64];

	child.charset = c->encoding;
	child.quirks = c->base.quirks;

	exc = dom_node_get_text_content(node, &style);
	if ((exc != DOM_NO_ERR) || (style == NULL)) {
		NSLOG(netsurf, INFO, "No text content");
		return NSERROR_OK;
	}

	/* A shadow tree's sheet is scoped to that tree: the id goes to the
	 * caller, which binds the sheet to that scope in the selection
	 * context, and libcss then keeps the sheet's rules inside the tree and
	 * the document's rules out of it. The text rewrite is still needed for
	 * `:host` and `::slotted()`, which name things outside the tree. */
	{
		unsigned int id = 0;

		if (html_css_shadow_scope(node, style, &id)) {
			size_t slen = 0;
			char *scoped;

			*scope_out = (uint32_t) id;

			scoped = nscss_scope_shadow_sheet(
					dom_string_data(style),
					dom_string_byte_length(style),
					&slen);

			if (scoped != NULL) {
				dom_string *repl = NULL;

				if (dom_string_create((const uint8_t *) scoped,
						slen, &repl) == DOM_NO_ERR) {
					dom_string_unref(style);
					style = repl;
				}
				free(scoped);
			}
		} else {
			/* TEMPORARY (reddit "..." popup, 2026-09-10): a
			 * <style> that is in a shadow tree by the flat-tree
			 * walk but got no scope here is a sheet whose rules
			 * will never reach its tree. Name it. */
			extern void nsk_log(const char *);
			static int budget = 40;

			if (budget > 0 && html_shadow_connected(node) &&
			    !html_css_node_in_document(node)) {
				char b[200];
				dom_node *par = NULL;
				dom_string *pn = NULL;

				budget--;
				if (dom_node_get_parent_node(node, &par) ==
						DOM_NO_ERR && par != NULL) {
					(void) dom_node_get_node_name(par, &pn);
					dom_node_unref(par);
				}
				snprintf(b, sizeof(b),
					 "SHADOWSCOPE miss parent=%.24s "
					 "len=%u head=[%.60s]\n",
					 pn != NULL ? dom_string_data(pn) : "?",
					 (unsigned) dom_string_byte_length(style),
					 dom_string_data(style));
				if (pn != NULL)
					dom_string_unref(pn);
				nsk_log(b);
			}
		}
	}

	error = html_css_fetcher_add_item(style, c->base_url, &key);
	if (error != NSERROR_OK) {
		dom_string_unref(style);
		return error;
	}

	dom_string_unref(style);

	/* PRIu32 expands to MS-style "I32u" with this toolchain, which the
	   runtime printf does not understand: the key was never printed, the
	   URL was literally "x-ns-css:I32u" and strtoul() in the fetcher's
	   setup parsed it as key 0 -- so only the very first inline sheet of
	   the session ever worked; every later one (e.g. revisiting the home
	   page) failed with BAD_URL and the page lost its styles. */
	snprintf(urlbuf, sizeof(urlbuf), "x-ns-css:%u", (unsigned int)key);

	error = nsurl_create(urlbuf, &url);
	if (error != NSERROR_OK) {
		if (nsk_log_enabled) { extern void nsk_log(const char *); char b[96];
		  sprintf(b, "CSSURL err=%d buf=%.40s\n", (int)error, urlbuf);
		  nsk_log(b); }
		return error;
	}

	error = hlcache_handle_retrieve(url, 0,
			content_get_url(&c->base), NULL,
			html_convert_css_callback, c, &child, CONTENT_CSS,
			sheet);
	if (error != NSERROR_OK) {
		if (nsk_log_enabled) { extern void nsk_log(const char *); char b[96];
		  sprintf(b, "CSSRETR err=%d buf=%.40s\n", (int)error, urlbuf);
		  nsk_log(b); }
		nsurl_unref(url);
		return error;
	}

	nsurl_unref(url);

	c->base.active++;
	NSLOG(netsurf, INFO, "%d fetches active", c->base.active);

	return NSERROR_OK;
}


/**
 * Pay a slot's script-stylesheet charge back (see html.h script_counted).
 * Safe on any slot, any number of times: only a slot still holding the
 * charge pays.
 */
static void html_css_release_script_slot(html_content *c,
		struct html_stylesheet *s)
{
	if (s->script_counted) {
		s->script_counted = false;
		if (c->script_stylesheet_count > 0)
			c->script_stylesheet_count--;
	}
}

/**
 * Process an inline stylesheet in the document.
 *
 * \param  c      content structure
 * \param  style  xml node of style element
 * \return  true on success, false if an error occurred
 */
static struct html_stylesheet *
html_create_style_element(html_content *c, dom_node *style)
{
	dom_string *val;
	dom_exception exc;
	struct html_stylesheet *stylesheets;
	bool in_shadow = html_css_shadow_host(style, NULL);

	/* A DETACHED <style> styles nothing and gets no slot. Lit fills the
	 * element in before inserting it (`style.textContent = css` and only
	 * then `renderRoot.appendChild(style)`), and the textContent mutation
	 * reaches here with the node still parentless -- one slot per
	 * component instance, charged to the script budget as a document
	 * sheet, since a parentless node walks to no shadow root either. On
	 * microsoft.com ~250 of those burned the whole budget before
	 * WcpConsent appended its banner styles to <head>, which were then
	 * the ones dropped: the consent bar rendered as bare text with no
	 * overlay. The insertion that always follows creates the slot with
	 * the right scope (see the DOM_HTML_ELEMENT_TYPE_STYLE cases in
	 * dom_event.c). */
	{
		dom_node *par = NULL;

		if (dom_node_get_parent_node(style, &par) != DOM_NO_ERR ||
				par == NULL) {
			/* Budgeted: this is the NORMAL path for every Lit
			 * component that fills its <style> before inserting
			 * it, so a page with a component per card writes one
			 * line per instance -- 1996 of them across the
			 * 2026-09-04 sweep, 295 from microsoft.com alone, all
			 * saying the same thing. A few plus a running count
			 * carries the same information. */
			extern void nsk_log(const char *);
			static unsigned int detached;
			char b[64];

			detached++;
			if (detached <= 4 || (detached % 250) == 0) {
				snprintf(b, sizeof b,
					 "STYLEDETACHED no slot (n=%u)\n",
					 detached);
				nsk_log(b);
			}
			return NULL;
		}
		dom_node_unref(par);
	}

	/* Insurance against a CSS-in-JS runtime that appends a <style> element
	 * per rule. Each one costs a fetch, a content object and an entry in
	 * the select context, so the cascade goes quadratic and the page stops
	 * converging -- bbc.com/sport reached 533 of them and never finished
	 * loading. The cure is CSSStyleSheet.insertRule (see
	 * quickjs/CSSStyleSheet.bnd), which keeps such a runtime on one
	 * element; this only stops the failure mode from being unbounded if
	 * some other library still takes the append path.
	 *
	 * The limit is per SOURCE, because "no real document has this many" is
	 * not true of markup: nike.com/gr serves 253 <style> blocks, one
	 * emotion component each, and a flat 256 -- which the four UA sheets
	 * and the page's <link>s also come out of -- dropped the last handful.
	 * The cookie modal's was among them, so the modal rendered with no
	 * styles at all, in flow, off the top of a document its own
	 * scroll-lock had already frozen at viewport height. A script
	 * appending sheets after the parse is the actual pathology, and that
	 * is what stays on the tight bound.
	 *
	 * A <style> inside a SHADOW ROOT is exempt from the script bound
	 * (never from the hard one): a Lit page with no adoptedStyleSheets
	 * support renders one per component INSTANCE, byte-identical per
	 * class, and the duplicate pass folds them at context build
	 * (microsoft.com: 272 sheets, 77 live). They are bounded by the
	 * instance count, not by a runaway loop -- and counting them here
	 * spent the whole script budget before WcpConsent's cookie banner
	 * appended its two document-level styles, which were then dropped:
	 * the banner rendered unstyled, in flow, with no overlay dimming. */
	if (c->stylesheet_count >= HTML_MAX_STYLESHEETS ||
	    (c->parse_completed && in_shadow == false &&
	     c->script_stylesheet_count >= HTML_MAX_SCRIPT_STYLESHEETS)) {
		{ extern void nsk_log(const char *); char b[160];
		  dom_node *par = NULL;
		  dom_string *pn = NULL;
		  if (dom_node_get_parent_node(style, &par) == DOM_NO_ERR &&
		      par != NULL) {
			(void) dom_node_get_node_name(par, &pn);
			dom_node_unref(par);
		  }
		  sprintf(b, "STYLECAP count=%u script=%u shadow=%d "
		    "parent=%.32s dropped\n",
		    c->stylesheet_count, c->script_stylesheet_count,
		    (int) in_shadow,
		    pn != NULL ? dom_string_data(pn) : "?");
		  if (pn != NULL)
			dom_string_unref(pn);
		  nsk_log(b); }
		NSLOG(netsurf, WARNING,
		      "Too many stylesheets (%u, %u from script), "
		      "dropping further ones",
		      c->stylesheet_count, c->script_stylesheet_count);
		return NULL;
	}

	/* A <style> outside the HTML namespace -- one the parser put inside an
	 * inline <svg> -- USED to be dropped here, on the grounds that such a
	 * sheet is scoped to its foreign subtree. It is not: an SVG <style> in
	 * an HTML document contributes to that document's style sheets, and
	 * pages rely on it. webkit.org collapses the <svg> that carries its
	 * `invertLightness` filter with exactly one such rule
	 * (`svg{display:block;width:0;height:0}`); dropped, that filter-only
	 * <svg> kept the CSS default object size and stood as a 150px empty
	 * band above the site header.
	 *
	 * What the drop was really protecting against was a failing inline
	 * sheet taking the page with it -- html_css_process_modified_style()
	 * broadcast CONTENT_MSG_ERROR, which navigated the window to
	 * about:query/fetcherror (phpBB board pages came up as an empty error
	 * page). That is handled where it belongs now: a sheet that fails to
	 * load is marked unused and the page renders without it. */

	/* Ignore <style> elements inside a plain <template>. Template contents
	 * are inert, so the sheet belongs to whatever a script later builds
	 * from the fragment, not to the document -- but libdom has no template
	 * support, so they arrive here as ordinary document nodes.
	 *
	 * A DECLARATIVE SHADOW ROOT's template is different: its sheet is live,
	 * it just belongs to the shadow tree rather than the document. Those
	 * are kept, and html_stylesheet_from_domnode() scopes them to their
	 * host before libcss sees them. Taken unscoped they wreck the page:
	 * www.redhat.com ships one per `<rh-cta>`, written against a shadow
	 * root (`:host`, `::slotted()`, `#container`). */
	if (html_css_shadow_host(style, NULL) == false) {
		dom_node *anc = NULL;
		bool in_template = false;

		/* css_parent_or_template(), not dom_node_get_parent_node():
		 * a template's children live in its content fragment now, and
		 * a fragment has no parent -- so a plain climb dead-ended one
		 * step above the <style> and never saw the TEMPLATE at all.
		 * Every sheet inside an inert template leaked into the
		 * document; jscheck.html's `p { font-size: 60px }` restyled
		 * the page around it. */
		anc = css_parent_or_template(style);
		while (anc != NULL) {
			dom_node *next = NULL;
			dom_string *nname = NULL;

			if (dom_node_get_node_name(anc, &nname) == DOM_NO_ERR &&
					nname != NULL) {
				in_template = strcmp(dom_string_data(nname),
						"TEMPLATE") == 0;
				dom_string_unref(nname);
			}
			if (in_template) {
				dom_node_unref(anc);
				break;
			}

			next = css_parent_or_template(anc);
			dom_node_unref(anc);
			anc = next;
		}

		if (in_template)
			return NULL;
	}

	/* type='text/css', or not present (invalid but common) */
	exc = dom_element_get_attribute(style, corestring_dom_type, &val);
	if (exc == DOM_NO_ERR && val != NULL) {
		if (!dom_string_caseless_lwc_isequal(val,
				corestring_lwc_text_css)) {
			dom_string_unref(val);
			return NULL;
		}
		dom_string_unref(val);
	}

	/* media contains 'screen' or 'all' or not present */
	exc = dom_element_get_attribute(style, corestring_dom_media, &val);
	if (exc == DOM_NO_ERR && val != NULL) {
		if (strcasestr(dom_string_data(val), "screen") == NULL &&
				strcasestr(dom_string_data(val),
						"all") == NULL) {
			dom_string_unref(val);
			return NULL;
		}
		dom_string_unref(val);
	}

	/* Extend array */
	stylesheets = realloc(c->stylesheets,
			      sizeof(struct html_stylesheet) *
			      (c->stylesheet_count + 1));
	if (stylesheets == NULL) {

		content_broadcast_error(&c->base, NSERROR_NOMEM, NULL);
		return false;

	}
	c->stylesheets = stylesheets;

	/* realloc leaves a grown slot holding whatever the heap had there,
	 * so the slot is zeroed BEFORE anything reads it -- naming the
	 * fields one by one meant every field added later started life as
	 * heap litter. Two of them already had:
	 *
	 *  - kos_last_in_ctx is dereferenced as a css_stylesheet by the
	 *    late-sheet delta scan; an uninitialised slot page-faulted on
	 *    apple.com with EAX = 0x696b7061 -- "apki", leftover text.
	 *  - kos_spin_tried decides whether the synchronous flush in
	 *    html_css_flush_pending_styles() may crank this sheet to
	 *    completion. Garbage-true means it never cranks, the inline
	 *    <style> a script just wrote is still in flight when the
	 *    selection context is rebuilt (SELCTX skip-inflight), and the
	 *    getComputedStyle() that asked is answered without it. That is
	 *    Acid3 33-43: each selectorTest writes a rule and reads back
	 *    z-index in the same tick, so it fails for whatever the heap
	 *    happened to hold -- 10 of the 11 in one run, none in the next.
	 *    (kos_prev_len/kos_prev_fnv, the append-safe verdict, were
	 *    reading the same litter.)
	 */
	memset(&c->stylesheets[c->stylesheet_count], 0,
	       sizeof(struct html_stylesheet));

	c->stylesheets[c->stylesheet_count].node = dom_node_ref(style);
	c->stylesheets[c->stylesheet_count].sheet = NULL;
	c->stylesheets[c->stylesheet_count].modified = false;
	c->stylesheets[c->stylesheet_count].unused = false;
	c->stylesheets[c->stylesheet_count].retried = false;
	c->stylesheets[c->stylesheet_count].load_event_fired = false;
	c->stylesheets[c->stylesheet_count].cp_collected = false;
	c->stylesheets[c->stylesheet_count].resolved = NULL;
	c->stylesheets[c->stylesheet_count].kos_last_in_ctx = NULL;
	c->stylesheets[c->stylesheet_count].scope = 0;
	c->stylesheets[c->stylesheet_count].script_counted =
			(c->parse_completed && in_shadow == false);
	c->stylesheet_count++;
	if (c->stylesheets[c->stylesheet_count - 1].script_counted)
		c->script_stylesheet_count++;
	c->kos_sheet_generation++;

	return c->stylesheets + (c->stylesheet_count - 1);
}


static void sheet_cache_release(css_stylesheet *sheet);
static void html_css_retire_sheet(html_content *c, css_stylesheet *sheet);
static void html_css_retire_handle(html_content *c, hlcache_handle *h);
static void html_css_note_sheets_appended(html_content *c);

/* ---- append-only sheet edits --------------------------------------------
 *
 * A CSS-in-JS runtime (styled-components, emotion) grows ONE inline <style>
 * by appending a rule per newly mounted component, through insertRule. Every
 * such append used to force the full pipeline a sheet change implies: select
 * context rebuild, style cache flush, FULL document re-box (~2s and 35k
 * selects on bbc.com) -- per mount wave. But an appended rule whose every
 * selector is led by a CLASS (or by styled-components' own `data-styled`
 * bookkeeping element, which matches nothing) can only restyle elements
 * CARRYING those classes -- and a class minted for a component being mounted
 * right now sits on elements the mutation notes already cover. For exactly
 * that shape the re-box may stay incremental and the style cache may live.
 *
 * Everything else -- removals, editing in place, @font-face, sheets with a
 * shadow scope, external sheets arriving -- keeps the full pipeline.
 */

static uint32_t html_css_fnv1a(const uint8_t *p, size_t n)
{
	uint32_t h = 0x811c9dc5u;

	while (n--) {
		h ^= *p++;
		h *= 0x01000193u;
	}
	return h;
}

static const char *css_skip_space_comments(const char *p, const char *end)
{
	while (p < end) {
		if ((unsigned char) *p <= ' ') {
			p++;
		} else if (p + 1 < end && p[0] == '/' && p[1] == '*') {
			p += 2;
			while (p + 1 < end && !(p[0] == '*' && p[1] == '/'))
				p++;
			p = (p + 1 < end) ? p + 2 : end;
		} else {
			break;
		}
	}
	return p;
}

/* Past the matching '}' of the block whose '{' \a p points at. Strings and
 * nested blocks respected; NULL when the block never closes (truncated
 * slice: not append-safe). */
static const char *css_skip_block(const char *p, const char *end)
{
	int depth = 0;
	char q = 0;

	for (; p < end; p++) {
		char ch = *p;

		if (q != 0) {
			if (ch == '\\' && p + 1 < end)
				p++;
			else if (ch == q)
				q = 0;
		} else if (ch == '"' || ch == '\'') {
			q = ch;
		} else if (ch == '{') {
			depth++;
		} else if (ch == '}') {
			if (--depth == 0)
				return p + 1;
		}
	}
	return NULL;
}

/* Every comma-separated selector in [p, end) starts with a class (or the
 * `data-styled` bookkeeping tag). Commas inside :is(...)/[...] belong to the
 * selector they sit in. */
/* Does this selector carry a per-component scoping attribute?
 *
 * Angular's emulated encapsulation rewrites every rule of a component's
 * stylesheet to carry [_ngcontent-<hash>] (or [_nghost-<hash>] for :host),
 * and Vue's scoped styles do the same with [data-v-<hash>]. Such an attribute
 * is generated per component and appears ONLY on the nodes that component
 * just mounted -- exactly the property the append-safe test wants, and a
 * stronger one than "starts with a class": the hash is unique to the sheet
 * that arrived with those nodes.
 *
 * Without this a component sheet whose author wrote :host or a bare tag
 * selector failed the class-led test and forced a FULL re-box -- on
 * rozetka.com.ua, every one of the 44 component stylesheets that arrive
 * while scrolling.
 */
static bool css_prelude_scope_attr(const char *p, const char *end)
{
	static const char *const pfx[] = { "_ngcontent-", "_nghost-", "data-v-" };
	size_t i;

	for (; p < end; p++) {
		if (*p != '[')
			continue;
		for (i = 0; i < sizeof(pfx) / sizeof(pfx[0]); i++) {
			size_t n = strlen(pfx[i]);

			if ((size_t) (end - p - 1) >= n &&
			    strncmp(p + 1, pfx[i], n) == 0)
				return true;
		}
	}

	return false;
}

static bool css_prelude_class_led(const char *p, const char *end)
{
	while (p < end) {
		int depth = 0;
		char q = 0;
		bool subject_has_class = false;
		bool led = false;
		bool gap = false;

		p = css_skip_space_comments(p, end);
		if (p >= end)
			break;

		if (*p == '.' ||
		    (end - p >= 11 && strncmp(p, "data-styled", 11) == 0) ||
		    css_prelude_scope_attr(p, end)) {
			/* Led by a class or a per-component scoping attribute:
			 * the shape this test was written for. `.a b` stays
			 * safe on this account -- everything under a freshly
			 * classed element is as new as the element. */
			led = true;
		}

		/* Otherwise what matters is the SUBJECT -- the rightmost
		 * compound -- since that is the element the rule lands on.
		 * `[data-dark-mode] .css-xx6wyh{}` is emotion's theme scoping
		 * on nytimes.com: it can only ever match an element carrying
		 * the class, exactly like `.css-xx6wyh{}` can, yet reading
		 * the first compound called it unsafe and bought a full
		 * document re-box for every mount wave (APPENDSAFE why=rule,
		 * 2026-09-07). Walk to the next top-level comma tracking
		 * where the last compound began, then look for a class in it
		 * at nesting depth 0 -- a `.` inside `[href$=".pdf"]` or
		 * `:not(.x)` does not count. */
		for (; p < end; p++) {
			char ch = *p;

			if (q != 0) {
				if (ch == '\\' && p + 1 < end)
					p++;
				else if (ch == q)
					q = 0;
				continue;
			}
			if (ch == '"' || ch == '\'') {
				q = ch;
				gap = false;
			} else if (ch == '(' || ch == '[') {
				depth++;
				gap = false;
			} else if (ch == ')' || ch == ']') {
				depth--;
				gap = false;
			} else if (ch == ',' && depth == 0) {
				p++;
				break;
			} else if (depth == 0 && (ch == ' ' || ch == '\t' ||
					ch == '\n' || ch == '\r' ||
					ch == '>' || ch == '+' || ch == '~')) {
				/* A combinator: the subject starts after it.
				 * Trailing space before `{` is not one. */
				gap = true;
			} else {
				if (gap) {
					subject_has_class = false;
					gap = false;
				}
				if (depth == 0 && ch == '.')
					subject_has_class = true;
			}
		}

		if (!led && !subject_has_class)
			return false;
	}
	return true;
}

/* Where the last css_slice_append_safe() verdict of false was decided: the
 * start of the rule it could not absorb, for the APPENDSAFE trace. */
static const char *nsk_slice_bad;

/* Is the appended slice [p, end) made of rules the incremental re-box can
 * absorb? Class-led style rules, plus @media/@supports/@container wrapping
 * such rules, plus @keyframes (matches nothing by itself). */
static bool css_slice_append_safe(const char *p, const char *end)
{
	while ((p = css_skip_space_comments(p, end)) < end) {
		const char *brace;
		const char *close;

		if (*p == '@') {
			const char *name = p + 1;
			size_t nlen = 0;

			while (name + nlen < end &&
			       (isalnum((unsigned char) name[nlen]) ||
				name[nlen] == '-'))
				nlen++;

			brace = memchr(p, '{', end - p);
			if (brace == NULL) {
				nsk_slice_bad = p;
				return false;
			}
			close = css_skip_block(brace, end);
			if (close == NULL) {
				nsk_slice_bad = p;
				return false;
			}

			if ((nlen == 5 && strncasecmp(name, "media", 5) == 0) ||
			    (nlen == 8 && strncasecmp(name, "supports", 8) == 0) ||
			    (nlen == 9 && strncasecmp(name, "container", 9) == 0)) {
				if (!css_slice_append_safe(brace + 1,
							   close - 1))
					return false;
			} else if ((nlen == 9 &&
				    strncasecmp(name, "keyframes", 9) == 0) ||
				   (nlen == 17 && strncasecmp(name,
					"-webkit-keyframes", 17) == 0)) {
				/* fine as-is */
			} else {
				nsk_slice_bad = p;
				return false;	/* font-face, import, ... */
			}
			p = close;
		} else {
			brace = memchr(p, '{', end - p);
			if (brace == NULL) {
				nsk_slice_bad = p;
				return false;
			}
			if (!css_prelude_class_led(p, brace)) {
				nsk_slice_bad = p;
				return false;
			}
			close = css_skip_block(brace, end);
			if (close == NULL) {
				nsk_slice_bad = p;
				return false;
			}
			p = close;
		}
	}
	return true;
}

/* Verdict for one modified inline sheet, and the rolling length/hash update.
 * Called with the slot's CURRENT text before it is recompiled. */
static bool
html_css_slot_change_append_safe(struct html_stylesheet *s,
				 const char *data, size_t len)
{
	size_t plen = s->kos_prev_len;
	uint32_t pfnv = s->kos_prev_fnv;
	bool safe = false;

	const char *why = "ok";

	nsk_slice_bad = NULL;
	if (s->scope != 0)
		why = "scoped";
	else if (plen == 0)
		why = "no-previous";
	else if (len <= plen)
		why = "shrank";
	else if (html_css_fnv1a((const uint8_t *) data, plen) != pfnv)
		why = "prefix-changed";
	else if (!css_slice_append_safe(data + plen, data + len))
		why = "rule";
	else
		safe = true;

	/* Which of the five it was decides between a splice and a full
	 * re-box of the document, and the log said neither: nytimes.com's
	 * emotion slot was rewritten seven times a load, each judged unsafe
	 * -- `CSSLATE wide scoped=0 doc=1:76` -- at 6-10 s per verdict
	 * (2026-09-07). The rule that failed the slice is quoted. */
	if (nsk_log_enabled) { extern void nsk_log(const char *);
		static int budget = 60;

		if (budget > 0) {
			char b[160];
			int n;

			budget--;
			n = snprintf(b, sizeof(b),
				 "APPENDSAFE safe=%d why=%s plen=%u len=%u",
				 (int) safe, why, (unsigned) plen,
				 (unsigned) len);
			if (n < 0)
				n = 0;
			if ((size_t) n > sizeof(b) - 3)
				n = sizeof(b) - 3;
			if (nsk_slice_bad != NULL &&
			    (size_t) n < sizeof(b) - 4) {
				size_t room = sizeof(b) - 3 - n;
				size_t l = (size_t) (data + len - nsk_slice_bad);

				if (l > 48)
					l = 48;
				if (l > room)
					l = room;
				b[n++] = ' ';
				memcpy(b + n, nsk_slice_bad, l);
				n += l;
			}
			b[n++] = '\n';
			b[n] = '\0';
			nsk_log(b);
		}
	}

	s->kos_prev_len = len;
	s->kos_prev_fnv = html_css_fnv1a((const uint8_t *) data, len);

	return safe;
}

/* A stylesheet that has just finished loading: can the incremental re-box
 * absorb it, or must the whole document be rebuilt?
 *
 * html_css_slot_change_append_safe() asks this of text that GREW; a sheet
 * arriving for the FIRST time has no previous text, so it was always judged
 * unsafe. That is the common case on a component-framework page: mounting a
 * component appends its <style>, the pseudo-fetcher completes it, and the
 * unsafe verdict turned every mount into a full rebuild -- 800ms to 2.5s
 * each on rozetka.com.ua, against 10-60ms for a splice.
 *
 * The reasoning is the same either way: rules that can only match elements
 * carrying a class or a per-component scoping attribute can only affect nodes
 * the framework just inserted, and those insertions are already in the
 * mutation notes the splice works from.
 *
 * Inline <style> only. A <link> slot has empty text content, which would read
 * as a vacuously safe empty slice -- and an external sheet is precisely the
 * case that can restyle anything.
 */
static bool html_css_new_sheet_append_safe(struct html_stylesheet *s)
{
	dom_html_element_type tag = DOM_HTML_ELEMENT_TYPE__UNKNOWN;
	dom_string *txt = NULL;
	const char *data;
	size_t len;
	bool safe;

	if (s->node == NULL || s->scope != 0 || s->unused)
		return false;
	if (dom_html_element_get_tag_type(s->node, &tag) != DOM_NO_ERR ||
	    tag != DOM_HTML_ELEMENT_TYPE_STYLE)
		return false;
	if (dom_node_get_text_content(s->node, &txt) != DOM_NO_ERR ||
	    txt == NULL)
		return false;

	data = dom_string_data(txt);
	len = dom_string_byte_length(txt);
	safe = (len > 0) && css_slice_append_safe(data, data + len);
	dom_string_unref(txt);

	return safe;
}

static bool
html_css_process_modified_style(html_content *c, struct html_stylesheet *s)
{
	hlcache_handle *sheet = NULL;
	nserror error;
	bool append_safe = false;

	/* Append-only verdict against the text the slot was last compiled
	 * from, BEFORE the recompile below moves the stored length/hash. */
	if (s->node != NULL) {
		dom_string *txt = NULL;

		if (dom_node_get_text_content(s->node, &txt) == DOM_NO_ERR &&
		    txt != NULL) {
			append_safe = html_css_slot_change_append_safe(s,
					dom_string_data(txt),
					dom_string_byte_length(txt));
			dom_string_unref(txt);
		}
	}

	error = html_stylesheet_from_domnode(c, s->node, &sheet, &s->scope);
	if (error != NSERROR_OK) {
		/* A failing inline stylesheet must not fail the whole page:
		 * broadcasting CONTENT_MSG_ERROR from here made
		 * browser_window navigate the window to about:query/fetcherror
		 * (page replaced by an empty error page), and the 1s retry
		 * loop kept this sheet 'modified' forever, so
		 * html_can_begin_conversion never allowed the real page to
		 * convert. Drop the sheet and render without it instead. */
		if (nsk_log_enabled) { extern void nsk_log(const char *); char b[64];
		  sprintf(b, "STYLEFAIL err=%d\n", (int)error); nsk_log(b); }
		NSLOG(netsurf, INFO, "Failed to update sheet");
		s->modified = false;
		s->unused = true;
		html_css_release_script_slot(c, s);
		return true;
	}

	if (sheet != NULL) {
		NSLOG(netsurf, INFO, "Updating sheet %p with %p", s->sheet,
		      sheet);

		if (nsk_log_enabled) { extern void nsk_log(const char *); char b[96];
		  sprintf(b, "STYLEMOD old=%p new=%p resolved=%d ctx=%d\n",
			(void *) s->sheet, (void *) sheet,
			s->resolved != NULL, c->select_ctx != NULL);
		  nsk_log(b); }

		if (s->sheet != NULL) {
			switch (content_get_status(s->sheet)) {
			case CONTENT_STATUS_DONE:
				break;
			default:
				hlcache_handle_abort(s->sheet);
				c->base.active--;
				NSLOG(netsurf, INFO, "%d fetches active",
				      c->base.active);
			}
			/* Releasing here can destroy the CSS content, and
			 * with it the css_stylesheet the live selection
			 * context is holding by bare pointer -- for a slot
			 * with no var() rebuild (resolved == NULL) it is the
			 * content's own sheet that went into the context.
			 * Park the handle alongside the retired rebuilds. */
			html_css_retire_handle(c, s->sheet);
		}
		s->sheet = sheet;

		/* The "already cranked and it did not finish" verdict belongs
		 * to the sheet it was made about, not to the slot: this is a
		 * different fetch, and an inline x-ns-css one completes on a
		 * crank or two whatever the previous occupant was waiting on.
		 * Without this a single slow first edit latched the slot, and
		 * every later edit of that same <style> was answered by
		 * getComputedStyle() from a context the edit had not reached
		 * -- which is most of what a selectorTest does. */
		s->kos_spin_tried = false;

		/* New source in the same slot: its definitions have to be
		 * collected again. The old ones stay in the document-wide map
		 * -- same as before this was incremental, since the map is
		 * only cleared per document. */
		s->cp_collected = false;

		/* And the source fingerprint describes the old bytes. The
		 * (handle, pointer, length) check in html_css_slot_fp() would
		 * catch this on its own; clearing it here means the freed
		 * handle's address is never compared against a new one that
		 * the allocator happened to put in the same place. */
		s->kos_fp_handle = NULL;
		s->kos_fp_src = NULL;
		s->kos_fp_len = 0;
		s->kos_fp_flags = 0;

		/* The slot's compiled rebuild was made from the OLD source;
		 * without this the next selection-context build keeps
		 * selecting against it. */
		if (s->resolved != NULL) {
			html_css_retire_sheet(c, s->resolved);
			s->resolved = NULL;
		}

		/* Same slot, different sheet: nothing the count can see, and
		 * the sheet the provisional context is holding has just been
		 * retired underneath it. An append-safe edit still needs the
		 * context rebuilt -- it just must not mark the change unsafe,
		 * which is what decides between the incremental and the full
		 * re-box in html_css_late_sheet_cb(). */
		if (append_safe == false)
			c->kos_sheet_unsafe_change = true;
		html_css_note_sheets_appended(c);
	}

	s->modified = false;

	return true;
}


/**
 * process a stylesheet that has been modified.
 */
static void html_css_process_modified_styles(void *pw)
{
	html_content *c = pw;
	struct html_stylesheet *s;
	unsigned int i;
	bool all_done = true;

	for (i = 0, s = c->stylesheets; i != c->stylesheet_count; i++, s++) {
		if (c->stylesheets[i].modified) {
			all_done &= html_css_process_modified_style(c, s);
		}
	}

	/* If we failed to process any sheet, schedule a retry */
	if (all_done == false) {
		guit->misc->schedule(1000, html_css_process_modified_styles, c);
	}
}


/* exported function documented in html/css.h
 *
 * Bring the author sheets and the selection context up to date NOW.
 *
 * The inline-style pipeline is asynchronous: a <style> edit marks the slot
 * modified, a 0ms timer recompiles it through the x-ns-css fetcher, and a
 * 20ms timer swaps in a fresh selection context. getComputedStyle() is
 * specified to see the edit immediately, so this drives the same steps
 * synchronously: recompile dirty slots, crank the fetchers until no author
 * sheet is mid-flight (bounded -- a stalled NETWORK sheet must not wedge
 * the caller), then rebuild the context if a rebuild was pending. Only the
 * fetchers are pumped, never the general scheduler, so page timers cannot
 * re-enter the script that asked. */
/* Where flush_pending_styles spends its cycles, for GCSPROF's pend split
 * (TEMPORARY, same hunt). */
uint64_t nsk_pend_mod_cy, nsk_pend_spin_cy, nsk_pend_late_cy;
static inline uint64_t nsk_pend_tsc(void)
{
	unsigned lo, hi;

	__asm__ volatile ("rdtsc" : "=a" (lo), "=d" (hi));
	return ((uint64_t) hi << 32) | lo;
}

/* Does the attribute value name a colour scheme? 2 = dark, 1 = light, 0 =
 * neither ("auto", "system", a class that merely contains the word). */
static int html_css_scheme_word(const char *s, size_t n)
{
	if (n == 4 && strncasecmp(s, "dark", 4) == 0)
		return 2;
	if (n == 5 && strncasecmp(s, "light", 5) == 0)
		return 1;
	return 0;
}

/* Scheme declared by one element: a theme attribute whose value is a scheme
 * word, else a class token that is one. */
static int html_css_element_scheme(dom_element *el)
{
	/* The attributes the common theming schemes flip on <html>: MUI's
	 * CssVarsProvider, Joy UI, Bootstrap 5.3, Docusaurus/Astro/Next
	 * themes, Pico, GitHub's Primer. Value "dark"/"light" only. */
	static const char *const names[] = {
		"data-mui-color-scheme", "data-joy-color-scheme",
		"data-theme", "data-bs-theme", "data-color-scheme",
		"data-color-mode", "data-mode", "data-scheme",
		"color-scheme", "theme",
	};
	static const char *const classes[] = {
		"dark", "light", "theme-dark", "theme-light",
		"dark-mode", "light-mode", "dark-theme", "light-theme",
		"mode-dark", "mode-light",
	};
	dom_string *val = NULL;
	size_t i;
	int scheme = 0;

	for (i = 0; i < sizeof(names) / sizeof(names[0]) && scheme == 0;
			i++) {
		dom_string *an = NULL;

		if (dom_string_create_interned((const uint8_t *) names[i],
				strlen(names[i]), &an) != DOM_NO_ERR)
			continue;
		if (dom_element_get_attribute(el, an, &val) == DOM_NO_ERR &&
				val != NULL) {
			scheme = html_css_scheme_word(dom_string_data(val),
					dom_string_byte_length(val));
			dom_string_unref(val);
			val = NULL;
		}
		dom_string_unref(an);
	}

	if (scheme == 0 &&
	    dom_element_get_attribute(el, corestring_dom_class, &val) ==
			DOM_NO_ERR && val != NULL) {
		const char *s = dom_string_data(val);
		size_t n = dom_string_byte_length(val), p = 0;

		while (p < n && scheme == 0) {
			size_t q;

			while (p < n && isspace((unsigned char) s[p]))
				p++;
			q = p;
			while (q < n && !isspace((unsigned char) s[q]))
				q++;
			for (i = 0; i < sizeof(classes) / sizeof(classes[0]);
					i++) {
				size_t cl = strlen(classes[i]);

				if (q - p == cl &&
				    strncasecmp(s + p, classes[i], cl) == 0) {
					scheme = strstr(classes[i],
							"dark") ? 2 : 1;
					break;
				}
			}
			p = q;
		}
		dom_string_unref(val);
	}

	return scheme;
}

/* The colour scheme the document declares: on <html> first, then <body>.
 * 0 = none declared. */
static int html_css_document_scheme(html_content *c)
{
	dom_element *root = NULL;
	dom_html_element *body = NULL;
	int scheme = 0;

	if (c->document == NULL)
		return 0;

	if (dom_document_get_document_element(c->document, &root) ==
			DOM_NO_ERR && root != NULL) {
		scheme = html_css_element_scheme(root);
		dom_node_unref(root);
	}
	if (scheme == 0 &&
	    dom_html_document_get_body((dom_html_document *) c->document,
			&body) == DOM_NO_ERR && body != NULL) {
		scheme = html_css_element_scheme((dom_element *) body);
		dom_node_unref(body);
	}

	return scheme;
}

/* Copy an element's class attribute to a malloc'd string, NULL if none. */
static char *html_css_class_dup(dom_element *el)
{
	dom_string *val = NULL;
	char *out = NULL;

	if (dom_element_get_attribute(el, corestring_dom_class, &val) ==
			DOM_NO_ERR && val != NULL) {
		size_t n = dom_string_byte_length(val);

		out = malloc(n + 1);
		if (out != NULL) {
			memcpy(out, dom_string_data(val), n);
			out[n] = '\0';
		}
		dom_string_unref(val);
	}
	return out;
}

/* Hand the <html> and <body> class lists to the custom-property collector
 * (see nscss_customprops_set_root_classes). True when that flips a verdict
 * the map was collected under, and it must be rebuilt. */
static bool html_css_push_root_classes(html_content *c)
{
	dom_element *root = NULL;
	dom_html_element *body = NULL;
	char *hc = NULL, *bc = NULL;
	bool changed;

	if (c->document == NULL)
		return false;

	if (dom_document_get_document_element(c->document, &root) ==
			DOM_NO_ERR && root != NULL) {
		hc = html_css_class_dup(root);
		dom_node_unref(root);
	}
	if (dom_html_document_get_body((dom_html_document *) c->document,
			&body) == DOM_NO_ERR && body != NULL) {
		bc = html_css_class_dup((dom_element *) body);
		dom_node_unref(body);
	}

	changed = nscss_customprops_set_root_classes(hc != NULL ? hc : "",
			bc != NULL ? bc : "");
	free(hc);
	free(bc);
	return changed;
}

/* How long a re-box defers to an inline sheet that is still in flight.
 * Generous against the pipeline it waits for (a 0ms recompile timer, one
 * fetcher poll, one llcache catch-up, a 20ms context swap), short against
 * the stale frame it costs while waiting. */
#define KOS_INLINE_INFLIGHT_VETO_MS 500

/* exported interface documented in html/css.h */
bool html_css_inline_sheet_inflight(html_content *c)
{
	unsigned int i;
	uint64_t now = 0;

	if (c == NULL || c->stylesheets == NULL)
		return false;

	/* Only a FULL re-box is worth holding back: that is the rebuild
	 * that selects every element against the sheet set, and the one a
	 * sheet arriving a beat later repeats in full. An incremental
	 * splice costs tens of ms and is scoped to the mutated subtree, so
	 * deferring it buys nothing and costs a stale frame -- speedtest's
	 * emotion stream keeps its sheet "modified" behind 4-5 s JS tasks,
	 * and the first cut of this veto held every incremental paint for
	 * the whole 500 ms bound each time. kos_inc_all is the mutation
	 * side's verdict; kos_sheet_unsafe_change the sheet side's, set by
	 * the recompile and consumed by the late-sheet rebuild. */
	if (!c->kos_inc_all && !c->kos_sheet_unsafe_change)
		return false;

	nsu_getmonotonic_ms(&now);

	for (i = STYLESHEET_START; i < c->stylesheet_count; i++) {
		struct html_stylesheet *sh = &c->stylesheets[i];
		const char *u;
		bool pending;
		uint64_t age;

		if (sh->unused || sh->sheet == NULL) {
			sh->kos_inflight_ms = 0;
			continue;
		}

		/* Edited-not-recompiled counts the same as compiling: the
		 * live selection context holds the old rules either way. */
		pending = sh->modified ||
			content_get_status(sh->sheet) != CONTENT_STATUS_DONE;
		if (!pending) {
			sh->kos_inflight_ms = 0;
			continue;
		}

		/* Local bytes only. A network <link> that a script inserted
		 * is rendered without, exactly as a browser does. */
		u = nsurl_access(hlcache_handle_get_url(sh->sheet));
		if (u == NULL || strncmp(u, "x-ns-css:", 9) != 0)
			continue;

		/* The synchronous crank already gave up on this one (its
		 * DONE waits on something no poll delivers): nothing to
		 * wait for. */
		if (sh->kos_spin_tried)
			continue;

		if (sh->kos_inflight_ms == 0)
			sh->kos_inflight_ms = now;
		age = now - sh->kos_inflight_ms;

		if (age > KOS_INLINE_INFLIGHT_VETO_MS) {
			/* Waited enough: the flush goes ahead as it always
			 * did. Logged so a slot that never settles is
			 * visible, not silent. */
			if (nsk_log_enabled) { extern void nsk_log(const char *);
			  static int budget = 40;
			  if (budget > 0) { budget--; char b[80];
				snprintf(b, sizeof(b),
					 "SHEETVETO expired i=%u age=%ums\n",
					 i, (unsigned) age);
				nsk_log(b); } }
			continue;
		}

		if (nsk_log_enabled) { extern void nsk_log(const char *); static int budget = 200;
		  if (budget > 0) { budget--; char b[96];
			snprintf(b, sizeof(b),
				 "SHEETVETO i=%u age=%ums modified=%d\n",
				 i, (unsigned) age, (int) sh->modified);
			nsk_log(b); } }
		return true;
	}

	return false;
}

/* See css.h. Owned here so the binding is an optional client: it installs
 * the hook on its first armed flush and counts its dirty models. */
unsigned int nsk_cssom_armed;
void (*nsk_cssom_sync_hook)(void);

/* Is there an author INLINE sheet whose rules the live selection context
 * does not hold yet: a CSSOM burst not folded into its text, a slot edited
 * but not recompiled, one recompiled but not DONE, or one DONE whose rebuild
 * is still on the timer? Cheap by construction -- a flag, a flag, a status
 * read per slot -- because the class path that asks runs on every React
 * commit. */
static bool html_css_local_sheet_pending(html_content *c)
{
	unsigned int i;

	if (nsk_cssom_armed > 0 || c->kos_late_sheet_pending)
		return true;

	for (i = STYLESHEET_START; i < c->stylesheet_count; i++) {
		struct html_stylesheet *sh = &c->stylesheets[i];
		const char *u;

		if (sh->unused)
			continue;
		if (sh->modified)
			return true;
		if (sh->sheet == NULL || sh->kos_spin_tried)
			continue;
		if (content_get_status(sh->sheet) == CONTENT_STATUS_DONE)
			continue;
		u = nsurl_access(hlcache_handle_get_url(sh->sheet));
		if (u != NULL && strncmp(u, "x-ns-css:", 9) == 0)
			return true;
	}

	return false;
}

/* Does CSS text name `.tok` as a class selector? A byte search with an
 * ident boundary after the match; the dot before it rules out `#tok`, `tok`
 * as a tag name and `[data-tok]`. Superset by design: a mention inside
 * `:not()` or a declaration value costs one rebuild that was coming within
 * 20 ms anyway. */
static bool css_text_names_class(const char *s, size_t n,
				 const char *tok, size_t tl)
{
	size_t i;

	if (tl == 0 || n < tl + 1)
		return false;

	for (i = 1; i + tl <= n; i++) {
		unsigned char e;

		if (s[i - 1] != '.' || s[i] != tok[0])
			continue;
		if (memcmp(s + i, tok, tl) != 0)
			continue;
		if (i + tl == n)
			return true;
		e = (unsigned char) s[i + tl];
		if (e == '-' || e == '_' || e == '\\' || e >= 0x80 ||
		    (e >= '0' && e <= '9') || (e >= 'A' && e <= 'Z') ||
		    (e >= 'a' && e <= 'z'))
			continue;
		return true;
	}

	return false;
}

/* Does a pending inline sheet -- edited, or recompiling -- name one of these
 * classes? The text is read off the <style> node, which the CSSOM fold has
 * just brought up to date. */
static bool html_css_pending_names_class(html_content *c,
					 struct lwc_string_s **classes, int n)
{
	unsigned int i;
	int k;

	for (i = STYLESHEET_START; i < c->stylesheet_count; i++) {
		struct html_stylesheet *sh = &c->stylesheets[i];
		dom_string *txt = NULL;
		bool pending;

		if (sh->unused || sh->node == NULL)
			continue;
		pending = sh->modified;
		if (!pending && sh->sheet != NULL && !sh->kos_spin_tried &&
		    content_get_status(sh->sheet) != CONTENT_STATUS_DONE) {
			const char *u = nsurl_access(
					hlcache_handle_get_url(sh->sheet));

			pending = (u != NULL &&
				   strncmp(u, "x-ns-css:", 9) == 0);
		}
		if (!pending)
			continue;
		if (dom_node_get_text_content(sh->node, &txt) != DOM_NO_ERR ||
		    txt == NULL)
			continue;
		for (k = 0; k < n; k++) {
			if (css_text_names_class(dom_string_data(txt),
					dom_string_byte_length(txt),
					lwc_string_data(classes[k]),
					lwc_string_length(classes[k]))) {
				dom_string_unref(txt);
				return true;
			}
		}
		dom_string_unref(txt);
	}

	return false;
}

/* exported function documented in html/css.h */
bool html_css_complete_local_sheets(html_content *c, const char *why,
				    struct lwc_string_s **classes, int nclasses)
{
	static bool busy;
	unsigned int armed;
	bool late, named = true;
	uint64_t t0;

	/* Not while a conversion or reflow holds the styles this would
	 * retire; the in-place restyle refuses those windows too. Nested
	 * from a fetch callback this pumps -- a script that arrives and
	 * mutates -- take the ordinary path. */
	if (busy || c == NULL || c->stylesheets == NULL ||
	    c->select_ctx == NULL || c->layout == NULL ||
	    c->box_conversion_context != NULL || c->kos_in_reconvert ||
	    c->reflowing)
		return false;
	if (!html_css_local_sheet_pending(c))
		return false;

	busy = true;
	t0 = nsk_prof_now();
	armed = nsk_cssom_armed;
	late = c->kos_late_sheet_pending;

	/* Model first, so the text the recompile reads carries the whole
	 * burst -- emotion's `insertRule(rule, cssRules.length)` leaves the
	 * LAST rule of every burst in the model only. */
	if (armed > 0 && nsk_cssom_sync_hook != NULL)
		nsk_cssom_sync_hook();

	/* A pending sheet that names none of the new classes is one this
	 * element is not waiting for: it lands through the ordinary
	 * pipeline, as it always did. A rebuild already owed is finished
	 * regardless -- it is 20 ms away and answers for every slot. */
	if (!late && nclasses > 0)
		named = html_css_pending_names_class(c, classes, nclasses);
	if (named)
		html_css_flush_pending_styles(c);
	busy = false;

	{ extern void nsk_log(const char *);
	  static int budget = 80;
	  if (budget > 0) { budget--;
		char b[160];

		snprintf(b, sizeof(b),
			 "CSSSYNC why=%s armed=%u late=%d named=%d "
			 "rebuilt=%d class=%.40s ms=%u\n",
			 why, armed, (int) late, (int) named,
			 (int) (named && !c->kos_late_sheet_pending),
			 nclasses > 0 ? lwc_string_data(classes[0]) : "-",
			 (unsigned) ((nsk_prof_now() - t0) / 1000000));
		nsk_log(b); } }

	return named;
}

void html_css_flush_pending_styles(html_content *c)
{
	bool had_modified = false;
	unsigned int i;
	int spin;
	uint64_t t0;

	if (c == NULL || c->stylesheets == NULL)
		return;

	for (i = 0; i != c->stylesheet_count; i++) {
		if (c->stylesheets[i].modified) {
			had_modified = true;
			break;
		}
	}

	if (had_modified) {
		t0 = nsk_pend_tsc();
		guit->misc->schedule(-1, html_css_process_modified_styles, c);
		html_css_process_modified_styles(c);
		nsk_pend_mod_cy += nsk_pend_tsc() - t0;
	}

	t0 = nsk_pend_tsc();

	{
		/* The synchronous completion pass exists for the sheets whose
		 * bytes are LOCAL -- an inline <style> compiled through the
		 * x-ns-css fetcher a beat ago -- so a crank or two finishes
		 * them and the cascade below selects against the edited
		 * rules. Everything else got this loop stuck cranking:
		 * network <link> sheets, and -- the case that survived every
		 * narrower gate -- an inline sheet whose DONE waits on a
		 * network @import. So each slot gets ONE bounded attempt,
		 * ever: finished means finished, and a slot that would not
		 * finish is never cranked for again (its rules apply later
		 * through the ordinary pipeline, exactly as a real browser
		 * treats a still-loading stylesheet). Google Sheets' boot
		 * reads burned 6-20s of pure busy-wait on the unbounded
		 * variants of this loop. */
		/* Two cranks was one short. A poll that completes the fetch
		 * has to be followed by a catch-up that converts it, and a
		 * redraw landing between the two spends one of them: acid3
		 * still left one `SELCTX skip-inflight` per run that way.
		 * The loop stops the moment nothing is left to crank, so the
		 * ceiling only costs anything for a sheet that was never
		 * going to finish -- and that one is marked spent below and
		 * never cranked for again. */
		for (spin = 0; spin < 4; spin++) {
			bool tryable = false;

			for (i = 0; i != c->stylesheet_count; i++) {
				struct html_stylesheet *sh =
					&c->stylesheets[i];
				const char *u;

				if (sh->unused || sh->sheet == NULL ||
				    sh->kos_spin_tried)
					continue;
				if (content_get_status(sh->sheet) ==
						CONTENT_STATUS_DONE)
					continue;
				u = nsurl_access(
					hlcache_handle_get_url(sh->sheet));
				/* Local bytes only: an inline <style> through
				 * the x-ns-css fetcher, and the UA/user sheets,
				 * which are resource: (redirected to file:) on
				 * the test image. After one navigation those
				 * three are still in flight -- revalidating
				 * through the cache -- when the next page's
				 * first inline script runs, and a provisional
				 * cascade built without default.css has every
				 * <div> at display:inline: tests/fixedrect.html
				 * measured its pre-existing 50x50 div as 0x0
				 * exactly then, and only then (2026-09-07). */
				if (u != NULL &&
				    (strncmp(u, "x-ns-css:", 9) == 0 ||
				     strncmp(u, "resource:", 9) == 0 ||
				     strncmp(u, "file:", 5) == 0)) {
					tryable = true;
					break;
				}
			}

			if (!tryable)
				break;

			/* Local fetchers only. The gate above admits nothing
			 * but x-ns-css:, resource: and file:, so the network
			 * ones cannot be what this is waiting for -- and
			 * polling them drained TLS and HTTP/2 for every open
			 * connection, up to four times per computed read. */
			fetch_sync_poll_local();
			/* The fetcher delivered bytes; the DONE notification
			 * that converts them into a stylesheet content rides
			 * the llcache user queue, which otherwise waits for
			 * the scheduler. */
			llcache_sync_catch_up();

		}

		/* Whatever is still not DONE after the attempt is not going
		 * to be finished by cranking: mark it spent. */
		for (i = 0; i != c->stylesheet_count; i++) {
			struct html_stylesheet *sh = &c->stylesheets[i];

			if (sh->unused || sh->sheet == NULL ||
			    sh->kos_spin_tried)
				continue;
			if (content_get_status(sh->sheet) !=
					CONTENT_STATUS_DONE)
				sh->kos_spin_tried = true;
		}
	}
	nsk_pend_spin_cy += nsk_pend_tsc() - t0;

	if (c->kos_late_sheet_pending && c->select_ctx != NULL) {
		t0 = nsk_pend_tsc();
		guit->misc->schedule(-1, html_css_late_sheet_cb, c);
		html_css_late_sheet_cb(c);
		nsk_pend_late_cy += nsk_pend_tsc() - t0;
	}
}


/* exported function documented in html/css.h */
void html_css_note_sheets_changed(html_content *c)
{
	if (c == NULL)
		return;

	/* Anything routed through the generic entry point is beyond what
	 * the incremental re-box can prove about: removals, disabled
	 * toggles, external sheets arriving. */
	c->kos_sheet_unsafe_change = true;
	html_css_note_sheets_appended(c);
}

static void html_css_note_sheets_appended(html_content *c)
{
	if (c == NULL)
		return;

	/* Invalidates the provisional context a computed-style read builds
	 * during parsing.  It used to be keyed on the sheet COUNT, which is
	 * blind to precisely the changes a script makes: toggling
	 * sheet.disabled, and editing a rule (the slot is recompiled in
	 * place). Both left the stale context answering -- and after a
	 * recompile the sheet it holds has been retired. */
	c->kos_sheet_generation++;

	/* And asks for the real one, when there is one, exactly as a
	 * late-arriving sheet does. */
	if (c->select_ctx != NULL) {
		c->kos_late_sheet_pending = true;
		guit->misc->schedule(20, html_css_late_sheet_cb, c);
	}
}


/* exported function documented in html/css.h */
bool html_css_sheet_loaded(html_content *c, dom_node *node)
{
	unsigned int i;

	if (c == NULL || node == NULL) {
		return false;
	}

	for (i = 0; i != c->stylesheet_count; i++) {
		struct html_stylesheet *s = &c->stylesheets[i];

		if (s->node != node || s->unused) {
			continue;
		}

		/* An inline <style> is compiled from the node's own text and
		 * is done the moment the slot exists; a <link> holds a fetch
		 * whose content is only a sheet once it reaches DONE. A slot
		 * whose sheet was dropped (an HTTP error, a refused type)
		 * has no handle at all, and stays "not loaded" -- which is
		 * what a page probing for the CSS should conclude. */
		if (s->sheet == NULL) {
			return false;
		}

		return content_get_status(s->sheet) == CONTENT_STATUS_DONE;
	}

	return false;
}


/* exported function documented in html/css.h */
bool html_css_note_sheet_removed(html_content *c, dom_node *node)
{
	unsigned int i;
	bool retired = false;

	/* Base sheets (default/adblock/user) have no node, so a node match
	 * can only ever hit an author sheet. */
	for (i = 0; i != c->stylesheet_count; i++) {
		struct html_stylesheet *s = &c->stylesheets[i];

		/* Several slots can name one node: html_css_update_link()
		 * retires the old slot on an href change and appends a new
		 * one for the same element. Skipping the dead ones (and, at
		 * the end of the loop, not stopping at the first match) is
		 * what makes the removal reach the LIVE slot -- otherwise a
		 * <link> whose href had ever been changed kept styling the
		 * page after the element was gone. */
		if (s->node != node || s->unused)
			continue;

		/* discord.com: localize.js hides the page behind an injected
		 * `*{color:transparent!important}` <style> while it swaps
		 * translations in, then REMOVES that node. Without honouring
		 * the removal the rules stayed in the selection context and
		 * the whole page kept the transparent colour. Mark the slot
		 * unused -- the context rebuild skips such slots -- and queue
		 * the same rebuild a late-arriving sheet gets. */
		s->unused = true;
		s->modified = false;
		html_css_release_script_slot(c, s);

		if (nsk_log_enabled) { extern void nsk_log(const char *); char b[64];
		  sprintf(b, "CSSREMOVED slot=%u\n", i); nsk_log(b); }

		retired = true;
	}

	if (retired)
		html_css_note_sheets_changed(c);

	return retired;
}


/* exported function documented in html/css.h */
bool html_css_note_subtree_removed(html_content *c, dom_node *root)
{
	unsigned int i;
	bool any = false;

	for (i = 0; i != c->stylesheet_count; i++) {
		struct html_stylesheet *s = &c->stylesheets[i];
		dom_node *n;
		bool inside = false;

		if (s->node == NULL || s->unused)
			continue;

		/* Is the sheet's node an inclusive descendant of root? The
		 * removal has not detached anything yet (DOMNodeRemoved
		 * fires first), so the parent chain is still intact. */
		n = dom_node_ref(s->node);
		while (n != NULL) {
			dom_node *up = NULL;

			if (n == root) {
				inside = true;
				dom_node_unref(n);
				break;
			}
			if (dom_node_get_parent_node(n, &up) != DOM_NO_ERR)
				up = NULL;
			dom_node_unref(n);
			n = up;
		}

		if (inside) {
			any |= html_css_note_sheet_removed(c, s->node);
		}
	}

	return any;
}


static bool html_css_node_in_document(dom_node *node);

/* exported function documented in html/css.h */
bool html_css_foreign_style_element(dom_node *n)
{
	static const char svg_ns[] = "http://www.w3.org/2000/svg";
	dom_string *ns = NULL, *ln = NULL;
	bool is_style = false;

	/* libdom keeps foreign-namespace elements generic -- they have no
	 * dom_html_element_type at all (see
	 * _dom_html_document_create_element_ns) -- so every path that acts on
	 * a <style> by tag type walks straight past the ones the HTML parser
	 * puts in the SVG namespace. They are still stylesheets, and still
	 * document-wide ones: an SVG <style> in an HTML document contributes
	 * to that document's sheets, which is exactly how webkit.org zeroes
	 * the <svg> holding its `invertLightness` filter
	 * (`<svg><style>svg{display:block;width:0;height:0}</style>...`).
	 * With the sheet dropped, that filter-only <svg> kept the default
	 * object size and stood as a 150px empty band above the site header.
	 */
	if (dom_node_get_namespace(n, &ns) != DOM_NO_ERR || ns == NULL)
		return false;

	if (dom_string_byte_length(ns) == sizeof(svg_ns) - 1 &&
	    memcmp(dom_string_data(ns), svg_ns, sizeof(svg_ns) - 1) == 0 &&
	    dom_node_get_local_name(n, &ln) == DOM_NO_ERR && ln != NULL) {
		is_style = dom_string_caseless_isequal(ln,
				corestring_dom_style);
		dom_string_unref(ln);
	}
	dom_string_unref(ns);

	/* Says the fold happened at all: without it the element is invisible
	 * to every stylesheet path and the page shows the symptom with
	 * nothing in the log to name it. Capped -- a sprite sheet can carry
	 * one of these per icon. */
	if (is_style && nsk_log_enabled) {
		extern void nsk_log(const char *);
		static unsigned int seen;

		if (++seen <= 8) {
			char b[48];

			snprintf(b, sizeof b, "SVGSHEET foreign <style> #%u\n",
				 seen);
			nsk_log(b);
		}
	}

	return is_style;
}


/* exported function documented in html/css.h */
bool html_css_update_style(html_content *c, dom_node *style)
{
	unsigned int i;
	struct html_stylesheet *s;

	/* Find sheet */
	for (i = 0, s = c->stylesheets;	i != c->stylesheet_count; i++, s++) {
		if (s->node == style)
			break;
	}
	if (i == c->stylesheet_count) {
		s = html_create_style_element(c, style);
	}

	if (s == NULL) {
		NSLOG(netsurf, INFO,
		      "Could not find or create inline stylesheet for %p",
		      style);
		return false;
	}

	/* Same revival as html_css_process_style(), for the other way a
	 * retired sheet comes back: the element stays put and a script
	 * rewrites its text. Re-parsing into a slot the context rebuild
	 * skips would be wasted work. */
	if (s->unused && html_css_node_in_document(style)) {
		s->unused = false;
	}

	s->modified = true;

	guit->misc->schedule(0, html_css_process_modified_styles, c);

	return true;
}


/* exported function documented in html/css.h */
bool html_css_process_style(html_content *c, dom_node *node)
{
	unsigned int i;
	dom_string *val;
	dom_exception exc;
	struct html_stylesheet *s;
	bool revived;

	/* Find sheet */
	for (i = 0, s = c->stylesheets;	i != c->stylesheet_count; i++, s++) {
		if (s->node == node)
			break;
	}

		/* Should already exist */
	if (i == c->stylesheet_count) {
		return false;
	}

	/* This is the node-INSERTED path, so the sheet is live again --
	 * clear whatever html_css_note_sheet_removed() set on the way out.
	 *
	 * A <style> element that is merely MOVED fires a removal and then an
	 * insertion, and without this the slot stayed retired for good. That
	 * is what emotion's hydration does to the server-rendered
	 * `<style data-emotion>` tags it adopts: olx.ua logged 533 removals
	 * and finished a load with 4 of its 183 author sheets live, so the
	 * whole CSS-in-JS half of the page -- the category grid, the tile
	 * images, the header -- had no rules at all and the page rendered as
	 * a bare column of content. A sheet that is removed and NOT put back
	 * (discord's `*{color:transparent!important}` overlay) never reaches
	 * this path and stays retired. */
	revived = s->unused;
	s->unused = false;

	exc = dom_element_get_attribute(node, corestring_dom_media, &val);
	if (exc == DOM_NO_ERR && val != NULL) {
		if (strcasestr(dom_string_data(val), "screen") == NULL &&
				strcasestr(dom_string_data(val),
						"all") == NULL) {
			s->unused = true;
		}
		dom_string_unref(val);
	}

	if (revived && s->unused == false) {
		if (nsk_log_enabled) { extern void nsk_log(const char *); char b[64];
		  sprintf(b, "CSSREVIVE slot=%u\n", i); nsk_log(b); }

		/* A slot that was retired BEFORE its 0ms recompile ran was
		 * never compiled at all: html_css_note_sheet_removed()
		 * clears `modified` on the way out, and reviving it only
		 * cleared `unused` -- so the slot came back live, empty, and
		 * with nothing left to ask for its bytes. It then reached
		 * every context build as `NOSHEET ... handle=0 mod=0` and
		 * stayed that way for the life of the document.
		 *
		 * That is the whole shape of emotion's hydration: it adopts
		 * the server-rendered <style data-emotion> tags by moving
		 * them, and moving 244 of them inside one JS task beats the
		 * timer to every single one. nike.com finished a load with
		 * slots 9..252 empty -- the entire CSS-in-JS half of the
		 * page -- so its header grid lost `grid-column: span N` on
		 * all three items and collapsed each of them into one 75px
		 * column, and the search bar lost `display: grid` and
		 * stacked its icon, input and two Cancel buttons down a
		 * 49px strip.
		 *
		 * Ask for the recompile the removal cancelled. A slot that
		 * already holds a sheet keeps it: the text-changed path
		 * (html_css_update_style()) is what handles an edit. */
		if (s->sheet == NULL && s->resolved == NULL) {
			s->modified = true;
			guit->misc->schedule(0,
					html_css_process_modified_styles, c);
		}

		/* The rules are back in the cascade only once the selection
		 * context is rebuilt; queue the same debounced rebuild a
		 * late-arriving sheet gets. */
		html_css_note_sheets_changed(c);
	}

	return true;
}


/**
 * Is this node attached to the document, rather than floating free?
 *
 * Walks to the root and asks whether it is the document. A node built with
 * createElement() but not yet inserted has an owner document either way, so
 * that is not the question to ask.
 */
static bool html_css_node_in_document(dom_node *node)
{
	dom_node *n = dom_node_ref(node);
	bool connected = false;

	while (n != NULL) {
		dom_node *parent = NULL;
		dom_node_type type = DOM_ELEMENT_NODE;

		if (dom_node_get_node_type(n, &type) == DOM_NO_ERR &&
		    type == DOM_DOCUMENT_NODE) {
			connected = true;
			dom_node_unref(n);
			break;
		}

		if (dom_node_get_parent_node(n, &parent) != DOM_NO_ERR)
			parent = NULL;
		dom_node_unref(n);
		n = parent;
	}

	return connected;
}


/**
 * Does this <link> carry as="style"?
 *
 * Only meaningful for rel=preload, where `as` names the destination the
 * preloaded bytes are for.
 */
static bool html_css_link_as_style(dom_node *node)
{
	dom_string *name, *as;
	dom_exception exc;
	bool is_style;

	if (dom_string_create((const uint8_t *) "as", 2, &name) != DOM_NO_ERR)
		return false;

	exc = dom_element_get_attribute(node, name, &as);
	dom_string_unref(name);
	if (exc != DOM_NO_ERR || as == NULL)
		return false;

	is_style = (dom_string_byte_length(as) == 5 &&
		    strncasecmp(dom_string_data(as), "style", 5) == 0);
	dom_string_unref(as);

	return is_style;
}


/* exported function documented in html/css.h */
bool html_css_media_applies(dom_node *node)
{
	dom_string *media = NULL;
	dom_exception exc;
	bool applies = true;

	if (node == NULL) {
		return true;
	}

	exc = dom_element_get_attribute(node, corestring_dom_media, &media);
	if (exc != DOM_NO_ERR || media == NULL) {
		return true;
	}

	{
		/* The attribute is a media query LIST, and it gets the same
		 * evaluator an `@media` prelude gets -- media type, width
		 * terms, prefers-color-scheme (against the scheme we present
		 * as, which is how habr's palette sheet is chosen), pointer
		 * and hover, and the IE-only features that falsify a query.
		 *
		 * It used to be a substring test: "screen" or "all" anywhere
		 * in the value meant yes. www.firefox.com links its IE
		 * fallback sheet as `media="all and (-ms-high-contrast:
		 * none)"`, which contains "all", so we loaded a sheet no
		 * modern browser loads -- and its unlayered `body{width:
		 * 700px}` beat every cascade layer in the real sheet, leaving
		 * the page a 700px column in the middle of the window.
		 *
		 * Viewport width is passed as unknown: this runs while the
		 * <link> is being discovered, before layout, and an unknown
		 * width makes every width term permissive -- the behaviour
		 * the substring test had. Sheets gated purely on width are
		 * still admitted, and their @media rules are evaluated
		 * against the real viewport when the sheet is selected. */
		applies = nscss_media_query_matches(dom_string_data(media),
				dom_string_byte_length(media), 0);
	}

	dom_string_unref(media);

	return applies;
}


/**
 * Will this <link>'s media attribute be rewritten once it has loaded?
 *
 * The lazy-CSS idiom: `<link rel="stylesheet" media="print" onload="this.
 * media='all'">`. The sheet is deliberately given a media the page does not
 * match so it does not block rendering, and the load handler puts it back.
 * A browser fetches every `rel=stylesheet` whatever its media says -- media
 * decides whether the rules APPLY, not whether the bytes are wanted -- so
 * the handler always gets to run.
 *
 * We skip the fetch instead, which makes the idiom a dead end: no fetch, no
 * load event, no flip, and the sheet simply never exists. redhat.com hides
 * its whole TrustArc customisation there (`trustecm.css`, which is what
 * gives the cookie dialog `max-height: calc(100vh - 60px); overflow: auto`),
 * so the "more options" dialog had no cap on its height and no scrollbar.
 *
 * Keep the skip for an ordinary print or dark-scheme sheet -- fetching those
 * is bytes spent on rules that will never be consulted -- and make the
 * exception exactly where a handler is waiting to change the answer. The
 * sheet still does not enter the cascade until its media matches: that is
 * re-read from the element on every selection-context rebuild.
 */
static bool html_css_link_media_deferred(dom_node *node)
{
	dom_string *name = NULL, *val = NULL;
	dom_exception exc;
	bool deferred;
	void *handler = NULL;

	/* The same idiom built in script: `l = createElement('link');
	 * l.media = 'print'; l.onload = fn; head.appendChild(l)`. There is no
	 * `onload` ATTRIBUTE to find -- the handler is a property, or an
	 * addEventListener registration -- so the binding marks the element
	 * when one is attached (see nsq_register_event_listener_for()).
	 * oracle.com's whole component framework loads this way. */
	if (dom_node_get_user_data(node,
			corestring_dom___ns_key_link_load_handler,
			&handler) == DOM_NO_ERR && handler != NULL) {
		return true;
	}

	if (dom_string_create((const uint8_t *) "onload", 6, &name) !=
			DOM_NO_ERR) {
		return false;
	}

	exc = dom_element_get_attribute(node, name, &val);
	dom_string_unref(name);
	if (exc != DOM_NO_ERR || val == NULL) {
		return false;
	}

	deferred = dom_string_length(val) > 0;
	dom_string_unref(val);

	return deferred;
}


/* exported function documented in html/css.h */
bool html_css_update_link(html_content *htmlc, dom_node *node)
{
	unsigned int i;
	struct html_stylesheet *s;

	/* A <link> only loads once it is in the document (HTML 4.2.4). The
	 * usual construction order is `l.rel=...; l.href=...;
	 * head.appendChild(l)`, so acting on the href of a detached element
	 * gave the same element TWO slots and TWO fetches -- and, now that
	 * the slots report back, two load events for one insertion. A loader
	 * that counts bundles as they arrive counts each one twice. */
	if (html_css_node_in_document(node) == false) {
		return true;
	}

	/* Retire whatever this element loaded before. The old slot keeps its
	 * handle (other code walks the array by index and the sheet may still
	 * be in flight); `unused` is what selection actually honours. */
	for (i = STYLESHEET_START, s = htmlc->stylesheets + STYLESHEET_START;
	     i != htmlc->stylesheet_count; i++, s++) {
		if (s->node == node) {
			s->unused = true;
		}
	}

	/* ...and load the new href into a fresh slot. */
	return html_css_process_link(htmlc, node);
}


/* exported function documented in html/css.h */
bool html_css_link_rel_changed(html_content *htmlc, dom_node *node)
{
	/* Same rule as an href change: a detached <link> loads nothing, and
	 * `l.rel='stylesheet'` before appendChild() is a perfectly ordinary
	 * way to build one. DOMNodeInserted picks it up when it lands. */
	if (html_css_node_in_document(node) == false) {
		return true;
	}

	/* No retiring here, unlike html_css_update_link(): the bytes this
	 * element points at have not changed, it has only stopped pretending
	 * to be something else. If insertion already gave it a live slot --
	 * which the `rel="preload" as="style"` path does -- process_link()
	 * finds that slot and returns without fetching anything twice. */
	return html_css_process_link(htmlc, node);
}


/* exported function documented in html/css.h */
bool html_css_process_link(html_content *htmlc, dom_node *node)
{
	dom_string *rel, *type_attr, *href;
	struct html_stylesheet *stylesheets;
	nsurl *joined;
	dom_exception exc;
	nserror ns_error;
	hlcache_child_context child;
	unsigned int i;
	unsigned int shadow_id = 0;

	/* Already tracked: DOMNodeInserted fires again when a script moves
	 * the element (or a subtree containing it), and the subtree walk can
	 * report a node the direct event already did. Each duplicate slot
	 * was a second fetch and a second copy of the sheet in the cascade,
	 * growing per move. Retired slots don't count: html_css_update_link()
	 * marks the old slot `unused` but leaves its node set (the array is
	 * walked by index elsewhere), and then comes HERE to load the new
	 * href -- matching those would turn every href change into a no-op. */
	for (i = 0; i != htmlc->stylesheet_count; i++) {
		if (htmlc->stylesheets[i].node == node &&
		    htmlc->stylesheets[i].unused == false)
			return true;
	}

	/* The same ceiling <style> has had since bbc.com/sport reached 533
	 * slots and never finished loading. This path had none, and every
	 * href assignment appends one: a theme toggle flipped back and forth,
	 * or a cache-busting href on a timer, grew the array (and the O(n^2)
	 * duplicate scan above it) without bound. */
	if (htmlc->stylesheet_count >= HTML_MAX_STYLESHEETS) {
		if (nsk_log_enabled) { extern void nsk_log(const char *);
		  nsk_log("CSSLINK slot cap reached, link ignored\n"); }
		return true;
	}

	/* rel=<space separated list, including 'stylesheet'> */
	exc = dom_element_get_attribute(node, corestring_dom_rel, &rel);
	if (exc != DOM_NO_ERR || rel == NULL)
		return true;

	if (strcasestr(dom_string_data(rel), "stylesheet") == NULL) {
		/* The async-CSS idiom: `<link rel="preload" as="style"
		 * onload="this.rel='stylesheet'">`. Everything past the two
		 * render-blocking sheets on samsung.com arrives this way -- 30
		 * more sheets, including the whole layout -- so the page came
		 * out as unstyled flow. We never fetch a preload, and a `rel`
		 * flip is not one of the attribute changes that reloads a link
		 * (only `href` is), so even with JS on the onload handler
		 * bought nothing. Treat preload-as-style as the stylesheet it
		 * is about to become; when the handler does fire it changes
		 * only `rel`, which no longer reaches here, so the sheet is
		 * not loaded twice. */
		if (strcasestr(dom_string_data(rel), "preload") == NULL ||
		    html_css_link_as_style(node) == false) {
			dom_string_unref(rel);
			return true;
		}
	} else if (strcasestr(dom_string_data(rel), "alternate") != NULL) {
		/* Ignore alternate stylesheets */
		dom_string_unref(rel);
		return true;
	}
	dom_string_unref(rel);

	if (nsoption_bool(author_level_css) == false) {
		return true;
	}

	/* type='text/css' or not present */
	exc = dom_element_get_attribute(node, corestring_dom_type, &type_attr);
	if (exc == DOM_NO_ERR && type_attr != NULL) {
		if (!dom_string_caseless_lwc_isequal(type_attr,
				corestring_lwc_text_css)) {
			dom_string_unref(type_attr);
			return true;
		}
		dom_string_unref(type_attr);
	}

	/* media must apply to a screen -- unless a load handler is standing by
	 * to rewrite it (html_css_link_media_deferred()), in which case the
	 * bytes are fetched now and the cascade gate is left to the live
	 * re-read in html_css_generate_selection_context(). Without the
	 * exception the palette or, on redhat.com, the whole TrustArc
	 * customisation never loads at all. */
	if (html_css_media_applies(node) == false &&
	    html_css_link_media_deferred(node) == false) {
		return true;
	}

	/* href='...' */
	exc = dom_element_get_attribute(node, corestring_dom_href, &href);
	if (exc != DOM_NO_ERR || href == NULL)
		return true;

	/* An empty href is a placeholder a script fills in later (itc.ua ships
	 * `<link id="theme-css" rel="stylesheet" href="">` and points it at the
	 * light or dark theme from an inline script). Joining "" yields the
	 * document's own URL, so the slot would fetch the HTML as CSS and then
	 * sit empty; leave the element alone and let html_css_update_link()
	 * pick it up when the href actually arrives. */
	if (dom_string_length(href) == 0) {
		dom_string_unref(href);
		return true;
	}

	/* A <link> inside a declarative shadow root cannot have its TEXT scoped
	 * the way an inline <style> is -- its bytes do not exist yet -- but its
	 * `:host` rules are rewritten to `:-ns-host` later, and libcss answers
	 * that marker from the `data-ns-shadow` attribute on the host. Tag it
	 * here, so a shadow tree styled ONLY by <link>s still has one. Where an
	 * inline sheet has already tagged the host, the existing id is reused.
	 *
	 * The id is also the sheet's TREE SCOPE, and it has to be recorded on
	 * the slot below. Leaving it at 0 says "document tree", and the scope
	 * gate is two-directional: a document-scope sheet is skipped for every
	 * node inside a shadow tree. paypal.com's global nav is a declarative
	 * shadow root styled by two <link>s and nothing else -- 197KB of
	 * Tailwind that reached the selection context and was then never
	 * consulted, so the header came out as raw flow: an untouched logo
	 * image, a bulleted <ul> and a native "Personal" button. */
	(void) html_css_shadow_scope(node, href, &shadow_id);

	/* TODO: only the first preferred stylesheets (ie.
	 * those with a title attribute) should be loaded
	 * (see HTML4 14.3) */

	ns_error = nsurl_join(htmlc->base_url, dom_string_data(href), &joined);
	if (ns_error != NSERROR_OK) {
		dom_string_unref(href);
		goto no_memory;
	}
	dom_string_unref(href);

	NSLOG(netsurf, INFO, "linked stylesheet %i '%s'",
	      htmlc->stylesheet_count, nsurl_access(joined));

	/* extend stylesheets array to allow for new sheet */
	stylesheets = realloc(htmlc->stylesheets,
			      sizeof(struct html_stylesheet) *
			      (htmlc->stylesheet_count + 1));
	if (stylesheets == NULL) {
		nsurl_unref(joined);
		ns_error = NSERROR_NOMEM;
		goto no_memory;
	}

	htmlc->stylesheets = stylesheets;

	/* See the <style> slot above: a realloc'd slot is heap litter until
	 * it is zeroed, and several fields here are read before anything
	 * assigns them. */
	memset(&htmlc->stylesheets[htmlc->stylesheet_count], 0,
	       sizeof(struct html_stylesheet));

	/* Remember the element: a script may repoint its href later, and
	 * html_css_update_link() needs to find the slot to retire. */
	htmlc->stylesheets[htmlc->stylesheet_count].node = dom_node_ref(node);
	htmlc->stylesheets[htmlc->stylesheet_count].modified = false;
	htmlc->stylesheets[htmlc->stylesheet_count].unused = false;
	htmlc->stylesheets[htmlc->stylesheet_count].retried = false;
	htmlc->stylesheets[htmlc->stylesheet_count].load_event_fired = false;
	htmlc->stylesheets[htmlc->stylesheet_count].cp_collected = false;
	htmlc->stylesheets[htmlc->stylesheet_count].resolved = NULL;
	htmlc->stylesheets[htmlc->stylesheet_count].kos_last_in_ctx = NULL;
	htmlc->stylesheets[htmlc->stylesheet_count].scope = shadow_id;
	htmlc->stylesheets[htmlc->stylesheet_count].script_counted = false;

	/* start fetch */
	child.charset = htmlc->encoding;
	child.quirks = htmlc->base.quirks;

	ns_error = hlcache_handle_retrieve(joined, 0,
			content_get_url(&htmlc->base),
			NULL, html_convert_css_callback,
			htmlc, &child, CONTENT_CSS,
			&htmlc->stylesheets[htmlc->stylesheet_count].sheet);

	nsurl_unref(joined);

	if (ns_error != NSERROR_OK) {
		/* A synchronous refusal -- the adblocker answers
		 * NSERROR_NOT_FOUND from fetch_start() for a blocked host
		 * (olx.ua's baxter ads CSS). That is this one sheet failing,
		 * not the document: broadcasting the error here replaced the
		 * whole loaded page with about:query/fetcherror. Retire the
		 * slot quietly and let the page live without the sheet;
		 * only allocation failure still kills the conversion. */
		if (ns_error != NSERROR_NOMEM) {
			if (nsk_log_enabled) { extern void nsk_log(const char *); char b[96];
			  sprintf(b, "LINKSKIP err=%d\n", (int)ns_error);
			  nsk_log(b); }
			dom_node_unref(
				htmlc->stylesheets[htmlc->stylesheet_count].node);
			htmlc->stylesheets[htmlc->stylesheet_count].node = NULL;
			return true;
		}
		goto no_memory;
	}

	htmlc->stylesheet_count++;
	htmlc->kos_sheet_generation++;

	htmlc->base.active++;
	NSLOG(netsurf, INFO, "%d fetches active", htmlc->base.active);

	if (nsk_log_enabled) { extern void nsk_log(const char *); char b[96];
	  sprintf(b, "LINK+ n=%u active=%d\n",
	    htmlc->stylesheet_count, htmlc->base.active); nsk_log(b); }

	return true;

no_memory:
	content_broadcast_error(&htmlc->base, ns_error, NULL);
	return false;
}


/* exported interface documented in html/html.h */
struct html_stylesheet *html_get_stylesheets(hlcache_handle *h, unsigned int *n)
{
	html_content *c = (html_content *) hlcache_handle_get_content(h);

	assert(c != NULL);
	assert(n != NULL);

	*n = c->stylesheet_count;

	return c->stylesheets;
}


/* exported function documented in html/css.h */
bool html_css_saw_insecure_stylesheets(html_content *html)
{
	struct html_stylesheet *s;
	unsigned int i;

	for (i = 0, s = html->stylesheets; i < html->stylesheet_count;
	     i++, s++) {
		if (s->sheet != NULL) {
			if (content_saw_insecure_objects(s->sheet)) {
				return true;
			}
		}
	}

	return false;
}


/* --- compiled author-sheet cache ----------------------------------------- */

/*
 * Rebuilt author sheets, cached across documents.
 *
 * The rewrite pipeline plus the libcss re-parse dominate the load of a
 * sheet-heavy site (youtube's 3.1MB kevlar bundle: 7.2s of its 7.6s of CSS),
 * and every navigation pays them again: the llcache keeps the SOURCE bytes,
 * but the rebuild belongs to the html_content and dies with it. Key the
 * finished css_stylesheet by everything the rebuild depends on and hand the
 * same sheet to the next document.
 *
 * The key covers: the source bytes, the base URL the rebuild was parsed
 * under (relative url()s are resolved INTO the compiled sheet), quirks, the
 * viewport width the media pruning / container passes evaluated against, and
 * the custom-property palette fingerprint (var() substitution reads the
 * document-wide map, and the height-dependent @media evaluation is folded
 * into that fingerprint). Tree scope is NOT part of the key: it is bound at
 * css_select_ctx_append_sheet_scoped() time, never compiled in.
 *
 * A sheet with @import is never cached: its compiled form points at child
 * rebuilds owned by one document.
 *
 * A document holds a reference per resolved slot; release happens in
 * html_css_free_stylesheets(). Referenced entries are never evicted, so a
 * sheet can be appended to any number of live selection contexts (libcss
 * stores the pointer and does not mutate the sheet).
 */

struct html_css_sheet_cache_ent {
	uint64_t key;
	css_stylesheet *sheet;
	size_t size;			/**< css_stylesheet_size() at insert */
	unsigned refs;			/**< documents currently holding it */
	uint64_t stamp;			/**< LRU clock */
	struct html_css_sheet_cache_ent *next;
};

static struct html_css_sheet_cache_ent *sheet_cache;
static uint64_t sheet_cache_clock;
static size_t sheet_cache_total;

/** Budget for compiled sheets, in css_stylesheet_size() terms. Referenced
 * entries count towards it but cannot be evicted, so a burst of open
 * windows may exceed it until they close. */
#define SHEET_CACHE_BUDGET (10u * 1024u * 1024u)

/* Case-insensitive substring search over a sheet's source. */
static bool html_css_src_has(const uint8_t *s, size_t n, const char *needle,
		size_t nlen)
{
	/* Only positions that start with the needle's first byte (either
	 * case) are compared in full. This used to call strncasecmp() at
	 * EVERY byte, and the callers run it over the document's whole
	 * inline CSS several times per selection-context build -- the
	 * freeze-merge eligibility test alone scans each <style> for
	 * @import, @namespace and @charset, and the merged run's cache key
	 * scans the concatenation for gradient( and var(). On tomshardware
	 * (~150 KB of inline CSS, 36 rebuilds) that was ~140 ms of every
	 * rebuild, and the whole of the "untimed" part of `selctx`. */
	unsigned char lo, up;
	size_t i, last;

	if (n < nlen || nlen == 0)
		return false;

	lo = (unsigned char) tolower((unsigned char) needle[0]);
	up = (unsigned char) toupper((unsigned char) needle[0]);
	last = n - nlen;

	for (i = 0; i <= last; i++) {
		if (s[i] != lo && s[i] != up)
			continue;
		if (nlen == 1 || strncasecmp((const char *) s + i + 1,
				needle + 1, nlen - 1) == 0)
			return true;
	}

	return false;
}

/* The palette component of a compiled sheet's cache key.
 *
 * The document's custom-property palette used to decide the compiled form of
 * every sheet, because the rewrite substituted var() into the text. It no
 * longer does -- libcss resolves var() per element -- and the ONE place left
 * that reads a palette value is nsk_expand_arg() in gradient.c, which expands
 * a var() inside a gradient's argument list before the gradient is baked into
 * an x-grad url.
 *
 * Keying every sheet on the whole palette therefore threw away almost all
 * reuse for nothing. The fingerprint changes whenever any sheet contributes a
 * new --name, so it differs between documents AND between rebuilds of the
 * same document as its sheets arrive: ibm.com produced six distinct
 * fingerprints in one session and the cache scored 67 stores against 0 hits.
 *
 * So charge the palette only to sheets it can actually reach. Two substring
 * searches, both of which must hit; either one absent means no gradient
 * argument can name a custom property, the compiled form cannot depend on the
 * palette, and the sheet is shareable across documents. Conservative in the
 * safe direction -- a sheet that has both but uses neither together merely
 * keeps the old, over-specific key. */
static uint64_t html_css_palette_key(const uint8_t *src, size_t srclen,
		uint64_t palette)
{
	if (src == NULL)
		return 0;
	if (!html_css_src_has(src, srclen, "gradient(", 9))
		return 0;
	if (!html_css_src_has(src, srclen, "var(", 4))
		return 0;

	return palette;
}

/* The same answer, from the two searches already made and remembered.
 *
 * A concatenation answers it by OR over its members: they are joined with a
 * '\n' and neither needle contains one, so joining cannot create an
 * occurrence that no member had. */
static uint64_t html_css_palette_key_f(bool has_gradient, bool has_var,
		uint64_t palette)
{
	return (has_gradient && has_var) ? palette : 0;
}

/*  height and  scripting join  width because the rewrite prunes @media
 * against all three (nscss_prune_media, and the collector's own media test via
 * nscss_customprops_set_viewport_height/_set_scripting). They were missing
 * while the palette fingerprint was in the key and changing constantly, which
 * hid the gap by making every key unique anyway; now that a sheet without a
 * gradient var() is genuinely shared, a document differing only in height
 * would otherwise be handed the wrong pruning. */
static uint64_t sheet_cache_key_h(uint64_t src_hash,
		const char *base_url, bool quirks, int width, int height,
		bool scripting, uint64_t palette, bool in_shadow)
{
	uint64_t h = src_hash;
	size_t i;

	for (i = 0; base_url != NULL && base_url[i] != '\0'; i++)
		h = (h ^ (unsigned char) base_url[i]) * 1099511628211ULL;
	h = (h ^ (quirks ? 2u : 1u)) * 1099511628211ULL;
	h = (h ^ (uint64_t) (unsigned) width) * 1099511628211ULL;
	h = (h ^ (uint64_t) (unsigned) height) * 1099511628211ULL;
	h = (h ^ (scripting ? 4u : 3u)) * 1099511628211ULL;
	/* The rewrite differs: a `:host` rule is given a stand-in inside a
	 * shadow tree and dropped outside one, and the same component CSS
	 * is routinely shipped both ways on one page. */
	h = (h ^ (in_shadow ? 6u : 5u)) * 1099511628211ULL;
	/* The rewrite differs again: nscss_prune_media() deletes whichever of
	 * `@media (prefers-color-scheme: dark|light)` we do not present as,
	 * and light-dark() is resolved into the text. Read the flag rather
	 * than thread it through both callers. */
	h = (h ^ (nscss_customprops_dark_mode() ? 8u : 7u)) * 1099511628211ULL;

	return h ^ palette;
}

/** FNV-1a 64 over a source: exactly the seed sheet_cache_key_h() continues,
 * so a key built from a remembered hash equals the one built from the bytes. */
static uint64_t html_css_fnv1a64(const uint8_t *p, size_t n)
{
	uint64_t h = 1469598103934665603ULL;
	size_t i;

	for (i = 0; i < n; i++)
		h = (h ^ p[i]) * 1099511628211ULL;

	return h;
}

/** Mix a 64-bit value into a running FNV-1a hash, low byte first. */
static uint64_t html_css_fnv1a64_mix(uint64_t h, uint64_t v)
{
	int i;

	for (i = 0; i < 8; i++) {
		h = (h ^ (v & 0xffu)) * 1099511628211ULL;
		v >>= 8;
	}

	return h;
}

/* The palette key, narrowed from "the whole palette" to what this sheet's
 * gradients actually read of it.
 *
 * html_css_palette_key() charges the whole fingerprint to any sheet holding
 * both a gradient( and a var(, so any new --name anywhere in the document
 * throws such a sheet out of the cache. youtube's 3.2MB kevlar sheet and its
 * 544K player sheet are both like that: a class change on <html> moved the
 * fingerprint mid-playback and both were rewritten and re-parsed again --
 * 4.8 s + 0.8 s inside one player tick -- to a byte-identical result, since
 * none of their 146 + 78 gradient arguments named what had changed.
 *
 * The expansions themselves are the key instead: an argument whose var()
 * chain, fallback or theme-scoped definition resolves differently expands
 * differently, and nothing else of the palette reaches the rewrite. Where the
 * lists sit is a pure function of the bytes, so it is found once per source
 * and kept by (hash, length). A failed search keeps the whole palette. */
#define KOS_GRAD_ARGS_CACHE 16
static struct {
	uint64_t hash;
	size_t len;
	uint32_t *args;
	uint32_t count;
	bool used;
} grad_args_cache[KOS_GRAD_ARGS_CACHE];
static unsigned int grad_args_next;

static uint64_t html_css_grad_palette_key(uint64_t shash,
		const uint8_t *src, size_t srclen, uint64_t palette)
{
	unsigned int k;

	for (k = 0; k < KOS_GRAD_ARGS_CACHE; k++) {
		if (grad_args_cache[k].used &&
		    grad_args_cache[k].hash == shash &&
		    grad_args_cache[k].len == srclen)
			break;
	}

	if (k == KOS_GRAD_ARGS_CACHE) {
		uint32_t *args;
		uint32_t count;
		uint64_t t0 = nsk_prof_now();

		if (!nsk_gradient_var_args((const char *) src, srclen,
				&args, &count))
			return palette;

		k = grad_args_next++ % KOS_GRAD_ARGS_CACHE;
		free(grad_args_cache[k].args);
		grad_args_cache[k].hash = shash;
		grad_args_cache[k].len = srclen;
		grad_args_cache[k].args = args;
		grad_args_cache[k].count = count;
		grad_args_cache[k].used = true;

		if (nsk_log_enabled) {
			extern void nsk_log(const char *);
			char b[80];

			sprintf(b, "GRADARGS src=%u args=%u us=%u\n",
				(unsigned) srclen, (unsigned) count,
				(unsigned) ((nsk_prof_now() - t0) / 1000));
			nsk_log(b);
		}
	}

	if (grad_args_cache[k].count == 0)
		return 0;

	return nsk_gradient_palette_hash((const char *) src,
			grad_args_cache[k].args, grad_args_cache[k].count);
}

static css_stylesheet *sheet_cache_lookup(uint64_t key)
{
	struct html_css_sheet_cache_ent *e;

	for (e = sheet_cache; e != NULL; e = e->next) {
		if (e->key == key) {
			e->refs++;
			e->stamp = ++sheet_cache_clock;
			return e->sheet;
		}
	}

	return NULL;
}

/* Drop least-recently-used unreferenced entries until the budget is met.
 *
 * NOT callable from sheet_cache_release(): both
 * html_css_drain_retired_sheets() and html_css_free_stylesheets() release a
 * whole ARRAY of sheets in a loop, and reclaiming on the first one that
 * reaches zero destroys the later entries by LRU. The next iteration then
 * fails to find its entry, takes the `cache does not know this sheet`
 * branch, and destroys it a second time: a general protection fault in
 * free(). Reclaiming has to happen where no caller is mid-loop -- which is
 * what sheet_cache_reclaim_soon() below is for.
 *
 * Insert time alone was not enough either. A page's documents are destroyed
 * in one burst AFTER the last insert, so what they release is trimmed only
 * by the NEXT page that compiles a sheet -- and a page whose sheets are all
 * cache hits inserts nothing and trims nothing, so a session revisiting the
 * same sites never comes back to the budget. 51.7MB sat unreferenced against
 * a 10MB budget with one eviction ever performed.
 *
 * What is unreferenced is genuinely dead: a document holds a reference for
 * as long as it can select against a sheet, and retired sheets are parked
 * until the context has been rebuilt without them. A sheet the current page
 * is using has refs > 0 and no budget evicts it. */
static void sheet_cache_reclaim(size_t want)
{
	while (sheet_cache_total + want > SHEET_CACHE_BUDGET) {
		struct html_css_sheet_cache_ent **lp = NULL, **pp, *victim;

		for (pp = &sheet_cache; *pp != NULL; pp = &(*pp)->next) {
			if ((*pp)->refs == 0 &&
			    (lp == NULL || (*pp)->stamp < (*lp)->stamp))
				lp = pp;
		}
		if (lp == NULL)
			break;		/* everything is in use */

		victim = *lp;
		*lp = victim->next;
		sheet_cache_total -= victim->size;
		css_stylesheet_destroy(victim->sheet);
		if (nsk_log_enabled) { extern void nsk_log(const char *); char b[96];
		  sprintf(b, "SHEETCACHE evict ptr=%p sz=%u total=%u\n",
			(void *) victim->sheet,
			(unsigned) victim->size,
			(unsigned) sheet_cache_total);
		  nsk_log(b); }
		free(victim);
	}
}

/* How long after a release to trim, ms. Long enough that a page's worth of
 * releases -- which arrive in bursts, one array at a time -- collapses into
 * a single pass, short enough that the memory is back before the next page
 * has finished loading. */
#define SHEET_CACHE_RECLAIM_MS 2000

static bool sheet_cache_reclaim_pending;

static void sheet_cache_reclaim_cb(void *p)
{
	(void) p;

	sheet_cache_reclaim_pending = false;
	sheet_cache_reclaim(0);
}

/**
 * Ask for a trim once the stack is out of whatever release loop it is in.
 *
 * The scheduler runs its callbacks from the main event loop and nowhere
 * else, so the pass cannot land inside html_css_free_stylesheets() -- see
 * sheet_cache_reclaim() for what that would cost.
 */
static void sheet_cache_reclaim_soon(void)
{
	if (sheet_cache_reclaim_pending)
		return;
	if (sheet_cache_total <= SHEET_CACHE_BUDGET)
		return;
	if (guit->misc->schedule(SHEET_CACHE_RECLAIM_MS,
			sheet_cache_reclaim_cb, NULL) == NSERROR_OK)
		sheet_cache_reclaim_pending = true;
}

/* exported interface documented in html/css.h */
void html_css_sheet_cache_trim(void)
{
	/* Everything unreferenced, not just what is over the budget. A sheet
	 * a live document is selecting against has refs > 0 and stays. */
	sheet_cache_reclaim_pending = false;
	while (sheet_cache_total > 0) {
		size_t before = sheet_cache_total;

		sheet_cache_reclaim(SHEET_CACHE_BUDGET);
		if (sheet_cache_total == before)
			break;		/* the rest is all in use */
	}
}

static void sheet_cache_insert(uint64_t key, css_stylesheet *sheet)
{
	struct html_css_sheet_cache_ent *e;
	size_t size = 0;

	if (css_stylesheet_size(sheet, &size) != CSS_OK ||
			size > SHEET_CACHE_BUDGET)
		return;

	/* Make room for this one. */
	sheet_cache_reclaim(size);

	e = malloc(sizeof(*e));
	if (e == NULL)
		return;
	e->key = key;
	e->sheet = sheet;
	e->size = size;
	e->refs = 1;
	e->stamp = ++sheet_cache_clock;
	e->next = sheet_cache;
	sheet_cache = e;
	sheet_cache_total += size;
}

/**
 * Give back a document's reference on a resolved sheet.
 *
 * A sheet the cache does not know (one with @import, or one whose insert
 * failed) is owned by the document alone and destroyed here.
 */
static void sheet_cache_release(css_stylesheet *sheet)
{
	struct html_css_sheet_cache_ent *e;

	for (e = sheet_cache; e != NULL; e = e->next) {
		if (e->sheet == sheet) {
			assert(e->refs > 0);
			e->refs--;
			{ extern void nsk_log(const char *);
			  char b[96];
			  if (nsk_log_enabled) {
				sprintf(b, "SHEETOWN unref ptr=%p refs=%u\n",
					(void *) sheet, e->refs);
				nsk_log(b);
			  } }
			if (e->refs == 0)
				sheet_cache_reclaim_soon();
			return;
		}
	}

	if (nsk_log_enabled) { extern void nsk_log(const char *); char b[96];
	  sprintf(b, "SHEETOWN destroy-uncached ptr=%p\n", (void *) sheet);
	  nsk_log(b); }
	css_stylesheet_destroy(sheet);
}


/**
 * Hand a resolved sheet back, but not before selection has stopped using it.
 *
 * css_select_ctx_append_sheet_scoped() stores the bare css_stylesheet
 * pointer, so a slot that gives up its rebuild while \a select_ctx is live
 * leaves every subsequent selection -- re-box, paint, getComputedStyle from
 * the JS thread -- walking a destroyed sheet. css3test.com rewrites its
 * inline <style> per probe and page-faulted in css__selector_hash_find that
 * way: the hash read back n_slots/slots out of freed memory.
 *
 * Park the reference instead; html_css_late_sheet_cb releases it once the
 * context has been rebuilt without the sheet.
 */
static void html_css_retire_sheet(html_content *c, css_stylesheet *sheet)
{
	css_stylesheet **grown;

	if (sheet == NULL) {
		return;
	}

	if (c->select_ctx == NULL) {
		/* Nothing is selecting against it yet. */
		html_style_features_forget(c, sheet);
		sheet_cache_release(sheet);
		return;
	}

	grown = realloc(c->retired_sheets,
			sizeof(*grown) * (c->retired_sheet_count + 1));
	if (grown == NULL) {
		/* Leak the reference rather than free a sheet in use. */
		return;
	}

	c->retired_sheets = grown;
	c->retired_sheets[c->retired_sheet_count++] = sheet;

	if (nsk_log_enabled) { extern void nsk_log(const char *); char b[96];
	  sprintf(b, "SHEETOWN retire ptr=%p pending=%u\n",
		(void *) sheet, c->retired_sheet_count);
	  nsk_log(b); }
}


/**
 * Same, for the hlcache handle a slot has replaced.
 *
 * A slot whose var() rebuild never happened puts the CSS content's own
 * css_stylesheet into the selection context, so dropping the last handle on
 * that content destroys a sheet selection is still walking.
 */
static void html_css_retire_handle(html_content *c, hlcache_handle *h)
{
	hlcache_handle **grown;

	if (h == NULL) {
		return;
	}

	if (c->select_ctx == NULL) {
		hlcache_handle_release(h);
		return;
	}

	grown = realloc(c->retired_handles,
			sizeof(*grown) * (c->retired_handle_count + 1));
	if (grown == NULL) {
		return;		/* leak rather than free something in use */
	}

	c->retired_handles = grown;
	c->retired_handles[c->retired_handle_count++] = h;

	if (nsk_log_enabled) { extern void nsk_log(const char *); char b[96];
	  sprintf(b, "SHEETOWN retire-handle ptr=%p pending=%u\n",
		(void *) h, c->retired_handle_count);
	  nsk_log(b); }
}


/**
 * Release every sheet parked by html_css_retire_sheet().
 *
 * Safe only where the selection context that referenced them is gone.
 */
static void html_css_drain_retired_sheets(html_content *c)
{
	unsigned int i;

	if (c->retired_sheet_count != 0) {
		if (nsk_log_enabled) { extern void nsk_log(const char *); char b[64];
		  sprintf(b, "SHEETOWN drain n=%u\n", c->retired_sheet_count);
		  nsk_log(b); }

		for (i = 0; i != c->retired_sheet_count; i++) {
			html_style_features_forget(c, c->retired_sheets[i]);
			sheet_cache_release(c->retired_sheets[i]);
		}

		free(c->retired_sheets);
		c->retired_sheets = NULL;
		c->retired_sheet_count = 0;
	}

	if (c->retired_handle_count != 0) {
		if (nsk_log_enabled) { extern void nsk_log(const char *); char b[64];
		  sprintf(b, "SHEETOWN drain-handles n=%u\n",
			c->retired_handle_count);
		  nsk_log(b); }

		for (i = 0; i != c->retired_handle_count; i++) {
			hlcache_handle_release(c->retired_handles[i]);
		}

		free(c->retired_handles);
		c->retired_handles = NULL;
		c->retired_handle_count = 0;
	}
}

static void sheet_cache_fini(void)
{
	guit->misc->schedule(-1, sheet_cache_reclaim_cb, NULL);
	sheet_cache_reclaim_pending = false;

	while (sheet_cache != NULL) {
		struct html_css_sheet_cache_ent *e = sheet_cache;

		sheet_cache = e->next;
		css_stylesheet_destroy(e->sheet);
		free(e);
	}
	sheet_cache_total = 0;
}


/* exported function documented in html/css.h */
nserror html_css_free_stylesheets(html_content *html)
{
	unsigned int i;

	guit->misc->schedule(-1, html_css_process_modified_styles, html);
	guit->misc->schedule(-1, html_css_late_sheet_cb, html);

	/* The document is going away with its selection context, so the
	 * parked references have nothing left to protect. */
	html_css_drain_retired_sheets(html);

	for (i = 0; i != html->stylesheet_count; i++) {
		if (html->stylesheets[i].resolved != NULL) {
			sheet_cache_release(html->stylesheets[i].resolved);
			html->stylesheets[i].resolved = NULL;
		}
		if (html->stylesheets[i].kos_group_sheet != NULL) {
			sheet_cache_release(html->stylesheets[i].kos_group_sheet);
			html->stylesheets[i].kos_group_sheet = NULL;
		}
		if (html->stylesheets[i].sheet != NULL) {
			hlcache_handle_release(html->stylesheets[i].sheet);
		}
		if (html->stylesheets[i].node != NULL) {
			dom_node_unref(html->stylesheets[i].node);
		}
	}
	free(html->stylesheets);

	for (i = 0; i != html->rebuilt_import_count; i++) {
		if (html->rebuilt_imports[i].sheet != NULL) {
			/* Release, not destroy: a cached child (import-free
			 * leaf) is shared with other documents; one the cache
			 * does not know is destroyed by the release. */
			sheet_cache_release(html->rebuilt_imports[i].sheet);
		}
	}
	free(html->rebuilt_imports);
	html->rebuilt_imports = NULL;
	html->rebuilt_import_count = 0;

	return NSERROR_OK;
}


/**
 * Drop every compiled sheet that may be holding a blank import
 *
 * A sheet's own rules do not wait for its @import fetches, so a sheet can be
 * compiled -- into the slot's var() rebuild, and into the per-document cache
 * of rebuilt children, which is where a nested import lives -- while one of
 * its imports is still an empty placeholder. When that import arrives, none
 * of those compilations records which placeholder it was standing on, so they
 * all go. Only sheets that import something are touched, and only once per
 * late import.
 *
 * \param c  Document whose rebuilds are to be dropped
 */
static void html_css_drop_import_rebuilds(html_content *c)
{
	unsigned int i;

	for (i = 0; i != c->rebuilt_import_count; i++) {
		/* Retire, not release: the live selection context holds
		 * these by bare pointer through the parents that import
		 * them. */
		html_css_retire_sheet(c, c->rebuilt_imports[i].sheet);
	}
	free(c->rebuilt_imports);
	c->rebuilt_imports = NULL;
	c->rebuilt_import_count = 0;

	for (i = 0; i != c->stylesheet_count; i++) {
		struct html_stylesheet *s = &c->stylesheets[i];
		uint32_t n = 0;

		if (s->resolved == NULL || s->sheet == NULL)
			continue;
		if (content_get_status(s->sheet) != CONTENT_STATUS_DONE)
			continue;
		if (nscss_get_imports(s->sheet, &n) == NULL || n == 0)
			continue;

		html_css_retire_sheet(c, s->resolved);
		s->resolved = NULL;
		s->cp_collected = false;
		s->kos_rw_nil_key = 0;
	}
}


/* exported function documented in html/css.h */
nserror html_css_quirks_stylesheets(html_content *c)
{
	nserror ns_error = NSERROR_OK;
	hlcache_child_context child;

	assert(c->stylesheets != NULL);

	if (c->quirks == DOM_DOCUMENT_QUIRKS_MODE_FULL) {
		child.charset = c->encoding;
		child.quirks = c->base.quirks;

		ns_error = hlcache_handle_retrieve(html_quirks_stylesheet_url,
				0, content_get_url(&c->base), NULL,
				html_convert_css_callback, c, &child,
				CONTENT_CSS,
				&c->stylesheets[STYLESHEET_QUIRKS].sheet);
		if (ns_error != NSERROR_OK) {
			return ns_error;
		}

		c->base.active++;
		NSLOG(netsurf, INFO, "%d fetches active", c->base.active);
	}

	return ns_error;
}


/* exported function documented in html/css.h */
nserror html_css_new_stylesheets(html_content *c)
{
	nserror ns_error;
	hlcache_child_context child;

	if (c->stylesheets != NULL) {
		return NSERROR_OK; /* already initialised */
	}

	/* stylesheet 0 is the base style sheet,
	 * stylesheet 1 is the quirks mode style sheet,
	 * stylesheet 2 is the adblocking stylesheet,
	 * stylesheet 3 is the user stylesheet */
	c->stylesheets = calloc(STYLESHEET_START,
			sizeof(struct html_stylesheet));
	if (c->stylesheets == NULL) {
		return NSERROR_NOMEM;
	}

	c->stylesheets[STYLESHEET_BASE].sheet = NULL;
	c->stylesheets[STYLESHEET_QUIRKS].sheet = NULL;
	c->stylesheets[STYLESHEET_ADBLOCK].sheet = NULL;
	c->stylesheets[STYLESHEET_USER].sheet = NULL;
	c->stylesheet_count = STYLESHEET_START;

	child.charset = c->encoding;
	child.quirks = c->base.quirks;

	ns_error = hlcache_handle_retrieve(html_default_stylesheet_url, 0,
			content_get_url(&c->base), NULL,
			html_convert_css_callback, c, &child, CONTENT_CSS,
			&c->stylesheets[STYLESHEET_BASE].sheet);
	if (ns_error != NSERROR_OK) {
		return ns_error;
	}

	c->base.active++;
	NSLOG(netsurf, INFO, "%d fetches active", c->base.active);


	if (nsoption_bool(block_advertisements)) {
		ns_error = hlcache_handle_retrieve(html_adblock_stylesheet_url,
				0, content_get_url(&c->base), NULL,
				html_convert_css_callback,
				c, &child, CONTENT_CSS,
				&c->stylesheets[STYLESHEET_ADBLOCK].sheet);
		if (ns_error != NSERROR_OK) {
			return ns_error;
		}

		c->base.active++;
		NSLOG(netsurf, INFO, "%d fetches active", c->base.active);

	}

	ns_error = hlcache_handle_retrieve(html_user_stylesheet_url, 0,
			content_get_url(&c->base), NULL,
			html_convert_css_callback, c, &child, CONTENT_CSS,
			&c->stylesheets[STYLESHEET_USER].sheet);
	if (ns_error != NSERROR_OK) {
		return ns_error;
	}

	c->base.active++;
	NSLOG(netsurf, INFO, "%d fetches active", c->base.active);

	return ns_error;
}


/**
 * Run the author-stylesheet rewrite pipeline over a sheet's source.
 *
 * These are the emulations libcss needs help with (var(), @layer, @supports,
 * grid, logical properties, gap, ...). They apply to any author sheet, no
 * matter whether the document linked it or another sheet @import'ed it.
 *
 * \param c        Content the sheet belongs to (for the media width)
 * \param src      Sheet source bytes
 * \param srclen   Number of bytes in \a src
 * \param out_len  Receives the length of the returned buffer
 * \return newly malloc()'d rewritten source (caller frees), or NULL if no
 *         pass changed anything.
 */
static char *html_css_rewrite_sheet_inner(html_content *c,
		const uint8_t *src, size_t srclen, uint32_t scope,
		size_t *out_len);

/* One line per rewrite pass that ran, so "css rewrite 3.4s" can be attributed
 * to a pass rather than to the pipeline. Quiet for the small sheets -- a page
 * links dozens of them and only the megabyte bundles are worth a line -- so a
 * pass is reported when it cost a tick or when the text it walked was big
 * enough that a zero is itself the answer. */
static void nsk_timecss_pass(const char *what, uint64_t t0,
		size_t inlen, size_t outlen, int changed)
{
	extern void nsk_log(const char *);
	unsigned us = (unsigned) ((nsk_prof_now() - t0) / 1000);
	char b[128];

	if (us == 0 && inlen < 256 * 1024)
		return;

	sprintf(b, "CSSPASS %-13s %6u us  %u -> %u%s\n", what, us,
		(unsigned) inlen, (unsigned) outlen, changed ? "" : "  (nop)");
	nsk_log(b);
}

/* Leave-one-out over the rewrites a fused walk contains: run the walk once
 * with everything armed, then once per rewrite with that one rewrite masked
 * out, and report the difference. What a rewrite costs is not what it costs
 * ALONE -- the walk offers every armed rewrite each byte in its trigger set,
 * the sets overlap heavily, and the dispatch is most of the bill. Taking one
 * away is the only honest way to price it.
 *
 * Runs in the browser rather than a host harness because the host does not
 * model this target: pass for pass, the device/host ratio on ibm.com's
 * bundles runs from 3x to 41x, so the shape does not carry over. Behind
 * css_rw_profile because it costs one extra walk per rewrite. */
struct nsk_rw_probe {
	const char *name;
	unsigned int flag;
};

static void nsk_css_rw_profile(const char *what, const char *base, size_t blen,
		unsigned int scan, const struct nsk_rw_probe *probe,
		char *(*fn)(const char *, size_t, unsigned int, size_t *))
{
	extern void nsk_log(const char *);
	unsigned int armed = 0;
	uint64_t t0;
	unsigned base_us;
	char b[128];
	int i;

	for (i = 0; probe[i].name != NULL; i++)
		armed |= (scan & probe[i].flag);
	if (armed == 0)
		return;

	/* The walk with everything on, as the pipeline runs it. */
	{
		size_t n = 0;
		t0 = nsk_prof_now();
		free(fn(base, blen, scan, &n));
		base_us = (unsigned) ((nsk_prof_now() - t0) / 1000);
	}

	sprintf(b, "CSSRWPROF %s all %u us  %u bytes\n", what, base_us,
		(unsigned) blen);
	nsk_log(b);

	for (i = 0; probe[i].name != NULL; i++) {
		size_t n = 0;
		unsigned us;

		if ((scan & probe[i].flag) == 0) {
			sprintf(b, "CSSRWPROF %s   %-14s -  (not armed)\n",
				what, probe[i].name);
			nsk_log(b);
			continue;
		}

		t0 = nsk_prof_now();
		free(fn(base, blen, scan & ~probe[i].flag, &n));
		us = (unsigned) ((nsk_prof_now() - t0) / 1000);

		/* Signed: a rewrite that costs less than the noise reads
		 * negative, and rounding a negative to 0 would quietly turn
		 * "too small to measure" into "free". */
		sprintf(b, "CSSRWPROF %s   %-14s %+d us\n", what,
			probe[i].name, (int) base_us - (int) us);
		nsk_log(b);
	}
}

static const struct nsk_rw_probe nsk_rw_decls[] = {
	{ "filter-invert", NSCSS_SCAN_INVERT    },
	{ "gradients",     NSCSS_SCAN_GRADIENT  },
	{ "logical",       NSCSS_SCAN_LOGICAL   },
	{ "inset",         NSCSS_SCAN_INSET     },
	{ "intrinsic",     NSCSS_SCAN_INTRINSIC },
	{ "hidden",        NSCSS_SCAN_HIDDEN    },
	{ NULL, 0 }
};

static const struct nsk_rw_probe nsk_rw_prevar[] = {
	{ "color-scheme",  NSCSS_SCAN_COLOR_SCHEME },
	{ "subgrid",       NSCSS_SCAN_SUBGRID      },
	{ "modern-sel",    NSCSS_SCAN_MODERN_SEL   },
	{ "sel-compat",    NSCSS_SCAN_SEL_COMPAT   },
	{ "aspect",        NSCSS_SCAN_ASPECT       },
	{ "text-fill",     NSCSS_SCAN_TEXTFILL     },
	{ "at-property",   NSCSS_SCAN_ATPROPERTY   },
	{ NULL, 0 }
};

static char *html_css_rewrite_sheet(html_content *c,
		const uint8_t *src, size_t srclen, uint32_t scope,
		size_t *out_len)
{
	uint64_t nsk_t0 = nsk_prof_begin();
	char *nsk_r = html_css_rewrite_sheet_inner(c, src, srclen, scope,
			out_len);

	nsk_prof_end(NSK_PROF_CSS_REWRITE, nsk_t0);
	return nsk_r;
}

static char *html_css_rewrite_sheet_inner(html_content *c,
		const uint8_t *src, size_t srclen, uint32_t scope,
		size_t *out_len)
{
	size_t rlen = 0;
	char *res = NULL;
	/* Whether this sheet is IN a shadow tree, which is what decides
	 * whether its `:host` rules address anything at all. */
	const bool in_shadow = (scope != 0);
	/* One scan of the source arms the passes below; without it each of
	 * them walks the whole sheet again just to reject it (measured on an
	 * 880K sheet: 41 ms of an 81 ms pipeline went on passes that changed
	 * nothing). */
	uint64_t nsk_s0 = nsk_prof_now();
	unsigned int scan = nscss_prescan_sheet((const char *) src, srclen);

	nsk_timecss_pass("prescan", nsk_s0, srclen, srclen, 1);
	if (srclen >= 256 * 1024) if (nsk_log_enabled) {
		extern void nsk_log(const char *);
		char b[64];
		sprintf(b, "CSSPASS scan=0x%x\n", scan);
		nsk_log(b);
	}

/* The scan is never re-run: it costs a pass over the whole text, which is
 * the same order as the guards it exists to replace, and re-scanning after
 * every rewrite made the pipeline slower than not scanning at all (measured
 * on the device: css rewrite 5.85M -> 7.93M kcyc). A pass that can hand a
 * LATER pass a token the source never had instead just declares that token
 * armed -- see \a adds below.
 *
 * Every pass that emits text was checked against every later pass's tokens.
 * Only one can arm one: color-scheme mints a --name. (var() substitution
 * used to be the other, pasting arbitrary values in for the seven decl
 * rewrites -- it no longer pastes anything, see the var pass below.)
 * Carriers (column-rule-*), physical properties, `align-self:flex-start` and
 * `url("x-grad:..")` match nothing downstream, and the flattening passes only
 * ever REMOVE nesting, which makes a flag go stale in the safe direction: the
 * pass runs and rejects itself. */

/* Run one rewrite pass over the text as it stands, if \a mask says the text
 * has anything for it. \a expr is the call, written in terms of `base`,
 * `blen` and `&nlen`. mask 0 = always run. \a adds are the flags this pass
 * arms for the passes after it when it rewrites something.
 *
 * \a name is only for the per-pass timing line: "CSS 10.8s" on a 3MB bundle
 * is answerable down to the pipeline, but not to which of the ten passes,
 * and the passes differ by an order of magnitude in what they cost. */
#define NS_CSS_PASS(name, mask, adds, expr) do {			\
		const char *base = res != NULL ?			\
			res : (const char *) src;			\
		size_t blen = res != NULL ? rlen : srclen;		\
		size_t nlen = 0;					\
		uint64_t nsk_p0;					\
		char *nres;						\
									\
		if ((mask) != 0 && (scan & (mask)) == 0)		\
			break;						\
		nsk_p0 = nsk_prof_now();				\
		nres = (expr);						\
		if (nres != NULL) {					\
			free(res);					\
			res = nres;					\
			rlen = nlen;					\
			scan |= (adds);					\
		}							\
		nsk_timecss_pass((name), nsk_p0, blen,			\
			nres != NULL ? nlen : blen, nres != NULL);	\
	} while (0)

	/* @layer used to be flattened here -- the wrappers stripped -- because
	 * libcss dropped every rule inside an unknown at-rule, which for a
	 * Tailwind v4 site is the whole sheet. libcss now parses @layer itself
	 * AND ranks it: a layered rule loses to every unlayered rule of the
	 * same origin whatever the specificities (CSS Cascade 5 6.1, see
	 * css__selector_rank()). Flattening cannot express that -- it left
	 * tomshardware.com's `@layer legacy` widget margins beating Tailwind's
	 * unlayered `*{margin:0}` preflight, a 60px blank strip above the
	 * masthead -- so the text must reach libcss with its layers intact.
	 * hosttools/rulecount.exe confirms nothing is lost by that: 2322
	 * selector rules kept either way for the sheet above.
	 */

	/* Step 0.3: drop top-level @media that cannot apply at this viewport,
	 * BEFORE anything else walks the text. libcss parses every breakpoint
	 * and only then ignores it when selecting, so a responsive sheet pays
	 * for all of them: 47% of discord.com's 2.5MB bundle is mobile and
	 * wide-desktop blocks, and on ibm.com's two megabyte bundles this
	 * costs 90ms and removes 331KB that the eight passes after it would
	 * otherwise each have walked. Every drop was cross-checked against
	 * libcss's own media evaluator -- see nscss_prune_media.
	 *
	 * The flag is cleared afterwards because the three flattening passes
	 * below hoist at-rules to top level: `adds` re-arms it for exactly the
	 * @media this run could not have seen, and the second prune below
	 * handles those. A sheet with no hoisting pays for one prune, not
	 * two. */
	NS_CSS_PASS("prune-media",
		NSCSS_SCAN_MEDIA_TOP, 0,
		nscss_prune_media(base, blen,
			FIXTOINT(c->media.width), &nlen));
	scan &= ~NSCSS_SCAN_MEDIA_TOP;

	/* Step 0.4: `:host,:root{...}` -> `:root{...}`.
	 * A shadow selector in a DOCUMENT sheet can never match, and their
	 * presence was costing the whole rule -- which for Tailwind v4 is the
	 * entire theme palette (olx.ua's masthead background). Inside a shadow
	 * tree they do match, and `in_shadow` is what tells the two apart:
	 * component CSS is routinely shipped BOTH ways on one page, so the
	 * same bytes must be rewritten differently depending on the slot. */
	NS_CSS_PASS("shadow-sel",
		NSCSS_SCAN_SHADOW, 0,
		nscss_drop_shadow_selectors_scoped(base, blen, &nlen,
			in_shadow));

	/* Step 0.5 RETIRED: @supports blocks used to be unwrapped here,
	 * because libcss discarded every one of them and sites that gate
	 * their whole grid layout behind a feature query (BBC's card rows)
	 * lost it. libcss now parses @supports and evaluates the condition
	 * for real -- by running the property's own parser, so the answer is
	 * exactly what this engine can apply (src/parse/supports.c).
	 *
	 * The unwrap could only ever be a guess, and it guessed by substring:
	 * any condition containing "grid" was treated as supported. That made
	 * `@supports (grid-template-rows: subgrid)` true, and eBay's home page
	 * keeps its ENTIRE "Today's Deals" carousel inside one -- a real
	 * subgrid layout this engine cannot do. Unwrapped, the strip became a
	 * grid whose six `minmax(0, auto)` rows all sized to 0: a collapsed
	 * carousel with nothing but a horizontal scrollbar where the cards
	 * should be. Left to libcss the condition is false, the block is
	 * dropped, and the site's own `display: flex` fallback -- the same
	 * one the page's other carousels already use -- renders it. */

	/* Step 0.55: @container blocks whose
	 * condition holds for the viewport ->
	 * top level. libcss drops all of them,
	 * and CNN keeps much of its card/rail
	 * layout inside container queries. */
	NS_CSS_PASS("container",
		NSCSS_SCAN_CONTAINER, NSCSS_SCAN_MEDIA_TOP,
		nscss_unwrap_container(base, blen,
			FIXTOINT(c->media.width), &nlen));

	/* Step 0.56: CSS Nesting -> top-level rules.
	 * libcss reads a nested ruleset as a broken
	 * declaration and drops the rest of the
	 * enclosing block with it; redhat.com's whole
	 * no-JS footer layout is authored nested.
	 * Must precede the nested-@media and
	 * selector-compat passes, which is where the
	 * hoisted at-rules and selectors land.
	 * This is the one pass with no token to look
	 * for: the scan arms it on a `{` inside a
	 * non-at-rule block, which is what it acts on. */
	NS_CSS_PASS("nesting",
		NSCSS_SCAN_NESTING, NSCSS_SCAN_MEDIA_TOP,
		nscss_flatten_css_nesting(base, blen, &nlen));

	/* Step 0.57: @media nested inside @media.
	 * libcss only takes @media at top level;
	 * nested ones are read as a selector and
	 * their body discarded. bbc.com puts all of
	 * its responsive padding one level down. */
	NS_CSS_PASS("nested-media",
		NSCSS_SCAN_MEDIA, NSCSS_SCAN_MEDIA_TOP,
		nscss_flatten_nested_media(base, blen,
			FIXTOINT(c->media.width), &nlen));

	/* Step 0.575: prune again, for the @media the
	 * three passes above lifted to top level.
	 * Armed only by their `adds` -- step 0.3
	 * cleared the prescan's own bit -- so a sheet
	 * that hoisted nothing does not pay for a
	 * second walk. */
	NS_CSS_PASS("prune-hoisted",
		NSCSS_SCAN_MEDIA_TOP, 0,
		nscss_prune_media(base, blen,
			FIXTOINT(c->media.width), &nlen));

	/* Steps 0.58 to 0.7, in one walk. Five rewrites used to have a pass
	 * each here:
	 *
	 *   color-scheme          -> --ns-color-scheme, so light-dark() can
	 *                            be resolved per element during var()
	 *                            substitution
	 *   grid-template-*:subgrid -> a --ns-subgrid-* carrier (libcss drops
	 *                            the declaration and the item's children
	 *                            then stack in one column)
	 *   :any-link, :focus-visible -> forms libcss parses, so it stops
	 *                            dropping those rules
	 *   Selectors 4 -> 3      -> libcss drops any rule with a compound
	 *                            `:not()` or an `:is()`, which is nearly
	 *                            every CNN rule
	 *   ::before/::after empty aspect spacers -> aspect-ratio on the base
	 *                            element (no generated content in
	 *                            NetSurf; OLX card photos). Not padding:
	 *                            the spacer's percentage resolves against
	 *                            the element, the element's own against
	 *                            its parent, which 3x-stretched
	 *                            seznam.cz's 32.9%-wide thumbs.
	 *
	 * The last two read a whole selector and a whole rule, so inside the
	 * walk they run on the braces over the text emitted so far -- which
	 * is what the three before them produced, exactly as the sequence
	 * gave. See nscss_rewrite_decls() below for the other half, and
	 * hosttools/fusetest.c for the equivalence check.
	 *
	 * It used to arm NSCSS_SCAN_CUSTOMPROP as well, for the var() pass to
	 * see the --name color-scheme mints. That pass is gone; nothing reads
	 * the flag now.
	 *
	 * Two more joined the walk, having each cost a full scan-and-copy of
	 * the whole sheet for a handful of bytes (on ibm.com: 450ms to change
	 * 54 bytes, and 370ms to change 12):
	 *
	 *   -webkit-text-fill-color -> color. The fill colour is the only
	 *                            place the gradient-text idiom says the
	 *                            text is transparent, and
	 *                            background-clip:text only paints text
	 *                            that is. Before var() resolution, so a
	 *                            var() fill is resolved with every other
	 *                            value.
	 *   text-shadow           -> color, but only in a block that has just
	 *                            made its own text invisible. That is the
	 *                            98.css button label: a transparent glyph
	 *                            with an unblurred shadow under it, where
	 *                            the shadow is the only thing there was
	 *                            ever anything to paint.
	 *   @property initial values -> the fallback of every fallback-less
	 *                            var() naming one, so an undefined
	 *                            reference is not invalid at
	 *                            computed-value time. Must precede both
	 *                            var() resolution and the translate
	 *                            rewrite below, which read those
	 *                            references.
	 *
	 * Neither reads what another rewrite in the group wrote: the rename
	 * only ever produces `color`, and the fallback only ever lands inside
	 * a var() none of the others match. The @property REGISTRY is the one
	 * thing that cannot be offered an offset at a time -- Tailwind emits
	 * its blocks after the uses -- so nscss_rewrite_prevar() collects it
	 * up front and only the substitution runs in the walk. */
	if (nsoption_bool(css_rw_profile) && srclen >= 256 * 1024) {
		nsk_css_rw_profile("prevar", res != NULL ? res :
			(const char *) src, res != NULL ? rlen : srclen,
			scan, nsk_rw_prevar, nscss_rewrite_prevar);
	}

	NS_CSS_PASS("fuse-prevar",
		NSCSS_SCAN_COLOR_SCHEME | NSCSS_SCAN_SUBGRID |
			NSCSS_SCAN_SVGSTROKE |
			NSCSS_SCAN_MODERN_SEL | NSCSS_SCAN_SEL_COMPAT |
			NSCSS_SCAN_ASPECT | NSCSS_SCAN_TEXTFILL |
			NSCSS_SCAN_TEXTSHADOW | NSCSS_SCAN_WKSCROLLBAR |
			NSCSS_SCAN_ATPROPERTY | NSCSS_SCAN_VAR, 0,
		nscss_rewrite_prevar(base, blen, scan, &nlen));

	/* Custom properties RETIRED, in two steps.
	 *
	 * The substitution went first: libcss resolves var() per element with
	 * the real cascade behind it, so this pass had been emitting every
	 * reference verbatim while still paying to index the sheet by
	 * selector, collect each block's definitions and copy the text twice
	 * per block. On ibm.com's two megabyte bundles that was 1.04s for a
	 * 0-byte change -- and, because a non-NULL return means "rewritten",
	 * a libcss re-parse of sheets nothing else had touched.
	 *
	 * What remained was registering this sheet's --names into the
	 * document palette, which nsk_expand_arg() in gradient.c reads when a
	 * colour stop is a var() (netflix.com's `var(--Red-red-500,#e50914)`).
	 * That is redundant: html_css_new_selection_context() collects the
	 * palette from every sheet's SOURCE, and from every @import'ed
	 * child's, before the first rewrite runs -- the same invariant the
	 * compiled-sheet cache already relies on to skip the rewrite entirely
	 * on a hit (see html_css_rebuild_import). Collecting again off the
	 * REWRITTEN text can only ever find a subset of those names plus the
	 * `--ns-color-scheme` / `--ns-subgrid-*` carriers this pipeline mints
	 * itself, and no author gradient names those. 0.36s for nothing. */

	/* Everything past var() in one walk. Seven rewrites used to have a
	 * pass each here:
	 *
	 *   filter:invert(N)      -> a column-rule-color carrier, so a dark
	 *                            header can recolour a black icon
	 *   linear-gradient()     -> url("x-grad:.."), painted at redraw time
	 *   place-x:              -> align-x + justify-x (libcss predates them)
	 *   inset:0               -> the four offsets, so absolutely
	 *                            positioned overlays fill their card
	 *   max-width:<intrinsic> -> an align-self carrier
	 *   hidden idioms         -> display:none / visibility:hidden
	 *
	 * Each of them scanned the whole sheet and built a whole new copy of
	 * it to hand to the next: on youtube's 3.1MB kevlar sheet that was
	 * seven scans and six 3MB copies, about 2s of the 4.8s this pipeline
	 * spent. They are all local to a declaration (or, for the last, a
	 * block), and none reads what an earlier one wrote, so one walk can
	 * offer every offset to each in turn -- byte for byte the same result
	 * (hosttools/fusetest.c), for a little over half the time.
	 *
	 * `scan` is passed rather than re-derived: the walk arms only the
	 * rewrites whose token the prescan actually found. */
	if (nsoption_bool(css_rw_profile) && srclen >= 256 * 1024) {
		nsk_css_rw_profile("decls", res != NULL ? res :
			(const char *) src, res != NULL ? rlen : srclen,
			scan, nsk_rw_decls, nscss_rewrite_decls);
	}

	NS_CSS_PASS("fuse-decls",
		NSCSS_SCAN_INVERT |
			NSCSS_SCAN_GRADIENT | NSCSS_SCAN_LOGICAL |
			NSCSS_SCAN_INSET | NSCSS_SCAN_INTRINSIC |
			NSCSS_SCAN_HIDDEN, 0,
		nscss_rewrite_decls(base, blen, scan, &nlen));

#undef NS_CSS_PASS

	*out_len = rlen;
	return res;
}


/**
 * Collect the custom-property definitions of a sheet's @import'ed children.
 *
 * \param sheet        Content of the importing sheet
 * \param media_width  Viewport width in CSS px, for @media evaluation
 * \param depth        Recursion depth (imports nest)
 */
static void html_css_collect_imports(struct hlcache_handle *sheet,
		int media_width, unsigned int depth)
{
	struct nscss_import *imports;
	uint32_t count = 0;
	uint32_t i;

	if (depth > 8) {
		/* Import chains are shallow in practice; the cap is only
		 * here so a cycle cannot run away. */
		return;
	}

	imports = nscss_get_imports(sheet, &count);
	if (imports == NULL) {
		return;
	}

	for (i = 0; i < count; i++) {
		struct content *sc;
		const uint8_t *src;
		size_t srclen;

		if (imports[i].c == NULL || imports[i].pending)
			continue;

		sc = hlcache_handle_get_content(imports[i].c);
		if (sc == NULL)
			continue;

		src = content__get_source_data(sc, &srclen);
		if (src != NULL)
			nscss_customprops_collect((const char *) src, srclen,
					media_width);

		html_css_collect_imports(imports[i].c, media_width, depth + 1);
	}
}


/**
 * Rebuild an @import'ed stylesheet with the author rewrites applied.
 *
 * Registered with nscss_create_sheet_from_data() so a rebuilt parent links to
 * rebuilt children rather than the raw parsed ones. Results are cached on the
 * content: a sheet imported from several places is rewritten once, and the
 * cache doubles as the cycle guard -- an entry with a NULL sheet marks a
 * rebuild that is still in progress further up the stack.
 *
 * \param child  Content of the imported sheet
 * \param pw     The html_content owning the rebuild
 * \return rebuilt sheet, or NULL to use the original
 */
static css_stylesheet *html_css_rebuild_import(struct hlcache_handle *child,
		void *pw)
{
	html_content *c = pw;
	struct content *sc;
	const uint8_t *src;
	size_t srclen;
	size_t rlen = 0;
	char *res;
	nsurl *surl_ns;
	css_stylesheet *sheet;
	bool quirks = false;
	bool cacheable = false;
	uint64_t ckey = 0;
	unsigned int i;
	unsigned int slot;

	for (i = 0; i != c->rebuilt_import_count; i++) {
		if (c->rebuilt_imports[i].handle == child) {
			return c->rebuilt_imports[i].sheet;
		}
	}

	sc = hlcache_handle_get_content(child);
	if (sc == NULL) {
		return NULL;
	}
	src = content__get_source_data(sc, &srclen);
	surl_ns = content_get_url(sc);
	if (src == NULL || surl_ns == NULL) {
		return NULL;
	}

	{
		struct html_rebuilt_import *temp;

		temp = realloc(c->rebuilt_imports, sizeof(*temp) *
				(c->rebuilt_import_count + 1));
		if (temp == NULL) {
			return NULL;
		}
		c->rebuilt_imports = temp;
		slot = c->rebuilt_import_count++;
		c->rebuilt_imports[slot].handle = child;
		c->rebuilt_imports[slot].sheet = NULL;
	}

	/* Parse the rebuild with the same quirks permission as the original:
	 * quirks documents rely on lenient parsing (unprefixed hex colours,
	 * unitless lengths), and rebuilding with quirks off would silently
	 * drop declarations the original sheet accepted. */
	/* Read it off the content, not off the sheet: asking the sheet would
	 * force the original to be parsed (see nscss_get_stylesheet), which
	 * is exactly the parse this rebuild exists to replace. */
	quirks = nscss_get_quirks(child);

	/* The same cross-document cache the top-level slots use, under the
	 * same rule: only an import-FREE sheet may be shared (a compiled
	 * importer points at children some one document owns). That rule
	 * used to keep every sheet of an @import-organised theme out of the
	 * cache -- phpBB reaches all four of its big sheets through a
	 * table-of-contents stylesheet, so the whole theme was rebuilt on
	 * every navigation while the cache sat empty. The leaves are where
	 * the bytes are; cache them and the importer's own rebuild is a few
	 * hundred bytes of @import lines.
	 *
	 * Same key recipe as the top level: libcss never destroys registered
	 * imports (it comments so in stylesheet.c), so one compiled child may
	 * sit in any number of live parents. Skipping the rewrite on a hit is
	 * sound for the same reason it is at the top level: the document's
	 * var() palette was collected from every sheet's SOURCE up front
	 * (html_css_collect_imports), not as a side effect of rewriting. */
	{
		uint32_t nimp = 0;

		if (nscss_get_imports(child, &nimp) == NULL || nimp == 0) {
			uint64_t shash = html_css_fnv1a64(src, srclen);
			uint64_t pal = html_css_palette_key(src, srclen,
					nscss_customprops_fingerprint());

			if (pal != 0)
				pal = html_css_grad_palette_key(shash, src,
						srclen, pal);

			cacheable = true;
			ckey = sheet_cache_key_h(shash,
					nsurl_access(surl_ns), quirks,
					FIXTOINT(c->media.width),
					FIXTOINT(c->media.height),
					c->enable_scripting, pal,
					c->css_rewrite_scope != 0);
			sheet = sheet_cache_lookup(ckey);
			if (sheet != NULL) {
				extern void nsk_log(const char *);
				char b[96];

				if (nsk_log_enabled) {
					sprintf(b, "SHEETCACHE hit child "
						"src=%u total=%u\n",
						(unsigned) srclen,
						(unsigned) sheet_cache_total);
					nsk_log(b);
				}
				c->rebuilt_imports[slot].sheet = sheet;
				return sheet;
			}
		}
	}

	res = html_css_rewrite_sheet(c, src, srclen,
			c->css_rewrite_scope, &rlen);
	if (res == NULL) {
		uint32_t n = 0;

		if (nscss_get_imports(child, &n) == NULL || n == 0) {
			/* Nothing to rewrite and nothing imported: the
			 * original sheet will do. */
			return NULL;
		}

		/* A sheet that is only a list of @import rules (phpBB's
		 * outset/theme/stylesheet.css is exactly that) has nothing
		 * of its own to rewrite, but it still has to be rebuilt --
		 * otherwise it keeps pointing at the raw children and the
		 * rewrites made for them are thrown away. */
		res = malloc(srclen);
		if (res == NULL) {
			return NULL;
		}
		memcpy(res, src, srclen);
		rlen = srclen;
	}

	sheet = nscss_create_sheet_from_data((const uint8_t *) res, rlen, NULL,
			nsurl_access(surl_ns), quirks, child,
			html_css_rebuild_import, c);
	free(res);

	c->rebuilt_imports[slot].sheet = sheet;

	if (cacheable && sheet != NULL) {
		sheet_cache_insert(ckey, sheet);
		if (nsk_log_enabled) { extern void nsk_log(const char *);
		  char b[96];
		  sprintf(b, "SHEETCACHE store child total=%u\n",
			(unsigned) sheet_cache_total);
		  nsk_log(b); }
	}

	return sheet;
}



/* Attribution logging: wall-clock microseconds for each stage of the context
 * build, so a "CSS took Xs" question is answerable from the log alone. */
/* ---- Freeze-merge of settled inline sheets ---------------------------
 *
 * libcss selects against every sheet in the context separately: for each
 * element it probes each sheet's selector hash by tag, by every class the
 * element carries, by id, by the universal key, and asks libdom for every
 * attribute key the sheet mentions. That is ~12 probes per sheet per element
 * regardless of whether the sheet has a single rule for it. speedtest.net
 * keeps 86 emotion SSR <style> tags of 30-900 bytes each: 2.2 ms of
 * match+cascade per element, against 0.4 ms for the same document served
 * with 9 sheets (REBOXFULL 3920 ms vs 810 ms for ~1880 selections).
 *
 * Firefox (Stylo) flattens every author sheet into one selector map and
 * WebKit builds one author RuleSet from all of them; this does the same at
 * the source level, for the sheets where it is safe and cheap: a run of
 * consecutive inline <style> slots, document scope, no media attribute, no
 * @import/@namespace/@charset, balanced braces, whose text has not changed
 * for KOS_MERGE_QUIET_MS. Their sources are concatenated in slot order --
 * which IS cascade order -- and compiled through the same rewrite pipeline
 * and compiled-sheet cache as any slot, keyed on the concatenation. The
 * merged sheet is appended in place of the run; the members' own compiled
 * sheets are still built (cache hits, they are what the late-sheet delta
 * compares), so forming a run changes nothing the delta can see: no style
 * cache drop, no re-box.
 *
 * A tag still receiving rules (emotion's live insertRule target) never
 * settles and stays a sheet of its own, keeping the append-safe path for
 * it. A member that changes later fails the settle test on the next
 * build, the run re-forms without it (one merged recompile), and it goes
 * back to being appended alone.
 */

static void nsk_timecss(const char *what, uint64_t t0);

/* How long a slot's text must stay unchanged before it may join a run. */
#define KOS_MERGE_QUIET_MS 2000
/* Runs shorter than this are not worth a merged compile. */
#define KOS_MERGE_MIN 3

/* Balanced braces outside strings and comments: a truncated member would
 * swallow every rule of every member after it. */
static bool html_css_src_balanced(const uint8_t *s, size_t n)
{
	size_t i = 0;
	int depth = 0;

	while (i < n) {
		uint8_t ch = s[i];

		if (ch == '/' && i + 1 < n && s[i + 1] == '*') {
			i += 2;
			while (i + 1 < n && !(s[i] == '*' && s[i + 1] == '/'))
				i++;
			i += 2;
			continue;
		}
		if (ch == '"' || ch == '\'') {
			uint8_t q = ch;

			i++;
			while (i < n && s[i] != q) {
				if (s[i] == '\\')
					i++;
				i++;
			}
			i++;
			continue;
		}
		if (ch == '{') {
			depth++;
		} else if (ch == '}') {
			if (--depth < 0)
				return false;
		}
		i++;
	}
	return depth == 0;
}

/*
 * The per-slot source fingerprint (html_stylesheet::kos_fp_*).
 *
 * Three groups, each taken only when something asks for it:
 *
 *   HASH   FNV-1a 64 of the bytes. Wanted by the duplicate scan (to reject
 *          a pair before memcmp) and by the compiled-sheet cache key, which
 *          used to hash the whole source again on every context build.
 *   PAL    "contains gradient(" and "contains var(", the two searches
 *          html_css_palette_key() makes -- also once per build per slot.
 *   MERGE  the freeze-merge admission tests: @import / @namespace /
 *          @charset present, and whether the braces balance. Four more
 *          passes, and only inline <style> slots ever ask.
 *
 * All of them are pure functions of the bytes. The identity that says the
 * bytes are the same is (handle, source pointer, length): a slot given a new
 * sheet gets a new handle -- and the two places that re-point a live slot
 * (html_css_process_modified_style(), and the fetch retry in
 * html_convert_css_callback()) clear the fingerprint outright, so a reused
 * handle address cannot answer for the sheet that used to be there. A source
 * still arriving has a different length, and one that moved while growing
 * has a different pointer. Nothing in between rewrites a stylesheet's source
 * in place.
 */
#define KOS_FP_HAVE_HASH	(1u << 0)
#define KOS_FP_HAVE_PAL		(1u << 1)
#define KOS_FP_HAVE_MERGE	(1u << 2)
#define KOS_FP_GRADIENT		(1u << 3)
#define KOS_FP_VAR		(1u << 4)
#define KOS_FP_IMPORT		(1u << 5)
#define KOS_FP_NAMESPACE	(1u << 6)
#define KOS_FP_CHARSET		(1u << 7)
#define KOS_FP_BALANCED		(1u << 8)

/**
 * Read a slot's source and make sure its fingerprint describes it.
 *
 * \param s        Slot
 * \param src_out  Updated with the source bytes
 * \param len_out  Updated with their length
 * \return whether the slot has a readable, non-empty source
 */
static bool html_css_slot_fp(struct html_stylesheet *s,
		const uint8_t **src_out, size_t *len_out)
{
	struct content *sc;
	const uint8_t *src;
	size_t len = 0;

	if (s->sheet == NULL)
		return false;
	sc = hlcache_handle_get_content(s->sheet);
	if (sc == NULL)
		return false;
	src = content__get_source_data(sc, &len);
	if (src == NULL || len == 0)
		return false;

	if (s->kos_fp_handle != s->sheet || s->kos_fp_src != src ||
			s->kos_fp_len != len) {
		s->kos_fp_handle = s->sheet;
		s->kos_fp_src = src;
		s->kos_fp_len = len;
		s->kos_fp_flags = 0;
	}

	*src_out = src;
	*len_out = len;
	return true;
}

/** The source hash, computed on first ask. */
static uint64_t html_css_slot_fp_hash(struct html_stylesheet *s,
		const uint8_t *src, size_t len)
{
	if ((s->kos_fp_flags & KOS_FP_HAVE_HASH) == 0) {
		s->kos_fp_hash = html_css_fnv1a64(src, len);
		s->kos_fp_flags |= KOS_FP_HAVE_HASH;
	}

	return s->kos_fp_hash;
}

/** The two palette-key searches, made on first ask. */
static unsigned int html_css_slot_fp_pal(struct html_stylesheet *s,
		const uint8_t *src, size_t len)
{
	if ((s->kos_fp_flags & KOS_FP_HAVE_PAL) == 0) {
		unsigned int f = KOS_FP_HAVE_PAL;

		if (html_css_src_has(src, len, "gradient(", 9))
			f |= KOS_FP_GRADIENT;
		if (html_css_src_has(src, len, "var(", 4))
			f |= KOS_FP_VAR;
		s->kos_fp_flags |= (uint16_t) f;
	}

	return s->kos_fp_flags;
}

/** The freeze-merge admission searches, made on first ask. */
static unsigned int html_css_slot_fp_merge(struct html_stylesheet *s,
		const uint8_t *src, size_t len)
{
	if ((s->kos_fp_flags & KOS_FP_HAVE_MERGE) == 0) {
		unsigned int f = KOS_FP_HAVE_MERGE;

		if (html_css_src_has(src, len, "@import", 7))
			f |= KOS_FP_IMPORT;
		if (html_css_src_has(src, len, "@namespace", 10))
			f |= KOS_FP_NAMESPACE;
		if (html_css_src_has(src, len, "@charset", 8))
			f |= KOS_FP_CHARSET;
		if (html_css_src_balanced(src, len))
			f |= KOS_FP_BALANCED;
		s->kos_fp_flags |= (uint16_t) f;
	}

	return s->kos_fp_flags;
}

/* Will the context build append this slot at all? Mirrors the skips in
 * html_css_new_selection_context(): a slot it skips is transparent to
 * cascade order, so it neither joins nor breaks a run. */
static bool html_css_slot_live(const struct html_stylesheet *s)
{
	bool off = false;

	if (s->unused || s->sheet == NULL)
		return false;
	if (content_get_status(s->sheet) != CONTENT_STATUS_DONE)
		return false;
	if (s->node != NULL) {
		dom_element_has_attribute((dom_element *) s->node,
				corestring_dom_disabled, &off);
		if (off)
			return false;
		if (html_css_media_applies(s->node) == false)
			return false;
	}
	return true;
}

/* May slot i join a merged run? Also advances its settle bookkeeping. */
static bool html_css_slot_mergeable(html_content *c, unsigned int i,
		uint64_t now, const uint8_t **src_out, size_t *len_out)
{
	struct html_stylesheet *s = &c->stylesheets[i];
	dom_html_element_type tag = DOM_HTML_ELEMENT_TYPE__UNKNOWN;
	const uint8_t *src;
	size_t len = 0;
	unsigned int fp;
	uint32_t fnv, nimp = 0;
	bool has = false;

	if (s->node == NULL || s->scope != 0 || s->modified)
		return false;
	if (dom_html_element_get_tag_type(s->node, &tag) != DOM_NO_ERR ||
	    tag != DOM_HTML_ELEMENT_TYPE_STYLE)
		return false;
	if (dom_element_has_attribute((dom_element *) s->node,
			corestring_dom_media, &has) != DOM_NO_ERR || has)
		return false;
	if (nscss_get_imports(s->sheet, &nimp) != NULL && nimp > 0)
		return false;

	if (!html_css_slot_fp(s, &src, &len))
		return false;

	/* Four text passes, made once for these bytes rather than once per
	 * context build. */
	fp = html_css_slot_fp_merge(s, src, len);
	if ((fp & (KOS_FP_IMPORT | KOS_FP_NAMESPACE | KOS_FP_CHARSET)) != 0)
		return false;

	/* Settle detection keeps its 32-bit field; the hash it compares is
	 * now the low half of the fingerprint's, which this code both writes
	 * and reads, so the narrowing changes nothing it can observe. */
	fnv = (uint32_t) html_css_slot_fp_hash(s, src, len);
	if (s->kos_seen_ms == 0 || s->kos_seen_len != len ||
	    s->kos_seen_fnv != fnv) {
		s->kos_seen_len = len;
		s->kos_seen_fnv = fnv;
		s->kos_seen_ms = now;
		return false;
	}
	if (now - s->kos_seen_ms < KOS_MERGE_QUIET_MS)
		return false;
	if ((fp & KOS_FP_BALANCED) == 0)
		return false;

	*src_out = src;
	*len_out = len;
	return true;
}

/* A group already built for this run, and the run has grown by a small
 * tail: keep the group and let the tail stand on its own. Rebuilding meant
 * re-rewriting and re-parsing the whole concatenation -- 2 MB and 3-4 s on
 * cnn.com -- for an 8 KB sheet a script appended late, and a cold cache
 * (every deploy) paid it every load. */
#define KOS_MERGE_TAIL_MAX (64u * 1024u)

/* Building the merged sheet means rewriting and parsing the whole
 * concatenation over again -- the members were each parsed once already --
 * and for a run this size that is 3 s on cnn.com, against a selection
 * speed-up the F12 zones never showed. A cached merge (a warm profile) is
 * still taken. */
#define KOS_MERGE_MAX_BUILD (512u * 1024u)

/**
 * The merged run's cache key and length, from the members' fingerprints.
 *
 * This used to concatenate the run and key the concatenation: a malloc, a
 * memcpy and three full text passes (the FNV plus html_css_palette_key()'s
 * two searches) over every byte of every member -- 2 MB on cnn.com -- on
 * EVERY selection-context build, when the answer is almost always "the same
 * group as last time, nothing to do". The members' own fingerprints say the
 * same thing in a few dozen integer operations, and the bytes are only
 * needed on the build that actually compiles the run.
 *
 * The hash mixes (member hash, member length) pairs rather than hashing the
 * concatenation, because FNV does not compose. It is only ever compared
 * against another key made the same way -- kos_group_key, and the compiled
 * sheet cache, which a merged run and a lone sheet never shared an entry in
 * anyway -- so the change of formula is not observable.
 *
 * \param upto  Stop after this many members, or 0 for all of them.
 * \return whether every member could be read; the outputs are untouched
 *         if not.
 */
static bool html_css_merge_key(html_content *c, const uint8_t *role,
		unsigned int head, unsigned int end, unsigned int upto,
		const char *base, bool quirks, uint64_t palette_fp,
		uint64_t *key_out, size_t *len_out, unsigned int *n_out)
{
	uint64_t h = 1469598103934665603ULL;
	unsigned int j, seen = 0;
	size_t off = 0;
	bool grad = false, var = false;

	for (j = head; j < end; j++) {
		struct html_stylesheet *s = &c->stylesheets[j];
		const uint8_t *src;
		size_t len = 0;
		unsigned int fp;

		if (role[j] != 2)
			continue;
		if (upto != 0 && seen == upto)
			break;
		if (!html_css_slot_fp(s, &src, &len))
			return false;

		fp = html_css_slot_fp_pal(s, src, len);
		if ((fp & KOS_FP_GRADIENT) != 0)
			grad = true;
		if ((fp & KOS_FP_VAR) != 0)
			var = true;

		h = html_css_fnv1a64_mix(h,
				html_css_slot_fp_hash(s, src, len));
		h = html_css_fnv1a64_mix(h, (uint64_t) len);
		off += len + 1;
		seen++;
	}

	if (seen == 0)
		return false;

	*key_out = sheet_cache_key_h(h, base, quirks,
			FIXTOINT(c->media.width), FIXTOINT(c->media.height),
			c->enable_scripting,
			html_css_palette_key_f(grad, var, palette_fp), false);
	*len_out = off;
	*n_out = seen;

	return true;
}

/**
 * Concatenate the run's members, for the one path that needs the bytes.
 *
 * \param want  The length html_css_merge_key() derived; a run that does not
 *              come out at exactly that length is not the run that was
 *              keyed, and is refused rather than compiled under the wrong
 *              key.
 */
static uint8_t *html_css_merge_buf(html_content *c, const uint8_t *role,
		unsigned int head, unsigned int end, size_t want)
{
	uint8_t *buf;
	size_t off = 0;
	unsigned int j;

	buf = malloc(want);
	if (buf == NULL)
		return NULL;

	for (j = head; j < end; j++) {
		const uint8_t *src;
		size_t len = 0;

		if (role[j] != 2)
			continue;
		if (!html_css_slot_fp(&c->stylesheets[j], &src, &len) ||
				off + len + 1 > want) {
			free(buf);
			return NULL;
		}
		memcpy(buf + off, src, len);
		off += len;
		buf[off++] = '\n';
	}

	if (off != want) {
		free(buf);
		return NULL;
	}

	return buf;
}

/* Close the run [head, end): build or reuse its merged sheet on the head
 * slot and mark roles, or demote it back to individual sheets. */
static void html_css_merge_close(html_content *c, uint8_t *role,
		bool *keep, unsigned int head, unsigned int end,
		unsigned int n, size_t total, uint64_t palette_fp)
{
	struct html_stylesheet *hs = NULL;
	size_t off = 0;
	unsigned int j, nmem = 0;
	uint64_t key = 0;
	css_stylesheet *sheet = NULL;
	const char *base;
	bool quirks;
	const char *how = "reuse";

	if (n < KOS_MERGE_MIN || c->base_url == NULL)
		goto demote;

	hs = &c->stylesheets[head];
	base = nsurl_access(c->base_url);
	quirks = nscss_get_quirks(hs->sheet);

	if (!html_css_merge_key(c, role, head, end, 0, base, quirks,
			palette_fp, &key, &off, &nmem))
		goto demote;
	if (nmem < KOS_MERGE_MIN || off > total)
		goto demote;
	n = nmem;

	/* The old key is recomputed over the same prefix, so a changed member
	 * (its fingerprint hash moved) still rebuilds. */
	if (hs->kos_group_sheet != NULL && hs->kos_group_key != key &&
	    hs->kos_group_n >= KOS_MERGE_MIN && hs->kos_group_n < n) {
		uint64_t key_old = 0;
		size_t off_old = 0;
		unsigned int n_old = 0;

		if (html_css_merge_key(c, role, head, end, hs->kos_group_n,
				base, quirks, palette_fp,
				&key_old, &off_old, &n_old) &&
		    n_old == hs->kos_group_n && off_old <= off &&
		    off - off_old <= KOS_MERGE_TAIL_MAX &&
		    key_old == hs->kos_group_key) {
			unsigned int keepn = 0;

			for (j = head; j < end; j++) {
				if (role[j] != 2)
					continue;
				if (keepn < hs->kos_group_n)
					keepn++;
				else
					role[j] = 0;
			}
			n = keepn;
			off = off_old;
			key = key_old;
			how = "reuse+tail";
		}
	}

	if (hs->kos_group_sheet != NULL && hs->kos_group_key == key) {
		sheet = hs->kos_group_sheet;
	} else {
		sheet = sheet_cache_lookup(key);
		how = "cache-hit";
		if (sheet == NULL && off > KOS_MERGE_MAX_BUILD) {
			{ extern void nsk_log(const char *);
			  char b[96];
			  if (nsk_log_enabled) {
				snprintf(b, sizeof(b),
				   "SHEETMERGE head=%u n=%u src=%u skip (too big)\n",
				   head, n, (unsigned) off);
				nsk_log(b);
			  } }
		} else if (sheet == NULL) {
			size_t rlen = 0;
			uint8_t *buf;
			char *res;
			uint64_t t0 = nsk_prof_now();

			/* Only here are the bytes themselves wanted. */
			buf = html_css_merge_buf(c, role, head, end, off);
			if (buf != NULL) {
				c->css_rewrite_scope = 0;
				res = html_css_rewrite_sheet(c, buf, off, 0,
						&rlen);
				if (res != NULL) {
					sheet = nscss_create_sheet_from_data(
						(const uint8_t *) res, rlen,
						NULL, base, quirks, hs->sheet,
						html_css_rebuild_import, c);
					free(res);
				}
				free(buf);
			}
			if (sheet != NULL)
				sheet_cache_insert(key, sheet);
			nsk_timecss("merge-build", t0);
			how = "built";
		}
		if (sheet != NULL) {
			if (hs->kos_group_sheet != NULL)
				html_css_retire_sheet(c, hs->kos_group_sheet);
			hs->kos_group_sheet = sheet;
			hs->kos_group_key = key;
		}
	}

	if (sheet == NULL)
		goto demote;

	hs->kos_group_n = n;
	role[head] = 1;
	keep[head] = true;

	{ extern void nsk_log(const char *);
	  char b[128];
	  if (nsk_log_enabled) {
		snprintf(b, sizeof(b),
		   "SHEETMERGE head=%u n=%u src=%u key=%08x%08x %s\n",
		   head, n, (unsigned) off, (unsigned) (key >> 32),
		   (unsigned) key, how);
		nsk_log(b);
	  } }
	return;

demote:
	for (j = head; j < end; j++)
		if (role[j] == 2)
			role[j] = 0;
}

/* Assign a merge role to every slot: 0 = appended on its own, 1 = head of
 * a merged run (its kos_group_sheet stands in for the run), 2 = member
 * (not appended). Merged sheets no run reuses are retired. */
static void html_css_merge_runs(html_content *c, uint8_t *role,
		uint64_t palette_fp)
{
	uint64_t now = 0;
	unsigned int i, run_head = 0, run_n = 0;
	size_t run_len = 0;
	bool *keep;

	keep = calloc(c->stylesheet_count, sizeof(*keep));
	if (keep == NULL)
		return;

	nsu_getmonotonic_ms(&now);

	for (i = STYLESHEET_START; i <= c->stylesheet_count; i++) {
		bool breaks = (i == c->stylesheet_count);
		bool member = false;
		const uint8_t *src = NULL;
		size_t len = 0;

		if (!breaks) {
			role[i] = 0;
			if (html_css_slot_live(&c->stylesheets[i])) {
				if (html_css_slot_mergeable(c, i, now,
						&src, &len))
					member = true;
				else
					breaks = true;
			}
		}

		if (member) {
			if (run_n == 0) {
				run_head = i;
				run_len = 0;
			}
			run_n++;
			run_len += len + 1;
			role[i] = 2;
			continue;
		}
		if (breaks && run_n != 0) {
			html_css_merge_close(c, role, keep, run_head, i,
					run_n, run_len, palette_fp);
			run_n = 0;
		}
	}

	for (i = STYLESHEET_START; i < c->stylesheet_count; i++) {
		struct html_stylesheet *s = &c->stylesheets[i];

		if (s->kos_group_sheet != NULL && !keep[i]) {
			html_css_retire_sheet(c, s->kos_group_sheet);
			s->kos_group_sheet = NULL;
			s->kos_group_key = 0;
			s->kos_group_n = 0;
		}
	}
	free(keep);
}

static void nsk_timecss(const char *what, uint64_t t0)
{
	extern void nsk_log(const char *);
	char b[96];

	sprintf(b, "TIMECSS %-12s %u us\n", what,
		(unsigned) ((nsk_prof_now() - t0) / 1000));
	nsk_log(b);
}

/**
 * Is there a LATER slot holding these exact bytes, still waiting to be
 * collected in this same pass?
 *
 * Component frameworks put the whole of a component's CSS into every shadow
 * root that uses it -- Lit does when the browser has no adoptedStyleSheets,
 * which is this port. ibm.com's 78 live slots are 25MB of source and only 50
 * distinct sheets: 16MB of it (65%) is byte-identical copies, 89% counting
 * the retired slots. And reading a sheet is almost entirely the walk over its
 * text -- 84-91% of the cost, against 8-16% for the ~600 cp_map_set() calls
 * it makes (hosttools/cpcollect.c) -- so the copies WERE this pass.
 *
 * The test is nearly free next to what it saves: one memcmp of the same bytes
 * costs 130-150x less than collecting them again. Length is compared first,
 * so the memcmp is the only pass over the text, and stopping at the FIRST
 * later copy makes a run of k identical sheets cost k-1 compares rather than
 * k squared.
 *
 * \param c       HTML content
 * \param from    Slot being considered
 * \param src     Its source bytes
 * \param srclen  How many
 * \param at      Updated with the slot standing in for it, when true
 * \return whether a later, not-yet-collected slot holds the same bytes
 */
static bool html_css_cp_later_copy(html_content *c, uint32_t from,
		const uint8_t *src, size_t srclen, uint32_t *at)
{
	uint32_t j;

	if (srclen == 0)
		return false;

	for (j = from + 1; j != c->stylesheet_count; j++) {
		struct content *sc;
		const uint8_t *osrc;
		size_t olen = 0;

		if (c->stylesheets[j].unused ||
				c->stylesheets[j].sheet == NULL ||
				c->stylesheets[j].cp_collected)
			continue;
		sc = hlcache_handle_get_content(c->stylesheets[j].sheet);
		if (sc == NULL)
			continue;
		osrc = content__get_source_data(sc, &olen);
		if (osrc == NULL || olen != srclen)
			continue;
		if (memcmp(osrc, src, srclen) != 0)
			continue;

		*at = j;
		return true;
	}

	return false;
}


/* exported function documented in html/css.h */
nserror
html_css_new_selection_context(html_content *c, css_select_ctx **ret_select_ctx)
{
	uint32_t i;
	css_error css_ret;
	css_select_ctx *select_ctx;
	uint64_t nsk_t;
	uint64_t nsk_sel0 = nsk_prof_now();
	uint64_t palette_fp;
	unsigned nsk_built = 0;
	/* What each slot contributes to THIS context, for the late-sheet
	 * delta: compared against kos_last_in_ctx after the loop, so slots
	 * that stop contributing (disabled, media off) are seen too. */
	css_stylesheet **nsk_now = NULL;
	uint8_t *role = NULL;	/* freeze-merge roles, see html_css_merge_runs */
	/* The parts of this pass that used to hide inside `selctx`: the
	 * timed sub-steps (rewrite, rebuild, append, merge-build) summed to
	 * a third of it and the rest was these. All in us. */
	uint64_t nsk_us_dedup = 0, nsk_us_fp = 0, nsk_us_merge = 0;
	uint64_t nsk_us_key = 0, nsk_us_feat = 0, nsk_us_delta = 0;
	uint64_t nsk_tp;

	/* check that the base stylesheet loaded; layout fails without it */
	if (c->stylesheets[STYLESHEET_BASE].sheet == NULL) {
		return NSERROR_CSS_BASE;
	}

	/* A <style> a script has just inserted has a slot but no sheet
	 * until the 0ms html_css_process_modified_styles() timer runs, and
	 * a build that gets in first goes out without it -- then the sheet
	 * arrives, notes the change, and the whole build runs again. Give
	 * such slots their recompile now, the way html_css_flush_pending_
	 * styles() does before its own rebuild: the fetch is local
	 * (x-ns-css) and the in-flight rule below then holds the build for
	 * it rather than building twice. */
	for (i = STYLESHEET_START; i < c->stylesheet_count; i++) {
		if (c->stylesheets[i].modified &&
		    c->stylesheets[i].sheet == NULL &&
		    c->stylesheets[i].unused == false) {
			html_css_process_modified_styles(c);
			break;
		}
	}

	nsk_now = calloc(c->stylesheet_count, sizeof(*nsk_now));

	/* Create selection context */
	css_ret = css_select_ctx_create(&select_ctx);
	if (css_ret != CSS_OK) {
		free(nsk_now);
		return css_error_to_nserror(css_ret);
	}

	/* A shadow tree with no sheet of its own adds no scoped sheet, and
	 * without one libcss never asks a node's scope -- document rules then
	 * reached into it (tests/phshown.html). */
	css_select_ctx_set_shadow_probe(select_ctx, html_shadow_armed());

	/* The feature set mirrors the sheets this context is about to be
	 * built from. The appends below claim (or scan) each sheet, and
	 * html_style_features_end() after the loop drops what left. It used
	 * to be a reset and a full re-scan of every sheet's every selector
	 * per build, ~10 ms a pass of the ~150 ms this pass cost with
	 * nothing to rebuild; the bulk was html_css_src_has(), see there.
	 * Both matter the same way: tomshardware.com's Firework carousel
	 * appends 25 tiny sheets one at a time, and every one runs this
	 * whole pass again -- 36 passes in one load. */
	html_style_features_begin(c);

	/*
	 * Phase 1: gather the whole document's CSS custom-property palette
	 * before resolving any sheet.  libcss has no notion of var(), so we
	 * substitute it textually (see css/customprops.c); a site's palette is
	 * commonly defined in a dedicated theme stylesheet and used from a
	 * different, often earlier, stylesheet, so all definitions must be
	 * collected up-front.  Only needed until the resolved sheets exist.
	 */
	nsk_t = nsk_prof_now();
	{
		bool need_build = false;

		/* The theme the document declares on its root decides which
		 * of a sheet's two theme scopes defines the palette
		 * (cp_selector_rank). speedtest.net keeps both under
		 * `[data-mui-color-scheme="light"]{--mui-palette-...}` and
		 * `...="dark"`, and its toggle rewrites the attribute on
		 * <html>: with the rank pinned to the UA's own preference the
		 * light palette was baked into every compiled sheet and the
		 * switch could restyle nothing that read a var(). When the
		 * declaration changes, the map, every scan and every compiled
		 * sheet were made for the other theme: start them over. The
		 * fingerprint then changes, so the compiled-sheet cache
		 * misses by construction rather than by luck. */
		{
			int doc = html_css_document_scheme(c);
			bool cls_changed = html_css_push_root_classes(c);

			if (doc != c->kos_cp_doc_scheme || cls_changed) {
				if (nsk_log_enabled) { extern void nsk_log(const char *);
				  char b[64];
				  snprintf(b, sizeof(b),
					   "DOCSCHEME %s -> %s%s\n",
					   c->kos_cp_doc_scheme == 2 ? "dark" :
					   c->kos_cp_doc_scheme == 1 ? "light" :
					   "none",
					   doc == 2 ? "dark" :
					   doc == 1 ? "light" : "none",
					   cls_changed ? " (root class)" : "");
				  nsk_log(b); }
				c->kos_cp_doc_scheme = doc;
				nscss_customprops_set_document_scheme(doc);
				nscss_customprops_reset();
				for (i = STYLESHEET_START;
						i != c->stylesheet_count; i++) {
					struct html_stylesheet *s =
						&c->stylesheets[i];

					s->cp_collected = false;
					if (s->resolved != NULL) {
						html_css_retire_sheet(c,
								s->resolved);
						s->resolved = NULL;
					}
					if (s->kos_group_sheet != NULL) {
						html_css_retire_sheet(c,
							s->kos_group_sheet);
						s->kos_group_sheet = NULL;
						s->kos_group_key = 0;
						s->kos_group_n = 0;
					}
				}
			}
		}

		for (i = STYLESHEET_START; i != c->stylesheet_count; i++) {
			if (c->stylesheets[i].unused == false &&
			    c->stylesheets[i].sheet != NULL &&
			    c->stylesheets[i].resolved == NULL) {
				need_build = true;
				break;
			}
		}
		if (need_build) {
			int vw = FIXTOINT(c->media.width);
			int vh = FIXTOINT(c->media.height);
			unsigned gen = nscss_customprops_generation();
			unsigned nscan = 0, nskip = 0, ndup = 0;
			const char *why = "";

			/* The scan is incremental -- a sheet is read once per
			 * document, not once per context build -- but three
			 * things invalidate every earlier scan and force the
			 * full sweep again:
			 *
			 *   - the viewport changed, so the @media branches the
			 *     collector took are no longer the matching ones;
			 *   - scripting was toggled, same reason for
			 *     `(scripting: none)`;
			 *   - the map was reset out from under us. It is
			 *     global while the reset is per-content, so an
			 *     iframe's creation empties its parent's palette.
			 */
			if (vw != c->kos_cp_scan_vw ||
			    vh != c->kos_cp_scan_vh ||
			    c->enable_scripting != c->kos_cp_scan_script ||
			    gen != c->kos_cp_scan_gen) {
				why = gen != c->kos_cp_scan_gen ? " full=reset" :
				      c->enable_scripting !=
						c->kos_cp_scan_script ?
						" full=scripting" :
						" full=viewport";
				for (i = STYLESHEET_START;
						i != c->stylesheet_count; i++)
					c->stylesheets[i].cp_collected = false;
				c->kos_cp_scan_vw = vw;
				c->kos_cp_scan_vh = vh;
				c->kos_cp_scan_script = c->enable_scripting;
				c->kos_cp_scan_gen = gen;
			}

			/* The resolver substitutes var() away inside the map's
			 * own values. Put the collected text back first, or a
			 * def that resolved to its fallback on an earlier
			 * build would never pick up the real value a sheet
			 * added since -- and the palette fingerprint taken
			 * below, which the compiled-sheet cache keys on, would
			 * depend on whether a resolve had run. */
			nscss_customprops_unresolve();

			/* Height features (`(min-height:734px)`) select the
			 * tall variant of a responsive hero -- both its
			 * custom-property sizes and its <picture> source. */
			nscss_customprops_set_viewport_height(vh);
			/* `(scripting: none)` picks a site's no-JS branch. */
			nscss_customprops_set_scripting(c->enable_scripting);
			/* Re-read every rebuild, so toggling dark mode in
			 * about:settings takes on the next navigation rather
			 * than the next run. */
			nscss_customprops_set_dark_mode(
					nsoption_bool(prefer_dark_mode));
			for (i = STYLESHEET_START;
					i != c->stylesheet_count; i++) {
				struct content *sc;
				const uint8_t *src;
				size_t srclen;
				uint32_t dup = 0;

				if (c->stylesheets[i].unused ||
						c->stylesheets[i].sheet == NULL)
					continue;
				if (c->stylesheets[i].cp_collected) {
					nskip++;
					continue;
				}
				sc = hlcache_handle_get_content(
						c->stylesheets[i].sheet);
				if (sc == NULL)
					continue;
				src = content__get_source_data(sc, &srclen);

				/* A later copy of these exact bytes is about
				 * to be collected in this same pass, and it
				 * stands in for this one.
				 *
				 * Keeping only the LAST of a run of identical
				 * sheets is exactly equivalent, not an
				 * approximation -- the same argument the
				 * duplicate drop below makes about the
				 * cascade, here about the map: within a rank
				 * the last definition wins, identical copies
				 * define the same names with the same values
				 * at the same rank, so whatever an earlier
				 * copy would have set the later one sets
				 * again. Rank only ever rises (a narrower
				 * scope is refused outright), and `scoped`
				 * and `conflict` are decided by the value,
				 * which is the same value. So no order of
				 * other sheets around them can make a
				 * dropped copy matter.
				 *
				 * Its own import tree is skipped with it: the
				 * source is identical, so the copy names the
				 * same URLs, which are the same contents. */
				if (src != NULL && html_css_cp_later_copy(c, i,
						src, srclen, &dup)) {
					ndup++;
					/* Only once BOTH are complete. Half a
					 * sheet is not the sheet (see below),
					 * and the copy standing in for this
					 * one has to have been collected in
					 * full before this slot may be
					 * written off. */
					if (content_get_status(
						c->stylesheets[i].sheet) ==
							CONTENT_STATUS_DONE &&
					    content_get_status(
						c->stylesheets[dup].sheet) ==
							CONTENT_STATUS_DONE)
						c->stylesheets[i].cp_collected =
								true;
					continue;
				}

				if (src != NULL)
					nscss_customprops_collect(
						(const char *) src, srclen, vw);

				/* The palette is just as likely to be defined
				 * in an @import'ed sheet as in a linked one
				 * (theme sheets that a small entry sheet pulls
				 * in), so walk the import tree as well. */
				html_css_collect_imports(
						c->stylesheets[i].sheet, vw, 0);
				nscan++;

				/* Half a sheet is not the sheet: a late
				 * rebuild runs while others are still
				 * arriving (SELCTX skip-inflight), and what it
				 * collected then must be collected again in
				 * full once the fetch lands. */
				if (content_get_status(c->stylesheets[i].sheet)
						== CONTENT_STATUS_DONE)
					c->stylesheets[i].cp_collected = true;
			}
			if (nsk_log_enabled) {
				extern void nsk_log(const char *);
				char b[64];

				sprintf(b, "CPSCAN scanned=%u skipped=%u "
					"dup=%u%s\n",
					nscan, nskip, ndup, why);
				nsk_log(b);
			}
		}
	}

	nsk_timecss("phase1-vars", nsk_t);

	/* Taken once per context build, before any rewrite resolves the map's
	 * values in place: the same collected palette then fingerprints the
	 * same whether or not a resolve has run yet. */
	nsk_tp = nsk_prof_now();
	palette_fp = nscss_customprops_fingerprint();
	nsk_us_fp = (nsk_prof_now() - nsk_tp) / 1000;

	/*
	 * Drop author sheets that are byte-identical to a LATER one.
	 *
	 * Component-driven pages emit the same <style> block once per widget
	 * instance: redhat.com/en ships 133 of them, 39 byte-identical copies
	 * of one 444-byte sheet and 33 of another 12250-byte sheet. Every copy
	 * is rewritten, reparsed, and then walked again for each of the 2142
	 * elements -- CSS selection alone was 41% of that page's load.
	 *
	 * Keeping only the last copy is exactly equivalent, not an
	 * approximation: the copies carry identical rules at identical
	 * specificity, so anything an earlier copy would have won is won by
	 * the later one on source order, and anything it would have lost to
	 * it still loses to. Only the last copy's position matters.
	 */
	nsk_tp = nsk_prof_now();
	{
		uint32_t a, b, ndup = 0, nlive = 0;

		for (a = STYLESHEET_START; a < c->stylesheet_count; a++) {
			const uint8_t *da;
			size_t la = 0;
			uint64_t ha;

			if (c->stylesheets[a].unused)
				continue;
			if (!html_css_slot_fp(&c->stylesheets[a], &da, &la))
				continue;
			ha = html_css_slot_fp_hash(&c->stylesheets[a], da, la);

			for (b = a + 1; b < c->stylesheet_count; b++) {
				const uint8_t *db;
				size_t lb = 0;

				if (c->stylesheets[b].unused)
					continue;
				/* Identical text is no longer sufficient now
				 * that the scope lives outside it: two
				 * different components can ship the same
				 * sheet and must keep their own scopes. */
				if (c->stylesheets[b].scope !=
						c->stylesheets[a].scope)
					continue;
				if (!html_css_slot_fp(&c->stylesheets[b],
						&db, &lb))
					continue;
				if (lb != la)
					continue;
				/* The memcmp still decides -- this only stops
				 * it running over every equally-long pair.
				 * ibm.com reaches 78 live slots holding 25MB
				 * of source, and every context build compared
				 * them pairwise. */
				if (html_css_slot_fp_hash(&c->stylesheets[b],
						db, lb) != ha)
					continue;
				if (memcmp(da, db, la) != 0)
					continue;

				c->stylesheets[a].unused = true;
				ndup++;
				break;
			}
		}

		for (a = STYLESHEET_START; a < c->stylesheet_count; a++) {
			if (c->stylesheets[a].unused == false &&
					c->stylesheets[a].sheet != NULL)
				nlive++;
		}
		if (nsk_log_enabled) {
			extern void nsk_log(const char *);
			char m[96];

			sprintf(m, "SELCTX author=%u dup-dropped=%u live=%u\n",
				(unsigned) (c->stylesheet_count -
						STYLESHEET_START),
				(unsigned) ndup, (unsigned) nlive);
			nsk_log(m);
		}
	}
	nsk_us_dedup = (nsk_prof_now() - nsk_tp) / 1000;

	/* Add sheets to it */
	/* After the duplicate drop above (it sets `unused`), before the
	 * append loop reads the roles. */
	nsk_tp = nsk_prof_now();
	role = calloc(c->stylesheet_count, sizeof(*role));
	if (role != NULL)
		html_css_merge_runs(c, role, palette_fp);
	nsk_us_merge = (nsk_prof_now() - nsk_tp) / 1000;

	for (i = STYLESHEET_BASE; i != c->stylesheet_count; i++) {
		const struct html_stylesheet *hsheet = &c->stylesheets[i];
		css_stylesheet *sheet = NULL;
		css_stylesheet *own = NULL;	/* the slot's own sheet when a
						 * merged one stands in for it */
		css_origin origin = CSS_ORIGIN_AUTHOR;

		/* Filter out stylesheets for non-screen media. */
		/* TODO: We should probably pass the sheet in anyway, and let
		 *       libcss handle the filtering.
		 */
		if (hsheet->unused) {
			continue;
		}

		/* A disabled sheet contributes nothing.  This is the whole
		 * mechanism behind a theme switcher: two <link>s, one
		 * disabled, and script flips which. `sheet.disabled = true`
		 * used to be dropped on the floor, so both themes were
		 * always live and the later one always won. */
		if (hsheet->node != NULL) {
			bool off = false;

			dom_element_has_attribute((dom_element *)hsheet->node,
					corestring_dom_disabled, &off);
			if (off) {
				continue;
			}

			/* Media is re-read from the element here rather than
			 * frozen when the sheet was queued, because it is a
			 * property a script changes: the lazy-CSS idiom loads
			 * a sheet as `media="print"` and flips it to "all" in
			 * the load handler, which runs after the slot was
			 * made. The rebuild that the load schedules then
			 * finds the new value and admits the sheet. */
			if (html_css_media_applies(hsheet->node) == false) {
				continue;
			}
		}

		/* A slot whose fetch is still in flight (or failed) has a
		 * handle but no usable content. The initial build never saw
		 * one -- conversion waits for every sheet -- but the LATE
		 * rebuild (html_css_late_sheet_cb) runs while bing.com's
		 * remaining bundles are mid-download, and forcing a parse of
		 * a half-fetched sheet died on nscss_get_stylesheet()'s
		 * c != NULL assert. Skip it: its own completion schedules the
		 * next rebuild, which picks it up finished. */
		if (hsheet->sheet != NULL &&
		    content_get_status(hsheet->sheet) != CONTENT_STATUS_DONE) {
			extern void nsk_log(const char *);
			char b[64];

			if (nsk_log_enabled) {
				sprintf(b, "SELCTX skip-inflight i=%d\n",
					(int) i);
				nsk_log(b);
			}
			continue;
		}

		if (i < STYLESHEET_USER) {
			origin = CSS_ORIGIN_UA;
		} else if (i < STYLESHEET_START) {
			origin = CSS_ORIGIN_USER;
		}

		if (hsheet->sheet != NULL && i >= STYLESHEET_START) {
			/*
			 * Phase 2: author sheet -- use a rebuild with var()
			 * resolved against the full palette. Built once and
			 * cached (re-selection happens on every dynamic DOM
			 * change; re-parsing here each time would be costly).
			 */
			if (c->stylesheets[i].resolved == NULL) {
				struct content *sc = hlcache_handle_get_content(
						hsheet->sheet);
				const uint8_t *src;
				size_t srclen;

				if (sc != NULL && (src = content__get_source_data(
						sc, &srclen)) != NULL) {
					size_t rlen = 0;
					char *res;
					nsurl *surl_ns = content_get_url(sc);
					lwc_string *sscheme;
					uint64_t ckey = 0;
					bool cacheable = false;
					uint32_t nimp = 0;
					uint64_t nsk_gpal = 0;
					/* The content's own sheet holds the
					 * @import prelude and nothing else,
					 * so falling back to it below would
					 * drop every rule in the body. See
					 * the uses further down. */
					bool truncated = nscss_is_truncated(
							hsheet->sheet);

					/* An inline <style> is fetched through
					 * the internal x-ns-css scheme, so its
					 * content URL is "x-ns-css:<key>" and
					 * the real base travels beside it in the
					 * X-NS-Base header (which is what the
					 * ORIGINAL sheet was parsed with). The
					 * rebuild below is what selection
					 * actually uses, so handing libcss the
					 * x-ns-css URL resolved every relative
					 * url() in the sheet against it:
					 * bing.com's Copilot button is
					 * `background-image: url(/rp/...png)` in
					 * an inline sheet and came out as
					 * "x-ns-css:///rp/...png", which fetches
					 * nothing -- a blank white circle beside
					 * the search box. The document's base is
					 * what the fetcher was given, so use it
					 * directly rather than asking the sheet
					 * (that would force the original parse
					 * this rebuild exists to replace). */
					sscheme = nsurl_get_component(surl_ns,
							NSURL_SCHEME);
					if (sscheme != NULL) {
						bool match = false;

						if (lwc_string_isequal(sscheme,
								corestring_lwc_x_ns_css,
								&match) ==
								lwc_error_ok &&
								match) {
							surl_ns = c->base_url;
						}
						lwc_string_unref(sscheme);
					}

					/* A finished rebuild of these exact
					 * bytes under these exact conditions
					 * may already be cached from an
					 * earlier document. Sheets with
					 * @import stay per-document (their
					 * compiled form points at child
					 * rebuilds this document owns). */
					if (surl_ns != NULL &&
					    (nscss_get_imports(hsheet->sheet,
							&nimp) == NULL ||
					     nimp == 0)) {
						cacheable = true;
						nsk_tp = nsk_prof_now();
						{
						/* The hash and the two
						 * palette searches are the
						 * slot's fingerprint, taken
						 * once for these bytes: this
						 * ran three full passes over
						 * every author sheet on
						 * every context build, and
						 * ibm.com builds two dozen.
						 * The fallback keeps the
						 * old behaviour for a
						 * source the fingerprint
						 * declines (empty, or read
						 * from somewhere else). */
						const uint8_t *fsrc;
						size_t flen = 0;
						uint64_t shash, pal;

						if (html_css_slot_fp(
							&c->stylesheets[i],
							&fsrc, &flen) &&
						    fsrc == src &&
						    flen == srclen) {
							unsigned int fp =
							  html_css_slot_fp_pal(
							    &c->stylesheets[i],
							    fsrc, flen);

							shash =
							  html_css_slot_fp_hash(
							    &c->stylesheets[i],
							    fsrc, flen);
							pal =
							  html_css_palette_key_f(
							    (fp & KOS_FP_GRADIENT)
									!= 0,
							    (fp & KOS_FP_VAR)
									!= 0,
							    palette_fp);
						} else {
							shash =
							  html_css_fnv1a64(src,
								srclen);
							pal =
							  html_css_palette_key(
								src, srclen,
								palette_fp);
						}

						if (pal != 0)
							pal = html_css_grad_palette_key(
								shash, src, srclen,
								palette_fp);
						nsk_gpal = pal;

						ckey = sheet_cache_key_h(shash,
							nsurl_access(surl_ns),
							nscss_get_quirks(
								hsheet->sheet),
							FIXTOINT(c->media.width),
							FIXTOINT(c->media.height),
							c->enable_scripting,
							pal,
							hsheet->scope != 0);
						}
						c->stylesheets[i].resolved =
							sheet_cache_lookup(ckey);
						nsk_us_key += (nsk_prof_now() -
							nsk_tp) / 1000;
					}

					if (cacheable && nsk_log_enabled) {
						/* Key and the inputs it is made of, so a cache
						 * that never hits can be told from one whose
						 * key is wrong. */
						extern void nsk_log(const char *);
						char kb[240];
					
						sprintf(kb, "SHEETKEY i=%d %s key=%08x%08x src=%u q=%d w=%d pal=%08x%08x gpal=%08x%08x base=%.50s\n",
							(int) i,
							c->stylesheets[i].resolved != NULL ?
								"HIT " : "miss",
							(unsigned) (ckey >> 32), (unsigned) ckey,
							(unsigned) srclen,
							(int) nscss_get_quirks(hsheet->sheet),
							FIXTOINT(c->media.width),
							(unsigned) (palette_fp >> 32),
							(unsigned) palette_fp,
							(unsigned) (nsk_gpal >> 32),
							(unsigned) nsk_gpal,
							nsurl_access(surl_ns));
						nsk_log(kb);
					}

					if (c->stylesheets[i].resolved != NULL) {
						/* Guarded inside the block:
						 * this one has an else, and
						 * a guard around it would
						 * take the else with it. */
						extern void nsk_log(const char *);
						char b[96];

						if (nsk_log_enabled) {
						sprintf(b, "SHEETCACHE hit i=%d src=%u total=%u\n",
							(int) i,
							(unsigned) srclen,
							(unsigned) sheet_cache_total);
						nsk_log(b);
						}
					} else {

					/* Already known to rewrite to itself
					 * under exactly these conditions; the
					 * pass would only reach the same
					 * answer. */
					if (cacheable && ckey != 0 &&
					    !truncated &&
					    c->stylesheets[i].kos_rw_nil_key ==
							ckey) {
						extern void nsk_log(const char *);
						char b[64];

						if (nsk_log_enabled) {
							sprintf(b, "SHEETNIL "
								"i=%d src=%u\n",
								(int) i,
								(unsigned) srclen);
							nsk_log(b);
						}
						goto rewrite_done;
					}

					/* Same reason as the no-yield box walk: this
					 * pass is synchronous C and can run for
					 * seconds -- 35.3 s over 43 rebuilds on one
					 * ibm.com load, single rebuilds of 6.5 s --
					 * with nothing polling the fetcher. The drain
					 * emits nothing, runs no callback and refuses
					 * while the poll is on the stack, so it is
					 * safe here; it is also rate-limited to one
					 * pass per 30 ms, so asking once per REWRITTEN
					 * sheet costs a clock read. */
					{
						extern void nsk_net_drain_maybe(void);

						nsk_net_drain_maybe();
					}

					nsk_t = nsk_prof_now();
					c->css_rewrite_scope = hsheet->scope;
					res = html_css_rewrite_sheet(c, src,
							srclen, hsheet->scope, &rlen);
					nsk_timecss("rewrite", nsk_t);

					if (res == NULL) {
						/* Unchanged, but a rebuild
						 * may still be the only
						 * usable sheet:
						 *
						 *  - it imports something, so
						 *    the rebuild is what
						 *    picks up the rewritten
						 *    children;
						 *  - or the content's sheet
						 *    was cut to its @import
						 *    prelude and the body is
						 *    only in `src`.
						 *
						 * The second case is not
						 * implied by the first. The
						 * cut is decided by a lexical
						 * scan of the source, the
						 * import count by what libcss
						 * registered, and an @import
						 * libcss rejects (a form it
						 * does not know, a specifier
						 * that will not resolve)
						 * leaves truncated=true with
						 * nimp=0. That combination
						 * fell through to the
						 * truncated original and lost
						 * the whole sheet:
						 * tomshardware.com's 103-byte
						 * inline <style> did exactly
						 * that on the 2026-09-04
						 * sweep -- 19 times, because
						 * the nil-key shortcut below
						 * then made it permanent. */
						uint32_t n = 0;

						if ((truncated ||
						     (nscss_get_imports(
								hsheet->sheet,
								&n) != NULL &&
								n > 0)) &&
								(res = malloc(
								 srclen)) != NULL) {
							memcpy(res, src, srclen);
							rlen = srclen;
						}
					}

					if (res == NULL && cacheable &&
							ckey != 0 && !truncated) {
						/* Nothing to change, and no
						 * import to fold in: record
						 * it so the next build does
						 * not walk the text again.
						 *
						 * Never for a truncated
						 * sheet: the shortcut jumps
						 * straight to the fallback,
						 * so recording it would turn
						 * one lost sheet into a lost
						 * sheet on every rebuild. */
						c->stylesheets[i].kos_rw_nil_key
								= ckey;
					}

					if (res != NULL && surl_ns != NULL) {
						/* Keep the original sheet's
						 * quirks permission (see
						 * html_css_rebuild_import). */
						bool quirks =
							nscss_get_quirks(
								hsheet->sheet);

						{
							extern void
							nsk_net_drain_maybe(void);

							nsk_net_drain_maybe();
						}

						nsk_t = nsk_prof_now();
						c->stylesheets[i].resolved =
						  nscss_create_sheet_from_data(
							(const uint8_t *) res,
							rlen, NULL,
							nsurl_access(surl_ns),
							quirks,
							hsheet->sheet,
							html_css_rebuild_import,
							c);
						nsk_timecss("rebuild", nsk_t);
						/* Rewritten size vs what libcss
						 * kept: a sheet whose rules are
						 * all being dropped (unparsable
						 * selectors) shows a tiny size
						 * for a huge input. */
						{ extern void nsk_log(const char *);
						  size_t ssz = 0;
						  char b[120];
						  if (c->stylesheets[i].resolved != NULL)
							css_stylesheet_size(
								c->stylesheets[i].resolved,
								&ssz);
						  sprintf(b, "SHEETSZ i=%d src=%u rewritten=%u kept=%u\n",
							(int) i, (unsigned) srclen,
							(unsigned) rlen, (unsigned) ssz);
						  nsk_log(b); }
						nsk_built++;
					}
					free(res);

					if (cacheable &&
					    c->stylesheets[i].resolved != NULL) {
						sheet_cache_insert(ckey,
							c->stylesheets[i].resolved);
						if (nsk_log_enabled) { extern void nsk_log(const char *);
						  char b[96];
						  sprintf(b, "SHEETCACHE store i=%d total=%u\n",
							(int) i,
							(unsigned) sheet_cache_total);
						  nsk_log(b); }
					}

rewrite_done:
					;
					}	/* cache miss */
				}
			}
			nsk_t = nsk_prof_now();
			sheet = (c->stylesheets[i].resolved != NULL) ?
				c->stylesheets[i].resolved :
				nscss_get_stylesheet(hsheet->sheet);
			nsk_timecss("get-orig", nsk_t);
			{ extern void nsk_log(const char *);
			  struct content *dsc = hlcache_handle_get_content(
				hsheet->sheet);
			  const char *surl = dsc ? nsurl_access(
				content_get_url(dsc)) : "?";
			  char b[160]; sprintf(b, "RESSHEET i=%d resolved=%d %.90s\n",
				(int)i, c->stylesheets[i].resolved != NULL,
				surl); nsk_log(b); }
		} else if (hsheet->sheet != NULL) {
			sheet = nscss_get_stylesheet(hsheet->sheet);
		}

		/* A slot that reaches selection with nothing in it: the fetch
		 * failed, or the sheet was still in flight when the document
		 * was converted. Pages that carry dozens of <link>s (habr
		 * ships 37) lose whole components that way, so name the slot
		 * -- it lines up with the LINK+ / "linked stylesheet i" logs. */
		if (sheet == NULL) if (nsk_log_enabled) {
			extern void nsk_log(const char *);
			char b[96];

			/* mod=1: a <style> a script inserted whose 0ms
			 * recompile has not run yet -- it lands in the next
			 * build (2026-09-06: 249 such slots on nike.com,
			 * every one later removed by the page, none of them
			 * lost). mod=0 handle=0 is the fetch that failed. */
			sprintf(b, "NOSHEET i=%d unused=%d handle=%d mod=%d\n",
				(int) i, (int) hsheet->unused,
				hsheet->sheet != NULL, (int) hsheet->modified);
			nsk_log(b);
		}

		/* Freeze-merge: a member's rules ride in its run's merged
		 * sheet, so it is not appended -- but its own sheet is still
		 * what the delta bookkeeping below compares, so forming a
		 * run is invisible to the style cache. The head appends the
		 * merged sheet in the members' place. */
		if (sheet != NULL && role != NULL && role[i] == 2) {
			if (nsk_now != NULL)
				nsk_now[i] = sheet;
			sheet = NULL;
		} else if (sheet != NULL && role != NULL && role[i] == 1 &&
			   c->stylesheets[i].kos_group_sheet != NULL) {
			own = sheet;
			sheet = c->stylesheets[i].kos_group_sheet;
		}

		if (sheet != NULL) {
			if (nsk_log_enabled) { extern void nsk_log(const char *); char b[128];
			  sprintf(b, "SHEETAPPEND i=%d ptr=%p resolved=%d "
				"scope=%u merged=%u\n",
				(int) i, (void *) sheet,
				(i >= STYLESHEET_START &&
				 c->stylesheets[i].resolved == sheet),
				(unsigned) hsheet->scope,
				own != NULL ? c->stylesheets[i].kos_group_n : 0u);
			  nsk_log(b); }

			/* TODO: Pass the sheet's full media query, instead of
			 *       "screen".
			 */
			nsk_t = nsk_prof_now();
			css_ret = css_select_ctx_append_sheet_scoped(
							      select_ctx,
							      sheet,
							      origin,
							      "screen",
							      hsheet->scope);
			nsk_timecss("append", nsk_t);
			if (css_ret != CSS_OK) {
				css_select_ctx_destroy(select_ctx);
				free(nsk_now);
				free(role);
				return css_error_to_nserror(css_ret);
			}

			nsk_tp = nsk_prof_now();
			html_style_features_scan_sheet(c, sheet);
			nsk_us_feat += (nsk_prof_now() - nsk_tp) / 1000;

			if (nsk_now != NULL)
				nsk_now[i] = (own != NULL) ? own : sheet;
		}
	}

	/* The late-sheet delta: which slots changed their contribution, and
	 * what subject keys the changed sheets carry. Baselines update on
	 * EVERY build; keys are only collected when the late-sheet callback
	 * asked for them (tracking). Both sides of a change are scanned --
	 * the departing sheet's rules stop matching, which changes matches
	 * just as much as the arriving sheet's starting to. The outgoing
	 * pointer is still alive here: retired sheets are parked until after
	 * the context swap. */
	nsk_tp = nsk_prof_now();
	html_style_features_end(c);
	nsk_us_feat += (nsk_prof_now() - nsk_tp) / 1000;

	nsk_tp = nsk_prof_now();
	{
		struct nsk_sheet_delta *d = c->kos_sheet_delta;
		struct nsk_sheet_delta *dn = c->kos_sheet_delta_new;

		c->kos_changed_slot_n = 0;
		c->kos_changed_doc_n = 0;
		c->kos_changed_all_scoped = (nsk_now != NULL);

		for (i = 0; i != c->stylesheet_count; i++) {
			struct html_stylesheet *s = &c->stylesheets[i];
			css_stylesheet *now =
				(nsk_now != NULL) ? nsk_now[i] : NULL;

			if (now == s->kos_last_in_ctx)
				continue;

			/* Which slots moved, for the late-sheet re-box. */
			if (s->scope == 0 ||
			    c->kos_changed_slot_n >= KOS_CHANGED_SLOT_CAP) {
				c->kos_changed_all_scoped = false;
				if (s->scope == 0 && c->kos_changed_doc_n <
						KOS_CHANGED_SLOT_CAP)
					c->kos_changed_doc[
						c->kos_changed_doc_n++] =
						(unsigned int) i;
			} else {
				c->kos_changed_slot[c->kos_changed_slot_n++] =
					(unsigned int) i;
			}

			if (d != NULL && d->tracking) {
				if (nsk_now == NULL) {
					d->wide = true;
				} else {
					nsk_sheet_delta_scan(d,
							s->kos_last_in_ctx);
					nsk_sheet_delta_scan(d, now);
				}
			}

			/* And, separately, only the keys the change ADDED --
			 * what the append-safe path invalidates on. */
			if (dn != NULL && dn->tracking) {
				if (nsk_now == NULL)
					dn->wide = true;
				else
					nsk_sheet_delta_scan_new(dn,
							s->kos_last_in_ctx,
							now);
			}

			s->kos_last_in_ctx = now;
		}
	}
	nsk_us_delta = (nsk_prof_now() - nsk_tp) / 1000;
	free(nsk_now);

	/* This whole pass hangs off the completion callback of whichever sheet
	 * happens to finish LAST, so its cost lands inside that sheet's
	 * `TIMECSS convert` line. On paypal.com that was a 29-byte shadow-root
	 * `<style>` reported as 1.29s -- the real work was 552KB of author CSS
	 * rewritten and re-parsed here. Report it under its own name. */
	{
		extern void nsk_log(const char *);
		char b[192];

		free(role);
		role = NULL;
		c->kos_selctx_built = nsk_built;
		sprintf(b, "TIMECSS selctx %u us built=%u dedup=%u fp=%u "
			"merge=%u key=%u feat=%u delta=%u\n",
			(unsigned) ((nsk_prof_now() - nsk_sel0) / 1000),
			nsk_built, (unsigned) nsk_us_dedup,
			(unsigned) nsk_us_fp, (unsigned) nsk_us_merge,
			(unsigned) nsk_us_key, (unsigned) nsk_us_feat,
			(unsigned) nsk_us_delta);
		nsk_log(b);
	}

	/* Web fonts are read off the finished context rather than per sheet:
	 * the @font-face rules of a document are the ones its whole cascade
	 * holds, and the media queries around them are only answerable with
	 * every sheet's own media in hand. */
	html_webfont_scan(c, select_ctx);

	/* return new selection context to caller */
	*ret_select_ctx = select_ctx;
	return NSERROR_OK;
}


/* exported function documented in html/css.h */
nserror html_css_init(void)
{
	nserror error;

	error = html_css_fetcher_register();
	if (error != NSERROR_OK)
		return error;

	error = nsurl_create("resource:default.css",
			&html_default_stylesheet_url);
	if (error != NSERROR_OK)
		return error;

	error = nsurl_create("resource:adblock.css",
			&html_adblock_stylesheet_url);
	if (error != NSERROR_OK)
		return error;

	error = nsurl_create("resource:quirks.css",
			&html_quirks_stylesheet_url);
	if (error != NSERROR_OK)
		return error;

	error = nsurl_create("resource:user.css",
			&html_user_stylesheet_url);

	return error;
}


/* exported function documented in html/css.h */
void html_css_fini(void)
{
	sheet_cache_fini();

	if (html_user_stylesheet_url != NULL) {
		nsurl_unref(html_user_stylesheet_url);
		html_user_stylesheet_url = NULL;
	}

	if (html_quirks_stylesheet_url != NULL) {
		nsurl_unref(html_quirks_stylesheet_url);
		html_quirks_stylesheet_url = NULL;
	}

	if (html_adblock_stylesheet_url != NULL) {
		nsurl_unref(html_adblock_stylesheet_url);
		html_adblock_stylesheet_url = NULL;
	}

	if (html_default_stylesheet_url != NULL) {
		nsurl_unref(html_default_stylesheet_url);
		html_default_stylesheet_url = NULL;
	}
}

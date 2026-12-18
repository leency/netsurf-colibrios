/*
 * Copyright 2010 Michael Drake <tlsa@netsurf-browser.org>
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
 * Implementation of HTML content DOM event handling.
 */

#include <string.h>

#include "utils/config.h"
#include "utils/corestrings.h"
#include "utils/nsoption.h"
#include "utils/log.h"
#include "utils/ascii.h"
#include "utils/string.h"
#include "utils/nsurl.h"
#include "content/content.h"
#include "content/content_protected.h"
#include "content/hlcache.h"
#include "netsurf/misc.h"
#include "desktop/gui_internal.h"
#include <nsutils/time.h>
#include "kolibrios/kolibri_prof.h"
#include "javascript/js.h"

#include "netsurf/bitmap.h"

#include "html/html.h"
#include "html/private.h"
#include "html/interaction.h"
#include "html/shadow.h"
#include "html/box_special.h"
#include "html/box_textarea.h"
#include "html/object.h"
#include "css/select.h"
#include "html/css.h"
#include <limits.h>

#include "html/box.h"
#include "html/box_inspect.h"
#include "html/box_construct.h"
#include "html/svg_inline.h"
#include "html/box_manipulate.h"
#include "html/box_normalise.h"
#include "html/form_internal.h"
#include "html/dom_event.h"
#include "html/style_features.h"
#include <dom/bindings/hubbub/parser.h>	/* dom_html_template_get_element */
#include "html/hover.h"
#include "netsurf/plot_style.h"
#include "netsurf/layout.h"
#include "utils/talloc.h"
#include "html/font.h"
#include "kolibrios/kolibri_prof.h"

static void html_kos_schedule_reconvert(html_content *c);
static void html_kos_schedule_reconvert_noted(html_content *c,
					      dom_node *affected);
extern const char *nsk_inc_why;
static const char *nsk_inc_esc_why = "-";
/* Set for the duration of one root-child insertion's note path, so the
 * note and request stages say what they did with it (INSROOT lines). */
static bool nsk_insroot_trace;
static void nsk_rebox_target_desc(dom_node *n, char *out, size_t outsz);
/* Most preceding siblings an insertion will name rather than escalating to
 * the parent. */
#define NSK_INS_EXTRA 8
/* How far back the preceding-sibling walk goes looking for same-type
 * elements before giving up and taking the parent. */
#define NSK_INS_WALK 64

static dom_node *html_kos_sibling_element(dom_node *n, bool forward);
static bool html_kos_insertion_moves_others(html_content *c, dom_node *node,
		dom_node **extra, int *nextra);
static bool html_kos_dom_is_ancestor(dom_node *anc, dom_node *n);
/**
 * How deep a node sits under its document: 0 for the document itself, 1 for
 * <html>, 2 for <body>. -1 if the node is not attached.
 */
static int html_kos_dom_depth(dom_node *n)
{
	dom_node *cur = dom_node_ref(n);
	int d = 0;

	while (cur != NULL) {
		dom_node_type t;
		dom_node *up = NULL;

		if (dom_node_get_node_type(cur, &t) == DOM_NO_ERR &&
				t == DOM_DOCUMENT_NODE) {
			dom_node_unref(cur);
			return d;
		}
		if (dom_node_get_parent_node(cur, &up) != DOM_NO_ERR)
			up = NULL;
		dom_node_unref(cur);
		cur = up;
		d++;
	}

	return -1;
}

/**
 * Lowest common ancestor of two nodes, or NULL if they share none.
 *
 * One climb of \a a recorded, then \a b walked up against it -- the same
 * shape as the whole-list collapse below, for two notes rather than all of
 * them. The caller owns the returned ref.
 */
static dom_node *html_kos_dom_lca(dom_node *a, dom_node *b)
{
	dom_node *chain[64];
	dom_node *n, *q, *found = NULL;
	int depth = 0, i;

	n = dom_node_ref(a);
	while (n != NULL && depth < 64) {
		dom_node *up = NULL;

		chain[depth++] = n;	/* holds the ref */
		if (dom_node_get_parent_node(n, &up) != DOM_NO_ERR)
			up = NULL;
		n = up;
	}
	if (n != NULL)
		dom_node_unref(n);	/* deeper than 64: give up on it */

	q = dom_node_ref(b);
	while (q != NULL) {
		dom_node *up = NULL;

		for (i = 0; i < depth; i++) {
			if (chain[i] == q) {
				found = dom_node_ref(q);
				break;
			}
		}
		if (found != NULL)
			break;
		if (dom_node_get_parent_node(q, &up) != DOM_NO_ERR)
			up = NULL;
		dom_node_unref(q);
		q = up;
	}
	if (q != NULL)
		dom_node_unref(q);

	for (i = 0; i < depth; i++)
		dom_node_unref(chain[i]);

	return found;
}

static void html_kos_inc_reset(html_content *c);
static void html_kos_reconvert_cb(void *p);
static void html_kos_dirty_note_node(html_content *c, dom_node *n);
static void html_style_cache_note_child_change(html_content *c,
		dom_node *parent, dom_node *child);
static bool html_kos_removal_splice_queue(html_content *c, dom_node *node,
		bool convicted);
static void html_kos_inc_note(html_content *c, dom_node *node);
static bool html_kos_inc_box_live(html_content *c, struct box *b);
static void html_kos_schedule_reconvert_flavour(html_content *c, bool urgent,
		bool noted);
/* Tentative here; defined with its twin next to the structural drop. */
static unsigned int nsk_inval_dropped;

/* Set by Node.bnd replaceChild while it swaps an element for another of the
 * same tag. */
bool nsk_dom_replacing_same_tag;

/* libdom announces a removeChild with TWO DOMSubtreeModified at the parent
 * (_dom_node_detach_range() and _dom_node_remove_child() each send one; the
 * second is load-bearing somewhere, taking it out stalled Monaco's loader).
 * The removal token quiets the first; this quiets the second when the
 * removal was a queued splice. Pointer compare only, consumed by the next
 * DOMSubtreeModified whatever its target. */
static dom_node *nsk_rm_quiet_parent;

/* Distinct DOM mutations since the process started; see the increment in
 * html_kos_schedule_reconvert_flavour(). Read by the autotest driver. */
unsigned int nsk_dom_mut_seq;

/* When armed (n >= 0), the structural invalidation drops record WHO they
 * convicted, up to the cap; more sets the overflow flag. The removal path
 * arms this around its note_child_change() call: a handful of convicted
 * siblings can be noted individually next to the box-unlink splice, where
 * the old answer -- note the parent -- reconverts everything under it.
 * Refs held by whoever armed it. */
#define NSK_INVAL_COLLECT_MAX 8
static dom_node *nsk_inval_collected[NSK_INVAL_COLLECT_MAX];
static int nsk_inval_collect_n = -1;	/* -1 = disarmed */
static bool nsk_inval_collect_over;

/* Wall clock for the full re-box: stamped at REBOX start, reported on the
 * REBOXFULL line. The costly one runs sync=1 straight out of a redraw or
 * a geometry read, never from html_kos_reconvert_cb, so no scheduler
 * total counts it -- SCHEDTOP reads innocent while the window sits
 * frozen, and every argument about this has had to be conducted in
 * `sel=` for want of a millisecond. */
static uint64_t nsk_rebox_full_t0;

/* Re-box accounting; defined further down, used by the shared completion
 * tail above their definitions. See REBOXFULL / REBOXINC. */
extern unsigned int nsk_rebox_full_sel0;
extern bool nsk_rebox_full_active;
extern bool nsk_rebox_from_lca;

/* What a mutation whose scope is a DocumentFragment means for rendering.
 *
 * Two kinds of fragment reach the mutation callbacks. A <template>'s content
 * fragment IS rendered when the template is a shadow root (html/shadow.c
 * walks it in place of the host's children), and a script appending into
 * `host.shadowRoot` lands exactly there -- so the note has to survive, and
 * the element that stands for the fragment in every parent-chain climb is
 * the template. Every other fragment (importNode()'s, createDocumentFragment()'s)
 * is off-tree until it is inserted, and that insertion fires its own event at
 * the real parent.
 *
 * \return a NEW reference to the template element for a shadow content
 *         fragment; NULL for any other fragment (nothing rendered depends
 *         on it) and for any non-fragment.
 */
static dom_node *html_kos_fragment_template(dom_node *n)
{
	dom_node_type type;
	dom_node *tmpl = NULL;

	if (n == NULL ||
	    dom_node_get_node_type(n, &type) != DOM_NO_ERR ||
	    type != DOM_DOCUMENT_FRAGMENT_NODE)
		return NULL;

	if (dom_html_template_get_element(n, &tmpl) != DOM_NO_ERR)
		return NULL;

	return tmpl;
}

/* The node a re-box is owed AT for a shadow content fragment.
 *
 * html_kos_fragment_template() names the template, and a template is the
 * wrong thing to hand the incremental re-box: it has no box (box_construct
 * skips TEMPLATE), so the target resolves as a fresh build of the template
 * itself -- `BUILT <TEMPLATE>`, one selection, nothing rebuilt -- and the
 * shadow tree keeps every box it had. The flat tree hangs the content off
 * the HOST (html_shadow_first_child()), so the host is where the rebuild
 * starts. DPG Media's privacy gate (willy.radio, 2026-09-11): its svelte
 * dialog's late scoped <style>s dropped 20 cached selections inside the
 * shadow root, the re-box those notes bought was `first=<TEMPLATE>
 * built=1 sel=1`, and the dialog stayed laid out unstyled below the fold.
 *
 * 
eturn a NEW reference to the host for a shadow-root template's
 *         fragment, else whatever html_kos_fragment_template() answers
 */
static dom_node *html_kos_fragment_rebox_node(dom_node *n)
{
	dom_node *tmpl = html_kos_fragment_template(n);
	dom_node *host = NULL;

	if (tmpl == NULL)
		return NULL;

	if (html_shadow_is_root_template(tmpl) &&
	    dom_node_get_parent_node(tmpl, &host) == DOM_NO_ERR &&
	    host != NULL) {
		dom_node_unref(tmpl);
		return host;
	}

	return tmpl;
}

/* TEMPORARY dynamic-DOM trace -- pinning down the Gitea "Add File" dropdown,
 * whose menu never gets a box after the click. A click arms a small budget of
 * lines (see interaction.c) so the log covers the mutations that click causes
 * and nothing else; it goes quiet on its own. Remove with the NSDBG click
 * trace it hangs off. */
int nsk_dom_trace = 0;
/* Set by the first click and never cleared: rebox/paint events are logged
 * from then on regardless of the line budget. The budget only gates the
 * high-volume mutation lines -- a Gitea page load emits thousands of them
 * and used to burn the whole budget before the user ever clicked, so the
 * interesting part of the session (what happened after the click) went
 * completely unlogged. */
int nsk_dom_trace_ever = 0;

/* Master switch for the two above, off by default -- F11, alongside the
 * redraw tracing that is off for the same reason.
 *
 * Every mouse PRESS used to arm 3000 lines of it and set the `ever` flag
 * permanently, and each line is a flushed FAT16 write whose cost grows with
 * the file size (see nsk_log()). On paypal.com, whose QR badge rewrites
 * ~1300 <circle> attributes per animation tick, closing the cookie banner was
 * enough to put the machine at 100%: 1300 attr + 1300 submod lines per tick,
 * written to an 800KB file, for the rest of the session. A diagnostic must
 * not be the thing being diagnosed. */
int nsk_dom_trace_arm = 0;

/* documented in html/dom_event.h */
int html_kos_user_gesture = 0;

/* documented in html/dom_event.h */
uint64_t html_kos_last_pointer_ms = 0;

/* documented in html/dom_event.h */
unsigned int nsk_user_input_seq = 0;

void nsk_dom_trace_str(const char *what, const char *detail);
void nsk_dom_trace_always(const char *what, const char *detail);
void nsk_dom_trace_node(const char *what, dom_node *n);

void nsk_dom_trace_str(const char *what, const char *detail)
{
	extern void nsk_log(const char *);
	char b[256];

	if (nsk_dom_trace <= 0)
		return;
	nsk_dom_trace--;

	snprintf(b, sizeof(b), "NSDBG %s %s\n", what,
		 detail != NULL ? detail : "");
	nsk_log(b);
}

void nsk_dom_trace_always(const char *what, const char *detail)
{
	extern void nsk_log(const char *);
	char b[256];

	if (nsk_dom_trace_ever == 0)
		return;

	snprintf(b, sizeof(b), "NSDBG %s %s\n", what,
		 detail != NULL ? detail : "");
	nsk_log(b);
}

void nsk_dom_trace_node(const char *what, dom_node *n)
{
	dom_string *nn = NULL;
	dom_string *cls = NULL;
	dom_node_type type = DOM_ELEMENT_NODE;
	char b[256];

	if (nsk_dom_trace <= 0 || n == NULL)
		return;

	if (dom_node_get_node_type(n, &type) != DOM_NO_ERR ||
	    type != DOM_ELEMENT_NODE)
		return;

	dom_node_get_node_name(n, &nn);
	dom_element_get_attribute((dom_element *)n, corestring_dom_class, &cls);

	snprintf(b, sizeof(b), "%s=%s.[%s]", what,
		 nn != NULL ? dom_string_data(nn) : "(null)",
		 cls != NULL ? dom_string_data(cls) : "-");
	if (cls != NULL)
		dom_string_unref(cls);
	if (nn != NULL)
		dom_string_unref(nn);

	nsk_dom_trace_str(b, NULL);
}


/**
 * process a base element being inserted into the DOM
 *
 * \param htmlc The html content containing the DOM
 * \param node The DOM node being inserted
 * \return NSERROR_OK on success else appropriate error code
 */
static bool html_process_inserted_base(html_content *htmlc, dom_node *node)
{
	dom_exception exc; /* returned by libdom functions */
	dom_string *atr_string;

	/* get href attribute if present */
	exc = dom_element_get_attribute(node, corestring_dom_href, &atr_string);
	if ((exc == DOM_NO_ERR) && (atr_string != NULL)) {
		nsurl *url;
		nserror error;

		/* Resolved against the document's address, which is its
		 * fallback base URL (HTML "document base URL"): nsurl_create()
		 * takes absolute URLs only, so a relative <base href> -- the
		 * common `<base href="/">` -- failed and was dropped, leaving
		 * every relative URL on the page resolved against the address
		 * instead. music.youtube.com is exactly that page: its routes
		 * and links are written relative to "/", and from
		 * /channel/UC... they came out as /channel/channel/UC... and
		 * /channel/channel/watch?v=... (2026-09-21). */
		error = nsurl_join(content_get_url(&htmlc->base),
				   dom_string_data(atr_string), &url);
		dom_string_unref(atr_string);
		if (error == NSERROR_OK) {
			if (htmlc->base_url != NULL) {
				nsurl_unref(htmlc->base_url);
			}
			htmlc->base_url = url;
			/* The module loader keeps a copy, for resolving a
			 * dynamic import() whose importer has no URL of its
			 * own. A <base> after the first script would leave
			 * that copy pointing at the document URL. */
			html_module_bind(htmlc);
		}
	}


	/* get target attribute if present and not already set */
	if (htmlc->base_target != NULL) {
		return true;
	}

	exc = dom_element_get_attribute(node,
					corestring_dom_target,
					&atr_string);
	if ((exc == DOM_NO_ERR) && (atr_string != NULL)) {
		/* Validation rules from the HTML5 spec for the base element:
		 *  The target must be one of _blank, _self, _parent, or
		 *  _top or any identifier which does not begin with an
		 *  underscore
		 */
		if (*dom_string_data(atr_string) != '_' ||
				dom_string_caseless_lwc_isequal(atr_string,
						corestring_lwc__blank) ||
				dom_string_caseless_lwc_isequal(atr_string,
						corestring_lwc__self) ||
				dom_string_caseless_lwc_isequal(atr_string,
						corestring_lwc__parent) ||
				dom_string_caseless_lwc_isequal(atr_string,
						corestring_lwc__top)) {
			htmlc->base_target = strdup(dom_string_data(atr_string));
		}
		dom_string_unref(atr_string);
	}

	return true;
}



/**
 * Process img element being inserted into the DOM.
 *
 * \param htmlc The html content containing the DOM
 * \param node The DOM node being inserted
 * \return NSERROR_OK on success else appropriate error code
 */
static bool html_process_inserted_img(html_content *htmlc, dom_node *node)
{
	nsurl *url = NULL;
	bool success;

	/* Do nothing if foreground images are disabled */
	if (nsoption_bool(foreground_images) == false) {
		return true;
	}

	/*
	 * Responsive selection is driven by the viewport, and until this call
	 * the viewport was only established at the end of parsing (see
	 * html_finish_conversion) -- so every pick made here saw the 800px
	 * fallback while box construction later saw the real width. Both
	 * happened to land on the same candidate on abcnews.com, but only
	 * because its variants (384/512/704/1024) put 800 and 997 in the same
	 * bracket; a site with a breakpoint between them would fetch every
	 * image twice again. Asking for the dimensions now makes the two
	 * passes agree by construction.
	 *
	 * Idempotent and one-shot: html_get_dimensions always leaves a
	 * non-zero width (it falls back to 800x600 when no window has
	 * responded yet), and html_finish_conversion refreshes it regardless.
	 */
	if (htmlc->media.width == 0) {
		html_get_dimensions(htmlc);
	}

	/* The same selection box construction will make: <picture> sources,
	 * then srcset, then src. Speculating on bare src is worse than not
	 * speculating at all on a srcset-using page -- the wrong (usually
	 * full-size) image is fetched to completion and thrown away, then the
	 * variant the box actually wants is fetched on top. By the time the
	 * img is inserted its <picture> parent and <source> siblings are
	 * already in the tree (they precede it in the markup), so the answer
	 * here is the final one. */
	if (box_img_choose_url(node, htmlc, &url) == false) {
		return false;
	}
	if (url == NULL) {
		return true;
	}

	/* If a script assigned `src` while this element was still detached, it
	 * started a fetch of that bare URL by hand -- box construction only
	 * walks the document, so nothing else would have fetched for a
	 * `new Image()` preloader or a format probe. The element is in the
	 * tree NOW, the selection above is its final answer, and on a
	 * <picture> that answer is nearly always a different, far smaller
	 * file. Retire the assignment's fetch here, before it has had time to
	 * pull anything down.
	 *
	 * abcnews.go.com builds every <img> detached, points it at the master
	 * image and only then wraps it in its <picture> and inserts it: 97 of
	 * its 98 photographs came down twice, 71.7 MB instead of 7.3 MB, which
	 * was enough to push the page past a 60 second load (2026-09-10).
	 */
	html_object_abandon_script_fetch(htmlc, node, url);

	/* Speculatively fetch the image */
	success = html_fetch_object(htmlc, url, NULL, CONTENT_IMAGE, HTML_OBJECT_CONTENT);
	nsurl_unref(url);

	return success;
}


/**
 * process a LINK element being inserted into the DOM
 *
 * \note only the http-equiv attribute for refresh is currently considered
 *
 * \param htmlc The html content containing the DOM
 * \param n The DOM node being inserted
 * \return NSERROR_OK on success else appropriate error code
 */
static bool html_process_inserted_link(html_content *c, dom_node *node)
{
	struct content_rfc5988_link link; /* the link added to the content */
	dom_exception exc; /* returned by libdom functions */
	dom_string *atr_string;
	nserror error;

	/* Handle stylesheet loading */
	html_css_process_link(c, (dom_node *)node);

	/* try Generic link handling */

	memset(&link, 0, sizeof(struct content_rfc5988_link));

	/* check that the relation exists - w3c spec says must be present */
	exc = dom_element_get_attribute(node, corestring_dom_rel, &atr_string);
	if ((exc != DOM_NO_ERR) || (atr_string == NULL)) {
		return false;
	}
	/* get a lwc string containing the link relation */
	exc = dom_string_intern(atr_string, &link.rel);
	dom_string_unref(atr_string);
	if (exc != DOM_NO_ERR) {
		return false;
	}

	/* check that the href exists - w3c spec says must be present */
	exc = dom_element_get_attribute(node, corestring_dom_href, &atr_string);
	if ((exc != DOM_NO_ERR) || (atr_string == NULL)) {
		lwc_string_unref(link.rel);
		return false;
	}

	/* get nsurl */
	error = nsurl_join(c->base_url, dom_string_data(atr_string),
			&link.href);
	dom_string_unref(atr_string);
	if (error != NSERROR_OK) {
		lwc_string_unref(link.rel);
		return false;
	}

	/* look for optional properties -- we don't care if internment fails */

	exc = dom_element_get_attribute(node,
			corestring_dom_hreflang, &atr_string);
	if ((exc == DOM_NO_ERR) && (atr_string != NULL)) {
		/* get a lwc string containing the href lang */
		(void)dom_string_intern(atr_string, &link.hreflang);
		dom_string_unref(atr_string);
	}

	exc = dom_element_get_attribute(node,
			corestring_dom_type, &atr_string);
	if ((exc == DOM_NO_ERR) && (atr_string != NULL)) {
		/* get a lwc string containing the type */
		(void)dom_string_intern(atr_string, &link.type);
		dom_string_unref(atr_string);
	}

	exc = dom_element_get_attribute(node,
			corestring_dom_media, &atr_string);
	if ((exc == DOM_NO_ERR) && (atr_string != NULL)) {
		/* get a lwc string containing the media */
		(void)dom_string_intern(atr_string, &link.media);
		dom_string_unref(atr_string);
	}

	exc = dom_element_get_attribute(node,
			corestring_dom_sizes, &atr_string);
	if ((exc == DOM_NO_ERR) && (atr_string != NULL)) {
		/* get a lwc string containing the sizes */
		(void)dom_string_intern(atr_string, &link.sizes);
		dom_string_unref(atr_string);
	}

	/* add to content */
	content__add_rfc5988_link(&c->base, &link);

	if (link.sizes != NULL)
		lwc_string_unref(link.sizes);
	if (link.media != NULL)
		lwc_string_unref(link.media);
	if (link.type != NULL)
		lwc_string_unref(link.type);
	if (link.hreflang != NULL)
		lwc_string_unref(link.hreflang);

	nsurl_unref(link.href);
	lwc_string_unref(link.rel);

	return true;
}


/* handler for a SCRIPT which has been added to a tree */
static void
dom_SCRIPT_showed_up(html_content *htmlc, dom_html_script_element *script)
{
	dom_exception exc;
	dom_html_script_element_flags flags;
	dom_hubbub_error res;
	bool within;

	if (!htmlc->enable_scripting) {
		NSLOG(netsurf, INFO, "Encountered a script, but scripting is off, ignoring");
		return;
	}

	NSLOG(netsurf, DEEPDEBUG, "Encountered a script, node %p showed up", script);

	exc = dom_html_script_element_get_flags(script, &flags);
	if (exc != DOM_NO_ERR) {
		NSLOG(netsurf, DEEPDEBUG, "Unable to retrieve flags, giving up");
		return;
	}

	if (flags & DOM_HTML_SCRIPT_ELEMENT_FLAG_PARSER_INSERTED) {
		NSLOG(netsurf, DEBUG, "Script was parser inserted, skipping");
		return;
	}

	exc = dom_node_contains(htmlc->document, script, &within);
	if (exc != DOM_NO_ERR) {
		NSLOG(netsurf, DEBUG, "Unable to determine if script was within document, ignoring");
		return;
	}

	if (!within) {
		NSLOG(netsurf, DEBUG, "Script was not within the document, ignoring for now");
		return;
	}

	res = html_process_script(htmlc, (dom_node *) script);
	if (res == DOM_HUBBUB_OK) {
		NSLOG(netsurf, DEEPDEBUG, "Inserted script has finished running");
	} else {
		if (res == (DOM_HUBBUB_HUBBUB_ERR | HUBBUB_PAUSED)) {
			NSLOG(netsurf, DEEPDEBUG, "Inserted script has launced asynchronously");
		} else {
			NSLOG(netsurf, DEEPDEBUG, "Failure starting script");
		}
	}
}


/**
 * process a META element being inserted into the DOM
 *
 * \note only the http-equiv attribute for refresh is currently considered
 *
 * \param htmlc The html content containing the DOM
 * \param n The DOM node being inserted
 * \return NSERROR_OK on success else appropriate error code
 */
static nserror html_process_inserted_meta(html_content *c, dom_node *n)
{
	union content_msg_data msg_data;
	const char *url, *end, *refresh = NULL;
	char *new_url;
	char quote = '\0';
	dom_string *equiv, *content;
	dom_exception exc;
	nsurl *nsurl;
	nserror error = NSERROR_OK;

	if (c->refresh) {
		/* refresh already delt with */
		return NSERROR_OK;
	}

	exc = dom_element_get_attribute(n, corestring_dom_http_equiv, &equiv);
	if (exc != DOM_NO_ERR) {
		return NSERROR_DOM;
	}

	if (equiv == NULL) {
		return NSERROR_OK;
	}

	if (!dom_string_caseless_lwc_isequal(equiv, corestring_lwc_refresh)) {
		dom_string_unref(equiv);
		return NSERROR_OK;
	}

	dom_string_unref(equiv);

	exc = dom_element_get_attribute(n, corestring_dom_content, &content);
	if (exc != DOM_NO_ERR) {
		return NSERROR_DOM;
	}

	if (content == NULL) {
		return NSERROR_OK;
	}

	end = dom_string_data(content) + dom_string_byte_length(content);

	/* content  := *LWS intpart fracpart? *LWS [';' *LWS *1url *LWS]
	 * intpart  := 1*DIGIT
	 * fracpart := 1*('.' | DIGIT)
	 * url      := "url" *LWS '=' *LWS (url-nq | url-sq | url-dq)
	 * url-nq   := *urlchar
	 * url-sq   := "'" *(urlchar | '"') "'"
	 * url-dq   := '"' *(urlchar | "'") '"'
	 * urlchar  := [#x9#x21#x23-#x26#x28-#x7E] | nonascii
	 * nonascii := [#x80-#xD7FF#xE000-#xFFFD#x10000-#x10FFFF]
	 */

	url = dom_string_data(content);

	/* *LWS */
	while (url < end && ascii_is_space(*url)) {
		url++;
	}

	/* intpart */
	if (url == end || (*url < '0' || '9' < *url)) {
		/* Empty content, or invalid timeval */
		dom_string_unref(content);
		return NSERROR_OK;
	}

	msg_data.delay = (int) strtol(url, &new_url, 10);
	/* a very small delay and self-referencing URL can cause a loop
	 * that grinds machines to a halt. To prevent this we set a
	 * minimum refresh delay of 1s. */
	if (msg_data.delay < 1) {
		msg_data.delay = 1;
	}

	url = new_url;

	/* fracpart? (ignored, as delay is integer only) */
	while (url < end && (('0' <= *url && *url <= '9') ||
			*url == '.')) {
		url++;
	}

	/* *LWS */
	while (url < end && ascii_is_space(*url)) {
		url++;
	}

	/* ';' */
	if (url < end && *url == ';')
		url++;

	/* *LWS */
	while (url < end && ascii_is_space(*url)) {
		url++;
	}

	if (url == end) {
		/* Just delay specified, so refresh current page */
		dom_string_unref(content);

		c->base.refresh = nsurl_ref(content_get_url(&c->base));

		content_broadcast(&c->base, CONTENT_MSG_REFRESH, &msg_data);

		return NSERROR_OK;
	}

	/* "url" */
	if (url <= end - 3) {
		if (strncasecmp(url, "url", 3) == 0) {
			url += 3;
		} else {
			/* Unexpected input, ignore this header */
			dom_string_unref(content);
			return NSERROR_OK;
		}
	} else {
		/* Insufficient input, ignore this header */
		dom_string_unref(content);
		return NSERROR_OK;
	}

	/* *LWS */
	while (url < end && ascii_is_space(*url)) {
		url++;
	}

	/* '=' */
	if (url < end) {
		if (*url == '=') {
			url++;
		} else {
			/* Unexpected input, ignore this header */
			dom_string_unref(content);
			return NSERROR_OK;
		}
	} else {
		/* Insufficient input, ignore this header */
		dom_string_unref(content);
		return NSERROR_OK;
	}

	/* *LWS */
	while (url < end && ascii_is_space(*url)) {
		url++;
	}

	/* '"' or "'" */
	if (url < end && (*url == '"' || *url == '\'')) {
		quote = *url;
		url++;
	}

	/* Start of URL */
	refresh = url;

	if (quote != 0) {
		/* url-sq | url-dq */
		while (url < end && *url != quote)
			url++;
	} else {
		/* url-nq */
		while (url < end && !ascii_is_space(*url))
			url++;
	}

	/* '"' or "'" or *LWS (we don't care) */
	if (url > refresh) {
		/* There's a URL */
		new_url = strndup(refresh, url - refresh);
		if (new_url == NULL) {
			dom_string_unref(content);
			return NSERROR_NOMEM;
		}

		error = nsurl_join(c->base_url, new_url, &nsurl);
		if (error == NSERROR_OK) {
			/* broadcast valid refresh url */

			c->base.refresh = nsurl;

			content_broadcast(&c->base,
					  CONTENT_MSG_REFRESH,
					  &msg_data);
			c->refresh = true;
		}

		free(new_url);

	}

	dom_string_unref(content);

	return error;
}


/**
 * Process title element being inserted into the DOM.
 *
 * https://html.spec.whatwg.org/multipage/semantics.html#the-title-element
 *
 * \param htmlc The html content containing the DOM
 * \param node The DOM node being inserted
 * \return NSERROR_OK on success else appropriate error code
 */
static nserror html_process_inserted_title(html_content *htmlc, dom_node *node)
{
	if (htmlc->title == NULL) {
		/* only the first title is considered */
		htmlc->title = dom_node_ref(node);
	}
	return NSERROR_OK;
}


/** process title node */
static bool html_process_title(html_content *c, dom_node *node)
{
	dom_exception exc; /* returned by libdom functions */
	dom_string *title;
	char *title_str;
	bool success;

	exc = dom_node_get_text_content(node, &title);
	if ((exc != DOM_NO_ERR) || (title == NULL)) {
		return false;
	}

	title_str = squash_whitespace(dom_string_data(title));
	dom_string_unref(title);

	if (title_str == NULL) {
		return false;
	}

	success = content__set_title(&c->base, title_str);

	free(title_str);

	return success;
}


/**
 * Is \a n a child of the root element that builds no box?
 *
 * Such a node is invisible to the box tree AND unreachable by the note
 * resolution: the only box above it is the root's, which has no parent to
 * splice against. Both halves matter -- a boxless node deeper in the tree
 * resolves onto its parent perfectly well.
 */
/**
 * Is \a n the document's root element?
 */
static bool html_kos_is_root_element(dom_node *n)
{
	dom_node *parent = NULL;
	dom_node_type pt;
	bool is_root = false;

	if (dom_node_get_parent_node(n, &parent) != DOM_NO_ERR ||
			parent == NULL)
		return false;

	if (dom_node_get_node_type(parent, &pt) == DOM_NO_ERR &&
			pt == DOM_DOCUMENT_NODE)
		is_root = true;

	dom_node_unref(parent);

	return is_root;
}


static bool html_kos_note_is_boxless_root_child(dom_node *n)
{
	dom_node *parent = NULL;
	dom_node *grand = NULL;
	dom_node_type nt;
	dom_html_element_type tag;
	bool root_child = false;

	if (box_for_node(n) != NULL)
		return false;

	/* <body> is a child of the root that HAS no box until the first
	 * conversion has run -- so a plain "boxless child of the root" test
	 * calls it invisible for the whole of the parse, drops every note
	 * taken there, and nothing ever schedules the re-box hydration needs.
	 * That is exactly what shipping this without the exception did:
	 * airbnb stopped at `Done 7.5s ... 227 Kb`, 4 re-boxes instead of 17,
	 * `SCRIPT pass defer=1 ran=0 left=0/51`. <frameset> is the same
	 * thing for a frameset document. */
	nt = DOM_NODE_TYPE_COUNT;
	tag = DOM_HTML_ELEMENT_TYPE__UNKNOWN;
	if (dom_node_get_node_type(n, &nt) == DOM_NO_ERR &&
	    nt == DOM_ELEMENT_NODE &&
	    dom_html_element_get_tag_type((dom_html_element *) n, &tag) ==
			DOM_NO_ERR &&
	    (tag == DOM_HTML_ELEMENT_TYPE_BODY ||
	     tag == DOM_HTML_ELEMENT_TYPE_FRAMESET))
		return false;

	/* Not every child of the root is boxless for good. The box builder
	 * refuses the probe idiom and the metadata elements and renders the
	 * rest, exactly as a browser does (box_root_child_unrendered()) -- and
	 * a rendered one arrives here in the window between its insertion and
	 * the re-box that builds it, with box_for_node() still NULL. Dropping
	 * that note is what would keep it boxless for ever: www.apple.com's
	 * fixed-position viewport probe measured 0x0 and its homepage ran its
	 * whole scroll model on `windowHeight = 0`. <head> is the one addition
	 * -- display:none in the UA sheet, so it never had a box to lose. */
	if (nt == DOM_ELEMENT_NODE && tag != DOM_HTML_ELEMENT_TYPE_HEAD &&
	    box_root_child_unrendered(n) == false)
		return false;

	if (dom_node_get_parent_node(n, &parent) != DOM_NO_ERR ||
			parent == NULL)
		return false;

	/* Against the TREE, not the document: the root element is the one
	 * whose parent is the document node. Asking
	 * dom_document_get_document_element() would be equivalent and costs
	 * two more calls on a path that runs for every noted mutation --
	 * and a per-note DOM walk is what once took bbc.com's hydration from
	 * 16s to 48s.
	 *
	 * Note this is a positional test, not a box test. The box test was
	 * the first cut and it only caught 4 of 13: a loader appends its
	 * <script> while the box tree is being rebuilt, and for the whole of
	 * that window <html> has no box for the test to find. */
	if (dom_node_get_parent_node(parent, &grand) == DOM_NO_ERR &&
			grand != NULL) {
		dom_node_type gt;

		if (dom_node_get_node_type(grand, &gt) == DOM_NO_ERR &&
				gt == DOM_DOCUMENT_NODE)
			root_child = true;
		dom_node_unref(grand);
	}

	dom_node_unref(parent);

	return root_child;
}

/**
 * Deal with input elements being modified by resyncing their gadget
 * if they have one.
 */
static void html_texty_element_update(html_content *htmlc, dom_node *node)
{
	struct box *box = box_for_node(node);
	if (box == NULL) {
		return; /* No Box (yet?) so no gadget to update */
	}
	if (box->gadget == NULL) {
		return; /* No gadget yet (under construction perhaps?) */
	}
	form_gadget_sync_with_dom(box->gadget);
	/* And schedule a redraw for the box */
	html__redraw_a_box(htmlc, box);
}


/**
 * Whether a node currently hangs off the document.
 *
 * Custom element reactions turn on this distinction: an element moved about
 * inside a detached fragment is neither connected nor disconnected, and must
 * not see connectedCallback. Node.isConnected is not available at this level,
 * so the ancestor chain is walked.
 */
/* exported interface documented in html/private.h */
bool dom_node_in_document(dom_node *node)
{
	dom_node *n = node;
	bool ret = false;

	dom_node_ref(n);

	while (n != NULL) {
		dom_node *parent = NULL;
		dom_node_type type;

		if (dom_node_get_node_type(n, &type) == DOM_NO_ERR &&
		    type == DOM_DOCUMENT_NODE) {
			ret = true;
			dom_node_unref(n);
			break;
		}

		if (dom_node_get_parent_node(n, &parent) != DOM_NO_ERR) {
			dom_node_unref(n);
			break;
		}

		dom_node_unref(n);
		n = parent;
	}

	return ret;
}


/**
 * Does \a n's subtree mention any of the sheets' :has() atoms?
 *
 * Budgeted depth-first walk; exhausting the budget answers "yes" -- a
 * subtree too big to prove clean is treated as touching. Every element is
 * tested against each atom as a tag name (caseless: the atom is lowercase,
 * the DOM name upper), a class (the bloom-backed has_class), an attribute
 * NAME and the id VALUE -- one atom set for all kinds, so a cross-kind hit
 * only adds conservatism.
 */
static bool html_kos_has_probe_walk(dom_node *n, lwc_string **atoms,
		dom_string **attr_names, int natoms, int *budget)
{
	dom_node_type type;
	dom_node *child = NULL;
	int i;

	if (--(*budget) < 0)
		return true;
	if (dom_node_get_node_type(n, &type) != DOM_NO_ERR)
		return true;

	if (type == DOM_ELEMENT_NODE) {
		dom_string *nm = NULL;
		dom_string *idv = NULL;

		if (dom_node_get_node_name(n, &nm) != DOM_NO_ERR ||
		    nm == NULL)
			return true;
		for (i = 0; i < natoms; i++) {
			if (dom_string_caseless_lwc_isequal(nm, atoms[i])) {
				dom_string_unref(nm);
				return true;
			}
		}
		dom_string_unref(nm);

		for (i = 0; i < natoms; i++) {
			bool m = false;

			if (dom_element_has_class(n, atoms[i], &m) ==
					DOM_NO_ERR && m)
				return true;
			m = false;
			if (attr_names[i] != NULL &&
			    dom_element_has_attribute(n, attr_names[i],
					&m) == DOM_NO_ERR && m)
				return true;
		}

		if (dom_element_get_attribute(n, corestring_dom_id,
				&idv) == DOM_NO_ERR && idv != NULL) {
			for (i = 0; i < natoms; i++) {
				if (dom_string_lwc_isequal(idv, atoms[i])) {
					dom_string_unref(idv);
					return true;
				}
			}
			dom_string_unref(idv);
		}
	}

	if (dom_node_get_first_child(n, &child) != DOM_NO_ERR)
		return true;
	while (child != NULL) {
		dom_node *next = NULL;

		if (html_kos_has_probe_walk(child, atoms, attr_names,
				natoms, budget)) {
			dom_node_unref(child);
			return true;
		}
		if (dom_node_get_next_sibling(child, &next) != DOM_NO_ERR)
			next = NULL;
		dom_node_unref(child);
		child = next;
	}
	return false;
}

/**
 * Can removing \a node's subtree change what some ancestor's `:has()`
 * matches? False when the sheets have no :has(), or when their arguments'
 * atoms (reported by libcss, collected in style_features) provably miss
 * everything the subtree contains. The blanket has_has answer closed this
 * path on every modern design-system sheet -- Google Sheets' waffle CSS
 * carries five :has() uses, all with class or `a` arguments.
 */
#define NSK_HAS_ATOM_MAX 128
static bool html_kos_subtree_probe(dom_node *node, lwc_string **atoms,
		int natoms)
{
	dom_string *attr_names[NSK_HAS_ATOM_MAX];
	int i;
	int budget = 400;
	bool touches;

	for (i = 0; i < natoms; i++) {
		attr_names[i] = NULL;
		if (dom_string_create_interned(
				(const uint8_t *) lwc_string_data(atoms[i]),
				lwc_string_length(atoms[i]),
				&attr_names[i]) != DOM_NO_ERR)
			attr_names[i] = NULL;
	}

	touches = html_kos_has_probe_walk(node, atoms, attr_names, natoms,
			&budget);

	for (i = 0; i < natoms; i++) {
		if (attr_names[i] != NULL)
			dom_string_unref(attr_names[i]);
	}
	return touches;
}

/**
 * Queue a removed element for the box-unlink splice, when that is the whole
 * honest answer to its removal.
 *
 * A removal notes its PARENT, and the "incremental" re-box then reconverts
 * everything under it -- which for a direct child of <body> is the whole
 * document (Google Sheets removing its loading screen: three full-body
 * reconverts of ~3000 selections, 13-14s each on real hardware). But when
 * the style invalidation that already ran convicted nobody -- no
 * positional/sibling selector reaches across the edit, no :empty flip, no
 * :has() anywhere in the sheets -- no OTHER element's style can have
 * changed, and taking the removed subtree's box out of the tree in place
 * is everything the re-box would have achieved.
 *
 * Called from the DOMNodeRemoved default action, BEFORE the detach, so the
 * parent chain is still in place for the checks. The unlink itself is
 * deferred to the head of the next incremental pass (the box tree must not
 * be edited out from under a conversion); this only decides and queues.
 *
 * \return true when the removal is fully handled (queued, or provably
 *         invisible); false to fall back to noting the parent.
 */
static bool html_kos_removal_splice_queue(html_content *c, dom_node *node,
		bool convicted)
{
	struct box *b;
	const char *refuse = NULL;
	dom_node *recheck_parent = NULL;

	if (nsoption_bool(removal_splice) == false)
		return false;

	if (convicted)
		refuse = "convicted";
	else if (c->kos_ever_had_layout == false)
		refuse = "nolayout";
	else if (c->kos_in_reconvert)
		refuse = "inreconvert";
	else if (c->layout == NULL)
		refuse = "layoutnull";
	else if (c->kos_removed_n >= NSK_KOS_REMOVED_CAP)
		refuse = "cap";
	/* :has() looks down: a removal can change what an ANCESTOR matches,
	 * and no invalidation here covers that direction -- but only when
	 * the removed subtree could intersect some :has() argument at all.
	 * The atom probe answers that per subtree; when it cannot (Google
	 * Sheets' waffle CSS carries ~170 :has() uses, several unboundable),
	 * the fallback narrows the question to the honesty bar the existing
	 * code already sets. A reconvert of the parent -- the path being
	 * replaced -- re-selects nothing ABOVE the parent either, so
	 * ancestors' :has flips are stale on both paths; within the parent's
	 * scope only the PARENT's own selection can see into the removed
	 * subtree (a sibling's :has cannot reach it), so with subject-only
	 * :has a recheck of the parent -- fresh select, compare, keep on
	 * equal -- proves the splice as honest as the reconvert. Off-subject
	 * :has (`.x:has(a) .y`) can restyle the parent's OTHER descendants
	 * and keeps the old path. */
	else if (html_style_features_has(c)) {
		lwc_string *atoms[NSK_HAS_ATOM_MAX];
		int n;

		/* The off-subject carriers first: `.x:has(a) .y` restyles
		 * OTHER elements under the carrier, which nothing short of
		 * the parent reconvert covers. Refuse only when the removed
		 * subtree could actually intersect such an argument. */
		n = html_style_features_has_reach_atoms_get(c, atoms,
				NSK_HAS_ATOM_MAX);
		if (n < 0)
			refuse = "hasreachunb";
		else if (n > 0 && html_kos_subtree_probe(node, atoms, n))
			refuse = "hasreach";

		/* Subject-only carriers (`X:has(arg)`) change only X's own
		 * match, and within the parent's scope -- the honesty bar
		 * the reconvert path itself sets, since it re-selects
		 * nothing above the parent either -- only the PARENT can see
		 * into the removed subtree. When the subtree could intersect
		 * an argument, a recheck of the parent settles it -- but a
		 * fresh select made NOW, with the child still attached
		 * (this event fires before the detach), answers the wrong
		 * moment. So the recheck is deferred: the parent rides along
		 * in the queue and the resolution pass, running after the
		 * detach, compares the post-removal selection against the
		 * surviving entry. */
		if (refuse == NULL) {
			n = html_style_features_has_atoms_get(c, atoms,
					NSK_HAS_ATOM_MAX);
			if (n != 0 &&
			    (n < 0 ||
			     html_kos_subtree_probe(node, atoms, n))) {
				if (dom_node_get_parent_node(node,
						&recheck_parent) !=
						DOM_NO_ERR ||
				    recheck_parent == NULL)
					refuse = "hasnoparent";
			}
		}
	}

	if (refuse == NULL) {
		b = box_for_node(node);
		if (b == NULL) {
			/* Never rendered (display:none, or under a boxless
			 * ancestor): with nobody convicted above, this
			 * removal changes nothing on screen at all. No
			 * note, no splice. */
			{ extern void nsk_log(const char *);
			  static int budget = 40;
			  if (budget > 0) { budget--;
				nsk_log("REMSPLICE invisible\n"); } }
			return true;
		}

		/* Only the shapes where the unlink is provably the whole
		 * job: a block-level box under a block-level parent. An
		 * inline runs to its inline_end twin through the sibling
		 * line; a float sits in a wrapper of its own; a table part
		 * breaks the table's anonymous-box invariants. All of those
		 * keep the parent-reconvert path. */
		if (html_kos_inc_box_live(c, b) == false)
			refuse = "notlive";
		else if (b->parent == NULL)
			refuse = "noparent";
		else if (b->type != BOX_BLOCK && b->type != BOX_FLEX &&
			 b->type != BOX_GRID && b->type != BOX_TABLE)
			refuse = "boxtype";
		else if (b->parent->type != BOX_BLOCK &&
			 b->parent->type != BOX_FLEX &&
			 b->parent->type != BOX_GRID &&
			 b->parent->type != BOX_TABLE_CELL)
			refuse = "partype";
		/* Two line groups with only this block between them would
		 * need the merge box_normalise() does; pointer surgery
		 * cannot prove that. */
		else if (b->prev != NULL && b->next != NULL &&
			 b->prev->type == BOX_INLINE_CONTAINER &&
			 b->next->type == BOX_INLINE_CONTAINER)
			refuse = "linemerge";
		/* The root box must keep its <body>: refuse when the box
		 * parent is the root (no parent of its own). */
		else if (b->parent->parent == NULL)
			refuse = "rootchild";
	}

	if (refuse != NULL) {
		extern void nsk_log(const char *);
		static int budget = 60;

		if (budget > 0) { budget--;
			char lb[120], d[72];

			nsk_rebox_target_desc(node, d, sizeof(d));
			snprintf(lb, sizeof(lb),
				 "REMSPLICE refuse %s <%s>\n", refuse, d);
			nsk_log(lb);
		}
		if (recheck_parent != NULL)
			dom_node_unref(recheck_parent);
		return false;
	}

	/* The parent's :empty state may only flip when the last counting
	 * child leaves; with another one staying, the sheets' :empty rules
	 * cannot change anything. (:only-child and friends are positional
	 * and already covered by the conviction gate.) */
	if (html_style_features_empty(c) &&
	    nscss_node_counts_for_empty(node)) {
		dom_node *parent = NULL, *ch = NULL;
		bool other_counts = false;

		if (dom_node_get_parent_node(node, &parent) != DOM_NO_ERR ||
		    parent == NULL) {
			if (recheck_parent != NULL)
				dom_node_unref(recheck_parent);
			return false;
		}
		if (dom_node_get_first_child(parent, &ch) != DOM_NO_ERR)
			ch = NULL;
		while (ch != NULL) {
			dom_node *next = NULL;

			if (ch != node && nscss_node_counts_for_empty(ch)) {
				other_counts = true;
				dom_node_unref(ch);
				break;
			}
			if (dom_node_get_next_sibling(ch, &next) != DOM_NO_ERR)
				next = NULL;
			dom_node_unref(ch);
			ch = next;
		}
		dom_node_unref(parent);
		if (other_counts == false) {
			if (recheck_parent != NULL)
				dom_node_unref(recheck_parent);
			return false;
		}
	}

	c->kos_removed_parent[c->kos_removed_n] = recheck_parent; /* the ref */
	c->kos_removed[c->kos_removed_n++] = dom_node_ref(node);

	{ extern void nsk_log(const char *); static int budget = 80;
	  if (budget > 0) { budget--; char lb[104], d[72];
		nsk_rebox_target_desc(node, d, sizeof(d));
		snprintf(lb, sizeof(lb), "REMSPLICE queued <%s>\n", d);
		nsk_log(lb); } }

	nsk_inc_why = "removed-splice";
	html_kos_schedule_reconvert_flavour(c, false, true);

	return true;
}

/**
 * callback for DOMNodeRemoved end type
 *
 * libdom dispatches this while the node is still attached, which is what lets
 * the connectedness test above tell a removal from the document apart from a
 * shuffle inside a fragment.
 */
static void
dom_default_action_DOMNodeRemoved_cb(struct dom_event *evt, void *pw)
{
	html_content *htmlc = pw;

	dom_event_target *node;
	dom_node_type type;
	dom_exception exc;

	exc = dom_event_get_target(evt, &node);
	if ((exc != DOM_NO_ERR) || (node == NULL)) {
		return;
	}

	/* The pixels the node currently owns need repainting after the
	 * re-box, and only now -- while it still has a box -- can they be
	 * located. */
	html_kos_dirty_note_node(htmlc, (dom_node *) node);

	/* As for insertion: a removal changes the sibling and child counts
	 * positional selectors are matched against, but only within the
	 * bounds html_style_cache_note_child_change() describes. Whether
	 * that pass convicted anyone (dropped a sibling's or the parent's
	 * cached selection) is also what decides, below, whether the cheap
	 * box-unlink splice is honest or the parent must be reconverted. */
	bool removal_convicted = true;
	dom_node *convicted[NSK_INVAL_COLLECT_MAX];
	int nconvicted = 0;
	{
		dom_node *parent = NULL;

		if (dom_node_get_parent_node((dom_node *) node,
				&parent) == DOM_NO_ERR && parent != NULL) {
			int k;

			/* Collect who the structural invalidation convicts:
			 * a handful of siblings can be noted individually
			 * beside the box-unlink splice below, where "someone
			 * was convicted" used to buy the whole parent
			 * reconvert. Overflow keeps the old answer. */
			nsk_inval_collect_n = 0;
			nsk_inval_collect_over = false;
			html_style_cache_note_child_change(htmlc, parent,
					(dom_node *) node);
			nconvicted = nsk_inval_collect_n;
			for (k = 0; k < nconvicted; k++)
				convicted[k] = nsk_inval_collected[k];
			nsk_inval_collect_n = -1;
			removal_convicted = nsk_inval_collect_over;
			/* Half of a same-tag replaceChild: the siblings keep
			 * their positions, so nobody is convicted. */
			if (nsk_dom_replacing_same_tag) {
				for (k = 0; k < nconvicted; k++)
					dom_node_unref(convicted[k]);
				nconvicted = 0;
				removal_convicted = false;
			}
			/* The DOMSubtreeModified that follows the detach is
			 * dispatched at the parent. */
			htmlc->style_cache_attr_token = parent;
			htmlc->style_cache_attr_quiet = false;
			htmlc->style_cache_attr_rebox_quiet = false;
			dom_node_unref(parent);
		} else if (dom_node_in_document((dom_node *) node)) {
			/* No parent AND still in the document: nothing narrower
			 * can be said about what the removal reaches, so retire
			 * everything.
			 *
			 * A parentless node that is NOT in the document is a
			 * different animal: it matched no selector in this
			 * document and can invalidate nothing. Svelte's hydration
			 * empties its claim fragments that way, and each such
			 * removal used to retire EVERY cached selection in the
			 * document -- 200+ flushes on one tv.apple.com load, and
			 * 2393 of 7571 selections (SELMISS2 gen=) re-ran only
			 * because the generation had moved under them. The root
			 * element alone costs 2596 selector callbacks each time
			 * (SELHOT <HTML>), and it was re-selected 60 times. */
			html_style_cache_flush(htmlc);
		}
	}

	exc = dom_node_get_node_type(node, &type);

	/* A <style>/<link> leaving the document takes its rules with it.
	 * localize.js (discord.com's translation loader) hides the page
	 * behind an injected `*{color:transparent!important}` <style> and
	 * removes it once translations are in -- without this, the sheet
	 * stayed in the selection context and the page went permanently
	 * black. */
	if ((exc == DOM_NO_ERR) && (type == DOM_ELEMENT_NODE) &&
	    dom_node_in_document((dom_node *)node)) {
		dom_html_element_type tag_type;

		if (dom_html_element_get_tag_type(
				(dom_html_element *) node,
				&tag_type) != DOM_NO_ERR) {
			tag_type = DOM_HTML_ELEMENT_TYPE__UNKNOWN;
		}
		if (tag_type == DOM_HTML_ELEMENT_TYPE__UNKNOWN &&
		    html_css_foreign_style_element((dom_node *) node)) {
			tag_type = DOM_HTML_ELEMENT_TYPE_STYLE;
		}
		if (tag_type == DOM_HTML_ELEMENT_TYPE_STYLE ||
		    tag_type == DOM_HTML_ELEMENT_TYPE_LINK) {
			html_css_note_sheet_removed(htmlc, (dom_node *) node);
		} else {
			/* The removed subtree may CONTAIN sheets: pulling a
			 * <head> out removes its <style>s just as surely,
			 * and their rules kept matching (an Acid3
			 * selectorTest rebuilds the iframe document this
			 * way for every test, so stale sheets from earlier
			 * tests polluted every later one). */
			html_css_note_subtree_removed(htmlc,
					(dom_node *) node);
		}
	}

	if ((exc == DOM_NO_ERR) && (type == DOM_ELEMENT_NODE) &&
	    htmlc->enable_scripting && (htmlc->jsthread != NULL) &&
	    html_shadow_connected((dom_node *)node)) {
		js_handle_element_disconnected(htmlc->jsthread,
					       (dom_element *)node);
	}

	/* A removal changes the rendered tree just as an insertion does, but
	 * nothing downstream was asking for a re-box: React stripping its 62
	 * grey image placeholders off bbc.com after the initial conversion
	 * left the DOM clean and the SCREEN painting boxes for nodes that no
	 * longer existed. (Insertions get this from the DOMNodeInserted
	 * default action; the DOMSubtreeModified that follows a detach was
	 * not reaching the schedule.) Debounced, so per-node cost is nil. */
	if ((exc == DOM_NO_ERR) && (type == DOM_ELEMENT_NODE) &&
	    dom_node_in_document((dom_node *)node)) {
		{ extern void nsk_log(const char *); static int budget = 20;
		  if (budget > 0) { budget--; char b[160];
			char nd[48], pd[48];
			dom_node *par = NULL;

			/* WHICH node, and whose child. A removal notes the
			 * PARENT, so a note that lands on <html> -- and buys a
			 * full re-box -- is named here by its child. */
			nsk_rebox_target_desc((dom_node *) node, nd,
					      sizeof(nd));
			if (dom_node_get_parent_node((dom_node *) node,
					&par) != DOM_NO_ERR)
				par = NULL;
			nsk_rebox_target_desc(par, pd, sizeof(pd));
			if (par != NULL)
				dom_node_unref(par);
			snprintf(b, sizeof(b),
				 "REMOVED st=%d ever=%d <%s> of <%s>\n",
				 (int) content__get_status(&htmlc->base),
				 (int) htmlc->kos_ever_had_layout, nd, pd);
			nsk_log(b); } }
		/* DOMNodeRemoved fires BEFORE the detach, so the parent is
		 * still there -- and the parent is what the re-box is for:
		 * its child list is what changes. */
		{
			dom_node *parent = NULL;

			/* Unless the parent is the ROOT and the node it is
			 * losing has no box. Then nothing rendered changes,
			 * and the note would be on <html> -- which resolves
			 * to nothing (`INCDRY HTML:noparent`) and costs a
			 * full re-box: 6 of airbnb's 13 dry climbs, the
			 * removals matching the appends the note filter
			 * above now drops. */
			if (html_kos_note_is_boxless_root_child(
					(dom_node *) node)) {
				for (int k = 0; k < nconvicted; k++)
					dom_node_unref(convicted[k]);
				dom_node_unref(node);
				return;
			}

			if (dom_node_get_parent_node((dom_node *) node,
					&parent) == DOM_NO_ERR &&
					parent != NULL) {
				/* The box-unlink splice: when the style
				 * invalidation convicted at most a noteable
				 * handful and the box shape allows it,
				 * unlinking the removed subtree's box (plus
				 * re-boxing exactly the convicted) IS the
				 * whole re-box -- where noting the parent
				 * buys a reconvert of everything under it
				 * (13-14s and ~3000 selections per removal
				 * of a <body> child on Google Sheets). */
				if (html_kos_removal_splice_queue(htmlc,
						(dom_node *) node,
						removal_convicted)) {
					int k;
					dom_node_type pt;
					dom_html_element_type ptag =
						DOM_HTML_ELEMENT_TYPE__UNKNOWN;

					/* The splice is the whole answer, so the
					 * DOMSubtreeModified libdom sends the parent
					 * next must not note it as well -- that
					 * rebuilt the whole parent per removal
					 * (Monaco's .view-overlays, every keystroke,
					 * once replaceChild started announcing its
					 * removals). Same rule as an insertion. */
					if (dom_node_get_node_type(parent, &pt) ==
							DOM_NO_ERR &&
					    pt == DOM_ELEMENT_NODE)
						dom_html_element_get_tag_type(
							(dom_html_element *)
							parent, &ptag);
					if (htmlc->style_cache_attr_token == parent)
						htmlc->style_cache_attr_rebox_quiet =
						    ptag != DOM_HTML_ELEMENT_TYPE_STYLE &&
						    ptag != DOM_HTML_ELEMENT_TYPE_TEXTAREA &&
						    ptag != DOM_HTML_ELEMENT_TYPE_INPUT;
					nsk_rm_quiet_parent =
						htmlc->style_cache_attr_rebox_quiet ?
						parent : NULL;

					/* inc_note takes its own ref; ours
					 * are released by the tail below. */
					for (k = 0; k < nconvicted; k++)
						html_kos_inc_note(htmlc,
							convicted[k]);
				} else {
					nsk_inc_why = "removed";
					html_kos_schedule_reconvert_noted(
							htmlc, parent);
				}
				dom_node_unref(parent);
			} else {
				html_kos_schedule_reconvert(htmlc);
			}
		}
	}

	/* Convicted refs not consumed above: the parent-note (or no-note)
	 * paths cover them, they were only collected in case the splice
	 * needed them as individual notes. */
	for (int k = 0; k < nconvicted; k++)
		dom_node_unref(convicted[k]);

	dom_node_unref(node);
}


/* ---- deferred transitionend ---------------------------------------------
 *
 * This engine has no animator: a CSS transition takes effect instantly. The
 * one observable piece pages rely on is the `transitionend` EVENT -- they
 * flip a class to start a fade and remove or reveal things from the handler.
 *
 * Approximation: when an element's `class` or `style` attribute changes,
 * wait for the style reconvert to settle (150ms clears the re-box
 * debounce), read the element's NEW computed transition-duration -- the
 * longhand and the `transition` shorthand both feed it, collapsed to the
 * longest duration in ms -- add the longest transition-delay, and if the
 * total is positive, deliver one bubbling `transitionend` to the element
 * that many ms later.  No
 * propertyName, no per-property events: one event per triggering mutation
 * is what removal/reveal handlers actually need.  Zero duration fires
 * nothing, per spec (a 0s transition never runs).
 *
 * ---- ON, and why ---------------------------------------------------------
 * This was off, on the grounds that transitions are not wanted here and the
 * watcher arms a timer on EVERY class/style mutation (193 of them on one
 * bing.com load). What that overlooked is that `transitionend` is not
 * decoration: a component library waits on it before mounting the thing it
 * is transitioning TO. Solid's <Transition mode="out-in"> -- which is what
 * web.telegram.org/k's login is built from -- adds the exit classes, then
 * mounts the next card from the transitionend handler. With no event the
 * old card faded to nothing and the new one was never created, so the
 * password screen simply did not exist: the whole page was the wallpaper.
 *
 * The cost is bounded instead: NSK_TRANSITION_MAX_PENDING caps how many
 * watches can be in flight, so a page that rewrites a class 200 times in a
 * burst arms a handful of timers rather than 200. Each one is a 150ms
 * schedule that reads a computed style and, for the overwhelming majority
 * that declare no transition, unlinks itself.
 */
#define NSK_TRANSITION_ENABLED 1

/** Watches allowed in flight at once; beyond this a mutation is not watched. */
#define NSK_TRANSITION_MAX_PENDING 48

struct nsk_transition_pending {
	struct nsk_transition_pending *next;
	html_content *htmlc;
	dom_node *node;		/**< ref held */
	int stage;		/**< 0 = awaiting style check, 1 = timing */
};

/** How long after the mutation the fresh style is trusted to be in. */
#define NSK_TRANSITION_SETTLE_MS 150
/** Cap on the fire delay, matching no sane page transition. */
#define NSK_TRANSITION_MAX_MS 10000

static void nsk_transition_unlink(struct nsk_transition_pending *p)
{
	struct nsk_transition_pending **cur = &p->htmlc->transition_pending;

	while (*cur != NULL && *cur != p)
		cur = &(*cur)->next;
	if (*cur == p)
		*cur = p->next;

	dom_node_unref(p->node);
	free(p);
}

static void nsk_transition_fire_cb(void *pw)
{
	struct nsk_transition_pending *p = pw;

	fire_generic_dom_event(corestring_dom_transitionend, p->node,
			       true, false);
	nsk_transition_unlink(p);
}

static void nsk_transition_check_cb(void *pw)
{
	struct nsk_transition_pending *p = pw;
	const css_computed_style *style;
	const css_computed_transitions *t;
	css_fixed ms = 0, delay_ms = 0;
	int delay;
	uint32_t i;

	style = html_computed_style_for_node(p->node);
	if (style == NULL ||
	    css_computed_transition_duration(style, &ms) !=
			CSS_TRANSITION_DURATION_SET || ms <= 0) {
		nsk_transition_unlink(p);
		return;
	}

	/* transition-duration is the CSS property: how long the change takes
	 * once it has started.  transitionend comes a transition-delay later
	 * than that, so the delay is added HERE -- the parser used to fold it
	 * into the duration, which made getComputedStyle report a duration no
	 * sheet had written (`transition: opacity 3s linear 1s` read back as
	 * 4s).  The duration is one scalar for the whole list while the delay
	 * is a list, so the longest of each is as close as this can get; that
	 * is exact for the one-item declarations that actually reach here.
	 * A negative delay starts the transition part-way in and brings the
	 * end closer, never further out. */
	t = css_computed_transitions_get(style);
	if (t != NULL && t->delay_ms != NULL && t->n_delay > 0) {
		delay_ms = t->delay_ms[0];
		for (i = 1; i < t->n_delay; i++) {
			if (t->delay_ms[i] > delay_ms)
				delay_ms = t->delay_ms[i];
		}
	}
	ms += delay_ms;
	if (ms <= 0) {
		/* A delay that cancels the duration: the transition is over
		 * before it is observable, as a 0s one is. */
		nsk_transition_unlink(p);
		return;
	}

	delay = FIXTOINT(ms);
	if (delay > NSK_TRANSITION_MAX_MS)
		delay = NSK_TRANSITION_MAX_MS;

	p->stage = 1;
	guit->misc->schedule(delay, nsk_transition_fire_cb, p);
}

/** Note a class/style mutation on \a node; delivers transitionend later. */
static void nsk_transition_watch(html_content *htmlc, dom_node *node)
{
	struct nsk_transition_pending *p;
	int n = 0;

	if (NSK_TRANSITION_ENABLED == 0)
		return;

	/* One pending event per element is plenty: a fade is one mutation,
	 * and the burst-y sites (class set + style set back to back) want
	 * one event, not two. */
	for (p = htmlc->transition_pending; p != NULL; p = p->next) {
		if (p->node == node)
			return;
		if (++n >= NSK_TRANSITION_MAX_PENDING)
			return;
	}

	p = malloc(sizeof(*p));
	if (p == NULL)
		return;

	p->htmlc = htmlc;
	p->node = node;
	dom_node_ref(node);
	p->stage = 0;
	p->next = htmlc->transition_pending;
	htmlc->transition_pending = p;

	guit->misc->schedule(NSK_TRANSITION_SETTLE_MS,
			     nsk_transition_check_cb, p);
}

/* exported, documented in private.h */
void nsk_transition_abort(html_content *htmlc)
{
	while (htmlc->transition_pending != NULL) {
		struct nsk_transition_pending *p = htmlc->transition_pending;

		guit->misc->schedule(-1, nsk_transition_check_cb, p);
		guit->misc->schedule(-1, nsk_transition_fire_cb, p);
		nsk_transition_unlink(p);
	}
}


/**
 * Retire every cached CSS selection result for this document.
 *
 * The default response to a mutation: anything that adds, removes or renames
 * a node, or changes an attribute other than `style`, can change which
 * selectors match elsewhere in the tree (descendant, sibling, :nth-child,
 * :empty...), and finding out where costs more than re-selecting.
 */
void html_style_cache_flush(html_content *c)
{
	c->style_cache_generation++;
	c->style_cache_attr_token = NULL;

	/* HUNTING (youtube select cost): a flush retires EVERY cached
	 * selection in the document, so the next re-box re-selects from
	 * scratch -- 166 of the 590 sampled SELMISS lines said `generation`.
	 * DOMSubtreeModified alone fires 58339 times a load and its handler
	 * flushes whenever the target is not the attribute token. Who calls
	 * it, and how often: symbolise from= with tools/sym.py. Counted
	 * always, logged sparsely. */
	{
		extern void nsk_log(const char *);
		static unsigned n;
		static int budget = 40;

		n++;
		if (budget > 0 && (n <= 4 || (n % 200) == 0)) {
			char b[80];

			budget--;
			snprintf(b, sizeof(b), "SCFLUSH n=%u from=%p\n", n,
				 __builtin_return_address(0));
			nsk_log(b);
		}
	}
}

/**
 * Drop cached selection results for a node and all its descendants.
 *
 * Only element nodes carry entries; for everything else the drop is a
 * cheap user-data miss.
 */
/* Documented in html/dom_event.h */
/* TEMPORARY (reddit: whole-document re-boxes after a scroll). The costly
 * post-load re-boxes on r/KolibriOS begin with <HEAD> and <BODY> holding no
 * cached selection while <HTML> still holds one, so everything under them is
 * re-selected and every descendant then misses on its parent's style
 * identity. Nothing in the log says who dropped them. Name the caller of any
 * drop that starts at, or walks through, one of the two: `via` is the walker
 * (or `leaf` for a single-node drop), `from` its caller -- level 0 only, the
 * build omits frame pointers and level 1 comes back as garbage. `#` counts
 * every such drop, so a flood shows even once the lines run out. Symbolise
 * with tools/sym.py against the deployed netsurf311.elf. */
void nsk_drop_root_trace(dom_node *n, const char *via, void *from);
void nsk_drop_root_trace(dom_node *n, const char *via, void *from)
{
	static unsigned int seen;
	static int budget = 200;
	dom_node_type t;
	dom_html_element_type tt;
	extern void nsk_log(const char *);
	char b[88];

	if (n == NULL ||
	    dom_node_get_node_type(n, &t) != DOM_NO_ERR ||
	    t != DOM_ELEMENT_NODE ||
	    dom_html_element_get_tag_type((dom_html_element *) n, &tt) !=
			DOM_NO_ERR ||
	    (tt != DOM_HTML_ELEMENT_TYPE_HEAD &&
	     tt != DOM_HTML_ELEMENT_TYPE_BODY))
		return;

	seen++;
	if (budget <= 0)
		return;
	budget--;
	snprintf(b, sizeof(b), "DROPROOT #%u <%s> via=%s from=%p\n", seen,
		 tt == DOM_HTML_ELEMENT_TYPE_HEAD ? "HEAD" : "BODY", via, from);
	nsk_log(b);
}

void html_style_cache_drop_flat_tree(dom_node *n)
{
	dom_node *child;

	nsk_drop_root_trace(n, "flat", __builtin_return_address(0));
	html_style_cache_drop(n);

	child = html_shadow_first_child(n);
	while (child != NULL) {
		dom_node *next;

		html_style_cache_drop_flat_tree(child);
		next = html_shadow_next_sibling(child);
		dom_node_unref(child);
		child = next;
	}
}

void html_style_cache_drop_tree(dom_node *n)
{
	dom_node *child = NULL;

	nsk_drop_root_trace(n, "tree", __builtin_return_address(0));
	html_style_cache_drop(n);

	if (dom_node_get_first_child(n, &child) != DOM_NO_ERR)
		return;

	while (child != NULL) {
		dom_node *next = NULL;

		html_style_cache_drop_tree(child);

		if (dom_node_get_next_sibling(child, &next) != DOM_NO_ERR)
			next = NULL;
		dom_node_unref(child);
		child = next;
	}
}

/**
 * Invalidate the part of the style-cache universe a mutation on \a n can
 * actually reach: n's own subtree (descendant combinators), and -- filtered
 * per node by libcss's structure taint -- the subtrees of its following
 * siblings.
 *
 * This is the targeted replacement for html_style_cache_flush(): everything
 * outside this scope cannot change what it matches, because a selector
 * reaches a subject only through its ancestors (descendant/child
 * combinators) or its preceding siblings (+ and ~). The exception is
 * `:has()`, which looks down and is NOT handled here -- see the KNOWN GAP
 * note in html_style_cache_note_child_change_inner().
 */
/* What the structural passes below spared and convicted, for REBOXINC. */
static unsigned int nsk_inval_kept, nsk_inval_dropped;

/**
 * Drop cached selections in \a n's subtree -- but only off nodes whose own
 * match consulted tree structure (libcss's TAINT_STRUCTURE, which covers
 * off-subject consults and rides along when a style is shared). A node
 * without the taint cannot match differently after a sibling edit, whatever
 * the sheets contain, so its entry -- and its style IDENTITY, which its
 * children's cached parent_style pointers depend on -- survives.
 */
static void html_style_cache_drop_tree_structural(dom_node *n, uint32_t dep)
{
	dom_node *child = NULL;

	if (html_style_cache_has_entry(n)) {
		uint32_t t_struct = 0xffffffffu;
		bool t_pseudo;

		nscss_node_taints(n, &t_struct, &t_pseudo);
		if ((t_struct & dep) != 0) {
			html_style_cache_drop(n);
			nsk_inval_dropped++;
			if (nsk_inval_collect_n >= 0) {
				if (nsk_inval_collect_n <
						NSK_INVAL_COLLECT_MAX)
					nsk_inval_collected[
						nsk_inval_collect_n++] =
							dom_node_ref(n);
				else
					nsk_inval_collect_over = true;
			}
		} else {
			nsk_inval_kept++;
		}
	}

	if (dom_node_get_first_child(n, &child) != DOM_NO_ERR)
		return;

	while (child != NULL) {
		dom_node *next = NULL;

		html_style_cache_drop_tree_structural(child, dep);

		if (dom_node_get_next_sibling(child, &next) != DOM_NO_ERR)
			next = NULL;
		dom_node_unref(child);
		child = next;
	}
}

/** The structural drop, over every following sibling's subtree. */
static void html_style_cache_drop_following_structural(dom_node *n,
		uint32_t dep)
{
	dom_node *sib = NULL;

	if (dom_node_get_next_sibling(n, &sib) != DOM_NO_ERR)
		return;

	while (sib != NULL) {
		dom_node *next = NULL;

		html_style_cache_drop_tree_structural(sib, dep);

		if (dom_node_get_next_sibling(sib, &next) != DOM_NO_ERR)
			next = NULL;
		dom_node_unref(sib);
		sib = next;
	}
}

/**
 * As html_style_cache_invalidate_scope(), but told whether the name that
 * changed can reach a LATER SIBLING at all.
 *
 * \a sib_reach false means no selector qualifies the left operand of a + or
 * ~ with this name, so nothing outside \a n's own subtree can have changed
 * its match and the following siblings keep their cached selections. That
 * is the common case and it is the difference between invalidating a header
 * and invalidating the document: `html_style_features_sibling()` is a
 * whole-sheet answer and is true on essentially every page, so gating on it
 * made every class toggle near the top of <body> re-select everything below
 * (bbc.com's sticky nav: 2112 entries dropped, 4576 selects, per tick).
 */
static void html_style_cache_invalidate_scope_sib(html_content *c,
		dom_node *n, bool sib_reach)
{
	html_style_cache_drop_tree(n);

	if (sib_reach && html_style_features_sibling(c)) {
		/* Per-node dependence instead of the whole-sheet `_reach`
		 * answer -- and only the SIB class: nothing repositioned,
		 * so positional dependence cannot have changed. */
		html_style_cache_drop_following_structural(n,
				CSS_STRUCTURE_DEP_SIB);
	}
}

/* exported interface documented in html/dom_event.h */
void html_style_cache_invalidate_scope(html_content *c, dom_node *n)
{
	/* Callers with no name to ask about (form state, hover) stay wide. */
	html_style_cache_invalidate_scope_sib(c, n, true);
}

/* exported interface documented in html/dom_event.h */
void html_style_cache_invalidate_self(html_content *c, dom_node *n)
{
	/* The element's own selection, and the following siblings that a
	 * `+` / `~` rule reads it from -- the sibling half of the scope
	 * above, filtered per node by libcss's DEP_SIB taint -- but not its
	 * subtree. What stays cached below it is still checked against its
	 * parent's style on the next re-box, so a child that inherits
	 * something the new style changed misses there and is re-selected;
	 * only a descendant combinator reaching off this element, which the
	 * caller has ruled out, needs the subtree dropped up front. */
	html_style_cache_drop(n);

	if (html_style_features_sibling(c)) {
		html_style_cache_drop_following_structural(n,
				CSS_STRUCTURE_DEP_SIB);
	}
}

/**
 * Invalidate for a change to \a parent's child list: \a child was inserted,
 * or is about to be removed (libdom dispatches DOMNodeRemoved while the node
 * is still attached, so its siblings are reachable either way).
 *
 * What such a change can reposition is bounded: siblings after the change
 * point (positional pseudos counting from the start, and the sibling
 * combinators), siblings before it only when something counts from the end
 * (:last-*, :nth-last-*, :only-*), and the parent's own :empty -- which can
 * only flip when \a child is, or was, the only child. The child's own
 * subtree needs nothing: on insertion it has no cache yet, on removal it
 * leaves the tree.
 */
static void html_style_cache_note_child_change_inner(html_content *c,
		dom_node *parent, dom_node *child);

/* Timed because it is the one part of the insert path that is not O(1): with
 * sheets that use positional or sibling selectors it walks the parent's child
 * list and drops the following siblings' entries, once per inserted node. */
static void html_style_cache_note_child_change(html_content *c,
		dom_node *parent, dom_node *child)
{
	uint64_t t0 = nsk_prof_begin();

	html_style_cache_note_child_change_inner(c, parent, child);
	nsk_prof_end(NSK_PROF_STYLE_CACHE, t0);
}

static void html_style_cache_note_child_change_inner(html_content *c,
		dom_node *parent, dom_node *child)
{
	bool sibling = html_style_features_sibling(c);

	if (html_style_features_positional(c) || sibling) {
		/* The child itself included: a node MOVED between siblings
		 * keeps its old entry otherwise, and stays :first-child
		 * forever (Acid3 test 35). And the whole subtree, not just
		 * the entry: a subtree REPARENTED (removed then re-inserted
		 * elsewhere) sits under different ancestors now, and its
		 * descendants' matches follow the ancestors (`.dark .btn`)
		 * even when the child's own style comes back identical. For
		 * a first insertion the subtree carries no entries and the
		 * walk is over freshly parsed nodes -- cheap either way. */
		html_style_cache_drop_tree(child);

		/* The siblings are invalidated PER NODE and PER EDIT CLASS,
		 * on the dependence libcss records at selection time, not
		 * per sheet. The whole-sheet answers (`_reach`,
		 * `_positional`) said "somewhere in 1.65 MB of airbnb's CSS
		 * a positional sits off the subject", which is true of every
		 * design-system sheet -- so one React commit inside a
		 * container dropped every sibling subtree and the re-box
		 * re-selected ~2000 elements at ~4 ms each. Now:
		 *
		 * - siblings AFTER the edit are repositioned (their from-
		 *   the-start index changed): DEP_NTH; sibling combinators
		 *   look backwards across the edit: DEP_SIB; and when the
		 *   edit is at the HEAD of the list, first-ness can flip:
		 *   DEP_FIRST.
		 * - siblings BEFORE the edit keep their index, but anything
		 *   counting from the END (:last-*, :nth-last-*, :only-*)
		 *   can flip: DEP_LAST.
		 *
		 * A node with no intersecting dependence -- the whole
		 * `.atm_*` sea -- keeps its entry; libcss records the
		 * dependence for off-subject consults too
		 * (`li:first-child span`), verifies it against the rest of
		 * the chain so bloom noise cannot mass-taint (airbnb's
		 * `.x > :nth-child()` on a universal subject did), and a
		 * SHARED style inherits its candidate's bits. */
		{
			dom_node *prev = NULL;
			uint32_t care_after = CSS_STRUCTURE_DEP_NTH |
					CSS_STRUCTURE_DEP_SIB;

			/* The nearest preceding ELEMENT, not the nearest node:
			 * :first-child counts elements, so an edit with only
			 * text or comments in front of it is still at the
			 * head of what the positional pseudo-classes see.
			 * dom_node_get_previous_sibling() answered "not the
			 * head" for the text node and DEP_FIRST was left out,
			 * so the element that WAS first kept its cached
			 * :first-child match. Acid3 test 35 is exactly this:
			 * it appends a " TEST " text node to <body> before
			 * the paragraphs, then inserts one in front of the
			 * first of them ("`:first-child` still applies to
			 * element that was previously a first child"). */
			prev = html_kos_sibling_element(child, false);
			if (prev != NULL) {
				dom_node_unref(prev);
			} else {
				/* Edit at the head: first-ness can move. */
				care_after |= CSS_STRUCTURE_DEP_FIRST;
			}

			html_style_cache_drop_following_structural(child,
					care_after);
		}

		/* Preceding siblings. Their :nth-last-* indices all moved, so
		 * with such a selector anywhere in the sheets every one of
		 * them has to be visited. Without one, the only "last" that
		 * changed is the sibling that WAS last -- and only when the new
		 * child is the last, which is what every parser append is. The
		 * unconditional walk, a subtree recursion per preceding
		 * sibling per insert, was quadratic in a container's child
		 * count: 10.6 s of cnn.com's load for 28k parser inserts, in a
		 * zone the F12 dump files under "style cache invalidate". */
		if (html_style_features_positional_nth_last(c)) {
			dom_node *s = NULL;

			if (dom_node_get_first_child(parent, &s) ==
					DOM_NO_ERR) {
				while (s != NULL && s != child) {
					dom_node *next = NULL;

					html_style_cache_drop_tree_structural(
						s, CSS_STRUCTURE_DEP_LAST);

					if (dom_node_get_next_sibling(s,
							&next) != DOM_NO_ERR)
						next = NULL;
					dom_node_unref(s);
					s = next;
				}
				if (s != NULL)
					dom_node_unref(s);
			}
		} else if (html_style_features_positional_last(c)) {
			dom_node *nx = html_kos_sibling_element(child, true);

			if (nx != NULL) {
				/* Inserted before something: nothing earlier
				 * gained or lost last-ness. */
				dom_node_unref(nx);
			} else {
				dom_node *prev = html_kos_sibling_element(child,
						false);
				dom_string *cname = NULL;

				if (prev != NULL) {
					/* :last-child moved off this one. */
					html_style_cache_drop_tree_structural(
						prev, CSS_STRUCTURE_DEP_LAST);
				}
				/* :last-of-type moved off the nearest earlier
				 * sibling of the new child's name, if that is
				 * not the same node. A backward scan without
				 * recursion; it stops at the first hit. */
				if (prev != NULL &&
				    dom_node_get_node_name(child, &cname) ==
						DOM_NO_ERR && cname != NULL) {
					dom_node *s = dom_node_ref(prev);

					while (s != NULL) {
						dom_string *sname = NULL;
						dom_node *before = NULL;
						bool same = false;

						if (dom_node_get_node_name(s,
								&sname) ==
								DOM_NO_ERR &&
						    sname != NULL) {
							same = dom_string_isequal(
								sname, cname);
							dom_string_unref(sname);
						}
						if (same) {
							if (s != prev)
								html_style_cache_drop_tree_structural(
									s,
									CSS_STRUCTURE_DEP_LAST);
							dom_node_unref(s);
							break;
						}
						before = html_kos_sibling_element(
								s, false);
						dom_node_unref(s);
						s = before;
					}
					dom_string_unref(cname);
				}
				if (prev != NULL)
					dom_node_unref(prev);
			}
		}
	}

	/* KNOWN GAP, predating this pass and untouched by it: `:has()`
	 * looks DOWN, so this edit can change what an ANCESTOR matches,
	 * and nothing here reaches that direction. Dropping tainted
	 * ancestors is not the fix -- airbnb's `:root:has([...])` taints
	 * the root, and re-selecting the root replaces its style OBJECT,
	 * which the parent-style identity check then reads as "everything
	 * below changed": one commit, whole-document re-select. The right
	 * shape is a RECHECK (fresh select, compare, keep the entry -- and
	 * the identity -- when equal), throttled to once per re-box, and
	 * that is its own change. */

	/* The parent's :empty state can flip whenever a child that COUNTS
	 * towards emptiness arrives or leaves. Which children count is the
	 * whole point: Selectors says comments, processing instructions and
	 * zero-length text nodes do not, so this cannot be decided by asking
	 * whether the child is the parent's only one -- Acid3's test 38 leaves
	 * a comment sitting in the element and then appends a namespaced
	 * element beside it, and the element it appended was not the first
	 * child, so nothing was invalidated and the element went on matching
	 * :empty. Recomputing is one dropped cache entry; the test below is
	 * only there to keep a comment or an empty text node from costing
	 * even that. */
	if (html_style_features_empty(c) && nscss_node_counts_for_empty(child)) {
		/* ...but only when it actually CAN flip: with another
		 * counting child staying either way, the parent is non-empty
		 * before and after, whichever direction this edit is.
		 * Dropping regardless was not just waste -- it destroyed the
		 * baseline html_style_cache_recheck() compares against, so
		 * the removal splice's :has gate refused every removal from
		 * a busy parent ("hasparent"), and Sheets paid an 11s
		 * full-<body> reconvert for a plain <div> leaving. */
		dom_node *ch = NULL;
		bool other_counts = false;

		if (dom_node_get_first_child(parent, &ch) != DOM_NO_ERR)
			ch = NULL;
		while (ch != NULL) {
			dom_node *next = NULL;

			if (ch != child && nscss_node_counts_for_empty(ch)) {
				other_counts = true;
				dom_node_unref(ch);
				break;
			}
			if (dom_node_get_next_sibling(ch, &next) != DOM_NO_ERR)
				next = NULL;
			dom_node_unref(ch);
			ch = next;
		}

		if (other_counts == false) {
			html_style_cache_drop(parent);
			if (sibling)
				html_style_cache_drop_following_structural(
						parent,
						CSS_STRUCTURE_DEP_SIB);
		}
	}
}

/**
 * Split a class attribute value into interned tokens.
 *
 * \return number of tokens, or -1 if there are more than \a cap (caller
 *	   falls back to conservative invalidation)
 */
static int html_style_cache_class_tokens(dom_string *value,
		lwc_string **out, int cap)
{
	const char *s;
	size_t len, i = 0;
	int n = 0;

	if (value == NULL)
		return 0;

	s = dom_string_data(value);
	len = dom_string_byte_length(value);

	while (i < len) {
		size_t start;

		while (i < len && (s[i] == ' ' || s[i] == '\t' ||
				s[i] == '\n' || s[i] == '\r' || s[i] == '\f'))
			i++;
		start = i;
		while (i < len && !(s[i] == ' ' || s[i] == '\t' ||
				s[i] == '\n' || s[i] == '\r' || s[i] == '\f'))
			i++;
		if (i == start)
			continue;

		if (n == cap)
			goto overflow;

		if (lwc_intern_string(s + start, i - start,
				&out[n]) != lwc_error_ok)
			goto overflow;
		n++;
	}

	return n;

overflow:
	while (n > 0)
		lwc_string_unref(out[--n]);
	return -1;
}

/**
 * Does a class-list mutation actually change a token some selector uses?
 *
 * Only the symmetric difference matters: a referenced class that is present
 * in both the old and the new value did not change, however many times the
 * script rewrites the attribute around it.
 *
 * \a unkeyed collects (up to \a ucap, referenced) the ADDED tokens no live
 * rule keys on at all. Those are the CSS-in-JS signature: a class minted for
 * this commit whose rule is still on its way to the selection context, so
 * the caller can bring the context up to date before it selects.
 */
static bool html_style_cache_class_change_referenced(html_content *c,
		dom_string *prev, dom_string *nval, bool *reach, bool *sib,
		lwc_string **unkeyed, int *nunkeyed, int ucap)
{
#define NSK_CLASS_TOKEN_CAP 32
	lwc_string *pt[NSK_CLASS_TOKEN_CAP], *nt[NSK_CLASS_TOKEN_CAP];
	int np, nn, i, j;
	bool referenced = false;

	*reach = true;
	*sib = true;
	*nunkeyed = 0;

	np = html_style_cache_class_tokens(prev, pt, NSK_CLASS_TOKEN_CAP);
	if (np < 0)
		return true;
	*reach = false;
	*sib = false;
	nn = html_style_cache_class_tokens(nval, nt, NSK_CLASS_TOKEN_CAP);
	if (nn < 0) {
		for (i = 0; i < np; i++)
			lwc_string_unref(pt[i]);
		*reach = true;
		*sib = true;
		return true;
	}

	for (i = 0; i < nn && *nunkeyed < ucap; i++) {
		if (html_style_features_class(c, nt[i]))
			continue;
		for (j = 0; j < np; j++)
			if (pt[j] == nt[i])
				break;
		if (j == np)
			unkeyed[(*nunkeyed)++] = lwc_string_ref(nt[i]);
	}

	/* Two questions per changed class: is it referenced at all (decides
	 * whether anything is invalidated), and can it reach other elements
	 * (decides how much). One reaching class among the changed ones is
	 * enough to widen the drop, so keep scanning after `referenced`. */
	for (i = 0; i < np && !(referenced && *reach && *sib); i++) {
		if (!html_style_features_class(c, pt[i]))
			continue;
		for (j = 0; j < nn; j++)
			if (nt[j] == pt[i])
				break;
		if (j == nn) {
			referenced = true; /* referenced class removed */
			if (html_style_features_class_reach(c, pt[i]))
				*reach = true;
			if (html_style_features_class_sibling(c, pt[i]))
				*sib = true;
		}
	}
	for (i = 0; i < nn && !(referenced && *reach && *sib); i++) {
		if (!html_style_features_class(c, nt[i]))
			continue;
		for (j = 0; j < np; j++)
			if (pt[j] == nt[i])
				break;
		if (j == np) {
			referenced = true; /* referenced class added */
			if (html_style_features_class_reach(c, nt[i]))
				*reach = true;
			if (html_style_features_class_sibling(c, nt[i]))
				*sib = true;
		}
	}

	for (i = 0; i < np; i++)
		lwc_string_unref(pt[i]);
	for (i = 0; i < nn; i++)
		lwc_string_unref(nt[i]);

	return referenced;
#undef NSK_CLASS_TOKEN_CAP
}

/**
 * Account for an attribute mutation against the style cache.
 *
 * A change to an element's own `style` attribute is the one mutation narrow
 * enough to invalidate a single element: it feeds that element's inline
 * stylesheet and nothing else's matching. For every other attribute the rule
 * feature set decides: a name/value no selector mentions invalidates nothing,
 * anything referenced invalidates the element's reachable scope (subtree,
 * plus following siblings when the sheets use sibling combinators). Only
 * when even that cannot be determined does the whole cache flush.
 */
static void html_style_cache_note_attr_inner(html_content *c,
		struct dom_event *evt);

/* Same zone as the child-change walk: both are style-cache invalidation, and
 * the question is how much of the mutation cost is ours rather than libdom's. */
static void html_style_cache_note_attr(html_content *c, struct dom_event *evt)
{
	uint64_t t0 = nsk_prof_begin();

	html_style_cache_note_attr_inner(c, evt);
	nsk_prof_end(NSK_PROF_STYLE_CACHE, t0);
}

static void html_style_cache_note_attr_inner(html_content *c,
		struct dom_event *evt)
{
	dom_event_target *node = NULL;
	dom_node_type type;
	dom_string *name = NULL;
	bool trusted = false;

	/* An untrusted event is a script-made Event that merely calls itself
	 * DOMAttrModified; it must not be read as a mutation event (the cast
	 * below would run off the end of the object). Something did change to
	 * provoke it, so take the safe branch. */
	if (dom_event_get_is_trusted(evt, &trusted) != DOM_NO_ERR ||
	    trusted == false) {
		html_style_cache_flush(c);
		return;
	}

	if (dom_event_get_target(evt, &node) != DOM_NO_ERR || node == NULL) {
		html_style_cache_flush(c);
		return;
	}

	if (dom_node_get_node_type(node, &type) != DOM_NO_ERR ||
	    type != DOM_ELEMENT_NODE) {
		html_style_cache_flush(c);
		dom_node_unref(node);
		return;
	}

	if (dom_mutation_event_get_attr_name(evt, &name) != DOM_NO_ERR ||
	    name == NULL) {
		html_style_cache_flush(c);
		dom_node_unref(node);
		return;
	}

	/* An `on*` attribute written onto an element that already exists
	 * needs a listener of its own: the scan at element-creation time is
	 * long past. */
	if (c->jsthread != NULL) {
		js_handle_element_attribute(c->jsthread,
				(struct dom_element *) node, name);
	}

	if (dom_string_isequal(name, corestring_dom_style)) {
		bool applied;

		html_style_cache_drop((dom_node *) node);

		/* Try to apply it where it stands. An inline style that only
		 * repaints -- and an animated one nearly always is -- does
		 * not need the document rebuilt around it. CodeMirror blinks
		 * its caret by toggling `visibility` on one div twice a
		 * second, and a re-box apiece both cost the full rebuild and
		 * destroyed the focused textarea widget, so beautifier.io's
		 * editor could not be typed into at all. */
		applied = html_restyle_element_inplace(c, (dom_node *) node);

		/* Refused: the box keeps the style from before this write
		 * until the debounced re-box runs, so getComputedStyle() must
		 * not read the answer off it. See html_note_stale_style(). */
		if (applied == false)
			html_note_stale_style(c, (dom_node *) node);

		/* Tell the DOMSubtreeModified that libdom dispatches straight
		 * after this one that it has already been dealt with. */
		c->style_cache_attr_token = (dom_node *) node;
		c->style_cache_attr_quiet = applied;
		c->style_cache_attr_rebox_quiet = false;
		/* `applied == false` is a MEASURED refusal -- the fresh style
		 * differs in something layout consumes -- so a control may
		 * take the re-box the DOMSubtreeModified handler otherwise
		 * denies it. The other attributes (class, and the rest) do not
		 * set this: there `quiet` only means "not proven harmless",
		 * which a page toggling a class on a focused <input> trips
		 * constantly, and rebuilding the widget each time would take
		 * the caret with it. */
		c->style_cache_attr_from_attr = applied ?
				NULL : (dom_node *) node;

		/* Only a change that still owes a re-box owes it a dirty
		 * region; noting one that no re-box will consume leaves it to
		 * be picked up by an unrelated rebuild later. */
		if (applied == false) {
			html_kos_dirty_note_node(c, (dom_node *) node);
		}

		{
			extern void nsk_log(const char *);
			extern const char *nsk_inlstyle_why;
			static int budget = 120;
			/* The load-time flood spends `budget` on writes that
			 * a full conversion is about to cover anyway; keep a
			 * reserve for the ones after DONE, which are the
			 * ones that buy a re-box each -- youtube writes
			 * documentElement.style post-load and every one of
			 * those noted <html>, i.e. a full rebuild. Name the
			 * element too, for exactly that reason. */
			static int done_budget = 60;
			bool is_done = content__get_status(&c->base) ==
					CONTENT_STATUS_DONE;

			if (budget <= 0 && is_done && done_budget > 0 &&
			    applied == false) {
				done_budget--;
				budget = 1;
			}
			if (budget > 0) {
				dom_string *nn = NULL;
				char b[96];

				budget--;
				(void) dom_node_get_node_name((dom_node *) node,
							      &nn);
				snprintf(b, sizeof(b), "INLSTYLE %s %s <%.20s>\n",
					 applied ? "paint" : "rebox",
					 nsk_inlstyle_why,
					 nn != NULL ? dom_string_data(nn) : "?");
				if (nn != NULL)
					dom_string_unref(nn);
				nsk_log(b);
			}
		}
	} else {
		dom_string *prev = NULL, *nval = NULL;
		lwc_string *aname = NULL;
		bool referenced;
		/* Can this mutation change what OTHER elements match? False
		 * only when the feature set can prove it cannot; then one
		 * cache entry goes instead of the subtree. */
		bool reach = true;
		/* ...and can it change what a LATER SIBLING matches? False
		 * keeps the invalidation inside this element's subtree. */
		bool sib = true;
		/* Does the paired DOMSubtreeModified need to re-box at all? */
		bool quiet = false;
		/* A source attribute on a replaced element: the value is not
		 * style, so no cascade answer can carry it to the screen. Only
		 * box construction turns it into an object fetch. */
		bool src_like = false;

		/* MODIFICATION, as opposed to the attribute ARRIVING or
		 * LEAVING -- the class arm below needs the distinction,
		 * because bare `[class]` matches on presence alone, which no
		 * comparison of the two values can see. */
		dom_mutation_type achange = DOM_MUTATION_MODIFICATION;

		if (dom_mutation_event_get_prev_value(evt, &prev) !=
				DOM_NO_ERR)
			prev = NULL;
		if (dom_mutation_event_get_new_value(evt, &nval) != DOM_NO_ERR)
			nval = NULL;
		if (dom_mutation_event_get_attr_change(evt, &achange) !=
				DOM_NO_ERR)
			achange = DOM_MUTATION_ADDITION;	/* conservative */

		/* src/srcset/sizes on an <img> (or the <source> its <picture>
		 * owns) is the lazy-image idiom: the element is already boxed
		 * with no object, and the write is the page asking for the
		 * picture. Nothing in the cascade reads the value, so the
		 * in-place restyle below correctly answers "identical" -- and
		 * that answer used to quiet the paired DOMSubtreeModified, so
		 * no re-box ran and no fetch ever started. The attribute only
		 * reaches this arm at all because the port's own adblock sheet
		 * carries 53 `[src*="..."]` selectors, which makes `src`
		 * referenced on every page in the world.
		 *
		 * dailymotion.com's home feed (2026-09-07): its ImgLoader sets
		 * `img.src` from an IntersectionObserver callback, twelve
		 * thumbnails were written and exactly one was fetched -- the one
		 * whose card happened to be rebuilt by an unrelated re-box.
		 * <iframe> is deliberately absent: repointing one navigates the
		 * window it already has (html_iframe_src_changed), and a re-box
		 * would throw that away. */
		if (dom_string_isequal(name, corestring_dom_src) ||
		    dom_string_isequal(name, corestring_dom_srcset) ||
		    dom_string_isequal(name, corestring_dom_sizes)) {
			dom_html_element_type tt;

			if (dom_html_element_get_tag_type((dom_node *) node,
					&tt) == DOM_NO_ERR &&
			    (tt == DOM_HTML_ELEMENT_TYPE_IMG ||
			     tt == DOM_HTML_ELEMENT_TYPE_SOURCE ||
			     tt == DOM_HTML_ELEMENT_TYPE_VIDEO ||
			     tt == DOM_HTML_ELEMENT_TYPE_AUDIO ||
			     tt == DOM_HTML_ELEMENT_TYPE_EMBED)) {
				src_like = true;
			}
		}

		/* [attr...] selectors see any change to their attribute.
		 * `aname` outlives this block: the class analysis below asks
		 * one more question of it. */
		if (dom_string_intern(name, &aname) == DOM_NO_ERR) {
			referenced = html_style_features_attr(c, aname);
			reach = html_style_features_attr_reach(c, aname);
			sib = html_style_features_attr_sibling(c, aname);
		} else {
			referenced = true;
		}

		/* `class` is decided per token and per `[class...]` PATTERN,
		 * replacing the attribute-level answer above rather than adding
		 * to it.
		 *
		 * The per-token half used to be skipped entirely: `class` is an
		 * attribute name like any other, the port's own adblock sheet
		 * carries eighteen `[class*="AdSlot"]`-shaped selectors, so
		 * html_style_features_attr(c, "class") answered true on every
		 * page and reach came from `[class]`'s own position -- which is
		 * subject-only, hence always 0. A class added to an ancestor
		 * invalidated the ancestor alone and left its descendants
		 * holding stale styles. The lazy-image idiom is exactly that
		 * shape --
		 *
		 *     .hover-card__new img                 { opacity: 0 }
		 *     .hover-card__new .loaded-success img { opacity: 1 }
		 *
		 * with the loader adding `loaded-success` to the WRAPPER. On
		 * thegoodocs.com the images were fetched, decoded and laid out,
		 * and every card stayed blank at opacity 0 for the rest of the
		 * session (2026-08-30). tests/ancestorclass.html.
		 *
		 * Unioning the two answers fixed that and introduced the mirror
		 * fault: the coarse answer could no longer be brought DOWN. One
		 * `[class*=typography-eyebrow]+*` in apple.com's sheet puts the
		 * name `class` in the sibling set, so every class change in the
		 * document came out sibling-reaching -- and a sibling-reaching
		 * note climbs to the mutated element's parent. Toggling
		 * `dotnav-timed-paused` on the carousel's pagination strip
		 * re-boxed <DIV.endless-entertainment>, 396 elements at ~450 ms,
		 * once per scroll tick; adding `dotnav-trunc-1` to one dot
		 * climbed to <BODY> and re-selected 1675 elements in 3.6 s.
		 * Neither class appears in a sibling selector at all.
		 *
		 * So ask the exact question of both halves. `.name` selectors
		 * are answered per changed token as before;
		 * html_style_features_class_attr_moved() evaluates each
		 * `[class...]` selector's own pattern against the old value and
		 * the new one. A selector whose answer did not move contributes
		 * nothing -- which is the whole difference, since on any given
		 * mutation almost none of them do.
		 *
		 * The measured control: same binary, same session, two
		 * documents. apple.com reported sib=1 on 13 class mutations out
		 * of 13; tv.apple.com, whose sheets carry no `[class...]` left
		 * of a combinator, reported sib=0 on 39 out of 39. */
		if (dom_string_isequal(name, corestring_dom_class)) {
			bool creach = false, csib = false;
			bool cref;
			lwc_string *unk[8];
			int nunk = 0, k;

			cref = html_style_cache_class_change_referenced(c, prev,
					nval, &creach, &csib, unk, &nunk, 8);

			/* A class arriving that NO live rule names, on an
			 * element that is already boxed or selected: the
			 * CSS-in-JS commit shape. emotion inserts a
			 * component's rules through the CSSOM and stamps the
			 * class in the same React commit, and the restyle
			 * below would otherwise select against last tick's
			 * context and hand the element the UA defaults.
			 * speedtest.net's stage progress bar (MUI
			 * LinearProgress) lost `display:block; position:
			 * relative; overflow:hidden; height:2px` that way,
			 * its absolutely positioned bar escaped to the gauge
			 * container, and a full-height teal band swept the
			 * page for the ~2 s the sheet took to land. If a
			 * pending inline sheet names the class, complete it
			 * now and ask again -- the features were rebuilt with
			 * the context. Fresh, unboxed elements are left to the
			 * re-box their insertion already owes. */
			if (nunk > 0 && c->layout != NULL &&
			    (box_for_node((dom_node *) node) != NULL ||
			     html_style_cache_has_entry((dom_node *) node)) &&
			    html_css_complete_local_sheets(c, "class",
					    unk, nunk)) {
				for (k = 0; k < nunk; k++)
					lwc_string_unref(unk[k]);
				nunk = 0;
				cref = html_style_cache_class_change_referenced(
						c, prev, nval, &creach, &csib,
						unk, &nunk, 8);
			}
			for (k = 0; k < nunk; k++)
				lwc_string_unref(unk[k]);

			if (achange == DOM_MUTATION_MODIFICATION &&
			    prev != NULL && nval != NULL) {
				if (html_style_features_class_attr_moved(c,
						prev, nval, HTML_CLASS_ATTR_ANY))
					cref = true;
				if (html_style_features_class_attr_moved(c,
						prev, nval, HTML_CLASS_ATTR_REACH))
					creach = true;
				if (html_style_features_class_attr_moved(c,
						prev, nval,
						HTML_CLASS_ATTR_SIBLING))
					csib = true;
			} else if (aname != NULL) {
				/* The attribute ARRIVING or LEAVING. Bare
				 * `[class]` matches on presence alone, and no
				 * pattern comparison can see that, so fall back
				 * to the coarse answer for this one case. */
				if (html_style_features_attr(c, aname))
					cref = true;
				if (html_style_features_attr_reach(c, aname))
					creach = true;
				if (html_style_features_attr_sibling(c, aname))
					csib = true;
			} else {
				cref = creach = csib = true;
			}

			referenced = cref;
			reach = creach;
			sib = csib;

			if (referenced == false) {
				/* Nothing in the document matches differently:
				 * no entry to retire, no pixel to repaint, and
				 * -- `quiet`, since the unreferenced arm below
				 * only quiets data-/aria- -- no re-box for the
				 * paired SubtreeModified to schedule. */
				extern unsigned int nsk_attr_class_inert;

				nsk_attr_class_inert++;
				quiet = true;
			}
		}

		if (aname != NULL)
			lwc_string_unref(aname);

		if (!referenced) {
			if (dom_string_isequal(name,
					corestring_dom_id)) {
				lwc_string *v = NULL;

				reach = false;
				sib = false;
				/* either the id left or the id arrived --
				 * BOTH sides are asked: skipping the new id
				 * because the old one already answered
				 * "referenced" would take the old id's
				 * reach/sib for the pair, and a move onto an
				 * id that a `#new + x` rule reads from would
				 * under-invalidate. */
				if (prev != NULL && dom_string_intern(prev,
						&v) == DOM_NO_ERR) {
					if (html_style_features_id(c, v))
						referenced = true;
					if (html_style_features_id_reach(c, v))
						reach = true;
					if (html_style_features_id_sibling(c, v))
						sib = true;
					lwc_string_unref(v);
				}
				if (nval != NULL && dom_string_intern(nval,
						&v) == DOM_NO_ERR) {
					if (html_style_features_id(c, v))
						referenced = true;
					if (html_style_features_id_reach(c, v))
						reach = true;
					if (html_style_features_id_sibling(c, v))
						sib = true;
					lwc_string_unref(v);
				}
			}
		}

		/* The form-state pseudo-classes read these attributes with
		 * no [attr] selector in sight: :enabled/:disabled follow
		 * `disabled`, :checked follows `checked`/`selected` and
		 * flips off entirely when `type` stops being checkable.
		 * `open` is not a matching question at all -- it decides
		 * whether a `<details>` boxes its children (see
		 * box_in_closed_details()) -- but the re-box it needs is
		 * reached through this same invalidation, so it belongs
		 * here too. These attributes rarely change, so treating
		 * them as always-referenced costs nothing measurable. */
		if (!referenced &&
		    (dom_string_isequal(name, corestring_dom_disabled) ||
		     dom_string_isequal(name, corestring_dom_checked) ||
		     dom_string_isequal(name, corestring_dom_selected) ||
		     dom_string_isequal(name, corestring_dom_open) ||
		     dom_string_isequal(name, corestring_dom_type))) {
			referenced = true;
			/* :checked and friends appear off the subject
			 * routinely (`input:checked + label`); these
			 * attributes change rarely, so stay wide. */
			reach = true;
			sib = true;
		}

		/* The constraint attributes are read the same way, by
		 * :valid/:invalid and friends rather than by any [attr]
		 * selector, and a form that turns a field required (or
		 * relaxes a pattern) as the user fills it in is ordinary. */
		if (!referenced && html_style_features_value_state(c) &&
		    (dom_string_isequal(name, corestring_dom_required) ||
		     dom_string_isequal(name, corestring_dom_readonly) ||
		     dom_string_isequal(name, corestring_dom_pattern) ||
		     dom_string_isequal(name, corestring_dom_min) ||
		     dom_string_isequal(name, corestring_dom_max) ||
		     dom_string_isequal(name, corestring_dom_step) ||
		     dom_string_isequal(name, corestring_dom_minlength) ||
		     dom_string_isequal(name, corestring_dom_maxlength) ||
		     dom_string_isequal(name, corestring_dom_placeholder) ||
		     dom_string_isequal(name, corestring_dom_value))) {
			referenced = true;
			reach = true;
			sib = true;
		}

		/* An element that has neither a box nor a cached selection is
		 * one nothing has looked at yet -- a `<td>` the script created
		 * a moment ago and is still filling in. There is no cached
		 * style to retire and no pixel to repaint, and the INSERTION
		 * already asked for the re-box that will select it with this
		 * attribute in place, so a second request adds nothing but
		 * notes. `reach` false is what makes that sound: no other
		 * element's match can turn on this attribute either.
		 *
		 * gameLive's TableRender stamps `td.id = 'cell_x_y'` on each
		 * of 10000 fresh cells, and the port's ad-blocking sheet uses
		 * `[id=...]`, so every one of those writes counted as
		 * referenced and climbed the ancestor chain to leave a note.
		 * 10000 notes overflow the note list, which collapses them to
		 * their common ancestor -- BODY -- and that is how a re-box
		 * that had to rebuild one new table came to rebuild the
		 * document. */
		if (referenced && !reach && !sib &&
		    box_for_node((dom_node *) node) == NULL &&
		    html_style_cache_has_entry((dom_node *) node) == false) {
			extern unsigned int nsk_attr_fresh_skipped;

			nsk_attr_fresh_skipped++;
			referenced = false;
			/* Quiet, so the paired SubtreeModified does not
			 * schedule for it either, and so no dirty rect is
			 * noted for a node that occupies no pixels. */
			quiet = true;
		}

		if (referenced) {
			/* TEMPORARY (weather.com scroll): name the mutation
			 * and price it. 119 attribute changes cost 6780
			 * selects on one profile -- WHICH attribute, on what
			 * element, dropping how much is the whole question. */
			extern unsigned int nsk_style_cache_dropped;
			bool noop = false;

			nsk_style_cache_dropped = 0;

			if (reach) {
				html_style_cache_invalidate_scope_sib(c,
						(dom_node *) node, sib);
			} else if (!sib && box_for_node((dom_node *) node) !=
					NULL) {
				/* Subject-only on a boxed element: the
				 * in-place restyle below selects the element
				 * itself and answers "identical", "repaint" or
				 * "re-box" in one pass -- so the recheck's own
				 * select would be the same select run twice.
				 * That was the whole cost of a class toggle:
				 * gameLive's Game of Life recolours ~1000 cells
				 * a generation and each paid two cascades to
				 * repaint a 5x5 box. Retire the entry here (the
				 * restyle keys nothing on it), and let the
				 * restyle decide. */
				html_style_cache_drop((dom_node *) node);
			} else if (html_style_cache_recheck(c,
					(dom_node *) node)) {
				/* Subject-only AND the fresh selection is
				 * identical to the cached one: the mutation
				 * changed nothing renderable. No entry is
				 * dropped and no re-box runs -- on a page
				 * whose scroll handler stamps state
				 * attributes every tick, this is the branch
				 * that makes scrolling affordable. */
				noop = true;
			} else {
				/* Subject-only: no selector lets this name
				 * qualify anything but the element itself,
				 * so no other element's match can change.
				 * Descendants stay valid through the parent
				 * style identity check -- if the element's
				 * own computed style comes back different,
				 * their entries invalidate on their own.
				 * (recheck already retired the entry.) */
			}

			{ extern void nsk_log(const char *);
			  static int budget = 300;
			  /* Parse-time attribute sets land here too, with an
			   * empty cache and drop=0; they are noise. The
			   * interesting mutations dropped something, or were
			   * proven no-ops (worth seeing to trust the gate). */
			  if (budget > 0 &&
			      (nsk_style_cache_dropped > 0 || noop)) {
				dom_string *tag = NULL;
				/* BOTH values, at a width that does not cut a
				 * token in half. The old line printed `new` at 40
				 * and the element's CURRENT class at 60, which on
				 * apple.com's carousel truncated a 60+ character
				 * list to something that read as the same tokens
				 * plus a trailing space -- and sent a whole day
				 * after a whitespace bug the site does not have.
				 * A trace that elides the difference it exists to
				 * show is worse than no trace. */
				char b[512];

				budget--;
				dom_node_get_node_name(node, &tag);
				snprintf(b, sizeof(b),
				  "INVSCOPE <%.24s> attr=%.32s drop=%u reach=%d "
				  "sib=%d\n  prev=[%.200s]\n   new=[%.200s]\n",
				  tag ? dom_string_data(tag) : "?",
				  dom_string_data(name),
				  nsk_style_cache_dropped,
				  reach ? 1 : 0, sib ? 1 : 0,
				  prev ? dom_string_data(prev) : "(none)",
				  nval ? dom_string_data(nval) : "(none)");
				nsk_log(b);
				if (tag != NULL)
					dom_string_unref(tag);
			  } }
			/* INPUT/TEXTAREA targets take the texty special
			 * case in the SubtreeModified default action and
			 * never reach its re-box schedule, so styles were
			 * retired but nothing re-selected them.
			 *
			 * The element is KNOWN here, so the request must not
			 * veto the incremental re-box -- this un-noted call
			 * was the reason it never engaged on bbc.com at all
			 * (React stamps class/style on every commit, and one
			 * of these per cycle marked every re-box full). A
			 * subject-only change restyles the element alone; a
			 * reaching one can restyle siblings too, so its note
			 * climbs to the parent. (:has() reaching ANCESTORS is
			 * the case neither scope covers: their cached styles
			 * still recompute, but their boxes would keep the old
			 * computed values until some other re-box. Accepted
			 * until the resolution grows a :has escalation.) */
			/* A subject-only change whose selection really did
			 * move: try to apply it where the element stands,
			 * exactly as an inline `style` write is applied
			 * above. `reach` false is the proof the fast path
			 * needs -- no other element's match can have changed,
			 * so the restyle walk's own subtree is the whole
			 * affected scope, which is precisely the scope
			 * html_restyle_element_inplace() covers.
			 *
			 * This is the difference between painting a cell and
			 * rebuilding a document. gameLive's Game of Life in
			 * table mode toggles `-c-live`/`-c-dead` on cells of
			 * a 100x100 table every tick; each tick's notes
			 * overflowed the note list, collapsed to their lowest
			 * common ancestor -- BODY, since the population
			 * counter is in the other panel -- and re-boxed all
			 * 10141 elements at 1.3 s a time until the machine
			 * ran out of memory and took the taskbar and the
			 * kernel with it. The rules those classes carry are
			 * `background-color` and nothing else. */
			/* REVERTED 2026-08-28. Letting a `reach` change take the
			 * in-place subtree restyle rendered youtube's consent dialog
			 * at (viewport/2, viewport/2) -- which is where a site puts a
			 * box it has just measured as 0x0. The walk is over BOXES, so
			 * a descendant that has none is invisible to it: a reach
			 * change that turns a descendant from display:none into a
			 * rendered one has no box to classify, the walk sees nothing
			 * geometric, and reports "paint only" while the subtree it
			 * should have built is still missing. Polymer then measured
			 * the dialog before it had been boxed. `reach` therefore has
			 * to keep disqualifying the fast path until the walk can
			 * account for boxless descendants. */
			bool tried_inplace = !noop && !reach && !sib;

			if (tried_inplace &&
			    html_restyle_element_inplace(c, (dom_node *) node)) {
				noop = true;

				/* A paint-level restyle is where a focused
				 * element can silently become
				 * visibility:hidden -- exactly the write no
				 * reformat follows, so the reformat-tail
				 * focus fixup never sees it. Schedule it from
				 * here too; repeats coalesce on (cb, ctx).
				 * See html_focus_fixup_cb(). */
				if (html_get_focused_node(c) != NULL) {
					guit->misc->schedule(0,
						html_focus_fixup_cb, c);
				}
			}

			/* ...but a source attribute is not a style question,
			 * and "the computed style did not move" is not an
			 * answer to it. Take back the paint-only verdict so
			 * the scoped re-box below runs and box construction
			 * starts the fetch. */
			if (noop && src_like) {
				noop = false;
			}

			/* Still owed a re-box: until it runs -- 300 ms later,
			 * and a script that changes a class reads the result
			 * back in the same tick -- the box carries the style
			 * from BEFORE this write, so getComputedStyle() must
			 * not take the answer off it. Note the element and it
			 * re-selects instead. Same contract the inline `style`
			 * arm above uses; see html_note_stale_style().
			 *
			 * linux.org's nav is the case. XenForo hides the
			 * horizontal scrollbar of its menu strip by padding it
			 * out of view and taking the same amount back off the
			 * bottom margin: it adds `is-calculated`
			 * (`margin-bottom: -30px`), reads the margin straight
			 * back, subtracts the scrollbar height and writes the
			 * total. The read answered `0px` -- the fresh cascade
			 * was there (INLDIFF names the very rule) and the box
			 * simply had not been rebuilt around it yet -- so the
			 * strip kept 16px it owed back, and Log in / Register /
			 * Search sat a scrollbar below the menu beside them. */
			if (noop == false) {
				html_note_stale_style(c, (dom_node *) node);
			}

			/* Counted, not logged. The rate-limited ATTRSTYLE line
			 * that used to sit here spent its whole budget on the
			 * 10000 `td.id` writes of a table build and had
			 * nothing left for the per-tick class toggles that
			 * follow -- which are the ones worth knowing about.
			 * Totals go out with the F12 dump instead, where they
			 * cannot be starved. */
			{
				extern const char *nsk_inlstyle_why;
				extern unsigned int nsk_attr_reach_wide;
				extern unsigned int nsk_attr_noop_recheck;
				extern unsigned int nsk_attr_paint;
				extern unsigned int nsk_attr_rebox;
				extern unsigned int nsk_attr_rebox_nobox;
				extern unsigned int nsk_attr_rebox_diff;

				if (reach) {
					nsk_attr_reach_wide++;
				} else if (tried_inplace == false) {
					nsk_attr_noop_recheck++;
				} else if (noop) {
					nsk_attr_paint++;
				} else {
					nsk_attr_rebox++;
					if (strcmp(nsk_inlstyle_why,
							"no-box") == 0)
						nsk_attr_rebox_nobox++;
					else if (strcmp(nsk_inlstyle_why,
							"layout-diff") == 0)
						nsk_attr_rebox_diff++;
				}
			}

			/* TEMPORARY (consent.google.com hover): name the
			 * property that refused the paint path, once the
			 * page is DONE (the load-time flood is not the
			 * question). Per-content budget, same reasoning as
			 * REBOXLATE. */
			if (!noop && tried_inplace &&
			    content__get_status(&c->base) ==
					CONTENT_STATUS_DONE &&
			    c->kos_dbg_late_n < 400) {
				extern const char *nsk_hover_diff_prop;
				extern int nsk_hover_diff_pseudo;
				extern const char *nsk_inlstyle_why;
				extern void nsk_log(const char *);
				dom_string *tag = NULL;
				char b[200];

				c->kos_dbg_late_n++;
				dom_node_get_node_name(node, &tag);
				snprintf(b, sizeof(b),
					 "INLDIFF <%.24s> why=%s prop=%s "
					 "pseudo=%d new=[%.40s]\n",
					 tag ? dom_string_data(tag) : "?",
					 nsk_inlstyle_why,
					 nsk_hover_diff_prop,
					 nsk_hover_diff_pseudo,
					 nval ? dom_string_data(nval) : "");
				nsk_log(b);
				if (tag != NULL)
					dom_string_unref(tag);
			}

			if (!noop) {
				dom_node *scope = NULL;

				/* SIB, not REACH: `reach` also covers the
				 * element's own DESCENDANTS, and those are
				 * inside the subtree a note on the element
				 * itself already rebuilds. Climbing for them
				 * put youtube's `is-search`/`size` flips on a
				 * result row onto DIV#contents: 134 of the
				 * 196 notes that rebuilt all twenty rows. */
				if (sib &&
				    dom_node_get_parent_node((dom_node *) node,
						&scope) != DOM_NO_ERR)
					scope = NULL;

				if (scope == NULL && reach &&
				    html_kos_is_root_element((dom_node *) node)) {
					/* A reaching attribute change ON THE
					 * ROOT: `data-mui-color-scheme="dark"`
					 * on <html> is how speedtest.net (and
					 * every [data-theme] / html.dark
					 * scheme) switches theme. A note on
					 * <html> resolves to nothing -- the
					 * root has no parent to splice
					 * against (INCDRY HTML:noparent) --
					 * so the re-box that followed was an
					 * incremental one over whatever ELSE
					 * the commit touched, and the theme
					 * never applied unless some unrelated
					 * full rebuild happened to run. The
					 * root's descendants are the whole
					 * document: ask for the full re-box
					 * by name. */
					{ extern void nsk_log(const char *);
					  static int budget = 40;
					  if (budget > 0) { budget--;
						char b[120];
						snprintf(b, sizeof(b),
						  "ROOTATTR %.32s -> full "
						  "re-box\n",
						  dom_string_data(name));
						nsk_log(b); } }
					nsk_inc_why = "rootattr";
					html_kos_schedule_reconvert_flavour(c,
							false, false);
					/* And the selection context: a scheme
					 * declared on the root picks which
					 * theme scope defines the palette
					 * (html_css_document_scheme), and
					 * that is decided when the context is
					 * built. The rebuild's own re-box
					 * replaces the one just scheduled. */
					html_css_note_sheets_changed(c);
				} else {
					nsk_inc_why = scope != NULL
						? "attr-reach" : "attr";
					html_kos_schedule_reconvert_noted(c,
						scope != NULL ? scope
							: (dom_node *) node);
				}
				if (scope != NULL)
					dom_node_unref(scope);
			}

			quiet = noop;
		} else {
			/* Unreferenced data- / aria- state is renderable by
			 * nothing: no selector mentions it (that is what
			 * unreferenced means), it cannot be a presentational
			 * hint, and no layout consumer reads it. React
			 * stamping data-state / aria-hidden on every scroll
			 * tick is exactly this. Anything else unreferenced
			 * stays un-gated: src, value, colspan and friends
			 * are consumed well outside selection, and the
			 * re-box the paired SubtreeModified schedules is
			 * what carries their effect to the screen. */
			const char *an = dom_string_data(name);
			size_t al = dom_string_byte_length(name);

			if ((al > 5 && strncasecmp(an, "data-", 5) == 0) ||
			    (al > 5 && strncasecmp(an, "aria-", 5) == 0))
				quiet = true;
		}
		/* Either way the mutation is fully accounted for. */
		c->style_cache_attr_token = (dom_node *) node;
		c->style_cache_attr_quiet = quiet;
		c->style_cache_attr_rebox_quiet = false;

		/* Where the change lands on screen: the element's current
		 * box bounds the top of the repaint band. Quiet mutations
		 * repaint nothing and referenced ones re-select (placing
		 * themselves through kos_fresh), but the old location must
		 * be covered too -- a card that moves down leaves pixels
		 * behind at its old place. */
		if (!quiet)
			html_kos_dirty_note_node(c, (dom_node *) node);

		if (prev != NULL)
			dom_string_unref(prev);
		if (nval != NULL)
			dom_string_unref(nval);
	}

	dom_string_unref(name);
	dom_node_unref(node);
}


/**
 * callback for DOMAttrModified end type
 *
 * Feeds attributeChangedCallback. libdom hands the event the attribute name
 * and both values, which is just as well: the reaction wants the old value,
 * and by now the element only has the new one.
 */
static void
dom_default_action_DOMAttrModified_cb_inner(struct dom_event *evt, void *pw);

/* Thin timing wrapper: the callback has several early returns, so the zone
 * cannot be opened and closed inline without missing one. Same shape as
 * html_process_data() in html.c. */
static void
dom_default_action_DOMAttrModified_cb(struct dom_event *evt, void *pw)
{
	uint64_t t0 = nsk_prof_begin();

	dom_default_action_DOMAttrModified_cb_inner(evt, pw);
	nsk_prof_end(NSK_PROF_DOM_ATTRMOD, t0);
}

static void
dom_default_action_DOMAttrModified_cb_inner(struct dom_event *evt, void *pw)
{
	html_content *htmlc = pw;
	dom_event_target *node;
	dom_node_type type;
	dom_exception exc;
	dom_string *name = NULL;
	dom_string *prev = NULL;
	dom_string *nval = NULL;
	bool trusted = false;

	/* Before the scripting gate: the style cache has to stay coherent
	 * whether or not anything is listening for the reaction. */
	html_style_cache_note_attr(htmlc, evt);

	if ((htmlc->enable_scripting == false) || (htmlc->jsthread == NULL)) {
		return;
	}

	/* Only libdom's own attribute mutations may be treated as mutation
	 * events. A script can dispatch a plain Event whose type merely says
	 * "DOMAttrModified", and casting that to dom_mutation_event below
	 * would read past the end of the object. The JS binding clears
	 * is_trusted on everything it creates or dispatches, while libdom
	 * initialises events trusted, so this is the discriminator. */
	if (dom_event_get_is_trusted(evt, &trusted) != DOM_NO_ERR ||
	    trusted == false) {
		return;
	}

	exc = dom_event_get_target(evt, &node);
	if ((exc != DOM_NO_ERR) || (node == NULL)) {
		return;
	}

	exc = dom_node_get_node_type(node, &type);
	if ((exc != DOM_NO_ERR) || (type != DOM_ELEMENT_NODE)) {
		dom_node_unref(node);
		return;
	}

	exc = dom_mutation_event_get_attr_name(evt, &name);
	if ((exc == DOM_NO_ERR) && (name != NULL)) {
		dom_mutation_event_get_prev_value(evt, &prev);
		dom_mutation_event_get_new_value(evt, &nval);

		if (nsk_dom_trace > 0) {
			char b[192];

			snprintf(b, sizeof(b), "attr %s '%s' -> '%s' on",
				 dom_string_data(name),
				 prev != NULL ? dom_string_data(prev) : "",
				 nval != NULL ? dom_string_data(nval) : "");
			nsk_dom_trace_node(b, (dom_node *)node);
		}

		js_handle_attribute_changed(htmlc->jsthread,
					    (dom_element *)node,
					    name, prev, nval);

		/* A `src` written with setAttribute() on an <img> the
		 * script has NOT inserted starts no fetch of its own: box
		 * construction only walks the document, and the property
		 * setter is the only other place that fetches by hand.
		 * jQuery's .attr() comes through here instead, and a page
		 * that counts `load` events off throwaway images waits for
		 * ever (web.mit.edu's front page, revealed only once every
		 * spotlight image has loaded). */
		if (dom_string_isequal(name, corestring_dom_src)) {
			dom_html_element_type img_type;

			if (dom_html_element_get_tag_type(node, &img_type) ==
					DOM_NO_ERR &&
			    img_type == DOM_HTML_ELEMENT_TYPE_IMG) {
				extern void nsk_image_src_attr_changed(
						  dom_node *node);

				nsk_image_src_attr_changed((dom_node *) node);
			}
		}

		/* The placeholder hint lives inside the text widget, not in
		 * the box tree, so nothing downstream re-reads the attribute:
		 * without this a field keeps painting the hint it was built
		 * with for the rest of the page's life. web.mit.edu hands Vue
		 * the same string twice -- once as `:placeholder`, once as a
		 * decorative overlay span -- and clears the attribute from
		 * the component's mounted() hook; the search box read
		 * "What are you looking for?" twice, in two sizes, over each
		 * other. */
		if (dom_string_isequal(name, corestring_dom_placeholder)) {
			box_textarea_update_placeholder(htmlc,
					box_for_node((dom_node *) node),
					(dom_node *) node);
		}

		/* A class or style flip is how a page starts a transition;
		 * arrange for its transitionend (a no-op while the feature is
		 * switched off, and when the new style declares none). */
		if (dom_string_isequal(name, corestring_dom_class) ||
		    dom_string_isequal(name, corestring_dom_style)) {
			nsk_transition_watch(htmlc, (dom_node *)node);
		}

		/* A LINK that is repointed after insertion loads a new sheet.
		 * DOMNodeInserted fired back when the element was still an
		 * empty placeholder, so without this the sheet is never
		 * fetched at all -- itc.ua parks
		 * `<link id="theme-css" rel="stylesheet" href="">` in the head
		 * and sets the light or dark theme from an inline script,
		 * which left the whole site unstyled. */
		if (nsoption_bool(author_level_css) &&
		    dom_string_isequal(name, corestring_dom_href) &&
		    nval != NULL && dom_string_length(nval) > 0 &&
		    (prev == NULL || !dom_string_isequal(prev, nval))) {
			dom_html_element_type tag_type;

			exc = dom_html_element_get_tag_type(node, &tag_type);
			if (exc == DOM_NO_ERR &&
			    tag_type == DOM_HTML_ELEMENT_TYPE_LINK) {
				html_css_update_link(htmlc, (dom_node *)node);
			}
		}

		/* A LINK promoted to a stylesheet after insertion. A page can
		 * park a sheet as `rel="prefetch"` or `rel="preload"` with
		 * `as="style"` -- fetched, but not applied -- and turn it on
		 * later with `link.rel = "stylesheet"`. bing.com's autosuggest
		 * drawer is styled entirely by one of those: `<link
		 * id="as-css-link" rel="prefetch" href=".../as.css">` in the
		 * body, flipped by a deferred script. Only `href` and `media`
		 * used to reload a link, so the flip did nothing and the
		 * suggestion list drew as bare text over the wallpaper -- no
		 * white panel, no shadow, no rounded corners. */
		if (nsoption_bool(author_level_css) &&
		    dom_string_isequal(name, corestring_dom_rel) &&
		    nval != NULL &&
		    strcasestr(dom_string_data(nval), "stylesheet") != NULL &&
		    (prev == NULL ||
		     strcasestr(dom_string_data(prev), "stylesheet") == NULL)) {
			dom_html_element_type tag_type;

			exc = dom_html_element_get_tag_type(node, &tag_type);
			if (exc == DOM_NO_ERR &&
			    tag_type == DOM_HTML_ELEMENT_TYPE_LINK) {
				html_css_link_rel_changed(htmlc,
							  (dom_node *)node);
			}
		}

		/* A LINK whose media changes moves in or out of the cascade
		 * without its bytes changing at all -- the selection context
		 * re-reads the attribute, it just has to be told to look
		 * again. This is the second half of the `media="print"
		 * onload="this.media='all'"` idiom: the load itself already
		 * queues a rebuild, but a page that flips media later (a
		 * print-preview toggle, a lazily-enabled theme) gets nothing
		 * otherwise. */
		if (nsoption_bool(author_level_css) &&
		    dom_string_isequal(name, corestring_dom_media) &&
		    (prev == NULL || nval == NULL ||
		     !dom_string_isequal(prev, nval))) {
			dom_html_element_type tag_type;

			exc = dom_html_element_get_tag_type(node, &tag_type);
			if (exc == DOM_NO_ERR &&
			    (tag_type == DOM_HTML_ELEMENT_TYPE_LINK ||
			     tag_type == DOM_HTML_ELEMENT_TYPE_STYLE)) {
				html_css_note_sheets_changed(htmlc);
			}
		}

		/* An <iframe> repointed after insertion navigates the child
		 * window it already has, rather than being torn down and
		 * built again: that is what keeps its scroll position, its
		 * history and -- for a frame the page is talking to over
		 * postMessage -- the JS context on the far end of the
		 * conversation. */
		/* srcdoc too: `iframe.srcdoc = html` on an inserted frame
		 * navigates it to about:srcdoc and fires `load`, and
		 * google.com/search's BotGuard does exactly that -- here the
		 * frame stayed on about:blank and the load never came. */
		if (dom_string_isequal(name, corestring_dom_srcdoc)) {
			dom_html_element_type tag_type;

			exc = dom_html_element_get_tag_type(node, &tag_type);
			if (exc == DOM_NO_ERR &&
			    tag_type == DOM_HTML_ELEMENT_TYPE_IFRAME) {
				html_iframe_src_changed(htmlc,
							(dom_node *)node);
			}
		}
		if (dom_string_isequal(name, corestring_dom_src) ||
		    dom_string_isequal(name, corestring_dom_srcset) ||
		    dom_string_isequal(name, corestring_dom_sizes)) {
			dom_html_element_type tag_type;

			exc = dom_html_element_get_tag_type(node, &tag_type);
			if (exc == DOM_NO_ERR &&
			    tag_type == DOM_HTML_ELEMENT_TYPE_IFRAME) {
				html_iframe_src_changed(htmlc,
							(dom_node *)node);
			} else if (exc == DOM_NO_ERR &&
				   (tag_type == DOM_HTML_ELEMENT_TYPE_IMG ||
				    tag_type == DOM_HTML_ELEMENT_TYPE_SOURCE)) {
				/* Writing src/srcset/sizes restarts the image
				 * fetch, and one already in cache finishes it
				 * at once -- so the element gets another
				 * `load`. That replay is how a component that
				 * hydrates server markup collects the event it
				 * was not yet listening for.
				 *
				 * A <source> counts: a responsive image keeps
				 * its candidates there, and writing them
				 * restarts selection for the <img> its
				 * <picture> owns -- which is where svelte
				 * writes, leaving the <img> on a 1x1 gif. */
				html_object_replay_load(htmlc,
							(dom_node *)node);
			}
		}

		dom_string_unref(nval);
		dom_string_unref(prev);
		dom_string_unref(name);
	}

	dom_node_unref(node);
}


/**
 * callback for DOMNodeInserted end type
 */
static void
dom_default_action_DOMNodeInserted_cb_inner(struct dom_event *evt, void *pw);

/* See dom_default_action_DOMAttrModified_cb() for why this is split. */
static void
dom_default_action_DOMNodeInserted_cb(struct dom_event *evt, void *pw)
{
	uint64_t t0 = nsk_prof_begin();

	dom_default_action_DOMNodeInserted_cb_inner(evt, pw);
	nsk_prof_end(NSK_PROF_DOM_INSERT, t0);
}

/**
 * Give the engine a look at the elements inside an inserted subtree.
 *
 * libdom dispatches DOMNodeInserted for the node that was inserted and for
 * nothing below it, so an element that needs the engine to notice it -- a
 * <style> to compile, a <link> to fetch, an <img> to load -- was invisible
 * whenever it arrived as part of a subtree rather than on its own.
 * document.close() importing a whole parsed document is the extreme case:
 * every element in it arrives at once, and its <style> never became a
 * stylesheet.
 *
 * <script> is deliberately absent: a script that arrives inside a subtree is
 * not parser-inserted and must not run (that is what makes
 * `el.innerHTML = "<script>"` safe), and the tags handled here are all
 * idempotent, which matters because a node can be re-inserted.
 */
static void html_process_inserted_subtree(html_content *htmlc, dom_node *root)
{
	dom_node *n = NULL;

	if (dom_node_get_first_child(root, &n) != DOM_NO_ERR)
		return;

	while (n != NULL) {
		dom_node *next = NULL;
		dom_node_type type;

		if (dom_node_get_node_type(n, &type) == DOM_NO_ERR &&
				type == DOM_ELEMENT_NODE) {
			dom_html_element_type tag_type;

			if (dom_html_element_get_tag_type(n, &tag_type) !=
					DOM_NO_ERR) {
				tag_type = DOM_HTML_ELEMENT_TYPE__UNKNOWN;
			}
			if (tag_type == DOM_HTML_ELEMENT_TYPE__UNKNOWN &&
			    html_css_foreign_style_element(n)) {
				tag_type = DOM_HTML_ELEMENT_TYPE_STYLE;
			}

			switch (tag_type) {
			case DOM_HTML_ELEMENT_TYPE_BASE:
				html_process_inserted_base(htmlc, n);
				break;
			case DOM_HTML_ELEMENT_TYPE_IMG:
				html_process_inserted_img(htmlc, n);
				break;
			case DOM_HTML_ELEMENT_TYPE_LINK:
				html_process_inserted_link(htmlc, n);
				break;
			case DOM_HTML_ELEMENT_TYPE_META:
				html_process_inserted_meta(htmlc, n);
				break;
			case DOM_HTML_ELEMENT_TYPE_STYLE:
				/* Not html_css_process_style(): that one only
				 * annotates a slot the conversion already made
				 * for a parsed <style>, and an element arriving
				 * inside a subtree has none. This makes the slot
				 * and marks it modified, which is what compiles
				 * the rules it came with. */
				if (nsoption_bool(author_level_css)) {
					html_css_update_style(htmlc, n);
				}
				break;
			case DOM_HTML_ELEMENT_TYPE_TITLE:
				html_process_inserted_title(htmlc, n);
				break;
			case DOM_HTML_ELEMENT_TYPE_IFRAME:
				html_iframe_element_inserted(htmlc, n);
				break;
			default:
				break;
			}

			/* A shadow host's tree is not among its children:
			 * libdom keeps it in the root template's content
			 * fragment, which the plain walk below never enters.
			 * Cloudflare's Turnstile builds its widget as an
			 * <iframe> inside a closed shadow root on a <div> and
			 * then appends the div to <body> -- so the only
			 * insertion event the document sees is the div's, and
			 * the frame it carries got no browsing context, no
			 * fetch, and the challenge page reloaded itself
			 * forever (sourceforge.net, 2026-09-10: "Turnstile
			 * Widget seem to have hung" every 50s). Step into the
			 * fragment so the frame is reached like any other. */
			if (html_shadow_is_root_template(n)) {
				dom_node *frag =
					html_shadow_template_content(n);

				if (frag != NULL) {
					if (frag != n) {
						html_process_inserted_subtree(
							htmlc, frag);
					}
					dom_node_unref(frag);
				}
			}
		}

		/* Pre-order walk without recursion: descend, else advance,
		 * else climb until there is a sibling to advance to. */
		if (dom_node_get_first_child(n, &next) != DOM_NO_ERR)
			next = NULL;

		while (next == NULL && n != NULL) {
			dom_node *up = NULL;

			if (dom_node_get_next_sibling(n, &next) != DOM_NO_ERR)
				next = NULL;
			if (next != NULL)
				break;

			if (dom_node_get_parent_node(n, &up) != DOM_NO_ERR)
				up = NULL;
			dom_node_unref(n);
			n = (up == root) ? NULL : up;
			if (up == root)
				dom_node_unref(up);
		}

		if (n != NULL)
			dom_node_unref(n);
		n = next;
	}
}

static void
dom_default_action_DOMNodeInserted_cb_inner(struct dom_event *evt, void *pw)
{
	dom_event_target *node;
	dom_node_type type;
	dom_exception exc;
	html_content *htmlc = pw;
	uint64_t nsk_t;

	nsk_t = nsk_prof_begin();
	exc = dom_event_get_target(evt, &node);
	if ((exc != DOM_NO_ERR) || (node == NULL)) {
		/* failed to obtain the event target node */
		nsk_prof_end(NSK_PROF_INS_TARGET, nsk_t);
		return;
	}

	exc = dom_node_get_node_type(node, &type);
	if ((exc == DOM_NO_ERR) && (type == DOM_ELEMENT_NODE)) {
		/* an element node has been inserted */
		dom_html_element_type tag_type;

		exc = dom_html_element_get_tag_type(node, &tag_type);
		if (exc != DOM_NO_ERR) {
			tag_type = DOM_HTML_ELEMENT_TYPE__UNKNOWN;
		}
		if (tag_type == DOM_HTML_ELEMENT_TYPE__UNKNOWN &&
		    html_css_foreign_style_element((dom_node *) node)) {
			tag_type = DOM_HTML_ELEMENT_TYPE_STYLE;
		}
		nsk_prof_end(NSK_PROF_INS_TARGET, nsk_t);

		nsk_t = nsk_prof_begin();
		switch (tag_type) {
		case DOM_HTML_ELEMENT_TYPE_BASE: {
			uint64_t t = nsk_prof_begin();
			html_process_inserted_base(htmlc, (dom_node *)node);
			nsk_prof_end(NSK_PROF_INS_MISC, t);
			break;
		}

		case DOM_HTML_ELEMENT_TYPE_IMG: {
			uint64_t t = nsk_prof_begin();
			html_process_inserted_img(htmlc, (dom_node *)node);
			nsk_prof_end(NSK_PROF_INS_IMG, t);
			break;
		}

		case DOM_HTML_ELEMENT_TYPE_LINK: {
			uint64_t t = nsk_prof_begin();
			html_process_inserted_link(htmlc, (dom_node *)node);
			nsk_prof_end(NSK_PROF_INS_LINK, t);
			break;
		}

		case DOM_HTML_ELEMENT_TYPE_META: {
			uint64_t t = nsk_prof_begin();
			html_process_inserted_meta(htmlc, (dom_node *)node);
			nsk_prof_end(NSK_PROF_INS_MISC, t);
			break;
		}

		case DOM_HTML_ELEMENT_TYPE_STYLE:
			if (nsoption_bool(author_level_css)) {
				uint64_t t = nsk_prof_begin();

				/* A <style> the conversion knows about only wants
				 * annotating; one a script built and filled in
				 * before inserting has no slot yet, and no
				 * mutation follows to make one. */
				if (html_css_process_style(htmlc,
						(dom_node *) node) == false) {
					html_css_update_style(htmlc,
							(dom_node *) node);
				}
				nsk_prof_end(NSK_PROF_INS_STYLE, t);
			}
			break;

		case DOM_HTML_ELEMENT_TYPE_SCRIPT: {
			uint64_t t = nsk_prof_begin();
			dom_SCRIPT_showed_up(htmlc,
					     (dom_html_script_element *)node);
			nsk_prof_end(NSK_PROF_INS_SCRIPT, t);
			break;
		}

		case DOM_HTML_ELEMENT_TYPE_TITLE: {
			uint64_t t = nsk_prof_begin();
			html_process_inserted_title(htmlc, (dom_node *)node);
			nsk_prof_end(NSK_PROF_INS_MISC, t);
			break;
		}

		case DOM_HTML_ELEMENT_TYPE_IFRAME: {
			uint64_t t = nsk_prof_begin();
			html_iframe_element_inserted(htmlc, (dom_node *)node);
			nsk_prof_end(NSK_PROF_INS_MISC, t);
			break;
		}

		default:
			break;
		}

		/* An icon whose `<use href="#id">` found nothing has been
		 * waiting for exactly this: the sprite that defines the
		 * symbol, which arrives in its own fetch long after the
		 * header was boxed. */
		nsk_svg_use_symbols_arrived(htmlc, (dom_node *) node);

		/* ... and at whatever came with it. */
		html_process_inserted_subtree(htmlc, (dom_node *) node);

		nsk_prof_end(NSK_PROF_INS_TAGSW, nsk_t);

		nsk_t = nsk_prof_begin();
		/* ColibriOS: nodes inserted after load (createElement +
		 * appendChild from JS) need a re-box to become visible */
		{ extern void nsk_log(const char *); static int budget = 200;
		  static int done_budget = 60;
		  /* Same split as SUBMOD: a reserve for insertions that
		   * arrive after the page is DONE. */
		  if (budget <= 0 && done_budget > 0 &&
		      content__get_status(&htmlc->base) == CONTENT_STATUS_DONE) {
			done_budget--;
			budget = 1;
		  }
		  if (budget > 0) { char b[140]; dom_string *nn = NULL;
			budget--;
			dom_node_get_node_name(node, &nn);
			snprintf(b, sizeof(b),
			  "INSERTED tag=%d name=%.20s inconv=%d status=%d\n",
			  (int) tag_type, nn ? dom_string_data(nn) : "?",
			  htmlc->box_conversion_context != NULL,
			  (int) content__get_status(&htmlc->base));
			if (nn) dom_string_unref(nn);
			nsk_log(b); } }
		nsk_prof_end(NSK_PROF_INS_TRACE, nsk_t);

		/* An insertion into a DocumentFragment is off-tree: nothing
		 * rendered can change until the fragment itself is inserted,
		 * and THAT insertion fires its own event at the real parent.
		 * libdom dispatches DOMNodeInserted for these all the same,
		 * and Polymer stamps every template through one
		 * (importNode(template.content) builds the whole subtree in
		 * a fragment, node by node), so on youtube's search results
		 * this path ran thousands of times for nothing -- worse, the
		 * re-box it asked for named the fragment as its scope, which
		 * vetoed the incremental splice for the entire cycle. Skip
		 * both the style-cache note and the re-box; the JS hooks
		 * further down still run, since an inline handler attribute
		 * is registered from here whether or not the element is
		 * connected yet. */
		bool in_fragment = false;
		{
			dom_node *parent = NULL;
			dom_node_type ptype;

			if (dom_node_get_parent_node((dom_node *) node,
					&parent) == DOM_NO_ERR &&
					parent != NULL) {
				in_fragment = dom_node_get_node_type(parent,
						&ptype) == DOM_NO_ERR &&
					ptype == DOM_DOCUMENT_FRAGMENT_NODE;
				if (in_fragment) {
					/* ...unless it is a shadow root's
					 * content, which is rendered: the
					 * re-box is owed to the template's
					 * host. html_kos_inc_note_inner()
					 * makes that swap; a fragment note
					 * for anything else is dropped there
					 * too, so this only decides whether
					 * to ask at all. */
					dom_node *tmpl =
						html_kos_fragment_template(
								parent);

					if (tmpl != NULL) {
						nsk_inc_why = "shadow";
						html_kos_schedule_reconvert_noted(
							htmlc, parent);
						dom_node_unref(tmpl);
					}
				}
				dom_node_unref(parent);
			}
		}

		/* Decide ONCE whether this insertion can move any element
		 * other than the inserted node itself; both the style-cache
		 * block and the re-box block below turn on the answer. */
		bool ins_escalate = true;
		dom_node *ins_extra[NSK_INS_EXTRA];
		int ins_nextra = 0;

		if (!in_fragment && nsk_dom_replacing_same_tag)
			ins_escalate = false;	/* see Node.bnd replaceChild */
		else if (!in_fragment)
			ins_escalate = html_kos_insertion_moves_others(htmlc,
					(dom_node *) node, ins_extra,
					&ins_nextra);

		/* DIAGNOSTIC (apple.com 2026-09-08): a script-time insertion
		 * straight under <html>. Its box is what a script measures
		 * next (apple's fixed 100vh viewport probe), and twice now the
		 * forced flush at that read had no note for it -- while every
		 * line that would say why sat behind a per-process budget the
		 * previous sites had spent. Root-child insertions after layout
		 * are rare enough to log every one: the decision here, and
		 * what the note path does with it (INCNOTE lines below). */
		if (!in_fragment && htmlc->kos_ever_had_layout) {
			dom_node *ip = NULL;

			if (dom_node_get_parent_node((dom_node *) node, &ip) ==
					DOM_NO_ERR && ip != NULL) {
				if (html_kos_is_root_element(ip)) {
					extern void nsk_log(const char *);
					static int budget = 400;

					if (budget > 0) {
						char b[200], d[72];

						budget--;
						nsk_rebox_target_desc(
							(dom_node *) node, d,
							sizeof(d));
						snprintf(b, sizeof(b),
							 "INSROOT <%s> esc=%d "
							 "why=%s nextra=%d "
							 "pending=%d inconv=%d "
							 "incall=%d n=%d\n",
							 d, (int) ins_escalate,
							 ins_escalate ?
							 nsk_inc_esc_why : "-",
							 ins_nextra,
							 (int) htmlc->kos_reconvert_pending,
							 (int) (htmlc->box_conversion_context != NULL),
							 (int) htmlc->kos_inc_all,
							 htmlc->kos_inc_n);
						nsk_log(b);
						nsk_insroot_trace = true;
					}
				}
				dom_node_unref(ip);
			}
		}

		nsk_t = nsk_prof_begin();
		/* A new element can change what its siblings and its parent
		 * match (:empty, :nth-child, the sibling combinators) --
		 * see html_style_cache_note_child_change() for the exact
		 * bounds. */
		if (!in_fragment) {
			dom_node *parent = NULL;

			if (dom_node_get_parent_node((dom_node *) node,
					&parent) == DOM_NO_ERR &&
					parent != NULL) {
				dom_node_type pt;
				dom_html_element_type ptag =
					DOM_HTML_ELEMENT_TYPE__UNKNOWN;

				html_style_cache_note_child_change(htmlc,
						parent, (dom_node *) node);
				/* The DOMSubtreeModified that follows the
				 * insertion is dispatched at the parent. The
				 * re-box is scheduled below, on the inserted
				 * node; left unmarked, that event went on to
				 * note the PARENT as well and the precise note
				 * was for nothing (42 of the 196 notes that
				 * rebuilt youtube's DIV#contents).
				 *
				 * Except it is not redundant WHENEVER the
				 * insertion moved something other than the
				 * inserted node, and that is measured, not
				 * argued: silencing the event unconditionally
				 * costs Acid3 three tests (35, 40, 42).
				 * selectorTest builds a document by inserting
				 * elements and then reads getComputedStyle
				 * off a sibling, and what makes that read see
				 * the new tree is the re-box the parent note
				 * buys. Acid3 asks for the parent note under
				 * the rule above all by itself -- its sheet is
				 * nothing but positional selectors -- so the
				 * event is silenced only where the rule has
				 * already proven no other element moved, and
				 * the tests keep their parent note.
				 *
				 * <style>, <textarea> and <input> parents keep
				 * the event regardless: its handler does their
				 * sheet and value updates, not just a note. */
				if (dom_node_get_node_type(parent, &pt) ==
						DOM_NO_ERR &&
				    pt == DOM_ELEMENT_NODE)
					dom_html_element_get_tag_type(
						(dom_html_element *) parent,
						&ptag);

				htmlc->style_cache_attr_token = parent;
				htmlc->style_cache_attr_quiet = false;
				htmlc->style_cache_attr_rebox_quiet =
					ins_escalate == false &&
					ptag != DOM_HTML_ELEMENT_TYPE_STYLE &&
					ptag != DOM_HTML_ELEMENT_TYPE_TEXTAREA &&
					ptag != DOM_HTML_ELEMENT_TYPE_INPUT;
				dom_node_unref(parent);
			} else {
				html_style_cache_flush(htmlc);
			}
		}
		nsk_prof_end(NSK_PROF_INS_PARENT, nsk_t);

		nsk_t = nsk_prof_begin();
		/* Note the INSERTED NODE rather than its parent where that is
		 * sound. The node has no box yet, so the target walk climbs to
		 * the parent by itself and the request is the same one --
		 * except when the node was appended at the tail, which
		 * html_kos_inc_appendable() recognises and satisfies by
		 * BUILDING the node in place. A parent note can never say
		 * that, and asking for one turned twenty appends to youtube's
		 * DIV#contents into twenty-four rebuilds of the whole
		 * container.
		 *
		 * What the narrow note cannot cover is the SIBLINGS: an
		 * insertion moves everything positional (:first-child,
		 * :nth-child, :only-*) and everything a sibling combinator
		 * reaches, and a splice that builds one node re-selects only
		 * that node. The style cache knows this and drops those
		 * entries (html_style_cache_note_child_change()); the box tree
		 * has to be told separately, and the parent note is how. Acid3
		 * pays for this exactly: tests 35, 40 and 42 insert into a
		 * document and then read getComputedStyle off a sibling, and
		 * the narrow note cost all three (97 -> 94).
		 *
		 * See html_kos_insertion_moves_others() for the rule; the
		 * answer was taken above, before the style-cache block, so
		 * both can turn on it. */
		{ extern void nsk_log(const char *); static int budget = 3000;
		  char d1[72];
		  nsk_rebox_target_desc((dom_node *) node, d1, sizeof(d1));
		  if (budget > 0 && (strstr(d1, "icon") != NULL ||
				     strstr(d1, "ICON") != NULL ||
				     strstr(d1, "svg") != NULL ||
				     strstr(d1, "GUIDE") != NULL ||
				     strstr(d1, "endpoint") != NULL)) {
			budget--; char b[200];
			snprintf(b, sizeof(b), "INSNOTE <%s> frag=%d esc=%d %s%s",
				 d1, (int) in_fragment, (int) ins_escalate,
				 ins_escalate ? nsk_inc_esc_why : "-", "\n");
			nsk_log(b); } }

		if (!in_fragment) {
			dom_node *parent = NULL;

			if (ins_escalate == false) {
				int k;

				nsk_inc_why = ins_nextra > 0
						? "inserted+sibs" : "inserted";
				html_kos_schedule_reconvert_noted(htmlc,
						(dom_node *) node);
				for (k = 0; k < ins_nextra; k++)
					html_kos_schedule_reconvert_noted(
							htmlc, ins_extra[k]);
			} else if (dom_node_get_parent_node((dom_node *) node,
					&parent) == DOM_NO_ERR &&
					parent != NULL) {
				dom_node *gp = NULL;
				dom_node_type gptype = DOM_ELEMENT_NODE;
				bool esc_ok;

				/* The escalation target must be an element that
				 * is ITSELF inside an element -- i.e. neither
				 * the #document nor the root. Both are useless
				 * as re-box scopes, in different ways:
				 *
				 *   #document is not an element at all, so
				 *   html_kos_inc_note_inner() cannot read it as
				 *   a scope and answers by setting kos_inc_all
				 *   -- a veto that only a FULL rebuild resets,
				 *   and a normal load has none (the initial
				 *   conversion is not one). This is what the
				 *   root insertion escalated to: hubbub opens
				 *   every document with `INSERTED tag=56
				 *   name=HTML`, the root has no siblings, so
				 *   rule 3 fires on any page whose sheets use
				 *   `:empty` at all.
				 *
				 *   <html> IS an element and is noted happily,
				 *   and then never resolves: its box is the root
				 *   and has no parent to splice against, so the
				 *   climb runs dry (`INCDRY HTML:noparent
				 *   #document:nobox`) and buys the full rebuild
				 *   anyway. Rebuilding the <html> subtree IS
				 *   the full re-box; the only lever is keeping
				 *   notes from resolving that high. This is
				 *   where <head> and <body> escalate to, both
				 *   sibling-less when the parser inserts them.
				 *
				 * Fixing only the first left one <html> in the
				 * list and the first interaction after load
				 * still cost a full document rebuild -- on
				 * one.com 945 selections over an 11495px page,
				 * on the HOVER, before the click.
				 *
				 * None of the three escalation reasons applies
				 * to either. Neither has element siblings for
				 * the positional rules (1) or the combinators
				 * (2) to move, and the document is not styled,
				 * so it has no `:empty` to flip (3) -- which is
				 * the rule that actually fires here
				 * (`INCNOTE ... why=empty`). Nor is the request
				 * needed: these boxes come from the initial
				 * conversion, and every later insertion raises
				 * its own. Dropping note and request together
				 * is what the engine already does for a note
				 * that can only resolve into a full re-box --
				 * see nsk_inc_dropped_head.
				 *
				 * Asked of the TREE, not of
				 * dom_document_get_document_element(): this runs
				 * per escalated insertion, and a per-note DOM
				 * walk is what took bbc.com's hydration from
				 * 16s to 48s once already. */
				if (dom_node_get_parent_node(parent, &gp) !=
						DOM_NO_ERR)
					gp = NULL;
				esc_ok = (gp != NULL &&
					  dom_node_get_node_type(gp, &gptype) ==
							DOM_NO_ERR &&
					  gptype == DOM_ELEMENT_NODE);
				if (gp != NULL)
					dom_node_unref(gp);

				if (esc_ok) {
					nsk_inc_why = nsk_inc_esc_why;
					html_kos_schedule_reconvert_noted(htmlc,
							parent);
				} else if (htmlc->kos_ever_had_layout &&
					   html_kos_is_root_element(parent) &&
					   box_root_child_unrendered(
						(dom_node *) node) == false) {
					/* Too high to escalate, but the node
					 * itself is a RENDERED child of the
					 * root that a script has just put
					 * there, after the initial conversion
					 * that would otherwise have boxed it.
					 * Dropping note and request together
					 * here left it boxless until some
					 * unrelated re-box happened to rebuild
					 * the root's children -- and
					 * www.apple.com measures exactly such a
					 * node the moment it appends it: its
					 * anim system's fixed 100vh viewport
					 * probe, whose 0x0 answer ran the whole
					 * homepage's lazy-image model on
					 * windowHeight=0 (2026-09-08 log:
					 * NOBOXFORCE rebuilt only the pending
					 * <VIDEO> note, `FLUSHWHY nopend` for
					 * the read that followed, every
					 * <picture data-anim-lazy-image> left
					 * on its 1x1 gif). The narrow note is
					 * the sound one for it: a tail append
					 * under the root, which the
					 * incremental path builds in place.
					 * Parser-time <head>/<body> keep the
					 * drop: no layout yet, and the initial
					 * conversion boxes them. */
					{ extern void nsk_log(const char *);
					  static int budget = 20;
					  if (budget > 0) { budget--;
						char b[120], d[72];

						nsk_rebox_target_desc(
							(dom_node *) node, d,
							sizeof(d));
						snprintf(b, sizeof(b),
							 "INSNOTE root-child "
							 "noted <%s>\n", d);
						nsk_log(b); } }
					nsk_inc_why = "root-child";
					html_kos_schedule_reconvert_noted(htmlc,
							(dom_node *) node);
				} else {
					extern void nsk_log(const char *);
					extern int nsk_log_hot_enabled;
					static int budget = 20;

					if (budget > 0 &&
					    nsk_log_hot_enabled) { budget--;
						char b[120], d[72];

						nsk_rebox_target_desc(parent, d,
								sizeof(d));
						snprintf(b, sizeof(b),
							 "INSNOTE esc-toohigh "
							 "dropped <%s>\n", d);
						nsk_log(b); }
				}
				dom_node_unref(parent);
			} else {
				html_kos_schedule_reconvert(htmlc);
			}
		}
		while (ins_nextra > 0)
			dom_node_unref(ins_extra[--ins_nextra]);
		nsk_insroot_trace = false;
		nsk_prof_end(NSK_PROF_INS_REBOX, nsk_t);

		nsk_t = nsk_prof_begin();
		if (htmlc->enable_scripting) {
			/* ensure javascript context is available */
			if (htmlc->jsthread == NULL) {
				union content_msg_data msg_data;

				msg_data.jsthread = &htmlc->jsthread;
				content_broadcast(&htmlc->base,
						  CONTENT_MSG_GETTHREAD,
						  &msg_data);
				NSLOG(netsurf, INFO,
				      "javascript context: %p (htmlc: %p)",
				      htmlc->jsthread,
				      htmlc);
				/* This can be the first thread the document
				 * ever gets, and script may run from here on
				 * -- including a classic script's import(),
				 * which needs the module loader in place. */
				html_module_bind(htmlc);
			}
			if (htmlc->jsthread != NULL) {
				uint64_t nsk_t2 = nsk_prof_begin();

				js_handle_new_element(htmlc->jsthread,
						      (dom_element *) node);
				nsk_prof_end(NSK_PROF_INS_JS_NEW, nsk_t2);

				/* Custom elements upgrade and see
				 * connectedCallback, but only once they are
				 * really in the document. The name test comes
				 * first: dom_node_in_document() walks the
				 * ancestor chain, and asked for every element
				 * the parser inserts it was the largest zone
				 * in youtube's profile -- 9.3 s of 38 s. */
				nsk_t2 = nsk_prof_begin();
				bool may = js_element_may_react(
						htmlc->jsthread,
						(dom_element *) node);
				nsk_prof_end(NSK_PROF_INS_JS_FILT, nsk_t2);

				/* Only the kept elements are timed below, so
				 * its n is how many of the page's elements
				 * are custom -- the number that decides
				 * whether this zone is our overhead or the
				 * page's own constructors running. */
				if (may) {
					nsk_t2 = nsk_prof_begin();
					/* Flat tree, not the libdom tree: shadow
					 * content lives in a template content
					 * fragment, which is never "in document"
					 * however connected its host is. */
					if (html_shadow_connected(
							(dom_node *)node)) {
						js_handle_element_connected(
							htmlc->jsthread,
							(dom_element *) node);
					}
					nsk_prof_end(NSK_PROF_INS_JS_CONN,
						     nsk_t2);
				}
			}
		}
		nsk_prof_end(NSK_PROF_INS_JS, nsk_t);
	} else if (exc == DOM_NO_ERR) {
		nsk_prof_end(NSK_PROF_INS_TARGET, nsk_t);
		nsk_t = nsk_prof_begin();
		/* A text (or other non-element) node arriving still flips
		 * the parent's :empty and repositions nothing else that
		 * selectors can see (positional pseudos count elements
		 * only, but the bounds check is cheap and shared). Without
		 * this branch the paired DOMSubtreeModified would flush the
		 * whole cache for every created text node. */
		dom_node *parent = NULL;

		if (dom_node_get_parent_node((dom_node *) node,
				&parent) == DOM_NO_ERR && parent != NULL) {
			html_style_cache_note_child_change(htmlc, parent,
					(dom_node *) node);
			htmlc->style_cache_attr_token = parent;
			htmlc->style_cache_attr_quiet = false;
			htmlc->style_cache_attr_rebox_quiet = false;
			dom_node_unref(parent);
		}
		nsk_prof_end(NSK_PROF_INS_PARENT, nsk_t);
	} else {
		nsk_prof_end(NSK_PROF_INS_TARGET, nsk_t);
	}
	dom_node_unref(node);
}


/**
 * callback for DOMNodeInsertedIntoDocument end type
 */
static void
dom_default_action_DOMNodeInsertedIntoDocument_cb_inner(struct dom_event *evt,
							void *pw);

/* See dom_default_action_DOMAttrModified_cb() for why this is split. */
static void
dom_default_action_DOMNodeInsertedIntoDocument_cb(struct dom_event *evt,
						  void *pw)
{
	uint64_t t0 = nsk_prof_begin();

	dom_default_action_DOMNodeInsertedIntoDocument_cb_inner(evt, pw);
	nsk_prof_end(NSK_PROF_DOM_INSERTDOC, t0);
}

static void
dom_default_action_DOMNodeInsertedIntoDocument_cb_inner(struct dom_event *evt,
							void *pw)
{
	html_content *htmlc = pw;
	dom_event_target *node;
	dom_node_type type;
	dom_exception exc;

	exc = dom_event_get_target(evt, &node);
	if ((exc == DOM_NO_ERR) && (node != NULL)) {
		exc = dom_node_get_node_type(node, &type);
		if ((exc == DOM_NO_ERR) && (type == DOM_ELEMENT_NODE)) {
			/* an element node has been modified */
			dom_html_element_type tag_type;

			exc = dom_html_element_get_tag_type(node, &tag_type);
			if (exc != DOM_NO_ERR) {
				tag_type = DOM_HTML_ELEMENT_TYPE__UNKNOWN;
			}

			switch (tag_type) {
			case DOM_HTML_ELEMENT_TYPE_SCRIPT:
				dom_SCRIPT_showed_up(htmlc, (dom_html_script_element *) node);
			default:
				break;
			}

			/* connectedCallback for the DESCENDANTS of an
			 * inserted subtree. libdom dispatches this event at
			 * every one of them, so between here and the
			 * DOMNodeInserted default action (which covers the
			 * subtree's own root) each element is reached exactly
			 * once -- and the registry is spared walking the tree
			 * from JS to find them. */
			if (htmlc->enable_scripting &&
			    htmlc->jsthread != NULL &&
			    js_element_may_react(htmlc->jsthread,
						 (dom_element *) node) &&
			    html_shadow_connected((dom_node *)node)) {
				js_handle_element_connected(htmlc->jsthread,
						(dom_element *) node);
			}
		}
		dom_node_unref(node);
	}
}


/* --- ColibriOS dynamic-DOM support -------------------------------------
 * Stock NetSurf 3.11 builds the box tree once and ignores later DOM
 * mutations unless they hit <style>/<textarea>/<input>. JS that toggles
 * classes (galleries, menus) therefore has no visual effect. We re-run the
 * DOM->box conversion after mutations, debounced so a burst of mutations
 * (or the parser's own inserts during LOADING) costs one reconversion.
 * Old box generations stay in c->bctx until the page is closed. */

/* How many unclaimed-but-loaded objects to keep across re-boxes.
 *
 * An element that is `display:none` generates no box, so nothing requests
 * its object and it drops out of the object list on every re-box. Draining
 * the pool right after a re-box therefore threw away exactly the images a
 * JS gallery is about to show: revealing one restarted the fetch from
 * scratch, and with `Cache-Control: no-cache` (kolibrios.org) that means a
 * revalidation round trip during which the replaced box has no intrinsic
 * size -- the slide collapses and then jumps back open. Real browsers keep
 * the image on the element while it is hidden; retaining a bounded pool is
 * the same thing. */
#define HTML_KOS_OBJECT_POOL_MAX 24

/* Release any image objects from the previous box generation that the new
 * tree did not reuse. */
static void html_kos_drain_object_pool(html_content *c)
{
	while (c->kos_object_pool != NULL) {
		struct content_html_object *victim = c->kos_object_pool;
		c->kos_object_pool = victim->next;
		html_object_refund_active(victim);
		if (victim->content != NULL)
			hlcache_handle_release(victim->content);
		if (victim->node != NULL) {
			dom_node_unref(victim->node);
			victim->node = NULL;
		}
		if (victim->load_event_node != NULL) {
			dom_node_unref(victim->load_event_node);
			victim->load_event_node = NULL;
		}
		if (victim->url != NULL) {
			nsurl_unref(victim->url);
			victim->url = NULL;
		}
		html_object_release_interim(victim);
		html_object_forget_stale_node(victim);
		free(victim);
	}

	html_object_settle_if_idle(c);
}

/* The same, kept as separate rectangles. The band is their bounding box, and
 * Monaco's edits are a cursor, a line and the status bar far apart: the box
 * of the three was the whole editor, repainted per keystroke. Valid only with
 * the still band; `bad` once a disturbed box could not be bounded. */
#define NSK_RL_MAX 12
struct nsk_rect { int x0, y0, x1, y1; };
static html_content *nsk_rl_c;		/* dirty rects belong to */
static struct nsk_rect nsk_rl[NSK_RL_MAX];
static int nsk_rl_n;
static bool nsk_rl_bad;
static struct nsk_rect nsk_out[NSK_RL_MAX];	/* last still band */
static int nsk_out_n;			/* -1: not usable */
static bool nsk_rl_skip;		/* note the band, not a rect */

static void nsk_rect_add(struct nsk_rect *list, int *n, bool *bad,
			 int x0, int y0, int x1, int y1)
{
	int i;

	if (x1 <= x0 || y1 <= y0)
		return;
	for (i = 0; i < *n; i++) {
		struct nsk_rect *r = &list[i];

		/* Overlapping or touching: grow that one instead. */
		if (x0 <= r->x1 && x1 >= r->x0 && y0 <= r->y1 && y1 >= r->y0) {
			if (x0 < r->x0) r->x0 = x0;
			if (y0 < r->y0) r->y0 = y0;
			if (x1 > r->x1) r->x1 = x1;
			if (y1 > r->y1) r->y1 = y1;
			return;
		}
	}
	if (*n >= NSK_RL_MAX) {
		*bad = true;
		return;
	}
	list[*n].x0 = x0;
	list[*n].y0 = y0;
	list[*n].x1 = x1;
	list[*n].y1 = y1;
	(*n)++;
}

/* The deferred repaint's horizontal extent (kos_redraw_band_y/h is the
 * vertical one); x1 < 0 means the full width. */
static html_content *nsk_def_x_c;
static int nsk_def_x0, nsk_def_x1 = -1;
/* ...and as rectangles, while every flush folded in was a still band. */
static struct nsk_rect nsk_def_rl[NSK_RL_MAX];
static int nsk_def_rl_n = -1;

static void nsk_def_rl_fold(void)
{
	bool bad = false;
	int i;

	if (nsk_def_rl_n < 0 || nsk_out_n < 0) {
		nsk_def_rl_n = -1;
		return;
	}
	for (i = 0; i < nsk_out_n; i++)
		nsk_rect_add(nsk_def_rl, &nsk_def_rl_n, &bad,
			     nsk_out[i].x0, nsk_out[i].y0,
			     nsk_out[i].x1, nsk_out[i].y1);
	if (bad)
		nsk_def_rl_n = -1;
}

static void nsk_broadcast_rects(html_content *c, const struct nsk_rect *rl,
				int n)
{
	union content_msg_data data;
	int i;

	for (i = 0; i < n; i++) {
		data.redraw.x = rl[i].x0 < 0 ? 0 : rl[i].x0;
		data.redraw.y = rl[i].y0 < 0 ? 0 : rl[i].y0;
		data.redraw.width = rl[i].x1 - data.redraw.x;
		data.redraw.height = rl[i].y1 - data.redraw.y;
		if (data.redraw.width > 0 && data.redraw.height > 0)
			content_broadcast(&c->base, CONTENT_MSG_REDRAW, &data);
	}
}

/* Issue the repaint a script-driven re-box put off. Runs from the scheduler,
 * so by definition the script has finished. */
static void html_kos_deferred_redraw_cb(void *p)
{
	html_content *c = p;
	union content_msg_data data;

	c->kos_redraw_deferred = false;

	if (c->aborted || c->layout == NULL)
		return;

	if (c->kos_redraw_band_h > 0 && nsk_def_x_c == c && nsk_def_x1 >= 0 &&
	    nsk_def_rl_n >= 0) {
		nsk_def_x_c = NULL;
		c->kos_redraw_band_y = 0;
		c->kos_redraw_band_h = 0;
		nsk_broadcast_rects(c, nsk_def_rl, nsk_def_rl_n);
		return;
	}

	data.redraw.x = 0;
	data.redraw.width = c->base.width;
	if (c->kos_redraw_band_h > 0 && nsk_def_x_c == c && nsk_def_x1 >= 0) {
		data.redraw.x = nsk_def_x0;
		data.redraw.width = nsk_def_x1 - nsk_def_x0;
	}
	if (nsk_def_x_c == c)
		nsk_def_x_c = NULL;
	if (c->kos_redraw_band_h > 0) {
		data.redraw.y = c->kos_redraw_band_y;
		data.redraw.height = c->kos_redraw_band_h;
	} else {
		data.redraw.y = 0;
		data.redraw.height = c->base.height;
	}
	c->kos_redraw_band_y = 0;
	c->kos_redraw_band_h = 0;
	content_broadcast(&c->base, CONTENT_MSG_REDRAW, &data);
}

/**
 * The vertical band this re-box can have disturbed, in document coords.
 *
 * The top edge is the lowest of: what mutations reported while the OLD box
 * tree still existed (kos_dirty_min_y -- a removed card's former place, an
 * edited text's paragraph), and where the freshly-selected elements' boxes
 * landed after the reformat. Everything BELOW the topmost change may have
 * shifted, so the band always runs to the taller of the old and new document
 * heights; everything above it provably kept its pixels.
 *
 * \param oldh  document height before the reformat
 * \param y0    band top out
 * \param h     band height out
 * \return false if the band cannot be bounded (repaint everything)
 */
/* Did the reformat after an incremental re-box move anything OUTSIDE the
 * rebuilt subtrees? html_kos_redraw_band() assumes everything below the
 * topmost change may have shifted and repaints to the bottom of the page --
 * websdr.org's S-meter bar (a fixed-height block whose width a script sets
 * ~5 times a second) repainted 1007x430 px, ~90 ms in the guest, per write.
 * So: record every box outside the targets before the reformat and compare
 * after, in the same pre-order. Same boxes in the same places with the same
 * sizes means only the targets' own pixels changed. Any box-tree change
 * outside (an unlink, a fresh box) shows as a pointer mismatch and keeps the
 * old answer. */
#define NSK_GEO_MAX 50000
static bool html_kos_inc_safe_box(const struct box *b);
struct nsk_geo {
	const struct box *b;
	const char *text;	/* a CLONE: its text, see nsk_geo_walk() */
	size_t length;
	int x, y, w, h;
};
static struct nsk_geo *nsk_geo_tab;
static int nsk_geo_n, nsk_geo_cap;
static html_content *nsk_geo_still;	/* proven still, for this content */
/* The horizontal half of kos_dirty_min_y/max_y, kept here rather than in
 * html_content (private.h has no header dependencies in the build): the
 * old extents of the boxes mutations disturbed, for the band above. x0 is
 * INT_MIN once a box could not be bounded (an inline split over lines). */
static html_content *nsk_dirty_x_c;
static int nsk_dirty_x0 = INT_MAX, nsk_dirty_x1 = INT_MIN;
/* The band html_kos_redraw_band_still() chose, horizontally. */
static int nsk_band_x0, nsk_band_x1;
static bool nsk_band_still;	/* the last band came from that path */


static const struct box *nsk_geo_next(const struct box *b, bool descend)
{
	if (descend && b->children != NULL)
		return b->children;
	while (b != NULL) {
		if (b->next != NULL)
			return b->next;
		b = b->parent;
	}
	return NULL;
}

/* 1: a rebuilt target (skip its subtree), 0: not one, -1: give up. */
static int nsk_geo_target(html_content *c, const struct box *b)
{
	int i;

	if (b->node == NULL)
		return 0;
	for (i = 0; i < c->kos_inc_recent_n; i++) {
		if (c->kos_inc_recent[i] == b->node)
			return html_kos_inc_safe_box(b) ? 1 : -1;
	}
	return 0;
}

/* Walk the boxes outside the targets; record them, or compare against the
 * record. False: give up (no record) or something moved. */
static bool nsk_geo_walk(html_content *c, bool record)
{
	const struct box *b = c->layout;
	int n = 0;

	while (b != NULL) {
		int t = nsk_geo_target(c, b);

		if (t < 0)
			return false;
		if (t > 0) {
			b = nsk_geo_next(b, false);
			continue;
		}
		if (n >= NSK_GEO_MAX)
			return false;
		if (record) {
			if (n >= nsk_geo_cap) {
				int cap = nsk_geo_cap == 0 ? 4096 :
						nsk_geo_cap * 2;
				struct nsk_geo *t2;

				t2 = realloc(nsk_geo_tab, cap * sizeof(*t2));
				if (t2 == NULL)
					return false;
				nsk_geo_tab = t2;
				nsk_geo_cap = cap;
			}
			nsk_geo_tab[n].b = b;
			nsk_geo_tab[n].text = (b->flags & CLONE) ? b->text : NULL;
			nsk_geo_tab[n].length = b->length;
			nsk_geo_tab[n].x = b->x;
			nsk_geo_tab[n].y = b->y;
			nsk_geo_tab[n].w = b->width;
			nsk_geo_tab[n].h = b->height;
		} else {
			/* Layout re-splits wrapped text on every reflow: the tail
			 * of a line is a fresh CLONE each time (bandcamp's player,
			 * above a wrapped paragraph, repainted to the bottom on
			 * every progress tick). Same text, same place = still. */
			bool same = n < nsk_geo_n && (nsk_geo_tab[n].b == b ||
				(nsk_geo_tab[n].text != NULL &&
				 (b->flags & CLONE) &&
				 nsk_geo_tab[n].text == b->text &&
				 nsk_geo_tab[n].length == b->length));

			if (same == false ||
			    nsk_geo_tab[n].x != b->x ||
			    nsk_geo_tab[n].y != b->y ||
			    nsk_geo_tab[n].w != b->width ||
			    nsk_geo_tab[n].h != b->height)
				return false;
		}
		n++;
		b = nsk_geo_next(b, true);
	}
	if (record)
		nsk_geo_n = n;
	return record || n == nsk_geo_n;
}

/* The band when nothing outside the targets moved: the old extents the
 * mutations reported, and the targets' and fresh boxes' new ones. */
static bool html_kos_redraw_band_still(html_content *c, int *y0, int *h)
{
	int top = c->kos_dirty_min_y;
	int bottom = c->kos_dirty_max_y;
	int left = INT_MAX, right = INT_MIN;
	int i, pass;

	bool out_bad = false;

	nsk_out_n = 0;
	if (top != INT_MAX) {
		/* The mutation-time boxes, kept apart. */
		if (nsk_rl_c != c || nsk_rl_bad) {
			out_bad = true;
		} else {
			for (i = 0; i < nsk_rl_n; i++)
				nsk_rect_add(nsk_out, &nsk_out_n, &out_bad,
					nsk_rl[i].x0 - 8, nsk_rl[i].y0 - 8,
					nsk_rl[i].x1 + 8, nsk_rl[i].y1 + 8);
		}
	}

	if (nsk_dirty_x_c == c) {
		left = nsk_dirty_x0;
		right = nsk_dirty_x1;
	} else if (top != INT_MAX) {
		left = INT_MIN;		/* a y extent with no x: full width */
	}

	for (pass = 0; pass < 2; pass++) {
		int n = pass == 0 ? c->kos_fresh_n : c->kos_inc_recent_n;

		for (i = 0; i < n; i++) {
			struct box *box = box_for_node(pass == 0 ?
					c->kos_fresh[i] : c->kos_inc_recent[i]);
			int bx = 0, by = 0, deep;

			if (box == NULL)
				continue;
			if (box_coords_safe(box, &bx, &by) == false)
				return false;
			deep = by + (box->descendant_y1 > box->height ?
					box->descendant_y1 : box->height);
			if (deep > bottom)
				bottom = deep;
			if (left != INT_MIN) {
				int l = bx + (box->descendant_x0 < 0 ?
						box->descendant_x0 : 0);
				int r = bx + (box->descendant_x1 > box->width ?
						box->descendant_x1 : box->width);

				if (left == INT_MAX || l < left)
					left = l;
				if (right == INT_MIN || r > right)
					right = r;
			}
			{
				int l = bx + (box->descendant_x0 < 0 ?
						box->descendant_x0 : 0);
				int r = bx + (box->descendant_x1 > box->width ?
						box->descendant_x1 : box->width);
				int t = by + (box->descendant_y0 < 0 ?
						box->descendant_y0 : 0);

				nsk_rect_add(nsk_out, &nsk_out_n, &out_bad,
					     l - 8, t - 8, r + 8, deep + 8);
			}
			if (box->descendant_y0 < 0)
				by += box->descendant_y0;
			if (by < top)
				top = by;
		}
	}
	if (out_bad || left == INT_MIN)
		nsk_out_n = -1;
	if (top == INT_MAX || bottom == INT_MIN) {
		nsk_out_n = -1;
		return false;
	}
	/* A border, outline or shadow can sit just outside the box. */
	top -= 8;
	bottom += 8;
	if (top < 0)
		top = 0;
	*y0 = top;
	*h = bottom - top;
	if (left == INT_MIN || left == INT_MAX || right <= left) {
		nsk_band_x0 = 0;
		nsk_band_x1 = c->base.width;
	} else {
		nsk_band_x0 = left - 8 < 0 ? 0 : left - 8;
		nsk_band_x1 = right + 8;
	}
	return true;
}

static bool html_kos_redraw_band(html_content *c, int oldh, int *y0, int *h)
{
	int top = c->kos_dirty_min_y;
	int bottom = c->base.height > oldh ? c->base.height : oldh;
	int i;

	nsk_band_still = false;
	nsk_out_n = -1;
	if (c->kos_dirty_all)
		return false;

	if (nsk_geo_still == c && c->base.height == oldh &&
	    html_kos_redraw_band_still(c, y0, h)) {
		nsk_band_still = true;
		return true;
	}

	if (c->kos_dirty_max_y > bottom)
		bottom = c->kos_dirty_max_y;

	for (i = 0; i < c->kos_fresh_n; i++) {
		struct box *box = box_for_node(c->kos_fresh[i]);
		int bx = 0, by = 0;
		int deep;

		if (box == NULL)
			continue;	/* display:none: no pixels */

		if (box_coords_safe(box, &bx, &by) == false) {
			return false;	/* mid-re-box: no band, full repaint */
		}

		/* How far down this box's subtree reaches. `bottom` above is
		 * the DOCUMENT's height, which says nothing about a box out
		 * of the flow: YouTube's consent dialog is 605px of content
		 * over a 99px document, so the band that appeared when its
		 * language list was built stopped at y=99 and the list was
		 * painted two rows deep. */
		deep = by + (box->descendant_y1 > 0 ? box->descendant_y1 : 0);
		if (deep > bottom)
			bottom = deep;

		/* Descendants can overflow above the box itself. */
		if (box->descendant_y0 < 0)
			by += box->descendant_y0;
		if (by < top)
			top = by;
	}

	if (top == INT_MAX || top < 0)
		return false;

	if (bottom <= top)
		bottom = top + 1;

	*y0 = top;
	*h = bottom - top;
	return true;
}

/** Release the fresh-node list and reset the band accumulators. */
static void html_kos_dirty_reset(html_content *c)
{
	int i;

	for (i = 0; i < c->kos_fresh_n; i++)
		dom_node_unref(c->kos_fresh[i]);
	c->kos_fresh_n = 0;
	c->kos_dirty_min_y = INT_MAX;
	c->kos_dirty_max_y = INT_MIN;
	c->kos_dirty_all = false;
	if (nsk_dirty_x_c == c)
		nsk_dirty_x_c = NULL;
	if (nsk_rl_c == c)
		nsk_rl_c = NULL;
}

/** Note the box a mutation is about to disturb, while it still has one. */
static void html_kos_dirty_note_box(html_content *c, struct box *box)
{
	int bx = 0, by = 0;

	if (c->kos_dirty_all || box == NULL)
		return;

	if (box_coords_safe(box, &bx, &by) == false) {
		c->kos_dirty_all = true;	/* cannot narrow: repaint all */
		return;
	}

	/* The bottom edge matters as much as the top: a box that is about to
	 * shrink or be taken away has to be repainted over its OLD extent,
	 * and if it hangs below the document (an overlay) nothing else in the
	 * band knows how far down it went. */
	{
		int deep = by + (box->descendant_y1 > 0 ?
				box->descendant_y1 : 0);

		if (deep > c->kos_dirty_max_y)
			c->kos_dirty_max_y = deep;
	}

	if (nsk_dirty_x_c != c) {
		nsk_dirty_x_c = c;
		nsk_dirty_x0 = INT_MAX;
		nsk_dirty_x1 = INT_MIN;
	}
	if (nsk_dirty_x0 != INT_MIN) {
		if (box->type == BOX_INLINE && box->inline_end != NULL &&
		    box->parent != NULL) {
			/* An inline is its run of siblings up to its
			 * inline_end, possibly over several lines: take
			 * the union of their rectangles. */
			const struct box *b = box;
			int px = 0, py = 0, k = 0;

			if (box_coords_safe(box->parent, &px, &py) == false)
				b = NULL;
			for (; b != NULL && k < 400; b = b->next, k++) {
				if (px + b->x < nsk_dirty_x0)
					nsk_dirty_x0 = px + b->x;
				if (px + b->x + b->width > nsk_dirty_x1)
					nsk_dirty_x1 = px + b->x + b->width;
				if (b == box->inline_end)
					break;
			}
			if (b == NULL || k >= 400)
				nsk_dirty_x0 = INT_MIN;
		} else if (box->type == BOX_INLINE ||
			   box->type == BOX_INLINE_END) {
			nsk_dirty_x0 = INT_MIN;
		} else {
			int l = bx + (box->descendant_x0 < 0 ?
					box->descendant_x0 : 0);
			int r = bx + (box->descendant_x1 > box->width ?
					box->descendant_x1 : box->width);

			if (l < nsk_dirty_x0)
				nsk_dirty_x0 = l;
			if (r > nsk_dirty_x1)
				nsk_dirty_x1 = r;
		}
	}

	if (box->descendant_y0 < 0)
		by += box->descendant_y0;
	if (by < c->kos_dirty_min_y)
		c->kos_dirty_min_y = by;

	/* This box alone, for the rectangle list. */
	if (nsk_rl_c != c) {
		nsk_rl_c = c;
		nsk_rl_n = 0;
		nsk_rl_bad = false;
	}
	if (nsk_rl_skip)
		return;
	/* An inline is lines inside its block: the block's rect covers it
	 * (Monaco re-renders a view-line by swapping its <span>s). */
	while ((box->type == BOX_INLINE || box->type == BOX_INLINE_END ||
		box->type == BOX_TEXT || box->type == BOX_INLINE_CONTAINER) &&
	       box->parent != NULL)
		box = box->parent;
	if (box->type == BOX_INLINE || box->type == BOX_INLINE_END) {
		nsk_rl_bad = true;
	} else {
		int bx2 = 0, by2 = 0;

		if (box_coords_safe(box, &bx2, &by2) == false) {
			nsk_rl_bad = true;
		} else {
			nsk_rect_add(nsk_rl, &nsk_rl_n, &nsk_rl_bad,
				bx2 + (box->descendant_x0 < 0 ?
					box->descendant_x0 : 0),
				by2 + (box->descendant_y0 < 0 ?
					box->descendant_y0 : 0),
				bx2 + (box->descendant_x1 > box->width ?
					box->descendant_x1 : box->width),
				by2 + (box->descendant_y1 > box->height ?
					box->descendant_y1 : box->height));
		}
	}
}

static void html_kos_dirty_note_node(html_content *c, dom_node *n)
{
	struct box *box;

	if (c->kos_dirty_all)
		return;

	box = box_for_node(n);
	if (box == NULL) {
		/* No box: either invisible (nothing to repaint) or the node
		 * was never converted. The first is free; for safety against
		 * the second, only trust NULL when a layout exists. */
		if (c->layout == NULL)
			c->kos_dirty_all = true;
		return;
	}

	html_kos_dirty_note_box(c, box);
}

static void html_kos_reconvert_done(html_content *c, bool success)
{
	union content_msg_data data;

	c->box_conversion_context = NULL;
	c->kos_in_reconvert = false;

	/* The boxes carry the cascade again, whatever the outcome: a failed
	 * rebuild leaves nothing for a per-element re-selection to be right
	 * about either. */
	html_clear_stale_styles(c);

	nsk_dom_trace_always("rebox done", success ? "ok" : "failed");

	/* Keep the objects the rebuilt tree did not claim back, so a hidden
	 * element that is shown later re-attaches instantly instead of
	 * re-fetching. Only fully loaded ones are worth keeping; anything
	 * still in flight or errored is released now. The pool is bounded,
	 * oldest first, so a page churning through images cannot grow it
	 * without limit. */
	{
		struct content_html_object **pp = &c->kos_object_pool;
		int kept = 0;

		while (*pp != NULL) {
			struct content_html_object *o = *pp;

			if (o->content != NULL && o->box == NULL &&
			    kept < HTML_KOS_OBJECT_POOL_MAX &&
			    content_get_status(o->content) ==
			    CONTENT_STATUS_DONE) {
				kept++;
				pp = &o->next;
				continue;
			}

			/* Still owes its DONE: keep it until the callback
			 * has run, so the fetch accounting stays straight.
			 * Note this asks the OBJECT, not the content -- with
			 * several handles onto one already-loaded content
			 * (four <img> sharing a data: URL) the content reads
			 * DONE while this handle's own event is still queued
			 * in llcache. Testing the content dropped exactly
			 * that object, and `active` never reached zero. */
			if (o->content != NULL && o->box == NULL &&
			    o->active_counted) {
				pp = &o->next;
				continue;
			}

			*pp = o->next;

			/* An object must live in exactly one of the two
			 * lists, and freeing one that is still on
			 * object_list leaves every later walk of that list
			 * reading freed memory -- which is how nba.com died,
			 * with o->content coming back as the text of an
			 * `etag` header that had taken the block over
			 * (2026-08-27). Unlink defensively rather than trust
			 * the invariant. */
			{
				struct content_html_object **lp =
						&c->object_list;

				while (*lp != NULL) {
					if (*lp == o) {
						*lp = o->next;
						if (c->num_objects > 0)
							c->num_objects--;
						nsk_dom_trace_always("rebox",
							"pooled object was "
							"still on object_list");
						break;
					}
					lp = &(*lp)->next;
				}
			}

			html_object_refund_active(o);
			if (o->content != NULL)
				hlcache_handle_release(o->content);
			if (o->url != NULL) {
				nsurl_unref(o->url);
				o->url = NULL;
			}
			html_object_release_interim(o);
			html_object_forget_stale_node(o);
			free(o);
		}
	}

	/* TEMPORARY (flexmaxh throbber): the page stays READY forever because
	 * base.active never returns to zero. Name the object that owes the
	 * decrement, and say whether it is boxed or parked in the pool. */
	if (c->base.active > 0) {
		extern void nsk_log(const char *);
		extern int nsk_log_enabled;
		/* The budget used to be one global counter, which the top
		 * document burned through long before a late iframe ever got
		 * stuck -- so the frame that actually owed the completion was
		 * the one document this never described. soundcloud.com's
		 * sign-in (2026-08-28): the front page spent all 40 lines, and
		 * the web-auth iframe that held the throbber open said
		 * nothing. One budget per content, over a small ring of them,
		 * with a global ceiling so a frameset cannot flood the log. */
		static struct { void *c; int budget; } budgets[8];
		static int budget_next, budget_total = 200;
		int *bp = NULL, bi;
		struct content_html_object *o;
		char b[190];

		for (bi = 0; bi < 8; bi++) {
			if (budgets[bi].c == (void *) c) {
				bp = &budgets[bi].budget;
				break;
			}
		}
		if (bp == NULL) {
			bi = budget_next++ & 7;
			budgets[bi].c = (void *) c;
			budgets[bi].budget = 40;
			bp = &budgets[bi].budget;
		}
		if (budget_total <= 0)
			*bp = 0;

		/* STUCK_ST() below dereferences every object's handle, and
		 * nsk_log() is a no-op with logging off -- so in screenshot
		 * mode (the autotest) this walk paid the risk for output
		 * nobody would ever read. */
		if (*bp > 0 && nsk_log_enabled) {
			(*bp)--;
			budget_total--;
			snprintf(b, sizeof(b),
			  "STUCK c=%p active=%d status=%d objects=%d\n",
			  (void *) c,
			  (int) c->base.active, (int) c->base.status,
			  (int) c->num_objects);
			nsk_log(b);
			/* st is content_get_status(), which answers
			 * CONTENT_STATUS_ERROR for a handle that has no
			 * content bound yet -- i.e. for a fetch still in
			 * flight, which is the ordinary case here and reads
			 * exactly like a failure. Report that separately
			 * (st=-2) so a genuinely errored object stands out. */
#define STUCK_ST(o) ((o)->content == NULL ? -1 :			\
		     (hlcache_handle_get_content((o)->content) == NULL ?	\
		      -2 : (int) content_get_status((o)->content)))
			/* Only the objects that still hold a +1: the ones
			 * with cnt=0 have nothing to do with the debt, and
			 * printing them was 53 % of 144 548 STUCK lines in
			 * the 2026-09-06 sweep (7.5 MB, written synchronously
			 * into FAT16 mid-load). Their number is kept, and so
			 * is the part of `active` that NO object accounts
			 * for -- united.com sat at active=296 with two
			 * objects, and this dump could not say so. */
			{
			int skipped = 0, held = 0;

			for (o = c->object_list; o != NULL; o = o->next) {
				if (o->active_counted == 0) {
					skipped++;
					continue;
				}
				held += o->active_counted;
				snprintf(b, sizeof(b),
				  "STUCK  list o=%p box=%p hl=%p st=%d cnt=%d\n",
				  (void *) o, (void *) o->box,
				  (void *) o->content,
				  STUCK_ST(o),
				  (int) o->active_counted);
				nsk_log(b);
			}
			for (o = c->kos_object_pool; o != NULL; o = o->next) {
				if (o->active_counted == 0) {
					skipped++;
					continue;
				}
				held += o->active_counted;
				snprintf(b, sizeof(b),
				  "STUCK  pool o=%p box=%p hl=%p st=%d cnt=%d\n",
				  (void *) o, (void *) o->box,
				  (void *) o->content,
				  STUCK_ST(o),
				  (int) o->active_counted);
				nsk_log(b);
			}
			snprintf(b, sizeof(b),
			  "STUCK  idle=%d held=%d offlist=%d\n",
			  skipped, held, (int) c->base.active - held);
			nsk_log(b);
			}
#undef STUCK_ST
		}
	}

	if (success == false || c->aborted || c->layout == NULL) {
		/* No reformat is coming, so the old tree (still laid out)
		 * stays current: re-open the geometry gate. */
		c->had_initial_layout = true;
		html_object_settle_if_idle(c);
		return;
	}

	{
		uint64_t done_ms = 0;

		nsu_getmonotonic_ms(&done_ms);

		/* What this rebuild cost, measured from the mutation that
		 * asked for it. The debounce below scales with it so a
		 * document expensive to re-box is not re-boxed back to back
		 * (see html_kos_schedule_reconvert). */
		if (c->kos_reconvert_started_ms != 0 &&
		    done_ms > c->kos_reconvert_started_ms) {
			c->kos_last_reconvert_cost_ms =
				done_ms - c->kos_reconvert_started_ms;
		}
		c->kos_last_reconvert_ms = done_ms;
	}

	{
		uint64_t prof_t0 = nsk_prof_begin();
		/*
		 * An INCREMENTAL re-box rebuilt a known handful of subtrees,
		 * and nothing above the topmost of them can have moved: in
		 * normal flow a box never shifts because something BELOW it
		 * was rebuilt.  Repaint from that line down instead of the
		 * whole viewport.
		 *
		 * CONTENT_MSG_REFORMAT carries no rectangle, and
		 * browser_window_update() answers it by invalidating the
		 * entire window -- so a one-line text change in a small panel
		 * repainted everything.  Measured on copy.sh/v86, whose
		 * status panel updates once per emulated tick: 180 of 182
		 * repaints were the full 997x637 viewport.  `background`
		 * suppresses only that blanket invalidate (the frameset,
		 * iframe and caret work in the handler is unconditional), so
		 * the narrow request below is what actually paints.
		 */
		bool narrow = (c->kos_inc_all == false &&
			       c->kos_inc_recent_n > 0);

		bool geo_ok;
		int geo_oldw = c->base.width;

		c->kos_reformat_oldh = c->base.height;
		nsk_geo_still = NULL;
		geo_ok = narrow && nsk_geo_walk(c, true);

		if (content__get_status(&c->base) != CONTENT_STATUS_READY &&
		    content__get_status(&c->base) != CONTENT_STATUS_DONE) {
			/* Any LOADING content, not only one whose provisional
			 * flag is still up. bbc.com 2026-09-11: the real
			 * conversion (CONVREDO) had cleared the flag and torn
			 * down the provisional context, and a paint landed
			 * before dom_to_box_sync() ran -- the paint-time flush
			 * re-boxed the old tree through here (the re-box gate
			 * passes on kos_ever_had_layout), and the branch below
			 * died on the assert this comment describes.
			 *
			 * content__reformat() asserts READY/DONE, and rightly:
			 * it broadcasts a repaint, and a LOADING content has
			 * no window painting it yet. The provisional layout
			 * (html_kos_provisional_layout) wants the LAYOUT and
			 * nothing else -- the geometry a script is about to
			 * read -- so run the handler directly and tell nobody.
			 * The screen catches up when the real conversion goes
			 * READY, exactly as it does today.
			 *
			 * content::locked is neither set nor tested here, and
			 * both halves of that cost a run to learn.
			 * content_convert() locks the content for the WHOLE of
			 * the parse -- from the moment the document fetch
			 * completes until content_set_ready() -- so testing it
			 * skipped every provisional reformat there was, and
			 * setting/clearing it the way content__reformat() does
			 * released a lock this code does not own:
			 * content_set_ready() asserts the content IS locked,
			 * and died on airbnb.com when the real conversion
			 * finished afterwards. */
			c->base.handler->reformat(&c->base,
					c->base.available_width,
					c->base.available_height);
		} else {
			content__reformat(&c->base, narrow,
					  c->base.available_width,
					  c->base.available_height);
		}

		if (geo_ok && c->base.width == geo_oldw &&
		    c->base.height == c->kos_reformat_oldh &&
		    nsk_geo_walk(c, false))
			nsk_geo_still = c;

		/* Still: the band below paints the targets; the narrow
		 * request here would paint them a second time. */
		if (narrow && nsk_geo_still != c) {
			bool have_top = false;
			int top = 0;
			int i;

			/* After the reformat: the layout above ran, so these
			 * boxes now carry their final positions. */
			for (i = 0; i < c->kos_inc_recent_n; i++) {
				struct box *b;
				int bx = 0, by = 0;

				b = box_for_node(c->kos_inc_recent[i]);
				if (b == NULL)
					continue;
				/* The reformat above places everything it
				 * reaches, but a float whose container the
				 * re-box rebuilt can still be unplaced here,
				 * and box_coords() asserts on exactly that.
				 * One box short of the narrow band only
				 * widens the repaint. */
				if (box_coords_safe(b, &bx, &by) == false)
					continue;
				if (have_top == false || by < top) {
					top = by;
					have_top = true;
				}
			}
			if (have_top == false)
				top = 0;
			/* A border, outline or shadow can sit just outside
			 * the box; give the edge a little slack. */
			top -= 2;
			if (top < 0)
				top = 0;

			content__request_redraw(&c->base, 0, top,
						c->base.available_width,
						c->base.height - top);
		}
		nsk_prof_end(NSK_PROF_RFL_MUTATE, prof_t0);
	}

	/* The reformat is part of the cost: it is the other half of what a
	 * re-box makes the machine do, and on a large tree it dominates. */
	{
		uint64_t after_ms = 0;

		nsu_getmonotonic_ms(&after_ms);
		if (after_ms > c->kos_last_reconvert_ms) {
			c->kos_last_reconvert_cost_ms +=
				after_ms - c->kos_last_reconvert_ms;
		}
		c->kos_last_reconvert_ms = after_ms;
	}

	/* The prune above may have handed back the last outstanding fetch.
	 * The page is laid out now, so it is safe to call it finished. */
	html_object_settle_if_idle(c);

	/* Objects the rebuilt tree re-claimed may have completed while they
	 * were parked without a box; the element only exists again now. */
	html_object_arm_pending_loads(c);

	/* A script that reads geometry between two style writes forces the
	 * re-box above so it sees its own change -- but it is still mid-task,
	 * and what it is looking at is a half-applied state. Painting it is
	 * what made tippy popups (Gitea's "Code" panel) flash in the top-left
	 * corner before jumping into place: the popup had already been
	 * unhidden but its transform had not been written yet. Browsers paint
	 * once, after the task; so defer the repaint to the scheduler, which
	 * cannot run until the script has returned to the event loop. Further
	 * flushes inside the same task coalesce into that one repaint. */
	{
		int band_y = 0, band_h = 0;
		bool banded = html_kos_redraw_band(c, c->kos_reformat_oldh,
				&band_y, &band_h);

		nsk_geo_still = NULL;

		/* TEMPORARY (weather.com scroll): how often does the band
		 * actually clip? */
		{ extern void nsk_log(const char *); static int budget = 120;
		  if (budget > 0) { char b[120];
			budget--;
			snprintf(b, sizeof(b),
			  "REBOXBAND %s y=%d h=%d doc=%d all=%d fresh=%d "
			  "miny=%d\n",
			  banded ? "band" : "full", band_y, band_h,
			  (int) c->base.height, (int) c->kos_dirty_all,
			  c->kos_fresh_n,
			  c->kos_dirty_min_y == INT_MAX ? -1 :
					c->kos_dirty_min_y);
			nsk_log(b); } }

		/* What this re-box cost in selections. For a full rebuild the
		 * baseline was stamped at REBOX start; an incremental splice
		 * reports its own `sel=` and leaves the baseline where it is,
		 * so its line reads 0 here and is ignored. */
		{ extern void nsk_log(const char *);
		  extern unsigned int nsk_select_calls;
		  extern void nsk_selcb_since(char *buf, size_t len);
		  static int budget = 120;

		  if (nsk_rebox_full_active) {
			nsk_rebox_full_active = false;
			if (budget > 0) {
				char b[320];
				char cb[220];
				uint64_t t1 = 0;
				unsigned ms = 0;

				budget--;
				nsu_getmonotonic_ms(&t1);
				if (nsk_rebox_full_t0 != 0 &&
				    t1 > nsk_rebox_full_t0)
					ms = (unsigned)
						(t1 - nsk_rebox_full_t0);
				/* ...and what those selections actually did:
				 * two re-boxes of the same elements can differ
				 * 5-7x, and only the callback mix says which
				 * one grew. */
				nsk_selcb_since(cb, sizeof(cb));
				snprintf(b, sizeof(b),
					 "REBOXFULL ms=%u sel=%u %s\n", ms,
					 nsk_select_calls -
						nsk_rebox_full_sel0, cb);
				nsk_log(b);
			}
		  } }

		html_kos_dirty_reset(c);

		if (c->kos_sync_reconvert) {
			/* Coalesce with a flush already pending in this
			 * task: two bands union, and full (h==0) swallows
			 * everything -- a pending full must never be
			 * narrowed by a later banded flush. */
			if (c->kos_redraw_deferred) {
				if (nsk_def_x_c != c || !banded ||
				    !nsk_band_still) {
					nsk_def_x1 = -1;
					nsk_def_rl_n = -1;
				} else if (nsk_def_x1 >= 0) {
					nsk_def_rl_fold();
					if (nsk_band_x0 < nsk_def_x0)
						nsk_def_x0 = nsk_band_x0;
					if (nsk_band_x1 > nsk_def_x1)
						nsk_def_x1 = nsk_band_x1;
				}
				if (!banded) {
					c->kos_redraw_band_h = 0;
				} else if (c->kos_redraw_band_h > 0) {
					int y0 = c->kos_redraw_band_y < band_y
						? c->kos_redraw_band_y
						: band_y;
					int y1a = c->kos_redraw_band_y +
						c->kos_redraw_band_h;
					int y1b = band_y + band_h;

					c->kos_redraw_band_y = y0;
					c->kos_redraw_band_h =
						(y1a > y1b ? y1a : y1b) - y0;
				}
				/* banded over pending-full: keep full */
			} else {
				c->kos_redraw_band_y = banded ? band_y : 0;
				c->kos_redraw_band_h = banded ? band_h : 0;
				nsk_def_x_c = c;
				nsk_def_x0 = nsk_band_x0;
				nsk_def_x1 = (banded && nsk_band_still) ?
						nsk_band_x1 : -1;
				nsk_def_rl_n = 0;
				if (banded && nsk_band_still)
					nsk_def_rl_fold();
				else
					nsk_def_rl_n = -1;
				c->kos_redraw_deferred = true;
				guit->misc->schedule(0,
						html_kos_deferred_redraw_cb, c);
			}
			return;
		}

		if (banded && nsk_band_still && nsk_out_n >= 0) {
			nsk_broadcast_rects(c, nsk_out, nsk_out_n);
			return;
		}

		data.redraw.x = 0;
		data.redraw.width = c->base.width;
		if (banded && nsk_band_still) {
			data.redraw.x = nsk_band_x0;
			data.redraw.width = nsk_band_x1 - nsk_band_x0;
		}
		if (banded) {
			data.redraw.y = band_y;
			data.redraw.height = band_h;
		} else {
			data.redraw.y = 0;
			data.redraw.height = c->base.height;
		}
		content_broadcast(&c->base, CONTENT_MSG_REDRAW, &data);
	}
}

/** How long a stream of mutations may postpone a pending re-box, in ms. */
#define KOS_RECONVERT_MAX_DEFER 120

/** Retry spacing for a scheduled re-box that found an inline sheet still in
 * flight (html_kos_reconvert_cb). Shorter than the fetcher's own beat would
 * be busy-polling; longer would outlive the sheet's own rebuild anyway. */
#define KOS_INLINE_SHEET_RETRY_MS 40

/* How long after a hardware pointer event a re-box request still counts as
 * the reader's doing (see html_kos_last_pointer_ms). consent.google.com's
 * language menu: every hover writes a class on the row's ripple span from
 * the mousemove handler's follow-up, and as the pointer crosses rows those
 * writes arrive well under 300ms apart -- so the storm rule charged 300ms
 * (58 of 107 hovers in one session) or the last re-box's cost (60-910ms)
 * before the highlight moved. The pointer only moves while a hand is on
 * it, so the burst is bounded by the reader, not by a script. */
#define KOS_POINTER_GRACE_MS 150

/** Ceiling for the cost-scaled debounce, in ms.
 *
 * The debounce is meant to give the next re-box at least as long as the last
 * one took, bounding rebuild work at ~50% of the machine. A 1000ms ceiling
 * quietly defeated that for any document whose rebuild costs more: paypal.com
 * fully mounted rebuilds in 10-20s, its sticky QR badge flips classes every
 * few seconds for ever (small QR <-> large QR, a designed animation), and
 * 20s-work-1s-pause pinned the CPU permanently while the page was otherwise
 * healthy. The ceiling exists so a page does not go numb to its own scripted
 * changes for minutes after one freak rebuild -- interactivity does not need
 * it, because a user activation skips the storm control entirely (`urgent`).
 * High enough to keep the 50% duty cycle real on the slowest documents seen,
 * low enough that a one-off spike cannot freeze updates for minutes. */
#define KOS_RECONVERT_MAX_DELAY 30000

/** Budget for a burst of geometry-flush re-boxes, in ms of re-box work.
 * Sized to let a load handler's worth of mutate-then-measure checks (or a
 * Popper positioning pass) all see fresh layout: ~20 re-boxes on a page
 * that rebuilds in 90ms, two on one that takes a second. */
#define KOS_FLUSH_BURST_BUDGET_MS 2000

/** How long the flush REQUESTS must stay quiet before the burst budget
 * refills. An animation loop asks every frame (16ms apart) and so never
 * refills; a user-driven burst (open a menu, measure it) comes hundreds of
 * ms after the last one and starts with a full budget. */
#define KOS_FLUSH_REFILL_QUIET_MS 300

/** How many geometry flushes one uninterrupted JS run may ask for before it
 * is treated as a loop rather than a frame.
 *
 * A rAF animation asks once, sometimes twice, per run: it mutates, measures,
 * and returns to the event loop, where the scheduled re-box is free to run
 * before the next frame. Answering it from the last layout costs it nothing
 * but a frame of lag, which is the whole point of the burst budget.
 *
 * A script that mutates and re-measures in a `for` loop never gets back to
 * the event loop. Once the budget is out, every further read returns the
 * same number, so a loop whose exit condition is "until the measurement
 * changes" cannot exit at all: cnn.com's header-fit loop ran 430 000
 * iterations of querySelectorAll + getBoundingClientRect and was killed by
 * the 120 s watchdog, twice per load. Past this many requests in one run the
 * flush goes through anyway, up to the run budget below. */
#define KOS_FLUSH_LOOP_REQS 4

/** How many denied geometry reads one JS run may make, with a re-box
 * pending, before it counts as a loop even without new mutations. */
#define KOS_FLUSH_LOOP_READS 32

/** Ceiling on the re-box work one JS run may buy past the burst budget.
 * The loop exemption is for a convergence loop, which is finite by nature;
 * this stops a page that merely looks like one from spending the machine. */
#define KOS_FLUSH_LOOP_BUDGET_MS 6000

/** How long after a run crossed KOS_FLUSH_LOOP_REQS the runs that follow
 * are exempt from their first read too, so that every pass of a
 * convergence loop measures the same way. Long enough to span the
 * ResizeObserver delivery (a timer) that re-runs cnn.com's pass, and the
 * seconds such a pass costs on this port. */
#define KOS_FLUSH_LOOP_STICKY_MS 10000

/* Which uninterrupted run of script we are in.
 *
 * Bumped by nsq_enter_thread() at the OUTERMOST entry into JS: one
 * top-level script, one event handler, one timer callback, one microtask
 * drain. Not at nsq_reset_start_time(), which also fires for every
 * nested DOM event dispatch -- a mutate-then-measure loop dispatches a
 * DOMSubtreeModified per write, so keyed on that the counter advanced in
 * lockstep with the mutations and the loop exemption below never saw more
 * than one request per run.
 *
 * html_kos_flush_reconvert_full() uses it to tell a measurement loop
 * inside one callback from one measurement per frame. */
unsigned int nsk_js_run_seq;

/* The re-box itself. `sync` runs the DOM->box conversion to completion here
 * rather than letting it yield, and is what a script asking for geometry
 * needs: it must see the boxes for the change it just made. */
/* ---- incremental re-box: the rebuild itself ------------------------------
 *
 * Rebuild only the subtrees the dirty notes name, splice the new boxes into
 * the live tree, and reformat. Anything this cannot prove safe falls back to
 * the full rebuild -- a false "no" here costs the old 2 seconds, a false
 * "yes" costs a wrong render, so every check errs toward "no".
 */

/* Box types whose subtree can be rebuilt and spliced independently: block
 * formatting roots whose in-flow position does not depend on being merged
 * with sibling content (an INLINE participates in a shared line box and an
 * anonymous container -- rebuilding one alone is not sound). */
static bool html_kos_inc_safe_box(const struct box *b)
{
	return b->type == BOX_BLOCK || b->type == BOX_FLEX ||
	       b->type == BOX_GRID || b->type == BOX_INLINE_BLOCK ||
	       b->type == BOX_TABLE_CELL;
}

/* Is this box still part of the CURRENT tree? A node's box mapping survives
 * generations (the display:contents lesson), so following ->parent to the
 * top and comparing against c->layout is the only honest liveness test. */
static bool html_kos_inc_box_live(html_content *c, struct box *b)
{
	while (b->parent != NULL)
		b = b->parent;
	return b == c->layout;
}

/* This used to refuse any subtree containing an <iframe>, because the iframe
 * descriptors lived in a content-wide list that only the full re-box reset --
 * so a splice would have left them naming boxes that were no longer in the
 * tree. That is no longer how they work: a descriptor belongs to its ELEMENT,
 * survives any rebuild, and carries a box pointer that box_iframe() refills as
 * the walk reaches it (html_kos_inc_unlink_iframes() clears the stale one
 * first, and the reformat that follows re-takes geometry through
 * browser_window_sync_iframes()).
 *
 * Keeping the refusal cost real money: it is checked on every ancestor as the
 * climb looks for a splice point, and a page whose frames sit high in the
 * document -- rozetka.com.ua puts its storage and ad frames near <body> --
 * fails it all the way to the root and falls back to a FULL rebuild. That was
 * 29 of 44 re-boxes on its product grid, 36 of which ran synchronously inside
 * a geometry getter.
 *
 * Nothing else was ever refused here, so there is no predicate left. */

/* Detach a box from its parent's child list without freeing it: old boxes
 * stay allocated in bctx until the page closes (same policy as the full
 * re-box, and for the same gadget-lifetime reasons).
 *
 * A float is not one box but a WRAPPER holding exactly one: box_construct
 * puts a floated element inside its own BOX_FLOAT_LEFT/RIGHT, and everything
 * downstream assumes a wrapper that is in the tree still has that child --
 * box_normalise_inline_container() asserts it, and layout_minmax_line()
 * asserts it again on every pass over the line the wrapper sits on. Taking
 * the child out and leaving the wrapper behind therefore leaves a tree the
 * layout cannot walk: board.kolibrios.org's posting page hid a floated
 * element inside its dropdown, the display:none path unlinked the inner box,
 * and the next minmax pass hit layout.c:1533 (`b->children`). The full re-box
 * never shows this -- it rebuilds the wrapper too, and box_normalise deletes
 * the ones that came out empty.
 *
 * So the wrapper leaves with its last child, and the climb continues in case
 * wrappers nest. An anonymous inline container left empty is deliberately NOT
 * dropped: it is harmless (the minmax loop over it runs zero times) and it is
 * where the next inline built here belongs.
 */
static struct box *html_kos_inc_unlink(struct box *b)
{
	struct box *outermost = b;

	while (b != NULL) {
		outermost = b;
		struct box *parent = b->parent;

		if (parent != NULL) {
			if (parent->children == b)
				parent->children = b->next;
			if (parent->last == b)
				parent->last = (b->next != NULL) ?
						b->next : b->prev;
		}
		if (b->prev != NULL)
			b->prev->next = b->next;
		if (b->next != NULL)
			b->next->prev = b->prev;
		b->parent = NULL;
		b->prev = NULL;
		b->next = NULL;

		if (parent == NULL || parent->children != NULL ||
		    (parent->type != BOX_FLOAT_LEFT &&
		     parent->type != BOX_FLOAT_RIGHT))
			break;

		{ extern void nsk_log(const char *);
		  static int budget = 20;
		  if (budget > 0) { budget--;
			nsk_log("REBOXINC empty float wrapper dropped" "\n"); } }

		/* The wrapper leaves WITH its child: put the child back in
		 * it before climbing. The caller retires the returned root,
		 * and an empty wrapper there lost the real subtree -- no
		 * sever/forget_selection/gadget retire ran for it, so its
		 * form_control->box and selection owner dangled once the old
		 * bctx was freed. */
		parent->children = b;
		parent->last = b;
		b->parent = parent;
		b = parent;
	}

	/* The outermost box actually taken out of the tree -- a float wrapper
	 * when the climb above swallowed one, otherwise the box asked for.
	 * That is the subtree root the caller has to retire. */
	return outermost;
}

/* Hand a detached subtree to the graveyard, to be freed at the start of a
 * later re-box.
 *
 * Not freed on the spot. An incremental re-box can run synchronously out of
 * html_redraw()'s pre-paint flush, and while nothing in the CURRENT paint can
 * reach a box that is out of the tree, the knockout plotter is entitled to
 * hold rasters from the frame being assembled -- which is exactly why those
 * are RETIRED rather than destroyed. Deferring the boxes costs one generation
 * of them and removes the question entirely.
 *
 * The list is threaded through box::next, which html_kos_inc_unlink() has
 * just nulled, so it costs no allocation.
 */
static void html_kos_unlink_object_box(struct content_html_object *o);

/* Sever every object -> box link that points into \a subtree.
 *
 * html_kos_inc_park_objects() only parks the objects with no node of their
 * own; one that still has its element stays on object_list with o->box
 * naming a box of the subtree. That was harmless while a replaced subtree
 * stayed allocated for the life of the page. Now that it is freed, the next
 * park walks `for (b = o->box; b != NULL; b = b->parent)` straight through
 * freed memory -- page fault in html_kos_inc_park_objects, reached from the
 * incremental re-box (bbc.com, 2026-09-09).
 *
 * The link is re-made when the element is boxed again; until then NULL is
 * the truthful answer, and the existing helper is what makes it while
 * keeping the interim picture and the stale node for the rebuild.
 */
void html_kos_sever_object_boxes(html_content *c, struct box *subtree)
{
	struct content_html_object *o;

	if (c == NULL || subtree == NULL)
		return;

	for (o = c->object_list; o != NULL; o = o->next) {
		struct box *b;

		for (b = o->box; b != NULL; b = b->parent) {
			if (b == subtree) {
				html_kos_unlink_object_box(o);
				break;
			}
		}
	}
}

/* Drop a selection whose owner box is inside \a subtree, which is about to
 * be freed.
 *
 * html->selection_owner is a raw box pointer, and html_set_selection()
 * dereferences it (box->gadget->data.text.ta) to clear the OLD selection
 * before installing the new one. A textarea the user had clicked into, and
 * whose element React then re-rendered, had its box retired by the
 * incremental re-box and freed at the next drain; the next mouse-down in
 * the composer read the gadget out of freed memory -- chatgpt.com, page
 * fault in textarea_clear_selection, 2026-09-11. The control itself
 * survives (it belongs to the form list), so nothing is lost by
 * forgetting: the next click re-selects through the rebuilt box.
 *
 * Silent on purpose: the owner window is told about selection changes so
 * it can enable copy; a stale "has selection" there is harmless, while a
 * broadcast from inside a re-box is not a place to start from. */
void html_kos_forget_selection_in(html_content *c, struct box *subtree)
{
	struct box *owner, *b;

	if (c == NULL || subtree == NULL)
		return;

	switch (c->selection_type) {
	case HTML_SELECTION_TEXTAREA:
		owner = c->selection_owner.textarea;
		break;
	case HTML_SELECTION_CONTENT:
		owner = c->selection_owner.content;
		break;
	default:
		return;
	}

	for (b = owner; b != NULL; b = b->parent) {
		if (b == subtree) {
			c->selection_type = HTML_SELECTION_NONE;
			c->selection_owner.none = true;
			return;
		}
	}
}

static void html_kos_inc_retire(html_content *c, struct box *b)
{
	if (c == NULL || b == NULL)
		return;

	/* No object may be left naming a box of this subtree. */
	html_kos_sever_object_boxes(c, b);
	html_kos_forget_selection_in(c, b);

	/* The control back-pointers go now, while the controls are certainly
	 * alive: a form control is shared with the subtree that replaces this
	 * one, and only the entries still naming a box of THIS subtree are
	 * dropped. Same rule as the full re-box. */
	box_retire_gadgets(b);
	box_retire_rasters(b);

	b->next = c->kos_dead_boxes;
	c->kos_dead_boxes = b;
}

/* Free what an earlier re-box retired.
 *
 * talloc_free() per box rather than box_free(): that one calls
 * form_free_control(), and the control belongs to the form list, not to the
 * box -- html_forms_get_control_for_node() hands the same control to every
 * rebuild so the user's typing and selection survive. The destructor does
 * everything else: styles, the node -> box mapping, scrollbars, rasters.
 *
 * Before this every incremental splice leaked its replaced subtree ("the box
 * itself stays in bctx (stale pointers)"). meta.com does 182 splices in a
 * four-minute sit.
 */
static void html_kos_free_subtree(struct box *b)
{
	struct box *child, *next;

	if (b == NULL)
		return;

	for (child = b->children; child != NULL; child = next) {
		next = child->next;
		html_kos_free_subtree(child);
	}
	b->children = NULL;
	b->last = NULL;

	talloc_free(b);
}

static void html_kos_drain_dead_boxes(html_content *c)
{
	struct box *b, *next;
	unsigned int n = 0;

	if (c == NULL || c->kos_dead_boxes == NULL)
		return;

	b = c->kos_dead_boxes;
	c->kos_dead_boxes = NULL;

	while (b != NULL) {
		next = b->next;
		b->next = NULL;
		html_kos_free_subtree(b);
		b = next;
		n++;
	}

	{ extern void nsk_log(const char *); static int budget = 40;
	  if (budget > 0) { budget--; char buf[64];
		snprintf(buf, sizeof(buf), "REBOXDEAD freed=%u\n", n);
		nsk_log(buf); } }
}

/* Invalidate the cached intrinsic widths up the ancestor chain after a
 * splice. layout_minmax_block() returns early whenever a box still carries a
 * cached max_width, WITHOUT descending -- so a spliced-in subtree below a
 * cached ancestor was never visited by the minmax pass, and layout_line
 * asserted on its inline boxes' UNKNOWN_WIDTH. The full re-box never had the
 * problem because every box was new. */
static void html_kos_inc_dirty_minmax(struct box *b)
{
	for (; b != NULL; b = b->parent) {
		b->min_width = UNKNOWN_WIDTH;
		b->max_width = UNKNOWN_MAX_WIDTH;
	}
}

/**
 * Sever both directions of the box <-> object link before parking an object.
 *
 * Clearing only o->box leaves the BOX still naming this object's handle, and
 * that handle does not survive: html_kos_reconvert_done() prunes the pool and
 * calls hlcache_handle_release() on everything it drops. Any box still
 * pointing at one then holds freed memory -- and box->object is read at
 * redraw time by box_ensure_scrollbars(), which is where rozetka.com.ua's
 * product grid died:
 *
 *     content_get_type(box->object)  ->  c->handler with c = 0x10244483
 *
 * The full re-box gets away with it because it discards every box; the
 * incremental one does not, and that is the path a page with hundreds of
 * images takes. Nothing is leaked by clearing it: the object list owns the
 * handle, box_free_box() never releases it.
 */
static void html_kos_unlink_object_box(struct content_html_object *o)
{
	if (o->box != NULL) {
		if (o->box->object == o->content ||
		    (o->interim != NULL && o->box->object == o->interim)) {
			o->box->object = NULL;
		}
		/* Remember the element: the rebuilt subtree may fetch a NEW
		 * URL for it (an inline <svg> re-serialises after any mutation
		 * inside it) and adopt this picture as its stand-in until the
		 * new one lands -- html_object_adopt_interim(). */
		if (o->box->node != NULL && o->kind == HTML_OBJECT_CONTENT) {
			html_object_forget_stale_node(o);
			o->stale_node = dom_node_ref(o->box->node);
		}
	}
	/* The stand-in stays with the entry. If this fetch is still in flight
	 * when its element is rebuilt AGAIN (an icon animated faster than a
	 * data: fetch completes), the next box cannot adopt this entry's
	 * content -- it has none yet -- but it can take over the stand-in,
	 * which is the last picture that did land. Released with the entry
	 * otherwise. */
	o->box = NULL;
}

/**
 * Forget the boxes an about-to-be-rebuilt subtree gave to iframe descriptors.
 *
 * The descriptor and its browsing context survive -- they belong to the
 * <iframe> element -- but the box does not: it is about to be unlinked and
 * replaced. box_iframe() sets the new one as the subtree converts, and the
 * reformat that follows re-takes geometry through
 * browser_window_sync_iframes(). Leaving the old pointer in place would have
 * that sync position the frame from a box no longer in the tree.
 *
 * The full re-box does the same wholesale in html_iframes_unlink_boxes().
 */
static void html_kos_inc_unlink_iframes(html_content *c, struct box *subtree)
{
	struct content_html_iframe *cur;

	for (cur = c->iframe; cur != NULL; cur = cur->next) {
		struct box *b;

		for (b = cur->box; b != NULL; b = b->parent) {
			if (b == subtree) {
				cur->box = NULL;
				break;
			}
		}
	}
}

/* Park the objects (images, backgrounds) whose boxes live inside \a subtree
 * in the reuse pool, exactly as the full re-box parks the whole list: the
 * rebuilt subtree re-claims them by URL in html_fetch_object() instead of
 * re-fetching, and their callbacks stop writing into unlinked boxes. */
static void html_kos_inc_park_objects(html_content *c, struct box *subtree)
{
	struct content_html_object **pp = &c->object_list;

	while (*pp != NULL) {
		struct content_html_object *o = *pp;
		struct box *b;
		bool inside = false;

		if (o->node == NULL && o->box != NULL) {
			for (b = o->box; b != NULL; b = b->parent) {
				if (b == subtree) {
					inside = true;
					break;
				}
			}
		}

		if (inside) {
			*pp = o->next;
			html_kos_unlink_object_box(o);
			o->next = c->kos_object_pool;
			c->kos_object_pool = o;
			c->num_objects--;
		} else {
			pp = &o->next;
		}
	}
}

/* The last few subtrees an incremental re-box rebuilt, so the next one can
 * say whether it is doing the same work over.
 *
 * Pointers only, never dereferenced -- a freed node whose address is reused
 * can at worst report one false repeat, which is acceptable for a counter
 * whose purpose is to distinguish "the page keeps changing" from "we keep
 * rebuilding the same thing". */
#define NSK_REBOX_SEEN 64
static dom_node *nsk_rebox_seen[NSK_REBOX_SEEN];
static unsigned int nsk_rebox_seen_at;

static bool nsk_rebox_seen_recently(const dom_node *n)
{
	unsigned int i;

	for (i = 0; i < NSK_REBOX_SEEN; i++) {
		if (nsk_rebox_seen[i] == n)
			return true;
	}
	return false;
}

static void nsk_rebox_seen_note(dom_node *n)
{
	nsk_rebox_seen[nsk_rebox_seen_at % NSK_REBOX_SEEN] = n;
	nsk_rebox_seen_at++;
}

/* Selection count when the current FULL re-box started, and whether one is
 * actually in progress.
 *
 * The flag exists because html_kos_reconvert_done() is the shared tail: an
 * incremental splice ends there too, so logging the delta unconditionally
 * reported 119 "full rebuilds" in a run that had 8. Only the full path arms
 * this. */
unsigned int nsk_rebox_full_sel0;
bool nsk_rebox_full_active;

/* Set when the note list was collapsed to a common ancestor (INCLCA), read
 * and cleared by the next REBOXINC line: a target that came from the collapse
 * is one this port CHOSE to make bigger, and the splices costing 2000+
 * selections need to be attributable one way or the other. */
bool nsk_rebox_from_lca;

/* Describe a re-box target for the log: tag plus id or first class. */
static void nsk_rebox_target_desc(dom_node *n, char *out, size_t outsz)
{
	dom_string *name = NULL;
	dom_string *attr = NULL;
	const char *tag = "?";
	const char *extra = "";
	char idbuf[48];

	idbuf[0] = '\0';

	if (n != NULL && dom_node_get_node_name(n, &name) == DOM_NO_ERR &&
	    name != NULL) {
		tag = dom_string_data(name);
	}
	if (n != NULL &&
	    dom_element_get_attribute(n, corestring_dom_id, &attr) ==
			DOM_NO_ERR && attr != NULL) {
		snprintf(idbuf, sizeof(idbuf), "#%.40s", dom_string_data(attr));
		extra = idbuf;
		dom_string_unref(attr);
	} else if (n != NULL &&
		   dom_element_get_attribute(n, corestring_dom_class, &attr) ==
			DOM_NO_ERR && attr != NULL) {
		snprintf(idbuf, sizeof(idbuf), ".%.40s", dom_string_data(attr));
		extra = idbuf;
		dom_string_unref(attr);
	}

	snprintf(out, outsz, "%.24s%.44s", tag, extra);

	if (name != NULL) {
		dom_string_unref(name);
	}
}

/* Completion flag for the sync subtree conversion below. */
static bool html_kos_inc_cb_ok;
static void html_kos_inc_done_cb(html_content *c, bool success)
{
	(void) c;
	html_kos_inc_cb_ok = success;
}

/* The containing block the subtree walk will append the new box under: the
 * nearest ancestor ELEMENT with a live box that is not an inline. Mirrors
 * box_extract_properties()'s search so the "appended exactly one box at the
 * tail" check below looks at the right tail. */
static struct box *html_kos_inc_append_parent(html_content *c, dom_node *n)
{
	dom_node *cur = dom_node_ref(n);

	while (cur != NULL) {
		dom_node *p = NULL;
		struct box *b;

		if (dom_node_get_parent_node(cur, &p) != DOM_NO_ERR)
			p = NULL;
		dom_node_unref(cur);
		cur = p;
		if (cur == NULL)
			break;

		b = box_for_node(cur);
		if (b != NULL && b->type != BOX_INLINE && b->type != BOX_BR &&
		    html_kos_inc_box_live(c, b)) {
			dom_node_unref(cur);
			return b;
		}
	}
	return NULL;
}

/* Does the subtree under n carry no box at all? Bounded: a walk that runs
 * past its budget answers "no" and the caller falls back. */
static bool html_kos_inc_subtree_boxless(dom_node *n, int *budget)
{
	dom_node *ch = NULL;
	bool ok = true;

	if (dom_node_get_first_child(n, &ch) != DOM_NO_ERR)
		return false;

	while (ch != NULL && ok) {
		dom_node *nx = NULL;

		if (--(*budget) <= 0 || box_for_node(ch) != NULL ||
		    html_kos_inc_subtree_boxless(ch, budget) == false) {
			ok = false;
		} else if (dom_node_get_next_sibling(ch, &nx) != DOM_NO_ERR) {
			nx = NULL;
			ok = false;
		}
		dom_node_unref(ch);
		ch = nx;
	}
	if (ch != NULL)
		dom_node_unref(ch);

	return ok;
}

/* Can the noted node be satisfied by BUILDING it, instead of by rebuilding
 * its parent?
 *
 * DOMNodeInserted notes the PARENT: the inserted node has no box of its own,
 * and the siblings' :nth-child styling moves with it. That is right for the
 * style cache and far too broad for the box tree. On youtube's search results
 * each of the twenty result rows is appended to DIV#contents one at a time,
 * so the container was rebuilt twenty-four times, each rebuild covering every
 * row already there: 23141 of the load's 37867 style selections and 32.8 s of
 * its 59 s went on rebuilding boxes that had not changed.
 *
 * The case proved safe here is the one that costs the money: a node appended
 * at the TAIL. dom_to_box_subtree_sync() appends the new box at the append
 * parent's tail anyway, so when nothing rendered follows the node in the DOM
 * the box lands in its final position and there is no pointer surgery to get
 * wrong. Everything else -- an insertion in the middle, a parent holding an
 * inline formatting context, a subtree that already carries boxes (a reparent
 * whose removal has not been serviced yet) -- returns false, and the caller
 * climbs to the parent exactly as it did before.
 */
/* Can this insertion have moved the match of any element OTHER than the
 * inserted node itself -- and if so, which?
 *
 * Inserting X into P changes, exhaustively:
 *
 *   1. the FOLLOWING element siblings: their index from the start (every
 *      start-anchored positional: :first-child, :nth-child, :nth-of-type...)
 *      and, through + and ~, the set of preceding siblings that can qualify
 *      them. Their distance from the end does not change.
 *   2. the PRECEDING element siblings: only their distance from the end.
 *      :last-child / :only-child reach the one that was last;
 *      :nth-last-child(-An+B) reaches B of them; A > 0 reaches all. The
 *      -of-type members do the same arithmetic but count only elements OF
 *      X'S OWN TYPE: an inserted <p> moves no <div>'s :last-of-type.
 *   3. P itself, through :empty, when X is its first element child.
 *   4. ancestors, through :has(). NOT covered here (nor by the parent note
 *      this replaces): see html_style_features_has(). Known gap.
 *
 * Every affected element in 1-3 that can be NAMED, within a small cap, is
 * returned in extra[]; the caller notes each for a subtree rebuild. The
 * answer is true -- "take the parent instead" -- only when the set is
 * unbounded (A > 0), too large to name, or the sheets could not be scanned.
 * Asking instead whether the sheets use positions or sibling combinators
 * ANYWHERE was true on every real page and rebuilt youtube's DIV#contents
 * with all twenty rows for each row appended (21694 selections against
 * the 1201 the rows themselves need).
 *
 * *nextra entries of extra[] are refs the caller must drop. On a true
 * return *nextra is 0.
 */
static bool html_kos_insertion_moves_others(html_content *c, dom_node *node,
		dom_node **extra, int *nextra)
{
	dom_node *nx = html_kos_sibling_element(node, true);
	dom_node *pv = html_kos_sibling_element(node, false);
	dom_string *own_name = NULL;
	bool moves = false;
	const char *why = "-";
	int i;

	*nextra = 0;

	{ extern void nsk_log(const char *); static int once = 1;
	  if (once) { char b[160]; once = 0;
		snprintf(b, sizeof(b),
			 "INSFEAT pfirst=%d sib=%d empty=%d lastreach=%d "
			 "oftype=%d has=%d\n",
			 (int) html_style_features_positional_first(c),
			 (int) html_style_features_sibling(c),
			 (int) html_style_features_empty(c),
			 html_style_features_nth_last_reach(c),
			 html_style_features_nth_last_of_type_reach(c),
			 (int) html_style_features_has(c));
		nsk_log(b); } }

	/* 1. Following siblings: all of them, when anything can reach. */
	if (nx != NULL &&
	    (html_style_features_positional_first(c) ||
	     html_style_features_sibling(c))) {
		dom_node *e = dom_node_ref(nx);

		while (e != NULL) {
			dom_node *fwd;

			if (*nextra >= NSK_INS_EXTRA) {
				moves = true;
				why = "next-many";
				break;
			}
			extra[(*nextra)++] = dom_node_ref(e);
			fwd = html_kos_sibling_element(e, true);
			dom_node_unref(e);
			e = fwd;
		}
		if (e != NULL)
			dom_node_unref(e);
	}

	/* 2. Preceding siblings, by distance from the end. */
	if (moves == false && pv != NULL) {
		int reach = html_style_features_nth_last_reach(c);
		int treach = html_style_features_nth_last_of_type_reach(c);
		int found = 0, tfound = 0, walked = 0;
		dom_node *e;

		if (reach >= NSK_NTH_LAST_UNBOUNDED ||
		    treach >= NSK_NTH_LAST_UNBOUNDED) {
			moves = true;
			why = "prev-unbounded";
		}

		if (moves == false && treach > 0 &&
		    dom_node_get_node_name(node, &own_name) != DOM_NO_ERR)
			own_name = NULL;

		e = moves ? NULL : dom_node_ref(pv);
		while (e != NULL) {
			bool want = found < reach;
			dom_node *back;

			if (want)
				found++;

			if (treach > 0 && tfound < treach &&
			    own_name != NULL) {
				dom_string *nm = NULL;

				if (dom_node_get_node_name(e, &nm) ==
						DOM_NO_ERR && nm != NULL) {
					if (dom_string_isequal(nm, own_name)) {
						want = true;
						tfound++;
					}
					dom_string_unref(nm);
				}
			}

			if (want) {
				if (*nextra >= NSK_INS_EXTRA) {
					moves = true;
					why = "prev-many";
					break;
				}
				extra[(*nextra)++] = dom_node_ref(e);
			}

			/* Done when both ledgers are satisfied. */
			if (found >= reach &&
			    (treach == 0 || tfound >= treach ||
			     own_name == NULL))
				break;

			if (++walked >= NSK_INS_WALK) {
				/* Same-type predecessors may still be out
				 * there past the cap: cannot prove the
				 * ledger closed. */
				moves = true;
				why = "prev-far";
				break;
			}

			back = html_kos_sibling_element(e, false);
			dom_node_unref(e);
			e = back;
		}
		if (e != NULL)
			dom_node_unref(e);
	}

	/* 3. The parent, through :empty. */
	if (moves == false && nx == NULL && pv == NULL &&
	    html_style_features_empty(c)) {
		moves = true;
		why = "empty";
	}

	if (moves) {
		for (i = 0; i < *nextra; i++)
			dom_node_unref(extra[i]);
		*nextra = 0;
	}

	nsk_inc_esc_why = why;

	if (own_name != NULL)
		dom_string_unref(own_name);
	if (nx != NULL)
		dom_node_unref(nx);
	if (pv != NULL)
		dom_node_unref(pv);

	return moves;
}

/* The nearest sibling ELEMENT in the given direction, or NULL. Text and
 * comment nodes are stepped over: no positional pseudo-class counts them,
 * and no sibling combinator crosses to one. Caller unrefs. */
static dom_node *html_kos_sibling_element(dom_node *n, bool forward)
{
	dom_node *cur = dom_node_ref(n);

	while (cur != NULL) {
		dom_node *nx = NULL;
		dom_node_type t;
		dom_exception e;

		e = forward ? dom_node_get_next_sibling(cur, &nx)
			    : dom_node_get_previous_sibling(cur, &nx);
		dom_node_unref(cur);
		cur = (e == DOM_NO_ERR) ? nx : NULL;

		if (cur != NULL &&
		    dom_node_get_node_type(cur, &t) == DOM_NO_ERR &&
		    t == DOM_ELEMENT_NODE)
			return cur;
	}
	return NULL;
}

/* Is this text node nothing but whitespace (which generates no box between
 * blocks)? */
static bool html_kos_inc_text_blank(dom_node *t)
{
	dom_string *txt = NULL;
	bool blank = true;

	if (dom_node_get_text_content(t, &txt) != DOM_NO_ERR)
		return false;
	if (txt != NULL) {
		const char *s = dom_string_data(txt);
		size_t l = dom_string_byte_length(txt);

		for (; l > 0; s++, l--) {
			if (*s != ' ' && *s != '\t' && *s != '\n' &&
			    *s != '\r' && *s != '\f') {
				blank = false;
				break;
			}
		}
		dom_string_unref(txt);
	}
	return blank;
}

/* The box a freshly built box for n must be moved in front of: that of the
 * first following sibling that has a live block-level box directly under
 * `ap`. Returns NULL with *ok = true when nothing that follows renders (the
 * tail is the place), NULL with *ok = false when something in the way cannot
 * be reasoned about (an inline, a box under another parent, a text run). A
 * following element WITHOUT a box is stepped over: either it is display:none,
 * or it is another insertion in the same batch, which its own target builds
 * -- and since the anchor is taken again at build time, whichever of the two
 * is built second sees the other's box and lands after it. */
static struct box *html_kos_inc_anchor(html_content *c, dom_node *n,
		struct box *ap, bool *ok)
{
	dom_node *sib = NULL;

	*ok = false;
	if (dom_node_get_next_sibling(n, &sib) != DOM_NO_ERR)
		return NULL;

	while (sib != NULL) {
		dom_node *nx = NULL;
		dom_node_type st;
		struct box *sb;

		if (dom_node_get_node_type(sib, &st) != DOM_NO_ERR) {
			dom_node_unref(sib);
			return NULL;
		}

		if (st == DOM_ELEMENT_NODE) {
			sb = box_for_node(sib);
			if (sb != NULL) {
				if (sb->parent == ap &&
				    html_kos_inc_box_live(c, sb) &&
				    (sb->type == BOX_BLOCK ||
				     sb->type == BOX_FLEX ||
				     sb->type == BOX_GRID ||
				     sb->type == BOX_TABLE)) {
					dom_node_unref(sib);
					*ok = true;
					return sb;
				}
				dom_node_unref(sib);
				return NULL;
			}
		} else if (st == DOM_TEXT_NODE ||
			   st == DOM_CDATA_SECTION_NODE) {
			if (html_kos_inc_text_blank(sib) == false) {
				dom_node_unref(sib);
				return NULL;
			}
		} else if (st != DOM_COMMENT_NODE &&
			   st != DOM_PROCESSING_INSTRUCTION_NODE) {
			dom_node_unref(sib);
			return NULL;
		}

		if (dom_node_get_next_sibling(sib, &nx) != DOM_NO_ERR)
			nx = NULL;
		dom_node_unref(sib);
		sib = nx;
	}

	*ok = true;
	return NULL;
}

/* Which of the incremental re-box's give-up points was hit last. Every bail
 * costs a FULL document rebuild, so when a page re-boxes per frame the only
 * question that matters is which one: the eight sites want quite different
 * fixes. */
static int nsk_rebox_bail;
static const struct box *nsk_bail_ap;
static const struct box *nsk_bail_new;
static const struct box *nsk_bail_aplast;
static const struct box *nsk_bail_newpar;
static const struct box *nsk_bail_oldpar;

/* Why the last html_kos_inc_appendable() said no: for the APPNO diagnostic. */
int nsk_appno_reason;
char nsk_appno_extra[48];

/* Has \a n an <svg> element among its ancestors? Foreign elements keep their
 * case in the DOM, hence the caseless compare (as in box_special.c). */
static bool html_kos_node_under_svg(dom_node *n)
{
	dom_node *p = NULL;
	int depth = 0;

	if (dom_node_get_parent_node(n, &p) != DOM_NO_ERR)
		return false;
	while (p != NULL && depth++ < 256) {
		dom_node_type t;
		dom_node *up = NULL;
		bool svg = false;

		if (dom_node_get_node_type(p, &t) != DOM_NO_ERR ||
		    t != DOM_ELEMENT_NODE)
			break;
		{
			dom_string *nm = NULL;

			if (dom_node_get_node_name(p, &nm) == DOM_NO_ERR &&
			    nm != NULL) {
				svg = strcasecmp(dom_string_data(nm),
						 "svg") == 0;
				dom_string_unref(nm);
			}
		}
		if (svg) {
			dom_node_unref(p);
			return true;
		}
		if (dom_node_get_parent_node(p, &up) != DOM_NO_ERR)
			up = NULL;
		dom_node_unref(p);
		p = up;
	}
	if (p != NULL)
		dom_node_unref(p);
	return false;
}

/* Does a note on \a n concern something that is not rendered, before or
 * after the mutation? True when \a n has no box and it, or a boxless
 * ancestor below the first boxed one, has display:none NOW.
 *
 * websdr.org writes a status line into a `<span style="display:none">`
 * on every audio packet; each write climbed to DIV#wfcontainer and paid a
 * rebuild plus a repaint of everything below it -- ~14% of the guest's
 * CPU while the stream played.
 *
 * Any mutation that could make the node visible is noted on its own:
 * on the element whose attribute changed, or on a boxed ancestor whose
 * rebuild covers this subtree anyway. The style is selected afresh: the
 * boxless style cache keys on the generation alone, which a narrowed
 * invalidation does not move. Kept out: <template> (stands for its
 * shadow content), <style>/<link> (sheets), SVG internals (part of the
 * <svg> picture), and :has() arguments the subtree could hold -- the
 * same probe the removal path asks. */
static bool html_kos_note_unrendered(html_content *c, dom_node *n)
{
	dom_node *cur;
	int depth = 0;
	bool hidden = false;

	if (box_for_node(n) != NULL || html_kos_node_under_svg(n))
		return false;

	if (html_style_features_has(c)) {
		lwc_string *atoms[NSK_HAS_ATOM_MAX];
		int k;

		k = html_style_features_has_reach_atoms_get(c, atoms,
				NSK_HAS_ATOM_MAX);
		if (k < 0 || (k > 0 && html_kos_subtree_probe(n, atoms, k)))
			return false;
		k = html_style_features_has_atoms_get(c, atoms,
				NSK_HAS_ATOM_MAX);
		if (k < 0 || (k > 0 && html_kos_subtree_probe(n, atoms, k)))
			return false;
	}

	cur = dom_node_ref(n);
	while (cur != NULL && depth++ < 8) {
		dom_node_type t;
		dom_html_element_type tag;
		const css_computed_style *st;
		dom_node *up = NULL;

		if (box_for_node(cur) != NULL)
			break;
		if (dom_node_get_node_type(cur, &t) != DOM_NO_ERR ||
		    t != DOM_ELEMENT_NODE)
			break;
		if (dom_html_element_get_tag_type((dom_html_element *) cur,
				&tag) != DOM_NO_ERR ||
		    tag == DOM_HTML_ELEMENT_TYPE_TEMPLATE ||
		    tag == DOM_HTML_ELEMENT_TYPE_STYLE ||
		    tag == DOM_HTML_ELEMENT_TYPE_LINK)
			break;
		if (tag == DOM_HTML_ELEMENT_TYPE__UNKNOWN) {
			dom_string *nm = NULL;
			bool svg = false;

			if (dom_node_get_node_name(cur, &nm) == DOM_NO_ERR &&
			    nm != NULL) {
				svg = strcasecmp(dom_string_data(nm),
						 "svg") == 0;
				dom_string_unref(nm);
			}
			if (svg)
				break;
		}

		html_unboxed_style_drop(cur);
		st = html_computed_style_for_node(cur);
		if (st != NULL &&
		    css_computed_display(st, false) == CSS_DISPLAY_NONE) {
			hidden = true;
			break;
		}

		if (dom_node_get_parent_node(cur, &up) != DOM_NO_ERR)
			up = NULL;
		dom_node_unref(cur);
		cur = up;
	}
	if (cur != NULL)
		dom_node_unref(cur);
	return hidden;
}

static bool html_kos_inc_appendable(html_content *c, dom_node *n)
{
	dom_node_type nt;
	struct box *pb, *ch;
	int budget = 4000;
	bool anchor_ok = false;

	nsk_appno_reason = 0;
	nsk_appno_extra[0] = '\0';

	if (dom_node_get_node_type(n, &nt) != DOM_NO_ERR ||
	    nt != DOM_ELEMENT_NODE) {
		nsk_appno_reason = 1;
		return false;
	}

	/* A node that has a box is the splice path's business, not this one. */
	if (box_for_node(n) != NULL) {
		nsk_appno_reason = 2;
		return false;
	}

	/* Inside an inline <svg>: the <svg> is ONE replaced box whose picture
	 * is the serialised subtree (nsk_box_svg), and its descendants never
	 * get boxes of their own. Its box has no children, so every test
	 * below passed for a noted <path> (boxless, parent boxed) and it was
	 * built as a stray inline under the <svg> block -- which the tail
	 * check refuses (REBOXINC bail site=413), and the refusal is a
	 * whole-document re-box. tailwindcss.com animates its icons' strokes
	 * with framer-motion (pathLength/pathOffset attributes, ~5 times a
	 * second), so the page visibly rebuilt itself over and over: 82 full
	 * re-boxes, 1160 `BUILT <path>`. Let the climb find the <svg> instead:
	 * rebuilding it re-serialises the picture, which is what the mutation
	 * changes. */
	if (html_kos_node_under_svg(n)) {
		nsk_appno_reason = 8;
		return false;
	}

	/* Find where the node's box goes: before the box of the first
	 * following sibling that has one (Polymer's dom-repeat stamps rows
	 * BEFORE its anchor, so an append is almost never a tail append),
	 * or at the tail if nothing that follows renders. Anything rendered
	 * in between that has no box yet is another fresh insertion in the
	 * same batch -- built by its own target, so the anchor is taken
	 * again at BUILD time, when its box exists. */
	pb = html_kos_inc_append_parent(c, n);
	if (pb == NULL || html_kos_inc_safe_box(pb) == false) {
		nsk_appno_reason = 4;
		snprintf(nsk_appno_extra, sizeof(nsk_appno_extra), "t%d",
			 pb == NULL ? -1 : (int) pb->type);
		return false;
	}

	/* The append parent must be the DIRECT parent's own box. The search
	 * above skips boxless ancestors by design -- it mirrors where the
	 * converter appends a tail -- but a boxless ancestor between them
	 * means the node is NOT rendered: its parent is display:none, or a
	 * <template>, or under <head>. Building it anyway hangs it under the
	 * nearest ancestor that does have a box. That put Polymer's hidden
	 * icon sprite (an 8 KB <svg style="position:absolute;width:0">
	 * of <symbol>s, no intrinsic size) on youtube's search page as an
	 * 800x600 block, until a click's full re-box took it away. The
	 * climb-and-rebuild path handles these correctly by resolving to the
	 * nearest boxed ancestor and re-deriving display:none from there;
	 * this path may only take a node whose place is proven. */
	{
		dom_node *parent = NULL;
		struct box *pbox = NULL;

		if (dom_node_get_parent_node(n, &parent) == DOM_NO_ERR &&
		    parent != NULL) {
			pbox = box_for_node(parent);
			dom_node_unref(parent);
		}
		if (pbox == NULL || pbox != pb ||
		    html_kos_inc_box_live(c, pbox) == false) {
			nsk_appno_reason = 7;
			snprintf(nsk_appno_extra, sizeof(nsk_appno_extra),
				 "pb=%s t=%d live=%d",
				 pbox == NULL ? "null" :
				 pbox == pb ? "same" : "other",
				 pbox == NULL ? -1 : (int) pbox->type,
				 pbox == NULL ? -1 :
				 (int) html_kos_inc_box_live(c, pbox));
			return false;
		}
	}
	if (html_kos_inc_anchor(c, n, pb, &anchor_ok) == NULL &&
	    anchor_ok == false) {
		nsk_appno_reason = 3;
		return false;
	}

	/* The append parent must already be all-block. A box spliced in at
	 * the tail of an INLINE formatting context has to break the line,
	 * which is box_normalise()'s job and not pointer surgery's -- and
	 * the box the conversion builds there is itself inline, which the
	 * tail check below then rejects anyway. This is what youtube's
	 * icons are: a SPAN.yt-icon-shape stamped into a <yt-icon>.
	 * Dropping this guard as "redundant" cost every icon on the page.
	 *
	 * REVERTED 2026-08-28. It was replaced by a predictor -- one style
	 * selection deciding whether the box the conversion WOULD build is
	 * block-level, so an insertion straight into <body> need not climb
	 * and rebuild the document. That is a 4x cut in re-box cost on
	 * youtube and it renders the consent dialog in the wrong place:
	 * <tp-yt-paper-dialog> came out at (viewport/2, viewport/2), which
	 * is where a site puts a box it has just measured as 0x0. The
	 * re-boxes this removes were load-bearing -- something in the
	 * dialog's subtree only got its geometry from the wider rebuild
	 * that used to happen, and Polymer measures before that now.
	 * Correct first: back to the blanket refusal until the missing
	 * rebuild is identified. */
	for (ch = pb->children; ch != NULL; ch = ch->next) {
		if (ch->type == BOX_INLINE_CONTAINER) {
			nsk_appno_reason = 5;
			return false;
		}
	}

	if (html_kos_inc_subtree_boxless(n, &budget) == false) {
		nsk_appno_reason = 6;
		snprintf(nsk_appno_extra, sizeof(nsk_appno_extra), "b%d",
			 budget);
		return false;
	}

	return true;
}

/* How the text-patch path did, for the F12 dump. */
unsigned int nsk_textpatch_ok, nsk_textpatch_same, nsk_textpatch_width;

/* The text patch's proof without a current cache entry. The
 * DOMSubtreeModified that follows `el.innerHTML = x` retires el's entry
 * as if el had moved, so on websdr.org's S-meter readout (rewritten ~5
 * times a second) the patch never applied, and each digit rebuilt
 * DIV#wfcontainer and repainted the panel below it. Select el afresh
 * against its parent's style and compare: computed styles are interned,
 * so the same selection is the same pointer. */
static bool html_kos_text_patch_style_same(html_content *c, dom_node *el,
		struct box *eb)
{
	const css_computed_style *ps = box_parent_style_for_node(el);
	css_select_results *fresh;
	bool same = true;
	int i;

	if (eb->styles == NULL || ps == NULL)
		return false;

	fresh = html_box_get_style(c, ps, c->unit_len_ctx.root_style, el,
			false);
	if (fresh == NULL)
		return false;

	for (i = 0; i < CSS_PSEUDO_ELEMENT_COUNT; i++) {
		if (fresh->styles[i] != eb->styles->styles[i]) {
			same = false;
			break;
		}
	}
	css_select_results_destroy(fresh);
	return same;
}

/**
 * Apply a text-only change in place, if that is all the note is about.
 *
 * `span.innerHTML = count` on a counter, a clock, a score: the element ends
 * up with one text child, its box tree already holds exactly one BOX_TEXT
 * for it, and the new text is set in the same font. When the new text also
 * measures the SAME WIDTH as the old -- which for a run of digits it does,
 * digits being tabular in every font this port ships -- nothing about the
 * layout can move: swap the string in the text box, repaint the box, done.
 * The alternative was what every such element cost before: an incremental
 * splice of the nearest block, followed by a REFORMAT of the whole document
 * (layout is not incremental), which on gameLive laid out the 10000-cell
 * grid beside the counter, ~250 ms, plus a full repaint, per generation --
 * for three digits.
 *
 * The proof that only the text moved: the element's own style-cache entry
 * is CURRENT. Every path that can change the element's selection -- its
 * attributes, an ancestor's, a sheet, a hover -- retires that entry first;
 * a child text node coming or going does not. Without an entry, a fresh
 * selection equal to the box's style proves it instead.
 *
 * Refused (returns false, and the note takes the normal path) for anything
 * the box tree could not represent as "same box, new string": whitespace in
 * the new text (the collapsing rules would apply), a text-transform, a
 * text box that was split across lines, an element whose boxes are not the
 * one-text-box shape, or a width that changed.
 *
 * \return true if the change is now fully on screen and the note is spent
 */
static bool html_kos_text_patch(html_content *c, dom_node *note)
{
	dom_node *el = NULL, *child = NULL, *next = NULL;
	dom_node_type type;
	dom_string *data = NULL;
	struct box *eb, *tb = NULL;
	const char *s;
	size_t len, i;
	plot_font_style_t fstyle;
	int width = 0;
	char *copy;
	bool ok = false;

	if (c->layout == NULL || c->font_func == NULL ||
	    dom_node_get_node_type(note, &type) != DOM_NO_ERR)
		return false;

	/* The element whose text this is: the note may be the text node
	 * itself (an insertion notes what was inserted) or its parent (the
	 * SubtreeModified that follows). */
	if (type == DOM_TEXT_NODE) {
		if (dom_node_get_parent_node(note, &el) != DOM_NO_ERR ||
		    el == NULL)
			return false;
	} else if (type == DOM_ELEMENT_NODE) {
		el = dom_node_ref(note);
	} else {
		return false;
	}

	/* Exactly one child, a text node. */
	if (dom_node_get_first_child(el, &child) != DOM_NO_ERR ||
	    child == NULL)
		goto out;
	if (dom_node_get_node_type(child, &type) != DOM_NO_ERR ||
	    type != DOM_TEXT_NODE)
		goto out;
	if (dom_node_get_next_sibling(child, &next) != DOM_NO_ERR ||
	    next != NULL)
		goto out;

	/* Its box tree is one text box, in the inline shape
	 * ([INLINE] [TEXT] [INLINE_END]) or the block shape
	 * (BLOCK > INLINE_CONTAINER > TEXT). */
	eb = box_for_node(el);
	if (eb == NULL || eb->style == NULL ||
	    html_kos_inc_box_live(c, eb) == false)
		goto out;

	if (eb->type == BOX_INLINE) {
		if (eb->inline_end == NULL || eb->next == NULL ||
		    eb->next->type != BOX_TEXT ||
		    eb->next->next != eb->inline_end)
			goto out;
		tb = eb->next;
	} else if (eb->type == BOX_BLOCK || eb->type == BOX_TABLE_CELL ||
		   eb->type == BOX_INLINE_BLOCK) {
		struct box *ic = eb->children;

		if (ic == NULL || ic != eb->last ||
		    ic->type != BOX_INLINE_CONTAINER ||
		    ic->children == NULL || ic->children != ic->last ||
		    ic->children->type != BOX_TEXT)
			goto out;
		tb = ic->children;
	} else {
		goto out;
	}

	if (tb->style != eb->style || tb->text == NULL || tb->object != NULL)
		goto out;

	/* The element's own selection has not moved. */
	if (html_style_cache_entry_current(c, el) == false &&
	    html_kos_text_patch_style_same(c, el, eb) == false)
		goto out;

	/* A space around the old text was taken off the box and recorded as a
	 * `space` on it (trailing) or on the box before it (leading), and the
	 * new text is required to have none -- so a box carrying either would
	 * keep rendering a gap the new text does not call for. Rare (the text
	 * has to have been written with whitespace around it in the source)
	 * and cheap to refuse. */
	if (tb->space != 0 || (tb->prev != NULL && tb->prev->space != 0))
		goto out;

	/* Only text the construction rules would pass through untouched:
	 * no whitespace to collapse or strip, no case to transform, and a
	 * white-space value under which that holds. */
	if (css_computed_text_transform(eb->style) != CSS_TEXT_TRANSFORM_NONE)
		goto out;
	{
		enum css_white_space_e ws = css_computed_white_space(eb->style);

		if (ws != CSS_WHITE_SPACE_NORMAL && ws != CSS_WHITE_SPACE_NOWRAP)
			goto out;
	}

	if (dom_node_get_text_content(child, &data) != DOM_NO_ERR ||
	    data == NULL)
		goto out;
	s = dom_string_data(data);
	len = dom_string_byte_length(data);
	if (len == 0)
		goto out;
	for (i = 0; i < len; i++) {
		unsigned char ch = (unsigned char) s[i];

		if (ch <= ' ' || ch == 0x7f)
			goto out;
	}

	/* Same text already (the second note for one change) is a no-op
	 * success. */
	if (tb->length == len && memcmp(tb->text, s, len) == 0) {
		nsk_textpatch_same++;
		ok = true;
		goto out;
	}

	/* Same width, or nothing else may be assumed. */
	font_plot_style_from_css(&c->unit_len_ctx, tb->style, &fstyle);
	if (c->font_func->width(&fstyle, s, len, &width) != NSERROR_OK ||
	    width != tb->width) {
		nsk_textpatch_width++;
		goto out;
	}

	copy = talloc_strndup(c->bctx, s, len);
	if (copy == NULL)
		goto out;

	/* Swap the string; the old one stays in bctx like every superseded
	 * box does. Point the text node's registration at this box so a
	 * range or a search that starts from the node still finds it. */
	tb->text = copy;
	tb->length = len;
	box_text_reregister(c, child, tb);

	html__redraw_a_box(c, tb);
	nsk_textpatch_ok++;
	ok = true;

out:
	if (data != NULL)
		dom_string_unref(data);
	if (next != NULL)
		dom_node_unref(next);
	if (child != NULL)
		dom_node_unref(child);
	if (el != NULL)
		dom_node_unref(el);
	return ok;
}

/* Try to satisfy the pending re-box by rebuilding only the noted subtrees.
 * Returns true when it did (reformat and redraw included); false means
 * "run the full re-box", with the box tree still consistent enough for the
 * full rebuild to take over (it discards the whole tree anyway). */
static bool html_kos_reconvert_incremental(html_content *c, bool sync)
{
	struct {
		dom_node *node;	/* rebuild root (borrowed from snapshot) */
		struct box *oldbox;
	} tgt[NSK_KOS_INC_CAP];
	dom_node *snap[NSK_KOS_INC_CAP];
	int snap_n = 0, tn = 0;
	uint64_t ms0 = 0, ms1 = 0;
	bool ok = true;
	int i, j, pass;
	bool deferred[NSK_KOS_INC_CAP];
	/* HUNTING (44k selections for a 12.6k-element document, i.e. 3.5 per
	 * element per load). The style-cache flush was cut fourfold and the
	 * count did not move, so the misses are elements being selected for
	 * the FIRST time -- which means subtrees are being rebuilt again and
	 * again. `sel=` is how many selections this splice cost, `repeat=` how
	 * many of its targets were already rebuilt by a recent one. */
	extern unsigned int nsk_select_calls;
	unsigned int sel0 = 0;
	int repeat = 0;
	int spliced = 0;
	int renote = 0;
	/* The note that produced tgt[0], for the REBOXINC line. A target
	 * says what was rebuilt; only the note says WHY, and the widest
	 * ones -- a whole-document rebuild -- never carried an APPNO
	 * line: that log is gated on the appendable check refusing for
	 * an interesting reason, and a note on an element that already
	 * HAS a box exits before any of them. So a full re-box looked
	 * like <BODY> deciding to rebuild itself. */
	char firstnote[72] = "";
	int firstnote_r = -1;

	if (c->kos_inc_all || (c->kos_inc_n == 0 && c->kos_removed_n == 0) ||
	    c->layout == NULL || c->kos_ever_had_layout == false ||
	    c->document == NULL) {
		/* Why the incremental path declined BEFORE it looked at any
		 * target. Post-load on bbc.com every re-box is full and yet
		 * neither `bail` nor more than a couple of INCALL lines
		 * appear, so the refusal is happening here and the reason
		 * matters: `all` is a vetoing scheduler, `nonotes` means the
		 * re-box was asked for by something that never recorded an
		 * element at all. */
		{ extern void nsk_log(const char *); static int budget = 150;
		  if (budget > 0) { budget--; char b[120];
			snprintf(b, sizeof(b),
				 "REBOXINC skip %s (n=%d layout=%d ever=%d "
				 "why=%.20s)\n",
				 c->kos_inc_all ? "all" : "nonotes",
				 c->kos_inc_n, (int) (c->layout != NULL),
				 (int) c->kos_ever_had_layout, nsk_inc_why);
			nsk_log(b); } }
		return false;
	}

	nsu_getmonotonic_ms(&ms0);
	sel0 = nsk_select_calls;

	/* Take ownership of the notes: new mutations arriving from the
	 * conversion's own side effects must start a fresh list. */
	snap_n = c->kos_inc_n;
	for (i = 0; i < snap_n; i++) {
		snap[i] = c->kos_inc[i];
		deferred[i] = false;
	}
	c->kos_inc_n = 0;

	/* Queued removal splices first, before any conversion this pass may
	 * run: take each removed subtree's box out of the tree in place.
	 * The honesty of this was decided at event time (nobody's style was
	 * convicted, the shape allows plain pointer surgery -- see
	 * html_kos_removal_splice_queue()); here the box may still have
	 * been overtaken by a rebuild in between, in which case it is no
	 * longer live and there is nothing left to unlink. */
	for (i = 0; i < c->kos_removed_n; i++) {
		dom_node *rn = c->kos_removed[i];
		dom_node *rp = c->kos_removed_parent[i];
		struct box *rb = box_for_node(rn);

		if (rb != NULL && rb->parent != NULL &&
		    html_kos_inc_box_live(c, rb)) {
			void *old = NULL;

			/* The deferred :has recheck: the node is detached
			 * now, so a fresh selection of the parent sees the
			 * post-removal world -- the comparison the event
			 * handler could not make. Unchanged: the splice is
			 * the whole answer. Changed (or no baseline): the
			 * box still goes -- the removal is visually certain
			 * -- and the parent is noted for the restyle its
			 * :has flip needs, one debounce later. */
			if (rp != NULL &&
			    html_style_cache_recheck(c, rp) == false) {
				html_kos_inc_note(c, rp);
				renote++;
				{ extern void nsk_log(const char *);
				  static int budget = 40;
				  if (budget > 0) { budget--; char lb[104];
					char d[72];

					nsk_rebox_target_desc(rp, d,
							      sizeof(d));
					snprintf(lb, sizeof(lb),
						 "REMSPLICE restyle <%s>\n",
						 d);
					nsk_log(lb); } }
			}

			html_kos_inc_park_objects(c, rb);
			html_kos_inc_unlink_iframes(c, rb);
			/* Repaint region and minmax while the geometry is
			 * still on the box. */
			html_kos_dirty_note_box(c, rb);
			html_kos_inc_dirty_minmax(rb->parent);
			html_kos_inc_retire(c, html_kos_inc_unlink(rb));
			/* The node keeps no claim on the unlinked box: a
			 * reinsertion must select and build afresh. */
			dom_node_set_user_data(rn,
				corestring_dom___ns_key_box_node_data,
				NULL, NULL, &old);
			spliced++;
		}
		if (rp != NULL)
			dom_node_unref(rp);
		dom_node_unref(rn);
	}
	c->kos_removed_n = 0;
	if (renote > 0) {
		/* The notes above landed on the NEXT pass's list (this one
		 * snapshotted already); make sure that pass is coming. */
		nsk_inc_why = "removed-restyle";
		html_kos_schedule_reconvert_flavour(c, false, true);
	}

	/* Notes that are only a text change are applied in place and spent
	 * here, before any of them can resolve to a rebuild target -- see
	 * html_kos_text_patch(). If that empties the list there is nothing
	 * to rebuild and nothing to reformat: the patch repainted its box. */
	for (i = 0, j = 0; i < snap_n; i++) {
		if (html_kos_text_patch(c, snap[i])) {
			dom_node_unref(snap[i]);
			continue;
		}
		snap[j++] = snap[i];
	}
	snap_n = j;
	if (snap_n == 0 && spliced == 0) {
		nsu_getmonotonic_ms(&ms1);
		c->kos_last_reconvert_cost_ms = ms1 - ms0;
		{ extern void nsk_log(const char *); static int budget = 60;
		  if (budget > 0) { budget--;
			nsk_log("REBOXINC textpatch only\n"); } }
		return true;
	}

	/* Resolve each dirty element to a rebuild target: the nearest
	 * ancestor-or-self whose box the splice can stand on.
	 *
	 * Two passes. A note whose unboxed parent is ALSO noted is deferred:
	 * if the parent's resolution ends up covering it (a target on the
	 * parent or above), it is redundant and dropped; if not -- the
	 * parent's note went nowhere, as happens when it was already built
	 * empty in an earlier run and this batch brings its contents -- it
	 * is resolved on its own in the second pass. Dropping on the mere
	 * presence of the parent's note lost every icon in youtube's guide:
	 * the four entries had been built in place with 9 selections each,
	 * and the yt-icons that came next were dropped against notes that
	 * resolved to nothing. */
	for (pass = 0; pass < 2 && ok; pass++)
	for (i = 0; i < snap_n && ok; i++) {
		dom_node *r;
		bool detached = false;

		if (pass == 0 ? deferred[i] : !deferred[i])
			continue;
		if (pass == 1) {
			bool covered = false;

			for (j = 0; j < tn; j++) {
				if (tgt[j].node == snap[i] ||
				    html_kos_dom_is_ancestor(tgt[j].node,
						snap[i])) {
					covered = true;
					break;
				}
			}
			if (covered) {
				extern void nsk_log(const char *);
				static int budget = 4000;

				if (budget > 0) { budget--; char b[200], d1[72], d2[72];
					nsk_rebox_target_desc(snap[i], d1, sizeof(d1));
					nsk_rebox_target_desc(tgt[j].node, d2, sizeof(d2));
					snprintf(b, sizeof(b), "COVERED <%s> by <%s>%s",
						 d1, d2, "\n");
					nsk_log(b); }
				continue;
			}
		}
		r = dom_node_ref(snap[i]);
		/* A freshly inserted node can be BUILT and left at the tail
		 * where the conversion puts it; only when that cannot be
		 * proved does the walk climb to a parent to rebuild. */
		bool fresh = html_kos_inc_appendable(c, r);

		int appno_r = fresh ? 0 : nsk_appno_reason;
		char appno_extra[48], appno_desc[72];

		snprintf(appno_extra, sizeof(appno_extra), "%s",
			 nsk_appno_extra);
		if (appno_r > 2)
			nsk_rebox_target_desc(r, appno_desc,
					      sizeof(appno_desc));
		else
			appno_desc[0] = '\0';

		/* A fresh node whose PARENT has no box either. Two very
		 * different situations wear the same look:
		 *
		 *   - the parent is display:none / unrendered: the node is
		 *     invisible, and the climb below resolves that honestly
		 *     by rebuilding from the nearest boxed ancestor;
		 *   - the parent is itself FRESH -- Polymer stamps a row and
		 *     fills it in the same batch, so the row and every child
		 *     arrive as separate notes with no box between them.
		 *     Then this note is already COVERED by the parent's:
		 *     whatever the parent resolves to (a build in place, or a
		 *     climb) rebuilds this subtree with it. Climbing instead
		 *     lands on the boxed grandparent, and the dedup then
		 *     throws the parent's exact target away in favour of that
		 *     wider one -- which is how DIV#contents came back to
		 *     17792 selections (2974 of 2982 APPNO r=7 were this).
		 *
		 * Tell them apart by the note list itself: an unboxed
		 * ancestor that is NOTED is the second case. Drop the note. */
		if (fresh == false && appno_r == 7) {
			dom_node *a = NULL;
			bool covered = false;

			if (dom_node_get_parent_node(r, &a) != DOM_NO_ERR)
				a = NULL;
			while (a != NULL && covered == false &&
			       box_for_node(a) == NULL) {
				dom_node *up = NULL;

				for (j = 0; j < snap_n; j++) {
					if (snap[j] == a) {
						covered = true;
						break;
					}
				}
				if (covered)
					break;
				if (dom_node_get_parent_node(a, &up) !=
						DOM_NO_ERR)
					up = NULL;
				dom_node_unref(a);
				a = up;
			}
			if (a != NULL)
				dom_node_unref(a);

			if (covered && pass == 0) {
				deferred[i] = true;
				dom_node_unref(r);
				continue;
			}
		}

		/* Nothing on screen depends on it, now or before: same as
		 * a detached note, dropped below. */
		if (fresh == false && html_kos_note_unrendered(c, r)) {
			extern void nsk_log(const char *);
			static int budget = 40;

			if (budget > 0) { budget--; char b[120];
				snprintf(b, sizeof(b), "UNRENDERED <%s>\n",
					 appno_desc[0] != '\0' ? appno_desc : "?");
				nsk_log(b); }
			dom_node_unref(r);
			r = NULL;
			detached = true;
		}

		while (r != NULL && fresh == false) {
			struct box *b = box_for_node(r);
			dom_node *p = NULL;

			if (b != NULL && html_kos_inc_safe_box(b) &&
			    b->parent != NULL &&
			    b->parent->type != BOX_INLINE_CONTAINER &&
			    html_kos_inc_box_live(c, b)) {
				/* A node that has been taken OUT of the tree
				 * can still carry a live-looking box: the
				 * removal is noted on its old parent, and
				 * that note may be queued behind this one.
				 * Rebuilt in place it would be built as a
				 * ROOT (no parent node) -- box_is_root()
				 * answers yes -- and publish its style as the
				 * document's root style. Treat it as what it
				 * is: detached, nothing on screen. */
				if (dom_node_get_parent_node(r, &p) !=
						DOM_NO_ERR)
					p = NULL;
				if (p == NULL) {
					detached = true;
					dom_node_unref(r);
					r = NULL;
					break;
				}
				dom_node_unref(p);
				p = NULL;
				break;	/* r/b is the target */
			}

			/* Climb. Running out of parents means no safe target
			 * exists (the root element's parent is #document,
			 * whose box_for_node is NULL, so the walk ends by
			 * failing the element checks and running dry). */
			if (dom_node_get_parent_node(r, &p) != DOM_NO_ERR)
				p = NULL;
			dom_node_unref(r);
			r = p;
			if (r != NULL) {
				dom_node_type rt;
				dom_html_element_type rtag;

				/* Under <head>: a <script>/<link>/<meta> whose
				 * attributes a loader writes. Nothing rendered
				 * lives there, and the climb would otherwise
				 * run up to #document and buy a full re-box
				 * -- 4 of the 11 that were left on youtube's
				 * search results. Same as detached. */
				if (dom_node_get_node_type(r, &rt) ==
						DOM_NO_ERR &&
				    rt == DOM_ELEMENT_NODE &&
				    dom_html_element_get_tag_type(
					(dom_html_element *) r, &rtag) ==
						DOM_NO_ERR &&
				    rtag == DOM_HTML_ELEMENT_TYPE_HEAD) {
					detached = true;
					dom_node_unref(r);
					r = NULL;
					break;
				}

				/* And under a boxless child of the root: the
				 * <browser-font-size> probe airbnb appends
				 * to <html>, which carries a <template> of
				 * its own. The note is on the template, so
				 * neither the note-time nor the
				 * resolution-time test on the noted node
				 * itself sees it -- only the climb does,
				 * on its way past. Without this the walk
				 * runs on to #document and buys a full
				 * re-box: `INCDRY TEMPLATE:nobox
				 * BROWSER-FONT-S:nobox HTML:noparent`, 5 of
				 * a load's 6 remaining dry climbs. */
				if (html_kos_note_is_boxless_root_child(r)) {
					detached = true;
					dom_node_unref(r);
					r = NULL;
					break;
				}

				if (dom_node_get_node_type(r, &rt) !=
						DOM_NO_ERR ||
				    rt != DOM_ELEMENT_NODE) {
					/* A shadow root's content fragment:
					 * the climb continues from the
					 * template, which is where the flat
					 * tree hangs the fragment. */
					dom_node *tmpl =
						html_kos_fragment_template(r);

					if (tmpl != NULL) {
						dom_node_unref(r);
						r = tmpl;
						continue;
					}

					/* The chain ended at something that
					 * is not an element. #document means
					 * the note IS in the tree and no box
					 * could carry it (an attribute on
					 * <html>, say): a full re-box is the
					 * honest answer. Anything else -- a
					 * DocumentFragment, or the top of a
					 * detached subtree -- means the note
					 * was for something not rendered. */
					detached = rt != DOM_DOCUMENT_NODE;
					dom_node_unref(r);
					r = NULL;
				}
			} else {
				detached = true;
			}
		}

		/* The note-time filter asks whether a node is a boxless child
		 * of the root. It misses the common case, because a loader
		 * builds its <script> off-tree -- createElement, set src,
		 * THEN append to <html> -- so at note time the node has no
		 * parent at all and the question cannot be answered. By here
		 * the parent is final, so ask again: 5 of a load's 10 dry
		 * climbs are that script (`INCDRY SCRIPT:nobox
		 * HTML:noparent`), and between them they bought 4600
		 * selections of full rebuild. */
		if (r == NULL && detached == false &&
		    html_kos_note_is_boxless_root_child(snap[i]))
			detached = true;

		/* A note for a subtree that is not in the document: a script
		 * building a widget off-tree, setting attributes on it as it
		 * goes. Nothing on screen depends on it until it is inserted,
		 * and the insertion notes the real parent. Dropping it is
		 * exact; failing over to a full re-box (which is what this did
		 * before) was 700-1500 ms of rebuilding for no visible
		 * change. */
		if (r == NULL && detached) {
			extern void nsk_log(const char *);
			static int budget = 4000;

			if (budget > 0) { budget--; char b[160], d1[72];
				nsk_rebox_target_desc(snap[i], d1, sizeof(d1));
				snprintf(b, sizeof(b), "DETACHED <%s>%s", d1, "\n");
				nsk_log(b); }
			continue;
		}

		if (r == NULL) {
			/* HUNTING (rozetka, 143 re-boxes of which 120 are
			 * synchronous): a full rebuild costs 800-2580ms here
			 * and an incremental splice 0-60ms, so what matters is
			 * how often this climb runs dry -- 95 times out of
			 * 143. Walk the SAME chain again and say which test
			 * refused at each level, so the answer is a measured
			 * reason rather than a guess. Only on failure, and
			 * budgeted. */
			extern void nsk_log(const char *);
			static int budget = 25;

			if (budget > 0) {
				dom_node *q = dom_node_ref(snap[i]);
				char line[400];
				size_t at = 0;
				int lvl = 0;

				budget--;
				at += snprintf(line + at, sizeof(line) - at,
					       "INCDRY ");
				while (q != NULL && lvl < 7 &&
				       at < sizeof(line) - 60) {
					struct box *b = box_for_node(q);
					dom_string *nm = NULL;
					dom_node *up = NULL;

					dom_node_get_node_name(q, &nm);
					at += snprintf(line + at,
						sizeof(line) - at,
						"%.14s:%s ",
						nm != NULL ?
						  dom_string_data(nm) : "?",
						b == NULL ? "nobox" :
						(!html_kos_inc_safe_box(b) ?
						  "type" :
						 (b->parent == NULL ? "noparent" :
						  (b->parent->type ==
						   BOX_INLINE_CONTAINER ?
						   "inlinecont" :
						   (!html_kos_inc_box_live(c, b) ?
						    "stale" : "OK?")))));
					if (nm != NULL)
						dom_string_unref(nm);
					if (dom_node_get_parent_node(q, &up) !=
							DOM_NO_ERR)
						up = NULL;
					dom_node_unref(q);
					q = up;
					lvl++;
				}
				if (q != NULL)
					dom_node_unref(q);
				snprintf(line + at, sizeof(line) - at, "\n");
				nsk_log(line);
			}

			nsk_rebox_bail = 10;
			ok = false;
			break;
		}

		if (tn == 0) {
			nsk_rebox_target_desc(snap[i], firstnote,
					      sizeof(firstnote));
			firstnote_r = appno_r;
		}

		if (appno_r > 2) {
			extern void nsk_log(const char *);
			static int budget = 3000;

			if (budget > 0) { budget--; char b[220], tdesc[72];

				nsk_rebox_target_desc(r, tdesc, sizeof(tdesc));
				snprintf(b, sizeof(b),
					 "APPNO r=%d %s <%s> -> <%s>\n",
					 appno_r, appno_extra, appno_desc,
					 tdesc);
				nsk_log(b);
			}
		}

		/* Dedup against already-resolved targets. */
		for (j = 0; j < tn; j++) {
			if (tgt[j].node == r ||
			    html_kos_dom_is_ancestor(tgt[j].node, r)) {
				dom_node_unref(r);
				r = NULL;
				break;
			}
		}
		if (r == NULL)
			continue;
		for (j = 0; j < tn; j++) {
			if (html_kos_dom_is_ancestor(r, tgt[j].node)) {
				dom_node_unref(tgt[j].node);
				tgt[j] = tgt[--tn];
				j--;
			}
		}

		tgt[tn].node = r;	/* owns the ref now */
		/* NULL oldbox marks the build-only case: nothing to replace,
		 * the new box stays where the conversion appends it. */
		tgt[tn].oldbox = fresh ? NULL : box_for_node(r);
		tn++;
		if (fresh) {
			extern void nsk_log(const char *);
			static int budget = 4000;

			if (budget > 0) { budget--; char b[120], d1[72];
				nsk_rebox_target_desc(r, d1, sizeof(d1));
				snprintf(b, sizeof(b), "BUILT <%s>%s", d1, "\n");
				nsk_log(b); }
		}
	}

	if (ok && tn > 0) {
		uint64_t prof_t0 = nsk_prof_begin();
		int nsk_ph = nsk_load_enter(NSK_LOAD_LAYOUT);

		/* The repaint band. html_kos_redraw_band() paints from the
		 * lowest disturbed y to the bottom of the document, and its
		 * only feed was the mutation-time notes -- which mostly
		 * arrive for nodes that have no box yet, so it read INT_MAX
		 * and the band was `full` on 84 of 88 re-boxes on youtube's
		 * search results: 172 rasters of the whole viewport at ~80 ms
		 * each, 20 s of a load, for splices that mostly happened
		 * below the fold. The targets ARE the disturbed subtrees, and
		 * their old boxes still stand at this point: note them. */
		for (i = 0; i < tn; i++) {
			if (tgt[i].oldbox != NULL) {
				html_kos_dirty_note_node(c, tgt[i].node);
			} else {
				/* Nothing of it is on screen yet: the
				 * disturbance starts at the box it will be
				 * appended under. That parent's pixels are
				 * not disturbed, though: the still band adds
				 * the new box's own rect, and a parent that
				 * did move fails the geometry check. */
				nsk_rl_skip = true;
				html_kos_dirty_note_box(c,
					html_kos_inc_append_parent(c,
							tgt[i].node));
				nsk_rl_skip = false;
			}
		}

		c->kos_sync_reconvert = sync;
		c->kos_in_reconvert = true;

		for (i = 0; i < tn && ok; i++) {
			dom_node *r = tgt[i].node;
			struct box *oldbox = tgt[i].oldbox;
			struct box *ap, *pre_last, *newbox;
			struct box *ap2 = NULL, *pre_last2 = NULL;
			void *cctx = NULL;

			ap = html_kos_inc_append_parent(c, r);

			/* That walk is a GUESS: it climbs parentNode, while the
			 * box builder follows the FLAT tree. For a slotted node
			 * the two name different boxes -- ibm.com's Carbon cards
			 * put their whole light DOM through a <slot>, so every
			 * <p> in a card answered one grid box here and was built
			 * under another -- and the tail check below then read
			 * "the conversion built nothing" and bailed to the full
			 * rebuild (REBOXINC bail site=412, 2.5-6 s a time). Same
			 * for a node inside a shadow root, where the climb ends
			 * at the DocumentFragment and answers nothing at all
			 * (site=1).
			 *
			 * When the target already HAS a box, its parent is not a
			 * guess: it is where this same builder put it last time.
			 * Carry both and let the conversion say which it used --
			 * the tail check still has to agree either way, so a node
			 * that really did move keeps taking the full path. */
			if (oldbox != NULL && oldbox->parent != NULL &&
			    oldbox->parent != ap &&
			    html_kos_inc_box_live(c, oldbox->parent)) {
				ap2 = oldbox->parent;
				pre_last2 = ap2->last;
			}

			if (ap == NULL) {
				ap = ap2;
				ap2 = NULL;
				pre_last2 = NULL;
			}
			if (ap == NULL) {
				nsk_rebox_bail = 1; ok = false;
				break;
			}
			pre_last = ap->last;

			if (oldbox != NULL) {
				html_kos_inc_park_objects(c, oldbox);
				html_kos_inc_unlink_iframes(c, oldbox);
			}

			html_kos_inc_cb_ok = false;
			if (dom_to_box_subtree_sync(r, c,
					html_kos_inc_done_cb,
					&cctx) != NSERROR_OK ||
			    html_kos_inc_cb_ok == false) {
				nsk_rebox_bail = 2; ok = false;
				break;
			}

			newbox = box_for_node(r);

			/* Which of the two candidates the builder used. */
			if (ap2 != NULL && newbox != NULL &&
			    newbox->parent == ap2) {
				ap = ap2;
				pre_last = pre_last2;
				ap2 = NULL;
			}

			if (newbox == NULL) {
				/* display:none now -- unless the conversion
				 * scattered children under the parent
				 * (display:contents), in which case only a
				 * full rebuild knows where they belong. Both
				 * candidates have to be quiet: the scatter
				 * could have landed under either. */
				if (ap->last != pre_last ||
				    (ap2 != NULL && ap2->last != pre_last2)) {
					nsk_rebox_bail = 3; ok = false;
					break;
				}
				if (oldbox == NULL)
					continue;	/* built nothing, had
							 * nothing: a
							 * display:none insert */
				html_kos_inc_dirty_minmax(oldbox->parent);
				/* Off the render tree for good, so it is
				 * retired: freed at the next re-box, with
				 * its rasters and its control
				 * back-pointers dropped now. */
				html_kos_inc_retire(c,
					html_kos_inc_unlink(oldbox));
				continue;
			}

			/* A FLOAT never lands directly under ap.
			 *
			 * box_construct wraps a floated element in its own
			 * BOX_FLOAT_LEFT/RIGHT box, so the conversion appends
			 * the WRAPPER somewhere below ap and ap->last never
			 * moves -- which the tail check below reads as "the
			 * conversion built nothing here" and bails to the full
			 * rebuild.  Every update to a floated element paid for
			 * a whole-document re-box: copy.sh/v86 updates its
			 * floated status panel once per emulated tick, so the
			 * emulator ran at ~10 ticks/s with 120 full re-boxes
			 * in a five-minute run and the guest never finished
			 * its BIOS.
			 *
			 * The splice is the same pointer surgery as the
			 * replace path below, one level up: move the new
			 * wrapper in beside the old one and unlink the old.
			 * Position comes from the OLD wrapper, so the float
			 * keeps its place among its siblings, and the float
			 * chaining (next_float/float_children) is rebuilt by
			 * layout, not carried in the tree.
			 *
			 * Deliberately narrow: both sides must be wrappers of
			 * the same side, each holding exactly the one box, and
			 * the old one still linked.  A float that changed side
			 * or gained siblings inside its wrapper still takes
			 * the full path. */
			if (oldbox != NULL &&
			    newbox->parent != NULL && oldbox->parent != NULL &&
			    newbox->parent != oldbox->parent &&
			    oldbox->parent->parent != NULL &&
			    (newbox->parent->type == BOX_FLOAT_LEFT ||
			     newbox->parent->type == BOX_FLOAT_RIGHT) &&
			    newbox->parent->type == oldbox->parent->type &&
			    newbox->parent->children == newbox &&
			    newbox->parent->last == newbox &&
			    oldbox->parent->children == oldbox &&
			    oldbox->parent->last == oldbox) {
				struct box *nw = newbox->parent;
				struct box *ow = oldbox->parent;

				html_kos_inc_unlink(nw);
				box_insert_sibling(ow, nw);
				/* nw was unlinked only to be re-inserted;
				 * ow and everything inside it is gone. */
				html_kos_inc_retire(c, html_kos_inc_unlink(ow));
				html_kos_inc_dirty_minmax(nw->parent);
				if (box_normalise_subtree(newbox, c->layout,
						c) == false) {
					nsk_rebox_bail = 9; ok = false;
					break;
				}
				continue;
			}

			/* Exactly one box, appended at the expected tail, of
			 * a type that is a BLOCK-LEVEL child -- anything
			 * else is beyond what pointer surgery can prove
			 * correct: a float comes wrapped in a fresh inline
			 * container, an inline joins the sibling line box,
			 * and an INLINE_BLOCK -- although a fine rebuild
			 * TARGET -- participates in a LINE, so splicing one
			 * in as a direct block child handed layout_line an
			 * inline-flow box no minmax pass had visited
			 * (b->width == UNKNOWN_WIDTH assert on bbc.com when
			 * React flipped a card block<->inline-block). */
			if (newbox != ap->last || newbox->parent != ap ||
			    newbox->prev != pre_last ||
			    (newbox->type != BOX_BLOCK &&
			     newbox->type != BOX_FLEX &&
			     newbox->type != BOX_GRID &&
			     newbox->type != BOX_TABLE &&
			     newbox->type != BOX_TABLE_CELL)) {
				nsk_bail_ap = ap;
				nsk_bail_new = newbox;
				nsk_bail_aplast = ap->last;
				nsk_bail_newpar = newbox->parent;
				nsk_bail_oldpar = oldbox ? oldbox->parent : NULL;
				nsk_rebox_bail =
					newbox != ap->last ?
						(newbox == oldbox ? 411 :
						 ap->last == pre_last ? 412 :
						 newbox->parent != ap ? 413 : 414) :
					newbox->parent != ap ? 42 :
					newbox->prev != pre_last ? 43 : 44;
				ok = false;
				break;
			}

			/* A table cell is a fine target too (html_kos_inc_safe_box()
			 * has always said so), but the check above refused every one
			 * it built, so a mutation inside a cell ALWAYS bailed to the
			 * full rebuild. On gameLive that was every click on the
			 * control panel: `disabled` on a button, the population count
			 * in a <span> -- both climb to a panel <td> -- and each bought
			 * a rebuild of the 10000-cell grid beside it, plus a full
			 * table layout, at ~1 s a click.
			 *
			 * The swap is only pointer surgery on the row's child list if
			 * the new cell occupies the same grid slots as the old: the
			 * table's column count and the row's cell placement were
			 * computed from those spans at normalise time and are not
			 * revisited here. Anything else (a fresh cell, a changed
			 * span) still takes the full path. */
			if (newbox->type == BOX_TABLE_CELL &&
			    (oldbox == NULL || oldbox->type != BOX_TABLE_CELL ||
			     oldbox->columns != newbox->columns ||
			     oldbox->rows != newbox->rows)) {
				nsk_rebox_bail = 5; ok = false;
				break;
			}
			/* Same slots -- but the slot INDEX lives on the box:
			 * box_normalise_table_row() stored start_column on the
			 * old cell and box_create() zeroed it on the new one, so
			 * a rebuilt second-column cell laid out over column 0
			 * (gameLive: `disabled` on the timer input dropped its
			 * cell onto the label). Carry it over. */
			if (newbox->type == BOX_TABLE_CELL && oldbox != NULL)
				newbox->start_column = oldbox->start_column;

			/* Build-only: the conversion already put the box in
			 * its final place (nothing rendered follows it in the
			 * DOM -- html_kos_inc_appendable() proved that), so
			 * there is nothing to detach and nothing to replace.
			 * The parent still has a new child, so the minmax
			 * pass above it must run again. */
			if (oldbox == NULL) {
				bool aok = false;
				struct box *anchor = html_kos_inc_anchor(c, r,
						ap, &aok);

				if (aok == false || anchor == newbox) {
					nsk_rebox_bail = 6; ok = false;
					break;
				}
				if (anchor != NULL) {
					/* Off the tail, in before the anchor. */
					ap->last = newbox->prev;
					if (newbox->prev != NULL)
						newbox->prev->next = NULL;
					else
						ap->children = NULL;
					newbox->parent = ap;
					newbox->prev = anchor->prev;
					newbox->next = anchor;
					if (anchor->prev != NULL)
						anchor->prev->next = newbox;
					else
						ap->children = newbox;
					anchor->prev = newbox;
				}
				html_kos_inc_dirty_minmax(ap);
				if (box_normalise_subtree(newbox, c->layout,
						c) == false) {
					nsk_rebox_bail = 7; ok = false;
					break;
				}
				continue;
			}

			/* Detach from the tail... */
			ap->last = newbox->prev;
			if (newbox->prev != NULL)
				newbox->prev->next = NULL;
			else
				ap->children = NULL;
			newbox->prev = NULL;
			newbox->parent = NULL;

			/* ...splice in at the old box's position... */
			box_insert_sibling(oldbox, newbox);
			html_kos_inc_retire(c, html_kos_inc_unlink(oldbox));

			/* The minmax pass must re-visit everything above the
			 * splice, or it never descends into the new boxes. */
			html_kos_inc_dirty_minmax(newbox->parent);

			/* ...and restore the anonymous-box invariants inside
			 * the rebuilt subtree. The parent's own child-list
			 * invariants are untouched: one block-level child
			 * was swapped for another in place. */
			if (box_normalise_subtree(newbox, c->layout,
					c) == false) {
				nsk_rebox_bail = 8; ok = false;
				break;
			}
		}

		nsk_load_leave(nsk_ph);
		nsk_prof_end(NSK_PROF_REBOX, prof_t0);
	} else if (tn == 0 && ok && spliced == 0) {
		/* Every note resolved to nothing. Two ways here: the notes
		 * were all for DETACHED subtrees (dropped above), in which
		 * case nothing rendered has changed and the promised re-box
		 * is a no-op -- the pending flag was cleared by the caller
		 * before it got here, so returning is the whole job. (With
		 * removal splices done this pass, the geometry HAS changed:
		 * skip this shortcut so the reformat below runs.) Or a
		 * dedup emptied the list, which cannot happen (dedup only
		 * removes an entry that a kept one covers). Falling over to
		 * the FULL rebuild for an off-tree edit was 700-1500 ms of
		 * work for a screen that does not change.
		 *
		 * `ok` is what separates those from the third way, which is
		 * not a no-op at all: the climb ran dry (INCDRY) on a note
		 * that IS in the document, so no box could carry it and the
		 * full rebuild is the honest answer -- which is what the
		 * INCDRY site asks for by clearing `ok`. Answering "nothing
		 * to do" there both left the screen stale and, worse, cleared
		 * the pending flag, so the very next geometry read was told
		 * the layout was up to date. support.google.com's language
		 * list is shown by dropping `display:none` from an <ol> and
		 * then measuring its items to place itself: the measurement
		 * came back 0 because the boxes had never been built, and the
		 * widget positioned itself as if the list were empty --
		 * opening downwards off the bottom of the page instead of
		 * upwards over its own button. */
		for (i = 0; i < snap_n; i++)
			dom_node_unref(snap[i]);
		{ extern void nsk_log(const char *); static int budget = 60;
		  if (budget > 0) { budget--; char b[64];
			snprintf(b, sizeof(b), "REBOXINC noop n=%d\n",
				 snap_n);
			nsk_log(b); } }
		return true;
	}

	if (ok && tn > 0) {
		/* Remember what was rebuilt: the sheet append that follows a
		 * mount wave needs exactly these as its notes. */
		for (i = 0; i < c->kos_inc_recent_n; i++)
			dom_node_unref(c->kos_inc_recent[i]);
		c->kos_inc_recent_n = 0;
		for (i = 0; i < tn; i++)
			c->kos_inc_recent[c->kos_inc_recent_n++] =
				dom_node_ref(tgt[i].node);
	}

	for (i = 0; i < tn; i++)
		dom_node_unref(tgt[i].node);
	for (i = 0; i < snap_n; i++)
		dom_node_unref(snap[i]);

	if (!ok) {
		/* Whatever we half-did is irrelevant: the full rebuild
		 * discards the entire box tree. */
		c->kos_in_reconvert = false;
		c->kos_inc_all = true;
		{ extern void nsk_log(const char *); static int budget = 120;
		  if (budget > 0) { budget--; char b[240];
			{
				char td[72];

				td[0] = '\0';
				if (tn > 0)
					nsk_rebox_target_desc(tgt[0].node, td,
							      sizeof(td));
				snprintf(b, sizeof(b),
					 "REBOXINC bail n=%d site=%d tgt=<%s> "
					 "ap=%p/t%d aplast=%p new=%p/t%d "
					 "newpar=%p/t%d oldpar=%p/t%d\n",
					 tn, nsk_rebox_bail, td,
					 (void *) nsk_bail_ap,
					 nsk_bail_ap ? nsk_bail_ap->type : -1,
					 (void *) nsk_bail_aplast,
					 (void *) nsk_bail_new,
					 nsk_bail_new ? nsk_bail_new->type : -1,
					 (void *) nsk_bail_newpar,
					 nsk_bail_newpar ?
						nsk_bail_newpar->type : -1,
					 (void *) nsk_bail_oldpar,
					 nsk_bail_oldpar ?
						nsk_bail_oldpar->type : -1);
			}
			nsk_log(b); } }
		return false;
	}

	nsu_getmonotonic_ms(&ms1);

	/* How many of these targets we have rebuilt lately, and how many
	 * selections this splice cost. */
	for (i = 0; i < tn; i++) {
		if (nsk_rebox_seen_recently(tgt[i].node))
			repeat++;
		nsk_rebox_seen_note(tgt[i].node);
	}

	{ extern void nsk_log(const char *);
	  extern unsigned int nsk_used_ram_kb(void);
	  extern unsigned int nsk_free_ram_kb(void);
	  static int budget = 300;
	  bool from_lca = nsk_rebox_from_lca;

	  nsk_rebox_from_lca = false;
	  if (budget > 0) { budget--; char b[260]; char desc[72];
		int built = 0;

		for (i = 0; i < tn; i++)
			if (tgt[i].oldbox == NULL)
				built++;
		nsk_rebox_target_desc(tn > 0 ? tgt[0].node : NULL,
				      desc, sizeof(desc));
		/* mem/free as on REBOX start, and for the same question --
		 * but this is where a page that re-boxes on a timer actually
		 * spends its life. A settled page took the full path once
		 * and then never again, so the footprint went unsampled for
		 * the whole run that mattered. */
		snprintf(b, sizeof(b),
			 "REBOXINC ok targets=%d built=%d repeat=%d sel=%u "
			 "convert_ms=%u lca=%d unl=%d inval=%u/%u first=<%s> "
			 "note=<%s>/r%d mem=%uK free=%uK\n",
			 tn, built, repeat, nsk_select_calls - sel0,
			 (unsigned int) (ms1 - ms0), (int) from_lca, spliced,
			 nsk_inval_dropped, nsk_inval_kept, desc,
			 firstnote, firstnote_r,
			 nsk_used_ram_kb(), nsk_free_ram_kb());
		nsk_log(b); } }
	/* inval= above is dropped/kept by the structural invalidation since
	 * the previous line; kept is the count this pass did NOT re-select. */
	nsk_inval_dropped = 0;
	nsk_inval_kept = 0;

	/* The shared tail: pool trim, cost stamps, reformat, deferred
	 * redraw. box_conversion_context is already NULL (the sync subtree
	 * conversions cleaned up inline), and success=true takes the
	 * reformat path. */
	html_kos_reconvert_done(c, true);
	c->kos_sync_reconvert = false;

	return true;
}

/* Park every boxed object in the reuse pool and abandon their boxes,
 * ahead of a full rebuild that will free the tree they live in.
 *
 * Two callers: html_kos_reconvert() before its own walk, and
 * html_finish_conversion() when it orphans an async re-box that is
 * part way through building a generation. That walk had already
 * reclaimed pooled objects into ITS boxes (OBJPOOL hit box=...), and
 * the sync conversion that overtook it inherited that half-built
 * generation as prev_bctx and freed it on completion -- while its
 * sever pass only walked the LIVE layout, which those boxes were never
 * under. The next incremental re-box then climbed `o->box->parent`
 * through freed memory: chatgpt.com, page fault in
 * html_kos_inc_park_objects, 2026-09-11. */
void html_kos_park_objects_for_rebuild(html_content *c)
{
	struct content_html_object *obj;

	/* Detach the current image objects into the reuse pool and abandon
	 * their (about-to-be-freed) boxes. html_fetch_object() will re-claim
	 * each loaded object by URL instead of starting a fresh fetch.
	 * Objects retained from earlier generations stay in the pool behind
	 * this one, so currently-boxed objects win the by-URL match. */
	{
		struct content_html_object *keep = NULL;
		struct content_html_object *head = NULL, *tail = NULL;
		struct content_html_object *next;

		obj = c->object_list;
		while (obj != NULL) {
			next = obj->next;

			/* A script-owned image (new Image(), never inserted)
			 * belongs to no box tree, so a re-box has nothing to
			 * say about it. Parking it here would be actively
			 * wrong twice over: nsk_image_object() looks it up
			 * through object_list, so complete/naturalWidth would
			 * answer "nothing loaded" for a picture that is
			 * loaded -- a synchronous re-box happens inside
			 * img.width itself, via the style flush -- and a
			 * fetch still in flight would be released with the
			 * unclaimed half of the pool, losing its load event
			 * for good. */
			if (obj->node != NULL) {
				obj->next = keep;
				keep = obj;
			} else {
				html_kos_unlink_object_box(obj);
				obj->next = NULL;
				if (tail == NULL) {
					head = tail = obj;
				} else {
					tail->next = obj;
					tail = obj;
				}
			}

			obj = next;
		}

		if (tail != NULL) {
			tail->next = c->kos_object_pool;
			c->kos_object_pool = head;
		}

		c->object_list = keep;
		c->num_objects = 0;
		for (obj = keep; obj != NULL; obj = obj->next) {
			c->num_objects++;
		}
	}

	/* The iframe descriptors survive a re-box -- they belong to the
	 * <iframe> elements, which have not moved -- but the boxes they point
	 * at are about to be freed. box_iframe() links each one to its new box
	 * as the walk reaches it; browser_window_sync_iframes(), driven by the
	 * reformat html_kos_reconvert_done() triggers, then takes the fresh
	 * geometry. */
	html_iframes_unlink_boxes(c);
}

static void html_kos_reconvert(html_content *c, bool sync)
{
	struct content_html_object *obj;
	dom_node *root = NULL;
	dom_exception exc;
	content_status status = content__get_status(&c->base);

	/* Only mutations from before the FIRST conversion are picked up for
	 * free. Content status is the wrong gate: a page stays LOADING until
	 * its last image lands (bbc.com: 40+ s), while hydration mutates the
	 * DOM right after DOMContentLoaded -- those changes come after the
	 * initial conversion and were being dropped here, leaving the screen
	 * painting boxes for nodes React had already removed. And it must be
	 * the EVER flag, not had_initial_layout: that one is cleared for the
	 * duration of every re-box, so mutations arriving while one ran were
	 * dropped all over again (the re-box in flight was converting the
	 * PRE-mutation DOM and would never show them). */
	if (status != CONTENT_STATUS_READY && status != CONTENT_STATUS_DONE &&
	    c->kos_ever_had_layout == false &&
	    c->kos_provisional_layout == false &&
	    c->box_conversion_context == NULL) {
		{ extern void nsk_log(const char *); static int budget = 20;
		  if (budget > 0) { budget--;
			nsk_log("REBOXSKIP not-ready\n"); } }
		nsk_dom_trace_always("rebox skip", "not-ready");
		return; /* initial conversion will pick the changes up */
	}

	if (c->box_conversion_context != NULL) {
		{ extern void nsk_log(const char *); static int budget = 20;
		  if (budget > 0) { budget--;
			nsk_log("REBOXSKIP in-flight\n"); } }
		nsk_dom_trace_always("rebox defer", "in-flight");
		/* a conversion is already in flight; try again shortly */
		c->kos_reconvert_pending = true;
		guit->misc->schedule(100, html_kos_reconvert_cb, c);
		return;
	}

	/* Do not re-box while objects are still being fetched: rebuilding the
	 * tree mid-load orphans the in-flight fetches and corrupts the active
	 * fetch count, which is what made images "not finish" or break. Wait
	 * for the page to settle, then re-box. */
	/* There used to be a "wait until no fetch is active" guard here. It
	 * deadlocked the page: one fetch that never completes (a click on
	 * Gitea's archive link leaves one behind, its handler having died on a
	 * missing Headers constructor) pins c->base.active above zero for
	 * good, so every later re-box was postponed by 150ms forever -- and
	 * since a re-box is what asks for the repaint, nothing repainted
	 * either, so the paint-time flush never got a chance to break the
	 * cycle. Clicking a tab in the clone panel did change the DOM and
	 * then simply never appeared on screen.
	 *
	 * The guard existed because a rebuild abandoned in-flight objects and
	 * lost their fetch accounting. That is fixed at the source now: such
	 * an object is parked without a box, survives in the pool, and still
	 * counts itself down when it completes (html_object_callback). Loads
	 * still in their initial conversion are covered by the status check
	 * above, which is the case the guard was really written for. */

	if (c->document == NULL || c->reflowing) {
		{ extern void nsk_log(const char *); static int budget = 20;
		  if (budget > 0) { budget--;
			nsk_log("REBOXSKIP reflowing\n"); } }
		nsk_dom_trace_always("rebox skip", "reflowing");
		return;
	}

	nsk_dom_trace_always("rebox start", sync ? "sync" : "async");
	nsu_getmonotonic_ms(&c->kos_reconvert_started_ms);

	/* This re-box is what an in-place refusal owed; later writes in that
	 * subtree must be tried on their own merits again. */
	html_restyle_inplace_forget();

	/* Whatever the PREVIOUS re-box took out of the tree is safe to free
	 * now: a paint that might have been holding it has long returned, and
	 * nothing reachable names it. */
	html_kos_drain_dead_boxes(c);

	/* The incremental path first: when every request since the last
	 * re-box named its element, rebuilding those subtrees is the whole
	 * job. Falls back to the full rebuild below on anything it cannot
	 * prove safe. */
	if (html_kos_reconvert_incremental(c, sync)) {
		return;
	}

	/* What a FULL rebuild costs in selections, to set against the `sel=`
	 * an incremental splice reports. Read back by the REBOXFULL line at
	 * the end of html_kos_reconvert_done(). */
	{
		extern unsigned int nsk_select_calls;

		nsk_rebox_full_sel0 = nsk_select_calls;
		nsk_rebox_full_active = true;
		{ extern void nsk_selcb_mark(void); nsk_selcb_mark(); }
	}
	{ extern void nsk_log(const char *);
	  extern unsigned int nsk_used_ram_kb(void);
	  extern unsigned int nsk_free_ram_kb(void);
	  /* What the program is HOLDING, as against what it has taken from
	   * the kernel: dlmalloc hands segments back almost never, so a
	   * climbing `mem` is equally a leak and a heap that fragments and
	   * re-grows. `live` is the number that tells them apart. */
	  extern unsigned int nsk_live_kb(void);
	  static int budget = 1000; char b[190];
	  if (budget > 0) { budget--;
		/* mem/free: this process's footprint and the system's free RAM,
		 * both KiB. A page that re-boxes on a timer (gameLive in table
		 * mode) died inside malloc with the system out of RAM; whether
		 * the footprint climbs per re-box is the whole question, and
		 * this is where one re-box's worth of it shows up. */
		snprintf(b, sizeof(b),
		  "REBOX start sync=%d status=%d active=%d lastcost=%d "
		  "mem=%uK live=%uK free=%uK\n",
		  (int) sync, (int) status, (int) c->base.active,
		  (int) c->kos_last_reconvert_cost_ms,
		  nsk_used_ram_kb(), nsk_live_kb(), nsk_free_ram_kb());
		nsk_log(b); } }

	nsu_getmonotonic_ms(&nsk_rebox_full_t0);

	exc = dom_document_get_document_element(c->document, (void *)&root);
	if (exc != DOM_NO_ERR || root == NULL)
		return;

	/* Committed to the full rebuild: it satisfies every note. */
	html_kos_inc_reset(c);

	html_kos_park_objects_for_rebuild(c);

	/* The boxes the conversion is about to build have no geometry until
	 * html_kos_reconvert_done() reformats them: x/y are zero and a float
	 * has no float_container yet. Anything that asks a box where it is
	 * (an object or background-image fetch completing mid-rebuild) would
	 * walk that half-built tree, so re-arm the same gate the initial load
	 * uses. The reformat sets it back to true. */
	c->had_initial_layout = false;

	{
		uint64_t prof_t0 = nsk_prof_begin();
		int nsk_ph = nsk_load_enter(NSK_LOAD_LAYOUT);

		/* dom_to_box_sync() runs the completion inline, so the flag is
		 * live for exactly the callback this call makes. */
		c->kos_sync_reconvert = sync;
		c->kos_in_reconvert = true;
		if ((sync ? dom_to_box_sync : dom_to_box)
				(root, c, html_kos_reconvert_done,
				 &c->box_conversion_context) != NSERROR_OK) {
			c->box_conversion_context = NULL;
			c->kos_in_reconvert = false;
			c->had_initial_layout = true;
			html_kos_drain_object_pool(c);
		}
		c->kos_sync_reconvert = false;
		nsk_load_leave(nsk_ph);
		nsk_prof_end(NSK_PROF_REBOX, prof_t0);
	}

	dom_node_unref(root);
}

static void html_kos_reconvert_cb(void *p)
{
	html_content *c = p;

	/* TEMPORARY (bbcfix stale screen): the scheduled re-box never logged
	 * a start, so trace the callback itself and every early bail. */
	{ extern void nsk_log(const char *); static int budget = 40;
	  if (budget > 0) { budget--; char b[96];
		snprintf(b, sizeof(b), "REBOXCB status=%d inconv=%d reflow=%d\n",
			 (int) content__get_status(&c->base),
			 (int) (c->box_conversion_context != NULL),
			 (int) c->reflowing);
		nsk_log(b); } }

	/* Same rule as the pre-paint flush in html_redraw(): an inline
	 * <style> that is mid-recompile means the sheet set is incomplete,
	 * and a rebuild now would be followed by another the moment the
	 * sheet lands. Its completion schedules that one; wait for it, with
	 * the bound html_css_inline_sheet_inflight() enforces so a sheet
	 * that never finishes cannot park the re-box for good. */
	if (html_css_inline_sheet_inflight(c)) {
		guit->misc->schedule(KOS_INLINE_SHEET_RETRY_MS,
				     html_kos_reconvert_cb, c);
		return;
	}

	c->kos_reconvert_pending = false;
	html_kos_reconvert(c, false);
}

/* FLUSHWHY: why a geometry read did or did not get fresh layout.
 * Throttled by TIME, not by a count: the interesting phase of a real
 * page is minutes in, and a plain budget is spent in the first
 * hundred reads of the parse. */
static void nsk_flushwhy_at(html_content *c, const char *why, uint64_t now)
{
	static uint64_t last;
	extern void nsk_log(const char *);
	extern unsigned int nsk_js_run_seq;
	char b[160];

	if (last != 0 && now - last < 100)
		return;
	last = now;
	snprintf(b, sizeof(b), "FLUSHWHY %s burst=%u reqs=%u runms=%u mut=%u seen=%u run=%u/%u\n",
		 why, (unsigned) c->kos_flush_burst_ms, c->kos_flush_run_reqs,
		 (unsigned) c->kos_flush_run_ms, c->kos_mut_seq,
		 c->kos_flush_seen_mut, c->kos_flush_run_seq, nsk_js_run_seq);
	nsk_log(b);
}

/* The clock is a syscall here, and this sits on the path of EVERY geometry
 * read: cnn.com's 2026-09-04 ResizeObserver sweep made 468k of them in one
 * callback, each paying for a timestamp only to decide it was inside the
 * 100 ms throttle and print nothing. Callers that already hold a `now` pass
 * it; the two that do not are the cold paths. */
static void nsk_flushwhy(html_content *c, const char *why)
{
	uint64_t now = 0;

	nsu_getmonotonic_ms(&now);
	nsk_flushwhy_at(c, why, now);
}

static void html_kos_flush_reconvert_full(html_content *c, bool rate_limit)
{
	bool loop_exempt = false;

	if (c == NULL) {
		return;
	}
	if (c->kos_reconvert_pending == false) {
		/* The commonest answer of all -- nothing is pending, the
		 * layout is current, the read is free -- and until this gate
		 * it was the one that cost a clock syscall per read. The line
		 * says nothing new while the DOM has not moved, so take the
		 * clock only when it has: one `nopend` per document state,
		 * which is every one that was ever worth reading. */
		static unsigned int nopend_mut = ~0u;

		if (c->kos_mut_seq != nopend_mut) {
			nopend_mut = c->kos_mut_seq;
			nsk_flushwhy(c, "nopend");
		}
		return;
	}

	/* A conversion already in flight owns the tree; the scheduled
	 * continuation will finish it. Re-boxing on top of that would leave
	 * two conversions writing the same content. */
	if (c->box_conversion_context != NULL || c->reflowing) {
		nsk_flushwhy(c, "inconv");
		return;
	}

	/* Rate limit. A mutate-then-measure loop -- a rAF animation writing
	 * style and reading offsetHeight every tick -- turns each tick into a
	 * full document re-box through this flush, which is 100% CPU for as
	 * long as the animation runs: bing.com's homepage does exactly that
	 * after load (200 sync re-boxes and counting).
	 *
	 * A time window is the wrong shape for the limit, though. Zero
	 * wall-clock passes between a script's style write and its own read
	 * of the result, so "no re-box within Nms of the last one" answers
	 * EVERY same-tick read from stale layout -- Popper's whole
	 * mutate-position-measure sequence, and every jscheck check shaped
	 * like it, failed exactly there. What separates the interactive
	 * burst from the animation is not the spacing of the reads but their
	 * total: so spend a budget instead. A finite run of sync re-boxes
	 * goes through at full fidelity; once their summed cost exceeds the
	 * budget the flush answers stale, and the budget refills only after
	 * the REQUESTS go quiet -- an animation loop asks again every tick,
	 * so it drains the budget once and never gets it back, while a
	 * menu-open burst is long over before the next one begins. The
	 * pending ASYNC re-box stays scheduled either way, so the DOM change
	 * is never lost, only batched. */
	if (rate_limit) {
		uint64_t now = 0;
		uint64_t quiet = KOS_FLUSH_REFILL_QUIET_MS;

		/* The quiet time that refills the budget scales with what the
		 * budget was spent ON, the same 50%-duty rule the scheduler
		 * applies. A flat 300ms refill assumed the work was cheap:
		 * paypal.com's QR animation runs a remount round every few
		 * seconds, each round's first measurement found a freshly
		 * refilled budget, and one 4s rebuild drained it again -- a
		 * full-fidelity re-box per round, for ever, just rate-limited
		 * enough to look legitimate. After spending 4s of rebuild the
		 * machine now has to be left alone for 4s before geometry
		 * queries buy another one; a page that keeps asking sooner
		 * keeps getting stale answers, which is the budget's whole
		 * point. */
		if (c->kos_flush_burst_ms > quiet) {
			quiet = c->kos_flush_burst_ms;
		}

		nsu_getmonotonic_ms(&now);
		if (c->kos_flush_req_ms != 0 &&
		    now - c->kos_flush_req_ms >= quiet) {
			c->kos_flush_burst_ms = 0;
		}

		c->kos_flush_req_ms = now;

		/* Requests are counted per uninterrupted run of script; see
		 * KOS_FLUSH_LOOP_REQS. */
		if (c->kos_flush_run_seq != nsk_js_run_seq) {
			c->kos_flush_run_seq = nsk_js_run_seq;
			c->kos_flush_run_reqs = 0;
			c->kos_flush_run_ms = 0;
			c->kos_flush_seen_mut = c->kos_mut_seq;
		}
		/* One MUTATION measured is one request. A frame that writes
		 * once and then reads a hundred elements is a frame; a loop
		 * that writes and re-reads is a loop. */
		if (c->kos_mut_seq != c->kos_flush_seen_mut) {
			c->kos_flush_seen_mut = c->kos_mut_seq;
			c->kos_flush_run_reqs++;
		}

		/* A real press is the burst the budget is FOR -- open a menu,
		 * measure it -- and the budget cannot tell it from the rest:
		 * gitea's load had drained it, its Code button's handler got
		 * every Popper read denied (`FLUSHWHY deny`), and the clone
		 * dropdown was measured unlaid, painted top-left, and pinned
		 * 285px off or jumped into place a frame later (2026-09-11).
		 * Refilling once per press was not enough: the first flush
		 * paid for a pending <BODY> rebuild (convert_ms=1905) and the
		 * reads after it were denied again. So the run that handles a
		 * press is exempt outright, up to the per-run ceiling. Hover
		 * dispatches hold html_kos_user_gesture too but never bump the
		 * input sequence, so animations and tooltips stay throttled. */
		if (html_kos_user_gesture != 0 &&
		    c->kos_flush_input_seq != nsk_user_input_seq) {
			c->kos_flush_input_seq = nsk_user_input_seq;
			c->kos_flush_press_run = nsk_js_run_seq;
		}
		if (c->kos_flush_burst_ms >= KOS_FLUSH_BURST_BUDGET_MS &&
		    html_kos_user_gesture != 0 &&
		    c->kos_flush_press_run == nsk_js_run_seq &&
		    c->kos_flush_run_ms < KOS_FLUSH_LOOP_BUDGET_MS) {
			nsk_flushwhy_at(c, "press", now);
			loop_exempt = true;
		} else if (c->kos_flush_burst_ms >= KOS_FLUSH_BURST_BUDGET_MS) {
			/* A convergence loop must see the SAME geometry on every
			 * pass or it does not converge. Exempting a run only
			 * from its fifth request answered the first four stale
			 * and the rest fresh: cnn.com's header-fit pass
			 * (show every nav item, measure, hide one, measure...)
			 * read the previous pass's collapsed width for its
			 * expanded nav, decided nothing needed hiding, and left
			 * the nav overflowing; the ResizeObserver on the
			 * shrunken right half then ran the pass again, which
			 * now hid nine items, which grew the right half, which
			 * ran the pass again -- the header flickered between
			 * the two states for ever. Once a run has proven itself
			 * a loop, the runs that follow within the sticky window
			 * are exempt from their first read; an animation never
			 * crosses the request count and never opens the window. */
			bool sticky = c->kos_flush_loop_ms != 0 &&
				now - c->kos_flush_loop_ms <
					KOS_FLUSH_LOOP_STICKY_MS;

			/* Denied reads in this run, while a re-box is pending.
			 * The request count above only grows on a mutation, and
			 * a loop whose writes have stopped changing anything
			 * never makes one: cnn.com's header-fit pass, once every
			 * item was already hidden, re-read the stale expanded
			 * width 450 000 times -- `FLUSHWHY deny reqs=0` with mut
			 * frozen for 300 s until the watchdog cut it
			 * (2026-09-13). A frame reads a handful of times; a run
			 * that keeps reading past a pending change is waiting
			 * for the answer to move. */
			static html_content *deny_c;
			static unsigned int deny_seq, deny_n;
			bool rereads;

			if (deny_c != c || deny_seq != nsk_js_run_seq) {
				deny_c = c;
				deny_seq = nsk_js_run_seq;
				deny_n = 0;
			}
			rereads = ++deny_n > KOS_FLUSH_LOOP_READS;

			if (((c->kos_flush_run_reqs <= KOS_FLUSH_LOOP_REQS &&
			      sticky == false && rereads == false)) ||
			    c->kos_flush_run_ms >=
					KOS_FLUSH_LOOP_BUDGET_MS) {
				nsk_flushwhy_at(c, "deny", now);
				return;
			}
			if (c->kos_flush_run_reqs > KOS_FLUSH_LOOP_REQS ||
			    rereads) {
				c->kos_flush_loop_ms = now;
			}
			loop_exempt = true;
		}
	}

	c->kos_reconvert_pending = false;
	guit->misc->schedule(-1, html_kos_reconvert_cb, c);

	if (rate_limit) {
		uint64_t t0 = 0, t1 = 0;

		nsu_getmonotonic_ms(&t0);
		html_kos_reconvert(c, true);
		nsu_getmonotonic_ms(&t1);

		/* Bill the budget for what the re-box actually cost: the
		 * budget is in ms of work, so an expensive document runs out
		 * after a few flushes and a cheap fixture gets its dozens. */
		c->kos_flush_burst_ms += t1 - t0;
		c->kos_flush_req_ms = t1;
		if (loop_exempt) {
			c->kos_flush_run_ms += t1 - t0;
			nsk_flushwhy_at(c, "loop", t1);
		}
	} else {
		html_kos_reconvert(c, true);
	}
}

/* exported interface documented in html/dom_event.h */
void html_kos_flush_reconvert(html_content *c)
{
	html_kos_flush_reconvert_full(c, true);
}

/* How much re-box work a document may be made to do by reads that found NO
 * box. Generous on purpose: the common case is an incremental splice of the
 * subtree a script has just inserted, which costs ~0 -- this is a backstop
 * against a page that inserts and measures in a rAF loop, not a throttle. */
#define KOS_NOBOX_FORCE_BUDGET_MS 10000

/* How many completed rebuilds may fail to box one node before the forcing
 * gives up on it. Two rather than one: the first force can be the one that
 * was going to work (airbnb's price dialog boxes on it), and a node that is
 * merely a debounce behind deserves the retry. The third read is where a
 * livelock starts, and that is the one this refuses. */
#define KOS_NOBOX_FAILS_MAX 2

/* exported interface documented in html/dom_event.h */
bool html_kos_nobox_hopeless(html_content *c, struct dom_node *node)
{
	int i;

	if (c == NULL || node == NULL) {
		return false;
	}

	for (i = 0; i < HTML_NOBOX_PROVEN_MAX; i++) {
		if (c->kos_nobox_proven[i] == node) {
			return c->kos_nobox_proven_fails[i] >=
				KOS_NOBOX_FAILS_MAX;
		}
	}

	return false;
}

/* exported interface documented in html/dom_event.h */
void html_kos_nobox_result(html_content *c, struct dom_node *node, bool boxed)
{
	int i, slot = -1;
	unsigned int worst = 0;

	if (c == NULL || node == NULL) {
		return;
	}

	for (i = 0; i < HTML_NOBOX_PROVEN_MAX; i++) {
		if (c->kos_nobox_proven[i] == node) {
			if (boxed) {
				/* The rebuild boxed it after all: this node
				 * was only behind, not outside the flow, and
				 * the next miss starts its count afresh. */
				dom_node_unref(c->kos_nobox_proven[i]);
				c->kos_nobox_proven[i] = NULL;
				c->kos_nobox_proven_fails[i] = 0;
				return;
			}

			c->kos_nobox_proven_fails[i]++;
			if (c->kos_nobox_proven_fails[i] ==
			    KOS_NOBOX_FAILS_MAX) {
				extern void nsk_log(const char *);
				char b[64];

				snprintf(b, sizeof(b),
					 "NOBOXGIVEUP node=%p after=%u\n",
					 (void *) node,
					 c->kos_nobox_proven_fails[i]);
				nsk_log(b);
			}
			return;
		}
	}

	if (boxed) {
		return;		/* the ordinary case: nothing to record */
	}

	/* First failure for this node. Take a free slot, else the one with
	 * the fewest failures behind it -- the entry that has proved the
	 * least is the one worth losing. */
	for (i = 0; i < HTML_NOBOX_PROVEN_MAX; i++) {
		if (c->kos_nobox_proven[i] == NULL) {
			slot = i;
			break;
		}
		if (slot < 0 || c->kos_nobox_proven_fails[i] < worst) {
			slot = i;
			worst = c->kos_nobox_proven_fails[i];
		}
	}

	if (c->kos_nobox_proven[slot] != NULL) {
		dom_node_unref(c->kos_nobox_proven[slot]);
	}
	dom_node_ref(node);
	c->kos_nobox_proven[slot] = node;
	c->kos_nobox_proven_fails[slot] = 1;
}

/* exported interface documented in html/dom_event.h */
void html_kos_nobox_forget_all(html_content *c)
{
	int i;

	if (c == NULL) {
		return;
	}

	for (i = 0; i < HTML_NOBOX_PROVEN_MAX; i++) {
		if (c->kos_nobox_proven[i] != NULL) {
			dom_node_unref(c->kos_nobox_proven[i]);
			c->kos_nobox_proven[i] = NULL;
		}
		c->kos_nobox_proven_fails[i] = 0;
	}
}

/* exported interface documented in html/dom_event.h */
bool html_kos_flush_reconvert_nobox(html_content *c)
{
	uint64_t t0 = 0, t1 = 0;

	if (c == NULL) {
		return false;
	}

	/* Drain the bucket by however long it is since the last forced
	 * rebuild: one millisecond of allowance back per millisecond of real
	 * time, so a document may spend at most about half of it here and a
	 * quiet page starts each burst with the full budget. */
	{
		uint64_t now = 0;

		nsu_getmonotonic_ms(&now);
		if (c->kos_nobox_last_ms != 0 && now > c->kos_nobox_last_ms) {
			uint64_t drain = now - c->kos_nobox_last_ms;

			if (drain >= (uint64_t) c->kos_nobox_force_ms) {
				c->kos_nobox_force_ms = 0;
			} else {
				c->kos_nobox_force_ms -= (unsigned int) drain;
			}
		}
		c->kos_nobox_last_ms = now;
	}

	/* MEASURING (2026-08-30): the caller had NO box, so every bail here is
	 * a measurement answered with a zero. `inconv` is the one that matters
	 * -- a conversion in flight, which html_finish_conversion() no longer
	 * opens but a SCHEDULED re-box still does, since that one goes through
	 * the incremental dom_to_box(). Whether the post-load window is
	 * actually reachable on a real page is a question for the log, not for
	 * an argument. status: 0 LOADING, 1 READY, 2 DONE. */
	/* A re-box is in flight, yielding to the scheduler every few elements,
	 * and the node we were asked about may be exactly what it is building.
	 * Run it to the end instead of answering 0 -- the same synchronous
	 * shape a flushed re-box already has, and its completion is
	 * html_kos_reconvert_done(), which reformats this content and tells
	 * nobody else.
	 *
	 * Only a RE-BOX (kos_in_reconvert). The initial conversion's
	 * completion sets the content READY, destroys the parser and fires
	 * `load`; driving that from inside a script is a different and much
	 * larger question, and html_finish_conversion() no longer leaves that
	 * window open on a document a script is measuring anyway.
	 *
	 * Measured on airbnb before this existed: 60+ reads refused this way
	 * with the page already DONE, i.e. during ordinary scrolling. */
	if (c->box_conversion_context != NULL) {
		/* ...and the INITIAL conversion too, once the parse is over.
		 * The reservation above was written about driving
		 * html_finish_conversion() out of a script that the TOKENISER
		 * still has on its stack; a document whose parse has completed
		 * has none of that left, and its conversion already runs to the
		 * end without yielding when it is starved (box_convert_starved,
		 * `BOXCONV starved`). Finishing it on demand is the same walk,
		 * ten seconds earlier, and it is the only thing that can turn a
		 * parse-time measurement into a real number -- beautifier.io's
		 * one-pixel CodeMirror gutter is what a page does with the 0. */
		bool initial = (c->kos_in_reconvert == false);

		if ((initial && (c->parse_completed == false ||
				 c->parse_in_progress)) ||
		    c->reflowing ||
		    c->kos_nobox_force_ms >= KOS_NOBOX_FORCE_BUDGET_MS) {
			/* Still a measurement answered with a zero -- say so,
			 * or "the branch never fired" and "the case no longer
			 * happens" read identically in the log. */
			{ extern void nsk_log(const char *);
			  static int budget = 20; char b[120];
			  if (budget > 0) { budget--;
				snprintf(b, sizeof(b),
					 "NOBOXINCONV inrebox=%d reflow=%d "
					 "spent=%ums status=%d\n",
					 (int) c->kos_in_reconvert,
					 (int) c->reflowing,
					 c->kos_nobox_force_ms,
					 (int) content__get_status(&c->base));
				nsk_log(b); } }
			return false;
		}

		nsu_getmonotonic_ms(&t0);
		if (initial) {
			/* The first conversion has one owner of its early
			 * finish: html_kos_finish_conversion_now() refuses a
			 * content that is aborted, not a locked LOADING one
			 * (html_box_convert_done() would take its done-on-dead
			 * exit and leave no tree), or already finishing. This
			 * copy of the walk had none of those checks. */
			if (html_kos_finish_conversion_now(c) == false)
				return false;
		} else {
			c->kos_sync_reconvert = true;
			finish_dom_to_box(c->box_conversion_context);
			c->kos_sync_reconvert = false;
		}
		nsu_getmonotonic_ms(&t1);
		c->kos_nobox_force_ms += (unsigned int) (t1 - t0);

		{ extern void nsk_log(const char *); static int budget = 40;
		  if (budget > 0) { budget--; char b[112];
			snprintf(b, sizeof(b),
				 "NOBOXFINISH %ums spent=%ums status=%d\n",
				 (unsigned) (t1 - t0), c->kos_nobox_force_ms,
				 (int) content__get_status(&c->base));
			nsk_log(b); } }

		return true;
	}

	if (c->kos_reconvert_pending == false || c->reflowing ||
	    c->kos_nobox_force_ms >= KOS_NOBOX_FORCE_BUDGET_MS) {
		return false;
	}

	nsu_getmonotonic_ms(&t0);
	html_kos_flush_reconvert_full(c, false);
	nsu_getmonotonic_ms(&t1);
	c->kos_nobox_force_ms += (unsigned int) (t1 - t0);

	{ extern void nsk_log(const char *); static int budget = 40;
	  if (budget > 0) { budget--; char b[96];
		snprintf(b, sizeof(b), "NOBOXFORCE %ums spent=%ums\n",
			 (unsigned) (t1 - t0), c->kos_nobox_force_ms);
		nsk_log(b); } }

	return true;
}

/* exported interface documented in html/dom_event.h */
void html_kos_reconvert_now(html_content *c)
{
	if (c == NULL || c->box_conversion_context != NULL || c->reflowing) {
		return;
	}

	/* Nothing is pending in the mutation sense -- there has never been a
	 * box tree to make stale -- so say so for the benefit of the
	 * bookkeeping the shared tail does, and drop any timer that was going
	 * to do this later. */
	c->kos_reconvert_pending = false;
	guit->misc->schedule(-1, html_kos_reconvert_cb, c);

	html_kos_reconvert(c, true);
}

/* exported interface documented in html/dom_event.h */
void html_kos_flush_reconvert_style(html_content *c)
{
	/* This used to bypass the burst budget entirely, on the argument that
	 * a stale computed VALUE (a custom property read straight after its
	 * own write -- the bing.com case) is a wrong answer where a stale
	 * pixel is a rounding error. That argument holds within a burst, and
	 * the budget grants every burst full fidelity; what the bypass
	 * actually bought was a way for a page that never stops mutating to
	 * force a full re-box per query for ever. paypal.com's QR badge
	 * animation did exactly that -- each remount round measured its
	 * fresh (unlaid) boxes and called getComputedStyle a few hundred
	 * times, and every round the first such query ran a 3-7s rebuild
	 * synchronously, unbudgeted, back to back for as long as the page
	 * was open. Write-then-read-in-one-burst still sees its own write:
	 * the budget refills after 300ms of quiet, and a burst that fits in
	 * 2000ms of re-box work is exactly what the bing case is. */
	html_kos_flush_reconvert_full(c, true);
}

/* exported interface documented in html/dom_event.h */
void html_kos_reconvert_cancel(html_content *c)
{
	c->kos_reconvert_pending = false;
	/* Nothing is coming to apply the noted writes. */
	html_clear_stale_styles(c);
	/* Release the incremental notes' node refs (content teardown comes
	 * through here). */
	html_kos_inc_reset(c);
	guit->misc->schedule(-1, html_kos_reconvert_cb, c);
	if (c->kos_redraw_deferred) {
		c->kos_redraw_deferred = false;
		guit->misc->schedule(-1, html_kos_deferred_redraw_cb, c);
	}
	html_object_cancel_pending_loads(c);
	/* if a re-box was interrupted, release any pooled objects it left */
	html_kos_drain_object_pool(c);
}

/* ---- incremental re-box: the dirty-element note -------------------------
 *
 * Which elements the next re-box is actually FOR. A request that knows its
 * element records it here and the re-box may rebuild just those subtrees; a
 * request that does not (sheet changes, form state, anything routed through
 * the plain schedulers below) sets kos_inc_all and the re-box is a full
 * document rebuild, exactly as before. Fail-safe by construction: only the
 * noted paths ever make the re-box smaller. */

static bool html_kos_dom_is_ancestor(dom_node *anc, dom_node *n)
{
	dom_node *cur = dom_node_ref(n);

	while (cur != NULL) {
		dom_node *p = NULL;

		if (cur == anc) {
			dom_node_unref(cur);
			return true;
		}
		if (dom_node_get_parent_node(cur, &p) != DOM_NO_ERR)
			p = NULL;
		dom_node_unref(cur);
		cur = p;
	}
	return false;
}

/* exported interface documented in html/dom_event.h */
void html_kos_inc_notes_clear(html_content *c)
{
	html_kos_inc_reset(c);
}

static void html_kos_inc_reset(html_content *c)
{
	int i;

	for (i = 0; i < c->kos_inc_n; i++)
		dom_node_unref(c->kos_inc[i]);
	c->kos_inc_n = 0;
	c->kos_inc_all = false;

	/* A full rebuild covers whatever the recent targets were for. */
	for (i = 0; i < c->kos_inc_recent_n; i++)
		dom_node_unref(c->kos_inc_recent[i]);
	c->kos_inc_recent_n = 0;

	/* ...and discards the boxes the queued removal splices would have
	 * unlinked, so those are moot too. */
	for (i = 0; i < c->kos_removed_n; i++) {
		dom_node_unref(c->kos_removed[i]);
		if (c->kos_removed_parent[i] != NULL)
			dom_node_unref(c->kos_removed_parent[i]);
	}
	c->kos_removed_n = 0;
}

/* Set when the walk below threw a note away because it resolved into
 * <head>. The caller must then NOT schedule a re-box: see
 * html_kos_schedule_reconvert_noted(). */
static bool nsk_inc_dropped_head;

/* Who called html_kos_inc_note(), for the INCNOTE trace below.
 * __builtin_return_address(1) from in here is unusable -- the build
 * omits frame pointers, which is what made the REBOXLATE attempt at
 * the same thing report addresses outside .text -- so the wrapper
 * stamps its own level-0 address instead. */
static void *nsk_incnote_from;

extern unsigned int nsk_inc_dropped_detached;

static void html_kos_inc_note_inner(html_content *c, dom_node *node)
{
	dom_node_type type = (dom_node_type) -1;
	dom_node *cur;
	int i;

	if (c->kos_inc_all)
		return;

	if (node == NULL ||
	    dom_node_get_node_type(node, &type) != DOM_NO_ERR ||
	    type != DOM_ELEMENT_NODE) {
		/* A DocumentFragment is never rendered, so a mutation whose
		 * scope is one -- Polymer stamping a template into
		 * importNode()'s fragment, node by node -- has no render
		 * effect at all and is not a reason to re-box anything, let
		 * alone everything. Treating it as "unknown scope, veto"
		 * is what made every re-box on youtube's search results a
		 * FULL one: the veto is sticky for the cycle, the first
		 * fragment insertion set it, and the log showed 30 of 41
		 * re-boxes as `REBOXINC skip all (n=0)` at 700-1500 ms each
		 * where a splice would have been 0-60 ms.
		 *
		 * The exception is a shadow root's content fragment, which
		 * IS rendered: note its template instead, the element the
		 * flat-tree walk hangs it off. */
		if (node != NULL && type == DOM_DOCUMENT_FRAGMENT_NODE) {
			dom_node *tmpl = html_kos_fragment_rebox_node(node);

			if (tmpl != NULL) {
				html_kos_inc_note_inner(c, tmpl);
				dom_node_unref(tmpl);
			}
			return;
		}

		/* The THIRD way the incremental path gets vetoed, and until
		 * now the only one with no trace: a note that is not an
		 * element. one.com spends every re-box after load on a full
		 * document rebuild (`REBOXINC skip all`, 945 selections over
		 * an 11495px page) and neither INCALL nor INCLCA appears in a
		 * whole session log, which leaves this site -- but not which
		 * caller, nor what it noted. Both, then: the node's name is
		 * what says whether this is the document, a text node or a
		 * comment, and `from` symbolizes with tools/sym.py.
		 *
		 * Once per re-box cycle at most (the early return above sees
		 * to that), and budgeted on top. The budget is big enough to
		 * outlast the parse-time cycles rather than gated on
		 * CONTENT_STATUS_DONE the way REBOXLATE is: a veto set while
		 * the page is still loading is as interesting as one set
		 * afterwards, and `st=` is what tells them apart. */
		{ extern void nsk_log(const char *);
		  extern int nsk_log_hot_enabled;
		  static int budget = 150;
		  if (budget > 0 && nsk_log_hot_enabled) { budget--;
			dom_string *nm = NULL;
			char b[192];

			if (node != NULL)
				dom_node_get_node_name(node, &nm);
			snprintf(b, sizeof(b),
				 "INCNOTE nonelement type=%d name=%.24s "
				 "why=%.20s st=%d from=%p\n",
				 (int) type,
				 nm != NULL ? dom_string_data(nm) : "(null)",
				 nsk_inc_why,
				 (int) content__get_status(&c->base),
				 nsk_incnote_from);
			nsk_log(b);
			if (nm != NULL)
				dom_string_unref(nm); } }

		c->kos_inc_all = true;
		return;
	}

	/* REVERTED 2026-08-28, with the predictor below: see there. The
	 * filter itself (script/style/link/meta/title/base are never
	 * rendered, so a note on one cannot mean anything) is sound, but
	 * it is half of the same "fewer, narrower re-boxes" change and
	 * goes back with it until that is re-landed with the geometry
	 * regression understood. */

	/* This runs on EVERY noted mutation, and a React hydration commits
	 * ~80k of them inside its timer slices -- the first version of this
	 * walked the ancestor chain once PER RECORDED ENTRY (16 walks, each
	 * with a ref/unref per step) and inflated bbc.com's hydration fires
	 * from ~16s to ~48s. So: ONE climb, pointer compares only. An entry
	 * that is a descendant of the new node is left in place -- the
	 * resolution pass dedups targets by ancestry anyway, this list only
	 * has to stay small and honest. */
	/* Asked about the NOTED node only. On the climb it would also see
	 * <body> and every other boxless ancestor, which is not the same
	 * question: a note deeper in the tree resolves onto whichever
	 * ancestor does own a box. */
	if (html_kos_note_is_boxless_root_child(node)) {
		nsk_inc_dropped_head = true;
		return;
	}

	/* A note on the ROOT element itself. It is kept -- a class flipped
	 * on <html> really can restyle the document, and one.com carries
	 * its font-module classes there -- but it can only ever resolve
	 * into a FULL re-box: the root box has no parent to splice
	 * against, so the climb runs dry (`INCDRY HTML:noparent`). Say who
	 * asked, because a STALE one of these is expensive out of all
	 * proportion: it sits in the list until something flushes it, and
	 * then the first flush after load pays a whole document rebuild
	 * for a note the initial conversion already satisfied. */
	{
		dom_node *rp = NULL;
		dom_node_type rt = DOM_ELEMENT_NODE;

		if (dom_node_get_parent_node(node, &rp) != DOM_NO_ERR)
			rp = NULL;
		if (rp != NULL &&
		    (dom_node_get_node_type(rp, &rt) != DOM_NO_ERR ||
		     rt != DOM_ELEMENT_NODE)) {
			extern void nsk_log(const char *);
			extern int nsk_log_hot_enabled;
			static int budget = 40;

			if (budget > 0 && nsk_log_hot_enabled) {
				budget--; char b[128];
				snprintf(b, sizeof(b),
					 "INCROOT noted why=%.20s ever=%d "
					 "from=%p\n",
					 nsk_inc_why,
					 (int) c->kos_ever_had_layout,
					 nsk_incnote_from);
				nsk_log(b); }
		}
		if (rp != NULL)
			dom_node_unref(rp);
	}

	cur = dom_node_ref(node);
	while (cur != NULL) {
		dom_node *p = NULL;
		dom_html_element_type tt;

		for (i = 0; i < c->kos_inc_n; i++) {
			if (c->kos_inc[i] == cur) {
				dom_node_unref(cur);
				return;	/* covered by an ancestor */
			}
		}

		/* Head content has no boxes, so a note for it could never
		 * resolve to a rebuild target -- it would force the FULL
		 * re-box instead. And its render effects (a <style> text
		 * growing rule by rule -- the CSS-in-JS insertRule pattern)
		 * travel through the sheet machinery, which speaks for
		 * itself via the append-safe path. Don't note it at all. */
		if (dom_node_get_node_type(cur, &type) == DOM_NO_ERR &&
		    type == DOM_ELEMENT_NODE &&
		    dom_html_element_get_tag_type(
				(dom_html_element *) cur, &tt) == DOM_NO_ERR &&
		    tt == DOM_HTML_ELEMENT_TYPE_HEAD) {
			nsk_inc_dropped_head = true;
			dom_node_unref(cur);
			return;
		}

		/* Same for a BOXLESS child of the root element: a <script>
		 * a loader appends straight to <html> rather than to <head>
		 * or <body>. It renders nothing, and the climb that would
		 * resolve a note on it has nowhere to go -- <html>'s box is
		 * the root and has no parent to splice against, so the
		 * resolution runs dry and buys a FULL re-box. On airbnb that
		 * was 7 of 13 dry climbs in one load (`INCDRY SCRIPT:nobox
		 * HTML:noparent`), 5200 selections' worth of rebuilding for
		 * a node nothing can see.
		 *
		 * Keyed on having no box rather than on the tag, so it stays
		 * true for whatever else a script hangs there; and only
		 * directly under the root, where the only element siblings
		 * are <head> and <body> and no positional selector can
		 * notice the change. A <script> inside <body> still notes
		 * normally: there the climb finds its parent's box and the
		 * splice recomputes the siblings' positions. */

		if (dom_node_get_parent_node(cur, &p) != DOM_NO_ERR)
			p = NULL;

		/* Top of the chain. A node the document cannot reach renders
		 * nothing, so a note on it is worthless -- and worse than
		 * worthless once the list is full: the overflow collapse
		 * below takes the LCA of the newcomer and everything already
		 * noted, and a detached newcomer drags that LCA down into its
		 * own orphan subtree, discarding every attached note in the
		 * list.
		 *
		 * css3test.com (2026-09-08) is that failure exactly. Its
		 * runTests() builds each spec's <section> DETACHED -- h1,
		 * links, a <details>/<summary>/<ul> per group, ~30 insertions
		 * -- and only then appends it, and the whole run is one
		 * 83-second JS turn with no re-box in between. The list
		 * overflowed 40+ times and every collapse landed on a piece
		 * of the section then under construction (`INCLCA ok depth=1
		 * lca=<UL>`, `<SUMMARY.pass>`, `<H1>`, `<DETAILS>`), so the
		 * sections already appended lost their notes unbuilt: 150
		 * specs scored, 8 on screen and a 2818px page.
		 *
		 * The insertion that attaches the subtree notes its root, so
		 * nothing is lost by ignoring it while it is off-tree.
		 *
		 * A shadow root's content is the exception -- its chain ends
		 * at the content fragment, not at the document, yet it IS
		 * rendered. Note its template, exactly as an explicit note on
		 * the fragment does. */
		if (p == NULL) {
			dom_node_type topt = (dom_node_type) -1;

			if (dom_node_get_node_type(cur, &topt) != DOM_NO_ERR ||
			    topt != DOM_DOCUMENT_NODE) {
				dom_node *tmpl =
					html_kos_fragment_rebox_node(cur);

				dom_node_unref(cur);
				if (tmpl != NULL) {
					html_kos_inc_note_inner(c, tmpl);
					dom_node_unref(tmpl);
				} else {
					nsk_inc_dropped_detached++;
				}
				return;
			}
		}

		dom_node_unref(cur);
		cur = p;
	}

	if (c->kos_inc_n >= NSK_KOS_INC_CAP) {
		/* Make room by merging the two most RECENT notes into their
		 * common ancestor, and only collapse the whole list if that
		 * cannot be done.
		 *
		 * Collapsing the whole list replaces every target with one,
		 * so a single wide note drags the entire re-box up with it.
		 * The pair merge keeps the list 256 targets wide, and a
		 * framework commits in subtree order, so the two newest notes
		 * are usually near each other and their ancestor is deep.
		 *
		 * Measured on airbnb, where the list overflows eight times a
		 * load: the collapse was already landing on real subtrees
		 * (`INCLCA ok ... lca=<SPAN>`, `<DIV>`, `<A>`), so this is a
		 * guard against the bad case rather than a fix for a hot one
		 * -- it fired twice. The full re-boxes there come from
		 * somewhere else entirely; see the root-child note below.
		 *
		 * One climb per overflow, never one per note: the per-note
		 * ancestor walk is what inflated bbc.com's hydration from 16s
		 * to 48s once already. A merge landing on <html> or above is
		 * refused -- no better than the collapse it avoids -- and the
		 * old path runs instead. */
		if (c->kos_inc_n >= 2) {
			dom_node *lca = html_kos_dom_lca(
					c->kos_inc[c->kos_inc_n - 2],
					c->kos_inc[c->kos_inc_n - 1]);
			dom_node_type lt;

			if (lca != NULL &&
			    (dom_node_get_node_type(lca, &lt) != DOM_NO_ERR ||
			     lt != DOM_ELEMENT_NODE ||
			     html_kos_dom_depth(lca) < 2)) {
				dom_node_unref(lca);
				lca = NULL;
			}

			if (lca != NULL) {
				dom_node_unref(c->kos_inc[c->kos_inc_n - 2]);
				dom_node_unref(c->kos_inc[c->kos_inc_n - 1]);
				c->kos_inc_n -= 2;
				c->kos_inc[c->kos_inc_n++] = lca; /* the ref */

				{ extern void nsk_log(const char *);
				  static int budget = 40;
				  if (budget > 0) { budget--; char b[96];
					char d[72];

					nsk_rebox_target_desc(lca, d,
							      sizeof(d));
					snprintf(b, sizeof(b),
						 "INCPAIR merged <%s>\n", d);
					nsk_log(b); } }

				/* The merged target may already cover the
				 * newcomer -- the early dedup loop ran
				 * before this ancestor existed. */
				if (html_kos_dom_is_ancestor(lca, node) ==
						false)
					c->kos_inc[c->kos_inc_n++] =
							dom_node_ref(node);
				return;
			}
		}

		/* Full. Collapse the list to the lowest common ancestor of
		 * everything in it plus the newcomer, rather than vetoing the
		 * incremental path: one subtree that covers them all is
		 * still a splice, and on youtube's search results -- where
		 * Polymer stamps attributes onto hundreds of leaves and the
		 * common ancestor is the results column -- that is a fraction
		 * of the full rebuild the veto bought. Only when the LCA is
		 * not an element (the notes span <html>'s children, or the
		 * document) is the full re-box the answer. */
		dom_node *chain[64];
		int depth = 0;
		dom_node *n = dom_node_ref(node);

		while (n != NULL && depth < 64) {
			dom_node *p = NULL;

			chain[depth++] = n;	/* holds the ref */
			if (dom_node_get_parent_node(n, &p) != DOM_NO_ERR)
				p = NULL;
			n = p;
		}
		if (n != NULL)
			dom_node_unref(n);	/* deeper than 64: give up */

		/* Is the newcomer in the tree at all? Its chain ends at the
		 * document if so. Decides what a total mismatch below means. */
		bool attached = depth > 0 &&
			dom_node_get_node_type(chain[depth - 1], &type) ==
				DOM_NO_ERR && type == DOM_DOCUMENT_NODE;
		int matched = 0;

		/* Cut the chain at the first ancestor each note shares. */
		for (i = 0; i < c->kos_inc_n && depth > 0; i++) {
			dom_node *q = dom_node_ref(c->kos_inc[i]);
			int k = -1, d;

			while (q != NULL) {
				dom_node *p = NULL;

				for (d = 0; d < depth; d++) {
					if (chain[d] == q) {
						k = d;
						break;
					}
				}
				if (k >= 0)
					break;
				if (dom_node_get_parent_node(q, &p) != DOM_NO_ERR)
					p = NULL;
				dom_node_unref(q);
				q = p;
			}
			if (q != NULL)
				dom_node_unref(q);
			if (k < 0) {
				/* Nothing in common with the newcomer's
				 * chain: this note's subtree has left the
				 * tree since it was noted (a placeholder the
				 * script replaced, say). The resolution pass
				 * drops such notes as detached anyway; it
				 * must not veto the collapse. Only when the
				 * NEWCOMER itself is off-tree could every note
				 * fail this way, and then there is nothing to
				 * collapse onto -- keep the list as it is. */
				continue;
			}
			matched++;
			/* Drop chain[0..k-1]: they are below the LCA. */
			for (d = 0; d < k; d++)
				dom_node_unref(chain[d]);
			for (d = k; d < depth; d++)
				chain[d - k] = chain[d];
			depth -= k;
		}

		if (matched == 0 && attached == false) {
			/* An off-tree newcomer: nothing to collapse onto, and
			 * nothing rendered depends on it. Keep the list. */
			int d;

			for (d = 0; d < depth; d++)
				dom_node_unref(chain[d]);
			return;
		}
		/* matched == 0 with an attached newcomer means every OTHER
		 * note is off-tree: the collapse target is the newcomer
		 * itself, which is what chain[0] holds. */

		{
			int d;
			dom_node *lca = (depth > 0) ? chain[0] : NULL;
			bool ok = false;

			if (lca != NULL &&
			    dom_node_get_node_type(lca, &type) == DOM_NO_ERR &&
			    type == DOM_ELEMENT_NODE) {
				ok = true;
			}
			for (d = 1; d < depth; d++)
				dom_node_unref(chain[d]);

			for (i = 0; i < c->kos_inc_n; i++)
				dom_node_unref(c->kos_inc[i]);
			c->kos_inc_n = 0;

			if (ok) {
				c->kos_inc[c->kos_inc_n++] = lca; /* the ref */
				nsk_rebox_from_lca = true;
			} else {
				if (lca != NULL)
					dom_node_unref(lca);
				c->kos_inc_all = true;
			}
			{ extern void nsk_log(const char *); static int budget = 40;
			  if (budget > 0) { budget--; char b[140];
				char d[72];

				/* WHICH node it collapsed onto: `ok depth=1`
				 * said the collapse succeeded and told
				 * nothing about the target, which is the
				 * whole question -- <html> is a success that
				 * costs a full rebuild. */
				nsk_rebox_target_desc(ok ? lca : NULL, d,
						      sizeof(d));
				snprintf(b, sizeof(b),
					 "INCLCA %s depth=%d lca=<%s>\n",
					 ok ? "ok" : "veto", depth, d);
				nsk_log(b); } }
		}
		return;
	}

	c->kos_inc[c->kos_inc_n++] = dom_node_ref(node);
}

/* How much the dirty-note bookkeeping itself costs, per load: the first
 * version of the note walked ancestor chains once PER RECORDED ENTRY and
 * inflated React's commit slices by seconds. Totals printed next to
 * NETSCHED (kolibri_prof.c) so a regression here can never hide inside
 * the JS phase again. */
unsigned long long nsk_incnote_ns;
unsigned int nsk_incnote_calls;
/* Notes refused because the node was not in the document (see the climb in
 * html_kos_inc_note_inner()). Reported next to INCNOTE. */
unsigned int nsk_inc_dropped_detached;

static void html_kos_inc_note(html_content *c, dom_node *node)
{
	uint64_t t0 = nsk_prof_now();

	nsk_incnote_calls++;
	nsk_inc_dropped_head = false;
	nsk_incnote_from = __builtin_return_address(0);
	html_kos_inc_note_inner(c, node);
	nsk_incnote_ns += nsk_prof_now() - t0;
}

static void html_kos_schedule_reconvert_flavour(html_content *c, bool urgent,
						bool noted)
{
	uint64_t now = 0;
	int delay = 40;

	/* Every request to re-box for a DOM change passes through here,
	 * including the ones this function then drops or debounces. That
	 * makes it the one place that can count DISTINCT mutations, which
	 * is what tells a measurement loop from an animation frame -- see
	 * kos_flush_seen_mut and KOS_FLUSH_LOOP_REQS. Counting it at the
	 * assignment to kos_reconvert_pending instead missed exactly the
	 * case that matters: while a re-box is already pending the
	 * scheduler returns early, so cnn.com's header loop looked like a
	 * single mutation measured twenty-five times. */
	c->kos_mut_seq++;
	if (nsk_insroot_trace) {
		extern void nsk_log(const char *);
		char b[112];

		snprintf(b, sizeof(b),
			 "INSROOT request status=%d pending=%d ever=%d "
			 "inconv=%d prov=%d parsed=%d mut=%u\n",
			 (int) content__get_status(&c->base),
			 (int) c->kos_reconvert_pending,
			 (int) c->kos_ever_had_layout,
			 (int) (c->box_conversion_context != NULL),
			 (int) c->kos_provisional_layout,
			 (int) c->parse_completed, c->kos_mut_seq);
		nsk_log(b);
	}
	/* The same count, document-independent, for the autotest's settle
	 * rule (nsk_test_capture_if_due): a page whose throbber has stopped
	 * but which is still rebuilding itself is not finished. One
	 * increment, no clock read -- the reader stamps the time. */
	nsk_dom_mut_seq++;

	/* An un-noted request can be about anything, so the re-box it asks
	 * for must cover everything. */
	if (noted == false && c->kos_inc_all == false) {
		c->kos_inc_all = true;
		/* Who vetoed the incremental re-box: on bbc.com the
		 * incremental path never engages at all, and this return
		 * address (symbolize with tools/sym.py) names the scheduler
		 * responsible. Logged only on the false->true transition,
		 * so once per re-box cycle at most. */
		{ extern void nsk_log(const char *); static int budget = 150;
		  if (budget > 0) { budget--; char b[64];
			snprintf(b, sizeof(b), "INCALL from=%p\n",
				 __builtin_return_address(0));
			nsk_log(b); } }
	}

	/* A NOTED request whose notes all fell through: every element it
	 * named was dropped by html_kos_inc_note_inner() as having nothing to
	 * rebuild -- out of the document (detached=), or <head> / a boxless
	 * child of the root (head=) -- and nothing else is owed: an un-noted
	 * request sets kos_inc_all just above, and a queued removal splice is
	 * kos_removed_n. Scheduling anyway is how "no work" became the most
	 * expensive re-box there is: the callback finds n=0, reports
	 * `REBOXINC skip nonotes`, and rebuilds the whole document. On
	 * r/KolibriOS one scroll tick made four such requests, detached=
	 * rising by exactly one per request, and bought a 2.8 s full re-box;
	 * 12 of the 134 post-load requests were this shape and cost three
	 * full re-boxes, 6.9 s between them. The REBOXHEAD early return
	 * further down makes the same argument for the <head> drop alone.
	 *
	 * DONE only, which is where it was measured. During the load the
	 * parser and the conversion lean on re-boxes in ways this has not been
	 * checked against, and a skipped one there is a missing box, not a
	 * saved second. */
	if (noted && c->kos_inc_all == false && c->kos_inc_n == 0 &&
	    c->kos_removed_n == 0 &&
	    content__get_status(&c->base) == CONTENT_STATUS_DONE) {
		if (c->kos_dbg_late_n < 400) {
			extern void nsk_log(const char *);
			char b[112];

			c->kos_dbg_late_n++;
			snprintf(b, sizeof(b),
				 "REBOXSKIP dropped why=%.20s head=%d "
				 "detached=%u\n",
				 nsk_inc_why, (int) nsk_inc_dropped_head,
				 nsk_inc_dropped_detached);
			nsk_log(b);
		}
		return;
	}

	/* TEMPORARY (bbcfix stale screen): only post-initial-layout requests
	 * are interesting -- the parse-time flood buried them (1000 lines of
	 * status=0 layout=0 before the first real one). Gate on the EVER
	 * flag: had_initial_layout goes false during every re-box and made
	 * this trace (and REMOVED below) lie by omission for a whole
	 * debugging session. */
	if (content__get_status(&c->base) != CONTENT_STATUS_LOADING) {
		extern void nsk_log(const char *); static int budget = 200;
		if (budget > 0) { budget--; char b[96];
			snprintf(b, sizeof(b),
				 "REBOXREQ status=%d pending=%d layout=%d ever=%d\n",
				 (int) content__get_status(&c->base),
				 (int) c->kos_reconvert_pending,
				 (int) c->had_initial_layout,
				 (int) c->kos_ever_had_layout);
			nsk_log(b); }
	}

	/* Drop the request only while the initial conversion is still AHEAD
	 * (not yet started): it walks the live DOM and will see this
	 * mutation. Once a conversion is IN FLIGHT the mutation may be
	 * behind its cursor already -- the walker emits boxes incrementally
	 * over ~100 s on bbc.com while React strips its placeholders, and
	 * every node removed behind the cursor stayed on screen as a ghost
	 * box, because this gate (then keyed on layout flags alone) dropped
	 * the follow-up re-box that would have swept them. */
	if (content__get_status(&c->base) != CONTENT_STATUS_READY &&
	    content__get_status(&c->base) != CONTENT_STATUS_DONE &&
	    c->kos_ever_had_layout == false &&
	    c->box_conversion_context == NULL)
		return;

	/* A provisional layout (html_kos_provisional_layout) let the geometry
	 * APIs answer during the parse; it did not make the document
	 * finished. The parser is still appending to it, and every append is
	 * a mutation -- scheduling a rebuild for each would spend the rest of
	 * the load re-boxing a tree that html_finish_conversion() is about to
	 * rebuild anyway. Note the request and leave it to the synchronous,
	 * budgeted flush that a geometry read makes. */
	if (c->kos_provisional_layout && c->parse_completed == false) {
		c->kos_reconvert_pending = true;
		return;
	}

	nsu_getmonotonic_ms(&now);

	/* Everything below this point is storm control: a script mutating on
	 * every tick must not be allowed to spend the whole machine on
	 * rebuilds. A user activation is not a storm -- it is one discrete
	 * event that the reader is sitting there waiting for -- so it skips
	 * the lot and goes at the floor. On brave.com the two rules together
	 * were charging 650ms of dead time before the 650ms rebuild even
	 * started, doubling the latency of opening an accordion. */
	if (urgent || html_kos_user_gesture != 0 ||
	    (html_kos_last_pointer_ms != 0 &&
	     now - html_kos_last_pointer_ms < KOS_POINTER_GRACE_MS)) {
		goto schedule;
	}

	/* rate-limit re-boxing storms (JS animations mutating every tick) */
	if (c->kos_last_reconvert_ms != 0 &&
	    now - c->kos_last_reconvert_ms < 300)
		delay = 300;

	/* ...and scale with what a re-box actually costs on THIS document.
	 * The fixed delays above assume the rebuild is cheap; it is not on a
	 * large tree. seznam.cz's homepage is ~8000 image boxes and takes
	 * seconds to rebuild, so a React app mutating continuously produced
	 * back-to-back full rebuilds with no idle time between them -- the
	 * machine never caught up and the page appeared hung. Giving the next
	 * re-box at least as long as the last one took bounds the work at
	 * ~50% of the time budget and leaves the other half for fetches,
	 * paints and input. Capped so an interactive change (open a menu)
	 * still lands within a second. */
	if (c->kos_last_reconvert_cost_ms > (uint64_t) delay) {
		delay = (c->kos_last_reconvert_cost_ms >
				KOS_RECONVERT_MAX_DELAY) ?
			KOS_RECONVERT_MAX_DELAY :
			(int) c->kos_last_reconvert_cost_ms;
	}

	/* Re-scheduling replaces the pending callback, which is the point of a
	 * debounce -- but it also means a mutation arriving faster than the
	 * delay pushes the re-box back every time and the page never repaints
	 * while the script is running. kolibrios.org's language menu does
	 * exactly that: dropdown_show() sets display/left/top and then
	 * appear() writes .opacity from a 20ms setTimeout chain, so the 40ms
	 * debounce is renewed before it ever expires and the menu only shows
	 * up once the fade has finished. Cap the postponement: once mutations
	 * have been arriving for KOS_RECONVERT_MAX_DEFER ms, let the pending
	 * re-box run at its due time instead of moving it again. */
	if (c->kos_reconvert_pending == false) {
		c->kos_reconvert_since_ms = now;
	} else if (now - c->kos_reconvert_since_ms >= KOS_RECONVERT_MAX_DEFER) {
		/* Already overdue: leave the scheduled callback alone. */
		return;
	}

schedule:
	/* TEMPORARY (seznam.cz rebox storm): once the page is DONE and the JS
	 * thread is gone, nothing should be asking for a re-box at all -- yet
	 * 44 full rebuilds ran back to back with no script in between. The
	 * INSERTED/SUBMOD budgets are spent during load, so they cannot say
	 * who. This one is armed by the DONE status, which is exactly the
	 * window in question. */
	if (content__get_status(&c->base) == CONTENT_STATUS_DONE) {
		extern void nsk_log(const char *);
		static int budget = 60;

		if (budget > 0) {
			char b[120];

			budget--;
			snprintf(b, sizeof(b),
				 "REBOXWHY pending=%d inconv=%d reflow=%d "
				 "jsthread=%d delay=%d\n",
				 (int) c->kos_reconvert_pending,
				 (int) (c->box_conversion_context != NULL),
				 (int) c->reflowing,
				 (int) (c->jsthread != NULL), delay);
			nsk_log(b);
		}
	}

	/* The same question REBOXWHY above asks, with a budget that can still
	 * answer it. On olx.ua every re-box after the page is DONE reports
	 * `REBOXINC skip nonotes (n=0)` -- an un-noted request, so a FULL
	 * rebuild of 894 elements at ~1.9 s, and that is what scrolling
	 * costs. REBOXWHY cannot name the requester because its budget is a
	 * file static: the previous page in the same process spends all 60
	 * during ITS load and the trace is silent for every page after.
	 * Per-CONTENT budget instead (calloc-zeroed, so a fresh navigation
	 * starts with a fresh one), and only once the page is DONE -- the
	 * parse-time flood is not the question.
	 *
	 * why= is the requester's own tag (nsk_inc_why, now set by every
	 * scheduler entry point, not just the mutation handlers). A return
	 * address is no use here: the build omits frame pointers, so
	 * __builtin_return_address(1) came back as 0x21eff00 -- not even
	 * .text -- for all 60 lines of the first attempt. */
	if (content__get_status(&c->base) == CONTENT_STATUS_DONE &&
	    c->kos_dbg_late_n < 400) {
		extern void nsk_log(const char *);
		char b[160];

		c->kos_dbg_late_n++;
		/* head= and detached= say where a noted request's note went.
		 * `noted=1 n=0` is the expensive shape: the caller believed it
		 * had recorded an element, the list is empty, and the re-box
		 * that follows reads that as `skip nonotes` and rebuilds the
		 * whole document -- on r/KolibriOS that is what one scroll
		 * tick cost (3.6-6.3 s). html_kos_inc_note_inner() has two
		 * silent drops that leave n at 0: the <head>/boxless-root-child
		 * one (head=1) and the not-in-the-document one (detached=, a
		 * running count -- the difference from the previous line is
		 * this request's). Which of them it was decides whether "no
		 * note" can safely mean "nothing to rebuild". */
		snprintf(b, sizeof(b),
			 "REBOXLATE why=%.20s noted=%d n=%d all=%d inconv=%d "
			 "reflow=%d delay=%d head=%d detached=%u\n",
			 nsk_inc_why, (int) noted, c->kos_inc_n,
			 (int) c->kos_inc_all,
			 (int) (c->box_conversion_context != NULL),
			 (int) c->reflowing, delay,
			 (int) nsk_inc_dropped_head,
			 nsk_inc_dropped_detached);
		nsk_log(b);
	}

	/* re-scheduling replaces the pending callback: debounce */
	c->kos_reconvert_pending = true;
	guit->misc->schedule(delay, html_kos_reconvert_cb, c);
	{ extern void nsk_log(const char *); static int budget = 200;
	  if (budget > 0) { budget--; char b[64];
		snprintf(b, sizeof(b), "REBOXSCHED delay=%d\n", delay);
		nsk_log(b); } }
}

static void html_kos_schedule_reconvert(html_content *c)
{
	nsk_inc_why = "plain";
	html_kos_schedule_reconvert_flavour(c, false, false);
}

/* A mutation that knows exactly which element it disturbed. */
const char *nsk_inc_why = "?";

/* What the attribute-mutation path did, per outcome (dumped by F12, reset
 * with the profiler). A page whose script writes attributes in a loop lives
 * or dies by these: `paint` is a repainted box, `rebox` is a rebuilt one, and
 * `fresh` never reached either because the element had neither yet. */
unsigned int nsk_attr_fresh_skipped;
unsigned int nsk_attr_reach_wide;
unsigned int nsk_attr_noop_recheck;
unsigned int nsk_attr_paint;
unsigned int nsk_attr_rebox;
unsigned int nsk_attr_rebox_nobox;
unsigned int nsk_attr_rebox_diff;
/* Class writes proven to change no match anywhere -- no `.name` a selector
 * uses moved, and no `[class...]` selector's answer moved either -- and so
 * dropped whole. See the class arm of the DOMAttrModified path. */
unsigned int nsk_attr_class_inert;

/* exported interface documented in html/dom_event.h */
void nsk_attr_stats_reset(void)
{
	nsk_attr_fresh_skipped = 0;
	nsk_attr_reach_wide = 0;
	nsk_attr_noop_recheck = 0;
	nsk_attr_paint = 0;
	nsk_attr_rebox = 0;
	nsk_attr_rebox_nobox = 0;
	nsk_attr_rebox_diff = 0;
	nsk_attr_class_inert = 0;
}

/* exported interface documented in html/dom_event.h */
void nsk_attr_stats_get(unsigned int out[8])
{
	out[0] = nsk_attr_fresh_skipped;
	out[1] = nsk_attr_reach_wide;
	out[2] = nsk_attr_noop_recheck;
	out[3] = nsk_attr_paint;
	out[4] = nsk_attr_rebox;
	out[5] = nsk_attr_rebox_nobox;
	out[6] = nsk_attr_rebox_diff;
	out[7] = nsk_attr_class_inert;
}

static void html_kos_schedule_reconvert_noted(html_content *c,
					      dom_node *affected)
{
	/* NOTEWHY: who asks for DIV#contents (63% of youtube's selections). */
	{
		extern void nsk_log(const char *);
		static int budget = 200;
		dom_string *id = NULL;
		dom_node_type at;

		if (budget > 0 &&
		    dom_node_get_node_type(affected, &at) == DOM_NO_ERR &&
		    at == DOM_ELEMENT_NODE &&
		    dom_element_get_attribute((dom_element *) affected,
				corestring_dom_id, &id) == DOM_NO_ERR &&
		    id != NULL) {
			if (dom_string_byte_length(id) == 8 &&
			    memcmp(dom_string_data(id), "contents", 8) == 0) {
				char b[96];

				budget--;
				snprintf(b, sizeof(b), "NOTEWHY %s\n",
					 nsk_inc_why);
				nsk_log(b);
			}
			dom_string_unref(id);
		}
	}
	html_kos_inc_note(c, affected);

	if (nsk_insroot_trace) {
		extern void nsk_log(const char *);
		char b[112];

		snprintf(b, sizeof(b),
			 "INSROOT noted dropped_head=%d inc_n=%d incall=%d "
			 "pending=%d\n",
			 (int) nsk_inc_dropped_head, c->kos_inc_n,
			 (int) c->kos_inc_all, (int) c->kos_reconvert_pending);
		nsk_log(b);
	}

	/* The note resolved into <head>, so nothing was recorded -- and a
	 * request with an empty note list is exactly what makes the re-box a
	 * FULL one (`REBOXINC skip nonotes`). On olx.ua that is what scrolling
	 * costs: 39 of 58 post-load requests recorded nothing, each arming a
	 * 901-selection rebuild of 2.1-2.6 s, which an IntersectionObserver
	 * measurement then drags forward and runs synchronously inside the
	 * scroll handler (nsk_box_for_measure -> html_kos_flush_reconvert).
	 *
	 * Head content has no boxes, so this mutation cannot have changed the
	 * rendering by itself. What its <style> text DOES change travels
	 * through the sheet machinery, which asks for its own re-box via
	 * html_kos_schedule_reconvert_sheet_noted() -- and that one carries
	 * the mount wave's notes, so it can still be a splice. Dropping the
	 * note while keeping the request was the worst of both: no target to
	 * rebuild, and a full rebuild anyway.
	 *
	 * Only when the list is otherwise empty. With notes already pending a
	 * re-box is already scheduled for them, and re-arming the debounce
	 * here would only push it further out. */
	if (nsk_inc_dropped_head && c->kos_inc_n == 0 &&
	    c->kos_inc_all == false) {
		{ extern void nsk_log(const char *); static int budget = 60;
		  if (budget > 0) { budget--; char b[80];
			snprintf(b, sizeof(b),
				 "REBOXHEAD dropped why=%.20s\n",
				 nsk_inc_why);
			nsk_log(b); } }
		return;
	}

	html_kos_schedule_reconvert_flavour(c, false, true);
}

/* exported interface documented in html/dom_event.h */
void html_kos_schedule_style_reconvert(html_content *c)
{
	nsk_inc_why = "style";
	html_kos_schedule_reconvert_flavour(c, false, false);
}

/* exported interface documented in html/dom_event.h */
void html_note_element_state_change(html_content *c, dom_node *node)
{
	dom_node *sib = NULL;
	int n = 0;

	if (c == NULL || node == NULL) {
		return;
	}

	/* :has() looks DOWN, so a state change can alter what an ancestor
	 * matches, and no sibling-scoped note covers that. Nothing narrower
	 * is available while that gap stands (see the KNOWN GAP note on
	 * html_style_cache_note_child_change_inner), so the document-wide
	 * answer stays for documents that use it.
	 *
	 * ...but only when some :has() argument can SEE checkedness. The
	 * flag alone says the document uses :has() somewhere, which by now
	 * most of them do, and the answer it bought was the most expensive
	 * one there is: flush every cached style, then an un-noted re-box,
	 * which is what sets kos_inc_all and rebuilds the whole box tree.
	 * nba.com pays it four times a load -- React sets `input.checked`
	 * during hydration -- at 1500-1900 selections and 1.9-3.7 s each,
	 * inside the commit slice, and its four :has() uses are
	 * `:has(> img)`, `:has([style*="display:none"])`,
	 * `:has(button:disabled)` and `:has(iframe[src*="twitter.com"])`.
	 * Not one of them can tell whether a box is ticked. */
	if (html_style_features_has(c)) {
		/* The states this entry point reports. Checkedness is the
		 * only one without an attribute behind it, and `:default`
		 * moves with it on a form's default control. */
		static const char *const checked_states[] = {
			"checked", "indeterminate", "default"
		};

		if (html_style_features_has_state(c, checked_states,
				(int) (sizeof(checked_states) /
				       sizeof(checked_states[0])))) {
			html_style_cache_flush(c);
			html_kos_schedule_style_reconvert(c);
			{ extern void nsk_log(const char *);
			  static int budget = 8;
			  if (budget > 0) { budget--;
				nsk_log("HASSTATE checked: document-wide\n"); } }
			return;
		}
		{ extern void nsk_log(const char *); static int budget = 8;
		  if (budget > 0) { budget--;
			nsk_log("HASSTATE checked: scoped (no :has sees it)\n"); } }
	}

	html_style_cache_drop_tree(node);
	html_kos_schedule_style_reconvert_noted(c, node, NULL);

	/* `input:checked + label`, `:checked ~ .panel` and everything under
	 * them: a state change reaches following siblings exactly as a
	 * structural one does, and only when the document has sibling
	 * combinators at all. */
	if (html_style_features_sibling(c) == false) {
		return;
	}

	if (dom_node_get_next_sibling(node, &sib) != DOM_NO_ERR) {
		return;
	}
	while (sib != NULL) {
		dom_node *next = NULL;
		dom_node_type type;

		if (dom_node_get_node_type(sib, &type) == DOM_NO_ERR &&
		    type == DOM_ELEMENT_NODE) {
			/* More siblings than the notes hold would end in the
			 * full rebuild anyway; take it directly instead of
			 * walking a long list first. */
			if (++n > NSK_KOS_INC_CAP / 2) {
				dom_node_unref(sib);
				html_style_cache_flush(c);
				html_kos_schedule_style_reconvert(c);
				return;
			}
			html_style_cache_drop_tree(sib);
			html_kos_schedule_style_reconvert_noted(c, sib, NULL);
		}

		if (dom_node_get_next_sibling(sib, &next) != DOM_NO_ERR) {
			next = NULL;
		}
		dom_node_unref(sib);
		sib = next;
	}
}

/* exported interface documented in html/dom_event.h */
void html_kos_schedule_style_reconvert_noted(html_content *c,
					     dom_node *a, dom_node *b)
{
	nsk_inc_why = "style-noted";

	/* A NULL side is "nothing changed on this side of the move", not
	 * "unknown scope": the caller passes the two ends of a hover/focus
	 * move and one of them can be absent. An empty pair, though, says
	 * nothing at all, and must veto the incremental path the way any
	 * un-noted request does. */
	if (a == NULL && b == NULL) {
		html_kos_schedule_reconvert_flavour(c, false, false);
		return;
	}

	if (a != NULL)
		html_kos_inc_note(c, a);
	if (b != NULL)
		html_kos_inc_note(c, b);

	html_kos_schedule_reconvert_flavour(c, false, true);
}

/* exported interface documented in html/dom_event.h */
void html_kos_schedule_reconvert_urgent_noted(html_content *c, dom_node *scope)
{
	nsk_inc_why = "urgent-noted";

	if (scope == NULL) {
		html_kos_schedule_reconvert_flavour(c, true, false);
		return;
	}

	html_kos_inc_note(c, scope);
	html_kos_schedule_reconvert_flavour(c, true, true);
}

/* exported interface documented in html/dom_event.h */
void html_kos_state_change_noted(html_content *c, dom_node *n, bool urgent)
{
	dom_node *convicted[NSK_INVAL_COLLECT_MAX];
	int nconvicted, k;
	bool over;

	/* Collect who the sibling-scope invalidation convicts, the way the
	 * removal path does: those ARE the elements whose selection can
	 * have moved, and each is noted on its own. Overflow keeps the
	 * attr path's answer and notes the parent. */
	nsk_inval_collect_n = 0;
	nsk_inval_collect_over = false;

	/* TEMPORARY (r/KolibriOS): the whole-document style-cache drops that
	 * precede each post-load full re-box begin with <BODY> through
	 * html_style_cache_invalidate_scope(), and this is its one caller
	 * besides the hover chain. A popover's scope is its panel's PARENT
	 * (popover.c), and a panel hung straight off <body> makes that the
	 * page. Name the scope and the caller -- popover_state_changed(),
	 * a form control, <details> -- next to hover.c's HOVERINV lines, so
	 * the log says which of the two it is. */
	{
		extern void nsk_log(const char *);
		static int budget = 80;

		if (budget > 0) {
			dom_string *nm = NULL;
			char b[112];

			budget--;
			dom_node_get_node_name(n, &nm);
			snprintf(b, sizeof(b),
				 "STATECHG scope=<%.24s> urgent=%d from=%p\n",
				 nm ? dom_string_data(nm) : "?", (int) urgent,
				 __builtin_return_address(0));
			nsk_log(b);
			if (nm != NULL)
				dom_string_unref(nm);
		}
	}

	html_style_cache_invalidate_scope(c, n);
	nconvicted = nsk_inval_collect_n;
	for (k = 0; k < nconvicted; k++)
		convicted[k] = nsk_inval_collected[k];
	over = nsk_inval_collect_over;
	nsk_inval_collect_n = -1;

	nsk_inc_why = urgent ? "state-urgent" : "state";

	if (over) {
		dom_node *parent = NULL;

		if (dom_node_get_parent_node(n, &parent) != DOM_NO_ERR)
			parent = NULL;
		html_kos_inc_note(c, parent != NULL ? parent : n);
		if (parent != NULL)
			dom_node_unref(parent);
	} else {
		html_kos_inc_note(c, n);
		for (k = 0; k < nconvicted; k++)
			html_kos_inc_note(c, convicted[k]);
	}

	{ extern void nsk_log(const char *);
	  static int budget = 200;

	  if (budget > 0) { budget--; char b[200], d1[72];
		nsk_rebox_target_desc(n, d1, sizeof(d1));
		snprintf(b, sizeof(b),
			 "STATENOTE <%s> convicted=%d over=%d urgent=%d\n",
			 d1, nconvicted, (int) over, (int) urgent);
		nsk_log(b); } }

	for (k = 0; k < nconvicted; k++)
		dom_node_unref(convicted[k]);

	html_kos_schedule_reconvert_flavour(c, urgent, true);
}

/* exported interface documented in html/dom_event.h
 *
 * A sheet change PROVEN to be an append-only class-led edit (see
 * html_css_slot_change_append_safe): the re-box it asks for is fully
 * described by the mutation notes already recorded for the mount wave that
 * inserted the rules, so it must not veto the incremental path. With no
 * notes recorded the incremental path declines by itself and the re-box is
 * full anyway -- fail-safe either way. */
void html_kos_schedule_reconvert_sheet_noted(html_content *c)
{
	/* The mount wave's insert notes are usually consumed by the time the
	 * sheet append lands; its rules can only match the subtrees that
	 * re-box just rebuilt, so those targets ARE the notes ("skip
	 * nonotes" -> full document rebuild otherwise). */
	if (c->kos_inc_n == 0 && c->kos_inc_all == false &&
	    c->kos_inc_recent_n > 0) {
		int i;

		for (i = 0; i < c->kos_inc_recent_n &&
			     c->kos_inc_n < NSK_KOS_INC_CAP; i++)
			c->kos_inc[c->kos_inc_n++] =
				dom_node_ref(c->kos_inc_recent[i]);
		nsk_inc_why = "sheet-recent";
	} else {
		nsk_inc_why = "sheet";
	}

	html_kos_schedule_reconvert_flavour(c, false, true);
}

/* exported interface documented in html/dom_event.h */
void html_kos_schedule_reconvert_urgent(html_content *c)
{
	nsk_inc_why = "urgent";
	html_kos_schedule_reconvert_flavour(c, true, false);
}

/* --- end ColibriOS dynamic-DOM support --------------------------------- */

/**
 * callback for DOMCharacterDataModified end type
 *
 * Character data feeds no selector libcss knows, so the mutation cannot
 * change what matches anywhere; mark the DOMSubtreeModified that follows
 * (dispatched at the text node's parent) as accounted for, or it would
 * flush the whole style cache for every text update.
 */
static void
dom_default_action_DOMCharacterDataModified_cb(struct dom_event *evt, void *pw)
{
	html_content *htmlc = pw;
	dom_event_target *node = NULL;
	dom_node *parent = NULL;
	bool trusted = false;

	if (dom_event_get_is_trusted(evt, &trusted) != DOM_NO_ERR ||
			trusted == false)
		return;

	if (dom_event_get_target(evt, &node) != DOM_NO_ERR || node == NULL)
		return;

	if (dom_node_get_parent_node((dom_node *) node, &parent) ==
			DOM_NO_ERR && parent != NULL) {
		/* One selector DOES see character data: :empty stops
		 * matching when a text child gains content. When any sheet
		 * uses it, retire the parent's cached style rather than
		 * pretending text edits are invisible. */
		if (html_style_features_empty(htmlc)) {
			html_style_cache_drop_tree(parent);
		}
		htmlc->style_cache_attr_token = parent;
		htmlc->style_cache_attr_quiet = false;
		htmlc->style_cache_attr_rebox_quiet = false;
		html_kos_dirty_note_node(htmlc, parent);
		dom_node_unref(parent);
	}

	dom_node_unref(node);
}

/**
 * callback for DOMSubtreeModified end type
 */
static void
dom_default_action_DOMSubtreeModified_cb_inner(struct dom_event *evt, void *pw);

/* See dom_default_action_DOMAttrModified_cb() for why this is split. */
static void
dom_default_action_DOMSubtreeModified_cb(struct dom_event *evt, void *pw)
{
	uint64_t t0 = nsk_prof_begin();

	dom_default_action_DOMSubtreeModified_cb_inner(evt, pw);
	nsk_prof_end(NSK_PROF_DOM_SUBMOD, t0);
}

static void
dom_default_action_DOMSubtreeModified_cb_inner(struct dom_event *evt, void *pw)
{
	dom_event_target *node;
	dom_node_type type;
	dom_exception exc;
	html_content *htmlc = pw;
	bool rebox_quiet = false;
	/* An attribute mutation that still owes a re-box. See
	 * style_cache_attr_from_attr and the TEXTAREA/INPUT case below. */
	bool attr_rebox_owed = false;
	/* For a shadow root target: the template element that stands for the
	 * fragment in the tree, held from the fragment check down to the
	 * invalidation below, which uses it as the disturbed scope. */
	dom_node *frag_scope = NULL;

	exc = dom_event_get_target(evt, &node);
	if ((exc == DOM_NO_ERR) && (node != NULL)) {
		if (htmlc->title == (dom_node *)node) {
			/* Node is our title node */
			html_process_title(htmlc, (dom_node *)node);
			dom_node_unref(node);
			return;
		}

		/* A DocumentFragment's contents changing is off-tree (see the
		 * same case in DOMNodeInserted): nothing rendered depends on
		 * it, so it must not flush the style cache -- which the
		 * fall-through below does for any target that is not the
		 * attribute token. Polymer stamps every template through a
		 * fragment, node by node. */
		exc = dom_node_get_node_type(node, &type);
		if (exc == DOM_NO_ERR && type == DOM_DOCUMENT_FRAGMENT_NODE) {
			frag_scope = html_kos_fragment_template(
					(dom_node *) node);

			if (frag_scope == NULL) {
				dom_node_unref(node);
				return;
			}
			/* A shadow root's content: rendered, so the
			 * invalidation below is owed after all -- and the
			 * template is the element it is owed AT. Kept rather
			 * than dropped here: a fragment is not an element and
			 * has no parent, so without it the scope test below
			 * fell through to retiring the whole document's
			 * selections. That is one flush per mutation inside
			 * ANY shadow tree, which on a page built out of
			 * custom elements is most of them -- reddit.com
			 * reached `SCFLUSH n=1600` and answered 14215 of its
			 * 27881 selections `SELMISS2 gen=`, i.e. the cache
			 * had been thrown away under them. */
		}

		/* Style cache: libdom dispatches this after every mutation,
		 * including ones with no more specific event of their own (a
		 * text node's data changing, say). The DOMAttrModified that
		 * ran just before leaves a token when it has already narrowed
		 * the invalidation down to one element; without one, assume
		 * the worst. */
		if ((dom_node *) node != htmlc->style_cache_attr_token &&
		    (dom_node *) node == nsk_rm_quiet_parent)
			rebox_quiet = true;	/* the removal's second event */
		if ((dom_node *) node != htmlc->style_cache_attr_token)
			nsk_rm_quiet_parent = NULL;
		if ((dom_node *) node == htmlc->style_cache_attr_token) {
			bool attr_quiet = htmlc->style_cache_attr_quiet;

			rebox_quiet = htmlc->style_cache_attr_rebox_quiet;
			attr_rebox_owed = htmlc->style_cache_attr_from_attr ==
					(dom_node *) node;
			htmlc->style_cache_attr_token = NULL;
			htmlc->style_cache_attr_quiet = false;
			htmlc->style_cache_attr_rebox_quiet = false;
			htmlc->style_cache_attr_from_attr = NULL;

			/* The attribute mutation this event is the tail of
			 * was PROVEN to change nothing renderable, so there
			 * is nothing for a re-box to do. This skip is the
			 * whole point of the proof: without it every
			 * data-state stamp a scroll handler makes buys the
			 * full re-box/reformat/repaint pipeline. */
			if (attr_quiet) {
				/* The token is an element, so a fragment
				 * target never gets here -- released anyway
				 * rather than left to the next reader of
				 * this branch. */
				if (frag_scope != NULL) {
					dom_node_unref(frag_scope);
					frag_scope = NULL;
				}
				dom_node_unref(node);
				return;
			}
		} else {
			/* No token: nothing narrowed this one down for us.
			 * The event is dispatched AT the element whose
			 * contents changed, though, so the disturbed scope is
			 * that element's subtree plus whatever its sibling
			 * position can reach -- exactly what
			 * html_style_cache_note_child_change() bounds for an
			 * insertion. Retiring the WHOLE document's selections
			 * instead was 7200 full flushes a load (`SCFLUSH
			 * n=7200`, 23 of 40 sampled from here), which is why
			 * 12.6k elements cost 44-52k selections: 206 of 590
			 * sampled SELMISS said `generation`, i.e. the cache
			 * had been thrown away under them.
			 *
			 * A text node target is handled the same way through
			 * its parent, and a shadow root through the template
			 * that stands for it. */
			/* BISECT-B: this hunk back to WIP; only the `quiet`
			 * one above stays at HEAD behaviour. */
			dom_node *scope = NULL;
			dom_node_type ttype = (dom_node_type) 0;

			if (frag_scope != NULL) {
				/* A template's content fragment.
				 *
				 * In its shadow-root form the content IS
				 * rendered, but the flat tree enters it from
				 * the HOST -- html_shadow_first_child() reads
				 * the host's `__ns_key_shadow_root` -- so the
				 * host is where the drop has to start.
				 * Dropping the template's own subtree would
				 * reach nothing: libdom parents a template's
				 * children under the fragment, not under the
				 * element. The walk from the host covers the
				 * shadow tree AND the light children the
				 * slots pull into it, and nothing outside a
				 * host's flat subtree can match differently
				 * because something inside its shadow tree
				 * moved: `:has()` does not cross the
				 * boundary, `:host` reads the host's own
				 * attributes, and the host keeps its sibling
				 * position throughout.
				 *
				 * A plain <template> in the document is inert
				 * markup -- nothing rendered depends on it,
				 * so there is nothing to invalidate at all. */
				dom_node *host = NULL;

				if (html_shadow_is_root_template(frag_scope) &&
				    dom_node_get_parent_node(frag_scope,
						&host) == DOM_NO_ERR &&
				    host != NULL) {
					html_style_cache_drop_flat_tree(host);
					dom_node_unref(host);
				}
				dom_node_unref(frag_scope);
				frag_scope = NULL;
			} else {
				if (dom_node_get_node_type(node, &ttype) ==
						DOM_NO_ERR &&
				    ttype == DOM_ELEMENT_NODE) {
					scope = dom_node_ref((dom_node *) node);
				} else if (dom_node_get_parent_node(
						(dom_node *) node,
						&scope) != DOM_NO_ERR) {
					scope = NULL;
				}

				/* Nothing to climb from AND nothing rendered
				 * hangs off it: the target matched no
				 * selector in this document, so it can
				 * invalidate none. The removal handler makes
				 * the same argument for the same shape of
				 * node, beside its own flush. */
				if (scope == NULL &&
				    dom_node_in_document((dom_node *) node) ==
						false) {
					dom_node_unref(node);
					return;
				}

				if (scope != NULL) {
					dom_node *sparent = NULL;

					if (dom_node_get_parent_node(scope,
							&sparent) ==
							DOM_NO_ERR &&
					    sparent != NULL) {
						html_style_cache_note_child_change(
							htmlc, sparent, scope);
						dom_node_unref(sparent);
					} else {
						html_style_cache_drop_tree(
							scope);
					}
					dom_node_unref(scope);
				} else {
					/* In the document, nothing above it:
					 * the Document itself, in practice.
					 * Named, because everything else that
					 * used to land here has been given a
					 * narrower answer above and the next
					 * log has to be able to say whether
					 * any of it still does -- SCFLUSH's
					 * `from=` cannot tell these apart. */
					{
						extern void nsk_log(const char *);
						static int budget = 12;
						dom_string *nm = NULL;

						if (budget > 0) {
							char b[96];

							budget--;
							dom_node_get_node_name(
								(dom_node *) node,
								&nm);
							snprintf(b, sizeof(b),
								 "SCFLUSHWHO submod <%.40s> type=%d\n",
								 nm ? dom_string_data(nm) : "?",
								 (int) ttype);
							nsk_log(b);
							if (nm != NULL)
								dom_string_unref(nm);
						}
					}
					html_style_cache_flush(htmlc);
				}
			}
		}

		exc = dom_node_get_node_type(node, &type);

		/* A character-data edit inside a <style> is a stylesheet
		 * edit: the event target is the text node, so the element
		 * case below never sees it (Acid3 test 72 pokes
		 * styleSheets[0].ownerNode.firstChild.data directly). */
		if ((exc == DOM_NO_ERR) && (type == DOM_TEXT_NODE) &&
		    nsoption_bool(author_level_css)) {
			dom_node *parent = NULL;

			if (dom_node_get_parent_node(node, &parent) ==
					DOM_NO_ERR && parent != NULL) {
				dom_node_type ptype;
				dom_html_element_type ptag;

				if (dom_node_get_node_type(parent, &ptype) ==
						DOM_NO_ERR &&
				    ptype == DOM_ELEMENT_NODE &&
				    ((dom_html_element_get_tag_type(
						(dom_html_element *)parent,
						&ptag) == DOM_NO_ERR &&
				      ptag == DOM_HTML_ELEMENT_TYPE_STYLE) ||
				     html_css_foreign_style_element(parent))) {
					html_css_update_style(htmlc, parent);
				}
				dom_node_unref(parent);
			}
		}

		if ((exc == DOM_NO_ERR) && (type == DOM_ELEMENT_NODE)) {
			/* an element node has been modified */
			dom_html_element_type tag_type;

			exc = dom_html_element_get_tag_type(node, &tag_type);
			if (exc != DOM_NO_ERR) {
				tag_type = DOM_HTML_ELEMENT_TYPE__UNKNOWN;
			}
			if (tag_type == DOM_HTML_ELEMENT_TYPE__UNKNOWN &&
			    html_css_foreign_style_element((dom_node *) node)) {
				tag_type = DOM_HTML_ELEMENT_TYPE_STYLE;
			}

			switch (tag_type) {
			case DOM_HTML_ELEMENT_TYPE_STYLE:
				if (nsoption_bool(author_level_css)) {
					html_css_update_style(htmlc,
							(dom_node *)node);
				}
				break;
			case DOM_HTML_ELEMENT_TYPE_TEXTAREA:
			case DOM_HTML_ELEMENT_TYPE_INPUT:
				html_texty_element_update(htmlc,
						(dom_node *)node);

				/* A form control's box is not made of its
				 * text alone. An ATTRIBUTE change that the
				 * restyle could not apply where the element
				 * stands has to rebuild it like any other
				 * element's -- `style.display = "none"` most
				 * of all, which otherwise left the widget
				 * laid out and drawn with the page arranged
				 * around it. notepad.taldarin.dev hides its
				 * <textarea> exactly that way when the
				 * Preview tab is chosen, and the rendered
				 * note sat below the still-present editor,
				 * halfway down an otherwise empty pane.
				 *
				 * Only an attribute, and only one not proven
				 * quiet: a `.value` write arrives here with
				 * no token at all, and rebuilding the widget
				 * under it would destroy the focused,
				 * half-typed field -- the CodeMirror case in
				 * the inline-style handler. */
				if (attr_rebox_owed && rebox_quiet == false &&
				    html_kos_is_root_element(
						(dom_node *) node) == false) {
					nsk_inc_why = "submod-control";
					html_kos_schedule_reconvert_noted(
						htmlc, (dom_node *) node);
				}
				break;
			default:
				/* ColibriOS: any other post-load mutation
				 * (class/attribute change, text change)
				 * schedules a debounced re-box so the page
				 * actually updates */
				nsk_dom_trace_node("submod", (dom_node *)node);
				/* TEMPORARY (flexmaxh rebox loop): who keeps
				 * mutating the DOM, and was the mutation made
				 * by the re-box itself? Bounded so a real page
				 * cannot flood the log. */
				{ extern void nsk_log(const char *);
				  static int budget = 200;
				  static int done_budget = 60;
				  bool is_done = content__get_status(
					&htmlc->base) == CONTENT_STATUS_DONE;
				  /* The load-time flood spends `budget` long
				   * before the storm; keep a separate reserve
				   * for mutations arriving after DONE, which
				   * are the ones driving it. */
				  if (budget <= 0 && is_done && done_budget > 0) {
					done_budget--;
					budget = 1;
				  }
				  if (budget > 0) {
					dom_string *nn = NULL;
					char b[160];
					budget--;
					dom_node_get_node_name(node, &nn);
					snprintf(b, sizeof(b),
					  "SUBMOD tag=%d name=%.20s inconv=%d "
					  "reflow=%d status=%d\n",
					  (int) tag_type,
					  nn ? dom_string_data(nn) : "?",
					  htmlc->box_conversion_context != NULL,
					  (int) htmlc->reflowing,
					  (int) content__get_status(&htmlc->base));
					if (nn) dom_string_unref(nn);
					nsk_log(b);
				  } }
				/* DOMSubtreeModified is dispatched at the
				 * element whose contents changed (libdom
				 * fires it for attribute and text changes
				 * too), so the target IS the dirty scope.
				 *
				 * Unless an insertion just noted the inserted
				 * node itself: this note names its PARENT and
				 * would widen that one for nothing. */
				if (rebox_quiet) {
					break;
				}

				/* DOMSubtreeModified fired AT the root element
				 * says a child of <html> came or went, and
				 * nothing more: a change to <body>, or to any
				 * other rendered root child
				 * (box_root_child_unrendered()), arrives as
				 * its own event, and the insertion and
				 * removal paths note the node itself. So this
				 * note can only ever name <html>, whose box is
				 * the root and has no parent to splice
				 * against. It resolved to nothing and
				 * bought a FULL re-box every time: 7 of them
				 * on airbnb, `INCROOT why=submod` against
				 * `INCDRY HTML:noparent`, and the thing being
				 * added and removed was the invisible
				 * <browser-font-size> probe. */
				if (html_kos_is_root_element((dom_node *) node)) {
					{ extern void nsk_log(const char *);
					  static int budget = 20;
					  if (budget > 0) { budget--;
						nsk_log("SUBMODROOT ignored\n");
					  } }
					break;
				}

				nsk_inc_why = "submod";
				html_kos_schedule_reconvert_noted(htmlc,
						(dom_node *) node);
				break;
			}
		}
		dom_node_unref(node);
	}
}


/**
 * callback for default action finished
 */
static void
dom_default_action_finished_cb(struct dom_event *evt, void *pw)
{
	html_content *htmlc = pw;

	if (htmlc->jsthread != NULL)
		js_event_cleanup(htmlc->jsthread, evt);
}


/**
 * The Window's turn on the propagation path, either end of it.
 *
 * libdom builds a node event's path from the target up to the Document and
 * stops there, the Window not being a node. Per DOM the path has one more
 * entry: window's capture listeners run before the tree's, its bubbling
 * listeners (and window.on<type>) after the document's. The started and
 * end/prevented default-action hooks bracket libdom's loop exactly, so they
 * are where those two steps go. The JS side decides whether there is
 * anything to run (a listener of that type on the window, a target in the
 * document, an event that bubbles and was not stopped), so this costs one
 * table lookup for the events nobody listens for there.
 *
 * reddit.com is where the missing tail showed: <shreddit-app> listens for
 * its own `faceplate-track` events on window, so the screen-view event that
 * reached the document went nowhere, the telemetry POST that answers it
 * with x-verified-res was never made, and every faceplate-partial -- the
 * feed's next page among them -- stayed queued behind that answer.
 */
static void
dom_default_action_window_capture_cb(struct dom_event *evt, void *pw)
{
	html_content *htmlc = pw;

	if (htmlc->jsthread != NULL && htmlc->document != NULL) {
		js_fire_window_dom_event_phase(htmlc->jsthread, evt,
				(dom_node *) htmlc->document, true);
	}
}

static void
dom_default_action_window_bubble_cb(struct dom_event *evt, void *pw)
{
	html_content *htmlc = pw;

	if (htmlc->jsthread != NULL && htmlc->document != NULL) {
		js_fire_window_dom_event_phase(htmlc->jsthread, evt,
				(dom_node *) htmlc->document, false);
	}
}


/* exported interface documented in html/dom_event.c */
dom_default_action_callback
html_dom_event_fetcher(dom_string *type,
		  dom_default_action_phase phase,
		  void **pw)
{
	NSLOG(netsurf, DEEPDEBUG,
	      "phase:%d type:%s", phase, dom_string_data(type));

	if (phase == DOM_DEFAULT_ACTION_STARTED) {
		return dom_default_action_window_capture_cb;
	} else if (phase == DOM_DEFAULT_ACTION_PREVENTED) {
		return dom_default_action_window_bubble_cb;
	} else if (phase == DOM_DEFAULT_ACTION_END) {
		if (dom_string_isequal(type, corestring_dom_DOMNodeInserted)) {
			return dom_default_action_DOMNodeInserted_cb;
		} else if (dom_string_isequal(type, corestring_dom_DOMNodeInsertedIntoDocument)) {
			return dom_default_action_DOMNodeInsertedIntoDocument_cb;
		} else if (dom_string_isequal(type, corestring_dom_DOMNodeRemoved)) {
			return dom_default_action_DOMNodeRemoved_cb;
		} else if (dom_string_isequal(type, corestring_dom_DOMAttrModified)) {
			return dom_default_action_DOMAttrModified_cb;
		} else if (dom_string_isequal(type, corestring_dom_DOMSubtreeModified)) {
			return dom_default_action_DOMSubtreeModified_cb;
		} else if (dom_string_isequal(type, corestring_dom_DOMCharacterDataModified)) {
			return dom_default_action_DOMCharacterDataModified_cb;
		}
		return dom_default_action_window_bubble_cb;
	} else if (phase == DOM_DEFAULT_ACTION_FINISHED) {
		return dom_default_action_finished_cb;
	}
	return NULL;
}

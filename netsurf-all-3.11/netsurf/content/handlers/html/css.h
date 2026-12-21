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
 * HTML content handler CSS interface.
 */

#ifndef NETSURF_HTML_CSS_H
#define NETSURF_HTML_CSS_H

#include <dom/dom.h>

/**
 * Initialise html content css handling.
 *
 * \return NSERROR_OK on success else error code
 */
nserror html_css_init(void);

/**
 * Finalise html content css handling.
 */
void html_css_fini(void);

/**
 * create a new css selection context for an html content.
 *
 * \param c The html content to create css selction on.
 * \param select_ctx A pointer to receive the new context.
 * \return NSERROR_OK on success and \a select_ctx updated else error code
 */
nserror html_css_new_selection_context(struct html_content *c, css_select_ctx **select_ctx);

/**
 * Tree scope of a shadow root that has no stylesheet of its own.
 *
 * Scope ids are minted from a shadow sheet's text, so a shadow root with
 * neither <style> nor <link> has none -- and reporting the document scope for
 * its content would let every document rule inside, which is the one thing
 * shadow encapsulation exists to prevent. This value stands in: no sheet can
 * carry it (html_css_shadow_id() will not produce it), so it closes the gate
 * without opening anything.
 */
#define HTML_CSS_SHADOW_SCOPE_BARE 0xffffffffu

/**
 * Find the tree scope a node belongs to.
 *
 * Backs the libcss node_scope selection handler. A node inside a declarative
 * shadow root reports the scope of that tree; the host itself reports the
 * document scope plus, in \a host_scope, the scope it hosts, so that its own
 * tree's `:host` rules can still reach it.
 *
 * \param node           DOM node to look up
 * \param scope          Receives the node's tree scope, 0 for the document
 * \param host_scope     Receives the scope this node hosts, else 0
 * \param slot_scopes    Array of CSS_MAX_SLOT_SCOPES, filled with the scopes
 *                       this node is slotted into, nearest slot first
 * \param n_slot_scopes  Receives how many were written, 0 when not slotted
 */
void html_css_node_scope(struct dom_node *node, uint32_t *scope,
		uint32_t *host_scope, uint32_t *slot_scopes,
		uint32_t *n_slot_scopes);

/**
 * Tree scope a node lives in: the shadow tree enclosing it, 0 for the
 * document, HTML_CSS_SHADOW_SCOPE_BARE for a shadow tree with no sheet.
 *
 * The `scope` half of html_css_node_scope(), on its own, for the ancestor
 * walk: a slotted node's flat parent is the slot belonging to the tree whose
 * sheet is currently being matched, which means asking each slot in the chain
 * which tree it is in.
 *
 * \param node  Node to look up
 */
uint32_t html_css_tree_scope(struct dom_node *node);

/**
 * Find the shadow host of a node, if it is inside a declarative shadow root.
 *
 * Backs the libcss node_shadow_host selection handler, which is the step
 * `::part()` takes out of a shadow tree.
 *
 * \param node  Node to look up from
 * \param host  Receives a referenced host element, or NULL if not wanted
 * \return true if \a node is inside a declarative shadow root
 */
bool html_css_shadow_host(struct dom_node *node, struct dom_node **host);

/**
 * Initialise core stylesheets for a content
 *
 * \param c content structure to update
 * \return NSERROR_OK on success or error code
 */
nserror html_css_new_stylesheets(struct html_content *c);

/**
 * Initialise quirk stylesheets for a content
 *
 * \param c content structure to update
 * \return NSERROR_OK on success or error code
 */
nserror html_css_quirks_stylesheets(struct html_content *c);

/**
 * Free all css stylesheets associated with an HTML content. 
 *
 * \param html The HTML content to free stylesheets from.
 * \return NSERROR_OK on success or error code.
 */
nserror html_css_free_stylesheets(struct html_content *html);

/**
 * Drop every compiled stylesheet no document is still selecting against.
 *
 * For the low-memory path; the ordinary budget trim happens on its own.
 */
void html_css_sheet_cache_trim(void);

/**
 * determine if any of the stylesheets were loaded insecurely
 *
 * \param htmlc The HTML content to check.
 * \return true if there were insecurely loadd stylesheets else false.
 */
bool html_css_saw_insecure_stylesheets(struct html_content *htmlc);

/**
 * process a css stylesheet dom LINK node 
 *
 * \param htmlc The HTML content.
 * \param node the DOM link node to process. 
 * \return true on success else false.
 */
bool html_css_process_link(struct html_content *htmlc, dom_node *node);

/**
 * Handle the href of an already-inserted LINK element being changed.
 *
 * Marks the sheet the element loaded previously (if any) unused and starts a
 * fetch for the new href. Sites commonly park an empty
 * `<link rel="stylesheet">` in the head and point it at the real theme from a
 * script, which DOMNodeInserted alone never sees.
 *
 * \param htmlc The html content containing the DOM
 * \param node  The LINK element whose href changed
 * \return true on success
 */
bool html_css_update_link(struct html_content *htmlc, dom_node *node);

/**
 * a LINK element's rel attribute changed
 *
 * A page can park a stylesheet as something the browser will fetch but not
 * apply -- `rel="prefetch"` or `rel="preload"` with `as="style"` -- and then
 * promote it later with `link.rel = "stylesheet"`. bing.com's autosuggest
 * drawer is styled entirely by such a sheet (`<link id="as-css-link"
 * rel="prefetch" ...>`, flipped by a deferred script), so without this the
 * suggestion list drew as bare text over the page background: no white
 * panel, no shadow, no rounded corners.
 *
 * \param htmlc The html content containing the DOM
 * \param node  The LINK element whose rel changed
 * \return true on success
 */
bool html_css_link_rel_changed(struct html_content *htmlc, dom_node *node);

/**
 * process a css style dom node 
 *
 * \param htmlc The HTML content.
 * \param node the DOM node to process. 
 * \return true on success else false.
 */
bool html_css_process_style(struct html_content *htmlc, dom_node *node);

/**
 * Is this element a <style> the HTML parser put in the SVG namespace?
 *
 * Such an element carries no dom_html_element_type, so every tag-type test
 * for <style> misses it -- yet its rules apply to the whole document.
 *
 * \param n the DOM node to test.
 * \return true if n is a foreign-namespace <style> element.
 */
bool html_css_foreign_style_element(dom_node *n);

/**
 * process a css style dom node update 
 *
 * \param htmlc The HTML content.
 * \param node the DOM node to process. 
 * \return true on success else false.
 */
bool html_css_update_style(struct html_content *htmlc, dom_node *node);

/**
 * Synchronously recompile dirty inline sheets and rebuild the selection
 * context if a rebuild is pending. For getComputedStyle()-style callers
 * that must observe a script's <style> edits immediately.
 */
void html_css_flush_pending_styles(struct html_content *htmlc);

/**
 * Bring pending LOCAL sheets into the live selection context before an
 * attribute-driven restyle selects against it.
 *
 * A CSS-in-JS runtime inserts a component's rules through the CSSOM and
 * stamps the class that uses them in the same commit; in a browser the
 * inline sheet applies synchronously, so the restyle the class change
 * triggers sees the rules. Here the text write, the recompile and the
 * context rebuild are all deferred, and a class no live rule names is
 * selected as if it had none. This folds armed CSSOM edits into their
 * <style> text, and -- when a pending inline sheet names one of
 * \a classes (or a rebuild is already owed) -- runs the same synchronous
 * completion getComputedStyle() uses, so the caller can select against the
 * edited rules. Cheap when nothing is pending, which is nearly always.
 *
 * \param htmlc    The HTML content.
 * \param why      Tag for the trace line.
 * \param classes  Class tokens the mutation ADDED that no live rule keys on.
 * \param nclasses Number of entries in \a classes; 0 completes unconditionally.
 * \return true if the context was brought up to date and features/selection
 *         should be re-evaluated.
 */
bool html_css_complete_local_sheets(struct html_content *htmlc,
				    const char *why,
				    struct lwc_string_s **classes,
				    int nclasses);

/** CSSOM sheet models (CSSStyleSheet.bnd) holding edits not yet folded into
 * their <style> text. Kept by the binding; read here as the cheap "is any
 * CSSOM work pending" test. */
extern unsigned int nsk_cssom_armed;

/** Folds every such model into its text now. Installed by the binding on its
 * first armed flush; NULL until then. */
extern void (*nsk_cssom_sync_hook)(void);

/**
 * Is an author INLINE sheet (x-ns-css:) still in flight -- edited but not
 * recompiled, or recompiled but not yet DONE -- and has it been so for less
 * than the deferral bound?
 *
 * A full re-box built while such a sheet is missing selects against an
 * incomplete sheet set: a theme switch that swaps a CSS-in-JS sheet is
 * rebuilt once without the new rules and once more with them. A browser
 * never has that state (an inline <style> applies synchronously), so the
 * pre-paint and timer-driven re-boxes defer to the sheet's own completion
 * while this returns true. Network <link> sheets are not waited for --
 * browsers render without a still-loading link -- and a slot that stays
 * in flight past the bound stops vetoing, so a sheet that never finishes
 * (a dead network @import) costs at most the bound.
 */
bool html_css_inline_sheet_inflight(struct html_content *htmlc);

/**
 * Retire every author sheet whose node lives inside the subtree being
 * removed at \a root. Called from the DOMNodeRemoved default action, i.e.
 * before the detach happens.
 */
bool html_css_note_subtree_removed(struct html_content *htmlc,
				   dom_node *root);

/**
 * Note that a <style> or <link> element left the document.
 *
 * Marks the matching stylesheet slot unused and schedules a selection-context
 * rebuild plus restyle, so the removed sheet's rules stop applying. Safe to
 * call with any node; does nothing unless the node owns a sheet.
 *
 * \param htmlc The HTML content.
 * \param node  The DOM node being removed.
 * \return true if a sheet was found and retired, false otherwise.
 */
bool html_css_note_sheet_removed(struct html_content *htmlc, dom_node *node);

/**
 * Note that the set of live author sheets has changed.
 *
 * Anything that adds, removes, replaces, enables or disables a sheet must
 * say so here: it invalidates the provisional selection context a
 * computed-style read builds during parsing, and asks the real one to be
 * rebuilt when there is one.
 *
 * \param htmlc The HTML content.
 */
void html_css_note_sheets_changed(struct html_content *htmlc);

/**
 * Has the sheet this <link> (or <style>) points at finished loading?
 *
 * `LinkStyle.sheet` is null until the associated CSS style sheet exists, and
 * a loader is entitled to read that as "still coming". Ours answered with a
 * CSSStyleSheet object from the moment the element was parsed -- and one whose
 * cssRules is empty, because a link's rules are not in the node's text. A
 * loader that probes
 *
 *	if (!el.sheet) return "loading";
 *	return el.sheet.cssRules.length > 0 ? "loaded" : "errored";
 *
 * therefore called every one of the page's stylesheets broken before its
 * first byte had arrived. temu.com does exactly that, in a microtask armed
 * during the parse: seven sheets, seven `css_link_error` reports, seven
 * refetches from a second CDN host, and the page's own CSS budget spent
 * twice over (2026-09-04 sweep).
 *
 * \param htmlc The HTML content, may be NULL.
 * \param node  The <link> or <style> element, may be NULL.
 * \return true once the element owns a sheet that has been fetched and
 *         parsed; false while it is in flight, and for an element that owns
 *         no sheet at all.
 */
bool html_css_sheet_loaded(struct html_content *htmlc, dom_node *node);

/** Free the late-sheet delta (content teardown). */
void html_css_sheet_delta_fini(struct html_content *c);


/**
 * Does this element's `media` attribute apply to us?
 *
 * True when there is no media attribute at all. Asked of a <link> before it
 * is fetched and again of every slot as the selection context is rebuilt, so
 * a script that rewrites `media` (the `media="print"` lazy-CSS idiom) is
 * followed rather than frozen.
 *
 * \param node The <link> or <style> element, may be NULL.
 */
bool html_css_media_applies(dom_node *node);



extern uint64_t nsk_pend_mod_cy, nsk_pend_spin_cy, nsk_pend_late_cy;

#endif

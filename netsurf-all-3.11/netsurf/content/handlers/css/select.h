/*
 * Copyright 2009 John-Mark Bell <jmb@netsurf-browser.org>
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

#ifndef NETSURF_CSS_SELECT_H_
#define NETSURF_CSS_SELECT_H_

#include <stdint.h>

#include <dom/dom.h>

#include <libcss/libcss.h>

struct content;
struct nsurl;
struct hlcache_handle;

/**
 * Selection context
 */
typedef struct nscss_select_ctx
{
	css_select_ctx *ctx;
	bool quirks;
	struct nsurl *base_url;
	lwc_string *universal;
	const css_computed_style *root_style;
	const css_computed_style *parent_style;
	/** Innermost element under the pointer, or NULL. `:hover` matches it
	 * and every one of its ancestors, so the test is containment rather
	 * than identity. Not referenced: the selection runs to completion
	 * inside one call, and the content that owns the node outlives it. */
	struct dom_node *hover_node;
	/** The element with the input focus, or NULL. `:focus` is identity;
	 * `:focus-within` is containment, exactly as `:hover` is. Not
	 * referenced, for the same reason as \ref hover_node. */
	struct dom_node *focus_node;
} nscss_select_ctx;

css_stylesheet *nscss_create_inline_style(const uint8_t *data, size_t len,
		const char *charset, const char *url, bool allow_quirks);

/**
 * Does \a node count towards its parent's :empty state?
 *
 * Selectors: elements do, text/CDATA with non-zero data does, comments and
 * processing instructions never do. The single definition of the rule --
 * node_is_empty() applies it during selection, and the style-cache
 * invalidation on child-list changes must agree with it exactly, or an
 * element goes on matching (or missing) :empty against a stale cache.
 */
bool nscss_node_counts_for_empty(struct dom_node *node);

/**
 * Callback used to rebuild an @import'ed child sheet.
 *
 * \param child  Content of the imported sheet
 * \param pw     Client data
 * \return rebuilt sheet to register, or NULL to register the original
 */
typedef css_stylesheet *(*nscss_import_rebuild_fn)(
		struct hlcache_handle *child, void *pw);

/**
 * Create a standalone (non-inline) author stylesheet from raw bytes.
 * Used to rebuild a sheet after resolving CSS custom properties (var()).
 *
 * \a rebuild, when non-NULL, is called for each @import'ed child so the
 * caller can put a rewritten child in place of the raw one.
 */
css_stylesheet *nscss_create_sheet_from_data(const uint8_t *data, size_t len,
		const char *charset, const char *url, bool allow_quirks,
		struct hlcache_handle *import_source,
		nscss_import_rebuild_fn rebuild, void *rebuild_pw);

css_select_results *nscss_get_style(nscss_select_ctx *ctx, dom_node *n,
		const css_media *media,
		const css_unit_ctx *unit_len_ctx,
		const css_stylesheet *inline_style);

/**
 * Retire libcss's per-node selection data for one element.
 *
 * That data (bloom, flags, and the styles it selected with) is what style
 * sharing reads off a candidate sibling. Upstream it is only ever stale in
 * ways a full tree-order rebuild hides; this port re-selects elements out
 * of order (an in-place restyle, an incremental splice), so an element whose
 * class changed and has not been re-selected yet is a poisoned candidate:
 * its classes say `-c-live`, its stored style is the plain one. Called from
 * html_style_cache_drop(), which is invoked for exactly the elements whose
 * selection a mutation invalidated.
 */
void nscss_node_data_drop(dom_node *n);

/**
 * Query container width for an element whose font-size is in cqw/cqi.
 *
 * Selection runs before layout, so the first pass resolves such a font
 * against the viewport. After layout the container's width is stored on the
 * element here, and the next selection of that element uses it.
 */
struct nscss_cq_basis {
	css_fixed basis;	/**< container width in CSS px; 0 = none yet */
	css_fixed viewport;	/**< viewport width the basis was taken at */
	unsigned int rebases;	/**< re-bases at that viewport width */
	bool depends;		/**< last selection's font-size used cqw */
};

/** Live records; 0 lets a page without cqw fonts skip every lookup. */
extern unsigned int nscss_cq_records;

/** The element's record, or NULL. */
struct nscss_cq_basis *nscss_cq_basis_get(dom_node *n);

/**
 * What this node's last selection depended on (see libcss
 * css_libcss_node_data_get_taints; structure is CSS_STRUCTURE_DEP_* bits).
 * A node that was never selected, or whose data cannot be read, reports
 * every taint set: the callers use these bits to decide what an
 * invalidation may spare, and the unknown must never be spared.
 */
void nscss_node_taints(dom_node *n, uint32_t *structure, bool *pseudo);

css_computed_style *nscss_get_blank_style(nscss_select_ctx *ctx,
		const css_unit_ctx *unit_len_ctx,
		const css_computed_style *parent);


css_error named_ancestor_node(void *pw, void *node,
		const css_qname *qname, void **ancestor);

css_error node_is_visited(void *pw, void *node, bool *match);

/**
 * Summarise the value-dependent selector states of a form control.
 *
 * :placeholder-shown, :valid/:invalid, :user-valid/:user-invalid and
 * :in-range/:out-of-range are the only selectors that read a control's live
 * value, and between them they have a handful of outcomes.  Folding those into
 * one word lets a caller tell "the user typed a character" from "the user
 * typed the character that changed what matches", which is the difference
 * between one restyle per form and one restyle per keystroke.
 *
 * \param n  Element to summarise (need not be a form control)
 * \return the state bits; equal values mean nothing selectable changed
 */
unsigned int nscss_value_state_signature(dom_node *n);

void nsk_selcb_dump(void);
void nsk_selcb_reset(void);
void nsk_selcb_since(char *buf, size_t len);
void nsk_selcb_mark(void);
extern unsigned int nsk_select_calls;
extern unsigned int nsk_selsrc[5];

#endif

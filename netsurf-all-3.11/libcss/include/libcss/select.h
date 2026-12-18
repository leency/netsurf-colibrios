/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2009 John-Mark Bell <jmb@netsurf-browser.org>
 */

#ifndef libcss_select_h_
#define libcss_select_h_

#ifdef __cplusplus
extern "C"
{
#endif

#include <stddef.h>

#include <libcss/errors.h>
#include <libcss/functypes.h>
#include <libcss/hint.h>
#include <libcss/types.h>
#include <libcss/computed.h>
#include <libcss/unit.h>

typedef enum css_pseudo_element {
	CSS_PSEUDO_ELEMENT_NONE         = 0,
	CSS_PSEUDO_ELEMENT_FIRST_LINE   = 1,
	CSS_PSEUDO_ELEMENT_FIRST_LETTER = 2,
	CSS_PSEUDO_ELEMENT_BEFORE       = 3,
	CSS_PSEUDO_ELEMENT_AFTER        = 4,
	CSS_PSEUDO_ELEMENT_PLACEHOLDER  = 5,

	CSS_PSEUDO_ELEMENT_COUNT	= 6	/**< Number of pseudo elements */
} css_pseudo_element;

/**
 * Style selection result set
 */
typedef struct css_select_results {
	/**
	 * Array of pointers to computed styles,
	 * indexed by css_pseudo_element. If there
	 * was no styling for a given pseudo element,
	 * then no computed style will be created and
	 * the corresponding pointer will be set to NULL
	 */
	css_computed_style *styles[CSS_PSEUDO_ELEMENT_COUNT];
} css_select_results;

typedef enum css_select_handler_version {
	CSS_SELECT_HANDLER_VERSION_1 = 1,
	/** Adds node_scope; see css_select_ctx_append_sheet_scoped(). */
	CSS_SELECT_HANDLER_VERSION_2 = 2,
	/** Adds node_first_child / node_next_sibling, without which `:has()`
	 *  cannot look forwards and so never matches. */
	CSS_SELECT_HANDLER_VERSION_3 = 3,
	/** Adds node_shadow_host / node_has_part for `::part()`. */
	CSS_SELECT_HANDLER_VERSION_4 = 4,
	/** Adds node_is_state, which answers the Selectors 4 form and UI
	 *  pseudo-classes (`:valid`, `:required`, `:open`, ...). */
	CSS_SELECT_HANDLER_VERSION_5 = 5,
	/** Adds node_host_scope, which backs the client's `:host` rewrite. */
	CSS_SELECT_HANDLER_VERSION_6 = 6
} css_select_handler_version;

/**
 * A form or UI state a selector can ask about.
 *
 * One callback rather than one per pseudo-class: these are all the same
 * question asked of the same element, they arrive as a group, and seventeen
 * more function pointers would make every client's table churn again the next
 * time Selectors grows.
 */
typedef enum css_node_state {
	/** `:default` -- the control a form submits by default, a checkbox or
	 *  radio with the `checked` attribute, a selected `<option>`. */
	CSS_NODE_STATE_DEFAULT = 0,
	/** `:indeterminate` -- a checkbox in the indeterminate state, a radio
	 *  group with nothing checked, a `<progress>` with no value. */
	CSS_NODE_STATE_INDETERMINATE,
	/** `:placeholder-shown` -- has a placeholder and is showing it. */
	CSS_NODE_STATE_PLACEHOLDER_SHOWN,
	CSS_NODE_STATE_REQUIRED,	/**< `:required` */
	CSS_NODE_STATE_OPTIONAL,	/**< `:optional` */
	CSS_NODE_STATE_READ_ONLY,	/**< `:read-only` */
	CSS_NODE_STATE_READ_WRITE,	/**< `:read-write` */
	CSS_NODE_STATE_VALID,		/**< `:valid` */
	CSS_NODE_STATE_INVALID,		/**< `:invalid` */
	CSS_NODE_STATE_IN_RANGE,	/**< `:in-range` */
	CSS_NODE_STATE_OUT_OF_RANGE,	/**< `:out-of-range` */
	/** `:user-valid` / `:user-invalid` -- as `:valid`/`:invalid`, but
	 *  only once the user has edited the control. */
	CSS_NODE_STATE_USER_VALID,
	CSS_NODE_STATE_USER_INVALID,
	/** `:open` -- an open `<details>`, `<dialog>` or popover. */
	CSS_NODE_STATE_OPEN,
	/** `:focus-within` -- is, or contains, the focused element. */
	CSS_NODE_STATE_FOCUS_WITHIN,
	/** `:focus-visible` -- focused, and the focus should be shown. */
	CSS_NODE_STATE_FOCUS_VISIBLE,
	CSS_NODE_STATE_DIR_LTR,		/**< `:dir(ltr)` */
	CSS_NODE_STATE_DIR_RTL,		/**< `:dir(rtl)` */
	/** `:defined` -- a built-in element, or a custom element whose
	 *  definition has been registered. */
	CSS_NODE_STATE_DEFINED,
	/** `:popover-open` -- a popover that is currently showing. */
	CSS_NODE_STATE_POPOVER_OPEN
} css_node_state;

typedef struct css_select_handler {
	/** ABI version of this structure */
	uint32_t handler_version;

	css_error (*node_name)(void *pw, void *node,
			css_qname *qname);
	css_error (*node_classes)(void *pw, void *node,
			lwc_string ***classes,
			uint32_t *n_classes);
	css_error (*node_id)(void *pw, void *node,
			lwc_string **id);

	css_error (*named_ancestor_node)(void *pw, void *node,
			const css_qname *qname, void **ancestor);
	css_error (*named_parent_node)(void *pw, void *node,
			const css_qname *qname, void **parent);
	css_error (*named_sibling_node)(void *pw, void *node,
			const css_qname *qname, void **sibling);
	css_error (*named_generic_sibling_node)(void *pw, void *node,
			const css_qname *qname, void **sibling);

	css_error (*parent_node)(void *pw, void *node, void **parent);
	css_error (*sibling_node)(void *pw, void *node, void **sibling);

	css_error (*node_has_name)(void *pw, void *node,
			const css_qname *qname, bool *match);
	css_error (*node_has_class)(void *pw, void *node,
			lwc_string *name, bool *match);
	css_error (*node_has_id)(void *pw, void *node,
			lwc_string *name, bool *match);
	css_error (*node_has_attribute)(void *pw, void *node,
			const css_qname *qname, bool *match);
	css_error (*node_has_attribute_equal)(void *pw, void *node,
			const css_qname *qname, lwc_string *value,
			bool *match);
	css_error (*node_has_attribute_dashmatch)(void *pw, void *node,
			const css_qname *qname, lwc_string *value,
			bool *match);
	css_error (*node_has_attribute_includes)(void *pw, void *node,
			const css_qname *qname, lwc_string *value,
			bool *match);
	css_error (*node_has_attribute_prefix)(void *pw, void *node,
			const css_qname *qname, lwc_string *value,
			bool *match);
	css_error (*node_has_attribute_suffix)(void *pw, void *node,
			const css_qname *qname, lwc_string *value,
			bool *match);
	css_error (*node_has_attribute_substring)(void *pw, void *node,
			const css_qname *qname, lwc_string *value,
			bool *match);

	css_error (*node_is_root)(void *pw, void *node, bool *match);
	css_error (*node_count_siblings)(void *pw, void *node,
			bool same_name, bool after, int32_t *count);
	css_error (*node_is_empty)(void *pw, void *node, bool *match);

	css_error (*node_is_link)(void *pw, void *node, bool *match);
	css_error (*node_is_visited)(void *pw, void *node, bool *match);
	css_error (*node_is_hover)(void *pw, void *node, bool *match);
	css_error (*node_is_active)(void *pw, void *node, bool *match);
	css_error (*node_is_focus)(void *pw, void *node, bool *match);

	css_error (*node_is_enabled)(void *pw, void *node, bool *match);
	css_error (*node_is_disabled)(void *pw, void *node, bool *match);
	css_error (*node_is_checked)(void *pw, void *node, bool *match);

	css_error (*node_is_target)(void *pw, void *node, bool *match);
	css_error (*node_is_lang)(void *pw, void *node,
			lwc_string *lang, bool *match);

	css_error (*node_presentational_hint)(void *pw, void *node,
			uint32_t *nhints, css_hint **hints);

	css_error (*ua_default_for_property)(void *pw, uint32_t property,
			css_hint *hint);

	/**
	 * Set libcss_node_data on a DOM node.
	 *
	 * Replaces any existing libcss_node_data.  If node is deleted, cloned,
	 * or its ancestors are modified, call css_libcss_node_data_handler for
	 * any non-NULL libcss_node_data.
	 *
	 * \param pw			Client data
	 * \param node			DOM node to set data for
	 * \param libcss_node_data	Data to set on node, or NULL
	 * \return CSS_OK on success, or appropriate error otherwise
	 */
	css_error (*set_libcss_node_data)(void *pw, void *node,
			void *libcss_node_data);
	/**
	 * Get libcss_node_data from a DOM node.
	 *
	 * \param pw			Client data
	 * \param node			DOM node to get data from
	 * \param libcss_node_data	Updated to node data, else set to NULL.
	 * \return CSS_OK on success, or appropriate error otherwise
	 */
	css_error (*get_libcss_node_data)(void *pw, void *node,
			void **libcss_node_data);
	/**
	 * Get the computed style of a node's parent element.
	 *
	 * Optional: may be NULL, in which case custom properties (var())
	 * are not inherited, since selection has no way to see what the
	 * parent element had in scope.
	 *
	 * \param pw     Client data
	 * \param node   DOM node whose parent's style is wanted
	 * \param style  Updated to the parent's composed computed style, or
	 *               NULL if it has none
	 * \return CSS_OK on success, or appropriate error otherwise
	 */
	css_error (*parent_style)(void *pw, void *node,
			const css_computed_style **style);
	/**
	 * Get the tree scope a node belongs to.
	 *
	 * Optional: may be NULL, in which case every node is treated as
	 * belonging to the document scope and no sheet is ever skipped.
	 * Only consulted when handler_version >= 2.
	 *
	 * Author sheets appended with a non-zero scope (see
	 * css_select_ctx_append_sheet_scoped()) are considered only for nodes
	 * reporting that same scope. Sheets in the document scope (0) are
	 * likewise not considered for nodes in some other scope. UA and user
	 * sheets are exempt: they apply to every node whatever its scope.
	 *
	 * \a host_scope exists for the shadow host, which lives in the outer
	 * tree but must still be reachable by its own tree's `:host` rules: a
	 * node may report the scope it hosts in addition to the one it is in.
	 * Set it to 0 when the node hosts nothing.
	 *
	 * \a slot_scopes is the same idea for a SLOTTED light child: the
	 * trees it is rendered into. Their sheets are then considered for it,
	 * but only their `::slotted()` rules -- the ones whose subject
	 * compound carries the `:-ns-slotted` marker -- may match.
	 *
	 * Slots and hosts are counted separately because one node can be both
	 * at once: a component slotted into another component hosts its own
	 * tree AND is slotted into the outer one, and needs the first sheet in
	 * full and the second for its `::slotted()` rules. While they shared
	 * one field the host reading won, and microsoft.com's carousel columns
	 * -- `store-layout-column`, a host, sized entirely by the enclosing
	 * `store-layout`'s `::slotted()` rules -- came out `display:inline`
	 * and 0px wide, so the hero slider painted as an empty band.
	 *
	 * There is a LIST of slot scopes because a slot is itself slottable:
	 * where a component puts `<slot>` inside another component, the light
	 * child is rendered through both, and both trees style it with
	 * `::slotted()` (checked against Chrome). microsoft.com's carousel is
	 * exactly that -- `<store-carousel>` renders
	 * `<store-layout><slot></slot></store-layout>` -- so the rule that
	 * sizes the columns lives in the SECOND tree of the chain.
	 *
	 * \param pw             Client data
	 * \param node           DOM node whose scope is wanted
	 * \param scope          Updated to the node's own tree scope, 0 for
	 *                       the document
	 * \param host_scope     Updated to the scope this node hosts, else 0
	 * \param slot_scopes    Array of CSS_MAX_SLOT_SCOPES, filled with the
	 *                       scopes this node is slotted into, nearest slot
	 *                       first
	 * \param n_slot_scopes  Updated to how many of them were written, 0
	 *                       when the node is not slotted
	 * \return CSS_OK on success, or appropriate error otherwise
	 */
	css_error (*node_scope)(void *pw, void *node, uint32_t *scope,
			uint32_t *host_scope, uint32_t *slot_scopes,
			uint32_t *n_slot_scopes);

	/**
	 * Retrieve a node's first child ELEMENT.
	 *
	 * Every other traversal callback looks backwards or upwards, which is
	 * all a selector needs until `:has()`: that one asks what an element
	 * contains, so the subtree has to be walked forwards.
	 *
	 * \param pw     Client data
	 * \param node   DOM node
	 * \param child  Updated to the first child element, else NULL
	 * \return CSS_OK on success, or appropriate error otherwise
	 */
	css_error (*node_first_child)(void *pw, void *node, void **child);

	/**
	 * Retrieve the node's following sibling ELEMENT.
	 *
	 * \param pw       Client data
	 * \param node     DOM node
	 * \param sibling  Updated to the next sibling element, else NULL
	 * \return CSS_OK on success, or appropriate error otherwise
	 */
	css_error (*node_next_sibling)(void *pw, void *node, void **sibling);

	/**
	 * Retrieve the shadow host of the tree \a node lives in.
	 *
	 * This is the step `::part()` takes: `x-foo::part(label)` matches an
	 * element carrying part "label" whose tree is hosted by an `x-foo`.
	 *
	 * Optional: may be NULL, in which case `::part()` never matches.
	 * Only consulted when handler_version >= 4.
	 *
	 * \param pw    Client data
	 * \param node  DOM node
	 * \param host  Updated to the host element, or NULL if \a node is not
	 *              in a shadow tree
	 * \return CSS_OK on success, or appropriate error otherwise
	 */
	css_error (*node_shadow_host)(void *pw, void *node, void **host);

	/**
	 * Does \a node's `part` attribute contain \a name?
	 *
	 * The attribute is a space separated token list and the names in it
	 * are case sensitive.
	 *
	 * Optional: may be NULL, in which case `::part()` never matches.
	 * Only consulted when handler_version >= 4.
	 *
	 * \param pw     Client data
	 * \param node   DOM node
	 * \param name   Part name to look for
	 * \param match  Updated with the result
	 * \return CSS_OK on success, or appropriate error otherwise
	 */
	css_error (*node_has_part)(void *pw, void *node,
			lwc_string *name, bool *match);

	/**
	 * Is \a node in the given form or UI state?
	 *
	 * Optional: may be NULL, in which case the pseudo-classes it backs
	 * never match. Only consulted when handler_version >= 5.
	 *
	 * A client that does not know a state must report false for it rather
	 * than erroring: the enum grows, and an unknown value is simply a
	 * state that element is not in.
	 *
	 * \param pw     Client data
	 * \param node   DOM node
	 * \param state  State to test (a css_node_state)
	 * \param match  Updated with the result
	 * \return CSS_OK on success, or appropriate error otherwise
	 */
	css_error (*node_is_state)(void *pw, void *node,
			uint32_t state, bool *match);

	/**
	 * Which tree scope does the node HOST?
	 *
	 * The same number node_scope() reports as host_scope, asked on its
	 * own so that it can be answered for an ANCESTOR without also paying
	 * for that node's own scope (which costs an ancestor walk).
	 *
	 * It backs `:-ns-host`, the marker the client's `:host` rewrite
	 * leaves behind: a rule from a shadow sheet addresses the host when
	 * the node hosts the tree the sheet is bound to. `:host x` is by far
	 * the most common shape a component sheet has -- 2977 of the 6212
	 * selectors in ibm.com's masthead sheet -- and its test lands on
	 * ancestors, so this has to be as cheap as the attribute compare it
	 * replaces.
	 *
	 * Optional: may be NULL, in which case `:host` rules never match.
	 * Only consulted when handler_version >= 6.
	 *
	 * \param pw          Client data
	 * \param node        DOM node
	 * \param host_scope  Updated to the scope this node hosts, else 0
	 * eturn CSS_OK on success, or appropriate error otherwise
	 */
	css_error (*node_host_scope)(void *pw, void *node,
			uint32_t *host_scope);
} css_select_handler;

/**
 * Font face selection result set
 */
typedef struct css_select_font_faces_results {
	/**
	 * Array of pointers to computed font faces.
	 */
	css_font_face **font_faces;
	uint32_t n_font_faces;
} css_select_font_faces_results;

typedef enum {
	CSS_NODE_DELETED,
	CSS_NODE_MODIFIED,
	CSS_NODE_ANCESTORS_MODIFIED,
	CSS_NODE_CLONED
} css_node_data_action;

/**
 * Handle libcss_node_data on DOM changes/deletion.
 *
 * When a DOM node is deleted, if it has libcss_node_data, call with
 * action CSS_NODE_DELETED, to ensure the libcss_node_data is not leaked.
 * Does not call handler->set_libcss_node_data.
 *
 * When a DOM node is modified, if the node has libcss_node_data,
 * call with CSS_NODE_MODIFIED.  This will result in a call to
 * handler->set_libcss_node_data for the node.
 *
 * When a DOM node's ancestors are modified, if the node has libcss_node_data,
 * call with CSS_NODE_ANCESTORS_MODIFIED.  This will result in a call to
 * handler->set_libcss_node_data for the node.
 *
 * When a DOM node with libcss_node_data is cloned, and its ancestors are
 * also clones, call with CSS_NODE_CLONED.  This will result in a call to
 * handler->set_libcss_node_data for the clone node.
 *
 * \param handler		Selection handler vtable
 * \param action		Type of node action.
 * \param pw			Client data
 * \param node			DOM node to get data from
 * \param clone_node		Clone node, or NULL
 * \param libcss_node_data	Node data (non-NULL)
 * \return CSS_OK on success, or appropriate error otherwise
 */
css_error css_libcss_node_data_handler(css_select_handler *handler,
		css_node_data_action action, void *pw, void *node,
		void *clone_node, void *libcss_node_data);

/** Which child-list edits can change what a node matches -- see
 *  css_libcss_node_data_get_taints(). */
#define CSS_STRUCTURE_DEP_FIRST	0x1	/**< edits at the HEAD of a list */
#define CSS_STRUCTURE_DEP_LAST	0x2	/**< edits at the TAIL / after it */
#define CSS_STRUCTURE_DEP_NTH	0x4	/**< any repositioning before it */
#define CSS_STRUCTURE_DEP_SIB	0x8	/**< sibling-combinator dependence */

/**
 * What a node's last selection depended on, for the embedder's style-cache
 * invalidation.
 *
 * \param libcss_node_data  The node data the client stored at selection time
 * \param structure  Returns CSS_STRUCTURE_DEP_* bits: the classes of
 *                   child-list edit that can change what this node matches.
 *                   Dependence is recorded only when it is real -- the rest
 *                   of the considered chain verified, or a near-miss where
 *                   only the positional answer blocked a match -- so a node
 *                   answering 0 keeps its cached selection across sibling
 *                   edits, whatever the sheets contain.
 * \param pseudo     Returns true iff the match carries the blanket
 *                   pseudo-class taint (:has() among them) -- the bit an
 *                   ancestor walk wants when a subtree is edited.
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css_libcss_node_data_get_taints(void *libcss_node_data,
		uint32_t *structure, bool *pseudo);

css_error css_select_ctx_create(css_select_ctx **result);
css_error css_select_ctx_destroy(css_select_ctx *ctx);

/** How many shadow trees can style one node through `::slotted()`: the
 *  length of the slot chain a slottable is rendered through. Two is what a
 *  component-inside-a-component needs; the rest is headroom. */
#define CSS_MAX_SLOT_SCOPES 4

css_error css_select_ctx_append_sheet(css_select_ctx *ctx,
		const css_stylesheet *sheet,
		css_origin origin, const char *media);
css_error css_select_ctx_insert_sheet(css_select_ctx *ctx,
		const css_stylesheet *sheet, uint32_t index,
		css_origin origin, const char *media);
/** Tree scope of the author sheet currently being matched, while inside
 *  css_select_style(): 0 for a document sheet, the sheet's scope for a
 *  shadow tree's own sheet, and CSS_SELECT_SCOPE_NONE outside matching
 *  (and for UA/user sheets, which are scope-blind). A client whose
 *  ancestor walk depends on which side of a shadow boundary is asking --
 *  document rules see a slotted node's LIGHT ancestors, a component's
 *  rules its flat-tree ones -- reads this from its walk callbacks. */
#define CSS_SELECT_SCOPE_NONE 0xffffffffu
extern uint32_t css_select_active_scope;

css_error css_select_ctx_append_sheet_scoped(css_select_ctx *ctx,
		const css_stylesheet *sheet,
		css_origin origin, const char *media, uint32_t scope);
css_error css_select_ctx_remove_sheet(css_select_ctx *ctx,
		const css_stylesheet *sheet);

/** Tell the context where the client keeps its "a shadow tree exists"
 *  count. Non-zero there makes css_select_style() ask node_scope() even
 *  when no sheet is scoped -- a shadow tree with no <style> of its own must
 *  still refuse the document's sheets. Read at every selection, so a root
 *  attached after the context was built counts at once. NULL = never. */
css_error css_select_ctx_set_shadow_probe(css_select_ctx *ctx,
		const unsigned int *armed);

css_error css_select_ctx_count_sheets(css_select_ctx *ctx, uint32_t *count);
css_error css_select_ctx_get_sheet(css_select_ctx *ctx, uint32_t index,
		const css_stylesheet **sheet);

css_error css_select_default_style(css_select_ctx *ctx,
		css_select_handler *handler, void *pw,
		css_computed_style **style);
css_error css_select_style(css_select_ctx *ctx, void *node,
		const css_unit_ctx *unit_ctx,
		const css_media *media, const css_stylesheet *inline_style,
		css_select_handler *handler, void *pw,
		css_select_results **result);
css_error css_select_results_destroy(css_select_results *results);
css_error css_select_results_clone(const css_select_results *results,
		css_select_results **clone);

css_error css_select_font_faces(css_select_ctx *ctx,
		const css_media *media,
		const css_unit_ctx *unit_ctx,
		lwc_string *font_family,
		css_select_font_faces_results **result);
/**
 * Every @font-face rule the context's sheets declare for the current media,
 * whatever family it names.
 *
 * css_select_font_faces() answers "what can I load for THIS family", which
 * costs a walk of every rule in every sheet per family asked about. A client
 * that wants to know which families a document declares at all -- so it can
 * tell, per element, whether a family is worth a download -- would have to
 * ask that question once per family it meets, over sheets that on a real
 * site run to hundreds of thousands of rules. This does the walk once.
 *
 * Ordering and ownership match css_select_font_faces(): UA, then user, then
 * author, and the faces belong to the sheets, so destroy the results (with
 * css_select_font_faces_results_destroy()) before the sheets go.
 *
 * \param ctx       Selection context
 * \param media     Currently active media spec
 * \param unit_ctx  Current unit conversion context
 * \param result    Pointer to location to receive result, NULL if none
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css_select_font_faces_all(css_select_ctx *ctx,
		const css_media *media,
		const css_unit_ctx *unit_ctx,
		css_select_font_faces_results **result);

css_error css_select_font_faces_results_destroy(
		css_select_font_faces_results *results);

/**
 * Phase attribution hooks for css_select_style() (ColibriOS port profiler).
 *
 * Both default to NULL and every phase boundary costs one branch; a client
 * that wants the numbers assigns both. css_prof_now returns a timestamp in
 * whatever unit the client counts; css_prof_note is handed the phase and the
 * timestamp taken when that phase began, and does its own subtraction.
 *
 * The phases partition one css_select_style() call. A style-sharing hit
 * exits after CSS_SELECT_PROF_SHARING, so the per-phase call counts also
 * give the hit rate.
 */
enum css_select_prof_phase {
	CSS_SELECT_PROF_INIT,	 /**< state init: parent lookup, node bloom,
				  *   scope walk, hints */
	CSS_SELECT_PROF_SHARING, /**< style-sharing candidate check */
	CSS_SELECT_PROF_MATCH,	 /**< sheet loop: hash walk, chain matching,
				  *   cascade; plus the inline style */
	CSS_SELECT_PROF_CUSTOM,	 /**< custom-property env finalise/intern */
	CSS_SELECT_PROF_PENDING, /**< var() substitution, reparse, recascade */
	CSS_SELECT_PROF_FIXUP,	 /**< unset/initial/revert fixup over all
				  *   properties and pseudos */
	CSS_SELECT_PROF_INTERN,	 /**< computed-style arena interning */
	CSS_SELECT_PROF_FINISH,	 /**< node data write-back + state finalise */
	CSS_SELECT_PROF_PHASE_COUNT
};

extern uint64_t (*css_prof_now)(void);
extern void (*css_prof_note)(int phase, uint64_t t0);

/**
 * Style-sharing outcome counters: how many selections shared a sibling's
 * style, how many ran the cascade, and for the latter why each candidate
 * was refused (one increment per refused candidate, so the refusals can
 * outnumber the selections). Read and reset by the client at will.
 */
enum css_share_stat_kind {
	CSS_SHARE_SHARED,
	CSS_SHARE_SELECTED,
	CSS_SHARE_NODE_ID,	/**< the node's own id is styled by a rule */
	CSS_SHARE_INLINE_STYLE,	/**< the node has a style attribute */
	CSS_SHARE_CAND_NODATA,	/**< candidate never selected */
	CSS_SHARE_CAND_NOSTYLE,	/**< candidate holds a bloom stub only */
	CSS_SHARE_SCOPE,
	CSS_SHARE_HINTS_FLAG,
	CSS_SHARE_PSEUDO_MASK,	/**< :hover/:focus/:link state differs */
	CSS_SHARE_ATTR_OPAQUE,
	CSS_SHARE_ATTR_ABSENT,
	CSS_SHARE_ATTR_PROBE,
	CSS_SHARE_TAINT,	/**< candidate matched pseudo-class/sibling rules */
	CSS_SHARE_CAND_ID,
	CSS_SHARE_CLASS_COUNT,
	CSS_SHARE_CLASS_MISMATCH,
	CSS_SHARE_HINTS_HASH,
	/* Which of the three flags behind CSS_SHARE_TAINT was set (a
	 * candidate can carry more than one, so these need not sum to it).
	 * Without the split, "sharing is dead on this page" is all the dump
	 * can say; with it, the offending selector is one grep away. */
	CSS_SHARE_TAINT_PSEUDO,
	CSS_SHARE_TAINT_SIBLING,
	CSS_SHARE_TAINT_INLINE,
	CSS_SHARE__COUNT
};
extern unsigned int css_share_stat[CSS_SHARE__COUNT];

/**
 * The distinct pseudo-class names that have pseudo-tainted a node, in the
 * order first seen. Records only until full, so it names the culprits on a
 * page whose sharing has collapsed without costing anything on one whose has
 * not. Reset by the client along with css_share_stat.
 */
#define CSS_SHARE_TAINT_NAMES 8
extern char css_share_taint_name[CSS_SHARE_TAINT_NAMES][24];
extern unsigned int css_share_taint_used;

/**
 * Register a custom property as NOT inheriting.
 *
 * Custom properties inherit by default; `@property --x { inherits: false }`
 * says otherwise, and then a descendant that does not declare `--x` itself
 * sees the registered initial value rather than the parent's. libcss has no
 * @property parser -- the client scans the descriptor out of the sheet source
 * and tells us the names, which is enough, because with no `initial-value`
 * the initial IS the guaranteed-invalid value and `var(--x, F)` falls back to
 * F, exactly as it does for an undefined property.
 *
 * The registry is global and accumulates; clear it between documents with
 * css_custom_property_non_inheriting_reset().
 *
 * \param name  Property name including the leading `--`, need not be
 *              NUL-terminated
 * \param len   Length of \a name in bytes
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css_custom_property_set_non_inheriting(const char *name, size_t len);

/**
 * Forget every property registered with
 * css_custom_property_set_non_inheriting().
 */
void css_custom_property_non_inheriting_reset(void);

#ifdef __cplusplus
}
#endif

#endif

/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2009 John-Mark Bell <jmb@netsurf-browser.org>
 */

#ifndef css_select_select_h_
#define css_select_select_h_

#include <stdbool.h>
#include <stdint.h>

#include <libcss/select.h>

#include "stylesheet.h"
#include "customprop.h"

/**
 * Item in the reject cache (only class and id types are valid)
 */
typedef struct reject_item {
	lwc_string *value;
	css_selector_type type;
} reject_item;

typedef struct prop_state {
	uint32_t specificity;                 /* Specificity of property in result */
	uint32_t seq;                         /* Cascade position of the winning
	                                       * declaration. Declarations are
	                                       * normally offered in cascade
	                                       * order, so this only matters for
	                                       * the ones held back for var()
	                                       * substitution, which are applied
	                                       * after the cascade has run but
	                                       * must not thereby gain rank. */
	unsigned int    set              : 1, /* Whether property is set in result */
	                origin           : 2, /* Origin of property in result */
	                important        : 1, /* Importance of property in result */
	                layer            : 8, /* Cascade layer the winning
	                                       * declaration came from:
	                                       * CSS_LAYER_UNLAYERED ranks above
	                                       * every layer of its origin, a
	                                       * layer ordinal below it and above
	                                       * every earlier layer */
	                scoped           : 2; /* Tree-context rank of the winning
	                                       * declaration, relative to the node:
	                                       * 0 outermost (a tree above the
	                                       * node's own -- a `::part()` styler;
	                                       * also animations; inline style is 1),
	                                       * 1 the node's own tree,
	                                       * 2 a tree it is slotted into,
	                                       * 3 the tree it hosts. Outer beats
	                                       * inner for normal declarations,
	                                       * inner for `!important`. */
	enum flag_value explicit_default : 3; /* Property is set to inherit */
} prop_state;


typedef enum css_node_flags {
	CSS_NODE_FLAGS_NONE                 = 0,
	CSS_NODE_FLAGS_HAS_HINTS            = (1 <<  0),
	CSS_NODE_FLAGS_HAS_INLINE_STYLE     = (1 <<  1),
	CSS_NODE_FLAGS_PSEUDO_CLASS_ACTIVE  = (1 <<  2),
	CSS_NODE_FLAGS_PSEUDO_CLASS_FOCUS   = (1 <<  3),
	CSS_NODE_FLAGS_PSEUDO_CLASS_HOVER   = (1 <<  4),
	CSS_NODE_FLAGS_PSEUDO_CLASS_LINK    = (1 <<  5),
	CSS_NODE_FLAGS_PSEUDO_CLASS_VISITED = (1 <<  6),
	CSS_NODE_FLAGS_TAINT_PSEUDO_CLASS   = (1 <<  7),
	CSS_NODE_FLAGS_TAINT_ATTRIBUTE      = (1 <<  8),
	CSS_NODE_FLAGS_TAINT_SIBLING        = (1 <<  9),
	/* This node's match depends on TREE STRUCTURE, split by which edits
	 * can flip it so the embedder's cache invalidation can gate on WHERE
	 * a child list changed: FIRST fires only for edits at the head of a
	 * sibling list, LAST at the tail, NTH for any repositioning
	 * (:nth-* count from either end), SIB for sibling-combinator
	 * dependence (edits BEFORE the node). Recorded on the SUBJECT
	 * whichever chain node the question was about, but -- unlike the
	 * first cut of this, which tainted on every consult -- only when
	 * the consult was REAL: the rest of the chain verified (airbnb
	 * carries `.x > :nth-child(...)` on a UNIVERSAL subject, and a
	 * saturated node bloom made every element "consult" it, tainting
	 * the whole document), or a near-miss where only the positional
	 * answer stood between the chain and a match. */
	CSS_NODE_FLAGS_DEP_FIRST            = (1 << 10),
	CSS_NODE_FLAGS_DEP_LAST             = (1 << 11),
	CSS_NODE_FLAGS_DEP_NTH              = (1 << 12),
	CSS_NODE_FLAGS_DEP_SIB              = (1 << 13),
	CSS_NODE_FLAGS__DEP_STRUCTURE_MASK =
			(CSS_NODE_FLAGS_DEP_FIRST | CSS_NODE_FLAGS_DEP_LAST |
			 CSS_NODE_FLAGS_DEP_NTH | CSS_NODE_FLAGS_DEP_SIB),
	CSS_NODE_FLAGS__PSEUDO_CLASSES_MASK =
			(CSS_NODE_FLAGS_PSEUDO_CLASS_ACTIVE |
			 CSS_NODE_FLAGS_PSEUDO_CLASS_FOCUS  |
			 CSS_NODE_FLAGS_PSEUDO_CLASS_HOVER  |
			 CSS_NODE_FLAGS_PSEUDO_CLASS_LINK   |
			 CSS_NODE_FLAGS_PSEUDO_CLASS_VISITED),
} css_node_flags;

/** How many attribute NAMES a node can remember as "tested, and absent on
 * me". Every test on an absent attribute answers false whatever its value
 * pattern, so one entry covers any number of `[src*=...]` rules -- and
 * an ad-blocking sheet asks 62 of those, on a universal subject, of every
 * element. Real sheets touch a dozen distinct names at most. */
#define CSS_NODE_ATTR_ABSENT_MAX 16

/** How many EXACT attribute tests a node can remember: those on attributes
 * it does have, where the value pattern decides. A node with an id or a
 * class answers the sheets' `[id=...]` / `[class~=...]` rules here.
 *
 * Sized for the port's ad-blocking sheet against an element that carries
 * BOTH: nine distinct `[class...]` tests and three `[id...]` ones is what a
 * classed, id'd table cell records, and at the old cap of 8 every such cell
 * went opaque -- which on gameLive meant that once a cell had been recoloured
 * it could never again be a sharing candidate (attr-opaque=77368 refusals
 * for 5941 selections, shared=0). */
#define CSS_NODE_ATTR_PROBE_MAX 16

/** One attribute test this node's matching evaluated, and its answer.
 *
 * Names and values are the interned strings from the selector, referenced here
 * so the record outlives the sheet that produced it: node data is attached to
 * the client's node and the port rebuilds its stylesheets underneath it. */
struct css_node_attr_probe {
	lwc_string *name;
	lwc_string *value;	/**< NULL for a presence test */
	uint8_t type;		/**< css_selector_type */
	uint8_t negate;
	uint8_t answer;		/**< negation applied */
};

/** How many pseudo-class questions one node remembers being asked.
 *
 * Six covered the positional family and `:lang()`. It does not cover a page
 * whose sheets also ask the UI-state ones: a shreddit component element on
 * reddit.com is asked `:defined`, `:focus-within` and `:focus-visible` before
 * a single `:first-child` or `:nth-child()` is reached, and an overflowing
 * ledger falls straight back to tainting -- which is the thing these exist to
 * avoid. Ten entries is 80 bytes more per selected element. */
#define CSS_NODE_PSEUDO_PROBE_MAX 10

/**
 * A pseudo-class test this node was subjected to, kept for the same reason as
 * the attribute ledger above: so a sharing candidate can be asked the same
 * question instead of refused for having been asked one at all.
 *
 * Only the tests that are a pure function of the node are recorded (see
 * pseudo_probe_kind()); everything else still sets
 * CSS_NODE_FLAGS_TAINT_PSEUDO_CLASS and refuses outright.
 */
struct css_node_pseudo_probe {
	lwc_string *name;	/**< interned pseudo-class name */
	lwc_string *value;	/**< `:lang()` argument, else NULL */
	int32_t a;		/**< `:nth-*()` step, 0 otherwise */
	int32_t b;		/**< `:nth-*()` offset, 0 otherwise */
	uint8_t answer;		/**< raw match, BEFORE negation */
};

struct css_node_data {
	css_select_results partial;
	css_bloom *bloom;
	css_node_flags flags;
	/** What the sheets asked this node about its attributes, so a sharing
	 * candidate can be asked the same questions rather than refused for
	 * having been asked any at all. The UA sheet's `[hidden] { display:
	 * none }` is on a universal subject, so before this EVERY element on
	 * EVERY page was attribute-tainted and style sharing never happened
	 * once.
	 *
	 * Two ledgers: names tested that this node does not carry (any test
	 * on them is false, so a candidate need only lack them too), and the
	 * exact tests on names it does carry. */
	lwc_string *attr_absent[CSS_NODE_ATTR_ABSENT_MAX];
	struct css_node_attr_probe attr_probe[CSS_NODE_ATTR_PROBE_MAX];
	uint8_t n_attr_absent;
	uint8_t n_attr_probe;
	/** An attribute test that could not be recorded (too many, a
	 * namespaced name, or `::part()`): refuse sharing as before. */
	bool attr_opaque;
	/** The same, for pseudo-classes. A `:lang(en)` rule with a universal
	 * subject -- habr.com ships two -- is considered for every element of
	 * the document, so before this it pseudo-tainted all of them and
	 * sharing never happened once. */
	struct css_node_pseudo_probe pseudo_probe[CSS_NODE_PSEUDO_PROBE_MAX];
	uint8_t n_pseudo_probe;
	/** Tree scope of the node, the scope it hosts, and the scopes it is
	 * slotted into; all empty unless the client supplies a node_scope
	 * handler. A node can be a host AND slotted at once, and slotted into
	 * more than one tree at that (a slot inside a slot), so the three are
	 * kept apart. Style sharing refuses two nodes that differ in any of
	 * them: they see different sheets, so their styles are not
	 * interchangeable. */
	uint32_t scope;
	uint32_t host_scope;
	uint32_t slot_scope[CSS_MAX_SLOT_SCOPES];
	uint8_t n_slot_scope;
	/** Hash of the presentational hints this node was selected with, or 0
	 * when it has none. Two nodes whose hints hash the same may share a
	 * computed style; without it HAS_HINTS refused sharing outright, which
	 * meant every cell of every bordered table -- the one element type that
	 * ALWAYS has hints, and the one that comes in thousands -- ran a full
	 * cascade of its own. */
	uint64_t hints_hash;
};

struct revert_data {
	prop_state props[CSS_N_PROPERTIES][CSS_PSEUDO_ELEMENT_COUNT];
	css_computed_style *style[CSS_PSEUDO_ELEMENT_COUNT];
};

/**
 * Selection state
 */
typedef struct css_select_state {
	void *node;			/* Node we're selecting for */
	const css_media *media;		/* Currently active media spec */
	const css_unit_ctx *unit_ctx;	/* Unit conversion context. */
	css_select_results *results;	/* Result set to populate */

	/** UA and user styles for handling revert property value. */
	struct revert_data *revert; /* Length: CSS_ORIGIN_AUTHOR */

	css_pseudo_element current_pseudo;	/* Current pseudo element */
	css_computed_style *computed;	/* Computed style to populate */

	css_select_handler *handler;	/* Handler functions */
	void *pw;			/* Client data for handlers */

	const css_stylesheet *sheet;	/* Current sheet being processed */

	/** The current sheet belongs to a tree this node is not in, and is
	 *  being considered only for its `::part()` rules. Every other rule
	 *  in it must be refused. */
	bool part_only;

	/** The current sheet belongs to a tree this node is SLOTTED into,
	 *  so only its `::slotted()` rules -- the ones whose subject compound
	 *  carries the `:-ns-slotted` marker -- may match. Every other rule
	 *  in it must be refused: a shadow sheet's ordinary rules style the
	 *  shadow tree, and a slotted node is not in it. */
	bool slotted_only;

	/** The current sheet belongs to the tree this node HOSTS, so only its
	 *  `:host` rules -- the ones whose subject compound carries the
	 *  rewrite's `:-ns-host` marker -- may match. The host lives in the
	 *  outer tree; a component's ordinary rules describe the inside of
	 *  its shadow tree and have no business on the element that hosts it.
	 *
	 *  Without this every rule in the sheet was eligible on the host, and
	 *  a component bundle is enormous: on ibm.com a single
	 *  `<c4d-link-list-item>` cost 5381 selection callbacks against ~70
	 *  for a plain element, because it carries the very Carbon classes
	 *  its own 626KB sheet is keyed on. */
	bool host_only;

	/** Structural dependence consulted by the CURRENT chain's subject
	 *  compound, held back until the rest of the chain earns it: only a
	 *  verified tail (or a near-miss tail probe) commits these into
	 *  node_data->flags. See CSS_NODE_FLAGS_DEP_*. */
	css_node_flags pending_structure;
	/** The current chain's subject failed ONLY on positional answers --
	 *  every other subject detail passed -- so the chain is a near-miss
	 *  whose dependence must be confirmed by a tail probe. */
	bool subject_pos_blocked;
	/** Set by match_detail() when the detail it just answered false was
	 *  a subject positional; tells match_details() to keep evaluating
	 *  instead of failing fast, so near-misses can be recognised. */
	bool pos_continue;

	css_origin current_origin;	/* Origin of current sheet */
	uint32_t current_specificity;	/* Specificity of current rule */
	uint32_t current_layer;		/* Cascade layer of the current rule */

	/** Tree-context rank of the sheet being processed, relative to the
	 *  node -- see prop_state.scoped for the values. Differs from 1 only
	 *  for a node the boundary is being crossed FOR: the host, a slotted
	 *  child, a `::part()` target. See css__wins_on_specificity(). */
	uint8_t current_scoped;

	/** The selector chain being matched contains `:visited`, so only the
	 *  colour properties of its block may be applied. Every browser
	 *  restricts visited-link styling this way: anything that changes
	 *  layout or metrics would be measurable from script and would leak
	 *  the user's history. */
	bool current_visited;

	css_qname element;		/* Element we're selecting for */
	lwc_string *id;			/* Node id, if any */
	lwc_string **classes;		/* Node classes, if any */
	uint32_t n_classes;		/* Number of classes */

	reject_item reject_cache[128];	/* Reject cache (filled from end) */
	reject_item *next_reject;	/* Next free slot in reject cache */

	struct css_node_data *node_data;	/* Data we'll store on node */

	uint32_t current_seq;		/* Cascade position of the style
					 * currently being applied */
	bool seq_pinned;		/* Hold current_seq still across the
					 * declarations of the style being
					 * applied. Set while replaying a
					 * declaration held back for var()
					 * substitution: it carries ONE
					 * recorded position, and every
					 * longhand its shorthand expands to
					 * must claim exactly that position
					 * rather than walking past the
					 * declarations that legitimately
					 * follow it. */

	/** Custom properties cascaded onto this element, per pseudo element */
	css_custom_env custom[CSS_PSEUDO_ELEMENT_COUNT];
	/** Environment inherited from the parent element, if any */
	const css_custom_props *parent_custom;
	/** Declarations held back for var() substitution, in cascade order */
	struct css_pending_decl *pending;
	uint32_t n_pending;
	uint32_t pending_alloc;

	/** Flow-relative declarations (CSS Logical 1) held back until the
	 *  element's writing-mode and direction are known, in cascade
	 *  order; see select/properties/logical.c. */
	struct css_logical_decl *logical;
	uint32_t n_logical;
	uint32_t logical_alloc;

	/** The parent's composed style, if the client supplied one. Read
	 *  for the inherited properties a flow-relative declaration's
	 *  mapping depends on, when this element does not set them. */
	const css_computed_style *parent_style;

	/** node_is_root() and node_count_siblings() are asked the same
	 *  question about the same node over and over inside one selection:
	 *  match_detail() consults is_root before EVERY pseudo-class detail
	 *  it evaluates, and each `:nth-child`-family detail recounts the
	 *  siblings from scratch. On airbnb's front page that is 34 is_root
	 *  and 27 count_siblings callbacks per element, and on the device
	 *  every one of them is a libdom walk.
	 *
	 *  Neither answer can change during a selection, so both are memoised
	 *  for whichever node was asked last. One entry is enough: a chain is
	 *  matched one node at a time, so the repeats are consecutive. */
	void *pos_node;			/* Node the pos_* fields describe */
	uint8_t pos_valid;		/* Bit 0: is_root is known.
					 * Bits 1-4: sibling count [i] known,
					 * i = same_name | (after << 1) */
	bool pos_is_root;
	int32_t pos_siblings[4];

	prop_state props[CSS_N_PROPERTIES][CSS_PSEUDO_ELEMENT_COUNT];
} css_select_state;

/**
 * A declaration that could not be parsed when its sheet was, because its
 * value references var(). It keeps the cascade rank it had when it was met,
 * so that substituting it after the cascade has run yields the same result
 * as substituting it in place would have.
 */
typedef struct css_pending_decl {
	const struct css_custom_blob *blob;
	uint32_t specificity;
	uint32_t seq;
	uint8_t origin;
	uint8_t pseudo;
	uint8_t important;
	uint8_t layer;
	uint8_t scoped;		/* Came from a shadow tree's own sheet. */
	uint8_t visited;	/* Came from a `:visited` rule, so the
				 * substituted value is still restricted to
				 * the colour properties. */
} css_pending_decl;

/**
 * A flow-relative declaration waiting for the writing mode.
 *
 * The bytecode is copied, not pointed at: a declaration replayed from the
 * var() list lives in a css_style that is destroyed as soon as it has been
 * cascaded. Four words is the largest value any of these carry (a corner
 * radius: two lengths with units).
 */
typedef struct css_logical_decl {
	css_code_t opv;
	css_code_t words[4];
	struct css_stylesheet *sheet;
	uint32_t specificity;
	uint32_t seq;
	uint8_t n_words;
	uint8_t origin;
	uint8_t pseudo;
	uint8_t important;
	uint8_t layer;
	uint8_t scoped;
	uint8_t visited;
} css_logical_decl;

css_error css__select_defer_logical(css_select_state *state,
		css_code_t opv, const css_code_t *words, uint32_t n_words,
		struct css_stylesheet *sheet);
css_error css__select_resolve_logical(css_select_state *state);

static inline void advance_bytecode(css_style *style, uint32_t n_bytes)
{
	uint32_t n = n_bytes / sizeof(css_code_t);

	/* `used` is unsigned and the cascade loop runs `while (used > 0)`, so
	 * a handler that consumes one code more than the block holds does not
	 * stop -- it wraps `used` to 4 billion and the loop walks off the end
	 * of the block, cascading whatever the heap holds next. That is a
	 * page fault deep inside a property handler with an opcode that
	 * cannot exist (op 529 of 159, out of prop_dispatch[]), which is
	 * exactly how seznam.cz died twice with the same registers.
	 *
	 * Clamp instead: over-consumption ends the block, and the caller sees
	 * a well-formed "nothing left" rather than a runaway. */
	if (n > style->used) {
		style->bytecode = style->bytecode + style->used;
		style->used = 0;
		return;
	}

	style->used -= n;
	style->bytecode = style->bytecode + n;
}

bool css__outranks_existing(uint16_t op, bool important,
		css_select_state *state, enum flag_value explicit_default);

#endif


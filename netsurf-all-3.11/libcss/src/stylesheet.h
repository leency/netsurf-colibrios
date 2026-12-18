/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2008 John-Mark Bell <jmb@netsurf-browser.org>
 */

#ifndef css_stylesheet_h_
#define css_stylesheet_h_

#include <inttypes.h>
#include <stdio.h>

#include <libwapcaplet/libwapcaplet.h>

#include <libcss/errors.h>
#include <libcss/functypes.h>
#include <libcss/stylesheet.h>
#include <libcss/types.h>

#include "bytecode/bytecode.h"
#include "parse/parse.h"
#include "parse/mq.h"
#include "select/hash.h"

typedef struct css_rule css_rule;
typedef struct css_selector css_selector;

typedef struct css_style {
	css_code_t *bytecode;	      /**< Pointer to bytecode */
	uint32_t used;		      /**< number of code entries used */
	uint32_t allocated;	      /**< number of allocated code entries */
	struct css_stylesheet *sheet; /**< containing sheet */
} css_style;

typedef enum css_selector_type {
	CSS_SELECTOR_ELEMENT,
	CSS_SELECTOR_CLASS,
	CSS_SELECTOR_ID,
	CSS_SELECTOR_PSEUDO_CLASS,
	CSS_SELECTOR_PSEUDO_ELEMENT,
	CSS_SELECTOR_ATTRIBUTE,
	CSS_SELECTOR_ATTRIBUTE_EQUAL,
	CSS_SELECTOR_ATTRIBUTE_DASHMATCH,
	CSS_SELECTOR_ATTRIBUTE_INCLUDES,
	CSS_SELECTOR_ATTRIBUTE_PREFIX,
	CSS_SELECTOR_ATTRIBUTE_SUFFIX,
	CSS_SELECTOR_ATTRIBUTE_SUBSTRING,
	/** One name from a `::part()` argument. Tested against the element's
	 *  `part` attribute, which is a space separated token list, so
	 *  `::part(a b)` becomes two details that must both hold. */
	CSS_SELECTOR_PSEUDO_PART
} css_selector_type;

typedef enum css_combinator {
	CSS_COMBINATOR_NONE,
	CSS_COMBINATOR_ANCESTOR,
	CSS_COMBINATOR_PARENT,
	CSS_COMBINATOR_SIBLING,
	CSS_COMBINATOR_GENERIC_SIBLING,
	/** `::part()`: the compound to the left is matched against the shadow
	 *  host of the tree the subject lives in, not against any ancestor in
	 *  its own tree. */
	CSS_COMBINATOR_PART
} css_combinator;

typedef enum css_selector_detail_value_type {
	CSS_SELECTOR_DETAIL_VALUE_STRING,
	CSS_SELECTOR_DETAIL_VALUE_NTH,
	CSS_SELECTOR_DETAIL_VALUE_SELECTORS
} css_selector_detail_value_type;

/**
 * A parenthesised selector list: the argument of `:is()` or `:where()`.
 *
 * The selectors are matched with the element under test as their subject, so
 * `:is(#a b)` on element E asks whether E is a `b` inside `#a`.
 *
 * Lists are owned by the stylesheet, not by the detail holding them: details
 * are copied by value as a selector grows, and a copy must not become a second
 * owner. They are chained on the sheet and freed with it.
 */
typedef struct css_selector_list {
	struct css_selector_list *next;	/**< Next list owned by the sheet */
	css_selector **selectors;	/**< Alternatives to try */
	uint32_t n_selectors;
	uint32_t specificity;		/**< Contribution to the host
					 *   selector: the largest of the
					 *   alternatives for `:is()`, 0 for
					 *   `:where()` */
} css_selector_list;

typedef union css_selector_detail_value {
	lwc_string *string;		/**< Interned string, or NULL */
	struct {
		int32_t a;
		int32_t b;
	} nth;				/**< Data for x = an + b */
	css_selector_list *selectors;	/**< `:is()` / `:where()` argument */
} css_selector_detail_value;

typedef struct css_selector_detail {
	css_qname qname;			/**< Interned name */
	css_selector_detail_value value;	/**< Detail value */

	unsigned int type       : 4,		/**< Type of selector */
		     comb       : 3,		/**< Type of combinator */
		     next       : 1,		/**< Another selector detail
						 * follows */
		     value_type : 2,		/**< Type of value field */
		     negate     : 1,		/**< Detail match is inverted */
		     layer      : 8;		/**< Cascade layer the rule sits in:
						 * CSS_LAYER_UNLAYERED, or an
						 * ordinal from
						 * css__layer_ordinal(). Only
						 * meaningful on a selector's
						 * FIRST detail, which is the
						 * one embedded in the
						 * css_selector. */
} css_selector_detail;

struct css_selector {
	css_selector *combinator;		/**< Combining selector */

	css_rule *rule;				/**< Owning rule */

#define CSS_SPECIFICITY_A 0x01000000
#define CSS_SPECIFICITY_B 0x00010000
#define CSS_SPECIFICITY_C 0x00000100
#define CSS_SPECIFICITY_D 0x00000001
	uint32_t specificity;			/**< Specificity of selector */

	css_selector_detail data;		/**< Selector data */
};

/**
 * Cascade sort key for a selector: cascade layer first, specificity second.
 *
 * CSS Cascade 5 6.1 puts the layer above specificity in the cascade order, and
 * unlayered declarations in the highest layer of their origin. Every place
 * that orders selectors -- the hash chains, the match walk, and the per
 * property comparison -- uses this so they stay in step.
 *
 * Only NORMAL declarations sort this way: for `!important` the layer order is
 * reversed, which css__wins_on_specificity() handles on its own.
 */
/** No `@layer` encloses the rule: it ranks above every layer of its origin. */
#define CSS_LAYER_UNLAYERED 0u
/** Below every real layer. Presentational hints live here; see set_hint(). */
#define CSS_LAYER_HINT 1u
/** First ordinal css__layer_ordinal() hands out. */
#define CSS_LAYER_FIRST 2u
/** Ordinals saturate here rather than wrap the 8-bit field. */
#define CSS_LAYER_MAX 254u

/**
 * Sort order of a cascade layer: later layers win, unlayered wins over all.
 */
static inline uint32_t css__layer_order(unsigned int layer)
{
	return layer == CSS_LAYER_UNLAYERED ? 255u : layer;
}

/**
 * Ordinal of a cascade layer name, in first-mention order.
 *
 * Layer names are shared across the stylesheets of one origin -- two separate
 * sheets that both say `@layer page` write into the SAME layer, which is what
 * a real browser does -- so the registry cannot live on a stylesheet. It is a
 * single ordered list of names for the process, extended the first time each
 * name is seen; the order a document declares (`@layer a, b, c;` before the
 * blocks, which is the idiom) is therefore the order used.
 *
 * \param name  Interned layer name, or NULL for an anonymous `@layer { }`
 * \return the layer's ordinal, in [CSS_LAYER_FIRST, CSS_LAYER_MAX]
 */
uint32_t css__layer_ordinal(lwc_string *name);

static inline uint64_t css__selector_rank(const css_selector *sel)
{
	return ((uint64_t) css__layer_order(sel->data.layer) << 32) |
			sel->specificity;
}

typedef enum css_rule_type {
	CSS_RULE_UNKNOWN,
	CSS_RULE_SELECTOR,
	CSS_RULE_CHARSET,
	CSS_RULE_IMPORT,
	CSS_RULE_MEDIA,
	CSS_RULE_FONT_FACE,
	CSS_RULE_PAGE,
	CSS_RULE_SUPPORTS,
	CSS_RULE_KEYFRAMES,
	CSS_RULE_KEYFRAME
} css_rule_type;

typedef enum css_rule_parent_type {
	CSS_RULE_PARENT_STYLESHEET,
	CSS_RULE_PARENT_RULE
} css_rule_parent_type;

struct css_rule {
	void *parent;				/**< containing rule or owning
						 * stylesheet (defined by ptype)
						 */
	css_rule *next;				/**< next in list */
	css_rule *prev;				/**< previous in list */

	uint32_t index; /**< index in sheet */
	uint16_t items; /**< number of items (selectors) in rule */
	uint8_t type;   /**< css_rule_type */
	uint8_t ptype;  /**< css_rule_parent_type */
} _ALIGNED;

typedef struct css_rule_selector {
	css_rule base;

	css_selector **selectors;
	css_style *style;
} css_rule_selector;

typedef struct css_rule_media {
	css_rule base;

	/** This is an `@layer name { ... }` block wearing a media rule's
	 *  clothes: a transparent grouping rule whose media is `all`. The flag
	 *  is what makes the selectors inside it layered for the cascade. */
	bool is_layer;

	/** Ordinal of the layer this block names, when is_layer is set. */
	uint32_t layer_ord;

	css_mq_query *media;

	css_rule *first_child;
	css_rule *last_child;
} css_rule_media;

/**
 * @supports rule.
 *
 * The condition is evaluated once, when the rule is parsed: what a UA
 * supports cannot change while a sheet is live, so there is nothing to
 * re-test at selection time.  A rule whose condition came out false is kept
 * as an empty container -- its contents are discarded as they are parsed --
 * so neither the selector hash nor the cascade ever sees them.
 */
typedef struct css_rule_supports {
	css_rule base;

	bool matched;

	css_rule *first_child;
	css_rule *last_child;
} css_rule_supports;

typedef struct css_rule_font_face {
	css_rule base;

	css_font_face *font_face;
} css_rule_font_face;

/**
 * @keyframes rule.
 *
 * A named container of keyframe blocks, in source order. It is not a
 * conditional group rule -- its children are not rulesets and never reach
 * the selector hash -- so it keeps its own child list rather than sharing
 * @media's.
 */
typedef struct css_rule_keyframes {
	css_rule base;

	lwc_string *name;

	css_rule *first_child;
	css_rule *last_child;
} css_rule_keyframes;

/**
 * One keyframe block inside an @keyframes rule.
 *
 * The keyframe selector is a list of offsets rather than a single one:
 * `0%, 50% { ... }` is one block that applies at both. Offsets are stored as
 * a css_fixed fraction of the animation (`from` is 0, `to` is 1) so that a
 * lookup can compare them exactly.
 */
typedef struct css_rule_keyframe {
	css_rule base;

	css_fixed *offsets;
	uint32_t n_offsets;

	css_style *style;
} css_rule_keyframe;

typedef struct css_rule_page {
	css_rule base;

	css_selector *selector;
	css_style *style;
} css_rule_page;

typedef struct css_rule_import {
	css_rule base;

	lwc_string *url;
	css_mq_query *media;

	css_stylesheet *sheet;
} css_rule_import;

typedef struct css_rule_charset {
	css_rule base;

	lwc_string *encoding;	/** \todo use MIB enum? */
} css_rule_charset;

struct css_stylesheet {
	css_selector_hash *selectors;		/**< Hashtable of selectors */

	uint32_t rule_count;			/**< Number of rules in sheet */
	css_rule *rule_list;			/**< List of rules in sheet */
	css_rule *last_rule;			/**< Last rule in list */

	bool disabled;				/**< Whether this sheet is
						 * disabled */

	char *url;				/**< URL of this sheet */
	char *title;				/**< Title of this sheet */

	css_language_level level;		/**< Language level of sheet */
	css_parser *parser;			/**< Core parser for sheet */
	void *parser_frontend;			/**< Frontend parser */
	lwc_string **propstrings;		/**< Property strings, for parser */

	bool quirks_allowed;			/**< Quirks permitted */
	bool quirks_used;			/**< Quirks actually used */

	bool uses_revert;			/**< Uses 'revert' property value */

	/** Contains at least one `::part()` selector. A document sheet is
	 *  otherwise never considered for a node inside a shadow tree; this
	 *  is what buys the exception back, without paying for it on the
	 *  overwhelming majority of sheets that have no part rules. */
	bool uses_part;

	bool inline_style;			/**< Is an inline style */

	size_t size;				/**< Size, in bytes */

	css_import_notification_fn import;	/**< Import notification function */
	void *import_pw;			/**< Private word */

	css_url_resolution_fn resolve;		/**< URL resolution function */
	void *resolve_pw;			/**< Private word */

	css_color_resolution_fn color;		/**< Colour resolution function */
	void *color_pw;				/**< Private word */

	/** System font resolution function */
	css_font_resolution_fn font;
	void *font_pw;				/**< Private word */

	css_style *cached_style;		/**< Cache for style parsing */

	lwc_string **string_vector;             /**< Bytecode string vector */
	uint32_t string_vector_l;               /**< The string vector allocated
						 * length in entries */
	uint32_t string_vector_c;               /**< The number of string
						 * vector entries used */

	struct css_custom_blob **custom_vector;	/**< Retained token values for
						 * custom properties and for
						 * declarations awaiting var()
						 * substitution */
	uint32_t custom_vector_l;		/**< Allocated length */
	uint32_t custom_vector_c;		/**< Entries used */

	css_selector_list *selector_lists;	/**< `:is()` / `:where()`
						 * arguments, freed with the
						 * sheet */
};

css_error css__stylesheet_style_create(css_stylesheet *sheet,
		css_style **style);
css_error css__stylesheet_style_append(css_style *style, css_code_t code);
css_error css__stylesheet_style_vappend(css_style *style, uint32_t style_count,
		...);
css_error css__stylesheet_style_destroy(css_style *style);
css_error css__stylesheet_merge_style(css_style *target, css_style *style);

/** Helper function to avoid distinct buildOPV call */
static inline css_error css__stylesheet_style_appendOPV(css_style *style,
		opcode_t opcode, uint8_t flags, uint16_t value)
{
	if ((flags & (0x7 << 1)) == FLAG_REVERT) {
		style->sheet->uses_revert = true;
	}
	return css__stylesheet_style_append(style,
			buildOPV(opcode, flags, value));
}

/** Helper function to set inherit generic value */
static inline css_error css_stylesheet_style_inherit(css_style *style,
		opcode_t opcode)
{
	return css__stylesheet_style_append(style,
			buildOPV(opcode, FLAG_INHERIT, 0));
}

/** Helper function to set initial generic value */
static inline css_error css_stylesheet_style_initial(css_style *style,
		opcode_t opcode)
{
	return css__stylesheet_style_append(style,
			buildOPV(opcode, FLAG_INITIAL, 0));
}

/** Helper function to set inherit generic value */
static inline css_error css_stylesheet_style_revert(css_style *style,
		opcode_t opcode)
{
	style->sheet->uses_revert = true;
	return css__stylesheet_style_append(style,
			buildOPV(opcode, FLAG_REVERT, 0));
}

/** Helper function to set initial generic value */
static inline css_error css_stylesheet_style_unset(css_style *style,
		opcode_t opcode)
{
	return css__stylesheet_style_append(style,
			buildOPV(opcode, FLAG_UNSET, 0));
}

/** Helper function to set initial generic value */
static inline css_error css_stylesheet_style_flag_value(css_style *style,
		enum flag_value flag_value, opcode_t opcode)
{
	enum flag flag = flag_value << 1;
	if (flag == FLAG_REVERT) {
		style->sheet->uses_revert = true;
	}
	return css__stylesheet_style_append(style,
			buildOPV(opcode, flag, 0));
}

css_error css__stylesheet_selector_create(css_stylesheet *sheet,
		css_qname *qname, css_selector **selector);
css_error css__stylesheet_selector_destroy(css_stylesheet *sheet,
		css_selector *selector);

css_error css__stylesheet_selector_list_create(css_stylesheet *sheet,
		css_selector_list **list);
css_error css__stylesheet_selector_list_append(css_stylesheet *sheet,
		css_selector_list *list, css_selector *selector);

css_error css__stylesheet_selector_detail_init(css_stylesheet *sheet,
		css_selector_type type, css_qname *qname,
		css_selector_detail_value value,
		css_selector_detail_value_type value_type,
		bool negate, css_selector_detail *detail);

css_error css__stylesheet_selector_append_specific(css_stylesheet *sheet,
		css_selector **parent, const css_selector_detail *specific);

css_error css__stylesheet_selector_combine(css_stylesheet *sheet,
		css_combinator type, css_selector *a, css_selector *b);

css_error css__stylesheet_rule_create(css_stylesheet *sheet, css_rule_type type,
		css_rule **rule);
css_error css__stylesheet_rule_destroy(css_stylesheet *sheet, css_rule *rule);

css_error css__stylesheet_rule_add_selector(css_stylesheet *sheet,
		css_rule *rule, css_selector *selector);

css_error css__stylesheet_rule_append_style(css_stylesheet *sheet,
		css_rule *rule, css_style *style);

css_error css__stylesheet_rule_set_charset(css_stylesheet *sheet,
		css_rule *rule, lwc_string *charset);

css_error css__stylesheet_rule_set_nascent_import(css_stylesheet *sheet,
		css_rule *rule, lwc_string *url, css_mq_query *media);

css_error css__stylesheet_rule_set_media(css_stylesheet *sheet,
		css_rule *rule, css_mq_query *media);

css_error css__stylesheet_rule_set_supports(css_stylesheet *sheet,
		css_rule *rule, bool matched);

css_error css__stylesheet_rule_set_page_selector(css_stylesheet *sheet,
		css_rule *rule, css_selector *sel);

css_error css__stylesheet_rule_set_keyframes_name(css_stylesheet *sheet,
		css_rule *rule, lwc_string *name);

css_error css__stylesheet_rule_set_keyframe_offsets(css_stylesheet *sheet,
		css_rule *rule, css_fixed *offsets, uint32_t n_offsets);

css_error css__stylesheet_add_rule(css_stylesheet *sheet, css_rule *rule,
		css_rule *parent);
css_error css__stylesheet_remove_rule(css_stylesheet *sheet, css_rule *rule);

css_error css__stylesheet_string_get(css_stylesheet *sheet,
		uint32_t string_number, lwc_string **string);

css_error css__stylesheet_string_add(css_stylesheet *sheet,
		lwc_string *string, uint32_t *string_number);

#endif


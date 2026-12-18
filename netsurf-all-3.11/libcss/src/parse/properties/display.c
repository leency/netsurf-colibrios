/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 */

/*
 * display (CSS Display 3 section 2):
 *
 *   [ <display-outside> || <display-inside> ] | <display-listitem> |
 *   <display-internal> | <display-box> | <display-legacy>
 *
 * The engine's box model knows the legacy single keywords, so the two-value
 * spellings are mapped onto them as the spec's own table (section 2.6) does:
 * `block flow-root` is `flow-root`, `inline flow-root` is `inline-block`,
 * `inline flex` is `inline-flex`, and so on. `list-item` may carry an
 * outside keyword and flow / flow-root; only the block-level flow form has a
 * box type here, so the others are refused rather than mis-rendered as it.
 * `ruby` and `run-in` inside values have no formatting context in this
 * engine and are refused too, as they are in Chromium.
 */

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"

/* Single keywords: the legacy values, `contents`, `none`, and the two
 * inside keywords that mean something alone (`flow` = block flow,
 * `flow-root`). */
static const struct {
	int name;
	uint16_t value;
} single[] = {
	{ INLINE, DISPLAY_INLINE },
	{ BLOCK, DISPLAY_BLOCK },
	{ LIST_ITEM, DISPLAY_LIST_ITEM },
	{ RUN_IN, DISPLAY_RUN_IN },
	{ INLINE_BLOCK, DISPLAY_INLINE_BLOCK },
	{ TABLE, DISPLAY_TABLE },
	{ INLINE_TABLE, DISPLAY_INLINE_TABLE },
	{ TABLE_ROW_GROUP, DISPLAY_TABLE_ROW_GROUP },
	{ TABLE_HEADER_GROUP, DISPLAY_TABLE_HEADER_GROUP },
	{ TABLE_FOOTER_GROUP, DISPLAY_TABLE_FOOTER_GROUP },
	{ TABLE_ROW, DISPLAY_TABLE_ROW },
	{ TABLE_COLUMN_GROUP, DISPLAY_TABLE_COLUMN_GROUP },
	{ TABLE_COLUMN, DISPLAY_TABLE_COLUMN },
	{ TABLE_CELL, DISPLAY_TABLE_CELL },
	{ TABLE_CAPTION, DISPLAY_TABLE_CAPTION },
	{ NONE, DISPLAY_NONE },
	{ FLEX, DISPLAY_FLEX },
	{ INLINE_FLEX, DISPLAY_INLINE_FLEX },
	{ GRID, DISPLAY_GRID },
	{ INLINE_GRID, DISPLAY_INLINE_GRID },
	{ CONTENTS, DISPLAY_CONTENTS },
	{ FLOW_ROOT, DISPLAY_FLOW_ROOT },
	{ FLOW, DISPLAY_BLOCK },
};

enum { OUT_NONE, OUT_BLOCK, OUT_INLINE };
enum { IN_NONE, IN_FLOW, IN_FLOW_ROOT, IN_TABLE, IN_FLEX, IN_GRID };

static bool is_kw(css_language *c, const css_token *token, int name)
{
	bool match;

	return token != NULL && token->type == CSS_TOKEN_IDENT &&
			lwc_string_caseless_isequal(token->idata,
			c->strings[name], &match) == lwc_error_ok && match;
}

/**
 * Parse display
 *
 * \param c	  Parsing context
 * \param vector  Vector of tokens to process
 * \param ctx	  Pointer to vector iteration context
 * \param result  Pointer to location to receive resulting style
 * \return CSS_OK on success,
 *	   CSS_NOMEM on memory exhaustion,
 *	   CSS_INVALID if the input is not valid
 *
 * Post condition: \a *ctx is updated with the next token to process
 *		   If the input is invalid, then \a *ctx remains unchanged.
 */
css_error css__parse_display(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	enum flag_value flag_value;
	int outside = OUT_NONE, inside = IN_NONE;
	bool list_item = false;
	int n = 0;
	uint16_t value;
	size_t i;

	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL || token->type != CSS_TOKEN_IDENT) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	flag_value = get_css_flag_value(c, token);
	if (flag_value != FLAG_VALUE__NONE)
		return css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_DISPLAY);

	/* The multi-keyword grammar: up to three of outside, inside and
	 * list-item, in any order, each at most once. */
	*ctx = orig_ctx;
	for (;;) {
		int32_t before = *ctx;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || token->type != CSS_TOKEN_IDENT) {
			*ctx = before;
			break;
		}

		if (outside == OUT_NONE && is_kw(c, token, BLOCK)) {
			outside = OUT_BLOCK;
		} else if (outside == OUT_NONE && is_kw(c, token, INLINE)) {
			outside = OUT_INLINE;
		} else if (inside == IN_NONE && is_kw(c, token, FLOW)) {
			inside = IN_FLOW;
		} else if (inside == IN_NONE && is_kw(c, token, FLOW_ROOT)) {
			inside = IN_FLOW_ROOT;
		} else if (inside == IN_NONE && is_kw(c, token, TABLE)) {
			inside = IN_TABLE;
		} else if (inside == IN_NONE && is_kw(c, token, FLEX)) {
			inside = IN_FLEX;
		} else if (inside == IN_NONE && is_kw(c, token, GRID)) {
			inside = IN_GRID;
		} else if (!list_item && is_kw(c, token, LIST_ITEM)) {
			list_item = true;
		} else {
			*ctx = before;
			break;
		}
		parserutils_vector_iterate(vector, ctx);
		n++;
	}

	if (n <= 1) {
		/* One keyword, or none the loop above knows: the legacy
		 * table, which also covers none, contents, run-in, the table
		 * parts and the inline-* legacies. */
		*ctx = orig_ctx;
		token = parserutils_vector_iterate(vector, ctx);
		for (i = 0; i < sizeof(single) / sizeof(single[0]); i++) {
			if (is_kw(c, token, single[i].name))
				return css__stylesheet_style_appendOPV(result,
						CSS_PROP_DISPLAY, 0,
						single[i].value);
		}
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	if (list_item) {
		/* <display-listitem> = <display-outside>? && [ flow |
		 * flow-root ]? && list-item; the block flow one is the
		 * list-item this engine lays out. */
		if (outside == OUT_INLINE || inside == IN_FLOW_ROOT ||
				inside == IN_TABLE || inside == IN_FLEX ||
				inside == IN_GRID) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}
		value = DISPLAY_LIST_ITEM;
	} else {
		bool inl = (outside == OUT_INLINE);

		switch (inside) {
		case IN_NONE:
		case IN_FLOW:
			value = inl ? DISPLAY_INLINE : DISPLAY_BLOCK;
			break;
		case IN_FLOW_ROOT:
			value = inl ? DISPLAY_INLINE_BLOCK : DISPLAY_FLOW_ROOT;
			break;
		case IN_TABLE:
			value = inl ? DISPLAY_INLINE_TABLE : DISPLAY_TABLE;
			break;
		case IN_FLEX:
			value = inl ? DISPLAY_INLINE_FLEX : DISPLAY_FLEX;
			break;
		default:
			value = inl ? DISPLAY_INLINE_GRID : DISPLAY_GRID;
			break;
		}
	}

	return css__stylesheet_style_appendOPV(result, CSS_PROP_DISPLAY, 0,
			value);
}

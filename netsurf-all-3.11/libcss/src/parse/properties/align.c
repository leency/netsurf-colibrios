/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 */

/* CSS Box Alignment 3 -- the six alignment properties.
 *
 * Hand-written, replacing six generated keyword parsers, because the grammar
 * is not a list of keywords: `first baseline`, `last baseline`, `safe start`,
 * `unsafe end` and `legacy left` are all two tokens, and the generator can
 * only match one.
 *
 * The six differ only in which of the same handful of value groups they
 * accept, so they share one parser and a table saying what each allows. The
 * value emitted is the value the computed style stores -- opcodes.h numbers
 * them identically -- so the cascade has nothing to translate.
 */

#include <assert.h>
#include <string.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"

/** What one property accepts, and what it calls the values it shares. */
struct align_spec {
	opcode_t op;

	bool allow_auto;		/**< `auto` (the -self properties) */
	bool allow_normal;
	bool allow_stretch;
	bool allow_baseline;
	bool allow_distribution;	/**< space-between and friends */
	bool allow_self_position;	/**< self-start / self-end */
	bool allow_left_right;		/**< the inline axis only */
	bool allow_legacy;		/**< justify-items only */

	/* The spelling of each shared value for this property. */
	uint16_t v_auto;
	uint16_t v_normal;
	uint16_t v_stretch;
	uint16_t v_baseline;
	uint16_t v_last_baseline;
	uint16_t v_center;
	uint16_t v_start;
	uint16_t v_end;
	/* The plain `start` / `end` keywords, where a property tells them
	 * apart from flex-start / flex-end (justify-content does: they are
	 * writing-mode relative, the flex-* pair is main-axis relative).
	 * Zero means "same as v_start / v_end". */
	uint16_t v_plain_start;
	uint16_t v_plain_end;
	uint16_t v_self_start;
	uint16_t v_self_end;
	uint16_t v_left;
	uint16_t v_right;
	uint16_t v_space_between;
	uint16_t v_space_around;
	uint16_t v_space_evenly;
	uint16_t v_legacy;
	uint16_t v_legacy_left;
	uint16_t v_legacy_right;
	uint16_t v_legacy_center;
};

/** Is this token the given interned keyword? */
static bool kw(css_language *c, const css_token *token, int id)
{
	bool match = false;

	return token != NULL && token->type == CSS_TOKEN_IDENT &&
			lwc_string_caseless_isequal(token->idata,
					c->strings[id], &match) ==
					lwc_error_ok && match;
}

/**
 * Parse one alignment value.
 *
 * \param c       Parsing context
 * \param vector  Vector of tokens to process
 * \param ctx     Pointer to vector iteration context
 * \param spec    What this property accepts
 * \param value   Updated with the value to emit
 * \return CSS_OK on success, CSS_INVALID if the input is not valid
 */
static css_error parse_align_value(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		const struct align_spec *spec, uint16_t *value)
{
	const css_token *token;
	uint16_t position;
	bool safe = false;

	consumeWhitespace(vector, ctx);
	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	/* ---- the values that stand alone ---- */
	if (spec->allow_auto && kw(c, token, AUTO)) {
		parserutils_vector_iterate(vector, ctx);
		*value = spec->v_auto;
		return CSS_OK;
	}

	if (spec->allow_normal && kw(c, token, NORMAL)) {
		parserutils_vector_iterate(vector, ctx);
		*value = spec->v_normal;
		return CSS_OK;
	}

	if (spec->allow_distribution) {
		bool found = true;
		uint16_t v = 0;

		if (kw(c, token, SPACE_BETWEEN))
			v = spec->v_space_between;
		else if (kw(c, token, SPACE_AROUND))
			v = spec->v_space_around;
		else if (kw(c, token, SPACE_EVENLY))
			v = spec->v_space_evenly;
		else
			found = false;

		if (found) {
			parserutils_vector_iterate(vector, ctx);
			*value = v;
			return CSS_OK;
		}
	}

	if (spec->allow_stretch && kw(c, token, STRETCH)) {
		parserutils_vector_iterate(vector, ctx);
		*value = spec->v_stretch;
		return CSS_OK;
	}

	/* ---- <baseline-position> = [ first | last ]? baseline ---- */
	if (spec->allow_baseline) {
		bool last = false;
		int32_t save = *ctx;

		if (kw(c, token, FIRST) || kw(c, token, LAST_KW)) {
			last = kw(c, token, LAST_KW);
			parserutils_vector_iterate(vector, ctx);
			consumeWhitespace(vector, ctx);
			token = parserutils_vector_peek(vector, *ctx);
		}

		if (kw(c, token, BASELINE)) {
			parserutils_vector_iterate(vector, ctx);
			*value = last ? spec->v_last_baseline :
					spec->v_baseline;
			return CSS_OK;
		}

		/* `first` or `last` with no `baseline` after it. */
		*ctx = save;
		token = parserutils_vector_peek(vector, *ctx);
	}

	/* ---- legacy, justify-items only ---- */
	if (spec->allow_legacy && kw(c, token, LEGACY_KW)) {
		parserutils_vector_iterate(vector, ctx);
		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);

		if (kw(c, token, LEFT)) {
			parserutils_vector_iterate(vector, ctx);
			*value = spec->v_legacy_left;
		} else if (kw(c, token, RIGHT)) {
			parserutils_vector_iterate(vector, ctx);
			*value = spec->v_legacy_right;
		} else if (kw(c, token, CENTER)) {
			parserutils_vector_iterate(vector, ctx);
			*value = spec->v_legacy_center;
		} else {
			*value = spec->v_legacy;
		}

		return CSS_OK;
	}

	/* ---- <overflow-position>? <position> ----
	 *
	 * `unsafe` asks for what happens anyway when nothing is said, so it is
	 * consumed and forgotten; `safe` is remembered. */
	if (kw(c, token, SAFE_KW) || kw(c, token, UNSAFE_KW)) {
		safe = kw(c, token, SAFE_KW);
		parserutils_vector_iterate(vector, ctx);
		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
	}

	if (kw(c, token, CENTER))
		position = spec->v_center;
	else if (kw(c, token, START_KW))
		position = spec->v_plain_start ? spec->v_plain_start :
				spec->v_start;
	else if (kw(c, token, END_KW))
		position = spec->v_plain_end ? spec->v_plain_end :
				spec->v_end;
	else if (kw(c, token, FLEX_START))
		position = spec->v_start;
	else if (kw(c, token, FLEX_END))
		position = spec->v_end;
	else if (spec->allow_self_position && kw(c, token, SELF_START_KW))
		position = spec->v_self_start;
	else if (spec->allow_self_position && kw(c, token, SELF_END_KW))
		position = spec->v_self_end;
	else if (spec->allow_left_right && kw(c, token, LEFT))
		position = spec->v_left;
	else if (spec->allow_left_right && kw(c, token, RIGHT))
		position = spec->v_right;
	else
		return CSS_INVALID;

	parserutils_vector_iterate(vector, ctx);

	*value = position | (safe ? CSS_ALIGN_SAFE : 0);

	return CSS_OK;
}

/** Parse one alignment property and append it to the style. */
static css_error parse_align_property(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, const struct align_spec *spec)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	enum flag_value flag_value;
	uint16_t value = 0;
	css_error error;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	flag_value = get_css_flag_value(c, token);
	if (flag_value != FLAG_VALUE__NONE) {
		error = css_stylesheet_style_flag_value(result, flag_value,
				spec->op);
		if (error == CSS_OK)
			parserutils_vector_iterate(vector, ctx);
		return error;
	}

	error = parse_align_value(c, vector, ctx, spec, &value);
	if (error != CSS_OK) {
		*ctx = orig_ctx;
		return error;
	}

	error = css__stylesheet_style_appendOPV(result, spec->op, 0, value);
	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}

#define ALIGN_PARSER(name, ...)					\
css_error css__parse_##name(css_language *c,				\
		const parserutils_vector *vector, int32_t *ctx,		\
		css_style *result)					\
{									\
	static const struct align_spec spec = __VA_ARGS__;			\
									\
	return parse_align_property(c, vector, ctx, result, &spec);	\
}

ALIGN_PARSER(align_items, {
	.op = CSS_PROP_ALIGN_ITEMS,
	.allow_normal = true, .allow_stretch = true, .allow_baseline = true,
	.allow_self_position = true,
	.v_normal = CSS_ALIGN_ITEMS_NORMAL,
	.v_stretch = CSS_ALIGN_ITEMS_STRETCH,
	.v_baseline = CSS_ALIGN_ITEMS_BASELINE,
	.v_last_baseline = CSS_ALIGN_ITEMS_LAST_BASELINE,
	.v_center = CSS_ALIGN_ITEMS_CENTER,
	.v_start = CSS_ALIGN_ITEMS_FLEX_START,
	.v_end = CSS_ALIGN_ITEMS_FLEX_END,
	.v_self_start = CSS_ALIGN_ITEMS_SELF_START,
	.v_self_end = CSS_ALIGN_ITEMS_SELF_END
})

ALIGN_PARSER(align_self, {
	.op = CSS_PROP_ALIGN_SELF,
	.allow_auto = true, .allow_normal = true, .allow_stretch = true,
	.allow_baseline = true, .allow_self_position = true,
	.v_auto = CSS_ALIGN_SELF_AUTO,
	.v_normal = CSS_ALIGN_SELF_NORMAL,
	.v_stretch = CSS_ALIGN_SELF_STRETCH,
	.v_baseline = CSS_ALIGN_SELF_BASELINE,
	.v_last_baseline = CSS_ALIGN_SELF_LAST_BASELINE,
	.v_center = CSS_ALIGN_SELF_CENTER,
	.v_start = CSS_ALIGN_SELF_FLEX_START,
	.v_end = CSS_ALIGN_SELF_FLEX_END,
	.v_self_start = CSS_ALIGN_SELF_SELF_START,
	.v_self_end = CSS_ALIGN_SELF_SELF_END
})

ALIGN_PARSER(align_content, {
	.op = CSS_PROP_ALIGN_CONTENT,
	.allow_normal = true, .allow_stretch = true, .allow_baseline = true,
	.allow_distribution = true,
	.v_normal = CSS_ALIGN_CONTENT_NORMAL,
	.v_stretch = CSS_ALIGN_CONTENT_STRETCH,
	.v_baseline = CSS_ALIGN_CONTENT_BASELINE,
	.v_last_baseline = CSS_ALIGN_CONTENT_LAST_BASELINE,
	.v_center = CSS_ALIGN_CONTENT_CENTER,
	.v_start = CSS_ALIGN_CONTENT_FLEX_START,
	.v_end = CSS_ALIGN_CONTENT_FLEX_END,
	.v_space_between = CSS_ALIGN_CONTENT_SPACE_BETWEEN,
	.v_space_around = CSS_ALIGN_CONTENT_SPACE_AROUND,
	.v_space_evenly = CSS_ALIGN_CONTENT_SPACE_EVENLY
})

ALIGN_PARSER(justify_content, {
	.op = CSS_PROP_JUSTIFY_CONTENT,
	.allow_normal = true, .allow_stretch = true, .allow_baseline = true,
	.allow_distribution = true, .allow_left_right = true,
	.v_normal = CSS_JUSTIFY_CONTENT_NORMAL,
	.v_stretch = CSS_JUSTIFY_CONTENT_STRETCH,
	.v_baseline = CSS_JUSTIFY_CONTENT_BASELINE,
	.v_last_baseline = CSS_JUSTIFY_CONTENT_LAST_BASELINE,
	.v_center = CSS_JUSTIFY_CONTENT_CENTER,
	.v_start = CSS_JUSTIFY_CONTENT_FLEX_START,
	.v_end = CSS_JUSTIFY_CONTENT_FLEX_END,
	.v_plain_start = CSS_JUSTIFY_CONTENT_START,
	.v_plain_end = CSS_JUSTIFY_CONTENT_END,
	.v_left = CSS_JUSTIFY_CONTENT_LEFT,
	.v_right = CSS_JUSTIFY_CONTENT_RIGHT,
	.v_space_between = CSS_JUSTIFY_CONTENT_SPACE_BETWEEN,
	.v_space_around = CSS_JUSTIFY_CONTENT_SPACE_AROUND,
	.v_space_evenly = CSS_JUSTIFY_CONTENT_SPACE_EVENLY
})

ALIGN_PARSER(justify_items, {
	.op = CSS_PROP_JUSTIFY_ITEMS,
	.allow_normal = true, .allow_stretch = true, .allow_baseline = true,
	.allow_self_position = true, .allow_left_right = true,
	.allow_legacy = true,
	.v_normal = CSS_JUSTIFY_ITEMS_NORMAL,
	.v_stretch = CSS_JUSTIFY_ITEMS_STRETCH,
	.v_baseline = CSS_JUSTIFY_ITEMS_BASELINE,
	.v_last_baseline = CSS_JUSTIFY_ITEMS_LAST_BASELINE,
	.v_center = CSS_JUSTIFY_ITEMS_CENTER,
	.v_start = CSS_JUSTIFY_ITEMS_START,
	.v_end = CSS_JUSTIFY_ITEMS_END,
	.v_self_start = CSS_JUSTIFY_ITEMS_SELF_START,
	.v_self_end = CSS_JUSTIFY_ITEMS_SELF_END,
	.v_left = CSS_JUSTIFY_ITEMS_LEFT,
	.v_right = CSS_JUSTIFY_ITEMS_RIGHT,
	.v_legacy = CSS_JUSTIFY_ITEMS_LEGACY,
	.v_legacy_left = CSS_JUSTIFY_ITEMS_LEGACY_LEFT,
	.v_legacy_right = CSS_JUSTIFY_ITEMS_LEGACY_RIGHT,
	.v_legacy_center = CSS_JUSTIFY_ITEMS_LEGACY_CENTER
})

ALIGN_PARSER(justify_self, {
	.op = CSS_PROP_JUSTIFY_SELF,
	.allow_auto = true, .allow_normal = true, .allow_stretch = true,
	.allow_baseline = true, .allow_self_position = true,
	.allow_left_right = true,
	.v_auto = CSS_JUSTIFY_SELF_AUTO,
	.v_normal = CSS_JUSTIFY_SELF_NORMAL,
	.v_stretch = CSS_JUSTIFY_SELF_STRETCH,
	.v_baseline = CSS_JUSTIFY_SELF_BASELINE,
	.v_last_baseline = CSS_JUSTIFY_SELF_LAST_BASELINE,
	.v_center = CSS_JUSTIFY_SELF_CENTER,
	.v_start = CSS_JUSTIFY_SELF_START,
	.v_end = CSS_JUSTIFY_SELF_END,
	.v_self_start = CSS_JUSTIFY_SELF_SELF_START,
	.v_self_end = CSS_JUSTIFY_SELF_SELF_END,
	.v_left = CSS_JUSTIFY_SELF_LEFT,
	.v_right = CSS_JUSTIFY_SELF_RIGHT
})

#undef ALIGN_PARSER

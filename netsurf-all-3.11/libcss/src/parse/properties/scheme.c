/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 */

/*
 * Three properties about the environment the page is shown in:
 *
 *   touch-action:    auto | none | [ [ pan-x | pan-left | pan-right ] ||
 *                    [ pan-y | pan-up | pan-down ] || pinch-zoom ] |
 *                    manipulation                        (Pointer Events 3)
 *   color-scheme:    normal | [ light | dark | <custom-ident> ]+ && only?
 *                                                        (CSS Color Adjust 1)
 *   scrollbar-color: auto | <color>{2}                   (CSS Scrollbars 1)
 */

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"

static bool is_ident(css_language *c, const css_token *token, int name)
{
	bool match;

	return token != NULL && token->type == CSS_TOKEN_IDENT &&
			lwc_string_caseless_isequal(token->idata,
			c->strings[name], &match) == lwc_error_ok && match;
}

static css_error parse_flag(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, enum css_properties_e op)
{
	const css_token *token = parserutils_vector_peek(vector, *ctx);
	enum flag_value flag_value;

	if (token == NULL)
		return CSS_INVALID;
	flag_value = get_css_flag_value(c, token);
	if (flag_value == FLAG_VALUE__NONE)
		return CSS_INVALID;
	parserutils_vector_iterate(vector, ctx);
	return css_stylesheet_style_flag_value(result, flag_value, op);
}

/* ---- touch-action --------------------------------------------------------- */

css_error css__parse_touch_action(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	uint16_t bits = 0;
	int n = 0;

	if (parse_flag(c, vector, ctx, result, CSS_PROP_TOUCH_ACTION) ==
			CSS_OK)
		return CSS_OK;

	token = parserutils_vector_peek(vector, *ctx);
	if (is_ident(c, token, AUTO) || is_ident(c, token, NONE) ||
			is_ident(c, token, MANIPULATION)) {
		uint16_t value = is_ident(c, token, AUTO) ? TOUCH_ACTION_AUTO :
				is_ident(c, token, NONE) ? TOUCH_ACTION_NONE :
				TOUCH_ACTION_MANIPULATION;

		parserutils_vector_iterate(vector, ctx);
		return css__stylesheet_style_appendOPV(result,
				CSS_PROP_TOUCH_ACTION, 0, value);
	}

	/* [ pan-x | pan-left | pan-right ] || [ pan-y | pan-up | pan-down ]
	 * || pinch-zoom: one from each group at most, any order. */
	for (;;) {
		int32_t before = *ctx;
		static const uint16_t x_group = TOUCH_ACTION_PAN_X |
				TOUCH_ACTION_PAN_LEFT | TOUCH_ACTION_PAN_RIGHT;
		static const uint16_t y_group = TOUCH_ACTION_PAN_Y |
				TOUCH_ACTION_PAN_UP | TOUCH_ACTION_PAN_DOWN;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if ((bits & x_group) == 0 && is_ident(c, token, PAN_X)) {
			bits |= TOUCH_ACTION_PAN_X;
		} else if ((bits & x_group) == 0 &&
				is_ident(c, token, PAN_LEFT)) {
			bits |= TOUCH_ACTION_PAN_LEFT;
		} else if ((bits & x_group) == 0 &&
				is_ident(c, token, PAN_RIGHT)) {
			bits |= TOUCH_ACTION_PAN_RIGHT;
		} else if ((bits & y_group) == 0 && is_ident(c, token, PAN_Y)) {
			bits |= TOUCH_ACTION_PAN_Y;
		} else if ((bits & y_group) == 0 &&
				is_ident(c, token, PAN_UP)) {
			bits |= TOUCH_ACTION_PAN_UP;
		} else if ((bits & y_group) == 0 &&
				is_ident(c, token, PAN_DOWN)) {
			bits |= TOUCH_ACTION_PAN_DOWN;
		} else if ((bits & TOUCH_ACTION_PINCH_ZOOM) == 0 &&
				is_ident(c, token, PINCH_ZOOM)) {
			bits |= TOUCH_ACTION_PINCH_ZOOM;
		} else {
			*ctx = before;
			break;
		}
		parserutils_vector_iterate(vector, ctx);
		n++;
	}

	if (n == 0) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	return css__stylesheet_style_appendOPV(result, CSS_PROP_TOUCH_ACTION,
			0, bits);
}

/* ---- color-scheme --------------------------------------------------------- */

#define COLOR_SCHEME_MAX_IDENTS 16

css_error css__parse_color_scheme(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	uint32_t idents[COLOR_SCHEME_MAX_IDENTS];
	uint32_t n_idents = 0;
	uint16_t bits = 0;
	int n = 0;
	css_error error;
	uint32_t i;

	if (parse_flag(c, vector, ctx, result, CSS_PROP_COLOR_SCHEME) ==
			CSS_OK)
		return CSS_OK;

	token = parserutils_vector_peek(vector, *ctx);
	if (is_ident(c, token, NORMAL)) {
		parserutils_vector_iterate(vector, ctx);
		return css__stylesheet_style_appendOPV(result,
				CSS_PROP_COLOR_SCHEME, 0, COLOR_SCHEME_NORMAL);
	}

	/* [ light | dark | <custom-ident> ]+ && only?: `only` may come first
	 * or last, once; `normal` and the CSS-wide keywords are excluded from
	 * <custom-ident> (section 2.1). */
	for (;;) {
		int32_t before = *ctx;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || token->type != CSS_TOKEN_IDENT ||
				tokenIsChar(token, '!')) {
			*ctx = before;
			break;
		}
		if (get_css_flag_value(c, token) != FLAG_VALUE__NONE ||
				is_ident(c, token, NORMAL) ||
				is_ident(c, token, DEFAULT)) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}

		if (is_ident(c, token, ONLY)) {
			if ((bits & COLOR_SCHEME_ONLY) != 0 ||
					(n != 0 && n_idents == 0 &&
					 (bits & ~COLOR_SCHEME_ONLY) == 0)) {
				*ctx = orig_ctx;
				return CSS_INVALID;
			}
			bits |= COLOR_SCHEME_ONLY;
		} else if (is_ident(c, token, LIGHT)) {
			bits |= COLOR_SCHEME_LIGHT;
		} else if (is_ident(c, token, DARK)) {
			bits |= COLOR_SCHEME_DARK;
		} else {
			if (n_idents == COLOR_SCHEME_MAX_IDENTS) {
				*ctx = orig_ctx;
				return CSS_INVALID;
			}
			error = css__stylesheet_string_add(c->sheet,
					lwc_string_ref(token->idata),
					&idents[n_idents]);
			if (error != CSS_OK) {
				*ctx = orig_ctx;
				return error;
			}
			n_idents++;
		}
		parserutils_vector_iterate(vector, ctx);
		n++;
	}

	/* `only` on its own names no scheme */
	if (n == 0 || (bits & ~COLOR_SCHEME_ONLY) == 0) {
		if (n_idents == 0) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}
	}

	error = css__stylesheet_style_appendOPV(result, CSS_PROP_COLOR_SCHEME,
			0, COLOR_SCHEME_SET | bits);
	if (error == CSS_OK)
		error = css__stylesheet_style_append(result, n_idents);
	for (i = 0; error == CSS_OK && i < n_idents; i++)
		error = css__stylesheet_style_append(result, idents[i]);
	if (error != CSS_OK)
		*ctx = orig_ctx;
	return error;
}

/* ---- scrollbar-color ------------------------------------------------------ */

css_error css__parse_scrollbar_color(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	uint16_t value[2] = { 0, 0 };
	uint32_t colour[2] = { 0, 0 };
	css_error error;
	int i;

	if (parse_flag(c, vector, ctx, result, CSS_PROP_SCROLLBAR_COLOR) ==
			CSS_OK)
		return CSS_OK;

	token = parserutils_vector_peek(vector, *ctx);
	if (is_ident(c, token, AUTO)) {
		parserutils_vector_iterate(vector, ctx);
		return css__stylesheet_style_appendOPV(result,
				CSS_PROP_SCROLLBAR_COLOR, 0,
				SCROLLBAR_COLOR_AUTO);
	}

	/* thumb, then track */
	for (i = 0; i < 2; i++) {
		consumeWhitespace(vector, ctx);
		error = css__parse_colour_specifier(c, vector, ctx, &value[i],
				&colour[i]);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}
	}

	error = css__stylesheet_style_appendOPV(result,
			CSS_PROP_SCROLLBAR_COLOR, 0, SCROLLBAR_COLOR_SET);
	for (i = 0; error == CSS_OK && i < 2; i++) {
		uint32_t type = value[i] == COLOR_TRANSPARENT ?
				TEXT_EMPHASIS_COLOR_TRANSPARENT :
				value[i] == COLOR_CURRENT_COLOR ?
				TEXT_EMPHASIS_COLOR_CURRENT_COLOR :
				TEXT_EMPHASIS_COLOR_SET;

		error = css__stylesheet_style_append(result, type);
		if (error == CSS_OK)
			error = css__stylesheet_style_append(result, colour[i]);
	}
	if (error != CSS_OK)
		*ctx = orig_ctx;
	return error;
}

/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 */

/*
 * CSS Text Decoration 3: text-underline-position, text-emphasis-style,
 * text-emphasis-color, text-emphasis-position. All four inherit; all four
 * live in the rare block under the misc bits (see ui.c for the pattern).
 */

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/propset.h"
#include "select/propget.h"
#include "select/rare.h"
#include "utils/utils.h"

#include "select/properties/properties.h"
#include "select/properties/helpers.h"
#include "select/properties/misc.h"

/* The two macros mirror ui.c's; the file is separate so that a property
 * here can be found by its spec, not by which batch added it. */
#define TD_FUNCS(ident, BIT, decode, copy_fn, initial_stmt)		\
css_error css__cascade_##ident(uint32_t opv, css_style *style,		\
		css_select_state *state)					\
{									\
	return decode(opv, style, state);				\
}									\
css_error css__set_##ident##_from_hint(const css_hint *hint,		\
		css_computed_style *style)					\
{									\
	UNUSED(hint); UNUSED(style);					\
	return CSS_OK;							\
}									\
css_error css__initial_##ident(css_select_state *state)		\
{									\
	css_computed_rare *r;						\
	/* Inherited: the initial value is recorded, or composition	\
	 * would take the parent's (an explicit `initial`). */		\
	r = css__misc_mark(state->computed, BIT, true, false);		\
	if (r == NULL)							\
		return CSS_NOMEM;					\
	initial_stmt;							\
	return CSS_OK;							\
}									\
css_error css__copy_##ident(const css_computed_style *from,		\
		css_computed_style *to)					\
{									\
	if (from == to)							\
		return CSS_OK;						\
	return copy_fn(from, to);					\
}									\
css_error css__compose_##ident(const css_computed_style *parent,	\
		const css_computed_style *child,				\
		css_computed_style *result)					\
{									\
	const css_computed_style *src = child;				\
									\
	if (css__misc_is_inherit(child, BIT) ||				\
			!css__misc_is_set(child, BIT))			\
		src = parent;						\
	return css__copy_##ident(src, result);				\
}

#define TD_POD_COPY(name, BIT, ...)					\
static css_error name(const css_computed_style *from,			\
		css_computed_style *to)					\
{									\
	css_computed_rare *r;						\
	const css_computed_rare *f = from->rare;			\
									\
	if (!css__misc_is_set(from, BIT)) {				\
		css__misc_mark(to, BIT, false, false);			\
		return CSS_OK;						\
	}								\
	r = css__misc_mark(to, BIT, true, false);			\
	if (r == NULL)							\
		return CSS_NOMEM;					\
	__VA_ARGS__;							\
	return CSS_OK;							\
}

static bool inherit_flag(uint32_t opv)
{
	return getFlagValue(opv) == FLAG_VALUE_INHERIT ||
			getFlagValue(opv) == FLAG_VALUE_UNSET;
}

/* ---- text-underline-position -------------------------------------------- */

static css_error cascade_text_underline_position(uint32_t opv,
		css_style *style, css_select_state *state)
{
	bool set = hasFlagValue(opv) == false ||
			getFlagValue(opv) == FLAG_VALUE_INITIAL;

	UNUSED(style);

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		css_computed_rare *r = css__misc_mark(state->computed,
				MISC_TEXT_UNDERLINE_POSITION, set,
				inherit_flag(opv));

		if (r == NULL)
			return set ? CSS_NOMEM : CSS_OK;
		r->text_underline_position = hasFlagValue(opv) ? 0 :
				(uint8_t) getValue(opv);
	}
	return CSS_OK;
}

TD_POD_COPY(copy_text_underline_position, MISC_TEXT_UNDERLINE_POSITION,
		r->text_underline_position = f->text_underline_position)

TD_FUNCS(text_underline_position, MISC_TEXT_UNDERLINE_POSITION,
		cascade_text_underline_position, copy_text_underline_position,
		r->text_underline_position = 0)

uint8_t css_computed_text_underline_position(const css_computed_style *style)
{
	if (css__misc_is_inherit(style, MISC_TEXT_UNDERLINE_POSITION))
		return CSS_TEXT_UNDERLINE_POSITION_INHERIT;
	if (!css__misc_is_set(style, MISC_TEXT_UNDERLINE_POSITION))
		return CSS_TEXT_UNDERLINE_POSITION_AUTO;
	return style->rare->text_underline_position;
}

/* ---- text-emphasis-style -------------------------------------------------- */

static void emphasis_string_release(css_computed_rare *r)
{
	if (r->text_emphasis_string != NULL) {
		lwc_string_unref(r->text_emphasis_string);
		r->text_emphasis_string = NULL;
	}
}

/* Takes its own reference to \a string. */
static css_error set_text_emphasis_style(css_computed_style *s, bool set,
		bool inherit, uint8_t type, uint8_t fill, uint8_t shape,
		lwc_string *string)
{
	css_computed_rare *r;
	lwc_string *held = NULL;

	if (set && string != NULL)
		held = lwc_string_ref(string);
	if (s->rare != NULL)
		emphasis_string_release(s->rare);
	r = css__misc_mark(s, MISC_TEXT_EMPHASIS_STYLE, set, inherit);
	if (r == NULL) {
		if (held != NULL)
			lwc_string_unref(held);
		return (set || inherit) ? CSS_NOMEM : CSS_OK;
	}
	r->text_emphasis_style_type = set ? type :
			CSS_TEXT_EMPHASIS_STYLE_NONE;
	r->text_emphasis_fill = set ? fill : 0;
	r->text_emphasis_shape = set ? shape : 0;
	r->text_emphasis_string = held;
	return CSS_OK;
}

static css_error cascade_text_emphasis_style(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint8_t type = CSS_TEXT_EMPHASIS_STYLE_NONE;
	uint8_t fill = 0, shape = 0;
	lwc_string *string = NULL;
	bool set = false;

	if (hasFlagValue(opv) == false) {
		uint16_t value = getValue(opv);

		set = true;
		if (value == TEXT_EMPHASIS_STYLE_STRING) {
			css__stylesheet_string_get(style->sheet,
					*((css_code_t *) style->bytecode),
					&string);
			advance_bytecode(style, sizeof(css_code_t));
			type = CSS_TEXT_EMPHASIS_STYLE_STRING;
		} else if (value & TEXT_EMPHASIS_STYLE_KEYWORD) {
			type = CSS_TEXT_EMPHASIS_STYLE_KEYWORD;
			fill = (value >> TEXT_EMPHASIS_STYLE_FILL_SHIFT) & 1;
			shape = (value >> TEXT_EMPHASIS_STYLE_SHAPE_SHIFT) &
					TEXT_EMPHASIS_STYLE_SHAPE_MASK;
			/* "If only filled or open is specified, the shape
			 * keyword computes to circle in horizontal
			 * typographic modes" (section 3.1.1). */
			if (shape == 0)
				shape = CSS_TEXT_EMPHASIS_SHAPE_CIRCLE;
		}
	} else if (getFlagValue(opv) == FLAG_VALUE_INITIAL) {
		set = true;
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return set_text_emphasis_style(state->computed, set,
				inherit_flag(opv), type, fill, shape, string);
	}
	return CSS_OK;
}

static css_error copy_text_emphasis_style(const css_computed_style *from,
		css_computed_style *to)
{
	const css_computed_rare *f = from->rare;

	if (!css__misc_is_set(from, MISC_TEXT_EMPHASIS_STYLE))
		return set_text_emphasis_style(to, false, false, 0, 0, 0, NULL);
	return set_text_emphasis_style(to, true, false,
			f->text_emphasis_style_type, f->text_emphasis_fill,
			f->text_emphasis_shape, f->text_emphasis_string);
}

TD_FUNCS(text_emphasis_style, MISC_TEXT_EMPHASIS_STYLE,
		cascade_text_emphasis_style, copy_text_emphasis_style,
		emphasis_string_release(r);
		r->text_emphasis_style_type = CSS_TEXT_EMPHASIS_STYLE_NONE;
		r->text_emphasis_fill = 0;
		r->text_emphasis_shape = 0)

uint8_t css_computed_text_emphasis_style(const css_computed_style *style,
		uint8_t *fill, uint8_t *shape, lwc_string **string)
{
	*fill = 0;
	*shape = 0;
	*string = NULL;
	if (css__misc_is_inherit(style, MISC_TEXT_EMPHASIS_STYLE))
		return CSS_TEXT_EMPHASIS_STYLE_INHERIT;
	if (!css__misc_is_set(style, MISC_TEXT_EMPHASIS_STYLE))
		return CSS_TEXT_EMPHASIS_STYLE_NONE;
	*fill = style->rare->text_emphasis_fill;
	*shape = style->rare->text_emphasis_shape;
	*string = style->rare->text_emphasis_string;
	return style->rare->text_emphasis_style_type;
}

/* ---- text-emphasis-color -------------------------------------------------- */

static css_error cascade_text_emphasis_color(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint8_t type = CSS_TEXT_EMPHASIS_COLOR_CURRENT_COLOR;
	css_color colour = 0;
	bool set = false;

	if (hasFlagValue(opv) == false) {
		set = true;
		switch (getValue(opv)) {
		case TEXT_EMPHASIS_COLOR_TRANSPARENT:
			type = CSS_TEXT_EMPHASIS_COLOR_COLOR;
			colour = 0;
			break;
		case TEXT_EMPHASIS_COLOR_SET:
			type = CSS_TEXT_EMPHASIS_COLOR_COLOR;
			colour = *((css_color *) style->bytecode);
			advance_bytecode(style, sizeof(colour));
			break;
		default:
			break;
		}
	} else if (getFlagValue(opv) == FLAG_VALUE_INITIAL) {
		set = true;
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		css_computed_rare *r = css__misc_mark(state->computed,
				MISC_TEXT_EMPHASIS_COLOR, set,
				inherit_flag(opv));

		if (r == NULL)
			return set ? CSS_NOMEM : CSS_OK;
		r->text_emphasis_color_type = type;
		r->text_emphasis_color = colour;
	}
	return CSS_OK;
}

TD_POD_COPY(copy_text_emphasis_color, MISC_TEXT_EMPHASIS_COLOR,
		r->text_emphasis_color_type = f->text_emphasis_color_type;
		r->text_emphasis_color = f->text_emphasis_color)

TD_FUNCS(text_emphasis_color, MISC_TEXT_EMPHASIS_COLOR,
		cascade_text_emphasis_color, copy_text_emphasis_color,
		r->text_emphasis_color_type =
			CSS_TEXT_EMPHASIS_COLOR_CURRENT_COLOR;
		r->text_emphasis_color = 0)

uint8_t css_computed_text_emphasis_color(const css_computed_style *style,
		css_color *color)
{
	*color = 0;
	if (css__misc_is_inherit(style, MISC_TEXT_EMPHASIS_COLOR))
		return CSS_TEXT_EMPHASIS_COLOR_INHERIT;
	if (!css__misc_is_set(style, MISC_TEXT_EMPHASIS_COLOR))
		return CSS_TEXT_EMPHASIS_COLOR_CURRENT_COLOR;
	*color = style->rare->text_emphasis_color;
	return style->rare->text_emphasis_color_type;
}

/* ---- text-emphasis-position ----------------------------------------------- */

static css_error cascade_text_emphasis_position(uint32_t opv,
		css_style *style, css_select_state *state)
{
	bool set = hasFlagValue(opv) == false ||
			getFlagValue(opv) == FLAG_VALUE_INITIAL;

	UNUSED(style);

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		css_computed_rare *r = css__misc_mark(state->computed,
				MISC_TEXT_EMPHASIS_POSITION, set,
				inherit_flag(opv));

		if (r == NULL)
			return set ? CSS_NOMEM : CSS_OK;
		r->text_emphasis_position = hasFlagValue(opv) ? 0 :
				(uint8_t) getValue(opv);
	}
	return CSS_OK;
}

TD_POD_COPY(copy_text_emphasis_position, MISC_TEXT_EMPHASIS_POSITION,
		r->text_emphasis_position = f->text_emphasis_position)

TD_FUNCS(text_emphasis_position, MISC_TEXT_EMPHASIS_POSITION,
		cascade_text_emphasis_position, copy_text_emphasis_position,
		r->text_emphasis_position = 0)

uint8_t css_computed_text_emphasis_position(const css_computed_style *style)
{
	if (css__misc_is_inherit(style, MISC_TEXT_EMPHASIS_POSITION))
		return CSS_TEXT_EMPHASIS_POSITION_INHERIT;
	if (!css__misc_is_set(style, MISC_TEXT_EMPHASIS_POSITION))
		return CSS_TEXT_EMPHASIS_POSITION_OVER_RIGHT;
	return style->rare->text_emphasis_position;
}

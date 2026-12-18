/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 */

/*
 * touch-action (Pointer Events 3, not inherited), color-scheme (CSS Color
 * Adjust 1, inherited) and scrollbar-color (CSS Scrollbars 1, inherited),
 * in the rare block under the misc bits.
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

#define SC_FUNCS(ident, BIT, INHERITED, decode, copy_fn, initial_stmt)	\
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
	if (INHERITED) {						\
		r = css__misc_mark(state->computed, BIT, true, false);	\
		if (r == NULL)						\
			return CSS_NOMEM;				\
		initial_stmt;						\
	} else {							\
		css__misc_mark(state->computed, BIT, false, false);	\
	}								\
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
			(INHERITED && !css__misc_is_set(child, BIT)))	\
		src = parent;						\
	return css__copy_##ident(src, result);				\
}

#define SC_POD_COPY(name, BIT, ...)					\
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

/* ---- touch-action --------------------------------------------------------- */

static css_error cascade_touch_action(uint32_t opv, css_style *style,
		css_select_state *state)
{
	/* auto (0) is the initial value: not "set" */
	bool set = hasFlagValue(opv) == false && getValue(opv) != 0;

	UNUSED(style);

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		css_computed_rare *r = css__misc_mark(state->computed,
				MISC_TOUCH_ACTION, set, inherit_flag(opv));

		if (r == NULL)
			return set ? CSS_NOMEM : CSS_OK;
		r->touch_action = set ? getValue(opv) : 0;
	}
	return CSS_OK;
}

SC_POD_COPY(copy_touch_action, MISC_TOUCH_ACTION,
		r->touch_action = f->touch_action)

SC_FUNCS(touch_action, MISC_TOUCH_ACTION, false, cascade_touch_action,
		copy_touch_action, r->touch_action = 0)

uint16_t css_computed_touch_action(const css_computed_style *style)
{
	if (css__misc_is_inherit(style, MISC_TOUCH_ACTION))
		return CSS_TOUCH_ACTION_INHERIT;
	if (!css__misc_is_set(style, MISC_TOUCH_ACTION))
		return CSS_TOUCH_ACTION_AUTO;
	return style->rare->touch_action;
}

/* ---- color-scheme --------------------------------------------------------- */

/* Takes ownership of \a idents. */
static css_error set_color_scheme(css_computed_style *s, bool set,
		bool inherit, uint8_t bits, lwc_string **idents)
{
	css_computed_rare *r;

	if (s->rare != NULL) {
		css__ident_list_free(s->rare->color_scheme_idents);
		s->rare->color_scheme_idents = NULL;
	}
	r = css__misc_mark(s, MISC_COLOR_SCHEME, set, inherit);
	if (r == NULL) {
		css__ident_list_free(idents);
		return (set || inherit) ? CSS_NOMEM : CSS_OK;
	}
	r->color_scheme = set ? bits : CSS_COLOR_SCHEME_NORMAL;
	r->color_scheme_idents = set ? idents : NULL;
	if (!set)
		css__ident_list_free(idents);
	return CSS_OK;
}

static css_error cascade_color_scheme(uint32_t opv, css_style *style,
		css_select_state *state)
{
	lwc_string **idents = NULL;
	uint8_t bits = CSS_COLOR_SCHEME_NORMAL;
	bool set = false;

	if (hasFlagValue(opv) == false) {
		uint16_t value = getValue(opv);

		set = true;
		if (value & COLOR_SCHEME_SET) {
			uint32_t n = *((uint32_t *) style->bytecode);
			uint32_t i;

			advance_bytecode(style, sizeof(n));
			bits = value & (COLOR_SCHEME_LIGHT |
					COLOR_SCHEME_DARK | COLOR_SCHEME_ONLY);
			if (n > 0) {
				idents = calloc(n + 1, sizeof(*idents));
				if (idents == NULL)
					return CSS_NOMEM;
				bits |= CSS_COLOR_SCHEME_CUSTOM;
			}
			for (i = 0; i < n; i++) {
				lwc_string *name = NULL;

				css__stylesheet_string_get(style->sheet,
						*((css_code_t *) style->bytecode),
						&name);
				advance_bytecode(style, sizeof(css_code_t));
				idents[i] = lwc_string_ref(name);
			}
		}
	} else if (getFlagValue(opv) == FLAG_VALUE_INITIAL) {
		set = true;
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return set_color_scheme(state->computed, set,
				inherit_flag(opv), bits, idents);
	}
	css__ident_list_free(idents);
	return CSS_OK;
}

static css_error copy_color_scheme(const css_computed_style *from,
		css_computed_style *to)
{
	const css_computed_rare *f = from->rare;
	lwc_string **dup = NULL;

	if (!css__misc_is_set(from, MISC_COLOR_SCHEME))
		return set_color_scheme(to, false, false, 0, NULL);
	if (f->color_scheme_idents != NULL) {
		dup = css__ident_list_dup(f->color_scheme_idents);
		if (dup == NULL)
			return CSS_NOMEM;
	}
	return set_color_scheme(to, true, false, f->color_scheme, dup);
}

SC_FUNCS(color_scheme, MISC_COLOR_SCHEME, true, cascade_color_scheme,
		copy_color_scheme,
		css__ident_list_free(r->color_scheme_idents);
		r->color_scheme_idents = NULL;
		r->color_scheme = CSS_COLOR_SCHEME_NORMAL)

uint8_t css_computed_color_scheme(const css_computed_style *style,
		lwc_string ***idents)
{
	*idents = NULL;
	if (css__misc_is_inherit(style, MISC_COLOR_SCHEME))
		return CSS_COLOR_SCHEME_INHERIT;
	if (!css__misc_is_set(style, MISC_COLOR_SCHEME))
		return CSS_COLOR_SCHEME_NORMAL;
	*idents = style->rare->color_scheme_idents;
	return style->rare->color_scheme;
}

/* ---- scrollbar-color ------------------------------------------------------ */

static css_error cascade_scrollbar_color(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint8_t type = CSS_SCROLLBAR_COLOR_AUTO;
	uint8_t ctype[2] = { 0, 0 };
	css_color colour[2] = { 0, 0 };
	bool set = false;

	if (hasFlagValue(opv) == false) {
		set = true;
		if (getValue(opv) == SCROLLBAR_COLOR_SET) {
			int i;

			type = CSS_SCROLLBAR_COLOR_COLORS;
			for (i = 0; i < 2; i++) {
				uint32_t t = *((uint32_t *) style->bytecode);

				advance_bytecode(style, sizeof(t));
				colour[i] = *((css_color *) style->bytecode);
				advance_bytecode(style, sizeof(colour[i]));
				ctype[i] = t == TEXT_EMPHASIS_COLOR_SET ?
					CSS_SCROLLBAR_COLOUR_SET :
					t == TEXT_EMPHASIS_COLOR_TRANSPARENT ?
					CSS_SCROLLBAR_COLOUR_TRANSPARENT :
					CSS_SCROLLBAR_COLOUR_CURRENT_COLOR;
			}
		}
	} else if (getFlagValue(opv) == FLAG_VALUE_INITIAL) {
		set = true;
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		css_computed_rare *r = css__misc_mark(state->computed,
				MISC_SCROLLBAR_COLOR, set, inherit_flag(opv));

		if (r == NULL)
			return set ? CSS_NOMEM : CSS_OK;
		r->scrollbar_color_type = type;
		r->scrollbar_colour_type[0] = ctype[0];
		r->scrollbar_colour_type[1] = ctype[1];
		r->scrollbar_colour[0] = colour[0];
		r->scrollbar_colour[1] = colour[1];
	}
	return CSS_OK;
}

SC_POD_COPY(copy_scrollbar_color, MISC_SCROLLBAR_COLOR,
		r->scrollbar_color_type = f->scrollbar_color_type;
		r->scrollbar_colour_type[0] = f->scrollbar_colour_type[0];
		r->scrollbar_colour_type[1] = f->scrollbar_colour_type[1];
		r->scrollbar_colour[0] = f->scrollbar_colour[0];
		r->scrollbar_colour[1] = f->scrollbar_colour[1])

SC_FUNCS(scrollbar_color, MISC_SCROLLBAR_COLOR, true,
		cascade_scrollbar_color, copy_scrollbar_color,
		r->scrollbar_color_type = CSS_SCROLLBAR_COLOR_AUTO)

uint8_t css_computed_scrollbar_color(const css_computed_style *style,
		css_color *thumb, css_color *track, uint8_t types[2])
{
	*thumb = *track = 0;
	types[0] = types[1] = 0;
	if (css__misc_is_inherit(style, MISC_SCROLLBAR_COLOR))
		return CSS_SCROLLBAR_COLOR_INHERIT;
	if (!css__misc_is_set(style, MISC_SCROLLBAR_COLOR))
		return CSS_SCROLLBAR_COLOR_AUTO;
	*thumb = style->rare->scrollbar_colour[0];
	*track = style->rare->scrollbar_colour[1];
	types[0] = style->rare->scrollbar_colour_type[0];
	types[1] = style->rare->scrollbar_colour_type[1];
	return style->rare->scrollbar_color_type;
}

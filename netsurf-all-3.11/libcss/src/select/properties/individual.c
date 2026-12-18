/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 The NetSurf Browser Project.
 */

/**
 * \file
 * CSS Transforms 2, select side: translate, scale, rotate, perspective and
 * perspective-origin in the rare block, and the composition of the first
 * three onto the transform list once the cascade is complete.
 */

#include <string.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/propset.h"
#include "select/propget.h"
#include "select/rare.h"
#include "utils/utils.h"
#include "select/properties/properties.h"
#include "select/properties/helpers.h"
#include "select/properties/misc.h"

#define FUNCS(ident, BIT, decode, copy_fn)				\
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
	css__misc_mark(state->computed, BIT, false, false);		\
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
	return css__copy_##ident(css__misc_is_inherit(child, BIT) ?	\
			parent : child, result);			\
}

#define POD_COPY(name, BIT, ...)					\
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

/* ---- translate ----------------------------------------------------------- */

static css_error cascade_translate(uint32_t opv, css_style *style,
		css_select_state *state)
{
	css_fixed v[3] = { 0, 0, 0 };
	uint32_t u[3] = { UNIT_PX, UNIT_PX, UNIT_PX };
	bool set = false;
	int i;

	if (hasFlagValue(opv) == false && getValue(opv) == TRANSLATE_SET) {
		for (i = 0; i < 3; i++) {
			v[i] = *((css_fixed *) style->bytecode);
			advance_bytecode(style, sizeof(css_fixed));
			u[i] = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(uint32_t));
		}
		set = v[0] != 0 || v[1] != 0 || v[2] != 0;
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		css_computed_rare *r = css__misc_mark(state->computed,
				MISC_TRANSLATE, set,
				getFlagValue(opv) == FLAG_VALUE_INHERIT);

		if (r == NULL)
			return set ? CSS_NOMEM : CSS_OK;
		for (i = 0; i < 3; i++) {
			r->translate[i] = set ? v[i] : 0;
			r->translate_unit[i] = (uint8_t) css__to_css_unit(u[i]);
		}
	}
	return CSS_OK;
}

POD_COPY(copy_translate, MISC_TRANSLATE,
		memcpy(r->translate, f->translate, sizeof(r->translate));
		memcpy(r->translate_unit, f->translate_unit,
				sizeof(r->translate_unit)))

FUNCS(translate, MISC_TRANSLATE, cascade_translate, copy_translate)

uint8_t css_computed_translate(const css_computed_style *style,
		css_fixed *v, css_unit *units)
{
	int i;

	for (i = 0; i < 3; i++) {
		v[i] = 0;
		units[i] = CSS_UNIT_PX;
	}
	if (css__misc_is_inherit(style, MISC_TRANSLATE))
		return CSS_TRANSLATE_INHERIT;
	if (!css__misc_is_set(style, MISC_TRANSLATE))
		return CSS_TRANSLATE_NONE;
	for (i = 0; i < 3; i++) {
		v[i] = style->rare->translate[i];
		units[i] = (css_unit) style->rare->translate_unit[i];
	}
	return CSS_TRANSLATE_SET;
}

/* ---- scale --------------------------------------------------------------- */

static css_error cascade_scale(uint32_t opv, css_style *style,
		css_select_state *state)
{
	css_fixed v[3] = { F_1, F_1, F_1 };
	bool set = false;
	int i;

	if (hasFlagValue(opv) == false && getValue(opv) == SCALE_SET) {
		for (i = 0; i < 3; i++) {
			v[i] = *((css_fixed *) style->bytecode);
			advance_bytecode(style, sizeof(css_fixed));
		}
		set = v[0] != F_1 || v[1] != F_1 || v[2] != F_1;
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		css_computed_rare *r = css__misc_mark(state->computed,
				MISC_SCALE, set,
				getFlagValue(opv) == FLAG_VALUE_INHERIT);

		if (r == NULL)
			return set ? CSS_NOMEM : CSS_OK;
		for (i = 0; i < 3; i++)
			r->scale[i] = set ? v[i] : F_1;
	}
	return CSS_OK;
}

POD_COPY(copy_scale, MISC_SCALE,
		memcpy(r->scale, f->scale, sizeof(r->scale)))

FUNCS(scale, MISC_SCALE, cascade_scale, copy_scale)

uint8_t css_computed_scale(const css_computed_style *style, css_fixed *v)
{
	int i;

	for (i = 0; i < 3; i++)
		v[i] = F_1;
	if (css__misc_is_inherit(style, MISC_SCALE))
		return CSS_SCALE_INHERIT;
	if (!css__misc_is_set(style, MISC_SCALE))
		return CSS_SCALE_NONE;
	for (i = 0; i < 3; i++)
		v[i] = style->rare->scale[i];
	return CSS_SCALE_SET;
}

/* ---- rotate -------------------------------------------------------------- */

static css_error cascade_rotate(uint32_t opv, css_style *style,
		css_select_state *state)
{
	css_fixed axis[3] = { 0, 0, F_1 };
	css_fixed angle = 0;
	uint32_t unit = UNIT_DEG;
	bool set = false;
	int i;

	if (hasFlagValue(opv) == false && getValue(opv) == ROTATE_SET) {
		for (i = 0; i < 3; i++) {
			axis[i] = *((css_fixed *) style->bytecode);
			advance_bytecode(style, sizeof(css_fixed));
		}
		angle = *((css_fixed *) style->bytecode);
		advance_bytecode(style, sizeof(css_fixed));
		unit = *((uint32_t *) style->bytecode);
		advance_bytecode(style, sizeof(uint32_t));
		set = angle != 0;
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		css_computed_rare *r = css__misc_mark(state->computed,
				MISC_ROTATE, set,
				getFlagValue(opv) == FLAG_VALUE_INHERIT);

		if (r == NULL)
			return set ? CSS_NOMEM : CSS_OK;
		for (i = 0; i < 3; i++)
			r->rotate_axis[i] = set ? axis[i] : 0;
		r->rotate_angle = set ? angle : 0;
		r->rotate_unit = (uint8_t) css__to_css_unit(unit);
	}
	return CSS_OK;
}

POD_COPY(copy_rotate, MISC_ROTATE,
		memcpy(r->rotate_axis, f->rotate_axis, sizeof(r->rotate_axis));
		r->rotate_angle = f->rotate_angle;
		r->rotate_unit = f->rotate_unit)

FUNCS(rotate, MISC_ROTATE, cascade_rotate, copy_rotate)

uint8_t css_computed_rotate(const css_computed_style *style,
		css_fixed *axis, css_fixed *angle, css_unit *unit)
{
	axis[0] = 0;
	axis[1] = 0;
	axis[2] = F_1;
	*angle = 0;
	*unit = CSS_UNIT_DEG;
	if (css__misc_is_inherit(style, MISC_ROTATE))
		return CSS_ROTATE_INHERIT;
	if (!css__misc_is_set(style, MISC_ROTATE))
		return CSS_ROTATE_NONE;
	memcpy(axis, style->rare->rotate_axis, 3 * sizeof(*axis));
	*angle = style->rare->rotate_angle;
	*unit = (css_unit) style->rare->rotate_unit;
	return CSS_ROTATE_SET;
}

/* ---- perspective --------------------------------------------------------- */

static css_error cascade_perspective(uint32_t opv, css_style *style,
		css_select_state *state)
{
	css_fixed length = 0;
	uint32_t unit = UNIT_PX;
	bool set = false;

	if (hasFlagValue(opv) == false && getValue(opv) == PERSPECTIVE_SET) {
		length = *((css_fixed *) style->bytecode);
		advance_bytecode(style, sizeof(length));
		unit = *((uint32_t *) style->bytecode);
		advance_bytecode(style, sizeof(unit));
		set = true;
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		css_computed_rare *r = css__misc_mark(state->computed,
				MISC_PERSPECTIVE, set,
				getFlagValue(opv) == FLAG_VALUE_INHERIT);

		if (r == NULL)
			return set ? CSS_NOMEM : CSS_OK;
		r->perspective = set ? length : 0;
		r->perspective_unit = (uint8_t) css__to_css_unit(unit);
	}
	return CSS_OK;
}

POD_COPY(copy_perspective, MISC_PERSPECTIVE,
		r->perspective = f->perspective;
		r->perspective_unit = f->perspective_unit)

FUNCS(perspective, MISC_PERSPECTIVE, cascade_perspective, copy_perspective)

uint8_t css_computed_perspective(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	*length = 0;
	*unit = CSS_UNIT_PX;
	if (css__misc_is_inherit(style, MISC_PERSPECTIVE))
		return CSS_PERSPECTIVE_INHERIT;
	if (!css__misc_is_set(style, MISC_PERSPECTIVE))
		return CSS_PERSPECTIVE_NONE;
	*length = style->rare->perspective;
	*unit = (css_unit) style->rare->perspective_unit;
	return CSS_PERSPECTIVE_SET;
}

/* ---- perspective-origin -------------------------------------------------- */

static css_error cascade_perspective_origin(uint32_t opv, css_style *style,
		css_select_state *state)
{
	css_fixed h = INTTOFIX(50), v = INTTOFIX(50);
	uint32_t hu = UNIT_PCT, vu = UNIT_PCT;
	bool set = false;

	if (hasFlagValue(opv) == false) {
		switch (getValue(opv) & 0xf0) {
		case BACKGROUND_POSITION_HORZ_SET:
			h = *((css_fixed *) style->bytecode);
			advance_bytecode(style, sizeof(h));
			hu = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(hu));
			break;
		case BACKGROUND_POSITION_HORZ_CENTER:
			h = INTTOFIX(50); hu = UNIT_PCT; break;
		case BACKGROUND_POSITION_HORZ_RIGHT:
			h = INTTOFIX(100); hu = UNIT_PCT; break;
		case BACKGROUND_POSITION_HORZ_LEFT:
			h = INTTOFIX(0); hu = UNIT_PCT; break;
		}
		switch (getValue(opv) & 0x0f) {
		case BACKGROUND_POSITION_VERT_SET:
			v = *((css_fixed *) style->bytecode);
			advance_bytecode(style, sizeof(v));
			vu = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(vu));
			break;
		case BACKGROUND_POSITION_VERT_CENTER:
			v = INTTOFIX(50); vu = UNIT_PCT; break;
		case BACKGROUND_POSITION_VERT_BOTTOM:
			v = INTTOFIX(100); vu = UNIT_PCT; break;
		case BACKGROUND_POSITION_VERT_TOP:
			v = INTTOFIX(0); vu = UNIT_PCT; break;
		}
		set = !(h == INTTOFIX(50) && hu == UNIT_PCT &&
				v == INTTOFIX(50) && vu == UNIT_PCT);
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		css_computed_rare *r = css__misc_mark(state->computed,
				MISC_PERSPECTIVE_ORIGIN, set,
				getFlagValue(opv) == FLAG_VALUE_INHERIT);

		if (r == NULL)
			return set ? CSS_NOMEM : CSS_OK;
		r->perspective_origin[0] = set ? h : INTTOFIX(50);
		r->perspective_origin[1] = set ? v : INTTOFIX(50);
		r->perspective_origin_unit[0] = (uint8_t) css__to_css_unit(hu);
		r->perspective_origin_unit[1] = (uint8_t) css__to_css_unit(vu);
	}
	return CSS_OK;
}

POD_COPY(copy_perspective_origin, MISC_PERSPECTIVE_ORIGIN,
		memcpy(r->perspective_origin, f->perspective_origin,
				sizeof(r->perspective_origin));
		memcpy(r->perspective_origin_unit, f->perspective_origin_unit,
				sizeof(r->perspective_origin_unit)))

FUNCS(perspective_origin, MISC_PERSPECTIVE_ORIGIN, cascade_perspective_origin,
		copy_perspective_origin)

uint8_t css_computed_perspective_origin(const css_computed_style *style,
		css_fixed *hlength, css_unit *hunit,
		css_fixed *vlength, css_unit *vunit)
{
	*hlength = INTTOFIX(50);
	*vlength = INTTOFIX(50);
	*hunit = CSS_UNIT_PCT;
	*vunit = CSS_UNIT_PCT;
	if (css__misc_is_inherit(style, MISC_PERSPECTIVE_ORIGIN))
		return CSS_PERSPECTIVE_ORIGIN_INHERIT;
	if (css__misc_is_set(style, MISC_PERSPECTIVE_ORIGIN)) {
		*hlength = style->rare->perspective_origin[0];
		*vlength = style->rare->perspective_origin[1];
		*hunit = (css_unit) style->rare->perspective_origin_unit[0];
		*vunit = (css_unit) style->rare->perspective_origin_unit[1];
	}
	return CSS_PERSPECTIVE_ORIGIN_SET;
}

/* ---- composition onto the transform list --------------------------------- */

/*
 * CSS Transforms 2 section 6: the transformation matrix is the product of
 * translate, rotate, scale and the transform list, in that order. A style
 * that sets any of the three gets a transform list with the matching
 * functions prepended, so that every consumer of css_computed_transform()
 * -- layout, redraw, getComputedStyle -- sees the whole thing without
 * knowing the individual properties exist.
 */
static css_error compose_one(css_computed_style *s)
{
	const css_computed_rare *r = s->rare;
	const css_computed_transform_item *old = NULL;
	css_computed_transform_item *list;
	uint32_t n_old = 0, n_new = 0, i;
	bool has_translate, has_rotate, has_scale;

	if (r == NULL)
		return CSS_OK;
	has_translate = (r->misc_set & MISC_TRANSLATE) != 0;
	has_rotate = (r->misc_set & MISC_ROTATE) != 0;
	has_scale = (r->misc_set & MISC_SCALE) != 0;
	if (!has_translate && !has_rotate && !has_scale)
		return CSS_OK;

	if (css_computed_transform(s, &old) == CSS_TRANSFORM_SET &&
			old != NULL) {
		while (old[n_old].type != CSS_TRANSFORM_FN_END)
			n_old++;
	}

	list = calloc(n_old + 4, sizeof(*list));
	if (list == NULL)
		return CSS_NOMEM;

	if (has_translate) {
		list[n_new].type = CSS_TRANSFORM_FN_TRANSLATE;
		list[n_new].n_args = 2;
		list[n_new].args[0] = r->translate[0];
		list[n_new].args[1] = r->translate[1];
		list[n_new].units[0] = r->translate_unit[0];
		list[n_new].units[1] = r->translate_unit[1];
		n_new++;
	}
	if (has_rotate) {
		/* A rotation about the z axis is the 2D rotate(); one about
		 * x or y is the tilt the renderer already folds; any other
		 * axis has no 2D reading and is left out. */
		css_fixed x = r->rotate_axis[0], y = r->rotate_axis[1],
				z = r->rotate_axis[2];
		uint8_t type = 0;

		if (x == 0 && y == 0 && z != 0)
			type = CSS_TRANSFORM_FN_ROTATE;
		else if (x != 0 && y == 0 && z == 0)
			type = CSS_TRANSFORM_FN_ROTATE_X;
		else if (x == 0 && y != 0 && z == 0)
			type = CSS_TRANSFORM_FN_ROTATE_Y;
		if (type != 0) {
			css_fixed angle = r->rotate_angle;

			/* the axis sign turns the angle round */
			if ((type == CSS_TRANSFORM_FN_ROTATE && z < 0) ||
					(type == CSS_TRANSFORM_FN_ROTATE_X &&
						x < 0) ||
					(type == CSS_TRANSFORM_FN_ROTATE_Y &&
						y < 0))
				angle = -angle;
			list[n_new].type = type;
			list[n_new].n_args = 1;
			list[n_new].args[0] = angle;
			list[n_new].units[0] = r->rotate_unit;
			n_new++;
		}
	}
	if (has_scale) {
		list[n_new].type = CSS_TRANSFORM_FN_SCALE;
		list[n_new].n_args = 2;
		list[n_new].args[0] = r->scale[0];
		list[n_new].args[1] = r->scale[1];
		list[n_new].units[0] = CSS_UNIT_PX;
		list[n_new].units[1] = CSS_UNIT_PX;
		n_new++;
	}
	for (i = 0; i < n_old; i++)
		list[n_new + i] = old[i];
	list[n_new + n_old].type = CSS_TRANSFORM_FN_END;

	if (n_new == 0) {
		free(list);
		return CSS_OK;
	}
	/* set_transform() takes ownership and frees the old list. */
	return set_transform(s, CSS_TRANSFORM_SET, list);
}

/* exported interface documented in select/properties/misc.h */
css_error css__select_compose_transform(css_select_state *state)
{
	uint32_t i;

	for (i = 0; i < CSS_PSEUDO_ELEMENT_COUNT; i++) {
		css_computed_style *s = state->results->styles[i];
		css_error error;

		if (s == NULL)
			continue;
		error = compose_one(s);
		if (error != CSS_OK)
			return error;
	}
	return CSS_OK;
}

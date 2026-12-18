/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 The NetSurf Browser Project.
 */

/**
 * \file
 * Select side of parse/properties/ui.c: text-overflow, outline-offset,
 * caret-color, will-change, contain, content-visibility, tab-size,
 * image-orientation, plus font-style's oblique angle and counter-set's
 * storage. All live in the rare block, which a style without any of them
 * never allocates.
 *
 * `misc_set` carries a bit per property that has a value of its own on the
 * element. For a non-inherited property that means "not the initial value"
 * (the initial value needs no storage); for an inherited one it means "the
 * element decided", initial included, so that an explicit `tab-size: initial`
 * is not overridden by the parent's during composition. `misc_inherit` marks
 * an explicit `inherit` still awaiting the parent.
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

/* ---- the shared machinery ------------------------------------------------- */

/* exported interface documented in select/properties/misc.h */
bool css__misc_is_set(const css_computed_style *s, uint32_t bit)
{
	return s->rare != NULL && (s->rare->misc_set & bit) != 0;
}

/* exported interface documented in select/properties/misc.h */
bool css__misc_is_inherit(const css_computed_style *s, uint32_t bit)
{
	return s->rare != NULL && (s->rare->misc_inherit & bit) != 0;
}

/* exported interface documented in select/properties/misc.h */
css_computed_rare *css__misc_mark(css_computed_style *s, uint32_t bit,
		bool set, bool inherit)
{
	css_computed_rare *r;

	/* Nothing set and nothing to inherit on a style without a block is
	 * the state it is already in. */
	if (s->rare == NULL && !set && !inherit)
		return NULL;
	r = css__rare_alloc(s);
	if (r == NULL)
		return NULL;
	if (set)
		r->misc_set |= bit;
	else
		r->misc_set &= ~bit;
	if (inherit)
		r->misc_inherit |= bit;
	else
		r->misc_inherit &= ~bit;
	return r;
}

/* The five-function boilerplate every property here shares: the cascade
 * decodes and sets, the hint does nothing (no presentational hints reach
 * these), initial clears, copy moves one property between styles, and
 * compose picks the parent for an inherit (or, for an inherited property,
 * for a child that said nothing). */
#define MISC_FUNCS(ident, BIT, INHERITED, decode, copy_fn, initial_stmt)\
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
	/* Reached for an explicit `initial`, for the root, and for every	\
	 * non-inherited property left unset. An inherited one must record	\
	 * the decision, or composition would hand it the parent's value. */	\
	if (INHERITED) {						\
		css_computed_rare *r = css__misc_mark(state->computed, BIT,	\
				true, false);					\
		if (r == NULL)						\
			return CSS_NOMEM;					\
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

/* A copy for a property whose whole state is POD in the rare block: the
 * fields named are moved and the bit follows. */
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

/* ---- text-overflow ------------------------------------------------------- */

static void text_overflow_release(css_computed_rare *r)
{
	int i;

	for (i = 0; i < 2; i++) {
		if (r->text_overflow_string[i] != NULL) {
			lwc_string_unref(r->text_overflow_string[i]);
			r->text_overflow_string[i] = NULL;
		}
	}
}

static css_error set_text_overflow(css_computed_style *s, bool set,
		bool inherit, const uint8_t *ends, lwc_string *const *strings,
		const css_fixed *lengths, const uint8_t *units)
{
	css_computed_rare *r;
	lwc_string *held[2] = { NULL, NULL };
	int i;

	/* Take the new references before dropping the old ones: the caller
	 * may be handing back this very style's strings. */
	for (i = 0; i < 2; i++) {
		if (set && strings[i] != NULL)
			held[i] = lwc_string_ref(strings[i]);
	}
	if (s->rare != NULL)
		text_overflow_release(s->rare);
	r = css__misc_mark(s, MISC_TEXT_OVERFLOW, set, inherit);
	if (r == NULL) {
		for (i = 0; i < 2; i++) {
			if (held[i] != NULL)
				lwc_string_unref(held[i]);
		}
		return (set || inherit) ? CSS_NOMEM : CSS_OK;
	}
	for (i = 0; i < 2; i++) {
		r->text_overflow_end[i] = set ? ends[i] : 0;
		r->text_overflow_string[i] = held[i];
		r->text_overflow_length[i] = set ? lengths[i] : 0;
		r->text_overflow_unit[i] = set ? units[i] : CSS_UNIT_PX;
	}
	return CSS_OK;
}

static css_error cascade_text_overflow(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint8_t ends[2] = { 0, 0 };
	lwc_string *strings[2] = { NULL, NULL };
	css_fixed lengths[2] = { 0, 0 };
	uint8_t units[2] = { CSS_UNIT_PX, CSS_UNIT_PX };
	bool set = false;
	int i;

	if (hasFlagValue(opv) == false) {
		uint16_t v = getValue(opv);

		ends[0] = v & TEXT_OVERFLOW_END_MASK;
		ends[1] = (v >> TEXT_OVERFLOW_END_SHIFT) & TEXT_OVERFLOW_END_MASK;
		for (i = 0; i < 2; i++) {
			if (ends[i] == TEXT_OVERFLOW_STRING) {
				css__stylesheet_string_get(style->sheet,
						*((css_code_t *) style->bytecode),
						&strings[i]);
				advance_bytecode(style, sizeof(css_code_t));
			} else if (ends[i] == TEXT_OVERFLOW_FADE_LENGTH) {
				lengths[i] = *((css_fixed *) style->bytecode);
				advance_bytecode(style, sizeof(css_fixed));
				units[i] = (uint8_t) css__to_css_unit(
						*((uint32_t *) style->bytecode));
				advance_bytecode(style, sizeof(uint32_t));
			}
		}
		/* `clip clip` is the initial value */
		set = ends[0] != TEXT_OVERFLOW_CLIP || ends[1] != TEXT_OVERFLOW_CLIP;
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return set_text_overflow(state->computed, set,
				getFlagValue(opv) == FLAG_VALUE_INHERIT,
				ends, strings, lengths, units);
	}
	return CSS_OK;
}

static css_error copy_text_overflow(const css_computed_style *from,
		css_computed_style *to)
{
	const css_computed_rare *f = from->rare;

	if (!css__misc_is_set(from, MISC_TEXT_OVERFLOW))
		return set_text_overflow(to, false, false, NULL, NULL, NULL,
				NULL);
	return set_text_overflow(to, true, false, f->text_overflow_end,
			f->text_overflow_string, f->text_overflow_length,
			f->text_overflow_unit);
}

MISC_FUNCS(text_overflow, MISC_TEXT_OVERFLOW, false, cascade_text_overflow,
		copy_text_overflow, (void) r)

uint8_t css_computed_text_overflow(const css_computed_style *style,
		uint8_t *start, uint8_t *end, lwc_string **strings,
		css_fixed *lengths, css_unit *units)
{
	const css_computed_rare *r = style->rare;
	int i;

	*start = CSS_TEXT_OVERFLOW_END_CLIP;
	*end = CSS_TEXT_OVERFLOW_END_CLIP;
	for (i = 0; i < 2; i++) {
		if (strings != NULL) strings[i] = NULL;
		if (lengths != NULL) lengths[i] = 0;
		if (units != NULL) units[i] = CSS_UNIT_PX;
	}
	if (css__misc_is_inherit(style, MISC_TEXT_OVERFLOW))
		return CSS_TEXT_OVERFLOW_INHERIT;
	if (!css__misc_is_set(style, MISC_TEXT_OVERFLOW))
		return CSS_TEXT_OVERFLOW_SET;
	*start = r->text_overflow_end[0];
	*end = r->text_overflow_end[1];
	for (i = 0; i < 2; i++) {
		if (strings != NULL) strings[i] = r->text_overflow_string[i];
		if (lengths != NULL) lengths[i] = r->text_overflow_length[i];
		if (units != NULL) units[i] = r->text_overflow_unit[i];
	}
	return CSS_TEXT_OVERFLOW_SET;
}

/* ---- outline-offset ------------------------------------------------------ */

static css_error cascade_outline_offset(uint32_t opv, css_style *style,
		css_select_state *state)
{
	css_fixed length = 0;
	uint32_t unit = UNIT_PX;
	bool set = false;

	if (hasFlagValue(opv) == false) {
		length = *((css_fixed *) style->bytecode);
		advance_bytecode(style, sizeof(length));
		unit = *((uint32_t *) style->bytecode);
		advance_bytecode(style, sizeof(unit));
		set = length != 0;
	}
	unit = css__to_css_unit(unit);

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		css_computed_rare *r = css__misc_mark(state->computed,
				MISC_OUTLINE_OFFSET, set,
				getFlagValue(opv) == FLAG_VALUE_INHERIT);

		if (r == NULL)
			return set ? CSS_NOMEM : CSS_OK;
		r->outline_offset = set ? length : 0;
		r->outline_offset_unit = (uint8_t) unit;
	}
	return CSS_OK;
}

POD_COPY(copy_outline_offset, MISC_OUTLINE_OFFSET,
		r->outline_offset = f->outline_offset;
		r->outline_offset_unit = f->outline_offset_unit)

MISC_FUNCS(outline_offset, MISC_OUTLINE_OFFSET, false, cascade_outline_offset,
		copy_outline_offset, (void) r)

uint8_t css_computed_outline_offset(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	*length = 0;
	*unit = CSS_UNIT_PX;
	if (css__misc_is_inherit(style, MISC_OUTLINE_OFFSET))
		return CSS_OUTLINE_OFFSET_INHERIT;
	if (css__misc_is_set(style, MISC_OUTLINE_OFFSET)) {
		*length = style->rare->outline_offset;
		*unit = (css_unit) style->rare->outline_offset_unit;
	}
	return CSS_OUTLINE_OFFSET_SET;
}

/* ---- caret-color (inherited) --------------------------------------------- */

static css_error cascade_caret_color(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint8_t type = CSS_CARET_COLOR_AUTO;
	css_color colour = 0;
	bool set = false;

	if (hasFlagValue(opv) == false) {
		set = true;
		switch (getValue(opv)) {
		case CARET_COLOR_AUTO:
			type = CSS_CARET_COLOR_AUTO;
			break;
		case CARET_COLOR_TRANSPARENT:
			type = CSS_CARET_COLOR_COLOR;
			colour = 0;
			break;
		case CARET_COLOR_CURRENT_COLOR:
			type = CSS_CARET_COLOR_CURRENT_COLOR;
			break;
		case CARET_COLOR_SET:
			type = CSS_CARET_COLOR_COLOR;
			colour = *((css_color *) style->bytecode);
			advance_bytecode(style, sizeof(colour));
			break;
		}
	} else if (getFlagValue(opv) == FLAG_VALUE_INITIAL) {
		set = true;	/* an explicit initial does not inherit */
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		css_computed_rare *r = css__misc_mark(state->computed,
				MISC_CARET_COLOR, set,
				getFlagValue(opv) == FLAG_VALUE_INHERIT ||
				getFlagValue(opv) == FLAG_VALUE_UNSET);

		if (r == NULL)
			return set ? CSS_NOMEM : CSS_OK;
		r->caret_color_type = type;
		r->caret_color = colour;
	}
	return CSS_OK;
}

POD_COPY(copy_caret_color, MISC_CARET_COLOR,
		r->caret_color_type = f->caret_color_type;
		r->caret_color = f->caret_color)

MISC_FUNCS(caret_color, MISC_CARET_COLOR, true, cascade_caret_color,
		copy_caret_color, r->caret_color_type = CSS_CARET_COLOR_AUTO;
		r->caret_color = 0)

uint8_t css_computed_caret_color(const css_computed_style *style,
		css_color *color)
{
	*color = 0;
	if (css__misc_is_inherit(style, MISC_CARET_COLOR))
		return CSS_CARET_COLOR_INHERIT;
	if (!css__misc_is_set(style, MISC_CARET_COLOR))
		return CSS_CARET_COLOR_AUTO;
	*color = style->rare->caret_color;
	return style->rare->caret_color_type;
}

/* ---- will-change --------------------------------------------------------- */

void css__ident_list_free(lwc_string **list)
{
	size_t i;

	if (list == NULL)
		return;
	for (i = 0; list[i] != NULL; i++)
		lwc_string_unref(list[i]);
	free(list);
}

lwc_string **css__ident_list_dup(lwc_string *const *list)
{
	size_t n = 0, i;
	lwc_string **copy;

	if (list == NULL)
		return NULL;
	while (list[n] != NULL)
		n++;
	copy = malloc((n + 1) * sizeof(*copy));
	if (copy == NULL)
		return NULL;
	for (i = 0; i < n; i++)
		copy[i] = lwc_string_ref(list[i]);
	copy[n] = NULL;
	return copy;
}

bool css__ident_list_equal(lwc_string *const *a, lwc_string *const *b)
{
	size_t i;

	if (a == b)
		return true;
	if (a == NULL || b == NULL)
		return false;
	for (i = 0; a[i] != NULL && b[i] != NULL; i++) {
		if (a[i] != b[i])
			return false;
	}
	return a[i] == NULL && b[i] == NULL;
}

/* Takes ownership of \a list. */
static css_error set_will_change(css_computed_style *s, bool set,
		bool inherit, uint8_t type, lwc_string **list)
{
	css_computed_rare *r;

	if (s->rare != NULL) {
		css__ident_list_free(s->rare->will_change);
		s->rare->will_change = NULL;
	}
	r = css__misc_mark(s, MISC_WILL_CHANGE, set, inherit);
	if (r == NULL) {
		css__ident_list_free(list);
		return (set || inherit) ? CSS_NOMEM : CSS_OK;
	}
	r->will_change_type = set ? type : CSS_WILL_CHANGE_AUTO;
	r->will_change = set ? list : NULL;
	if (!set)
		css__ident_list_free(list);
	return CSS_OK;
}

static css_error cascade_will_change(uint32_t opv, css_style *style,
		css_select_state *state)
{
	lwc_string **list = NULL;
	uint32_t n_list = 0;
	bool set = false;

	if (hasFlagValue(opv) == false && getValue(opv) == WILL_CHANGE_SET) {
		uint32_t n = *((uint32_t *) style->bytecode);
		uint32_t i;

		advance_bytecode(style, sizeof(n));
		list = calloc(n + 1, sizeof(*list));
		if (list == NULL)
			return CSS_NOMEM;
		for (i = 0; i < n; i++) {
			uint32_t kind = *((uint32_t *) style->bytecode);
			uint32_t snumber;

			advance_bytecode(style, sizeof(kind));
			snumber = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(snumber));
			if (kind == WILL_CHANGE_ITEM_IDENT) {
				lwc_string *name = NULL;

				css__stylesheet_string_get(style->sheet,
						snumber, &name);
				list[n_list++] = lwc_string_ref(name);
			} else {
				/* scroll-position / contents: kept as their
				 * keyword, which the sheet interned too. */
				lwc_string *kw = NULL;
				const char *text = kind ==
					WILL_CHANGE_ITEM_CONTENTS ?
						"contents" : "scroll-position";

				if (lwc_intern_string(text, strlen(text),
						&kw) == lwc_error_ok)
					list[n_list++] = kw;
			}
		}
		set = true;
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return set_will_change(state->computed, set,
				getFlagValue(opv) == FLAG_VALUE_INHERIT,
				set ? CSS_WILL_CHANGE_SET : CSS_WILL_CHANGE_AUTO,
				list);
	}
	css__ident_list_free(list);
	return CSS_OK;
}

static css_error copy_will_change(const css_computed_style *from,
		css_computed_style *to)
{
	lwc_string **copy;

	if (!css__misc_is_set(from, MISC_WILL_CHANGE))
		return set_will_change(to, false, false, CSS_WILL_CHANGE_AUTO,
				NULL);
	copy = css__ident_list_dup(from->rare->will_change);
	if (copy == NULL && from->rare->will_change != NULL)
		return CSS_NOMEM;
	return set_will_change(to, true, false, from->rare->will_change_type,
			copy);
}

MISC_FUNCS(will_change, MISC_WILL_CHANGE, false, cascade_will_change,
		copy_will_change, (void) r)

uint8_t css_computed_will_change(const css_computed_style *style,
		lwc_string ***idents)
{
	*idents = NULL;
	if (css__misc_is_inherit(style, MISC_WILL_CHANGE))
		return CSS_WILL_CHANGE_INHERIT;
	if (!css__misc_is_set(style, MISC_WILL_CHANGE))
		return CSS_WILL_CHANGE_AUTO;
	*idents = style->rare->will_change;
	return CSS_WILL_CHANGE_SET;
}

/* ---- contain ------------------------------------------------------------- */

static css_error cascade_contain(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint8_t bits = CSS_CONTAIN_NONE;

	UNUSED(style);
	if (hasFlagValue(opv) == false)
		bits = (uint8_t) getValue(opv);

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		bool set = bits != CSS_CONTAIN_NONE;
		css_computed_rare *r = css__misc_mark(state->computed,
				MISC_CONTAIN, set,
				getFlagValue(opv) == FLAG_VALUE_INHERIT);

		if (r == NULL)
			return set ? CSS_NOMEM : CSS_OK;
		r->contain = set ? bits : CSS_CONTAIN_NONE;
	}
	return CSS_OK;
}

POD_COPY(copy_contain, MISC_CONTAIN, r->contain = f->contain)

MISC_FUNCS(contain, MISC_CONTAIN, false, cascade_contain, copy_contain,
		(void) r)

uint8_t css_computed_contain(const css_computed_style *style)
{
	if (css__misc_is_inherit(style, MISC_CONTAIN))
		return CSS_CONTAIN_INHERIT;
	if (!css__misc_is_set(style, MISC_CONTAIN))
		return CSS_CONTAIN_NONE;
	return style->rare->contain;
}

/* ---- content-visibility -------------------------------------------------- */

static css_error cascade_content_visibility(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint8_t value = CSS_CONTENT_VISIBILITY_VISIBLE;

	UNUSED(style);
	if (hasFlagValue(opv) == false) {
		switch (getValue(opv)) {
		case CONTENT_VISIBILITY_AUTO:
			value = CSS_CONTENT_VISIBILITY_AUTO;
			break;
		case CONTENT_VISIBILITY_HIDDEN:
			value = CSS_CONTENT_VISIBILITY_HIDDEN;
			break;
		default:
			break;
		}
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		bool set = value != CSS_CONTENT_VISIBILITY_VISIBLE;
		css_computed_rare *r = css__misc_mark(state->computed,
				MISC_CONTENT_VISIBILITY, set,
				getFlagValue(opv) == FLAG_VALUE_INHERIT);

		if (r == NULL)
			return set ? CSS_NOMEM : CSS_OK;
		r->content_visibility = set ? value :
				CSS_CONTENT_VISIBILITY_VISIBLE;
	}
	return CSS_OK;
}

POD_COPY(copy_content_visibility, MISC_CONTENT_VISIBILITY,
		r->content_visibility = f->content_visibility)

MISC_FUNCS(content_visibility, MISC_CONTENT_VISIBILITY, false,
		cascade_content_visibility, copy_content_visibility, (void) r)

uint8_t css_computed_content_visibility(const css_computed_style *style)
{
	if (css__misc_is_inherit(style, MISC_CONTENT_VISIBILITY))
		return CSS_CONTENT_VISIBILITY_INHERIT;
	if (!css__misc_is_set(style, MISC_CONTENT_VISIBILITY))
		return CSS_CONTENT_VISIBILITY_VISIBLE;
	return style->rare->content_visibility;
}

/* ---- tab-size (inherited) ------------------------------------------------ */

static css_error cascade_tab_size(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint8_t type = CSS_TAB_SIZE_NUMBER;
	css_fixed value = INTTOFIX(8);
	uint32_t unit = UNIT_PX;
	bool set = false;

	if (hasFlagValue(opv) == false) {
		set = true;
		if (getValue(opv) == TAB_SIZE_NUMBER) {
			value = *((css_fixed *) style->bytecode);
			advance_bytecode(style, sizeof(value));
		} else {
			type = CSS_TAB_SIZE_LENGTH;
			value = *((css_fixed *) style->bytecode);
			advance_bytecode(style, sizeof(value));
			unit = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(unit));
		}
	} else if (getFlagValue(opv) == FLAG_VALUE_INITIAL) {
		set = true;
	}
	unit = css__to_css_unit(unit);

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		css_computed_rare *r = css__misc_mark(state->computed,
				MISC_TAB_SIZE, set,
				getFlagValue(opv) == FLAG_VALUE_INHERIT ||
				getFlagValue(opv) == FLAG_VALUE_UNSET);

		if (r == NULL)
			return set ? CSS_NOMEM : CSS_OK;
		r->tab_size_type = type;
		r->tab_size = value;
		r->tab_size_unit = (uint8_t) unit;
	}
	return CSS_OK;
}

POD_COPY(copy_tab_size, MISC_TAB_SIZE,
		r->tab_size_type = f->tab_size_type;
		r->tab_size = f->tab_size;
		r->tab_size_unit = f->tab_size_unit)

MISC_FUNCS(tab_size, MISC_TAB_SIZE, true, cascade_tab_size, copy_tab_size,
		r->tab_size_type = CSS_TAB_SIZE_NUMBER; r->tab_size = INTTOFIX(8);
		r->tab_size_unit = CSS_UNIT_PX)

uint8_t css_computed_tab_size(const css_computed_style *style,
		css_fixed *value, css_unit *unit)
{
	*value = INTTOFIX(8);
	*unit = CSS_UNIT_PX;
	if (css__misc_is_inherit(style, MISC_TAB_SIZE))
		return CSS_TAB_SIZE_INHERIT;
	if (!css__misc_is_set(style, MISC_TAB_SIZE))
		return CSS_TAB_SIZE_NUMBER;
	*value = style->rare->tab_size;
	*unit = (css_unit) style->rare->tab_size_unit;
	return style->rare->tab_size_type;
}

/* ---- image-orientation (inherited) --------------------------------------- */

static css_error cascade_image_orientation(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint8_t type = CSS_IMAGE_ORIENTATION_FROM_IMAGE;
	css_fixed angle = 0;
	uint32_t unit = UNIT_DEG;
	bool set = false;

	if (hasFlagValue(opv) == false) {
		set = true;
		switch (getValue(opv)) {
		case IMAGE_ORIENTATION_NONE:
			type = CSS_IMAGE_ORIENTATION_NONE;
			break;
		case IMAGE_ORIENTATION_ANGLE:
		case IMAGE_ORIENTATION_ANGLE_FLIP:
			type = getValue(opv) == IMAGE_ORIENTATION_ANGLE ?
					CSS_IMAGE_ORIENTATION_ANGLE :
					CSS_IMAGE_ORIENTATION_ANGLE_FLIP;
			angle = *((css_fixed *) style->bytecode);
			advance_bytecode(style, sizeof(angle));
			unit = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(unit));
			break;
		default:
			break;
		}
	} else if (getFlagValue(opv) == FLAG_VALUE_INITIAL) {
		set = true;
	}
	unit = css__to_css_unit(unit);

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		css_computed_rare *r = css__misc_mark(state->computed,
				MISC_IMAGE_ORIENTATION, set,
				getFlagValue(opv) == FLAG_VALUE_INHERIT ||
				getFlagValue(opv) == FLAG_VALUE_UNSET);

		if (r == NULL)
			return set ? CSS_NOMEM : CSS_OK;
		r->image_orientation_type = type;
		r->image_orientation = angle;
		r->image_orientation_unit = (uint8_t) unit;
	}
	return CSS_OK;
}

POD_COPY(copy_image_orientation, MISC_IMAGE_ORIENTATION,
		r->image_orientation_type = f->image_orientation_type;
		r->image_orientation = f->image_orientation;
		r->image_orientation_unit = f->image_orientation_unit)

MISC_FUNCS(image_orientation, MISC_IMAGE_ORIENTATION, true,
		cascade_image_orientation, copy_image_orientation,
		r->image_orientation_type = CSS_IMAGE_ORIENTATION_FROM_IMAGE;
		r->image_orientation = 0; r->image_orientation_unit = CSS_UNIT_DEG)

uint8_t css_computed_image_orientation(const css_computed_style *style,
		css_fixed *angle, css_unit *unit)
{
	*angle = 0;
	*unit = CSS_UNIT_DEG;
	if (css__misc_is_inherit(style, MISC_IMAGE_ORIENTATION))
		return CSS_IMAGE_ORIENTATION_INHERIT;
	if (!css__misc_is_set(style, MISC_IMAGE_ORIENTATION))
		return CSS_IMAGE_ORIENTATION_FROM_IMAGE;
	*angle = style->rare->image_orientation;
	*unit = (css_unit) style->rare->image_orientation_unit;
	return style->rare->image_orientation_type;
}

/* ---- font-style's oblique angle ------------------------------------------ */

/* exported interface documented in select/properties/misc.h */
css_error css__set_font_style_angle(css_computed_style *style,
		css_fixed degrees)
{
	css_computed_rare *r = css__misc_mark(style, MISC_FONT_STYLE_ANGLE,
			degrees != 0, false);

	if (r == NULL)
		return degrees != 0 ? CSS_NOMEM : CSS_OK;
	r->font_style_angle = degrees;
	return CSS_OK;
}

css_fixed css_computed_font_style_angle(const css_computed_style *style)
{
	if (!css__misc_is_set(style, MISC_FONT_STYLE_ANGLE))
		return 0;
	return style->rare->font_style_angle;
}

/* ---- equality and release of the pointer members ------------------------- */

static bool counters_equal(const css_computed_counter *a,
		const css_computed_counter *b)
{
	if (a == b)
		return true;
	if (a == NULL || b == NULL)
		return false;
	for (; a->name != NULL && b->name != NULL; a++, b++) {
		if (a->name != b->name || a->value != b->value)
			return false;
	}
	return a->name == NULL && b->name == NULL;
}

/* exported interface documented in select/rare.h */
bool css__misc_equal(const css_computed_rare *a, const css_computed_rare *b)
{
	static const css_computed_rare initial;

	if (a == NULL) a = &initial;
	if (b == NULL) b = &initial;
	return a->text_overflow_string[0] == b->text_overflow_string[0] &&
			a->text_overflow_string[1] == b->text_overflow_string[1] &&
			css__ident_list_equal(a->will_change, b->will_change) &&
			counters_equal(a->counter_set, b->counter_set) &&
			a->text_emphasis_string == b->text_emphasis_string &&
			css__ident_list_equal(a->color_scheme_idents,
					b->color_scheme_idents);
}

/* exported interface documented in select/rare.h */
void css__misc_destroy(css_computed_rare *r)
{
	css_computed_counter *c;

	text_overflow_release(r);
	css__ident_list_free(r->will_change);
	r->will_change = NULL;
	css__ident_list_free(r->color_scheme_idents);
	r->color_scheme_idents = NULL;
	if (r->text_emphasis_string != NULL) {
		lwc_string_unref(r->text_emphasis_string);
		r->text_emphasis_string = NULL;
	}
	if (r->counter_set != NULL) {
		for (c = r->counter_set; c->name != NULL; c++)
			lwc_string_unref(c->name);
		free(r->counter_set);
		r->counter_set = NULL;
	}
}

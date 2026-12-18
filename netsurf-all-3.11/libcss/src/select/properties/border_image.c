/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 The NetSurf Browser Project.
 */

/**
 * \file
 * border-image, select side.
 *
 * Two things are stored. The shorthand's own opcode (CSS_PROP_BORDER_IMAGE)
 * carries the gradient index the renderer paints across the border box,
 * as it always has; the five longhands carry the full computed values in
 * the rare block's css_computed_border_image, for the cascade and for
 * getComputedStyle().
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

#define BI_BITS (MISC_BORDER_IMAGE_SOURCE | MISC_BORDER_IMAGE_SLICE | \
		 MISC_BORDER_IMAGE_WIDTH | MISC_BORDER_IMAGE_OUTSET | \
		 MISC_BORDER_IMAGE_REPEAT)

/* ---- the gradient slot (the shorthand's opcode) --------------------------- */

css_error css__cascade_border_image(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint32_t index = 0;

	if (hasFlagValue(opv) == false) {
		switch (getValue(opv)) {
		case BORDER_IMAGE_GRADIENT:
			index = *((css_code_t *) style->bytecode);
			advance_bytecode(style, sizeof(css_code_t));
			break;
		case BORDER_IMAGE_NONE:
			break;
		}
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return set_border_gradient(state->computed, index);
	}
	return CSS_OK;
}

css_error css__set_border_image_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	(void) hint;
	return set_border_gradient(style, 0);
}

css_error css__initial_border_image(css_select_state *state)
{
	return set_border_gradient(state->computed, 0);
}

css_error css__copy_border_image(const css_computed_style *from,
		css_computed_style *to)
{
	if (from == to)
		return CSS_OK;
	return set_border_gradient(to, get_border_gradient(from));
}

css_error css__compose_border_image(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	UNUSED(parent);
	return css__copy_border_image(child, result);
}

/* ---- the longhands' block -------------------------------------------------- */

static void border_image_init(css_computed_border_image *b)
{
	int i;

	memset(b, 0, sizeof(*b));
	b->source_type = CSS_BORDER_IMAGE_SOURCE_NONE;
	for (i = 0; i < 4; i++) {
		b->slice[i] = INTTOFIX(100);
		b->slice_pct |= (uint8_t) (1u << i);
		b->width_kind[i] = CSS_BORDER_IMAGE_WIDTH_NUMBER;
		b->width[i] = F_1;
		b->width_unit[i] = CSS_UNIT_PX;
		b->outset_number[i] = 1;
		b->outset_unit[i] = CSS_UNIT_PX;
	}
	b->repeat[0] = CSS_BORDER_IMAGE_REPEAT_STRETCH;
	b->repeat[1] = CSS_BORDER_IMAGE_REPEAT_STRETCH;
}

static css_computed_border_image *border_image_alloc(css_computed_style *s)
{
	css_computed_rare *r = css__rare_alloc(s);

	if (r == NULL)
		return NULL;
	if (r->border_image == NULL) {
		r->border_image = malloc(sizeof(*r->border_image));
		if (r->border_image != NULL)
			border_image_init(r->border_image);
	}
	return r->border_image;
}

static void border_image_prune(css_computed_style *s)
{
	css_computed_rare *r = s->rare;

	if (r == NULL || r->border_image == NULL)
		return;
	if ((r->misc_set & BI_BITS) == 0 && (r->misc_inherit & BI_BITS) == 0) {
		css__border_image_destroy(r->border_image);
		r->border_image = NULL;
	}
}

/* exported interface documented in select/rare.h */
void css__border_image_destroy(css_computed_border_image *b)
{
	if (b == NULL)
		return;
	if (b->source_uri != NULL)
		lwc_string_unref(b->source_uri);
	free(b);
}

/* exported interface documented in select/rare.h */
bool css__border_image_equal(const css_computed_border_image *a,
		const css_computed_border_image *b)
{
	css_computed_border_image initial;

	if (a == b)
		return true;
	border_image_init(&initial);
	if (a == NULL) a = &initial;
	if (b == NULL) b = &initial;
	return memcmp(a, b, sizeof(*a)) == 0;
}

/* Each longhand's cascade decodes into the block. The initial value clears
 * its bit; the block goes when every bit is clear. */
#define BI_FUNCS(ident, BIT, decode, copy_fields)			\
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
	border_image_prune(state->computed);				\
	return CSS_OK;							\
}									\
css_error css__copy_##ident(const css_computed_style *from,		\
		css_computed_style *to)					\
{									\
	css_computed_border_image *b;					\
	const css_computed_border_image *f;				\
									\
	if (from == to)							\
		return CSS_OK;						\
	if (!css__misc_is_set(from, BIT)) {				\
		css__misc_mark(to, BIT, false, false);			\
		border_image_prune(to);					\
		return CSS_OK;						\
	}								\
	if (css__misc_mark(to, BIT, true, false) == NULL)		\
		return CSS_NOMEM;					\
	b = border_image_alloc(to);					\
	if (b == NULL)							\
		return CSS_NOMEM;					\
	f = from->rare->border_image;					\
	copy_fields;							\
	return CSS_OK;							\
}									\
css_error css__compose_##ident(const css_computed_style *parent,	\
		const css_computed_style *child,				\
		css_computed_style *result)					\
{									\
	return css__copy_##ident(css__misc_is_inherit(child, BIT) ?	\
			parent : child, result);			\
}

/* Ready the block for a value of \a BIT; NULL = nothing to store. */
static css_computed_border_image *bi_begin(css_select_state *state,
		uint32_t opv, uint32_t bit, bool set, css_error *error)
{
	css_computed_border_image *b;

	*error = CSS_OK;
	if (css__misc_mark(state->computed, bit, set,
			getFlagValue(opv) == FLAG_VALUE_INHERIT) == NULL) {
		border_image_prune(state->computed);
		if (set)
			*error = CSS_NOMEM;
		return NULL;
	}
	if (!set) {
		border_image_prune(state->computed);
		return NULL;
	}
	b = border_image_alloc(state->computed);
	if (b == NULL)
		*error = CSS_NOMEM;
	return b;
}

/* -- source -- */
static css_error cascade_source(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint8_t type = CSS_BORDER_IMAGE_SOURCE_NONE;
	lwc_string *uri = NULL;
	uint32_t gradient = 0;
	css_error error;

	if (hasFlagValue(opv) == false) {
		switch (getValue(opv)) {
		case BORDER_IMAGE_SOURCE_URI:
			type = CSS_BORDER_IMAGE_SOURCE_URI;
			css__stylesheet_string_get(style->sheet,
					*((css_code_t *) style->bytecode), &uri);
			advance_bytecode(style, sizeof(css_code_t));
			break;
		case BORDER_IMAGE_SOURCE_GRADIENT:
			type = CSS_BORDER_IMAGE_SOURCE_GRADIENT;
			gradient = *((css_code_t *) style->bytecode);
			advance_bytecode(style, sizeof(css_code_t));
			break;
		default:
			break;
		}
	}
	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		css_computed_border_image *b;

		if (state->computed->rare != NULL &&
				state->computed->rare->border_image != NULL &&
				state->computed->rare->border_image->source_uri
					!= NULL) {
			lwc_string_unref(state->computed->rare->border_image->
					source_uri);
			state->computed->rare->border_image->source_uri = NULL;
			state->computed->rare->border_image->source_type =
					CSS_BORDER_IMAGE_SOURCE_NONE;
		}
		b = bi_begin(state, opv, MISC_BORDER_IMAGE_SOURCE,
				type != CSS_BORDER_IMAGE_SOURCE_NONE, &error);
		if (b == NULL)
			return error;
		b->source_type = type;
		b->source_uri = (uri != NULL) ? lwc_string_ref(uri) : NULL;
		b->source_gradient = gradient;
	}
	return CSS_OK;
}

BI_FUNCS(border_image_source, MISC_BORDER_IMAGE_SOURCE, cascade_source,
		if (b->source_uri != NULL) lwc_string_unref(b->source_uri);
		b->source_type = f->source_type;
		b->source_uri = (f->source_uri != NULL) ?
				lwc_string_ref(f->source_uri) : NULL;
		b->source_gradient = f->source_gradient)

/* -- slice -- */
static css_error cascade_slice(uint32_t opv, css_style *style,
		css_select_state *state)
{
	css_fixed v[4] = { INTTOFIX(100), INTTOFIX(100), INTTOFIX(100),
			INTTOFIX(100) };
	uint8_t pct = 0x0f, fill = 0;
	bool set = false;
	css_error error;
	int i;

	if (hasFlagValue(opv) == false) {
		pct = 0;
		fill = (getValue(opv) & BORDER_IMAGE_SLICE_FILL) ? 1 : 0;
		for (i = 0; i < 4; i++) {
			v[i] = *((css_fixed *) style->bytecode);
			advance_bytecode(style, sizeof(css_fixed));
			if (*((uint32_t *) style->bytecode) != 0)
				pct |= (uint8_t) (1u << i);
			advance_bytecode(style, sizeof(uint32_t));
		}
		set = fill != 0 || pct != 0x0f;
		for (i = 0; i < 4; i++)
			if (v[i] != INTTOFIX(100))
				set = true;
	}
	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		css_computed_border_image *b = bi_begin(state, opv,
				MISC_BORDER_IMAGE_SLICE, set, &error);

		if (b == NULL)
			return error;
		memcpy(b->slice, v, sizeof(b->slice));
		b->slice_pct = pct;
		b->fill = fill;
	}
	return CSS_OK;
}

BI_FUNCS(border_image_slice, MISC_BORDER_IMAGE_SLICE, cascade_slice,
		memcpy(b->slice, f->slice, sizeof(b->slice));
		b->slice_pct = f->slice_pct;
		b->fill = f->fill)

/* -- width -- */
static css_error cascade_width(uint32_t opv, css_style *style,
		css_select_state *state)
{
	css_fixed v[4] = { F_1, F_1, F_1, F_1 };
	uint8_t kind[4] = { CSS_BORDER_IMAGE_WIDTH_NUMBER,
			CSS_BORDER_IMAGE_WIDTH_NUMBER,
			CSS_BORDER_IMAGE_WIDTH_NUMBER,
			CSS_BORDER_IMAGE_WIDTH_NUMBER };
	uint8_t unit[4] = { CSS_UNIT_PX, CSS_UNIT_PX, CSS_UNIT_PX, CSS_UNIT_PX };
	bool set = false;
	css_error error;
	int i;

	if (hasFlagValue(opv) == false) {
		for (i = 0; i < 4; i++) {
			kind[i] = (uint8_t) *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(uint32_t));
			v[i] = *((css_fixed *) style->bytecode);
			advance_bytecode(style, sizeof(css_fixed));
			unit[i] = (uint8_t) css__to_css_unit(
					*((uint32_t *) style->bytecode));
			advance_bytecode(style, sizeof(uint32_t));
			if (kind[i] != CSS_BORDER_IMAGE_WIDTH_NUMBER ||
					v[i] != F_1)
				set = true;
		}
	}
	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		css_computed_border_image *b = bi_begin(state, opv,
				MISC_BORDER_IMAGE_WIDTH, set, &error);

		if (b == NULL)
			return error;
		memcpy(b->width, v, sizeof(b->width));
		memcpy(b->width_kind, kind, sizeof(b->width_kind));
		memcpy(b->width_unit, unit, sizeof(b->width_unit));
	}
	return CSS_OK;
}

BI_FUNCS(border_image_width, MISC_BORDER_IMAGE_WIDTH, cascade_width,
		memcpy(b->width, f->width, sizeof(b->width));
		memcpy(b->width_kind, f->width_kind, sizeof(b->width_kind));
		memcpy(b->width_unit, f->width_unit, sizeof(b->width_unit)))

/* -- outset -- */
static css_error cascade_outset(uint32_t opv, css_style *style,
		css_select_state *state)
{
	css_fixed v[4] = { 0, 0, 0, 0 };
	uint8_t number[4] = { 1, 1, 1, 1 };
	uint8_t unit[4] = { CSS_UNIT_PX, CSS_UNIT_PX, CSS_UNIT_PX, CSS_UNIT_PX };
	bool set = false;
	css_error error;
	int i;

	if (hasFlagValue(opv) == false) {
		for (i = 0; i < 4; i++) {
			number[i] = (uint8_t) *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(uint32_t));
			v[i] = *((css_fixed *) style->bytecode);
			advance_bytecode(style, sizeof(css_fixed));
			unit[i] = (uint8_t) css__to_css_unit(
					*((uint32_t *) style->bytecode));
			advance_bytecode(style, sizeof(uint32_t));
			if (v[i] != 0)
				set = true;
		}
	}
	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		css_computed_border_image *b = bi_begin(state, opv,
				MISC_BORDER_IMAGE_OUTSET, set, &error);

		if (b == NULL)
			return error;
		memcpy(b->outset, v, sizeof(b->outset));
		memcpy(b->outset_number, number, sizeof(b->outset_number));
		memcpy(b->outset_unit, unit, sizeof(b->outset_unit));
	}
	return CSS_OK;
}

BI_FUNCS(border_image_outset, MISC_BORDER_IMAGE_OUTSET, cascade_outset,
		memcpy(b->outset, f->outset, sizeof(b->outset));
		memcpy(b->outset_number, f->outset_number,
				sizeof(b->outset_number));
		memcpy(b->outset_unit, f->outset_unit, sizeof(b->outset_unit)))

/* -- repeat -- */
static css_error cascade_repeat(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint8_t h = CSS_BORDER_IMAGE_REPEAT_STRETCH;
	uint8_t v = CSS_BORDER_IMAGE_REPEAT_STRETCH;
	css_error error;

	UNUSED(style);
	if (hasFlagValue(opv) == false) {
		h = getValue(opv) & 3;
		v = (getValue(opv) >> 2) & 3;
	}
	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		css_computed_border_image *b = bi_begin(state, opv,
				MISC_BORDER_IMAGE_REPEAT,
				h != CSS_BORDER_IMAGE_REPEAT_STRETCH ||
				v != CSS_BORDER_IMAGE_REPEAT_STRETCH, &error);

		if (b == NULL)
			return error;
		b->repeat[0] = h;
		b->repeat[1] = v;
	}
	return CSS_OK;
}

BI_FUNCS(border_image_repeat, MISC_BORDER_IMAGE_REPEAT, cascade_repeat,
		b->repeat[0] = f->repeat[0];
		b->repeat[1] = f->repeat[1])

const css_computed_border_image *css_computed_border_image_get(
		const css_computed_style *style)
{
	if (style->rare == NULL)
		return NULL;
	return style->rare->border_image;
}

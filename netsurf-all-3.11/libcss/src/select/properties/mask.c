/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 KolibriOS NetSurf port
 */

/* CSS Masking 1 -- the select side of the mask-* lists and clip-path.
 *
 * All nine live in the computed style's rare block (select/rare.h). Each
 * mask longhand is its own list, cascading independently (CSS Masking 1
 * section 7 by way of CSS Backgrounds 3 section 2.3); the render side
 * repeats the shorter lists to mask-image's length. None are inherited:
 * `inherit` is a bit per longhand in css_computed_mask.inherit (or
 * CSS_CLIP_PATH_INHERIT) until compose copies the parent's list in.
 */

#include <stdlib.h>
#include <string.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/propset.h"
#include "select/propget.h"
#include "select/rare.h"
#include "utils/utils.h"

#include "select/properties/properties.h"
#include "select/properties/helpers.h"

/* ---- lists: equality, release, duplication ------------------------------- */

static bool image_lists_equal(const css_mask_image_item *a, uint8_t na,
		const css_mask_image_item *b, uint8_t nb)
{
	uint8_t i;

	if (na != nb)
		return false;

	for (i = 0; i < na; i++) {
		bool match = false;

		if (a[i].type != b[i].type || a[i].gradient != b[i].gradient)
			return false;
		if (a[i].uri == b[i].uri)
			continue;
		if (a[i].uri == NULL || b[i].uri == NULL)
			return false;
		if (lwc_string_isequal(a[i].uri, b[i].uri, &match) !=
				lwc_error_ok || match == false)
			return false;
	}

	return true;
}

static bool bytes_equal(const void *a, uint8_t na, const void *b, uint8_t nb,
		size_t item)
{
	if (na != nb)
		return false;
	if (na == 0)
		return true;
	return memcmp(a, b, (size_t) na * item) == 0;
}

bool css__mask_equal(const css_computed_mask *a, const css_computed_mask *b)
{
	static const css_computed_mask none;

	if (a == b)
		return true;
	if (a == NULL)
		a = &none;
	if (b == NULL)
		b = &none;

	return a->inherit == b->inherit &&
		image_lists_equal(a->image, a->n_image, b->image, b->n_image) &&
		bytes_equal(a->mode, a->n_mode, b->mode, b->n_mode, 1) &&
		bytes_equal(a->repeat, a->n_repeat, b->repeat, b->n_repeat, 1) &&
		bytes_equal(a->position, a->n_position, b->position,
				b->n_position, sizeof(*a->position)) &&
		bytes_equal(a->clip, a->n_clip, b->clip, b->n_clip, 1) &&
		bytes_equal(a->origin, a->n_origin, b->origin, b->n_origin, 1) &&
		bytes_equal(a->size, a->n_size, b->size, b->n_size,
				sizeof(*a->size)) &&
		bytes_equal(a->composite, a->n_composite, b->composite,
				b->n_composite, 1);
}

static void image_list_free(css_mask_image_item *items, uint8_t n)
{
	uint8_t i;

	for (i = 0; i < n; i++)
		if (items[i].uri != NULL)
			lwc_string_unref(items[i].uri);
	free(items);
}

void css__mask_destroy(css_computed_mask *m)
{
	if (m == NULL)
		return;

	image_list_free(m->image, m->n_image);
	free(m->mode);
	free(m->repeat);
	free(m->position);
	free(m->clip);
	free(m->origin);
	free(m->size);
	free(m->composite);
	free(m);
}

static void *dup_bytes(const void *src, uint8_t n, size_t item)
{
	void *d;

	if (n == 0 || src == NULL)
		return NULL;
	d = malloc((size_t) n * item);
	if (d != NULL)
		memcpy(d, src, (size_t) n * item);
	return d;
}

static css_mask_image_item *image_list_dup(const css_mask_image_item *src,
		uint8_t n)
{
	css_mask_image_item *d;
	uint8_t i;

	if (n == 0 || src == NULL)
		return NULL;
	d = malloc((size_t) n * sizeof(*d));
	if (d == NULL)
		return NULL;
	for (i = 0; i < n; i++) {
		d[i] = src[i];
		if (d[i].uri != NULL)
			d[i].uri = lwc_string_ref(d[i].uri);
	}
	return d;
}

/* ---- the mask block on a style ------------------------------------------- */

static css_computed_mask *mask_alloc(css_computed_style *style)
{
	css_computed_rare *r = css__rare_alloc(style);

	if (r == NULL)
		return NULL;
	if (r->mask == NULL)
		r->mask = calloc(1, sizeof(*r->mask));
	return r->mask;
}

static const css_computed_mask *mask_of(const css_computed_style *style)
{
	return style->rare != NULL ? style->rare->mask : NULL;
}

/* ---- decoding the list bytecode -------------------------------------------- */

static css_error read_image_item(css_style *style, css_mask_image_item *it)
{
	uint32_t value = *((uint32_t *) style->bytecode);

	advance_bytecode(style, sizeof(value));
	it->type = CSS_BACKGROUND_IMAGE_NONE;
	it->uri = NULL;
	it->gradient = 0;

	if (value == BACKGROUND_IMAGE_URI) {
		lwc_string *uri = NULL;
		uint32_t snumber = *((uint32_t *) style->bytecode);
		css_error error;

		advance_bytecode(style, sizeof(snumber));
		error = css__stylesheet_string_get(style->sheet, snumber, &uri);
		if (error != CSS_OK)
			return error;
		it->type = CSS_BACKGROUND_IMAGE_IMAGE;
		it->uri = lwc_string_ref(uri);
	} else if (value == BACKGROUND_IMAGE_GRADIENT) {
		it->gradient = *((uint32_t *) style->bytecode);
		advance_bytecode(style, sizeof(uint32_t));
	}

	return CSS_OK;
}

static void read_position_words(css_style *style, uint32_t value,
		css_fixed *a, uint8_t *ua, css_fixed *b, uint8_t *ub)
{
	switch (value & 0xf0) {
	case BACKGROUND_POSITION_HORZ_SET:
	{
		uint32_t unit;

		*a = *((css_fixed *) style->bytecode);
		advance_bytecode(style, sizeof(css_fixed));
		unit = *((uint32_t *) style->bytecode);
		advance_bytecode(style, sizeof(unit));
		*ua = (uint8_t) css__to_css_unit(unit);
		break;
	}
	case BACKGROUND_POSITION_HORZ_CENTER:
		*a = INTTOFIX(50); *ua = CSS_UNIT_PCT; break;
	case BACKGROUND_POSITION_HORZ_RIGHT:
		*a = INTTOFIX(100); *ua = CSS_UNIT_PCT; break;
	default:
		*a = 0; *ua = CSS_UNIT_PCT; break;
	}

	switch (value & 0x0f) {
	case BACKGROUND_POSITION_VERT_SET:
	{
		uint32_t unit;

		*b = *((css_fixed *) style->bytecode);
		advance_bytecode(style, sizeof(css_fixed));
		unit = *((uint32_t *) style->bytecode);
		advance_bytecode(style, sizeof(unit));
		*ub = (uint8_t) css__to_css_unit(unit);
		break;
	}
	case BACKGROUND_POSITION_VERT_CENTER:
		*b = INTTOFIX(50); *ub = CSS_UNIT_PCT; break;
	case BACKGROUND_POSITION_VERT_BOTTOM:
		*b = INTTOFIX(100); *ub = CSS_UNIT_PCT; break;
	default:
		*b = 0; *ub = CSS_UNIT_PCT; break;
	}
}

static void read_position_item(css_style *style, css_mask_position_item *it)
{
	uint32_t value = *((uint32_t *) style->bytecode);

	advance_bytecode(style, sizeof(value));
	read_position_words(style, value, &it->a, &it->ua, &it->b, &it->ub);
}

static void read_size_item(css_style *style, css_mask_size_item *it)
{
	uint32_t value = *((uint32_t *) style->bytecode);

	advance_bytecode(style, sizeof(value));
	it->a = it->b = -1;
	it->ua = it->ub = CSS_UNIT_PX;

	switch (value) {
	case BACKGROUND_SIZE_COVER:
		it->type = CSS_BACKGROUND_SIZE_COVER;
		break;
	case BACKGROUND_SIZE_CONTAIN:
		it->type = CSS_BACKGROUND_SIZE_CONTAIN;
		break;
	case BACKGROUND_SIZE_DIMS:
	{
		uint32_t ua, ub;

		it->a = *((css_fixed *) style->bytecode);
		advance_bytecode(style, sizeof(css_fixed));
		ua = *((uint32_t *) style->bytecode);
		advance_bytecode(style, sizeof(ua));
		it->b = *((css_fixed *) style->bytecode);
		advance_bytecode(style, sizeof(css_fixed));
		ub = *((uint32_t *) style->bytecode);
		advance_bytecode(style, sizeof(ub));
		it->type = CSS_BACKGROUND_SIZE_DIMS;
		it->ua = (uint8_t) css__to_css_unit(ua);
		it->ub = (uint8_t) css__to_css_unit(ub);
		break;
	}
	default:
		it->type = CSS_BACKGROUND_SIZE_AUTO;
		break;
	}
}

static uint8_t read_repeat_item(css_style *style)
{
	uint32_t value = *((uint32_t *) style->bytecode);

	advance_bytecode(style, sizeof(value));

	switch (value) {
	case BACKGROUND_REPEAT_NO_REPEAT: return CSS_BACKGROUND_REPEAT_NO_REPEAT;
	case BACKGROUND_REPEAT_REPEAT_X: return CSS_BACKGROUND_REPEAT_REPEAT_X;
	case BACKGROUND_REPEAT_REPEAT_Y: return CSS_BACKGROUND_REPEAT_REPEAT_Y;
	case BACKGROUND_REPEAT_REPEAT: return CSS_BACKGROUND_REPEAT_REPEAT;
	default: return (uint8_t) value;	/* the AXES form */
	}
}

static uint8_t read_keyword_item(css_style *style)
{
	uint32_t value = *((uint32_t *) style->bytecode);

	advance_bytecode(style, sizeof(value));

	return (uint8_t) value;
}

/* Which list a longhand is: the field of css_computed_mask it fills. */
enum mask_list { ML_IMAGE, ML_MODE, ML_REPEAT, ML_POSITION, ML_CLIP,
		 ML_ORIGIN, ML_SIZE, ML_COMPOSITE };

/**
 * Read one list off the bytecode into freshly allocated storage.
 * Returns the count; `*out` gets the array (NULL for none).
 */
static css_error read_list(css_style *style, enum mask_list which,
		void **out, uint8_t *count)
{
	uint32_t n = *((uint32_t *) style->bytecode);
	uint32_t i;
	css_error error = CSS_OK;

	advance_bytecode(style, sizeof(n));

	*out = NULL;
	*count = 0;

	if (n == 0)
		return CSS_OK;
	if (n > 255)
		return CSS_INVALID;

	switch (which) {
	case ML_IMAGE:
	{
		css_mask_image_item *items = calloc(n, sizeof(*items));

		if (items == NULL)
			return CSS_NOMEM;
		for (i = 0; i < n && error == CSS_OK; i++)
			error = read_image_item(style, &items[i]);
		if (error != CSS_OK) {
			image_list_free(items, (uint8_t) n);
			return error;
		}
		*out = items;
		break;
	}
	case ML_POSITION:
	{
		css_mask_position_item *items = calloc(n, sizeof(*items));

		if (items == NULL)
			return CSS_NOMEM;
		for (i = 0; i < n; i++)
			read_position_item(style, &items[i]);
		*out = items;
		break;
	}
	case ML_SIZE:
	{
		css_mask_size_item *items = calloc(n, sizeof(*items));

		if (items == NULL)
			return CSS_NOMEM;
		for (i = 0; i < n; i++)
			read_size_item(style, &items[i]);
		*out = items;
		break;
	}
	default:
	{
		uint8_t *items = calloc(n, 1);

		if (items == NULL)
			return CSS_NOMEM;
		for (i = 0; i < n; i++)
			items[i] = (which == ML_REPEAT) ?
					read_repeat_item(style) :
					read_keyword_item(style);
		*out = items;
		break;
	}
	}

	*count = (uint8_t) n;

	return CSS_OK;
}

/** Install a freshly read list into the style's mask block. */
static css_error mask_set_list(css_computed_style *style, enum mask_list which,
		void *items, uint8_t n, bool inherit)
{
	css_computed_mask *m;
	uint8_t bit = (uint8_t) (1u << which);

	/* Nothing set, nothing inherited, no block: the initial value. */
	if (mask_of(style) == NULL && items == NULL && inherit == false)
		return CSS_OK;

	m = mask_alloc(style);
	if (m == NULL) {
		if (which == ML_IMAGE)
			image_list_free(items, n);
		else
			free(items);
		return CSS_NOMEM;
	}

	switch (which) {
	case ML_IMAGE:
		image_list_free(m->image, m->n_image);
		m->image = items; m->n_image = n; break;
	case ML_MODE:
		free(m->mode); m->mode = items; m->n_mode = n; break;
	case ML_REPEAT:
		free(m->repeat); m->repeat = items; m->n_repeat = n; break;
	case ML_POSITION:
		free(m->position); m->position = items; m->n_position = n;
		break;
	case ML_CLIP:
		free(m->clip); m->clip = items; m->n_clip = n; break;
	case ML_ORIGIN:
		free(m->origin); m->origin = items; m->n_origin = n; break;
	case ML_SIZE:
		free(m->size); m->size = items; m->n_size = n; break;
	case ML_COMPOSITE:
		free(m->composite); m->composite = items; m->n_composite = n;
		break;
	}

	if (inherit)
		m->inherit |= bit;
	else
		m->inherit &= (uint8_t) ~bit;

	return CSS_OK;
}

static void mask_get_list(const css_computed_style *style, enum mask_list which,
		const void **items, uint8_t *n, bool *inherit)
{
	const css_computed_mask *m = mask_of(style);

	*items = NULL;
	*n = 0;
	*inherit = false;

	if (m == NULL)
		return;

	*inherit = (m->inherit & (1u << which)) != 0;

	switch (which) {
	case ML_IMAGE: *items = m->image; *n = m->n_image; break;
	case ML_MODE: *items = m->mode; *n = m->n_mode; break;
	case ML_REPEAT: *items = m->repeat; *n = m->n_repeat; break;
	case ML_POSITION: *items = m->position; *n = m->n_position; break;
	case ML_CLIP: *items = m->clip; *n = m->n_clip; break;
	case ML_ORIGIN: *items = m->origin; *n = m->n_origin; break;
	case ML_SIZE: *items = m->size; *n = m->n_size; break;
	case ML_COMPOSITE: *items = m->composite; *n = m->n_composite; break;
	}
}

static void *mask_dup_list(enum mask_list which, const void *items, uint8_t n)
{
	switch (which) {
	case ML_IMAGE: return image_list_dup(items, n);
	case ML_POSITION:
		return dup_bytes(items, n, sizeof(css_mask_position_item));
	case ML_SIZE: return dup_bytes(items, n, sizeof(css_mask_size_item));
	default: return dup_bytes(items, n, 1);
	}
}

static css_error cascade_mask_list(uint32_t opv, css_style *style,
		css_select_state *state, enum mask_list which)
{
	void *items = NULL;
	uint8_t n = 0;
	bool inherit = hasFlagValue(opv);
	css_error error;

	if (inherit == false && getValue(opv) == MASK_LIST_SET) {
		error = read_list(style, which, &items, &n);
		if (error != CSS_OK)
			return error;
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return mask_set_list(state->computed, which, items, n, inherit);
	}

	if (which == ML_IMAGE)
		image_list_free(items, n);
	else
		free(items);

	return CSS_OK;
}

static css_error copy_mask_list(const css_computed_style *from,
		css_computed_style *to, enum mask_list which)
{
	const void *items;
	uint8_t n;
	bool inherit;
	void *dup = NULL;

	if (from == to)
		return CSS_OK;

	mask_get_list(from, which, &items, &n, &inherit);

	if (n > 0) {
		dup = mask_dup_list(which, items, n);
		if (dup == NULL)
			return CSS_NOMEM;
	}

	return mask_set_list(to, which, dup, n, inherit);
}

static css_error compose_mask_list(const css_computed_style *parent,
		const css_computed_style *child, css_computed_style *result,
		enum mask_list which)
{
	const void *items;
	uint8_t n;
	bool inherit;

	mask_get_list(child, which, &items, &n, &inherit);

	return copy_mask_list(inherit ? parent : child, result, which);
}

#define MASK_LIST_PROP(ident, WHICH)					\
css_error css__cascade_##ident(uint32_t opv, css_style *style,		\
		css_select_state *state)					\
{									\
	return cascade_mask_list(opv, style, state, WHICH);		\
}									\
css_error css__set_##ident##_from_hint(const css_hint *hint,		\
		css_computed_style *style)					\
{									\
	UNUSED(hint);							\
	UNUSED(style);							\
	return CSS_OK;							\
}									\
css_error css__initial_##ident(css_select_state *state)		\
{									\
	return mask_set_list(state->computed, WHICH, NULL, 0, false);	\
}									\
css_error css__copy_##ident(const css_computed_style *from,		\
		css_computed_style *to)					\
{									\
	return copy_mask_list(from, to, WHICH);				\
}									\
css_error css__compose_##ident(const css_computed_style *parent,	\
		const css_computed_style *child,				\
		css_computed_style *result)					\
{									\
	return compose_mask_list(parent, child, result, WHICH);		\
}

MASK_LIST_PROP(mask_images, ML_IMAGE)
MASK_LIST_PROP(mask_mode, ML_MODE)
MASK_LIST_PROP(mask_repeat, ML_REPEAT)
MASK_LIST_PROP(mask_position, ML_POSITION)
MASK_LIST_PROP(mask_clip, ML_CLIP)
MASK_LIST_PROP(mask_origin, ML_ORIGIN)
MASK_LIST_PROP(mask_size, ML_SIZE)
MASK_LIST_PROP(mask_composite, ML_COMPOSITE)

/* ---- clip-path ------------------------------------------------------------- */

bool css__clip_path_equal(const css_computed_clip_path *a,
		const css_computed_clip_path *b)
{
	static const css_computed_clip_path none = { CSS_CLIP_PATH_NONE,
			CSS_MASK_BOX_NONE, 0, { 0, 0 }, 0, NULL, NULL, NULL };
	bool match = false;

	if (a == b)
		return true;
	if (a == NULL)
		a = &none;
	if (b == NULL)
		b = &none;

	if (a->type != b->type || a->box != b->box ||
			a->fill_rule != b->fill_rule ||
			a->radius_kind[0] != b->radius_kind[0] ||
			a->radius_kind[1] != b->radius_kind[1] || a->n != b->n)
		return false;

	if (a->uri != b->uri) {
		if (a->uri == NULL || b->uri == NULL)
			return false;
		if (lwc_string_isequal(a->uri, b->uri, &match) != lwc_error_ok ||
				match == false)
			return false;
	}

	if (a->n > 0) {
		if (memcmp(a->v, b->v, a->n * sizeof(css_fixed)) != 0)
			return false;
		if (memcmp(a->u, b->u, a->n) != 0)
			return false;
	}

	return true;
}

void css__clip_path_destroy(css_computed_clip_path *cp)
{
	if (cp == NULL)
		return;
	if (cp->uri != NULL)
		lwc_string_unref(cp->uri);
	free(cp->v);
	free(cp->u);
	free(cp);
}

static css_computed_clip_path *clip_path_dup(const css_computed_clip_path *src)
{
	css_computed_clip_path *d;

	if (src == NULL)
		return NULL;

	d = calloc(1, sizeof(*d));
	if (d == NULL)
		return NULL;

	*d = *src;
	d->uri = (src->uri != NULL) ? lwc_string_ref(src->uri) : NULL;
	d->v = NULL;
	d->u = NULL;

	if (src->n > 0) {
		d->v = malloc(src->n * sizeof(css_fixed));
		d->u = malloc(src->n);
		if (d->v == NULL || d->u == NULL) {
			css__clip_path_destroy(d);
			return NULL;
		}
		memcpy(d->v, src->v, src->n * sizeof(css_fixed));
		memcpy(d->u, src->u, src->n);
	}

	return d;
}

static css_error set_clip_path(css_computed_style *style,
		css_computed_clip_path *cp)
{
	css_computed_rare *r;

	/* `none` on a style with no block: the initial value, nothing to
	 * store. */
	if (cp == NULL && style->rare == NULL)
		return CSS_OK;

	r = css__rare_alloc(style);
	if (r == NULL) {
		css__clip_path_destroy(cp);
		return CSS_NOMEM;
	}

	css__clip_path_destroy(r->clip_path);
	r->clip_path = cp;

	return CSS_OK;
}

static const css_computed_clip_path *get_clip_path(
		const css_computed_style *style)
{
	return style->rare != NULL ? style->rare->clip_path : NULL;
}

/** Read `n` (length, unit) pairs off the bytecode into cp->v/u at `at`. */
static void read_pairs(css_style *style, css_computed_clip_path *cp,
		uint16_t at, uint16_t n)
{
	uint16_t i;

	for (i = 0; i < n; i++) {
		uint32_t unit;

		cp->v[at + i] = *((css_fixed *) style->bytecode);
		advance_bytecode(style, sizeof(css_fixed));
		unit = *((uint32_t *) style->bytecode);
		advance_bytecode(style, sizeof(unit));
		cp->u[at + i] = (uint8_t) css__to_css_unit(unit);
	}
}

static bool clip_path_reserve(css_computed_clip_path *cp, uint16_t n)
{
	cp->v = calloc(n, sizeof(css_fixed));
	cp->u = calloc(n, 1);
	cp->n = n;
	return cp->v != NULL && cp->u != NULL;
}

/** One <shape-radius>: kind word, then length + unit. */
static void read_radius(css_style *style, css_computed_clip_path *cp,
		int which, uint16_t at)
{
	uint32_t kind = *((uint32_t *) style->bytecode);

	advance_bytecode(style, sizeof(kind));
	cp->radius_kind[which] = (uint8_t) kind;
	read_pairs(style, cp, at, 1);
}

static void read_shape_position(css_style *style, css_computed_clip_path *cp,
		uint16_t at)
{
	uint32_t value = *((uint32_t *) style->bytecode);
	css_fixed a, b;
	uint8_t ua, ub;

	advance_bytecode(style, sizeof(value));
	read_position_words(style, value, &a, &ua, &b, &ub);
	cp->v[at] = a; cp->u[at] = ua;
	cp->v[at + 1] = b; cp->u[at + 1] = ub;
}

css_error css__cascade_clip_path(uint32_t opv, css_style *style,
		css_select_state *state)
{
	css_computed_clip_path *cp = NULL;
	css_error error = CSS_OK;

	if (hasFlagValue(opv) || getValue(opv) != CLIP_PATH_NONE) {
		cp = calloc(1, sizeof(*cp));
		if (cp == NULL)
			return CSS_NOMEM;
		cp->type = CSS_CLIP_PATH_INHERIT;
		cp->box = CSS_MASK_BOX_NONE;
	}

	if (hasFlagValue(opv) == false && cp != NULL) {
		uint16_t value = getValue(opv);
		uint32_t word;

		if (value == CLIP_PATH_URI) {
			lwc_string *uri = NULL;
			uint32_t snumber = *((uint32_t *) style->bytecode);

			advance_bytecode(style, sizeof(snumber));
			error = css__stylesheet_string_get(style->sheet, snumber,
					&uri);
			if (error == CSS_OK) {
				cp->type = CSS_CLIP_PATH_URI;
				cp->uri = lwc_string_ref(uri);
			}
		} else {
			word = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(word));
			cp->box = (uint8_t) word;

			switch (value) {
			case CLIP_PATH_BOX:
				cp->type = CSS_CLIP_PATH_BOX;
				break;
			case CLIP_PATH_INSET:
				cp->type = CSS_CLIP_PATH_INSET;
				if (clip_path_reserve(cp, 12))
					read_pairs(style, cp, 0, 12);
				else
					error = CSS_NOMEM;
				break;
			case CLIP_PATH_CIRCLE:
				cp->type = CSS_CLIP_PATH_CIRCLE;
				if (clip_path_reserve(cp, 3)) {
					read_radius(style, cp, 0, 0);
					read_shape_position(style, cp, 1);
				} else
					error = CSS_NOMEM;
				break;
			case CLIP_PATH_ELLIPSE:
				cp->type = CSS_CLIP_PATH_ELLIPSE;
				if (clip_path_reserve(cp, 4)) {
					read_radius(style, cp, 0, 0);
					read_radius(style, cp, 1, 1);
					read_shape_position(style, cp, 2);
				} else
					error = CSS_NOMEM;
				break;
			case CLIP_PATH_POLYGON:
			{
				uint32_t rule, n;

				cp->type = CSS_CLIP_PATH_POLYGON;
				rule = *((uint32_t *) style->bytecode);
				advance_bytecode(style, sizeof(rule));
				n = *((uint32_t *) style->bytecode);
				advance_bytecode(style, sizeof(n));
				cp->fill_rule = (uint8_t) rule;
				if (n > 0x7fff || !clip_path_reserve(cp,
						(uint16_t) (2 * n)))
					error = CSS_NOMEM;
				else
					read_pairs(style, cp, 0, (uint16_t) (2 * n));
				break;
			}
			case CLIP_PATH_PATH:
			{
				uint32_t rule, snumber;
				lwc_string *data = NULL;

				cp->type = CSS_CLIP_PATH_PATH;
				rule = *((uint32_t *) style->bytecode);
				advance_bytecode(style, sizeof(rule));
				snumber = *((uint32_t *) style->bytecode);
				advance_bytecode(style, sizeof(snumber));
				cp->fill_rule = (uint8_t) rule;
				error = css__stylesheet_string_get(style->sheet,
						snumber, &data);
				if (error == CSS_OK)
					cp->uri = lwc_string_ref(data);
				break;
			}
			default:
				error = CSS_INVALID;
				break;
			}
		}
	}

	if (error != CSS_OK) {
		css__clip_path_destroy(cp);
		return error;
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return set_clip_path(state->computed, cp);
	}

	css__clip_path_destroy(cp);

	return CSS_OK;
}

css_error css__set_clip_path_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	UNUSED(hint);
	UNUSED(style);
	return CSS_OK;
}

css_error css__initial_clip_path(css_select_state *state)
{
	return set_clip_path(state->computed, NULL);
}

css_error css__copy_clip_path(const css_computed_style *from,
		css_computed_style *to)
{
	const css_computed_clip_path *src = get_clip_path(from);
	css_computed_clip_path *dup = NULL;

	if (from == to)
		return CSS_OK;

	if (src != NULL && src->type != CSS_CLIP_PATH_NONE) {
		dup = clip_path_dup(src);
		if (dup == NULL)
			return CSS_NOMEM;
	}

	return set_clip_path(to, dup);
}

css_error css__compose_clip_path(const css_computed_style *parent,
		const css_computed_style *child, css_computed_style *result)
{
	const css_computed_clip_path *src = get_clip_path(child);

	return css__copy_clip_path(
			(src != NULL && src->type == CSS_CLIP_PATH_INHERIT) ?
					parent : child, result);
}

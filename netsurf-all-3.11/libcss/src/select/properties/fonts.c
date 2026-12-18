/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 KolibriOS NetSurf port
 */

/* CSS Fonts 3/4 -- the select side of the nine font properties kept in the
 * rare block (select/rare.h): font-size-adjust, font-variant-ligatures,
 * -numeric, -east-asian, -alternates, font-feature-settings,
 * font-variation-settings, font-language-override and font-palette.
 *
 * All nine are inherited, and inheritance through an on-demand block works
 * like this: a bit per property in rare->font_set says the element has a
 * value of its own; compose copies the child's value when that bit is set
 * and the parent's otherwise, and copying the initial value into a style
 * with no block stores nothing -- so the block only ever appears on the
 * elements that actually carry a non-initial value, and every getter reads
 * a missing block (or a clear bit) as the initial value.
 *
 * Nothing renders from these yet: the port's text pipeline has no shaper,
 * so OpenType features have nothing to act on. They are computed so that
 * `@supports`, CSS.supports(), getComputedStyle() and the cascade between
 * the shorthand and its longhands are all right.
 */

#include <stdlib.h>
#include <string.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/propset.h"
#include "select/propget.h"
#include "select/rare.h"
#include "stylesheet.h"
#include "utils/utils.h"

#include "select/properties/properties.h"
#include "select/properties/helpers.h"

enum font_bit {
	FS_SIZE_ADJUST = 1, FS_LIGATURES = 2, FS_NUMERIC = 4, FS_EAST_ASIAN = 8,
	FS_ALTERNATES = 16, FS_FEATURE = 32, FS_VARIATION = 64,
	FS_LANGUAGE = 128, FS_PALETTE = 256
};

/* ---- lists ---------------------------------------------------------------- */

static bool settings_equal(const css_font_settings *a,
		const css_font_settings *b)
{
	if (a == b)
		return true;
	if (a == NULL || b == NULL)
		return false;
	if (a->n != b->n)
		return false;
	return memcmp(a->e, b->e, a->n * sizeof(a->e[0])) == 0;
}

static css_font_settings *settings_dup(const css_font_settings *s)
{
	css_font_settings *d;
	size_t size;

	if (s == NULL)
		return NULL;
	size = sizeof(*s) + (s->n > 0 ? s->n - 1 : 0) * sizeof(s->e[0]);
	d = malloc(size);
	if (d != NULL)
		memcpy(d, s, size);
	return d;
}

static bool alternates_equal(const css_font_alternates *a,
		const css_font_alternates *b)
{
	uint8_t i, k;

	if (a == b)
		return true;
	if (a == NULL || b == NULL)
		return false;
	if (a->historical_forms != b->historical_forms || a->n != b->n)
		return false;
	for (i = 0; i < a->n; i++) {
		if (a->e[i].kind != b->e[i].kind || a->e[i].n != b->e[i].n)
			return false;
		for (k = 0; k < a->e[i].n; k++) {
			bool match = false;

			if (lwc_string_isequal(a->e[i].idents[k],
					b->e[i].idents[k], &match) !=
					lwc_error_ok || match == false)
				return false;
		}
	}
	return true;
}

static void alternates_free(css_font_alternates *a)
{
	uint8_t i, k;

	if (a == NULL)
		return;
	for (i = 0; i < a->n; i++)
		for (k = 0; k < a->e[i].n; k++)
			lwc_string_unref(a->e[i].idents[k]);
	free(a);
}

static css_font_alternates *alternates_dup(const css_font_alternates *a)
{
	css_font_alternates *d;
	size_t size;
	uint8_t i, k;

	if (a == NULL)
		return NULL;
	size = sizeof(*a) + (a->n > 0 ? a->n - 1 : 0) * sizeof(a->e[0]);
	d = malloc(size);
	if (d == NULL)
		return NULL;
	memcpy(d, a, size);
	for (i = 0; i < a->n; i++)
		for (k = 0; k < a->e[i].n; k++)
			d->e[i].idents[k] = lwc_string_ref(a->e[i].idents[k]);
	return d;
}

static bool string_equal(lwc_string *a, lwc_string *b)
{
	bool match = false;

	if (a == b)
		return true;
	if (a == NULL || b == NULL)
		return false;
	return lwc_string_isequal(a, b, &match) == lwc_error_ok && match;
}

bool css__fonts_equal(const css_computed_rare *a, const css_computed_rare *b)
{
	static const css_computed_rare none;

	if (a == NULL)
		a = &none;
	if (b == NULL)
		b = &none;

	return string_equal(a->font_language_override,
				b->font_language_override) &&
		string_equal(a->font_palette_name, b->font_palette_name) &&
		settings_equal(a->font_feature_settings,
				b->font_feature_settings) &&
		settings_equal(a->font_variation_settings,
				b->font_variation_settings) &&
		alternates_equal(a->font_variant_alternates,
				b->font_variant_alternates);
}

void css__fonts_destroy(css_computed_rare *r)
{
	if (r->font_language_override != NULL)
		lwc_string_unref(r->font_language_override);
	if (r->font_palette_name != NULL)
		lwc_string_unref(r->font_palette_name);
	free(r->font_feature_settings);
	free(r->font_variation_settings);
	alternates_free(r->font_variant_alternates);
}

/* ---- marking --------------------------------------------------------------- */

static bool font_is_set(const css_computed_style *s, uint16_t bit)
{
	return s->rare != NULL && (s->rare->font_set & bit) != 0;
}

static css_computed_rare *font_mark(css_computed_style *s, uint16_t bit,
		bool inherit)
{
	css_computed_rare *r = css__rare_alloc(s);

	if (r == NULL)
		return NULL;
	if (inherit) {
		r->font_inherit |= bit;
		r->font_set &= (uint16_t) ~bit;
	} else {
		r->font_inherit &= (uint16_t) ~bit;
		r->font_set |= bit;
	}
	return r;
}

/* ---- getters ---------------------------------------------------------------- */

uint8_t css_computed_font_size_adjust(const css_computed_style *style,
		uint8_t *metric, bool *from_font, css_fixed *value)
{
	*metric = CSS_FONT_SIZE_ADJUST_EX_HEIGHT;
	*from_font = false;
	*value = 0;

	if (!font_is_set(style, FS_SIZE_ADJUST) ||
			style->rare->fsa_type != CSS_FONT_SIZE_ADJUST_SET)
		return CSS_FONT_SIZE_ADJUST_NONE;

	*metric = style->rare->fsa_metric;
	*from_font = style->rare->fsa_from_font != 0;
	*value = style->rare->fsa_value;

	return CSS_FONT_SIZE_ADJUST_SET;
}

uint16_t css_computed_font_variant_ligatures(const css_computed_style *style)
{
	return font_is_set(style, FS_LIGATURES) ?
			style->rare->fv_ligatures : 0;
}

uint8_t css_computed_font_variant_numeric(const css_computed_style *style)
{
	return font_is_set(style, FS_NUMERIC) ? style->rare->fv_numeric : 0;
}

uint8_t css_computed_font_variant_east_asian(const css_computed_style *style)
{
	return font_is_set(style, FS_EAST_ASIAN) ?
			style->rare->fv_east_asian : 0;
}

const css_font_alternates *css_computed_font_variant_alternates(
		const css_computed_style *style)
{
	return font_is_set(style, FS_ALTERNATES) ?
			style->rare->font_variant_alternates : NULL;
}

const css_font_settings *css_computed_font_feature_settings(
		const css_computed_style *style)
{
	return font_is_set(style, FS_FEATURE) ?
			style->rare->font_feature_settings : NULL;
}

const css_font_settings *css_computed_font_variation_settings(
		const css_computed_style *style)
{
	return font_is_set(style, FS_VARIATION) ?
			style->rare->font_variation_settings : NULL;
}

lwc_string *css_computed_font_language_override(
		const css_computed_style *style)
{
	return font_is_set(style, FS_LANGUAGE) ?
			style->rare->font_language_override : NULL;
}

uint8_t css_computed_font_palette(const css_computed_style *style,
		lwc_string **name)
{
	*name = NULL;
	if (!font_is_set(style, FS_PALETTE))
		return CSS_FONT_PALETTE_NORMAL;
	*name = style->rare->font_palette_name;
	return style->rare->font_palette_type;
}

/* ---- the common shape of each property --------------------------------------
 *
 * A property here is: a bit, a reader of its bytecode into a value, an
 * "is this the initial value" test, a store, and a copy. The dispatch
 * functions are then the same five for all nine.
 */

struct font_value {
	uint16_t bits;		/* ligatures / numeric / east-asian */
	uint8_t type;		/* size-adjust type, palette type */
	uint8_t metric;
	uint8_t from_font;
	css_fixed number;
	lwc_string *string;	/* language override, palette name */
	css_font_settings *settings;
	css_font_alternates *alternates;
};

static void font_value_clear(struct font_value *v)
{
	memset(v, 0, sizeof(*v));
}

static void font_value_release(struct font_value *v)
{
	if (v->string != NULL)
		lwc_string_unref(v->string);
	free(v->settings);
	alternates_free(v->alternates);
	font_value_clear(v);
}

/** Read `bit`'s value off the style (initial if unset). Borrowed refs. */
static void font_get(const css_computed_style *s, uint16_t bit,
		struct font_value *v)
{
	const css_computed_rare *r = s->rare;

	font_value_clear(v);
	if (!font_is_set(s, bit))
		return;

	switch (bit) {
	case FS_SIZE_ADJUST:
		v->type = r->fsa_type;
		v->metric = r->fsa_metric;
		v->from_font = r->fsa_from_font;
		v->number = r->fsa_value;
		break;
	case FS_LIGATURES: v->bits = r->fv_ligatures; break;
	case FS_NUMERIC: v->bits = r->fv_numeric; break;
	case FS_EAST_ASIAN: v->bits = r->fv_east_asian; break;
	case FS_ALTERNATES: v->alternates = r->font_variant_alternates; break;
	case FS_FEATURE: v->settings = r->font_feature_settings; break;
	case FS_VARIATION: v->settings = r->font_variation_settings; break;
	case FS_LANGUAGE: v->string = r->font_language_override; break;
	case FS_PALETTE:
		v->type = r->font_palette_type;
		v->string = r->font_palette_name;
		break;
	}
}

static bool font_value_is_initial(uint16_t bit, const struct font_value *v)
{
	switch (bit) {
	case FS_SIZE_ADJUST: return v->type != CSS_FONT_SIZE_ADJUST_SET;
	case FS_LIGATURES:
	case FS_NUMERIC:
	case FS_EAST_ASIAN: return v->bits == 0;
	case FS_ALTERNATES: return v->alternates == NULL;
	case FS_FEATURE:
	case FS_VARIATION: return v->settings == NULL;
	case FS_LANGUAGE: return v->string == NULL;
	case FS_PALETTE: return v->type == CSS_FONT_PALETTE_NORMAL;
	}
	return true;
}

/**
 * Store `v` (ownership of its references passes here) as the element's
 * own value of `bit`. The initial value on a block-less style stores
 * nothing, which is what keeps blocks rare.
 */
static css_error font_set(css_computed_style *s, uint16_t bit,
		struct font_value *v, bool explicit)
{
	css_computed_rare *r;

	/* Copying the initial value into a block-less style stores nothing:
	 * "unset" and "set to initial" read the same, and so do their
	 * descendants. A declaration is different -- `font-variant-ligatures:
	 * normal` on a child whose parent set `none` must NOT inherit the
	 * parent's value, so an explicit initial is recorded. */
	if (explicit == false && s->rare == NULL &&
			font_value_is_initial(bit, v)) {
		font_value_release(v);
		return CSS_OK;
	}

	r = font_mark(s, bit, false);
	if (r == NULL) {
		font_value_release(v);
		return CSS_NOMEM;
	}

	switch (bit) {
	case FS_SIZE_ADJUST:
		r->fsa_type = v->type;
		r->fsa_metric = v->metric;
		r->fsa_from_font = v->from_font;
		r->fsa_value = v->number;
		break;
	case FS_LIGATURES: r->fv_ligatures = v->bits; break;
	case FS_NUMERIC: r->fv_numeric = (uint8_t) v->bits; break;
	case FS_EAST_ASIAN: r->fv_east_asian = (uint8_t) v->bits; break;
	case FS_ALTERNATES:
		alternates_free(r->font_variant_alternates);
		r->font_variant_alternates = v->alternates;
		v->alternates = NULL;
		break;
	case FS_FEATURE:
		free(r->font_feature_settings);
		r->font_feature_settings = v->settings;
		v->settings = NULL;
		break;
	case FS_VARIATION:
		free(r->font_variation_settings);
		r->font_variation_settings = v->settings;
		v->settings = NULL;
		break;
	case FS_LANGUAGE:
		if (r->font_language_override != NULL)
			lwc_string_unref(r->font_language_override);
		r->font_language_override = v->string;
		v->string = NULL;
		break;
	case FS_PALETTE:
		if (r->font_palette_name != NULL)
			lwc_string_unref(r->font_palette_name);
		r->font_palette_type = v->type;
		r->font_palette_name = v->string;
		v->string = NULL;
		break;
	}

	font_value_release(v);

	return CSS_OK;
}

/** Copy `bit` from one style to another (initial when unset). */
static css_error font_copy(const css_computed_style *from,
		css_computed_style *to, uint16_t bit)
{
	struct font_value v;

	if (from == to)
		return CSS_OK;

	font_get(from, bit, &v);

	/* Take our own references for the store. */
	if (v.string != NULL)
		v.string = lwc_string_ref(v.string);
	if (v.settings != NULL) {
		v.settings = settings_dup(v.settings);
		if (v.settings == NULL)
			return CSS_NOMEM;
	}
	if (v.alternates != NULL) {
		v.alternates = alternates_dup(v.alternates);
		if (v.alternates == NULL)
			return CSS_NOMEM;
	}

	return font_set(to, bit, &v, false);
}

/* ---- bytecode readers ------------------------------------------------------- */

static css_error read_settings(css_style *style, css_font_settings **out)
{
	uint32_t n = *((uint32_t *) style->bytecode);
	css_font_settings *s;
	uint32_t i;

	advance_bytecode(style, sizeof(n));
	*out = NULL;
	if (n == 0)
		return CSS_OK;

	s = malloc(sizeof(*s) + (n - 1) * sizeof(s->e[0]));
	if (s == NULL)
		return CSS_NOMEM;
	s->n = n;
	for (i = 0; i < n; i++) {
		s->e[i].tag = *((uint32_t *) style->bytecode);
		advance_bytecode(style, sizeof(uint32_t));
		s->e[i].value = *((css_fixed *) style->bytecode);
		advance_bytecode(style, sizeof(css_fixed));
	}
	*out = s;

	return CSS_OK;
}

static css_error read_alternates(css_style *style, css_font_alternates **out)
{
	uint32_t flags = *((uint32_t *) style->bytecode);
	uint32_t n, i;
	css_font_alternates *a;
	css_error error = CSS_OK;

	advance_bytecode(style, sizeof(flags));
	n = *((uint32_t *) style->bytecode);
	advance_bytecode(style, sizeof(n));

	*out = NULL;
	if (n > 6)
		return CSS_INVALID;

	a = calloc(1, sizeof(*a) + (n > 0 ? n - 1 : 0) * sizeof(a->e[0]));
	if (a == NULL)
		return CSS_NOMEM;
	a->historical_forms = (flags & 1) != 0;
	a->n = 0;

	for (i = 0; i < n; i++) {
		uint32_t kind = *((uint32_t *) style->bytecode);
		uint32_t count, k;

		advance_bytecode(style, sizeof(kind));
		count = *((uint32_t *) style->bytecode);
		advance_bytecode(style, sizeof(count));

		a->e[i].kind = (uint8_t) kind;
		a->e[i].n = 0;
		for (k = 0; k < count; k++) {
			uint32_t snumber = *((uint32_t *) style->bytecode);
			lwc_string *s = NULL;

			advance_bytecode(style, sizeof(snumber));
			if (k >= CSS_FONT_ALTERNATE_MAX_IDENTS)
				continue;	/* read past, keep the first few */
			error = css__stylesheet_string_get(style->sheet, snumber,
					&s);
			if (error != CSS_OK)
				break;
			a->e[i].idents[a->e[i].n++] = lwc_string_ref(s);
		}
		a->n++;
		if (error != CSS_OK)
			break;
	}

	if (error != CSS_OK) {
		alternates_free(a);
		return error;
	}

	*out = a;

	return CSS_OK;
}

/**
 * Decode the value of `bit` from the OPV and the words after it.
 */
static css_error font_read(uint32_t opv, css_style *style, uint16_t bit,
		struct font_value *v)
{
	uint16_t value = getValue(opv);
	css_error error = CSS_OK;

	font_value_clear(v);

	switch (bit) {
	case FS_SIZE_ADJUST:
		if (value & FONT_SIZE_ADJUST_SET) {
			v->type = CSS_FONT_SIZE_ADJUST_SET;
			v->metric = (uint8_t) (value & 0x7);
			v->from_font = (value & FONT_SIZE_ADJUST_FROM_FONT) != 0;
			if (v->from_font == 0) {
				v->number = *((css_fixed *) style->bytecode);
				advance_bytecode(style, sizeof(css_fixed));
			}
		} else {
			v->type = CSS_FONT_SIZE_ADJUST_NONE;
		}
		break;
	case FS_LIGATURES:
	case FS_NUMERIC:
	case FS_EAST_ASIAN:
		v->bits = value;
		break;
	case FS_ALTERNATES:
		if (value == FONT_VARIANT_ALTERNATES_SET)
			error = read_alternates(style, &v->alternates);
		break;
	case FS_FEATURE:
	case FS_VARIATION:
		if (value == FONT_SETTINGS_SET)
			error = read_settings(style, &v->settings);
		break;
	case FS_LANGUAGE:
		if (value == FONT_LANGUAGE_OVERRIDE_SET) {
			uint32_t snumber = *((uint32_t *) style->bytecode);
			lwc_string *s = NULL;

			advance_bytecode(style, sizeof(snumber));
			error = css__stylesheet_string_get(style->sheet, snumber,
					&s);
			if (error == CSS_OK)
				v->string = lwc_string_ref(s);
		}
		break;
	case FS_PALETTE:
		if (value == FONT_PALETTE_SET) {
			uint32_t snumber = *((uint32_t *) style->bytecode);
			lwc_string *s = NULL;

			advance_bytecode(style, sizeof(snumber));
			error = css__stylesheet_string_get(style->sheet, snumber,
					&s);
			if (error == CSS_OK) {
				v->type = CSS_FONT_PALETTE_NAMED;
				v->string = lwc_string_ref(s);
			}
		} else {
			v->type = (value == FONT_PALETTE_LIGHT) ?
					CSS_FONT_PALETTE_LIGHT :
				  (value == FONT_PALETTE_DARK) ?
					CSS_FONT_PALETTE_DARK :
					CSS_FONT_PALETTE_NORMAL;
		}
		break;
	}

	return error;
}

static css_error font_cascade(uint32_t opv, css_style *style,
		css_select_state *state, uint16_t bit)
{
	struct font_value v;
	css_error error = CSS_OK;

	font_value_clear(&v);

	if (hasFlagValue(opv) == false) {
		error = font_read(opv, style, bit, &v);
		if (error != CSS_OK)
			return error;
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		if (hasFlagValue(opv)) {
			/* inherit (or a defaulting keyword the fixup pass
			 * settles): a bit until compose. */
			font_value_release(&v);
			return font_mark(state->computed, bit, true) != NULL ?
					CSS_OK : CSS_NOMEM;
		}
		return font_set(state->computed, bit, &v, true);
	}

	font_value_release(&v);

	return CSS_OK;
}

static css_error font_initial(css_select_state *state, uint16_t bit)
{
	struct font_value v;

	font_value_clear(&v);

	/* Explicit: the root element, or an `initial` keyword; either way
	 * the value must not be inherited over. */
	if (bit == FS_SIZE_ADJUST)
		v.type = CSS_FONT_SIZE_ADJUST_NONE;

	return font_set(state->computed, bit, &v, true);
}

static css_error font_compose(const css_computed_style *parent,
		const css_computed_style *child, css_computed_style *result,
		uint16_t bit)
{
	/* Inherited: the child's own value if it has one, else the
	 * parent's. */
	return font_copy(font_is_set(child, bit) ? child : parent, result,
			bit);
}

#define FONT_PROP(ident, BIT)						\
css_error css__cascade_##ident(uint32_t opv, css_style *style,		\
		css_select_state *state)					\
{									\
	return font_cascade(opv, style, state, BIT);			\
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
	return font_initial(state, BIT);				\
}									\
css_error css__copy_##ident(const css_computed_style *from,		\
		css_computed_style *to)					\
{									\
	return font_copy(from, to, BIT);				\
}									\
css_error css__compose_##ident(const css_computed_style *parent,	\
		const css_computed_style *child,				\
		css_computed_style *result)					\
{									\
	return font_compose(parent, child, result, BIT);		\
}

FONT_PROP(font_size_adjust, FS_SIZE_ADJUST)
FONT_PROP(font_variant_ligatures, FS_LIGATURES)
FONT_PROP(font_variant_numeric, FS_NUMERIC)
FONT_PROP(font_variant_east_asian, FS_EAST_ASIAN)
FONT_PROP(font_variant_alternates, FS_ALTERNATES)
FONT_PROP(font_feature_settings, FS_FEATURE)
FONT_PROP(font_variation_settings, FS_VARIATION)
FONT_PROP(font_language_override, FS_LANGUAGE)
FONT_PROP(font_palette, FS_PALETTE)

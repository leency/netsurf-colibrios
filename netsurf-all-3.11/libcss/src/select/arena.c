/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 *
 * Copyright 2015 Michael Drake <tlsa@netsurf-browser.org>
 */

#include <string.h>

#include "select/arena.h"
#include "customprop.h"
#include "select/arena_hash.h"
#include "select/computed.h"

#define TU_SIZE 3037
#define TS_SIZE 5101

struct css_computed_style *table_s[TS_SIZE];


static inline uint32_t css__arena_hash_style(struct css_computed_style *s)
{
	uint32_t hash = css__arena_hash((const uint8_t *) &s->i, sizeof(s->i));

	/* Two styles that agree on every property but hold different custom
	 * properties are different styles: their descendants inherit
	 * different environments. */
	return hash ^ css__custom_props_hash(s->custom);
}


static inline bool arena__compare_computed_content_item(
		const struct css_computed_content_item *a,
		const struct css_computed_content_item *b)
{
	if (a == NULL && b == NULL) {
		return true;

	} else if (a == NULL || b == NULL) {
		return false;
	}

	if (a->type != b->type) {
		return false;
	}

	return memcmp(a, b, sizeof(struct css_computed_content_item)) == 0;
}


static inline bool arena__compare_css_computed_counter(
		const struct css_computed_counter *a,
		const struct css_computed_counter *b)
{
	bool match;

	if (a == NULL && b == NULL) {
		return true;

	} else if (a == NULL || b == NULL) {
		return false;
	}

	if (a->value == b->value &&
			lwc_string_isequal(a->name, b->name,
					&match) == lwc_error_ok &&
			match == true) {
		return true;
	}

	return false;
}

static inline bool arena__compare_string_list(
		lwc_string **a,
		lwc_string **b)
{
	if (a == NULL && b == NULL) {
		return true;

	} else if (a == NULL || b == NULL) {
		return false;
	}

	while (*a != NULL && *b != NULL) {
		bool match;

		if (lwc_string_isequal(*a, *b, &match) != lwc_error_ok ||
				match == false) {
			return false;
		}

		a++;
		b++;
	}

	if (*a != *b) {
		return false;
	}

	return true;
}


/* Transform lists hold only numbers and unit tags, so equality is a plain
 * comparison of the items up to and including the terminator. Without this
 * the interning pool would merge two styles whose only difference is the
 * transform, since the pointer lives outside the memcmp'ed `i` block. */
static inline bool arena__compare_transform(
		const css_computed_transform_item *a,
		const css_computed_transform_item *b)
{
	if (a == b)
		return true;

	if (a == NULL || b == NULL)
		return false;

	while (a->type != CSS_TRANSFORM_FN_END &&
			b->type != CSS_TRANSFORM_FN_END) {
		if (memcmp(a, b, sizeof(*a)) != 0)
			return false;
		a++;
		b++;
	}

	return a->type == b->type;
}


/* Animation lists live outside the memcmp'ed `i` block, and nothing in the
 * bits records them at all, so without this two elements running different
 * animations would intern as one style and come to rest on each other's
 * keyframes. Names are lwc-interned, so their pointers compare them. */
static inline bool arena__compare_animations(
		const css_computed_animation_list *a,
		const css_computed_animation_list *b)
{
	uint32_t i;

	if (a == b)
		return true;

	if (a == NULL || b == NULL)
		return false;

	if (a->n_rows != b->n_rows || a->n_name != b->n_name ||
			a->n_direction != b->n_direction ||
			a->n_fill_mode != b->n_fill_mode ||
			a->n_play_state != b->n_play_state ||
			a->n_iteration_count != b->n_iteration_count ||
			a->n_duration != b->n_duration ||
			a->n_delay != b->n_delay || a->n_timing != b->n_timing)
		return false;

	for (i = 0; i < a->n_rows; i++) {
		if (memcmp(&a->items[i], &b->items[i],
				sizeof(a->items[i])) != 0)
			return false;
	}

	return true;
}


/* Track lists live outside the memcmp'ed `i` block too, and the bits there
 * record only none-vs-set: without this, `repeat(3, 1fr)` and `1fr 1fr`
 * interned as the same style and the second element laid out with the first
 * one's tracks. */
/* Layer lists live outside the memcmp'ed `i` block, and the bits there say
 * only whether there are extra layers at all: without this, two styles
 * differing only in their second background image would intern as one. The
 * image strings are lwc-interned, so comparing the pointers compares them. */
static inline bool arena__compare_bg_layers(
		const css_computed_bg_layer *a,
		const css_computed_bg_layer *b)
{
	if (a == b)
		return true;

	if (a == NULL || b == NULL)
		return false;

	while (a->set != 0 && b->set != 0) {
		if (a->set != b->set ||
				a->image != b->image ||
				a->image_type != b->image_type ||
				a->repeat != b->repeat ||
				a->attachment != b->attachment ||
				a->size_type != b->size_type ||
				a->clip != b->clip ||
				a->position_a != b->position_a ||
				a->position_b != b->position_b ||
				a->position_unit_a != b->position_unit_a ||
				a->position_unit_b != b->position_unit_b ||
				a->size_a != b->size_a ||
				a->size_b != b->size_b ||
				a->size_unit_a != b->size_unit_a ||
				a->size_unit_b != b->size_unit_b)
			return false;
		a++;
		b++;
	}

	return a->set == b->set;
}


static inline bool arena__compare_grid_tracks(
		const css_computed_grid_track *a,
		const css_computed_grid_track *b)
{
	if (a == b)
		return true;

	if (a == NULL || b == NULL)
		return false;

	while (a->min_type != CSS_GRID_TRACK_END &&
			b->min_type != CSS_GRID_TRACK_END) {
		if (memcmp(a, b, sizeof(*a)) != 0)
			return false;
		a++;
		b++;
	}

	/* The terminator is not just a marker: it carries the name of the
	 * line after the last track. lwc strings are interned, so comparing
	 * the pointers is comparing the names. */
	return a->min_type == b->min_type && a->name == b->name;
}


static inline bool arena__compare_grid_areas(
		const css_computed_grid_areas *a,
		const css_computed_grid_areas *b)
{
	uint32_t i;

	if (a == b)
		return true;

	if (a == NULL || b == NULL)
		return false;

	if (a->n_rows != b->n_rows || a->n_cols != b->n_cols)
		return false;

	for (i = 0; i < a->n_rows * a->n_cols; i++) {
		bool match;

		if (a->names[i] == b->names[i])
			continue;
		if (a->names[i] == NULL || b->names[i] == NULL)
			return false;
		if (lwc_string_isequal(a->names[i], b->names[i], &match) !=
				lwc_error_ok || match == false)
			return false;
	}

	return true;
}


static inline bool css__arena_style_is_equal_x(
		const struct css_computed_style *a,
		const struct css_computed_style *b,
		bool custom)
{
	if (memcmp(&a->i, &b->i, sizeof(struct css_computed_style_i)) != 0) {
		return false;
	}

	if (!arena__compare_bg_layers(a->bg_layers, b->bg_layers)) {
		return false;
	}

	if (!arena__compare_string_list(
			a->font_family,
			b->font_family)) {
		return false;
	}

	if (!arena__compare_css_computed_counter(
			a->counter_increment,
			b->counter_increment)) {
		return false;
	}

	if (!arena__compare_css_computed_counter(
			a->counter_reset,
			b->counter_reset)) {
		return false;
	}

	if (!arena__compare_computed_content_item(
			a->content,
			b->content)) {
		return false;
	}

	if (!arena__compare_string_list(
			a->cursor,
			b->cursor)) {
		return false;
	}

	if (!arena__compare_string_list(
			a->quotes,
			b->quotes)) {
		return false;
	}

	if (!arena__compare_transform(a->transform, b->transform)) {
		return false;
	}

	if (!arena__compare_animations(a->animation, b->animation)) {
		return false;
	}

	if (!arena__compare_grid_tracks(a->grid_template_columns,
			b->grid_template_columns) ||
			!arena__compare_grid_tracks(a->grid_template_rows,
				b->grid_template_rows) ||
			!arena__compare_grid_tracks(a->grid_auto_columns,
				b->grid_auto_columns) ||
			!arena__compare_grid_tracks(a->grid_auto_rows,
				b->grid_auto_rows)) {
		return false;
	}

	if (!arena__compare_grid_areas(a->grid_template_areas,
			b->grid_template_areas)) {
		return false;
	}

	{
		int side;

		for (side = 0; side < CSS_GRID_LINE_N_SIDES; side++) {
			lwc_string *an = a->grid_line_name[side];
			lwc_string *bn = b->grid_line_name[side];
			bool match;

			if (an == bn)
				continue;
			if (an == NULL || bn == NULL)
				return false;
			if (lwc_string_isequal(an, bn, &match) !=
					lwc_error_ok || match == false)
				return false;
		}
	}

	if (custom && !css__custom_props_equal(a->custom, b->custom)) {
		return false;
	}

	if (!css__rare_equal(a->rare, b->rare)) {
		return false;
	}

	return true;
}

static inline bool css__arena_style_is_equal(
		struct css_computed_style *a,
		struct css_computed_style *b)
{
	return css__arena_style_is_equal_x(a, b, true);
}

/* Exported function, documented in libcss/computed.h */
bool css_computed_style_equal_but_custom(const css_computed_style *a,
		const css_computed_style *b)
{
	if (a == NULL || b == NULL)
		return (a == b);
	return css__arena_style_is_equal_x(a, b, false);
}


/* Internally exported function, documented in src/select/arena.h */
css_error css__arena_intern_style(struct css_computed_style **style)
{
	struct css_computed_style *s = *style;
	uint32_t hash, index;

	/* Don't try to intern an already-interned computed style */
	if (s->count != 0) {
		return CSS_BADPARM;
	}

	/* Need to intern the style block */
	hash = css__arena_hash_style(s);
	index = hash % TS_SIZE;
	s->bin = index;

	if (table_s[index] == NULL) {
		/* Can just insert */
		table_s[index] = s;
		s->count = 1;
	} else {
		/* Check for existing */
		struct css_computed_style *l = table_s[index];
		struct css_computed_style *existing = NULL;

		do {
			if (css__arena_style_is_equal(l, s)) {
				existing = l;
				break;
			}
			l = l->next;
		} while (l != NULL);

		if (existing != NULL) {
			css_computed_style_destroy(s);
			existing->count++;
			*style = existing;
		} else {
			/* Add to list */
			s->next = table_s[index];
			table_s[index] = s;
			s->count = 1;
		}
	}

	return CSS_OK;
}


/* Internally exported function, documented in src/select/arena.h */
enum css_error css__arena_remove_style(struct css_computed_style *style)
{
	uint32_t index = style->bin;

	if (table_s[index] == NULL) {
		return CSS_BADPARM;

	} else {
		/* Check for existing */
		struct css_computed_style *l = table_s[index];
		struct css_computed_style *existing = NULL;
		struct css_computed_style *prev = NULL;

		do {
			if (css__arena_style_is_equal(l, style)) {
				existing = l;
				break;
			}
			prev = l;
			l = l->next;
		} while (l != NULL);

		if (existing != NULL) {
			if (prev != NULL) {
				prev->next = existing->next;
			} else {
				table_s[index] = existing->next;
			}
		} else {
			return CSS_BADPARM;
		}
	}

	return CSS_OK;
}

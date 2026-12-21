/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2009 John-Mark Bell <jmb@netsurf-browser.org>
 */

#include <string.h>

#include "customprop.h"
#include "select/arena.h"
#include "select/computed.h"
#include "select/dispatch.h"
#include "select/propget.h"
#include "select/propset.h"
#include "select/properties/properties.h"
#include "calc.h"
#include "select/unit.h"
#include "utils/utils.h"

static css_error compute_absolute_color(css_computed_style *style,
		uint8_t (*get)(const css_computed_style *style,
				css_color *color),
		css_error (*set)(css_computed_style *style,
				uint8_t type, css_color color));
static css_error compute_border_colors(css_computed_style *style);

static css_error compute_absolute_border_width(css_computed_style *style,
		const css_hint_length *ex_size,
		const css_unit_ctx *unit_ctx);
static css_error compute_absolute_border_side_width(css_computed_style *style,
		const css_hint_length *ex_size,
		const css_unit_ctx *unit_ctx,
		uint8_t (*get)(const css_computed_style *style,
				css_fixed *len, css_unit *unit),
		css_error (*set)(css_computed_style *style, uint8_t type,
				css_fixed len, css_unit unit));
static css_error compute_absolute_sides(css_computed_style *style,
		const css_hint_length *ex_size,
		const css_unit_ctx *unit_ctx);
static css_error compute_absolute_clip(css_computed_style *style,
		const css_hint_length *ex_size,
		const css_unit_ctx *unit_ctx);
static css_error compute_absolute_line_height(css_computed_style *style,
		const css_hint_length *ex_size,
		const css_unit_ctx *unit_ctx);
static css_error compute_absolute_margins(css_computed_style *style,
		const css_hint_length *ex_size,
		const css_unit_ctx *unit_ctx);
static css_error compute_absolute_padding(css_computed_style *style,
		const css_hint_length *ex_size,
		const css_unit_ctx *unit_ctx);
static css_error compute_absolute_vertical_align(css_computed_style *style,
		const css_hint_length *ex_size,
		const css_unit_ctx *unit_ctx);
static css_error compute_absolute_length(css_computed_style *style,
		const css_hint_length *ex_size,
		const css_unit_ctx *unit_ctx,
		uint8_t (*get)(const css_computed_style *style,
				css_fixed *len, css_unit *unit),
		css_error (*set)(css_computed_style *style, uint8_t type,
				css_fixed len, css_unit unit));
static css_error compute_absolute_length_pair(css_computed_style *style,
		const css_hint_length *ex_size,
		const css_unit_ctx *unit_ctx,
		uint8_t (*get)(const css_computed_style *style,
				css_fixed *len1, css_unit *unit1,
				css_fixed *len2, css_unit *unit2),
		css_error (*set)(css_computed_style *style, uint8_t type,
				css_fixed len1, css_unit unit1,
				css_fixed len2, css_unit unit2));


/**
 * Resolve a calc() value, if this is one.
 *
 * Relative units inside the expression are converted here, where the
 * element's own font size is final and the viewport is known, so that no
 * calc() is left in the style the client sees.
 *
 * \param style     Style the value belongs to
 * \param unit_ctx  Unit conversion context
 * \param length    Length to inspect and update
 * \param unit      Unit to inspect and update
 */
static void compute_calc(const css_computed_style *style,
		const css_unit_ctx *unit_ctx,
		css_fixed *length, css_unit *unit)
{
	css_fixed px = 0, pct = 0;
	bool cqw = false;
	uint32_t index;

	if (*unit != CSS_UNIT_CALC)
		return;

	/* A comparison whose outcome depends on the percentage has to reach
	 * layout intact; all it can lose here are its relative units. */
	if (css__calc_specialise((uint32_t) *length, style, unit_ctx,
			&index, &cqw) == CSS_OK && index != 0) {
		*length = (css_fixed) index;
		*unit = cqw ? CSS_UNIT_CALC_CQW : CSS_UNIT_CALC;
		return;
	}

	if (css__calc_resolve((uint32_t) *length, style, unit_ctx,
			&px, &pct, &cqw) != CSS_OK) {
		*length = 0;
		*unit = CSS_UNIT_PX;
		return;
	}

	if (pct == 0) {
		*length = px;
		*unit = CSS_UNIT_PX;
		return;
	}

	if (px == 0) {
		*length = pct;
		*unit = cqw ? CSS_UNIT_CQW : CSS_UNIT_PCT;
		return;
	}

	/* A length plus a percentage. Both parts are as resolved as they can
	 * be here; the pair travels on under CSS_UNIT_CALC for layout to
	 * finish once it knows what the percentage is of. */
	if (css__calc_intern_pair(px, pct, &index) != CSS_OK) {
		*length = px;
		*unit = CSS_UNIT_PX;
		return;
	}

	*length = (css_fixed) index;
	*unit = cqw ? CSS_UNIT_CALC_CQW : CSS_UNIT_CALC;
}

/**
 * Create a computed style
 *
 * \param result  Pointer to location to receive result
 * \return CSS_OK on success,
 *         CSS_NOMEM on memory exhaustion,
 *         CSS_BADPARM on bad parameters.
 */
css_error css__computed_style_create(css_computed_style **result)
{
	css_computed_style *s;

	if (result == NULL)
		return CSS_BADPARM;

	s = calloc(sizeof(css_computed_style), 1);
	if (s == NULL)
		return CSS_NOMEM;

	s->bin = UINT32_MAX;
	*result = s;

	return CSS_OK;
}

/**
 * Destroy a computed style
 *
 * \param style  Style to destroy
 * \return CSS_OK on success, appropriate error otherwise
 */
/* exported function documented in libcss/computed.h */
css_error css_computed_custom_property(const css_computed_style *style,
		lwc_string *name, char **value)
{
	const css_custom_blob *blob;

	if (style == NULL || name == NULL || value == NULL)
		return CSS_BADPARM;

	*value = NULL;

	/* The environment is already the cascaded, inherited one -- select
	 * builds it per element -- so a miss here is a genuine absence and
	 * needs no walk up the tree. CSS_CUSTOM_INHERIT cannot survive into a
	 * computed style for the same reason. */
	blob = css__custom_props_get(style->custom, name);
	if (blob == NULL || blob == CSS_CUSTOM_INHERIT)
		return CSS_OK;

	*value = css__custom_blob_text(blob);
	if (*value == NULL)
		return CSS_NOMEM;

	return CSS_OK;
}

/* exported function documented in libcss/computed.h */
bool css_computed_style_same_custom(const css_computed_style *a,
		const css_computed_style *b)
{
	if (a == NULL || b == NULL)
		return (a == b);

	/* Custom-property environments are interned, so two elements with
	 * the same set share one allocation. */
	return (a->custom == b->custom);
}

/* Internally exported function, documented in select/computed.h */
void css__grid_areas_destroy(css_computed_grid_areas *areas)
{
	uint32_t i;

	if (areas == NULL)
		return;

	if (areas->names != NULL) {
		for (i = 0; i < areas->n_rows * areas->n_cols; i++) {
			if (areas->names[i] != NULL)
				lwc_string_unref(areas->names[i]);
		}
		free(areas->names);
	}

	free(areas);
}

/* Internally exported function, documented in select/computed.h */
css_error css__grid_areas_clone(const css_computed_grid_areas *from,
		css_computed_grid_areas **to)
{
	css_computed_grid_areas *copy;
	uint32_t n, i;

	*to = NULL;

	if (from == NULL)
		return CSS_OK;

	copy = calloc(1, sizeof(*copy));
	if (copy == NULL)
		return CSS_NOMEM;

	copy->n_rows = from->n_rows;
	copy->n_cols = from->n_cols;
	n = from->n_rows * from->n_cols;

	if (n > 0) {
		copy->names = calloc(n, sizeof(*copy->names));
		if (copy->names == NULL) {
			free(copy);
			return CSS_NOMEM;
		}
		for (i = 0; i < n; i++) {
			copy->names[i] = from->names[i] == NULL ? NULL :
					lwc_string_ref(from->names[i]);
		}
	}

	*to = copy;
	return CSS_OK;
}

/* See computed.h: the hunting hook, disabled unless a frontend installs a
 * reporter. Lives here so every build of the library links, hook user or
 * not. */
void (*css__style_hazard)(const void *style, uint32_t count,
		const char *what, void *caller) = NULL;

css_computed_style *css_computed_style_ref(css_computed_style *style)
{
	return css__computed_style_ref(style);
}

css_error css_computed_style_destroy(css_computed_style *style)
{
	uint32_t i;

	if (style == NULL)
		return CSS_BADPARM;

	if (css__style_hazard != NULL &&
			css__style_count_impossible(style->count)) {
		css__style_hazard(style, style->count, "destroy",
				__builtin_return_address(0));
	}

	if (style->count > 1) {
		style->count--;
		return CSS_OK;

	} else if (style->count == 1) {
		/* A failed removal means this interned style is NOT in its
		 * arena bin: either it was unlinked before (an over-release
		 * elsewhere already took it out), or its CONTENT changed
		 * since interning, so the equality walk no longer recognises
		 * it. Freeing it regardless leaves a dangling style linked in
		 * the arena chain, and the next intern or removal in that bin
		 * walks -- and writes -- through freed memory. That is heap
		 * corruption deferred to an innocent caller, which is exactly
		 * the crash family being hunted (bing, 2026-08-13). Report at
		 * the moment of the miss and LEAK the style: a leak is
		 * recoverable, a poisoned arena chain is not. */
		if (css__arena_remove_style(style) != CSS_OK) {
			if (css__style_hazard != NULL) {
				css__style_hazard(style, style->count,
					"arena-remove-miss",
					__builtin_return_address(0));
			}
			return CSS_OK;
		}
	}

	if (style->counter_increment != NULL) {
		css_computed_counter *c;

		for (c = style->counter_increment; c->name != NULL; c++) {
			lwc_string_unref(c->name);
		}

		free(style->counter_increment);
	}

	if (style->counter_reset != NULL) {
		css_computed_counter *c;

		for (c = style->counter_reset; c->name != NULL; c++) {
			lwc_string_unref(c->name);
		}

		free(style->counter_reset);
	}

	if (style->cursor != NULL) {
		lwc_string **s;

		for (s = style->cursor; *s != NULL; s++) {
			lwc_string_unref(*s);
		}

		free(style->cursor);
	}

	if (style->content != NULL) {
		css_computed_content_item *c;

		for (c = style->content;
				c->type != CSS_COMPUTED_CONTENT_NONE;
				c++) {
			switch (c->type) {
			case CSS_COMPUTED_CONTENT_STRING:
				lwc_string_unref(c->data.string);
				break;
			case CSS_COMPUTED_CONTENT_URI:
				lwc_string_unref(c->data.uri);
				break;
			case CSS_COMPUTED_CONTENT_ATTR:
				lwc_string_unref(c->data.attr);
				break;
			case CSS_COMPUTED_CONTENT_COUNTER:
				lwc_string_unref(c->data.counter.name);
				break;
			case CSS_COMPUTED_CONTENT_COUNTERS:
				lwc_string_unref(c->data.counters.name);
				lwc_string_unref(c->data.counters.sep);
				break;
			default:
				break;
			}
		}

		free(style->content);
	}

	if (style->font_family != NULL) {
		lwc_string **s;

		for (s = style->font_family; *s != NULL; s++) {
			lwc_string_unref(*s);
		}

		free(style->font_family);
	}

	if (style->quotes != NULL) {
		lwc_string **s;

		for (s = style->quotes; *s != NULL; s++) {
			lwc_string_unref(*s);
		}

		free(style->quotes);
	}

	if (style->i.list_style_image != NULL)
		lwc_string_unref(style->i.list_style_image);

	if (style->i.background_image != NULL)
		lwc_string_unref(style->i.background_image);

	if (style->i.mask_image != NULL)
		lwc_string_unref(style->i.mask_image);

	if (style->transform != NULL)
		free(style->transform);

	css__rare_destroy(style->rare);

	css__bg_layers_destroy(style->bg_layers);

	css__animation_list_destroy(style->animation);

	css__grid_tracks_destroy(style->grid_template_columns);
	css__grid_tracks_destroy(style->grid_template_rows);
	css__grid_tracks_destroy(style->grid_auto_columns);
	css__grid_tracks_destroy(style->grid_auto_rows);

	css__grid_areas_destroy(style->grid_template_areas);

	for (i = 0; i < CSS_GRID_LINE_N_SIDES; i++) {
		if (style->grid_line_name[i] != NULL)
			lwc_string_unref(style->grid_line_name[i]);
	}

	css__custom_props_unref(style->custom);

	free(style);

	return CSS_OK;
}

/**
 * Populate a blank computed style with Initial values
 *
 * \param style    Computed style to populate
 * \param handler  Dispatch table of handler functions
 * \param pw       Client-specific private data for handler functions
 * \return CSS_OK on success.
 */
css_error css__computed_style_initialise(css_computed_style *style,
		css_select_handler *handler, void *pw)
{
	css_select_state state;
	uint32_t i;
	css_error error;

	if (style == NULL)
		return CSS_BADPARM;

	state.node = NULL;
	state.media = NULL;
	state.results = NULL;
	state.computed = style;
	state.handler = handler;
	state.pw = pw;

	for (i = 0; i < CSS_N_PROPERTIES; i++) {
		/* No need to initialise anything other than the normal
		 * properties -- the others are handled by the accessors */
		if (prop_dispatch[i].inherited == false) {
			error = prop_dispatch[i].initial(&state);
			if (error != CSS_OK)
				return error;
		}
	}

	return CSS_OK;
}

/**
 * Clone a computed style
 *
 * \param orig       Style to copy
 * \param clone_out  Returns cloned style on success
 * \return CSS_OK on success.
 */
css_error css__computed_style_clone(
		const css_computed_style *orig,
		css_computed_style **clone_out)
{
	css_error error;
	css_computed_style *clone;

	error = css__computed_style_create(&clone);
	if (error != CSS_OK) {
		return error;
	}

	for (size_t i = 0; i < CSS_N_PROPERTIES; i++) {
		error = prop_dispatch[i].copy(orig, clone);
		if (error != CSS_OK) {
			css_computed_style_destroy(clone);
			return error;
		}
	}

	clone->custom = css__custom_props_ref(orig->custom);

	*clone_out = clone;
	return CSS_OK;
}

/**
 * Compose two computed styles
 *
 * \param parent             Parent style
 * \param child              Child style
 * \param compute_font_size  Function to compute an absolute font size
 * \param pw                 Client data for compute_font_size
 * \param result             Updated to point to new composed style
 *                           Ownership passed to client.
 * \return CSS_OK on success, appropriate error otherwise.
 *
 * \pre \a parent is a fully composed style (thus has no inherited properties)
 */
css_error css_computed_style_compose(
		const css_computed_style *restrict parent,
		const css_computed_style *restrict child,
		const css_unit_ctx *unit_ctx,
		css_computed_style **restrict result)
{
	css_computed_style *composed;
	css_error error;
	size_t i;

	/* Memoising this on (parent, child, unit_ctx) was tried and removed.
	 * The key is sound -- both styles arrive arena-interned, so pointer
	 * equality is style equality, and a run on seznam.cz took 10762
	 * compositions down to 1022 with zero disagreements against a real
	 * composition. It bought nothing: composition is 7.8% of selection
	 * and 2% of the browser's cycles, so the whole prize was under the
	 * run-to-run noise, and the table had to pin several thousand styles
	 * in memory to collect it. Selection's cost is in matching and the
	 * cascade, not here.
	 */

	/* TODO:
	 *   Make this function take a composition context, to allow us
	 *   to avoid the churn of unnecesaraly allocating and freeing
	 *   the memory to compose styles into.
	 */
	error = css__computed_style_create(&composed);
	if (error != CSS_OK) {
		return error;
	}

	/* Iterate through the properties */
	for (i = 0; i < CSS_N_PROPERTIES; i++) {
		/* Compose the property */
		error = prop_dispatch[i].compose(parent, child, composed);
		if (error != CSS_OK)
			break;
	}

	/* Custom properties were inherited during selection -- the child's
	 * environment already holds everything it took from its parent -- so
	 * composition just carries it over. A style with none of its own
	 * (an anonymous box, say) takes its parent's. */
	composed->custom = css__custom_props_ref(child->custom != NULL ?
			child->custom :
			(parent != NULL ? parent->custom : NULL));

	/* Finally, compute absolute values for everything */
	error = css__compute_absolute_values(parent, composed, unit_ctx);
	if (error != CSS_OK) {
		return error;
	}

	*result = composed;
	return css__arena_intern_style(result);
}

/******************************************************************************
 * Property accessors                                                         *
 ******************************************************************************/


uint8_t css_computed_letter_spacing(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	return get_letter_spacing(style, length, unit);
}

uint8_t css_computed_outline_color(const css_computed_style *style,
		css_color *color)
{
	return get_outline_color(style, color);
}

uint8_t css_computed_outline_width(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	/* This property is in the uncommon block, so we need to handle
	 * absolute value calculation for initial value (medium) here. */
	if (get_outline_width(style, length, unit) == CSS_BORDER_WIDTH_MEDIUM) {
		*length = INTTOFIX(2);
		*unit = CSS_UNIT_PX;
	}

	return CSS_BORDER_WIDTH_WIDTH;
}

uint8_t css_computed_border_spacing(const css_computed_style *style,
		css_fixed *hlength, css_unit *hunit,
		css_fixed *vlength, css_unit *vunit)
{
	return get_border_spacing(style, hlength, hunit, vlength, vunit);
}

uint8_t css_computed_border_top_left_radius(const css_computed_style *style,
		css_fixed *hlength, css_unit *hunit,
		css_fixed *vlength, css_unit *vunit)
{
	return get_border_top_left_radius(style, hlength, hunit, vlength, vunit);
}

uint8_t css_computed_border_top_right_radius(const css_computed_style *style,
		css_fixed *hlength, css_unit *hunit,
		css_fixed *vlength, css_unit *vunit)
{
	return get_border_top_right_radius(style, hlength, hunit, vlength, vunit);
}

uint8_t css_computed_border_bottom_right_radius(const css_computed_style *style,
		css_fixed *hlength, css_unit *hunit,
		css_fixed *vlength, css_unit *vunit)
{
	return get_border_bottom_right_radius(style, hlength, hunit, vlength, vunit);
}

uint8_t css_computed_border_bottom_left_radius(const css_computed_style *style,
		css_fixed *hlength, css_unit *hunit,
		css_fixed *vlength, css_unit *vunit)
{
	return get_border_bottom_left_radius(style, hlength, hunit, vlength, vunit);
}

uint8_t css_computed_word_spacing(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	return get_word_spacing(style, length, unit);
}

uint8_t css_computed_writing_mode(const css_computed_style *style)
{
	return get_writing_mode(style);
}

uint8_t css_computed_counter_increment(const css_computed_style *style,
		const css_computed_counter **counters)
{
	return get_counter_increment(style, counters);
}

uint8_t css_computed_counter_reset(const css_computed_style *style,
		const css_computed_counter **counters)
{
	return get_counter_reset(style, counters);
}

uint8_t css_computed_cursor(const css_computed_style *style,
		lwc_string ***urls)
{
	return get_cursor(style, urls);
}

uint8_t css_computed_clip(const css_computed_style *style,
		css_computed_clip_rect *rect)
{
	return get_clip(style, rect);
}

uint8_t css_computed_content(const css_computed_style *style,
		const css_computed_content_item **content)
{
	return get_content(style, content);
}

uint8_t css_computed_vertical_align(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	return get_vertical_align(style, length, unit);
}

uint8_t css_computed_font_size(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	return get_font_size(style, length, unit);
}

uint8_t css_computed_border_top_width(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	return get_border_top_width(style, length, unit);
}

uint8_t css_computed_border_right_width(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	return get_border_right_width(style, length, unit);
}

uint8_t css_computed_border_bottom_width(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	return get_border_bottom_width(style, length, unit);
}

uint8_t css_computed_border_left_width(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	return get_border_left_width(style, length, unit);
}

uint8_t css_computed_background_image(const css_computed_style *style,
		lwc_string **url)
{
	return get_background_image(style, url);
}

uint32_t css_computed_box_shadow(const css_computed_style *style)
{
	return get_box_shadow(style);
}

uint32_t css_computed_background_gradient(const css_computed_style *style)
{
	return get_background_gradient(style);
}

uint32_t css_computed_border_gradient(const css_computed_style *style)
{
	return get_border_gradient(style);
}

uint8_t css_computed_mask_image(const css_computed_style *style,
		lwc_string **url)
{
	return get_mask_image(style, url);
}

/* exported function documented in libcss/computed.h */
bool css_computed_style_is_live(const css_computed_style *style,
		uint32_t *count_out)
{
	if (count_out != NULL) {
		*count_out = 0;
	}

	if (style == NULL) {
		return false;
	}

	/* The block comes from malloc, so it is at least pointer aligned.
	 * Checked first because everything below dereferences. */
	if ((((uintptr_t) style) & (sizeof(void *) - 1)) != 0) {
		return false;
	}

	if (count_out != NULL) {
		*count_out = style->count;
	}

	/* A style a consumer can be holding has been referenced at least
	 * once. Zero means either "freed and not yet reused" or "still being
	 * built and not yet interned" -- and the second never escapes into a
	 * box tree, so for a consumer the two are the same answer. */
	if (style->count == 0 || css__style_count_impossible(style->count)) {
		return false;
	}

	return true;
}

uint8_t css_computed_transform(const css_computed_style *style,
		const css_computed_transform_item **items)
{
	return get_transform(style, items);
}

uint8_t css_computed_background_layers(const css_computed_style *style,
		const css_computed_bg_layer **layers)
{
	return get_background_layers(style, layers);
}

uint8_t css_computed_aspect_ratio(const css_computed_style *style,
		css_fixed *num, css_fixed *den)
{
	return get_aspect_ratio(style, num, den);
}

const css_computed_animation_list *css_computed_animations(
		const css_computed_style *style)
{
	if (style == NULL || style->animation == NULL ||
			style->animation->n_name == 0)
		return NULL;

	return style->animation;
}

uint32_t css_computed_animation_count(const css_computed_animation_list *list)
{
	/* CSS Animations 1, §4: the length of animation-name is the number of
	 * animations, whatever the other longhands say. */
	return (list != NULL) ? list->n_name : 0;
}

/* The other four columns repeat to fill that length; a column with no items
 * at all reads as its initial value on every row, which is what the rows
 * beyond it were initialised to. */
lwc_string *css_computed_animation_name_at(
		const css_computed_animation_list *list, uint32_t n)
{
	if (list == NULL || n >= list->n_name)
		return NULL;

	return list->items[n].name;
}

uint8_t css_computed_animation_direction_at(
		const css_computed_animation_list *list, uint32_t n)
{
	if (list == NULL || list->n_direction == 0)
		return CSS_ANIM_DIRECTION_NORMAL;

	return list->items[n % list->n_direction].direction;
}

uint8_t css_computed_animation_fill_mode_at(
		const css_computed_animation_list *list, uint32_t n)
{
	if (list == NULL || list->n_fill_mode == 0)
		return CSS_ANIM_FILL_MODE_NONE;

	return list->items[n % list->n_fill_mode].fill_mode;
}

uint8_t css_computed_animation_play_state_at(
		const css_computed_animation_list *list, uint32_t n)
{
	if (list == NULL || list->n_play_state == 0)
		return CSS_ANIM_PLAY_STATE_RUNNING;

	return list->items[n % list->n_play_state].play_state;
}

css_fixed css_computed_animation_iteration_count_at(
		const css_computed_animation_list *list, uint32_t n)
{
	if (list == NULL || list->n_iteration_count == 0)
		return INTTOFIX(1);

	return list->items[n % list->n_iteration_count].iteration_count;
}

uint8_t css_computed_pointer_events(const css_computed_style *style)
{
	return get_pointer_events(style);
}

uint8_t css_computed_appearance(const css_computed_style *style)
{
	return get_appearance(style);
}

uint8_t css_computed_background_clip(const css_computed_style *style)
{
	return get_background_clip(style);
}

uint8_t css_computed_background_origin(const css_computed_style *style)
{
	return get_background_origin(style);
}

uint8_t css_computed_scroll_snap_type(const css_computed_style *style,
		uint8_t *strictness)
{
	if (strictness != NULL)
		*strictness = get_scroll_snap_strictness(style);

	return get_scroll_snap_type(style);
}

uint8_t css_computed_scroll_snap_align(const css_computed_style *style,
		uint8_t *inline_align)
{
	if (inline_align != NULL)
		*inline_align = get_scroll_snap_align_inline(style);

	return get_scroll_snap_align_block(style);
}

uint8_t css_computed_justify_items(const css_computed_style *style)
{
	return get_justify_items(style);
}

uint8_t css_computed_justify_self(const css_computed_style *style)
{
	return get_justify_self(style);
}

uint8_t css_computed_mix_blend_mode(const css_computed_style *style)
{
	return get_mix_blend_mode(style);
}

uint8_t css_computed_isolation(const css_computed_style *style)
{
	return get_isolation(style);
}

uint8_t css_computed_background_blend_mode(const css_computed_style *style)
{
	return get_background_blend_mode(style);
}

uint8_t css_computed_line_clamp(const css_computed_style *style,
		int32_t *lines)
{
	return get_line_clamp(style, lines);
}

uint8_t css_computed_transition_duration(const css_computed_style *style,
		css_fixed *ms)
{
	return get_transition_duration(style, ms);
}


uint8_t css_computed_color(const css_computed_style *style,
		css_color *color)
{
	return get_color(style, color);
}

uint8_t css_computed_list_style_image(const css_computed_style *style,
		lwc_string **url)
{
	return get_list_style_image(style, url);
}

uint8_t css_computed_quotes(const css_computed_style *style,
		lwc_string ***quotes)
{
	return get_quotes(style, quotes);
}

uint8_t css_computed_top(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	uint8_t position = css_computed_position(style);
	uint8_t top = get_top(style, length, unit);

	/* Fix up, based on computed position */
	if (position == CSS_POSITION_STATIC) {
		/* Static -> auto */
		top = CSS_TOP_AUTO;
	} else if (position == CSS_POSITION_RELATIVE) {
		/* Relative -> follow $9.4.3 */
		uint8_t bottom = get_bottom_bits(style);

		if (top == CSS_TOP_AUTO && (bottom & 0x3) == CSS_BOTTOM_AUTO) {
			/* Both auto => 0px */
			*length = 0;
			*unit = CSS_UNIT_PX;
		} else if (top == CSS_TOP_AUTO) {
			/* Top is auto => -bottom */
			*length = -style->i.bottom;
			*unit = (css_unit) (bottom >> 2);
		}

		top = CSS_TOP_SET;
	}

	return top;
}

uint8_t css_computed_right(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	uint8_t position = css_computed_position(style);
	uint8_t right = get_right(style, length, unit);

	/* Fix up, based on computed position */
	if (position == CSS_POSITION_STATIC) {
		/* Static -> auto */
		right = CSS_RIGHT_AUTO;
	} else if (position == CSS_POSITION_RELATIVE) {
		/* Relative -> follow $9.4.3 */
		uint8_t left = get_left_bits(style);

		if (right == CSS_RIGHT_AUTO && (left & 0x3) == CSS_LEFT_AUTO) {
			/* Both auto => 0px */
			*length = 0;
			*unit = CSS_UNIT_PX;
		} else if (right == CSS_RIGHT_AUTO) {
			/* Right is auto => -left */
			*length = -style->i.left;
			*unit = (css_unit) (left >> 2);
		} else {
			/** \todo Consider containing block's direction
			 * if overconstrained */
		}

		right = CSS_RIGHT_SET;
	}

	return right;
}

uint8_t css_computed_bottom(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	uint8_t position = css_computed_position(style);
	uint8_t bottom = get_bottom(style, length, unit);

	/* Fix up, based on computed position */
	if (position == CSS_POSITION_STATIC) {
		/* Static -> auto */
		bottom = CSS_BOTTOM_AUTO;
	} else if (position == CSS_POSITION_RELATIVE) {
		/* Relative -> follow $9.4.3 */
		uint8_t top = get_top_bits(style);

		if (bottom == CSS_BOTTOM_AUTO && (top & 0x3) == CSS_TOP_AUTO) {
			/* Both auto => 0px */
			*length = 0;
			*unit = CSS_UNIT_PX;
		} else if (bottom == CSS_BOTTOM_AUTO ||
				(top & 0x3) != CSS_TOP_AUTO) {
			/* Bottom is auto or top is not auto => -top */
			*length = -style->i.top;
			*unit = (css_unit) (top >> 2);
		}

		bottom = CSS_BOTTOM_SET;
	}

	return bottom;
}

uint8_t css_computed_left(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	uint8_t position = css_computed_position(style);
	uint8_t left = get_left(style, length, unit);

	/* Fix up, based on computed position */
	if (position == CSS_POSITION_STATIC) {
		/* Static -> auto */
		left = CSS_LEFT_AUTO;
	} else if (position == CSS_POSITION_RELATIVE) {
		/* Relative -> follow $9.4.3 */
		uint8_t right = get_right_bits(style);

		if (left == CSS_LEFT_AUTO && (right & 0x3) == CSS_RIGHT_AUTO) {
			/* Both auto => 0px */
			*length = 0;
			*unit = CSS_UNIT_PX;
		} else if (left == CSS_LEFT_AUTO) {
			/* Left is auto => -right */
			*length = -style->i.right;
			*unit = (css_unit) (right >> 2);
		} else {
			/** \todo Consider containing block's direction
			 * if overconstrained */
		}

		left = CSS_LEFT_SET;
	}

	return left;
}

uint8_t css_computed_border_top_color(const css_computed_style *style,
		css_color *color)
{
	return get_border_top_color(style, color);
}

uint8_t css_computed_border_right_color(const css_computed_style *style,
		css_color *color)
{
	return get_border_right_color(style, color);
}

uint8_t css_computed_border_bottom_color(const css_computed_style *style,
		css_color *color)
{
	return get_border_bottom_color(style, color);
}

uint8_t css_computed_border_left_color(const css_computed_style *style,
		css_color *color)
{
	return get_border_left_color(style, color);
}

uint8_t css_computed_box_sizing(const css_computed_style *style)
{
	return get_box_sizing(style);
}

uint8_t css_computed_height(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	return get_height(style, length, unit);
}

uint8_t css_computed_line_height(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	return get_line_height(style, length, unit);
}

uint8_t css_computed_background_color(const css_computed_style *style,
		css_color *color)
{
	return get_background_color(style, color);
}

uint8_t css_computed_z_index(const css_computed_style *style,
		int32_t *z_index)
{
	return get_z_index(style, z_index);
}

uint8_t css_computed_margin_top(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	return get_margin_top(style, length, unit);
}

uint8_t css_computed_margin_right(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	return get_margin_right(style, length, unit);
}

uint8_t css_computed_margin_bottom(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	return get_margin_bottom(style, length, unit);
}

uint8_t css_computed_margin_left(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	return get_margin_left(style, length, unit);
}

uint8_t css_computed_background_attachment(const css_computed_style *style)
{
	return get_background_attachment(style);
}

uint8_t css_computed_border_collapse(const css_computed_style *style)
{
	return get_border_collapse(style);
}

uint8_t css_computed_caption_side(const css_computed_style *style)
{
	return get_caption_side(style);
}

uint8_t css_computed_direction(const css_computed_style *style)
{
	return get_direction(style);
}

uint8_t css_computed_max_height(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	return get_max_height(style, length, unit);
}

uint8_t css_computed_max_width(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	return get_max_width(style, length, unit);
}

uint8_t css_computed_width(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	return get_width(style, length, unit);
}

uint8_t css_computed_empty_cells(const css_computed_style *style)
{
	return get_empty_cells(style);
}

uint8_t css_computed_float(const css_computed_style *style)
{
	uint8_t position = css_computed_position(style);
	uint8_t value = get_float(style);

	/* Fix up as per $9.7:2 */
	if (position == CSS_POSITION_ABSOLUTE ||
			position == CSS_POSITION_FIXED)
		return CSS_FLOAT_NONE;

	return value;
}

uint8_t css_computed_font_style(const css_computed_style *style)
{
	return get_font_style(style);
}

uint8_t css_computed_min_height(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	/* Report `auto` as auto, always -- the same fix css_computed_min_width()
	 * already carries, and for the same reason. This used to be rewritten
	 * to a SET 0 for every box whose OWN display was not flex, but the
	 * automatic minimum size (css-flexbox-1 4.5) is a property of being a
	 * flex ITEM, which depends on the PARENT's display and is invisible
	 * from here.
	 *
	 * The rewrite made an unspecified min-height indistinguishable from an
	 * author's `min-height:0`, so a column flex container could not tell
	 * "shrink me freely" from "use the content-based minimum" and shrank
	 * plain block items through their content. git.kolibrios.org is
	 * `html,body{height:100%}` with body a column flex: its
	 * `<div class="full height">` reported SET 0, was squeezed from its
	 * 1748px of content into the 637px viewport, and the footer after it
	 * ended up at the bottom of the WINDOW instead of the document.
	 *
	 * Callers that just want a length still get the old behaviour from
	 * NetSurf's ns_computed_min_height(), which maps auto -> 0. */
	return get_min_height(style, length, unit);
}

uint8_t css_computed_min_width(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	/* Report `auto` as auto, always. This used to be rewritten to a SET 0
	 * for every box whose OWN display was not flex -- but the flexbox
	 * automatic minimum size (css-flexbox-1 4.5) is about being a flex
	 * ITEM, which depends on the PARENT's display, invisible from here.
	 * The rewrite made an unspecified min-width indistinguishable from an
	 * author's `min-width:0`, so layout could not tell "shrink me freely"
	 * from "use the content-based minimum", and plain <div> flex items were
	 * shrunk below their contents (bbc.com's audio carousel: 180px cards
	 * squeezed to 83px, so neighbouring cards overlapped).
	 *
	 * Callers that just want a length still get the old behaviour from
	 * NetSurf's ns_computed_min_width(), which maps auto -> 0. */
	return get_min_width(style, length, unit);
}

/* exported interface documented in include/libcss/computed.h */
void css_background_repeat_axes(uint8_t repeat, uint8_t *x, uint8_t *y)
{
	if (repeat & CSS_BACKGROUND_REPEAT_AXES) {
		*x = (repeat >> 2) & 0x3;
		*y = repeat & 0x3;
		return;
	}
	switch (repeat) {
	case CSS_BACKGROUND_REPEAT_REPEAT_X:
		*x = CSS_BG_REPEAT_AXIS_REPEAT;
		*y = CSS_BG_REPEAT_AXIS_NO_REPEAT;
		break;
	case CSS_BACKGROUND_REPEAT_REPEAT_Y:
		*x = CSS_BG_REPEAT_AXIS_NO_REPEAT;
		*y = CSS_BG_REPEAT_AXIS_REPEAT;
		break;
	case CSS_BACKGROUND_REPEAT_NO_REPEAT:
		*x = *y = CSS_BG_REPEAT_AXIS_NO_REPEAT;
		break;
	default:
		*x = *y = CSS_BG_REPEAT_AXIS_REPEAT;
		break;
	}
}

uint8_t css_computed_background_repeat(const css_computed_style *style)
{
	return get_background_repeat(style);
}

uint8_t css_computed_background_size(const css_computed_style *style,
		css_fixed *hlength, css_unit *hunit,
		css_fixed *vlength, css_unit *vunit)
{
	return get_background_size_dims(style, hlength, hunit,
			vlength, vunit);
}

uint8_t css_computed_grid_column_start(const css_computed_style *style,
		int32_t *line)
{
	return get_grid_column_start(style, line);
}

uint8_t css_computed_grid_column_end(const css_computed_style *style,
		int32_t *line)
{
	return get_grid_column_end(style, line);
}

uint8_t css_computed_grid_row_start(const css_computed_style *style,
		int32_t *line)
{
	return get_grid_row_start(style, line);
}

uint8_t css_computed_grid_row_end(const css_computed_style *style,
		int32_t *line)
{
	return get_grid_row_end(style, line);
}

uint8_t css_computed_grid_template_areas(const css_computed_style *style,
		const css_computed_grid_areas **areas)
{
	*areas = style->grid_template_areas;

	return style->grid_template_areas == NULL ?
			CSS_GRID_TEMPLATE_AREAS_NONE :
			CSS_GRID_TEMPLATE_AREAS_SET;
}

lwc_string *css_computed_grid_line_name(const css_computed_style *style,
		int side)
{
	if (side < 0 || side >= CSS_GRID_LINE_N_SIDES)
		return NULL;

	return style->grid_line_name[side];
}

uint8_t css_computed_grid_template_columns(const css_computed_style *style,
		const css_computed_grid_track **tracks)
{
	return get_grid_template_columns(style, tracks);
}

uint8_t css_computed_grid_template_rows(const css_computed_style *style,
		const css_computed_grid_track **tracks)
{
	return get_grid_template_rows(style, tracks);
}

uint8_t css_computed_grid_auto_columns(const css_computed_style *style,
		const css_computed_grid_track **tracks)
{
	return get_grid_auto_columns(style, tracks);
}

uint8_t css_computed_grid_auto_rows(const css_computed_style *style,
		const css_computed_grid_track **tracks)
{
	return get_grid_auto_rows(style, tracks);
}

uint8_t css_computed_grid_auto_flow(const css_computed_style *style)
{
	return get_grid_auto_flow(style);
}

uint8_t css_computed_object_fit(const css_computed_style *style)
{
	return get_object_fit(style);
}

uint8_t css_computed_word_break(const css_computed_style *style)
{
	return get_word_break(style);
}

uint8_t css_computed_line_break(const css_computed_style *style)
{
	return get_line_break(style);
}

uint8_t css_computed_scrollbar_width(const css_computed_style *style)
{
	return get_scrollbar_width(style);
}

uint8_t css_computed_clear(const css_computed_style *style)
{
	return get_clear(style);
}

uint8_t css_computed_padding_top(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	return get_padding_top(style, length, unit);
}

uint8_t css_computed_padding_right(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	return get_padding_right(style, length, unit);
}

uint8_t css_computed_padding_bottom(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	return get_padding_bottom(style, length, unit);
}

uint8_t css_computed_padding_left(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	return get_padding_left(style, length, unit);
}

uint8_t css_computed_overflow_x(const css_computed_style *style)
{
	return get_overflow_x(style);
}

uint8_t css_computed_overflow_y(const css_computed_style *style)
{
	return get_overflow_y(style);
}

uint8_t css_computed_position(const css_computed_style *style)
{
	return get_position(style);
}

uint8_t css_computed_opacity(const css_computed_style *style,
		css_fixed *opacity)
{
	return get_opacity(style, opacity);
}

uint8_t css_computed_fill_opacity(const css_computed_style *style,
		css_fixed *fill_opacity)
{
	return get_fill_opacity(style, fill_opacity);
}

uint8_t css_computed_stroke_opacity(const css_computed_style *style,
		css_fixed *stroke_opacity)
{
	return get_stroke_opacity(style, stroke_opacity);
}

/* Documented in libcss/computed.h */
uint8_t css_computed_fill(const css_computed_style *style, css_color *color)
{
	return get_fill(style, color);
}

/* Documented in libcss/computed.h */
uint8_t css_computed_stroke(const css_computed_style *style, css_color *color)
{
	return get_stroke(style, color);
}

uint8_t css_computed_text_transform(const css_computed_style *style)
{
	return get_text_transform(style);
}

uint8_t css_computed_text_indent(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	return get_text_indent(style, length, unit);
}

uint8_t css_computed_white_space(const css_computed_style *style)
{
	uint8_t ws = get_white_space(style);

	/* The two cascade-only markers (see text_wrap_mode.c) are resolved by
	 * composition, which every element goes through. Map them anyway
	 * rather than hand a client a value its switch has no case for. */
	if (ws == CSS_WHITE_SPACE_INHERIT_WRAP)
		return CSS_WHITE_SPACE_NORMAL;
	if (ws == CSS_WHITE_SPACE_INHERIT_NOWRAP)
		return CSS_WHITE_SPACE_NOWRAP;

	return ws;
}

uint8_t css_computed_background_position(const css_computed_style *style,
		css_fixed *hlength, css_unit *hunit,
		css_fixed *vlength, css_unit *vunit)
{
	return get_background_position(style, hlength, hunit, vlength, vunit);
}

uint8_t css_computed_transform_origin(const css_computed_style *style,
		css_fixed *hlength, css_unit *hunit,
		css_fixed *vlength, css_unit *vunit)
{
	return get_transform_origin(style, hlength, hunit, vlength, vunit);
}

uint8_t css_computed_object_position(const css_computed_style *style,
		css_fixed *hlength, css_unit *hunit,
		css_fixed *vlength, css_unit *vunit)
{
	return get_object_position(style, hlength, hunit, vlength, vunit);
}

uint8_t css_computed_break_after(const css_computed_style *style)
{
	return get_break_after(style);
}

uint8_t css_computed_break_before(const css_computed_style *style)
{
	return get_break_before(style);
}

uint8_t css_computed_break_inside(const css_computed_style *style)
{
	return get_break_inside(style);
}

uint8_t css_computed_column_count(const css_computed_style *style,
		int32_t *column_count)
{
	return get_column_count(style, column_count);
}

uint8_t css_computed_column_fill(const css_computed_style *style)
{
	return get_column_fill(style);
}

uint8_t css_computed_column_gap(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	return get_column_gap(style, length, unit);
}

uint8_t css_computed_row_gap(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	return get_row_gap(style, length, unit);
}

uint8_t css_computed_column_rule_color(const css_computed_style *style,
		css_color *color)
{
	/* This property is in the uncommon block, so we need to handle
	 * absolute value calculation for initial value (currentColor) here. */
	if (get_column_rule_color(style, color) ==
			CSS_COLUMN_RULE_COLOR_CURRENT_COLOR) {
		css_computed_color(style, color);
	}
	return CSS_COLUMN_RULE_COLOR_COLOR;
}

uint8_t css_computed_column_rule_style(const css_computed_style *style)
{
	return get_column_rule_style(style);
}

uint8_t css_computed_column_rule_width(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	/* This property is in the uncommon block, so we need to handle
	 * absolute value calculation for initial value (medium) here. */
	if (get_column_rule_width(style, length, unit) ==
			CSS_BORDER_WIDTH_MEDIUM) {
		*length = INTTOFIX(2);
		*unit = CSS_UNIT_PX;
	}

	return CSS_BORDER_WIDTH_WIDTH;
}

uint8_t css_computed_column_span(const css_computed_style *style)
{
	return get_column_span(style);
}

uint8_t css_computed_column_width(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	return get_column_width(style, length, unit);
}

uint8_t css_computed_display(const css_computed_style *style,
		bool root)
{
	uint8_t position = css_computed_position(style);
	uint8_t display = get_display(style);

	/* Return computed display as per $9.7 */

	if (display == CSS_DISPLAY_NONE)
		return display; /* 1. */

	if ((position == CSS_POSITION_ABSOLUTE ||
			position == CSS_POSITION_FIXED) /* 2. */ ||
			css_computed_float(style) != CSS_FLOAT_NONE /* 3. */ ||
			root /* 4. */) {
		if (display == CSS_DISPLAY_INLINE_TABLE) {
			return CSS_DISPLAY_TABLE;
		} else if (display == CSS_DISPLAY_INLINE_FLEX) {
			return CSS_DISPLAY_FLEX;
		} else if (display == CSS_DISPLAY_INLINE_GRID) {
			return CSS_DISPLAY_GRID;
		} else if (display == CSS_DISPLAY_INLINE ||
				display == CSS_DISPLAY_RUN_IN ||
				display == CSS_DISPLAY_TABLE_ROW_GROUP ||
				display == CSS_DISPLAY_TABLE_COLUMN ||
				display == CSS_DISPLAY_TABLE_COLUMN_GROUP ||
				display == CSS_DISPLAY_TABLE_HEADER_GROUP ||
				display == CSS_DISPLAY_TABLE_FOOTER_GROUP ||
				display == CSS_DISPLAY_TABLE_ROW ||
				display == CSS_DISPLAY_TABLE_CELL ||
				display == CSS_DISPLAY_TABLE_CAPTION ||
				display == CSS_DISPLAY_INLINE_BLOCK) {
			return CSS_DISPLAY_BLOCK;
		}
	}

	/* 5. */
	return display;
}

uint8_t css_computed_display_static(const css_computed_style *style)
{
	return get_display(style);
}

uint8_t css_computed_font_variant(const css_computed_style *style)
{
	return get_font_variant(style);
}

uint8_t css_computed_text_decoration(const css_computed_style *style)
{
	return get_text_decoration(style);
}

uint8_t css_computed_text_decoration_style(const css_computed_style *style)
{
	return get_text_decoration_style(style);
}

uint8_t css_computed_text_decoration_thickness(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	return get_text_decoration_thickness(style, length, unit);
}

uint8_t css_computed_text_decoration_color(const css_computed_style *style,
		css_color *color)
{
	/* Hand-added property, so the initial value (currentColor) is
	 * resolved here rather than in compute_absolute_values(), exactly as
	 * column-rule-color does. */
	if (get_text_decoration_color(style, color) ==
			CSS_TEXT_DECORATION_COLOR_CURRENT_COLOR) {
		css_computed_color(style, color);
	}

	return CSS_TEXT_DECORATION_COLOR_COLOR;
}

uint8_t css_computed_accent_color(const css_computed_style *style,
		css_color *color)
{
	/* Hand-added property, so currentColor is resolved here rather than
	 * in compute_absolute_values(), as text-decoration-color does. INHERIT
	 * cannot survive compose, but a style that was never composed (the
	 * initial style of a detached element) still reads zero, and `auto` is
	 * the right answer for it. */
	uint8_t type = get_accent_color(style, color);

	if (type == CSS_ACCENT_COLOR_CURRENT_COLOR) {
		css_computed_color(style, color);
		return CSS_ACCENT_COLOR_COLOR;
	}

	if (type == CSS_ACCENT_COLOR_COLOR) {
		return CSS_ACCENT_COLOR_COLOR;
	}

	return CSS_ACCENT_COLOR_AUTO;
}

uint8_t css_computed_font_family(const css_computed_style *style,
		lwc_string ***names)
{
	return get_font_family(style, names);
}

uint8_t css_computed_border_top_style(const css_computed_style *style)
{
	return get_border_top_style(style);
}

uint8_t css_computed_border_right_style(const css_computed_style *style)
{
	return get_border_right_style(style);
}

uint8_t css_computed_border_bottom_style(const css_computed_style *style)
{
	return get_border_bottom_style(style);
}

uint8_t css_computed_border_left_style(const css_computed_style *style)
{
	return get_border_left_style(style);
}

uint8_t css_computed_font_weight(const css_computed_style *style)
{
	return get_font_weight(style);
}

uint8_t css_computed_list_style_type(const css_computed_style *style)
{
	return get_list_style_type(style);
}

uint8_t css_computed_outline_style(const css_computed_style *style)
{
	return get_outline_style(style);
}

uint8_t css_computed_table_layout(const css_computed_style *style)
{
	return get_table_layout(style);
}

uint8_t css_computed_unicode_bidi(const css_computed_style *style)
{
	return get_unicode_bidi(style);
}

uint8_t css_computed_visibility(const css_computed_style *style)
{
	return get_visibility(style);
}

uint8_t css_computed_list_style_position(const css_computed_style *style)
{
	return get_list_style_position(style);
}

uint8_t css_computed_text_align(const css_computed_style *style)
{
	return get_text_align(style);
}

uint8_t css_computed_page_break_after(const css_computed_style *style)
{
	return get_page_break_after(style);
}

uint8_t css_computed_page_break_before(const css_computed_style *style)
{
	return get_page_break_before(style);
}

uint8_t css_computed_page_break_inside(const css_computed_style *style)
{
	return get_page_break_inside(style);
}

uint8_t css_computed_orphans(const css_computed_style *style,
		int32_t *orphans)
{
	return get_orphans(style, orphans);
}

uint8_t css_computed_widows(const css_computed_style *style,
		int32_t *widows)
{
	return get_widows(style, widows);
}

uint8_t css_computed_align_content(const css_computed_style *style)
{
	return get_align_content(style);
}

uint8_t css_computed_align_items(const css_computed_style *style)
{
	return get_align_items(style);
}

uint8_t css_computed_align_self(const css_computed_style *style)
{
	return get_align_self(style);
}

uint8_t css_computed_flex_basis(const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	return get_flex_basis(style, length, unit);
}

uint8_t css_computed_flex_direction(const css_computed_style *style)
{
	return get_flex_direction(style);
}

uint8_t css_computed_flex_grow(const css_computed_style *style,
		css_fixed *number)
{
	return get_flex_grow(style, number);
}

uint8_t css_computed_flex_shrink(const css_computed_style *style,
		css_fixed *number)
{
	return get_flex_shrink(style, number);
}

uint8_t css_computed_flex_wrap(const css_computed_style *style)
{
	return get_flex_wrap(style);
}

uint8_t css_computed_overflow_wrap(const css_computed_style *style)
{
	return get_overflow_wrap(style);
}

uint8_t css_computed_justify_content(const css_computed_style *style)
{
	return get_justify_content(style);
}

uint8_t css_computed_order(const css_computed_style *style,
		int32_t *order)
{
	return get_order(style, order);
}

/******************************************************************************
 * Library internals                                                          *
 ******************************************************************************/

/**
 * Resolve calc() and ex units in one grid track list.
 *
 * The list is this style's own (css__compose_*() deep-copies it), so the
 * breadths are rewritten in place. Everything a track can hold is a length
 * property like any other, so it goes through the same compute_calc(): what
 * survives is px, a percentage, or the length-plus-percentage pair layout
 * finishes once it knows the container's size.
 *
 * \param style     Style the tracks belong to
 * \param ex_size   Ex size, in ems
 * \param unit_ctx  Unit conversion context
 * \param get       Accessor for the track list
 */
static void compute_absolute_grid_tracks(css_computed_style *style,
		const css_hint_length *ex_size,
		const css_unit_ctx *unit_ctx,
		uint8_t (*get)(const css_computed_style *style,
				const css_computed_grid_track **tracks))
{
	const css_computed_grid_track *items = NULL;
	css_computed_grid_track *t;

	if (get(style, &items) != CSS_GRID_TEMPLATE_SET || items == NULL)
		return;

	for (t = (css_computed_grid_track *) items;
			t->min_type != CSS_GRID_TRACK_END; t++) {
		int i;

		for (i = 0; i < 2; i++) {
			css_fixed *value = i ? &t->max_value : &t->min_value;
			css_unit *unit = i ? &t->max_unit : &t->min_unit;
			uint8_t type = i ? t->max_type : t->min_type;

			if (type != CSS_GRID_TRACK_LENGTH)
				continue;

			compute_calc(style, unit_ctx, value, unit);

			if (*unit == CSS_UNIT_EX) {
				*value = FMUL(*value, ex_size->value);
				*unit = ex_size->unit;
			}
		}
	}
}

/**
 * Compute the absolute values of a style
 *
 * \param parent             Parent style, or NULL for tree root
 * \param style              Computed style to process
 * \param unit_ctx       Client length conversion context.
 * \return CSS_OK on success.
 */
/**
 * Collapse the relative units inside a `transform`'s length arguments.
 *
 * translate() takes lengths, and a length may be a math expression:
 * `translateX(calc(var(--gap) * -1))`. Every other property's calc() is
 * flattened here, where the element's own font size is final and the viewport
 * is known -- transform's was not, so a `rem` reached layout as a bare
 * coefficient and `calc(2rem * -1)` moved the box two pixels rather than
 * thirty-two.
 *
 * brave.com's search box is built that way: the widget is made 2rem wider
 * than its slot, padded by 2rem on its leading edge, and then pulled back
 * with `transform: translateX(calc(var(--search-form-logo-gap) * -1))`. Two
 * pixels of pull left the field 30px into the card and hanging the same 30px
 * over its right border.
 *
 * Only translate() is touched: its arguments are the only ones a consumer
 * reads as lengths -- rotate() and skew() take angles, scale() and matrix()
 * plain numbers -- and compute_calc() speaks lengths.
 */
static void compute_absolute_transform(css_computed_style *style,
		const css_unit_ctx *unit_ctx)
{
	css_computed_transform_item *item = style->transform;

	if (item == NULL)
		return;

	for (; item->type != CSS_TRANSFORM_FN_END; item++) {
		uint8_t i;

		if (item->type != CSS_TRANSFORM_FN_TRANSLATE)
			continue;

		for (i = 0; i < item->n_args &&
				i < CSS_TRANSFORM_MAX_ARGS; i++) {
			css_unit unit = (css_unit) item->units[i];

			if (unit != CSS_UNIT_CALC &&
					unit != CSS_UNIT_CALC_CQW)
				continue;

			compute_calc(style, unit_ctx, &item->args[i], &unit);
			item->units[i] = (uint8_t) unit;
		}
	}
}


css_error css__compute_absolute_values(const css_computed_style *parent,
		css_computed_style *style,
		const css_unit_ctx *unit_ctx)
{
	css_hint_length *ref_length = NULL;
	css_hint psize, size, ex_size;
	css_error error;

	/* Get reference font-size for relative sizes. */
	if (parent != NULL) {
		psize.status = get_font_size(parent,
				&psize.data.length.value,
				&psize.data.length.unit);
		if (psize.status != CSS_FONT_SIZE_DIMENSION) {
			return CSS_BADPARM;
		}
		ref_length = &psize.data.length;
	}

	size.status = get_font_size(style,
			&size.data.length.value,
			&size.data.length.unit);

	/* font-size may hold a math expression: resolve it here, against the
	 * PARENT font size, before anything else derives from it -- em, ex
	 * and a percentage inside a font-size all mean the parent's size,
	 * and css_unit_compute_absolute_font_size() knows nothing of calc. */
	if (size.status == CSS_FONT_SIZE_DIMENSION &&
			size.data.length.unit == CSS_UNIT_CALC) {
		css_fixed ref_px = (ref_length != NULL) ?
				css_unit_len2css_px(parent, unit_ctx,
					ref_length->value, ref_length->unit) :
				unit_ctx->font_size_default;
		/* A cqw term rides in the percentage bucket, but it is a
		 * slice of the query container, not of the parent's font:
		 * `clamp(1rem, 4cqw, 3rem)` came out as 4% of 16px. */
		css_fixed cq_px = (css_unit_cq_basis > 0) ?
				css_unit_cq_basis : unit_ctx->viewport_width;
		uint32_t sp = 0;
		css_fixed v = 0;

		bool sp_cqw = false;

		if (css__calc_specialise(
				(uint32_t) size.data.length.value,
				parent, unit_ctx, &sp, &sp_cqw) == CSS_OK &&
				sp != 0) {
			(void) css_unit_calc_resolve((css_fixed) sp,
					sp_cqw ? cq_px : ref_px, &v);
			if (sp_cqw)
				css_unit_cq_font_hits++;
		} else {
			css_fixed px = 0, pct = 0;
			bool r_cqw = false;

			if (css__calc_resolve(
					(uint32_t) size.data.length.value,
					parent, unit_ctx, &px, &pct,
					&r_cqw) == CSS_OK)
				v = px + FDIV(FMUL(pct,
						r_cqw ? cq_px : ref_px), F_100);
			if (r_cqw)
				css_unit_cq_font_hits++;
		}

		size.data.length.value = v;
		size.data.length.unit = CSS_UNIT_PX;
	}

	error = css_unit_compute_absolute_font_size(ref_length,
			unit_ctx->root_style,
			unit_ctx->font_size_default,
			&size);
	if (error != CSS_OK)
		return error;

	/* A plain `Ncqw` (or an em/% child of one) is left alone above and
	 * read later as vw, which made amazon's card titles 119px. With the
	 * container's width known it becomes pixels here, so children and
	 * every em length inherit the right size. */
	if (size.status == CSS_FONT_SIZE_DIMENSION &&
			size.data.length.unit == CSS_UNIT_CQW) {
		css_unit_cq_font_hits++;
		if (css_unit_cq_basis > 0) {
			size.data.length.value = FDIV(FMUL(
					size.data.length.value,
					css_unit_cq_basis), F_100);
			size.data.length.unit = CSS_UNIT_PX;
		}
	}

	error = set_font_size(style, size.status,
			size.data.length.value,
			size.data.length.unit);
	if (error != CSS_OK)
		return error;

	/* Compute the size of an ex unit */
	ex_size.status = CSS_FONT_SIZE_DIMENSION;
	ex_size.data.length.value = INTTOFIX(1);
	ex_size.data.length.unit = CSS_UNIT_EX;

	error = css_unit_compute_absolute_font_size(
			&size.data.length,
			unit_ctx->root_style,
			unit_ctx->font_size_default,
			&ex_size);
	if (error != CSS_OK)
		return error;

	/* Convert ex size into ems */
	if (size.data.length.value != 0)
		ex_size.data.length.value = FDIV(ex_size.data.length.value,
					size.data.length.value);
	else
		ex_size.data.length.value = 0;
	ex_size.data.length.unit = CSS_UNIT_EM;

	/* Fix up background-position */
	error = compute_absolute_length_pair(style, &ex_size.data.length, unit_ctx,
			get_background_position,
			set_background_position);
	if (error != CSS_OK)
		return error;

	/* Fix up background-color */
	error = compute_absolute_color(style,
			get_background_color,
			set_background_color);
	if (error != CSS_OK)
		return error;

	/* Fix up border-{top,right,bottom,left}-color */
	error = compute_border_colors(style);
	if (error != CSS_OK)
		return error;

	/* Fix up border-{top,right,bottom,left}-width */
	error = compute_absolute_border_width(style, &ex_size.data.length, unit_ctx);
	if (error != CSS_OK)
		return error;

	/* Fix up sides */
	error = compute_absolute_sides(style, &ex_size.data.length, unit_ctx);
	if (error != CSS_OK)
		return error;

	/* Fix up height */
	error = compute_absolute_length(style, &ex_size.data.length, unit_ctx,
			get_height, set_height);
	if (error != CSS_OK)
		return error;

	/* Fix up line-height (must be before vertical-align) */
	error = compute_absolute_line_height(style, &ex_size.data.length, unit_ctx);
	if (error != CSS_OK)
		return error;

	/* Fix up margins */
	error = compute_absolute_margins(style, &ex_size.data.length, unit_ctx);
	if (error != CSS_OK)
		return error;

	/* Fix up max-height */
	error = compute_absolute_length(style, &ex_size.data.length, unit_ctx,
			get_max_height, set_max_height);
	if (error != CSS_OK)
		return error;

	/* Fix up max-width */
	error = compute_absolute_length(style, &ex_size.data.length, unit_ctx,
			get_max_width, set_max_width);
	if (error != CSS_OK)
		return error;

	/* Fix up min-height */
	error = compute_absolute_length(style, &ex_size.data.length, unit_ctx,
			get_min_height, set_min_height);
	if (error != CSS_OK)
		return error;

	/* Fix up min-width */
	error = compute_absolute_length(style, &ex_size.data.length, unit_ctx,
			get_min_width, set_min_width);
	if (error != CSS_OK)
		return error;

	/* Fix up padding */
	error = compute_absolute_padding(style, &ex_size.data.length, unit_ctx);
	if (error != CSS_OK)
		return error;

	/* Fix up text-indent */
	error = compute_absolute_length(style, &ex_size.data.length, unit_ctx,
			get_text_indent, set_text_indent);
	if (error != CSS_OK)
		return error;

	/* Fix up vertical-align */
	error = compute_absolute_vertical_align(style, &ex_size.data.length, unit_ctx);
	if (error != CSS_OK)
		return error;

	/* Fix up width */
	error = compute_absolute_length(style, &ex_size.data.length, unit_ctx,
			get_width, set_width);
	if (error != CSS_OK)
		return error;

	/* Fix up flex-basis */
	error = compute_absolute_length(style, &ex_size.data.length, unit_ctx,
			get_flex_basis, set_flex_basis);
	if (error != CSS_OK)
		return error;

	/* Fix up border-spacing */
	error = compute_absolute_length_pair(style,
			&ex_size.data.length, unit_ctx,
			get_border_spacing,
			set_border_spacing);
	if (error != CSS_OK)
		return error;

	/* Fix up border-top-left-radius */
	error = compute_absolute_length_pair(style,
			&ex_size.data.length, unit_ctx,
			get_border_top_left_radius,
			set_border_top_left_radius);
	if (error != CSS_OK)
		return error;

	/* Fix up border-top-right-radius */
	error = compute_absolute_length_pair(style,
			&ex_size.data.length, unit_ctx,
			get_border_top_right_radius,
			set_border_top_right_radius);
	if (error != CSS_OK)
		return error;

	/* Fix up border-bottom-right-radius */
	error = compute_absolute_length_pair(style,
			&ex_size.data.length, unit_ctx,
			get_border_bottom_right_radius,
			set_border_bottom_right_radius);
	if (error != CSS_OK)
		return error;

	/* Fix up border-bottom-left-radius */
	error = compute_absolute_length_pair(style,
			&ex_size.data.length, unit_ctx,
			get_border_bottom_left_radius,
			set_border_bottom_left_radius);
	if (error != CSS_OK)
		return error;

	/* Fix up clip */
	error = compute_absolute_clip(style, &ex_size.data.length, unit_ctx);
	if (error != CSS_OK)
		return error;

	/* Fix up letter-spacing */
	error = compute_absolute_length(style,
			&ex_size.data.length, unit_ctx,
			get_letter_spacing,
			set_letter_spacing);
	if (error != CSS_OK)
		return error;

	/* Fix up outline-color */
	error = compute_absolute_color(style,
			get_outline_color,
			set_outline_color);
	if (error != CSS_OK)
		return error;

	/* Fix up outline-width */
	error = compute_absolute_border_side_width(style,
			&ex_size.data.length, unit_ctx,
			get_outline_width,
		set_outline_width);
	if (error != CSS_OK)
		return error;

	/* Fix up word-spacing */
	error = compute_absolute_length(style,
			&ex_size.data.length, unit_ctx,
			get_word_spacing,
			set_word_spacing);
	if (error != CSS_OK)
		return error;

	/* Fix up column-rule-width */
	error = compute_absolute_border_side_width(style,
			&ex_size.data.length, unit_ctx,
			get_column_rule_width,
			set_column_rule_width);
	if (error != CSS_OK)
			return error;

	/* Fix up column-width */
	error = compute_absolute_length(style,
			&ex_size.data.length, unit_ctx,
			get_column_width,
			set_column_width);
	if (error != CSS_OK)
			return error;

	/* Fix up column-gap */
	error = compute_absolute_length(style,
			&ex_size.data.length, unit_ctx,
			get_column_gap,
			set_column_gap);
	if (error != CSS_OK)
		return error;

	/* Fix up row-gap */
	error = compute_absolute_length(style,
			&ex_size.data.length, unit_ctx,
			get_row_gap,
			set_row_gap);
	if (error != CSS_OK)
		return error;

	/* Fix up the grid track lists */
	compute_absolute_grid_tracks(style, &ex_size.data.length, unit_ctx,
			get_grid_template_columns);
	compute_absolute_grid_tracks(style, &ex_size.data.length, unit_ctx,
			get_grid_template_rows);
	compute_absolute_grid_tracks(style, &ex_size.data.length, unit_ctx,
			get_grid_auto_columns);
	compute_absolute_grid_tracks(style, &ex_size.data.length, unit_ctx,
			get_grid_auto_rows);

	/* Fix up the transform's length arguments */
	compute_absolute_transform(style, unit_ctx);

	return CSS_OK;
}

/******************************************************************************
 * Absolute value calculators
 ******************************************************************************/

/**
 * Compute colour values, replacing any set to currentColor with
 * the computed value of color.
 *
 * \param style  The style to process
 * \param get    Accessor for colour value
 * \param set    Mutator for colour value
 * \return CSS_OK on success
 */
css_error compute_absolute_color(css_computed_style *style,
		uint8_t (*get)(const css_computed_style *style,
				css_color *color),
		css_error (*set)(css_computed_style *style,
				uint8_t type, css_color color))
{
	css_color color;
	css_error error = CSS_OK;

	if (get(style, &color) == CSS_BACKGROUND_COLOR_CURRENT_COLOR) {
		css_color computed_color;

		css_computed_color(style, &computed_color);

		error = set(style, CSS_BACKGROUND_COLOR_COLOR, computed_color);
	}

	return error;
}

/**
 * Compute border colours, replacing any set to currentColor with
 * the computed value of color.
 *
 * \param style  The style to process
 * \return CSS_OK on success
 */
css_error compute_border_colors(css_computed_style *style)
{
	css_color color, bcol;
	css_error error;

	css_computed_color(style, &color);

	if (get_border_top_color(style, &bcol) == CSS_BORDER_COLOR_CURRENT_COLOR) {
		error = set_border_top_color(style,
				CSS_BORDER_COLOR_COLOR, color);
		if (error != CSS_OK)
			return error;
	}

	if (get_border_right_color(style, &bcol) == CSS_BORDER_COLOR_CURRENT_COLOR) {
		error = set_border_right_color(style,
				CSS_BORDER_COLOR_COLOR, color);
		if (error != CSS_OK)
			return error;
	}

	if (get_border_bottom_color(style, &bcol) == CSS_BORDER_COLOR_CURRENT_COLOR) {
		error = set_border_bottom_color(style,
				CSS_BORDER_COLOR_COLOR, color);
		if (error != CSS_OK)
			return error;
	}

	if (get_border_left_color(style, &bcol) == CSS_BORDER_COLOR_CURRENT_COLOR) {
		error = set_border_left_color(style,
				CSS_BORDER_COLOR_COLOR, color);
		if (error != CSS_OK)
			return error;
	}

	return CSS_OK;
}

/**
 * Compute absolute border widths
 *
 * \param style      Style to process
 * \param ex_size    Ex size in ems
 * \return CSS_OK on success
 */
css_error compute_absolute_border_width(css_computed_style *style,
		const css_hint_length *ex_size,
		const css_unit_ctx *unit_ctx)
{
	css_error error;

	error = compute_absolute_border_side_width(style, ex_size, unit_ctx,
			get_border_top_width,
			set_border_top_width);
	if (error != CSS_OK)
		return error;

	error = compute_absolute_border_side_width(style, ex_size, unit_ctx,
			get_border_right_width,
			set_border_right_width);
	if (error != CSS_OK)
		return error;

	error = compute_absolute_border_side_width(style, ex_size, unit_ctx,
			get_border_bottom_width,
			set_border_bottom_width);
	if (error != CSS_OK)
		return error;

	error = compute_absolute_border_side_width(style, ex_size, unit_ctx,
			get_border_left_width,
			set_border_left_width);
	if (error != CSS_OK)
		return error;

	return CSS_OK;
}

/**
 * Compute an absolute border side width
 *
 * \param style      Style to process
 * \param ex_size    Ex size, in ems
 * \param get        Function to read length
 * \param set        Function to write length
 * \return CSS_OK on success
 */
css_error compute_absolute_border_side_width(css_computed_style *style,
		const css_hint_length *ex_size,
		const css_unit_ctx *unit_ctx,
		uint8_t (*get)(const css_computed_style *style,
				css_fixed *len, css_unit *unit),
		css_error (*set)(css_computed_style *style, uint8_t type,
				css_fixed len, css_unit unit))
{
	css_fixed length;
	css_unit unit;

	switch (get(style, &length, &unit)) {
	case CSS_BORDER_WIDTH_THIN:
		length = INTTOFIX(1);
		unit = CSS_UNIT_PX;
		break;
	case CSS_BORDER_WIDTH_MEDIUM:
		length = INTTOFIX(2);
		unit = CSS_UNIT_PX;
		break;
	case CSS_BORDER_WIDTH_THICK:
		length = INTTOFIX(4);
		unit = CSS_UNIT_PX;
		break;
	case CSS_BORDER_WIDTH_WIDTH:
		compute_calc(style, unit_ctx, &length, &unit);

		if (unit == CSS_UNIT_EX) {
			length = FMUL(length, ex_size->value);
			unit = ex_size->unit;
		}
		break;
	default:
		return CSS_INVALID;
	}

	return set(style, CSS_BORDER_WIDTH_WIDTH, length, unit);
}

/**
 * Compute absolute clip
 *
 * \param style      Style to process
 * \param ex_size    Ex size in ems
 * \return CSS_OK on success
 */
css_error compute_absolute_clip(css_computed_style *style,
		const css_hint_length *ex_size,
		const css_unit_ctx *unit_ctx)
{
	css_computed_clip_rect rect = { 0, 0, 0, 0, CSS_UNIT_PX, CSS_UNIT_PX,
			CSS_UNIT_PX, CSS_UNIT_PX, false, false, false, false };
	css_error error;

	if (get_clip(style, &rect) == CSS_CLIP_RECT) {
		if (rect.top_auto == false) {
			compute_calc(style, unit_ctx, &rect.top, &rect.tunit);

			if (rect.tunit == CSS_UNIT_EX) {
				rect.top = FMUL(rect.top, ex_size->value);
				rect.tunit = ex_size->unit;
			}
		}

		if (rect.right_auto == false) {
			compute_calc(style, unit_ctx, &rect.right, &rect.runit);

			if (rect.runit == CSS_UNIT_EX) {
				rect.right = FMUL(rect.right, ex_size->value);
				rect.runit = ex_size->unit;
			}
		}

		if (rect.bottom_auto == false) {
			compute_calc(style, unit_ctx, &rect.bottom, &rect.bunit);

			if (rect.bunit == CSS_UNIT_EX) {
				rect.bottom = FMUL(rect.bottom, ex_size->value);
				rect.bunit = ex_size->unit;
			}
		}

		if (rect.left_auto == false) {
			compute_calc(style, unit_ctx, &rect.left, &rect.lunit);

			if (rect.lunit == CSS_UNIT_EX) {
				rect.left = FMUL(rect.left, ex_size->value);
				rect.lunit = ex_size->unit;
			}
		}

		error = set_clip(style, CSS_CLIP_RECT, &rect);
		if (error != CSS_OK)
			return error;
	}

	return CSS_OK;
}

/**
 * Compute absolute line-height
 *
 * \param style      Style to process
 * \param ex_size    Ex size, in ems
 * \return CSS_OK on success
 */
css_error compute_absolute_line_height(css_computed_style *style,
		const css_hint_length *ex_size,
		const css_unit_ctx *unit_ctx)
{
	css_fixed length = 0;
	css_unit unit = CSS_UNIT_PX;
	uint8_t type;
	css_error error;

	type = get_line_height(style, &length, &unit);

	if (type == CSS_LINE_HEIGHT_DIMENSION) {
		compute_calc(style, unit_ctx, &length, &unit);

		if (unit == CSS_UNIT_EX) {
			length = FMUL(length, ex_size->value);
			unit = ex_size->unit;
		}

		error = set_line_height(style, type, length, unit);
		if (error != CSS_OK)
			return error;
	}

	return CSS_OK;
}

/**
 * Compute the absolute values of {top,right,bottom,left}
 *
 * \param style      Style to process
 * \param ex_size    Ex size, in ems
 * \return CSS_OK on success
 */
css_error compute_absolute_sides(css_computed_style *style,
		const css_hint_length *ex_size,
		const css_unit_ctx *unit_ctx)
{
	css_error error;

	/* Calculate absolute lengths for sides */
	error = compute_absolute_length(style, ex_size, unit_ctx,
			get_top, set_top);
	if (error != CSS_OK)
		return error;

	error = compute_absolute_length(style, ex_size, unit_ctx,
			get_right, set_right);
	if (error != CSS_OK)
		return error;

	error = compute_absolute_length(style, ex_size, unit_ctx,
			get_bottom, set_bottom);
	if (error != CSS_OK)
		return error;

	error = compute_absolute_length(style, ex_size, unit_ctx,
			get_left, set_left);
	if (error != CSS_OK)
		return error;

	return CSS_OK;
}

/**
 * Compute absolute margins
 *
 * \param style      Style to process
 * \param ex_size    Ex size, in ems
 * \return CSS_OK on success
 */
css_error compute_absolute_margins(css_computed_style *style,
		const css_hint_length *ex_size,
		const css_unit_ctx *unit_ctx)
{
	css_error error;

	error = compute_absolute_length(style, ex_size, unit_ctx,
			get_margin_top, set_margin_top);
	if (error != CSS_OK)
		return error;

	error = compute_absolute_length(style, ex_size, unit_ctx,
			get_margin_right, set_margin_right);
	if (error != CSS_OK)
		return error;

	error = compute_absolute_length(style, ex_size, unit_ctx,
			get_margin_bottom, set_margin_bottom);
	if (error != CSS_OK)
		return error;

	error = compute_absolute_length(style, ex_size, unit_ctx,
			get_margin_left, set_margin_left);
	if (error != CSS_OK)
		return error;

	return CSS_OK;
}

/**
 * Compute absolute padding
 *
 * \param style      Style to process
 * \param ex_size    Ex size, in ems
 * \return CSS_OK on success
 */
css_error compute_absolute_padding(css_computed_style *style,
		const css_hint_length *ex_size,
		const css_unit_ctx *unit_ctx)
{
	css_error error;

	error = compute_absolute_length(style, ex_size, unit_ctx,
			get_padding_top, set_padding_top);
	if (error != CSS_OK)
		return error;

	error = compute_absolute_length(style, ex_size, unit_ctx,
			get_padding_right, set_padding_right);
	if (error != CSS_OK)
		return error;

	error = compute_absolute_length(style, ex_size, unit_ctx,
			get_padding_bottom, set_padding_bottom);
	if (error != CSS_OK)
		return error;

	error = compute_absolute_length(style, ex_size, unit_ctx,
			get_padding_left, set_padding_left);
	if (error != CSS_OK)
		return error;

	return CSS_OK;
}

/**
 * Compute absolute vertical-align
 *
 * \param style      Style to process
 * \param ex_size    Ex size, in ems
 * \return CSS_OK on success
 */
css_error compute_absolute_vertical_align(css_computed_style *style,
		const css_hint_length *ex_size,
		const css_unit_ctx *unit_ctx)
{
	css_fixed length = 0;
	css_unit unit = CSS_UNIT_PX;
	uint8_t type;
	css_error error;

	type = get_vertical_align(style, &length, &unit);

	if (type == CSS_VERTICAL_ALIGN_SET) {
		compute_calc(style, unit_ctx, &length, &unit);

		if (unit == CSS_UNIT_EX) {
			length = FMUL(length, ex_size->value);
			unit = ex_size->unit;
		}

		error = set_vertical_align(style, type, length, unit);
		if (error != CSS_OK)
			return error;
	}

	return CSS_OK;
}

/**
 * Compute the absolute value of length
 *
 * \param style      Style to process
 * \param ex_size    Ex size, in ems
 * \param get        Function to read length
 * \param set        Function to write length
 * \return CSS_OK on success
 */
css_error compute_absolute_length(css_computed_style *style,
		const css_hint_length *ex_size,
		const css_unit_ctx *unit_ctx,
		uint8_t (*get)(const css_computed_style *style,
				css_fixed *len, css_unit *unit),
		css_error (*set)(css_computed_style *style, uint8_t type,
				css_fixed len, css_unit unit))
{
	css_unit unit = CSS_UNIT_PX;
	css_fixed length;
	uint8_t type;

	type = get(style, &length, &unit);

	if (type == CSS_WIDTH_SET && unit == CSS_UNIT_CALC) {
		compute_calc(style, unit_ctx, &length, &unit);

		return set(style, type, length, unit);
	}

	if (type == CSS_WIDTH_SET && unit == CSS_UNIT_EX) {
		length = FMUL(length, ex_size->value);
		unit = ex_size->unit;

		return set(style, type, length, unit);
	}

	return CSS_OK;
}


/**
 * Compute the absolute value of length pair
 *
 * \param style      Style to process
 * \param ex_size    Ex size, in ems
 * \param get        Function to read length
 * \param set        Function to write length
 * \return CSS_OK on success
 */
css_error compute_absolute_length_pair(css_computed_style *style,
		const css_hint_length *ex_size,
		const css_unit_ctx *unit_ctx,
		uint8_t (*get)(const css_computed_style *style,
				css_fixed *len1, css_unit *unit1,
				css_fixed *len2, css_unit *unit2),
		css_error (*set)(css_computed_style *style, uint8_t type,
				css_fixed len1, css_unit unit1,
				css_fixed len2, css_unit unit2))
{
	css_fixed length1, length2;
	css_unit unit1, unit2;
	uint8_t type;

	type = get(style, &length1, &unit1, &length2, &unit2);

	if (type != CSS_BACKGROUND_POSITION_SET) {
		return CSS_OK;
	}

	compute_calc(style, unit_ctx, &length1, &unit1);

	if (unit1 == CSS_UNIT_EX) {
		length1 = FMUL(length1, ex_size->value);
		unit1 = ex_size->unit;
	}

	compute_calc(style, unit_ctx, &length2, &unit2);

	if (unit2 == CSS_UNIT_EX) {
		length2 = FMUL(length2, ex_size->value);
		unit2 = ex_size->unit;
	}

	return set(style, type, length1, unit1, length2, unit2);
}

/* ---- the rare block (select/rare.h) --------------------------------------- */

css_computed_rare *css__rare_alloc(css_computed_style *style)
{
	if (style->rare == NULL)
		style->rare = calloc(1, sizeof(css_computed_rare));

	return style->rare;
}

void css__rare_destroy(css_computed_rare *rare)
{
	if (rare == NULL)
		return;

	css__mask_destroy(rare->mask);
	css__clip_path_destroy(rare->clip_path);
	css__fonts_destroy(rare);
	css__misc_destroy(rare);
	css__border_image_destroy(rare->border_image);
	css__transitions_destroy(rare->transitions);
	free(rare);
}

bool css__rare_equal(const css_computed_rare *a, const css_computed_rare *b)
{
	static const css_computed_rare initial;

	if (a == b)
		return true;

	/* A block with nothing set in it equals no block at all. */
	if (a == NULL)
		a = &initial;
	if (b == NULL)
		b = &initial;

	if (memcmp(a, b, CSS_RARE_POD_SIZE) != 0)
		return false;

	return css__mask_equal(a->mask, b->mask) &&
			css__clip_path_equal(a->clip_path, b->clip_path) &&
			css__fonts_equal(a, b) && css__misc_equal(a, b) &&
			css__border_image_equal(a->border_image,
					b->border_image) &&
			css__transitions_equal(a->transitions, b->transitions);
}

const css_computed_mask *css_computed_mask_get(const css_computed_style *style)
{
	if (style->rare == NULL)
		return NULL;
	return style->rare->mask;
}

const css_computed_clip_path *css_computed_clip_path_get(
		const css_computed_style *style)
{
	if (style->rare == NULL || style->rare->clip_path == NULL ||
			style->rare->clip_path->type == CSS_CLIP_PATH_NONE)
		return NULL;
	return style->rare->clip_path;
}

uint8_t css_computed_scroll_margin(const css_computed_style *style,
		int side, css_fixed *length, css_unit *unit)
{
	return css__computed_scroll_margin(style, side & 3, length, unit);
}

uint8_t css_computed_scroll_padding(const css_computed_style *style,
		int side, css_fixed *length, css_unit *unit)
{
	return css__computed_scroll_padding(style, side & 3, length, unit);
}

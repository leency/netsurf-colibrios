/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2009 John-Mark Bell <jmb@netsurf-browser.org>
 */

#ifndef css_css__parse_properties_properties_h_
#define css_css__parse_properties_properties_h_

#include "stylesheet.h"
#include <libcss/computed.h>
#include "lex/lex.h"
#include "parse/language.h"
#include "parse/propstrings.h"

/**
 * Type of property handler function
 */
typedef css_error (*css_prop_handler)(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);

extern const css_prop_handler property_handlers[LAST_PROP + 1 - FIRST_PROP];

/** How many comma-separated background layers are kept. Beyond this a layer
 * is still parsed -- the declaration stays valid -- but not stored. Four
 * covers everything found in the wild (facebook.com's four-gradient edge
 * fades are the widest); eight is simply generous. */
#define CSS_BG_MAX_LAYERS 8

/**
 * One background layer, held as the sub-styles the longhand parsers wrote.
 *
 * The `background` shorthand has always parsed its components by handing the
 * token stream to the longhand parsers and merging what they produced. That
 * still happens for layer 0; the layers past it get their sub-styles
 * transcoded into one CSS_PROP_BACKGROUND_LAYERS value instead.
 */
struct css_bg_layer_styles {
	css_style *attachment;
	css_style *image;
	css_style *position;
	css_style *repeat;
	css_style *size;
	css_style *clip;	/**< From the second <box>, or the only one */
	css_style *origin;	/**< From the first <box>, or the only one */
	bool has_attachment;
	bool has_image;
	bool has_position;
	bool has_repeat;
};

void css__bg_layer_styles_destroy(struct css_bg_layer_styles *layer);
css_error css__bg_layer_styles_create(css_language *c,
		struct css_bg_layer_styles *layer);
css_error css__emit_background_layers(css_style *result,
		const struct css_bg_layer_styles *layers, uint32_t n,
		uint32_t fields);
css_error css__parse_background_layer_tail(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, uint32_t field,
		css_error (*parse_one)(css_language *c,
				const parserutils_vector *vector,
				int32_t *ctx, css_style *result));

css_error css__parse_align_content(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_align_items(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_align_self(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_azimuth(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_background(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_background_attachment(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_background_color(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_background_image(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_background_position(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_background_position_prop(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_object_position(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_transform_origin(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);

css_error css__parse_background_position_x(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);

css_error css__parse_accent_color(css_language *c,
		const parserutils_vector *vector, int *ctx,
		css_style *result);
css_error css__parse_background_position_y(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_background_repeat(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_background_repeat_prop(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_background_image_one(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_background_layers(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_background_size(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_background_size_prop(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_bottom(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_bottom_color(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_bottom_style(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_bottom_width(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_color(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_collapse(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_left(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_left_color(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_left_style(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_left_width(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_right(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_right_color(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_right_style(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_right_width(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_fill(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_stroke(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_aspect_ratio(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_box_shadow(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_image(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_pointer_events(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_mix_blend_mode(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_background_blend_mode(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_line_clamp(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_background_clip(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_scroll_snap_type(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_scroll_snap_align(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_justify_self(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_justify_items(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_place_items(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);

css_error css__parse_place_content(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);

css_error css__parse_place_self(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_transition(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_transition_duration(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_radius(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_top_left_radius(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_top_right_radius(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_bottom_right_radius(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_bottom_left_radius(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_spacing(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_style(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_top(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_top_color(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_top_style(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_top_width(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_width(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_bottom(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_box_sizing(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_break_after(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_break_before(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_break_inside(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_caption_side(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_clear(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_clip(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_color(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_columns(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_column_count(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_column_fill(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_column_gap(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_row_gap(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_gap(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_column_rule(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_column_rule_color(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_column_rule_style(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_column_rule_width(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_column_span(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_column_width(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_content(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_counter_increment(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_counter_reset(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_counter_set(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_cue(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_cue_after(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_cue_before(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_cursor(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_direction(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_display(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_elevation(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_empty_cells(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_fill_opacity(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_flex(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_flex_basis(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_flex_direction(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_flex_flow(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_flex_grow(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_flex_shrink(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_flex_wrap(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_overflow_wrap(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_float(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_font(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_font_family(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_font_size(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_font_style(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_font_variant(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_font_weight(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_height(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_inset(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_justify_content(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_left(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_letter_spacing(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_line_height(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_list_style(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_list_style_image(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_list_style_position(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_list_style_type(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_margin(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_margin_bottom(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_margin_left(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_margin_right(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_margin_top(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_max_height(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_max_width(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_min_height(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_min_width(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_grid_column(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_grid_column_end(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_grid_column_start(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_grid_row(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_grid_row_end(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_grid_row_start(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_mask(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);

css_error css__parse_grid_template_areas(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_grid_template_columns(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_grid_template_rows(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_grid(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_grid_template(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_grid_auto_columns(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_grid_auto_rows(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_grid_auto_flow(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_grid_area(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_object_fit(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_opacity(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_order(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_order_calc(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_orphans(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_outline(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_outline_color(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_outline_style(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_outline_width(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_text_wrap(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_overflow(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_overflow_x(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_overflow_y(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_padding(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_padding_bottom(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_padding_left(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_padding_right(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_padding_top(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_page_break_after(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_page_break_before(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_page_break_inside(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_pause(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_pause_after(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_pause_before(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_pitch_range(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_pitch(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_play_during(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_position(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_quotes(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_richness(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_right(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_speak_header(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_speak_numeral(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_speak_punctuation(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_speak(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_speech_rate(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_stress(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_stroke_opacity(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_table_layout(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_text_align(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_text_decoration(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_text_decoration_line(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_text_decoration_style(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_text_decoration_color(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_text_decoration_thickness(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_animation(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_animation_name(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_animation_direction(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_animation_fill_mode(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_animation_iteration_count(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_animation_play_state(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_text_indent(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_text_transform(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_top(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_unicode_bidi(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_vertical_align(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_visibility(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_voice_family(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_volume(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_white_space(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_widows(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_width(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_word_spacing(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_writing_mode(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_z_index(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);

css_error css__parse_mask_image(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);

css_error css__parse_transform(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);

/** Mapping from property bytecode index to bytecode unit class mask. */
extern const uint32_t property_unit_mask[CSS_N_PROPERTIES];

#define UNIT_MASK_AZIMUTH               (UNIT_ANGLE)
#define UNIT_MASK_BACKGROUND_ATTACHMENT (0)
#define UNIT_MASK_BACKGROUND_COLOR      (0)
#define UNIT_MASK_BACKGROUND_IMAGE      (0)
#define UNIT_MASK_BACKGROUND_POSITION   (UNIT_LENGTH | UNIT_PCT)
#define UNIT_MASK_BACKGROUND_SIZE       (UNIT_LENGTH | UNIT_PCT)
#define UNIT_MASK_BACKGROUND_REPEAT     (0)
#define UNIT_MASK_BORDER_COLLAPSE       (0)
#define UNIT_MASK_BORDER_SPACING        (UNIT_LENGTH)
#define UNIT_MASK_BORDER_TOP_LEFT_RADIUS     (UNIT_LENGTH | UNIT_PCT)
#define UNIT_MASK_BORDER_TOP_RIGHT_RADIUS    (UNIT_LENGTH | UNIT_PCT)
#define UNIT_MASK_BORDER_BOTTOM_RIGHT_RADIUS (UNIT_LENGTH | UNIT_PCT)
#define UNIT_MASK_BORDER_BOTTOM_LEFT_RADIUS  (UNIT_LENGTH | UNIT_PCT)
#define UNIT_MASK_FILL                  (0)
#define UNIT_MASK_STROKE                (0)
#define UNIT_MASK_ASPECT_RATIO          (0)
#define UNIT_MASK_BOX_SHADOW            (UNIT_LENGTH)
#define UNIT_MASK_POINTER_EVENTS        (0)
#define UNIT_MASK_MIX_BLEND_MODE        (0)
#define UNIT_MASK_BACKGROUND_BLEND_MODE (0)
#define UNIT_MASK_TRANSITION_DURATION  (UNIT_TIME)
#define UNIT_MASK_SCROLL_MARGIN         (UNIT_LENGTH)
#define UNIT_MASK_SCROLL_PADDING        (UNIT_LENGTH | UNIT_PCT)
#define UNIT_MASK_SCROLL_SNAP_TYPE     (0)
#define UNIT_MASK_SCROLL_SNAP_ALIGN    (0)
#define UNIT_MASK_JUSTIFY_ITEMS        (0)
#define UNIT_MASK_JUSTIFY_SELF         (0)
#define UNIT_MASK_LINE_CLAMP            (0)
#define UNIT_MASK_BACKGROUND_CLIP       (0)
#define UNIT_MASK_BACKGROUND_LAYERS     (UNIT_LENGTH | UNIT_PCT)
#define UNIT_MASK_BORDER_SIDE_COLOR     (0)
#define UNIT_MASK_BORDER_SIDE_STYLE     (0)
#define UNIT_MASK_BORDER_SIDE_WIDTH     (UNIT_LENGTH)
#define UNIT_MASK_BOTTOM                (UNIT_LENGTH | UNIT_PCT)
#define UNIT_MASK_CAPTION_SIDE          (0)
#define UNIT_MASK_CLEAR                 (0)
#define UNIT_MASK_CLIP                  (UNIT_LENGTH)
#define UNIT_MASK_COLOR                 (0)
#define UNIT_MASK_CONTENT               (0)
#define UNIT_MASK_COUNTER_INCREMENT     (0)
#define UNIT_MASK_COUNTER_RESET         (0)
#define UNIT_MASK_CUE_AFTER             (0)
#define UNIT_MASK_CUE_BEFORE            (0)
#define UNIT_MASK_CURSOR                (0)
#define UNIT_MASK_DIRECTION             (0)
#define UNIT_MASK_DISPLAY               (0)
#define UNIT_MASK_ELEVATION             (UNIT_ANGLE)
#define UNIT_MASK_EMPTY_CELLS           (0)
#define UNIT_MASK_FLOAT                 (0)
#define UNIT_MASK_FONT_FAMILY           (0)
#define UNIT_MASK_FONT_SIZE             (UNIT_LENGTH | UNIT_PCT)
#define UNIT_MASK_FONT_STYLE            (0)
#define UNIT_MASK_FONT_VARIANT          (0)
#define UNIT_MASK_FONT_WEIGHT           (0)
#define UNIT_MASK_HEIGHT                (UNIT_LENGTH | UNIT_PCT)
#define UNIT_MASK_LEFT                  (UNIT_LENGTH | UNIT_PCT)
#define UNIT_MASK_LETTER_SPACING        (UNIT_LENGTH)
#define UNIT_MASK_LINE_HEIGHT           (UNIT_LENGTH | UNIT_PCT)
#define UNIT_MASK_LIST_STYLE_IMAGE      (0)
#define UNIT_MASK_LIST_STYLE_POSITION   (0)
#define UNIT_MASK_LIST_STYLE_TYPE       (0)
#define UNIT_MASK_MARGIN_SIDE           (UNIT_LENGTH | UNIT_PCT)
#define UNIT_MASK_MAX_HEIGHT            (UNIT_LENGTH | UNIT_PCT)
#define UNIT_MASK_MAX_WIDTH             (UNIT_LENGTH | UNIT_PCT)
#define UNIT_MASK_MIN_HEIGHT            (UNIT_LENGTH | UNIT_PCT)
#define UNIT_MASK_MIN_WIDTH             (UNIT_LENGTH | UNIT_PCT)
#define UNIT_MASK_ORPHANS               (0)
#define UNIT_MASK_OUTLINE_COLOR         (0)
#define UNIT_MASK_OUTLINE_STYLE         (0)
#define UNIT_MASK_OUTLINE_WIDTH         (UNIT_LENGTH)
#define UNIT_MASK_OVERFLOW_X            (0)
#define UNIT_MASK_PADDING_SIDE          (UNIT_LENGTH | UNIT_PCT)
#define UNIT_MASK_PAGE_BREAK_AFTER      (0)
#define UNIT_MASK_PAGE_BREAK_BEFORE     (0)
#define UNIT_MASK_PAGE_BREAK_INSIDE     (0)
#define UNIT_MASK_PAUSE_AFTER           (UNIT_TIME | UNIT_PCT)
#define UNIT_MASK_PAUSE_BEFORE          (UNIT_TIME | UNIT_PCT)
#define UNIT_MASK_PITCH_RANGE           (0)
#define UNIT_MASK_PITCH                 (UNIT_FREQ)
#define UNIT_MASK_PLAY_DURING           (0)
#define UNIT_MASK_POSITION              (0)
#define UNIT_MASK_QUOTES                (0)
#define UNIT_MASK_RICHNESS              (0)
#define UNIT_MASK_RIGHT                 (UNIT_LENGTH | UNIT_PCT)
#define UNIT_MASK_SPEAK_HEADER          (0)
#define UNIT_MASK_SPEAK_NUMERAL         (0)
#define UNIT_MASK_SPEAK_PUNCTUATION     (0)
#define UNIT_MASK_SPEAK                 (0)
#define UNIT_MASK_SPEECH_RATE           (0)
#define UNIT_MASK_STRESS                (0)
#define UNIT_MASK_TABLE_LAYOUT          (0)
#define UNIT_MASK_TEXT_ALIGN            (0)
#define UNIT_MASK_TEXT_DECORATION       (0)
#define UNIT_MASK_TEXT_DECORATION_STYLE (0)
#define UNIT_MASK_TEXT_DECORATION_THICKNESS (UNIT_LENGTH | UNIT_PCT)
#define UNIT_MASK_TEXT_DECORATION_COLOR (0)
#define UNIT_MASK_ACCENT_COLOR          (0)
#define UNIT_MASK_TEXT_INDENT           (UNIT_LENGTH | UNIT_PCT)
#define UNIT_MASK_TEXT_TRANSFORM        (0)
#define UNIT_MASK_TOP                   (UNIT_LENGTH | UNIT_PCT)
#define UNIT_MASK_UNICODE_BIDI          (0)
#define UNIT_MASK_VERTICAL_ALIGN        (UNIT_LENGTH | UNIT_PCT)
#define UNIT_MASK_VISIBILITY            (0)
#define UNIT_MASK_VOICE_FAMILY          (0)
#define UNIT_MASK_VOLUME                (UNIT_PCT)
#define UNIT_MASK_WHITE_SPACE           (0)
#define UNIT_MASK_WIDOWS                (0)
#define UNIT_MASK_WIDTH                 (UNIT_LENGTH | UNIT_PCT)
#define UNIT_MASK_WORD_SPACING          (UNIT_LENGTH)
#define UNIT_MASK_Z_INDEX               (0)
#define UNIT_MASK_OPACITY               (0)
#define UNIT_MASK_FILL_OPACITY          (0)
#define UNIT_MASK_STROKE_OPACITY        (0)
#define UNIT_MASK_BREAK_AFTER           (0)
#define UNIT_MASK_BREAK_BEFORE          (0)
#define UNIT_MASK_BREAK_INSIDE          (0)
#define UNIT_MASK_COLUMN_COUNT          (0)
#define UNIT_MASK_COLUMN_FILL           (0)
/* A percentage gap is valid (CSS Box Alignment 3 8.3) and resolves
 * against the container's content box; layout does that in lh__gap_px(). */
#define UNIT_MASK_COLUMN_GAP            (UNIT_LENGTH | UNIT_PCT)
#define UNIT_MASK_COLUMN_RULE_COLOR     (0)
#define UNIT_MASK_COLUMN_RULE_STYLE     (0)
#define UNIT_MASK_COLUMN_RULE_WIDTH     (UNIT_LENGTH)
#define UNIT_MASK_COLUMN_SPAN           (0)
#define UNIT_MASK_COLUMN_WIDTH          (UNIT_LENGTH)
#define UNIT_MASK_WRITING_MODE          (0)
#define UNIT_MASK_OVERFLOW_Y            (0)
#define UNIT_MASK_BOX_SIZING            (0)
#define UNIT_MASK_ALIGN_CONTENT         (0)
#define UNIT_MASK_ALIGN_ITEMS           (0)
#define UNIT_MASK_ALIGN_SELF            (0)
#define UNIT_MASK_FLEX_BASIS            (UNIT_LENGTH | UNIT_PCT)
#define UNIT_MASK_FLEX_DIRECTION        (0)
#define UNIT_MASK_FLEX_GROW             (0)
#define UNIT_MASK_FLEX_SHRINK           (0)
#define UNIT_MASK_FLEX_WRAP             (0)
#define UNIT_MASK_JUSTIFY_CONTENT       (0)
#define UNIT_MASK_ORDER                 (0)
#define UNIT_MASK_MASK_IMAGE            (0)
#define UNIT_MASK_TRANSFORM             (UNIT_ANGLE | UNIT_LENGTH | UNIT_PCT)
#define UNIT_MASK_ROW_GAP               (UNIT_LENGTH | UNIT_PCT)
/* The animation longhands carry no lengths: a name, three keyword sets and a
 * bare number. The times the shorthand accepts are stepped over, not stored. */
#define UNIT_MASK_ANIMATION_NAME             (0)
#define UNIT_MASK_ANIMATION_DIRECTION        (0)
#define UNIT_MASK_ANIMATION_FILL_MODE        (0)
#define UNIT_MASK_ANIMATION_ITERATION_COUNT  (0)
#define UNIT_MASK_ANIMATION_PLAY_STATE       (0)
/* addmisc.py */
#define UNIT_MASK_TAB_SIZE                 (UNIT_LENGTH)
#define UNIT_MASK_IMAGE_ORIENTATION        (UNIT_ANGLE)
#define UNIT_MASK_BORDER_IMAGE_WIDTH       (UNIT_LENGTH | UNIT_PCT)
#define UNIT_MASK_BORDER_IMAGE_OUTSET      (UNIT_LENGTH)
#define UNIT_MASK_TRANSLATE                (UNIT_LENGTH | UNIT_PCT)
#define UNIT_MASK_ROTATE                   (UNIT_ANGLE)
#define UNIT_MASK_PERSPECTIVE              (UNIT_LENGTH)
#define UNIT_MASK_TRANSFORM_ORIGIN         (UNIT_LENGTH | UNIT_PCT)

/* Added by hosttools/addprops.py. */
css_error css__parse_text_align_last(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_word_break(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_line_break(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_hyphens(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_text_wrap_mode(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_text_wrap_style(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_white_space_collapse(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_text_group_align(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_text_decoration_skip_ink(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_text_decoration_skip_box(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_text_orientation(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_overflow_block(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_overflow_inline(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_overflow_anchor(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_overscroll_behavior_x(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_overscroll_behavior_y(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_overscroll_behavior_inline(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_overscroll_behavior_block(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_scrollbar_width(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_scroll_snap_stop(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_isolation(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_transform_box(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_transform_style(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_backface_visibility(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_box_decoration_break(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_background_origin(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_font_kerning(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_font_variant_caps(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_font_variant_position(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_font_variant_emoji(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_font_optical_sizing(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_font_synthesis_weight(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_font_synthesis_style(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_font_synthesis_small_caps(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_font_stretch(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_print_color_adjust(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_forced_color_adjust(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_mask_type(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_clip_rule(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_fill_rule(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_text_anchor(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_dominant_baseline(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_alignment_baseline(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_baseline_source(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_text_box_trim(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_user_select(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_resize(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_caret_shape(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_field_sizing(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_input_security(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_appearance(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_image_rendering(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_ruby_align(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_ruby_overhang(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_ruby_merge(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_marker_side(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_math_style(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_math_shift(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);

/* CSS Logical Properties 1 (addlogical.py) */
css_error css__parse_margin_block_start(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_margin_block_end(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_margin_inline_start(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_margin_inline_end(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_padding_block_start(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_padding_block_end(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_padding_inline_start(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_padding_inline_end(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_inset_block_start(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_inset_block_end(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_inset_inline_start(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_inset_inline_end(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_block_size(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_inline_size(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_min_block_size(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_min_inline_size(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_max_block_size(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_max_inline_size(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_block_start_width(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_block_end_width(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_inline_start_width(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_inline_end_width(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_block_start_style(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_block_end_style(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_inline_start_style(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_inline_end_style(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_block_start_color(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_block_end_color(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_inline_start_color(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_inline_end_color(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_start_start_radius(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_start_end_radius(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_end_start_radius(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_end_end_radius(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_margin_block(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_margin_inline(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_padding_block(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_padding_inline(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_inset_block(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_inset_inline(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_block(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_inline(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_block_start(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_block_end(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_inline_start(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_inline_end(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_block_width(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_block_style(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_block_color(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_inline_width(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_inline_style(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_inline_color(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);

/* Box sizes, all twelve (size.c). */
css_error css__parse_size_op(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, enum css_properties_e op);

/* CSS Scroll Snap 1, flow-relative (addscroll.py) */
css_error css__parse_scroll_margin_block_start(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_scroll_margin_block_end(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_scroll_margin_inline_start(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_scroll_margin_inline_end(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_scroll_padding_block_start(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_scroll_padding_block_end(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_scroll_padding_inline_start(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_scroll_padding_inline_end(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);

/* CSS Scroll Snap 1 (addscroll.py) */
css_error css__parse_scroll_margin_top(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_scroll_margin_right(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_scroll_margin_bottom(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_scroll_margin_left(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_scroll_padding_top(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_scroll_padding_right(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_scroll_padding_bottom(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_scroll_padding_left(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_scroll_margin(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_scroll_margin_block(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_scroll_margin_inline(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_scroll_padding(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_scroll_padding_block(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_scroll_padding_inline(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);

/* CSS Masking 1 (addmask.py) */
css_error css__parse_mask_images(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_mask_mode(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_mask_repeat(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_mask_position(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_mask_clip(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_mask_origin(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_mask_size(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_mask_composite(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_clip_path(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);

/* CSS Fonts 3/4 (addfonts.py) */
css_error css__parse_font_size_adjust(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_font_variant_ligatures(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_font_variant_numeric(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_font_variant_east_asian(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_font_variant_alternates(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_font_feature_settings(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_font_variation_settings(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_font_language_override(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_font_palette(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_font_synthesis(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);

/* CSS UI 3/4, Text 3, Will Change, Containment, Images 3 (addmisc.py) */
css_error css__parse_text_overflow(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_outline_offset(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_caret_color(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_will_change(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_contain(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_content_visibility(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_tab_size(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_image_orientation(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);

/* CSS Backgrounds 3 border-image longhands (addmisc.py) */
css_error css__parse_border_image_source(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_image_slice(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_image_width(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_image_outset(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_border_image_repeat(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);

/* CSS Transitions 1 / Animations 1 timing longhands (addmisc.py) */
css_error css__parse_transition_property(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_transition_timing_function(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_transition_delay(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_animation_duration(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_animation_timing_function(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_animation_delay(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);

/* CSS Transforms 2 individual properties (addmisc.py) */
css_error css__parse_translate(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_scale(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_rotate(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_perspective(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_perspective_origin(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);

/* Shared by the timing longhands, the transition shorthand and the animation
 * shorthand (parse/properties/timing.c, transition.c). */
css_fixed css__time_ms(const css_token *token, bool *negative);
css_error css__emit_transition_duration(css_style *result, css_fixed ms);
css_error css__parse_timing_function(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_timing_function *out);
css_error css__emit_timing_function(css_style *result,
		const css_timing_function *f);
css_error css__emit_timing_list(css_style *result, enum css_properties_e op,
		const css_timing_function *fns, uint32_t n);
css_error css__emit_time_list(css_style *result, enum css_properties_e op,
		const css_fixed *ms, uint32_t n);
css_error css__emit_transition_property(css_style *result,
		const uint32_t *snumbers, uint32_t n, bool none);

/* CSS Text Decoration 3 (addbatch3.py) */
css_error css__parse_text_underline_position(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_text_emphasis_style(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_text_emphasis_color(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_text_emphasis_position(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);

/* text-emphasis shorthand (addbatch3.py) */
css_error css__parse_text_emphasis(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);

/* Pointer Events, Color Adjust 1, Scrollbars 1 (addbatch3.py) */
css_error css__parse_touch_action(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_color_scheme(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);
css_error css__parse_scrollbar_color(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);

/* Added by hosttools/addprops.py. */
css_error css__parse_text_justify(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result);

#endif

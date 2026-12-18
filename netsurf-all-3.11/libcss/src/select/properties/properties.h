/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2009 John-Mark Bell <jmb@netsurf-browser.org>
 */

#ifndef css_select_properties_h_
#define css_select_properties_h_

#include <libcss/errors.h>
#include <libcss/computed.h>

#include "stylesheet.h"
#include "select/select.h"

#define PROPERTY_FUNCS(pname)                                           \
  css_error css__cascade_##pname (uint32_t opv, css_style *style, css_select_state *state); \
  css_error css__set_##pname##_from_hint(const css_hint *hint, css_computed_style *style); \
  css_error css__initial_##pname (css_select_state *state);                  \
  css_error css__copy_##pname (const css_computed_style *from, css_computed_style *to); \
  css_error css__compose_##pname (const css_computed_style *parent, const css_computed_style *child, css_computed_style *result); \
  uint32_t destroy_##pname (void *bytecode)

PROPERTY_FUNCS(align_content);
PROPERTY_FUNCS(align_items);
PROPERTY_FUNCS(align_self);
PROPERTY_FUNCS(azimuth);
PROPERTY_FUNCS(background_attachment);
PROPERTY_FUNCS(background_color);
PROPERTY_FUNCS(background_image);
PROPERTY_FUNCS(mask_image);
PROPERTY_FUNCS(transform);
PROPERTY_FUNCS(transform_origin);
PROPERTY_FUNCS(object_position);
PROPERTY_FUNCS(background_layers);
PROPERTY_FUNCS(background_position);
PROPERTY_FUNCS(background_position_x);
PROPERTY_FUNCS(background_position_y);
PROPERTY_FUNCS(background_repeat);
PROPERTY_FUNCS(background_size);
PROPERTY_FUNCS(object_fit);
PROPERTY_FUNCS(grid_column_start);
PROPERTY_FUNCS(grid_column_end);
PROPERTY_FUNCS(grid_row_start);
PROPERTY_FUNCS(grid_row_end);
PROPERTY_FUNCS(grid_template_columns);
PROPERTY_FUNCS(grid_template_rows);
PROPERTY_FUNCS(grid_auto_columns);
PROPERTY_FUNCS(grid_auto_rows);
PROPERTY_FUNCS(grid_auto_flow);
PROPERTY_FUNCS(grid_template_areas);
PROPERTY_FUNCS(border_collapse);
PROPERTY_FUNCS(border_spacing);
PROPERTY_FUNCS(border_top_left_radius);
PROPERTY_FUNCS(border_top_right_radius);
PROPERTY_FUNCS(border_bottom_right_radius);
PROPERTY_FUNCS(border_bottom_left_radius);
PROPERTY_FUNCS(border_top_color);
PROPERTY_FUNCS(border_right_color);
PROPERTY_FUNCS(border_bottom_color);
PROPERTY_FUNCS(border_left_color);
PROPERTY_FUNCS(border_top_style);
PROPERTY_FUNCS(border_right_style);
PROPERTY_FUNCS(border_bottom_style);
PROPERTY_FUNCS(border_left_style);
PROPERTY_FUNCS(border_top_width);
PROPERTY_FUNCS(border_right_width);
PROPERTY_FUNCS(border_bottom_width);
PROPERTY_FUNCS(border_left_width);
PROPERTY_FUNCS(bottom);
PROPERTY_FUNCS(box_sizing);
PROPERTY_FUNCS(break_after);
PROPERTY_FUNCS(break_before);
PROPERTY_FUNCS(break_inside);
PROPERTY_FUNCS(caption_side);
PROPERTY_FUNCS(clear);
PROPERTY_FUNCS(clip);
PROPERTY_FUNCS(color);
PROPERTY_FUNCS(column_count);
PROPERTY_FUNCS(column_fill);
PROPERTY_FUNCS(column_gap);
PROPERTY_FUNCS(row_gap);
PROPERTY_FUNCS(fill);
PROPERTY_FUNCS(stroke);
PROPERTY_FUNCS(aspect_ratio);
PROPERTY_FUNCS(box_shadow);
PROPERTY_FUNCS(border_image);
PROPERTY_FUNCS(pointer_events);
PROPERTY_FUNCS(background_clip);
PROPERTY_FUNCS(mix_blend_mode);
PROPERTY_FUNCS(background_blend_mode);
PROPERTY_FUNCS(line_clamp);
PROPERTY_FUNCS(scroll_snap_type);
PROPERTY_FUNCS(scroll_snap_align);
PROPERTY_FUNCS(justify_items);
PROPERTY_FUNCS(justify_self);
PROPERTY_FUNCS(transition_duration);
PROPERTY_FUNCS(column_rule_color);
PROPERTY_FUNCS(column_rule_style);
PROPERTY_FUNCS(column_rule_width);
PROPERTY_FUNCS(column_span);
PROPERTY_FUNCS(column_width);
PROPERTY_FUNCS(content);
PROPERTY_FUNCS(counter_increment);
PROPERTY_FUNCS(counter_reset);
PROPERTY_FUNCS(cue_after);
PROPERTY_FUNCS(cue_before);
PROPERTY_FUNCS(cursor);
PROPERTY_FUNCS(direction);
PROPERTY_FUNCS(display);
PROPERTY_FUNCS(elevation);
PROPERTY_FUNCS(empty_cells);
PROPERTY_FUNCS(fill_opacity);
PROPERTY_FUNCS(flex_basis);
PROPERTY_FUNCS(flex_direction);
PROPERTY_FUNCS(flex_grow);
PROPERTY_FUNCS(flex_shrink);
PROPERTY_FUNCS(flex_wrap);
PROPERTY_FUNCS(overflow_wrap);
PROPERTY_FUNCS(float);
PROPERTY_FUNCS(font_family);
PROPERTY_FUNCS(font_size);
PROPERTY_FUNCS(font_style);
PROPERTY_FUNCS(font_variant);
PROPERTY_FUNCS(font_weight);
PROPERTY_FUNCS(height);
PROPERTY_FUNCS(justify_content);
PROPERTY_FUNCS(left);
PROPERTY_FUNCS(letter_spacing);
PROPERTY_FUNCS(line_height);
PROPERTY_FUNCS(list_style_image);
PROPERTY_FUNCS(list_style_position);
PROPERTY_FUNCS(list_style_type);
PROPERTY_FUNCS(margin_top);
PROPERTY_FUNCS(margin_right);
PROPERTY_FUNCS(margin_bottom);
PROPERTY_FUNCS(margin_left);
PROPERTY_FUNCS(max_height);
PROPERTY_FUNCS(max_width);
PROPERTY_FUNCS(min_height);
PROPERTY_FUNCS(min_width);
PROPERTY_FUNCS(opacity);
PROPERTY_FUNCS(order);
PROPERTY_FUNCS(orphans);
PROPERTY_FUNCS(outline_color);
PROPERTY_FUNCS(outline_style);
PROPERTY_FUNCS(outline_width);
PROPERTY_FUNCS(overflow_x);
PROPERTY_FUNCS(overflow_y);
PROPERTY_FUNCS(padding_top);
PROPERTY_FUNCS(padding_right);
PROPERTY_FUNCS(padding_bottom);
PROPERTY_FUNCS(padding_left);
PROPERTY_FUNCS(page_break_after);
PROPERTY_FUNCS(page_break_before);
PROPERTY_FUNCS(page_break_inside);
PROPERTY_FUNCS(pause_after);
PROPERTY_FUNCS(pause_before);
PROPERTY_FUNCS(pitch_range);
PROPERTY_FUNCS(pitch);
PROPERTY_FUNCS(play_during);
PROPERTY_FUNCS(position);
PROPERTY_FUNCS(quotes);
PROPERTY_FUNCS(richness);
PROPERTY_FUNCS(right);
PROPERTY_FUNCS(speak_header);
PROPERTY_FUNCS(speak_numeral);
PROPERTY_FUNCS(speak_punctuation);
PROPERTY_FUNCS(speak);
PROPERTY_FUNCS(speech_rate);
PROPERTY_FUNCS(stress);
PROPERTY_FUNCS(stroke_opacity);
PROPERTY_FUNCS(table_layout);
PROPERTY_FUNCS(text_align);
PROPERTY_FUNCS(text_decoration);
PROPERTY_FUNCS(text_decoration_style);
PROPERTY_FUNCS(text_decoration_color);
PROPERTY_FUNCS(accent_color);
PROPERTY_FUNCS(text_decoration_thickness);
PROPERTY_FUNCS(text_indent);
PROPERTY_FUNCS(text_transform);
PROPERTY_FUNCS(top);
PROPERTY_FUNCS(unicode_bidi);
PROPERTY_FUNCS(vertical_align);
PROPERTY_FUNCS(visibility);
PROPERTY_FUNCS(voice_family);
PROPERTY_FUNCS(volume);
PROPERTY_FUNCS(white_space);
PROPERTY_FUNCS(widows);
PROPERTY_FUNCS(width);
PROPERTY_FUNCS(word_spacing);
PROPERTY_FUNCS(writing_mode);
PROPERTY_FUNCS(z_index);
PROPERTY_FUNCS(animation_name);
PROPERTY_FUNCS(animation_direction);
PROPERTY_FUNCS(animation_fill_mode);
PROPERTY_FUNCS(animation_iteration_count);
PROPERTY_FUNCS(animation_play_state);

#undef PROPERTY_FUNCS

/* Added by hosttools/addprops.py: parsed, not computed. */
css_error css__cascade_text_align_last(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_text_align_last_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_text_align_last(css_select_state *state);
css_error css__copy_text_align_last(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_text_align_last(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_word_break(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_word_break_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_word_break(css_select_state *state);
css_error css__copy_word_break(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_word_break(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_line_break(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_line_break_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_line_break(css_select_state *state);
css_error css__copy_line_break(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_line_break(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_hyphens(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_hyphens_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_hyphens(css_select_state *state);
css_error css__copy_hyphens(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_hyphens(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
/* Rewrite the wrapping half of a `white-space` computed value, leaving the
 * whitespace-collapsing half alone. Defined in text_wrap_mode.c. */
uint8_t css__white_space_set_wrap(uint8_t ws, bool wrap);

css_error css__cascade_text_wrap_mode(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_text_wrap_mode_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_text_wrap_mode(css_select_state *state);
css_error css__copy_text_wrap_mode(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_text_wrap_mode(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_text_wrap_style(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_text_wrap_style_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_text_wrap_style(css_select_state *state);
css_error css__copy_text_wrap_style(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_text_wrap_style(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_white_space_collapse(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_white_space_collapse_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_white_space_collapse(css_select_state *state);
css_error css__copy_white_space_collapse(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_white_space_collapse(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_text_group_align(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_text_group_align_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_text_group_align(css_select_state *state);
css_error css__copy_text_group_align(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_text_group_align(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_text_decoration_skip_ink(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_text_decoration_skip_ink_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_text_decoration_skip_ink(css_select_state *state);
css_error css__copy_text_decoration_skip_ink(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_text_decoration_skip_ink(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_text_decoration_skip_box(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_text_decoration_skip_box_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_text_decoration_skip_box(css_select_state *state);
css_error css__copy_text_decoration_skip_box(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_text_decoration_skip_box(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_text_orientation(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_text_orientation_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_text_orientation(css_select_state *state);
css_error css__copy_text_orientation(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_text_orientation(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_overflow_block(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_overflow_block_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_overflow_block(css_select_state *state);
css_error css__copy_overflow_block(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_overflow_block(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_overflow_inline(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_overflow_inline_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_overflow_inline(css_select_state *state);
css_error css__copy_overflow_inline(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_overflow_inline(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_overflow_anchor(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_overflow_anchor_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_overflow_anchor(css_select_state *state);
css_error css__copy_overflow_anchor(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_overflow_anchor(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_overscroll_behavior_x(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_overscroll_behavior_x_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_overscroll_behavior_x(css_select_state *state);
css_error css__copy_overscroll_behavior_x(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_overscroll_behavior_x(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_overscroll_behavior_y(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_overscroll_behavior_y_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_overscroll_behavior_y(css_select_state *state);
css_error css__copy_overscroll_behavior_y(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_overscroll_behavior_y(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_overscroll_behavior_inline(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_overscroll_behavior_inline_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_overscroll_behavior_inline(css_select_state *state);
css_error css__copy_overscroll_behavior_inline(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_overscroll_behavior_inline(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_overscroll_behavior_block(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_overscroll_behavior_block_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_overscroll_behavior_block(css_select_state *state);
css_error css__copy_overscroll_behavior_block(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_overscroll_behavior_block(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_scrollbar_width(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_scrollbar_width_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_scrollbar_width(css_select_state *state);
css_error css__copy_scrollbar_width(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_scrollbar_width(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_scroll_snap_stop(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_scroll_snap_stop_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_scroll_snap_stop(css_select_state *state);
css_error css__copy_scroll_snap_stop(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_scroll_snap_stop(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_isolation(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_isolation_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_isolation(css_select_state *state);
css_error css__copy_isolation(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_isolation(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_transform_box(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_transform_box_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_transform_box(css_select_state *state);
css_error css__copy_transform_box(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_transform_box(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_transform_style(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_transform_style_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_transform_style(css_select_state *state);
css_error css__copy_transform_style(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_transform_style(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_backface_visibility(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_backface_visibility_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_backface_visibility(css_select_state *state);
css_error css__copy_backface_visibility(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_backface_visibility(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_box_decoration_break(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_box_decoration_break_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_box_decoration_break(css_select_state *state);
css_error css__copy_box_decoration_break(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_box_decoration_break(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_background_origin(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_background_origin_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_background_origin(css_select_state *state);
css_error css__copy_background_origin(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_background_origin(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_font_kerning(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_font_kerning_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_font_kerning(css_select_state *state);
css_error css__copy_font_kerning(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_font_kerning(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_font_variant_caps(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_font_variant_caps_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_font_variant_caps(css_select_state *state);
css_error css__copy_font_variant_caps(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_font_variant_caps(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_font_variant_position(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_font_variant_position_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_font_variant_position(css_select_state *state);
css_error css__copy_font_variant_position(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_font_variant_position(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_font_variant_emoji(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_font_variant_emoji_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_font_variant_emoji(css_select_state *state);
css_error css__copy_font_variant_emoji(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_font_variant_emoji(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_font_optical_sizing(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_font_optical_sizing_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_font_optical_sizing(css_select_state *state);
css_error css__copy_font_optical_sizing(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_font_optical_sizing(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_font_synthesis_weight(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_font_synthesis_weight_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_font_synthesis_weight(css_select_state *state);
css_error css__copy_font_synthesis_weight(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_font_synthesis_weight(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_font_synthesis_style(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_font_synthesis_style_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_font_synthesis_style(css_select_state *state);
css_error css__copy_font_synthesis_style(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_font_synthesis_style(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_font_synthesis_small_caps(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_font_synthesis_small_caps_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_font_synthesis_small_caps(css_select_state *state);
css_error css__copy_font_synthesis_small_caps(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_font_synthesis_small_caps(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_font_stretch(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_font_stretch_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_font_stretch(css_select_state *state);
css_error css__copy_font_stretch(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_font_stretch(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_print_color_adjust(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_print_color_adjust_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_print_color_adjust(css_select_state *state);
css_error css__copy_print_color_adjust(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_print_color_adjust(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_forced_color_adjust(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_forced_color_adjust_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_forced_color_adjust(css_select_state *state);
css_error css__copy_forced_color_adjust(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_forced_color_adjust(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_mask_type(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_mask_type_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_mask_type(css_select_state *state);
css_error css__copy_mask_type(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_mask_type(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_clip_rule(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_clip_rule_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_clip_rule(css_select_state *state);
css_error css__copy_clip_rule(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_clip_rule(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_fill_rule(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_fill_rule_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_fill_rule(css_select_state *state);
css_error css__copy_fill_rule(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_fill_rule(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_text_anchor(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_text_anchor_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_text_anchor(css_select_state *state);
css_error css__copy_text_anchor(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_text_anchor(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_dominant_baseline(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_dominant_baseline_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_dominant_baseline(css_select_state *state);
css_error css__copy_dominant_baseline(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_dominant_baseline(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_alignment_baseline(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_alignment_baseline_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_alignment_baseline(css_select_state *state);
css_error css__copy_alignment_baseline(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_alignment_baseline(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_baseline_source(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_baseline_source_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_baseline_source(css_select_state *state);
css_error css__copy_baseline_source(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_baseline_source(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_text_box_trim(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_text_box_trim_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_text_box_trim(css_select_state *state);
css_error css__copy_text_box_trim(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_text_box_trim(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_user_select(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_user_select_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_user_select(css_select_state *state);
css_error css__copy_user_select(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_user_select(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_resize(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_resize_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_resize(css_select_state *state);
css_error css__copy_resize(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_resize(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_caret_shape(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_caret_shape_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_caret_shape(css_select_state *state);
css_error css__copy_caret_shape(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_caret_shape(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_field_sizing(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_field_sizing_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_field_sizing(css_select_state *state);
css_error css__copy_field_sizing(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_field_sizing(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_input_security(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_input_security_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_input_security(css_select_state *state);
css_error css__copy_input_security(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_input_security(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_appearance(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_appearance_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_appearance(css_select_state *state);
css_error css__copy_appearance(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_appearance(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_image_rendering(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_image_rendering_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_image_rendering(css_select_state *state);
css_error css__copy_image_rendering(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_image_rendering(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_ruby_align(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_ruby_align_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_ruby_align(css_select_state *state);
css_error css__copy_ruby_align(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_ruby_align(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_ruby_overhang(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_ruby_overhang_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_ruby_overhang(css_select_state *state);
css_error css__copy_ruby_overhang(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_ruby_overhang(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_ruby_merge(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_ruby_merge_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_ruby_merge(css_select_state *state);
css_error css__copy_ruby_merge(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_ruby_merge(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_marker_side(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_marker_side_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_marker_side(css_select_state *state);
css_error css__copy_marker_side(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_marker_side(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_math_style(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_math_style_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_math_style(css_select_state *state);
css_error css__copy_math_style(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_math_style(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_math_shift(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_math_shift_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_math_shift(css_select_state *state);
css_error css__copy_math_shift(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_math_shift(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);

/* CSS Logical Properties 1 (addlogical.py) */
css_error css__cascade_margin_block_start(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_margin_block_start_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_margin_block_start(css_select_state *state);
css_error css__copy_margin_block_start(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_margin_block_start(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_margin_block_end(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_margin_block_end_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_margin_block_end(css_select_state *state);
css_error css__copy_margin_block_end(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_margin_block_end(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_margin_inline_start(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_margin_inline_start_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_margin_inline_start(css_select_state *state);
css_error css__copy_margin_inline_start(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_margin_inline_start(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_margin_inline_end(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_margin_inline_end_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_margin_inline_end(css_select_state *state);
css_error css__copy_margin_inline_end(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_margin_inline_end(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_padding_block_start(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_padding_block_start_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_padding_block_start(css_select_state *state);
css_error css__copy_padding_block_start(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_padding_block_start(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_padding_block_end(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_padding_block_end_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_padding_block_end(css_select_state *state);
css_error css__copy_padding_block_end(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_padding_block_end(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_padding_inline_start(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_padding_inline_start_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_padding_inline_start(css_select_state *state);
css_error css__copy_padding_inline_start(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_padding_inline_start(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_padding_inline_end(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_padding_inline_end_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_padding_inline_end(css_select_state *state);
css_error css__copy_padding_inline_end(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_padding_inline_end(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_inset_block_start(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_inset_block_start_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_inset_block_start(css_select_state *state);
css_error css__copy_inset_block_start(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_inset_block_start(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_inset_block_end(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_inset_block_end_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_inset_block_end(css_select_state *state);
css_error css__copy_inset_block_end(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_inset_block_end(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_inset_inline_start(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_inset_inline_start_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_inset_inline_start(css_select_state *state);
css_error css__copy_inset_inline_start(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_inset_inline_start(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_inset_inline_end(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_inset_inline_end_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_inset_inline_end(css_select_state *state);
css_error css__copy_inset_inline_end(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_inset_inline_end(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_block_size(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_block_size_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_block_size(css_select_state *state);
css_error css__copy_block_size(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_block_size(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_inline_size(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_inline_size_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_inline_size(css_select_state *state);
css_error css__copy_inline_size(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_inline_size(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_min_block_size(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_min_block_size_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_min_block_size(css_select_state *state);
css_error css__copy_min_block_size(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_min_block_size(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_min_inline_size(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_min_inline_size_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_min_inline_size(css_select_state *state);
css_error css__copy_min_inline_size(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_min_inline_size(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_max_block_size(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_max_block_size_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_max_block_size(css_select_state *state);
css_error css__copy_max_block_size(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_max_block_size(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_max_inline_size(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_max_inline_size_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_max_inline_size(css_select_state *state);
css_error css__copy_max_inline_size(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_max_inline_size(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_border_block_start_width(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_border_block_start_width_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_border_block_start_width(css_select_state *state);
css_error css__copy_border_block_start_width(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_border_block_start_width(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_border_block_end_width(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_border_block_end_width_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_border_block_end_width(css_select_state *state);
css_error css__copy_border_block_end_width(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_border_block_end_width(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_border_inline_start_width(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_border_inline_start_width_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_border_inline_start_width(css_select_state *state);
css_error css__copy_border_inline_start_width(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_border_inline_start_width(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_border_inline_end_width(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_border_inline_end_width_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_border_inline_end_width(css_select_state *state);
css_error css__copy_border_inline_end_width(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_border_inline_end_width(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_border_block_start_style(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_border_block_start_style_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_border_block_start_style(css_select_state *state);
css_error css__copy_border_block_start_style(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_border_block_start_style(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_border_block_end_style(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_border_block_end_style_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_border_block_end_style(css_select_state *state);
css_error css__copy_border_block_end_style(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_border_block_end_style(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_border_inline_start_style(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_border_inline_start_style_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_border_inline_start_style(css_select_state *state);
css_error css__copy_border_inline_start_style(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_border_inline_start_style(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_border_inline_end_style(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_border_inline_end_style_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_border_inline_end_style(css_select_state *state);
css_error css__copy_border_inline_end_style(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_border_inline_end_style(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_border_block_start_color(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_border_block_start_color_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_border_block_start_color(css_select_state *state);
css_error css__copy_border_block_start_color(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_border_block_start_color(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_border_block_end_color(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_border_block_end_color_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_border_block_end_color(css_select_state *state);
css_error css__copy_border_block_end_color(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_border_block_end_color(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_border_inline_start_color(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_border_inline_start_color_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_border_inline_start_color(css_select_state *state);
css_error css__copy_border_inline_start_color(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_border_inline_start_color(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_border_inline_end_color(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_border_inline_end_color_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_border_inline_end_color(css_select_state *state);
css_error css__copy_border_inline_end_color(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_border_inline_end_color(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_border_start_start_radius(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_border_start_start_radius_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_border_start_start_radius(css_select_state *state);
css_error css__copy_border_start_start_radius(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_border_start_start_radius(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_border_start_end_radius(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_border_start_end_radius_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_border_start_end_radius(css_select_state *state);
css_error css__copy_border_start_end_radius(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_border_start_end_radius(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_border_end_start_radius(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_border_end_start_radius_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_border_end_start_radius(css_select_state *state);
css_error css__copy_border_end_start_radius(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_border_end_start_radius(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_border_end_end_radius(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_border_end_end_radius_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_border_end_end_radius(css_select_state *state);
css_error css__copy_border_end_end_radius(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_border_end_end_radius(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);

/* CSS Scroll Snap 1, flow-relative (addscroll.py) */
css_error css__cascade_scroll_margin_block_start(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_scroll_margin_block_start_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_scroll_margin_block_start(css_select_state *state);
css_error css__copy_scroll_margin_block_start(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_scroll_margin_block_start(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_scroll_margin_block_end(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_scroll_margin_block_end_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_scroll_margin_block_end(css_select_state *state);
css_error css__copy_scroll_margin_block_end(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_scroll_margin_block_end(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_scroll_margin_inline_start(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_scroll_margin_inline_start_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_scroll_margin_inline_start(css_select_state *state);
css_error css__copy_scroll_margin_inline_start(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_scroll_margin_inline_start(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_scroll_margin_inline_end(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_scroll_margin_inline_end_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_scroll_margin_inline_end(css_select_state *state);
css_error css__copy_scroll_margin_inline_end(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_scroll_margin_inline_end(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_scroll_padding_block_start(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_scroll_padding_block_start_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_scroll_padding_block_start(css_select_state *state);
css_error css__copy_scroll_padding_block_start(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_scroll_padding_block_start(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_scroll_padding_block_end(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_scroll_padding_block_end_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_scroll_padding_block_end(css_select_state *state);
css_error css__copy_scroll_padding_block_end(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_scroll_padding_block_end(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_scroll_padding_inline_start(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_scroll_padding_inline_start_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_scroll_padding_inline_start(css_select_state *state);
css_error css__copy_scroll_padding_inline_start(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_scroll_padding_inline_start(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_scroll_padding_inline_end(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_scroll_padding_inline_end_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_scroll_padding_inline_end(css_select_state *state);
css_error css__copy_scroll_padding_inline_end(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_scroll_padding_inline_end(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);

/* CSS Scroll Snap 1 (addscroll.py) */
css_error css__cascade_scroll_margin_top(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_scroll_margin_top_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_scroll_margin_top(css_select_state *state);
css_error css__copy_scroll_margin_top(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_scroll_margin_top(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_scroll_margin_right(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_scroll_margin_right_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_scroll_margin_right(css_select_state *state);
css_error css__copy_scroll_margin_right(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_scroll_margin_right(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_scroll_margin_bottom(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_scroll_margin_bottom_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_scroll_margin_bottom(css_select_state *state);
css_error css__copy_scroll_margin_bottom(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_scroll_margin_bottom(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_scroll_margin_left(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_scroll_margin_left_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_scroll_margin_left(css_select_state *state);
css_error css__copy_scroll_margin_left(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_scroll_margin_left(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_scroll_padding_top(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_scroll_padding_top_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_scroll_padding_top(css_select_state *state);
css_error css__copy_scroll_padding_top(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_scroll_padding_top(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_scroll_padding_right(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_scroll_padding_right_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_scroll_padding_right(css_select_state *state);
css_error css__copy_scroll_padding_right(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_scroll_padding_right(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_scroll_padding_bottom(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_scroll_padding_bottom_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_scroll_padding_bottom(css_select_state *state);
css_error css__copy_scroll_padding_bottom(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_scroll_padding_bottom(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_scroll_padding_left(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_scroll_padding_left_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_scroll_padding_left(css_select_state *state);
css_error css__copy_scroll_padding_left(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_scroll_padding_left(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);

/* select/properties/scroll.c */
uint8_t css__computed_scroll_margin(const css_computed_style *style, int side,
		css_fixed *length, css_unit *unit);
uint8_t css__computed_scroll_padding(const css_computed_style *style, int side,
		css_fixed *length, css_unit *unit);

/* CSS Masking 1 (addmask.py) */
css_error css__cascade_mask_images(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_mask_images_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_mask_images(css_select_state *state);
css_error css__copy_mask_images(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_mask_images(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_mask_mode(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_mask_mode_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_mask_mode(css_select_state *state);
css_error css__copy_mask_mode(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_mask_mode(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_mask_repeat(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_mask_repeat_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_mask_repeat(css_select_state *state);
css_error css__copy_mask_repeat(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_mask_repeat(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_mask_position(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_mask_position_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_mask_position(css_select_state *state);
css_error css__copy_mask_position(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_mask_position(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_mask_clip(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_mask_clip_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_mask_clip(css_select_state *state);
css_error css__copy_mask_clip(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_mask_clip(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_mask_origin(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_mask_origin_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_mask_origin(css_select_state *state);
css_error css__copy_mask_origin(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_mask_origin(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_mask_size(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_mask_size_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_mask_size(css_select_state *state);
css_error css__copy_mask_size(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_mask_size(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_mask_composite(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_mask_composite_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_mask_composite(css_select_state *state);
css_error css__copy_mask_composite(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_mask_composite(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_clip_path(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_clip_path_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_clip_path(css_select_state *state);
css_error css__copy_clip_path(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_clip_path(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);

/* CSS Fonts 3/4 (addfonts.py) */
css_error css__cascade_font_size_adjust(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_font_size_adjust_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_font_size_adjust(css_select_state *state);
css_error css__copy_font_size_adjust(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_font_size_adjust(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_font_variant_ligatures(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_font_variant_ligatures_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_font_variant_ligatures(css_select_state *state);
css_error css__copy_font_variant_ligatures(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_font_variant_ligatures(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_font_variant_numeric(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_font_variant_numeric_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_font_variant_numeric(css_select_state *state);
css_error css__copy_font_variant_numeric(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_font_variant_numeric(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_font_variant_east_asian(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_font_variant_east_asian_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_font_variant_east_asian(css_select_state *state);
css_error css__copy_font_variant_east_asian(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_font_variant_east_asian(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_font_variant_alternates(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_font_variant_alternates_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_font_variant_alternates(css_select_state *state);
css_error css__copy_font_variant_alternates(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_font_variant_alternates(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_font_feature_settings(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_font_feature_settings_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_font_feature_settings(css_select_state *state);
css_error css__copy_font_feature_settings(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_font_feature_settings(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_font_variation_settings(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_font_variation_settings_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_font_variation_settings(css_select_state *state);
css_error css__copy_font_variation_settings(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_font_variation_settings(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_font_language_override(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_font_language_override_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_font_language_override(css_select_state *state);
css_error css__copy_font_language_override(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_font_language_override(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_font_palette(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_font_palette_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_font_palette(css_select_state *state);
css_error css__copy_font_palette(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_font_palette(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);

/* CSS UI 3/4, Text 3, Will Change, Containment, Images 3 (addmisc.py) */
css_error css__cascade_text_overflow(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_text_overflow_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_text_overflow(css_select_state *state);
css_error css__copy_text_overflow(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_text_overflow(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_outline_offset(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_outline_offset_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_outline_offset(css_select_state *state);
css_error css__copy_outline_offset(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_outline_offset(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_caret_color(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_caret_color_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_caret_color(css_select_state *state);
css_error css__copy_caret_color(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_caret_color(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_will_change(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_will_change_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_will_change(css_select_state *state);
css_error css__copy_will_change(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_will_change(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_contain(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_contain_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_contain(css_select_state *state);
css_error css__copy_contain(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_contain(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_content_visibility(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_content_visibility_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_content_visibility(css_select_state *state);
css_error css__copy_content_visibility(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_content_visibility(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_tab_size(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_tab_size_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_tab_size(css_select_state *state);
css_error css__copy_tab_size(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_tab_size(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_image_orientation(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_image_orientation_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_image_orientation(css_select_state *state);
css_error css__copy_image_orientation(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_image_orientation(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);

/* CSS Lists 3 counter-set (addmisc.py) */
css_error css__cascade_counter_set(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_counter_set_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_counter_set(css_select_state *state);
css_error css__copy_counter_set(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_counter_set(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);

/* CSS Backgrounds 3 border-image longhands (addmisc.py) */
css_error css__cascade_border_image_source(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_border_image_source_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_border_image_source(css_select_state *state);
css_error css__copy_border_image_source(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_border_image_source(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_border_image_slice(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_border_image_slice_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_border_image_slice(css_select_state *state);
css_error css__copy_border_image_slice(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_border_image_slice(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_border_image_width(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_border_image_width_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_border_image_width(css_select_state *state);
css_error css__copy_border_image_width(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_border_image_width(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_border_image_outset(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_border_image_outset_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_border_image_outset(css_select_state *state);
css_error css__copy_border_image_outset(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_border_image_outset(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_border_image_repeat(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_border_image_repeat_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_border_image_repeat(css_select_state *state);
css_error css__copy_border_image_repeat(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_border_image_repeat(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);

/* CSS Transitions 1 / Animations 1 timing longhands (addmisc.py) */
css_error css__cascade_transition_property(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_transition_property_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_transition_property(css_select_state *state);
css_error css__copy_transition_property(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_transition_property(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_transition_timing_function(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_transition_timing_function_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_transition_timing_function(css_select_state *state);
css_error css__copy_transition_timing_function(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_transition_timing_function(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_transition_delay(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_transition_delay_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_transition_delay(css_select_state *state);
css_error css__copy_transition_delay(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_transition_delay(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_animation_duration(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_animation_duration_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_animation_duration(css_select_state *state);
css_error css__copy_animation_duration(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_animation_duration(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_animation_timing_function(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_animation_timing_function_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_animation_timing_function(css_select_state *state);
css_error css__copy_animation_timing_function(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_animation_timing_function(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_animation_delay(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_animation_delay_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_animation_delay(css_select_state *state);
css_error css__copy_animation_delay(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_animation_delay(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);

/* CSS Transforms 2 individual properties (addmisc.py) */
css_error css__cascade_translate(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_translate_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_translate(css_select_state *state);
css_error css__copy_translate(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_translate(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_scale(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_scale_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_scale(css_select_state *state);
css_error css__copy_scale(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_scale(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_rotate(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_rotate_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_rotate(css_select_state *state);
css_error css__copy_rotate(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_rotate(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_perspective(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_perspective_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_perspective(css_select_state *state);
css_error css__copy_perspective(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_perspective(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_perspective_origin(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_perspective_origin_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_perspective_origin(css_select_state *state);
css_error css__copy_perspective_origin(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_perspective_origin(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);

/* CSS Text Decoration 3 (addbatch3.py) */
css_error css__cascade_text_underline_position(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_text_underline_position_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_text_underline_position(css_select_state *state);
css_error css__copy_text_underline_position(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_text_underline_position(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_text_emphasis_style(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_text_emphasis_style_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_text_emphasis_style(css_select_state *state);
css_error css__copy_text_emphasis_style(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_text_emphasis_style(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_text_emphasis_color(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_text_emphasis_color_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_text_emphasis_color(css_select_state *state);
css_error css__copy_text_emphasis_color(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_text_emphasis_color(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_text_emphasis_position(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_text_emphasis_position_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_text_emphasis_position(css_select_state *state);
css_error css__copy_text_emphasis_position(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_text_emphasis_position(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);

/* Pointer Events, Color Adjust 1, Scrollbars 1 (addbatch3.py) */
css_error css__cascade_touch_action(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_touch_action_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_touch_action(css_select_state *state);
css_error css__copy_touch_action(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_touch_action(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_color_scheme(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_color_scheme_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_color_scheme(css_select_state *state);
css_error css__copy_color_scheme(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_color_scheme(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);
css_error css__cascade_scrollbar_color(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_scrollbar_color_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_scrollbar_color(css_select_state *state);
css_error css__copy_scrollbar_color(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_scrollbar_color(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);

/* Added by hosttools/addprops.py: parsed, not computed. */
css_error css__cascade_text_justify(uint32_t opv, css_style *style,
		css_select_state *state);
css_error css__set_text_justify_from_hint(const css_hint *hint,
		css_computed_style *style);
css_error css__initial_text_justify(css_select_state *state);
css_error css__copy_text_justify(const css_computed_style *from,
		css_computed_style *to);
css_error css__compose_text_justify(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result);

#endif

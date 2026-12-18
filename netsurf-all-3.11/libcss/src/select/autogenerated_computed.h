/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2017 The NetSurf Project
 */


struct css_computed_style_i {
/*
 * Property                       Size (bits)     Size (bytes)
 * ---                            ---             ---
 * align_content                    3             
 * align_items                      3             
 * align_self                       3             
 * background_attachment            2             
 * background_color                 2               4
 * background_image                 1             sizeof(ptr)
 * background_position              1 + 10          8
 * background_repeat                3             
 * background_size                  2             
 * border_bottom_color              2               4
 * border_bottom_left_radius        1 + 10          8
 * border_bottom_right_radius       1 + 10          8
 * border_bottom_style              4             
 * border_bottom_width              3 + 5           4
 * border_collapse                  2             
 * border_left_color                2               4
 * border_left_style                4             
 * border_left_width                3 + 5           4
 * border_right_color               2               4
 * border_right_style               4             
 * border_right_width               3 + 5           4
 * border_spacing                   1 + 10          8
 * border_top_color                 2               4
 * border_top_left_radius           1 + 10          8
 * border_top_right_radius          1 + 10          8
 * border_top_style                 4             
 * border_top_width                 3 + 5           4
 * bottom                           2 + 5           4
 * box_sizing                       2             
 * break_after                      4             
 * break_before                     4             
 * break_inside                     4             
 * caption_side                     2             
 * clear                            3             
 * clip                             6 + 20         16
 * color                            1               4
 * column_count                     2               4
 * column_fill                      2             
 * column_gap                       2 + 5           4
 * column_rule_color                2               4
 * column_rule_style                4             
 * column_rule_width                3 + 5           4
 * column_span                      2             
 * column_width                     2 + 5           4
 * direction                        2             
 * display                          5             
 * empty_cells                      2             
 * fill                             3               4
 * fill_opacity                     1               4
 * flex_basis                       2 + 5           4
 * flex_direction                   3             
 * flex_grow                        1               4
 * flex_shrink                      1               4
 * flex_wrap                        2             
 * float                            2             
 * font_size                        4 + 5           4
 * font_style                       2             
 * font_variant                     2             
 * font_weight                      4             
 * grid_auto_flow                   3             
 * grid_column_end                  2               4
 * grid_column_start                2               4
 * grid_row_end                     2               4
 * grid_row_start                   2               4
 * height                           2 + 5           4
 * justify_content                  3             
 * left                             2 + 5           4
 * letter_spacing                   2 + 5           4
 * line_height                      2 + 5           4
 * list_style_image                 1             sizeof(ptr)
 * list_style_position              2             
 * list_style_type                  6             
 * margin_bottom                    2 + 5           4
 * margin_left                      2 + 5           4
 * margin_right                     2 + 5           4
 * margin_top                       2 + 5           4
 * mask_image                       1             sizeof(ptr)
 * max_height                       2 + 5           4
 * max_width                        2 + 5           4
 * min_height                       2 + 5           4
 * min_width                        2 + 5           4
 * object_fit                       3             
 * opacity                          1               4
 * order                            1               4
 * orphans                          1               4
 * outline_color                    2               4
 * outline_style                    4             
 * outline_width                    3 + 5           4
 * overflow_wrap                    2             
 * overflow_x                       3             
 * overflow_y                       3             
 * padding_bottom                   1 + 5           4
 * padding_left                     1 + 5           4
 * padding_right                    1 + 5           4
 * padding_top                      1 + 5           4
 * page_break_after                 3             
 * page_break_before                3             
 * page_break_inside                2             
 * position                         3             
 * right                            2 + 5           4
 * row_gap                          2 + 5           4
 * stroke                           3               4
 * stroke_opacity                   1               4
 * table_layout                     2             
 * text_align                       4             
 * text_decoration                  5             
 * text_indent                      1 + 5           4
 * text_transform                   3             
 * top                              2 + 5           4
 * unicode_bidi                     2             
 * vertical_align                   4 + 5           4
 * visibility                       2             
 * white_space                      3             
 * widows                           1               4
 * width                            2 + 5           4
 * word_spacing                     2 + 5           4
 * writing_mode                     2             
 * z_index                          2               4
 * 
 * Encode content as an array of content items, terminated with a blank entry.
 * 
 * content                          2             sizeof(ptr)
 * 
 * Encode counter_increment as an array of name, value pairs, terminated with a
 * blank entry.
 * 
 * counter_increment                1             sizeof(ptr)
 * 
 * Encode counter_reset as an array of name, value pairs, terminated with a
 * blank entry.
 * 
 * counter_reset                    1             sizeof(ptr)
 * 
 * Encode cursor uri(s) as an array of string objects, terminated with a blank
 * entry
 * 
 * cursor                           6             sizeof(ptr)
 * 
 * Encode font family as an array of string objects, terminated with a blank
 * entry.
 * 
 * font_family                      3             sizeof(ptr)
 * 
 * Encode track list as an array of css_computed_grid_track, terminated with a
 * CSS_GRID_TRACK_END entry.
 * 
 * grid_auto_columns                2             sizeof(ptr)
 * 
 * Encode track list as an array of css_computed_grid_track, terminated with a
 * CSS_GRID_TRACK_END entry.
 * 
 * grid_auto_rows                   2             sizeof(ptr)
 * 
 * Encode track list as an array of css_computed_grid_track, terminated with a
 * CSS_GRID_TRACK_END entry.
 * 
 * grid_template_columns            2             sizeof(ptr)
 * 
 * Encode track list as an array of css_computed_grid_track, terminated with a
 * CSS_GRID_TRACK_END entry.
 * 
 * grid_template_rows               2             sizeof(ptr)
 * 
 * Encode quotes as an array of string objects, terminated with a blank entry.
 * 
 * quotes                           1             sizeof(ptr)
 * 
 * ---                            ---             ---
 *                                548 bits        296 + 13sizeof(ptr) bytes
 *                                ===================
 *                                365 + 13sizeof(ptr) bytes
 * 
 * Bit allocations:
 * 
 * 0  ccccccccbbbbbbbboooooooorrrrrrrr
 * column_rule_width; border_top_width; border_right_width; border_left_width
 * 
 * 1  cccccccccccccccccccccccccctttttt
 * clip; text_indent
 * 
 * 2  cccccccbbbbbbbppppppaaaaaadddddd
 * column_gap; bottom; padding_top; padding_right; padding_left
 * 
 * 3  rrrrrrriiiiiiimmmmmmmnnnnnnntttt
 * row_gap; right; min_width; min_height; text_align
 * 
 * 4  mmmmmmmaaaaaaarrrrrrrgggggggoooo
 * max_width; max_height; margin_top; margin_right; outline_style
 * 
 * 5  mmmmmmmaaaaaaallllllleeeeeeeffff
 * margin_left; margin_bottom; line_height; letter_spacing; font_weight
 * 
 * 6  lllllllhhhhhhhfffffffcccccccoooo
 * left; height; flex_basis; column_width; column_rule_style
 * 
 * 7  bbbbbbbbwwwwwwwiiiiiiittttttthhh
 * border_bottom_width; word_spacing; width; top; white_space
 * 
 * 8  bbbbbbbbbbbaaaaaaaaaaaoooooooozz
 * border_bottom_left_radius; background_position; outline_width; z_index
 * 
 * 9  bbbbrrrrooooddddeeeettttxxxsssww
 * break_before; break_after; border_top_style; border_right_style;
 * border_left_style; border_bottom_style; text_transform; stroke; writing_mode
 * 
 * 10 pppaaagggooovvvbbbjjjrrrffflllii
 * position; page_break_before; page_break_after; overflow_y; overflow_x;
 * object_fit; justify_content; grid_auto_flow; font_family; flex_direction;
 * visibility
 * 
 * 11 fffcccbbbaaallliiiuuttppoonnssgg
 * fill; clear; background_repeat; align_self; align_items; align_content;
 * unicode_bidi; table_layout; page_break_inside; overflow_wrap; outline_color;
 * list_style_position; grid_template_rows
 * 
 * 12 ggrriiddccaauuffoolleemmttnnssCC
 * grid_template_columns; grid_row_start; grid_row_end; grid_column_start;
 * grid_column_end; grid_auto_rows; grid_auto_columns; font_variant;
 * font_style; float; flex_wrap; empty_cells; direction; content; column_span;
 * column_rule_color
 * 
 * 13 bbbbbbbbbbbooooooooooovvvvvvvvvw
 * border_top_right_radius; border_top_left_radius; vertical_align; widows
 * 
 * 14 bbbbbbbbbbbooooooooooofffffffffs
 * border_spacing; border_bottom_right_radius; font_size; stroke_opacity
 * 
 * 15 pppppplllllltttttddddd.....bbbbq
 * padding_bottom; list_style_type; text_decoration; display;
 * (5 bits unused -- cursor moved to word 17); break_inside; quotes
 * 
 * 16 ccooaabbrrddeellttkkgguupOimsfxy
 * column_fill; column_count; caption_side; box_sizing; border_top_color;
 * border_right_color; border_left_color; border_collapse; border_bottom_color;
 * background_size; background_color; background_attachment; orphans; order;
 * opacity; mask_image; list_style_image; flex_shrink; flex_grow; fill_opacity
 * 
 * 17 colb......................uuuuuu
 * counter_reset; counter_increment; color; background_image;
 * cursor (hand-moved here, 6 bits, so CSS3 cursor keywords fit)
 */
	uint32_t bits[18];
	
	css_color background_color;
	lwc_string *background_image;
	/* Hand-added: when `background-image` is a <gradient> rather than a
	 * url(), the pointer above stays NULL and this holds the interned
	 * gradient's one-based index (css_gradient_get()). Zero means the
	 * image is not a gradient. */
	uint32_t background_gradient;
	/* Hand-added: `box-shadow` as the interned shadow list's one-based
	 * index (css_shadow_get()). Zero is `none`, the initial value, so no
	 * packed bits are needed. Same regeneration caveat as the other
	 * hand-added members here. */
	uint32_t box_shadow;
	/* Hand-added: `border-image` when its source is a <gradient>, as the
	 * interned gradient's one-based index (css_gradient_get()). Zero is
	 * `none`/url, the initial value, so no packed bits are needed. Same
	 * regeneration caveat as the other hand-added members here. */
	uint32_t border_gradient;
	css_fixed background_position_a;
	css_fixed background_position_b;
	/* Hand-added: explicit background-size dimensions. Valid only when
	 * background_size_dims != 0 (packed type bits then hold AUTO).
	 * Negative length == auto for that component.
	 * NOTE: select_generator.py rewrites this file wholesale -- every
	 * hand-added member here has to be put back after a regeneration. */
	/* Hand-added: `aspect-ratio` as width/height numerator/denominator.
	 * Both zero == auto (the initial value), so no packed bits are
	 * needed.  Same regeneration caveat as background_size_* below. */
	css_fixed aspect_ratio_a;
	css_fixed aspect_ratio_b;
	/* Hand-added, same regeneration caveat: `transform-origin` as two
	 * lengths + units, valid only while transform_origin_set != 0; the
	 * zero slot reads as the initial 50% 50%. */
	css_fixed transform_origin_a;
	css_fixed transform_origin_b;
	uint8_t transform_origin_unit_a;
	uint8_t transform_origin_unit_b;
	uint8_t transform_origin_set;
	/* Hand-added, same regeneration caveat: `object-position` as two
	 * lengths + units, valid only while object_position_set != 0; the
	 * zero slot reads as the initial 50% 50%. */
	css_fixed object_position_a;
	css_fixed object_position_b;
	uint8_t object_position_unit_a;
	uint8_t object_position_unit_b;
	uint8_t object_position_set;
	/* Hand-added, same regeneration caveat: keyword-only properties kept
	 * out of the packed bits so the generator never has to reshuffle them.
	 * 0 == the property's INHERIT value, which is what an unset slot must
	 * read as (the compose functions resolve it). */
	uint8_t pointer_events;
	uint8_t background_clip;
	uint8_t background_origin;
	uint8_t scroll_snap_type;
	uint8_t scroll_snap_strictness;
	uint8_t scroll_snap_align_block;
	uint8_t scroll_snap_align_inline;
	uint8_t justify_items;
	uint8_t justify_self;
	/* Hand-moved out of the packed bits: CSS Box Alignment gives these
	 * four more keywords than a three-bit field can number, and a byte
	 * apiece costs less than reshuffling every block. justify_items and
	 * justify_self were already here for the same reason. */
	/* addbatch3.py: values that outgrew their bit fields live here whole;
	 * the generated bits for them are left unused. */
	uint8_t background_repeat_ext;	/* css_background_repeat_e */
	uint8_t unicode_bidi_ext;	/* css_unicode_bidi_e */
	uint8_t white_space_ext;	/* css_white_space_e */
	uint8_t flex_basis_ext;		/* css_flex_basis_e (type only) */
	uint8_t align_content;
	uint8_t align_items;
	uint8_t align_self;
	uint8_t justify_content;
	uint8_t mix_blend_mode;
	uint8_t background_blend_mode;
	/* Hand-added: `isolation` (css_isolation_e, 0 == INHERIT, which
	 * compose resolves to AUTO -- the property is not inherited). */
	uint8_t isolation;
	/* Hand-added: `text-decoration-style` (0 == INHERIT, resolved by
	 * compose) and `text-decoration-color`, whose type byte and colour
	 * are kept together here for the same reason. */
	uint8_t text_decoration_style;
	uint8_t text_decoration_color_type;
	css_color text_decoration_color;
	/* Hand-added: `accent-color`. AUTO is the initial value, so a zero
	 * slot must not mean it -- the type byte reads INHERIT at zero like
	 * every other hand-added member, and initial/compose fill in AUTO. */
	uint8_t accent_color_type;
	css_color accent_color;
	/* Hand-added: `text-decoration-thickness`. The unit is CSS_UNIT_PX
	 * after compute_absolute_values(); it is kept so the cascade can hold
	 * an em/percentage until then. */
	uint8_t text_decoration_thickness_type;
	css_fixed text_decoration_thickness;
	uint32_t text_decoration_thickness_unit;
	/* Hand-added: `appearance`. Only `none` versus everything else is
	 * acted on -- it is what tells a form control to stop being a native
	 * widget -- but every keyword the parser takes is stored, so CSSOM
	 * reads back what the author wrote. */
	uint8_t appearance;
	/* Hand-added: `line-clamp` line count, 0 == none. */
	int32_t line_clamp;
	/* Hand-added: `transition-duration` in milliseconds, 0 == 0s (the
	 * initial value). Same regeneration caveat as the members above. */
	css_fixed transition_duration;

	css_fixed background_size_a;
	css_fixed background_size_b;
	uint32_t background_size_unit_a;
	uint32_t background_size_unit_b;
	uint32_t background_size_dims;
	css_color border_bottom_color;
	css_fixed border_bottom_left_radius_a;
	css_fixed border_bottom_left_radius_b;
	css_fixed border_bottom_right_radius_a;
	css_fixed border_bottom_right_radius_b;
	css_fixed border_bottom_width;
	css_color border_left_color;
	css_fixed border_left_width;
	css_color border_right_color;
	css_fixed border_right_width;
	css_fixed border_spacing_a;
	css_fixed border_spacing_b;
	css_color border_top_color;
	css_fixed border_top_left_radius_a;
	css_fixed border_top_left_radius_b;
	css_fixed border_top_right_radius_a;
	css_fixed border_top_right_radius_b;
	css_fixed border_top_width;
	css_fixed bottom;
	css_fixed clip_a;
	css_fixed clip_b;
	css_fixed clip_c;
	css_fixed clip_d;
	css_color color;
	int32_t column_count;
	css_fixed column_gap;
	css_color column_rule_color;
	css_fixed column_rule_width;
	css_fixed column_width;
	css_color fill;
	css_fixed fill_opacity;
	css_fixed flex_basis;
	css_fixed flex_grow;
	css_fixed flex_shrink;
	css_fixed font_size;
	int32_t grid_column_end;
	int32_t grid_column_start;
	int32_t grid_row_end;
	int32_t grid_row_start;
	css_fixed height;
	css_fixed left;
	css_fixed letter_spacing;
	css_fixed line_height;
	lwc_string *list_style_image;
	css_fixed margin_bottom;
	css_fixed margin_left;
	css_fixed margin_right;
	css_fixed margin_top;
	lwc_string *mask_image;
	css_fixed max_height;
	css_fixed max_width;
	css_fixed min_height;
	css_fixed min_width;
	css_fixed opacity;
	int32_t order;
	int32_t orphans;
	css_color outline_color;
	css_fixed outline_width;
	css_fixed padding_bottom;
	css_fixed padding_left;
	css_fixed padding_right;
	css_fixed padding_top;
	css_fixed right;
	css_fixed row_gap;
	css_color stroke;
	css_fixed stroke_opacity;
	css_fixed text_indent;
	css_fixed top;
	css_fixed vertical_align;
	int32_t widows;
	css_fixed width;
	css_fixed word_spacing;
	int32_t z_index;
};

struct css_computed_style {
	struct css_computed_style_i i;
	
	css_computed_content_item *content;
	css_computed_counter *counter_increment;
	css_computed_counter *counter_reset;
	lwc_string **cursor;
	lwc_string **font_family;
	css_computed_grid_track *grid_auto_columns;
	css_computed_grid_track *grid_auto_rows;
	css_computed_grid_track *grid_template_columns;
	css_computed_grid_track *grid_template_rows;
	lwc_string **quotes;

	/* Hand-added: `transform` function list, terminated by an item of type
	 * CSS_TRANSFORM_FN_END, or NULL for `none`. Kept out of the packed
	 * bits (and so out of the generator's hands) because NULL already
	 * distinguishes none from set -- there is no third state to record. */
	css_computed_transform_item *transform;

	/* Hand-added, for the same reason: `grid-template-areas` (NULL for
	 * `none`) and the custom-ident names of the four grid-line longhands
	 * (NULL where a line was given as a number or `auto`). */
	css_computed_grid_areas *grid_template_areas;
	lwc_string *grid_line_name[CSS_GRID_LINE_N_SIDES];

	/* Hand-added: the background layers past the first, NULL when there
	 * is only one. Layer 0 stays in the packed bits above, so every
	 * reader that only ever knew about one background is unaffected. */
	css_computed_bg_layer *bg_layers;

	/* Hand-added: the element's animation list, NULL when it runs none.
	 * One allocation shared by the five animation longhands -- each owns
	 * a column of it and a count of its own, because each cascades
	 * separately. See css_computed_animation_list in computed.h. */
	css_computed_animation_list *animation;

	/* Custom properties (--name) in scope on the element: cascaded onto
	 * the ones it inherits. Interned, so identical environments share one
	 * allocation and compare by pointer. */
	struct css_custom_props *custom;

	/* Rarely-set properties, allocated on first use; NULL reads as
	 * their initial values. See select/rare.h. */
	struct css_computed_rare *rare;
	
	struct css_computed_style *next;
	uint32_t count;
	uint32_t bin;
};

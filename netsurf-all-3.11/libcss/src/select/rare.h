/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 KolibriOS NetSurf port
 */

/* The rarely-set half of a computed style.
 *
 * css_computed_style's `i` block is memcmp'd on every arena lookup and
 * copied for every element, so a property nearly no element sets must not
 * cost every element its storage. Those properties live here instead, in a
 * block that is allocated the first time one of them is set on a style and
 * stays NULL for everything else. A NULL block reads as every property's
 * initial value.
 *
 * Rules for members:
 *  - plain data only in the memcmp'd prefix (up to `end_of_pod`); anything
 *    that owns memory goes after it and gets its own compare/free/copy;
 *  - every member's zero must be its initial value, or css__rare_alloc()
 *    must set it, so that an allocated block with nothing set still equals
 *    a NULL one (arena__compare_rare relies on this).
 */

#ifndef css_select_rare_h_
#define css_select_rare_h_

#include <stdint.h>
#include <string.h>

#include <libcss/fpmath.h>
#include <libcss/types.h>
#include <libcss/computed.h>

enum { CSS_RARE_TOP, CSS_RARE_RIGHT, CSS_RARE_BOTTOM, CSS_RARE_LEFT };

typedef struct css_computed_rare {
	/* CSS Scroll Snap 1: scroll-margin-* (a length, initial 0) and
	 * scroll-padding-* (auto | <length-percentage>, initial auto).
	 * Units are css_unit; scroll_padding_set is a bit per side, clear
	 * meaning `auto`. */
	css_fixed scroll_margin[4];
	css_fixed scroll_padding[4];
	uint8_t scroll_margin_unit[4];
	uint8_t scroll_padding_unit[4];
	uint8_t scroll_padding_set;
	/* `inherit` awaiting composition: bits 0-3 scroll-margin sides,
	 * 4-7 scroll-padding sides. Compose clears them. */
	uint8_t scroll_inherit;

	/* CSS Fonts 3/4 (select/properties/fonts.c). font_set has a bit per
	 * property the element sets itself, font_inherit one per explicit
	 * `inherit` awaiting compose. The scalar values live here, the
	 * lists and strings past the POD boundary. */
	uint16_t font_set;
	uint16_t font_inherit;
	uint16_t fv_ligatures;
	uint8_t fv_numeric;
	uint8_t fv_east_asian;
	uint8_t fsa_type;
	uint8_t fsa_metric;
	uint8_t fsa_from_font;
	uint8_t font_palette_type;
	css_fixed fsa_value;

	/* addmisc.py: CSS UI 3/4, Text 3, Containment, Images 3, Transforms 2.
	 * misc_set has a bit per property that holds a non-initial value
	 * (MISC_* in select/properties/ui.c and individual.c); misc_inherit
	 * the ones awaiting composition. */
	uint32_t misc_set;
	uint32_t misc_inherit;
	uint8_t text_overflow_end[2];	/* css_text_overflow_end_e */
	uint8_t text_overflow_unit[2];
	uint8_t caret_color_type;	/* css_caret_color_e */
	uint8_t contain;		/* css_contain_e bits */
	uint8_t content_visibility;	/* css_content_visibility_e */
	uint8_t tab_size_type;		/* css_tab_size_e */
	uint8_t tab_size_unit;
	uint8_t image_orientation_type;	/* css_image_orientation_e */
	uint8_t image_orientation_unit;
	uint8_t outline_offset_unit;
	uint8_t translate_unit[3];
	uint8_t rotate_unit;
	uint8_t perspective_unit;
	uint8_t perspective_origin_unit[2];
	uint8_t will_change_type;	/* css_will_change_e */
	/* addbatch3.py */
	uint8_t text_underline_position;	/* css_text_underline_position_e bits */
	uint8_t text_emphasis_style_type;	/* css_text_emphasis_style_e */
	uint8_t text_emphasis_fill;		/* css_text_emphasis_fill_e */
	uint8_t text_emphasis_shape;		/* css_text_emphasis_shape_e */
	uint8_t text_emphasis_color_type;	/* css_text_emphasis_color_e */
	uint8_t text_emphasis_position;		/* css_text_emphasis_position_e bits */
	uint8_t color_scheme;			/* css_color_scheme_e bits */
	uint8_t scrollbar_color_type;		/* css_scrollbar_color_e */
	uint8_t scrollbar_colour_type[2];	/* css_scrollbar_colour_type_e: thumb, track */
	uint16_t touch_action;			/* css_touch_action_e bits */
	css_fixed text_overflow_length[2];
	css_color caret_color;
	css_color text_emphasis_color;
	css_color scrollbar_colour[2];		/* thumb, track */
	css_fixed tab_size;
	css_fixed image_orientation;
	css_fixed font_style_angle;	/* degrees */
	css_fixed outline_offset;
	css_fixed translate[3];
	css_fixed scale[3];
	css_fixed rotate_axis[3];
	css_fixed rotate_angle;
	css_fixed perspective;
	css_fixed perspective_origin[2];
	uint8_t end_of_pod[1];

	/* Owned; compared, copied and freed by their own routines
	 * (select/properties/mask.c). */
	css_computed_mask *mask;
	css_computed_clip_path *clip_path;

	lwc_string *font_language_override;
	lwc_string *font_palette_name;
	css_font_settings *font_feature_settings;
	css_font_settings *font_variation_settings;
	css_font_alternates *font_variant_alternates;
	/* addmisc.py */
	lwc_string *text_overflow_string[2];
	lwc_string **will_change;	/* NULL-terminated idents */
	css_computed_counter *counter_set;	/* name, value pairs, NULL name last */
	css_computed_border_image *border_image;
	css_computed_transitions *transitions;
	/* addbatch3.py */
	lwc_string *text_emphasis_string;
	lwc_string **color_scheme_idents;	/* NULL-terminated custom idents */
} css_computed_rare;

bool css__misc_equal(const css_computed_rare *a, const css_computed_rare *b);
void css__misc_destroy(css_computed_rare *r);
bool css__border_image_equal(const css_computed_border_image *a,
		const css_computed_border_image *b);
void css__border_image_destroy(css_computed_border_image *b);
bool css__transitions_equal(const css_computed_transitions *a,
		const css_computed_transitions *b);
void css__transitions_destroy(css_computed_transitions *t);

bool css__fonts_equal(const css_computed_rare *a, const css_computed_rare *b);
void css__fonts_destroy(css_computed_rare *r);

bool css__mask_equal(const css_computed_mask *a, const css_computed_mask *b);
void css__mask_destroy(css_computed_mask *m);
bool css__clip_path_equal(const css_computed_clip_path *a,
		const css_computed_clip_path *b);
void css__clip_path_destroy(css_computed_clip_path *cp);

#define CSS_RARE_POD_SIZE offsetof(css_computed_rare, end_of_pod)

/**
 * The style's rare block, allocated if it does not exist yet.
 *
 * \return the block, or NULL on allocation failure
 */
css_computed_rare *css__rare_alloc(css_computed_style *style);

/**
 * Do two styles agree on everything kept in the rare block?
 */
bool css__rare_equal(const css_computed_rare *a, const css_computed_rare *b);

void css__rare_destroy(css_computed_rare *rare);

#endif

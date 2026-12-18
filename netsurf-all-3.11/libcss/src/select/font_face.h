/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2011 Things Made Out Of Other Things Ltd.
 * Written by James Montgomerie <jamie@th.ingsmadeoutofotherthin.gs>
 */

#ifndef css_select_font_face_h_
#define css_select_font_face_h_

#include <libcss/font_face.h>


struct css_font_face_src {
	lwc_string *location;
	/*
	 * Bit allocations:
	 *
	 *    76543210
	 *  1 _fffffll	format | location type
	 */
	uint8_t bits[1];
};

struct css_font_face {
	lwc_string *font_family;
	css_font_face_src *srcs;
	uint32_t n_srcs;

	/* Numeric weight range, CSS 1..1000. A variable font declares one
	 * (`font-weight: 100 900`) and one file then serves every weight in
	 * it; the keyword and single-number forms set both ends the same.
	 * Zero means the descriptor was absent, and the pair below is then
	 * read off the `bits` weight instead. */
	uint16_t weight_min;
	uint16_t weight_max;

	/*
	 * Bit allocations:
	 *
	 *    76543210
	 *  1 __wwwwss	font-weight | font-style
	 */
	uint8_t bits[1];

	/* `unicode-range`, as start/end pairs: 2 * n_uranges entries, or NULL
	 * when the descriptor was absent (which means U+0-10FFFF). A font
	 * split into subsets declares one @font-face per range, identical in
	 * every other descriptor, and only this tells them apart. */
	uint32_t *uranges;
	uint32_t n_uranges;

	/* Which descriptors the rule declared (CSS_FONT_FACE_DESC_* bits):
	 * what the CSSOM reports as the rule's declaration block, and what a
	 * descriptor-support probe reads. */
	uint32_t set_mask;

	/* CSS Fonts 4 descriptors. font-stretch is a css_font_stretch_e;
	 * font-display a css_font_display_e; the overrides and size-adjust
	 * are percentages as css_fixed, negative for `normal`. */
	uint8_t stretch;
	uint8_t display;
	css_fixed ascent_override;
	css_fixed descent_override;
	css_fixed line_gap_override;
	css_fixed size_adjust;
	lwc_string *named_instance;	/* NULL for auto */
};

enum css_font_face_descriptor {
	CSS_FONT_FACE_DESC_FONT_FAMILY		= 1u << 0,
	CSS_FONT_FACE_DESC_SRC			= 1u << 1,
	CSS_FONT_FACE_DESC_FONT_STYLE		= 1u << 2,
	CSS_FONT_FACE_DESC_FONT_WEIGHT		= 1u << 3,
	CSS_FONT_FACE_DESC_UNICODE_RANGE	= 1u << 4,
	CSS_FONT_FACE_DESC_FONT_STRETCH		= 1u << 5,
	CSS_FONT_FACE_DESC_FONT_DISPLAY		= 1u << 6,
	CSS_FONT_FACE_DESC_FONT_FEATURE_SETTINGS = 1u << 7,
	CSS_FONT_FACE_DESC_FONT_VARIATION_SETTINGS = 1u << 8,
	CSS_FONT_FACE_DESC_ASCENT_OVERRIDE	= 1u << 9,
	CSS_FONT_FACE_DESC_DESCENT_OVERRIDE	= 1u << 10,
	CSS_FONT_FACE_DESC_LINE_GAP_OVERRIDE	= 1u << 11,
	CSS_FONT_FACE_DESC_SIZE_ADJUST		= 1u << 12,
	CSS_FONT_FACE_DESC_FONT_NAMED_INSTANCE	= 1u << 13
};

enum css_font_display_e {
	CSS_FONT_DISPLAY_AUTO = 0, CSS_FONT_DISPLAY_BLOCK, CSS_FONT_DISPLAY_SWAP,
	CSS_FONT_DISPLAY_FALLBACK, CSS_FONT_DISPLAY_OPTIONAL
};

css_error css__font_face_create(css_font_face **result);
css_error css__font_face_destroy(css_font_face *font_face);

css_error css__font_face_set_font_family(css_font_face *font_face,
		lwc_string *font_family);

css_error css__font_face_set_srcs(css_font_face *font_face,
		css_font_face_src *srcs, uint32_t n_srcs);

css_error css__font_face_set_weight_range(css_font_face *font_face,
		uint16_t min, uint16_t max);

css_error css__font_face_set_unicode_ranges(css_font_face *font_face,
		uint32_t *uranges, uint32_t n_uranges);

#endif

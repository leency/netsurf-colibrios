/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2011 Things Made Out Of Other Things Ltd.
 * Written by James Montgomerie <jamie@th.ingsmadeoutofotherthin.gs>
 */

#ifndef libcss_font_face_h_
#define libcss_font_face_h_

#ifdef __cplusplus
extern "C"
{
#endif

#include <libwapcaplet/libwapcaplet.h>

#include <libcss/errors.h>
#include <libcss/functypes.h>
#include <libcss/properties.h>
#include <libcss/types.h>

typedef enum css_font_face_format {
	CSS_FONT_FACE_FORMAT_UNSPECIFIED 	= 0x00,

	CSS_FONT_FACE_FORMAT_WOFF		= 0x01,
		/* WOFF (Web Open Font Format); .woff */
	CSS_FONT_FACE_FORMAT_OPENTYPE		= 0x02,
		/* TrueType or OpenType; .ttf, .otf */
	CSS_FONT_FACE_FORMAT_EMBEDDED_OPENTYPE 	= 0x04,
		/* Embedded OpenType; .eot */
	CSS_FONT_FACE_FORMAT_SVG		= 0x08,
		/* SVG Font; .svg, .svgz */

	CSS_FONT_FACE_FORMAT_UNKNOWN 		= 0x10,
		/* Format specified, but not recognised */

	CSS_FONT_FACE_FORMAT_WOFF2		= 0x20,
		/* WOFF 2.0 (Brotli-compressed); .woff2. Not in the CSS3
		 * Fonts draft this file was written against, but it is what
		 * the modern web serves first in every src list. */

	/* We don't define CSS_FONT_FACE_SRC_FORMAT_TRUETYPE as might be
	 * expected, because the CSS3 specification
	 *  (http://www.w3.org/TR/css3-fonts/, §4.3) says:
	 *	"Given the overlap in common usage between TrueType and
	 *	 OpenType, the format hints "truetype" and "opentype" must be
	 *	 considered as synonymous"
	 * so we compute a hint of 'truetype' to css_font_face_format_opentype.
	 */
} css_font_face_format;

typedef enum css_font_face_location_type {
	CSS_FONT_FACE_LOCATION_TYPE_UNSPECIFIED	= 0,
	CSS_FONT_FACE_LOCATION_TYPE_LOCAL	= 1,
	CSS_FONT_FACE_LOCATION_TYPE_URI		= 2,
} css_font_face_location_type;


css_error css_font_face_get_font_family(
		const css_font_face *font_face,
		lwc_string **font_family);

css_error css_font_face_count_srcs(const css_font_face *font_face,
		uint32_t *count);

/**
 * How many `unicode-range` intervals this face declares.
 *
 * Zero means the descriptor was absent, which per css-fonts-4 is U+0-10FFFF:
 * the face covers everything.
 */
css_error css_font_face_count_unicode_ranges(const css_font_face *font_face,
		uint32_t *count);
css_error css_font_face_get_unicode_range(const css_font_face *font_face,
		uint32_t index, uint32_t *start, uint32_t *end);
css_error css_font_face_get_src(const css_font_face *font_face, uint32_t index,
		const css_font_face_src **src);

css_error css_font_face_src_get_location(const css_font_face_src *src,
		lwc_string **location);

css_font_face_location_type css_font_face_src_location_type(
		const css_font_face_src *src);
css_font_face_format css_font_face_src_format(const css_font_face_src *src);

uint8_t css_font_face_font_style(const css_font_face *font_face);
uint8_t css_font_face_font_weight(const css_font_face *font_face);

/**
 * Numeric weight range accepted by a font-face.
 *
 * `@font-face { font-weight: 100 900 }` is how a variable font declares that
 * one file serves every weight; the single-value form gives a range of one.
 * Both come back here as a [min,max] pair in CSS's 1..1000 numbering, so a
 * client matching a desired weight has one rule to apply rather than two.
 *
 * \param font_face  The font-face
 * \param min        Updated with the lightest weight the face serves
 * \param max        Updated with the heaviest
 * \return CSS_OK on success, CSS_BADPARM on bad parameters
 */
css_error css_font_face_font_weight_range(const css_font_face *font_face,
		uint16_t *min, uint16_t *max);

#ifdef __cplusplus
}
#endif

#endif

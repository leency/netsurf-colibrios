/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2009 John-Mark Bell <jmb@netsurf-browser.org>
 */

#include <assert.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* <math.h> defines the SVID matherr codes as macros, and one of them is
 * OVERFLOW -- which is also a propstring enumerator, so propstrings.h below
 * would not compile. Nothing here uses matherr. */
#undef DOMAIN
#undef SING
#undef OVERFLOW
#undef UNDERFLOW
#undef TLOSS
#undef PLOSS

#include "stylesheet.h"
#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "calc.h"
#include "parse/properties/utils.h"
#include "utils/parserutilserror.h"


/**
 * Parse list-style-type value
 *
 * \param c	 Parsing context
 * \param ident	 Identifier to consider
 * \param value	 Pointer to location to receive value
 * \return CSS_OK on success,
 *	   CSS_INVALID if the input is not valid
 */
css_error css__parse_list_style_type_value(css_language *c, const css_token *ident,
		uint16_t *value)
{
	/* IDENT (disc, circle, square, decimal, decimal-leading-zero,
	 *	  lower-roman, upper-roman, lower-greek, lower-latin,
	 *	  upper-latin, armenian, georgian, lower-alpha, upper-alpha,
	 *	  none)
	 */
	#define MAP_ENTRIES 52
	bool match;
	int midx;
	const struct {
		int stringid;
		int value;
	} mapping[MAP_ENTRIES] = {
		{ DISC, LIST_STYLE_TYPE_DISC },
		{ CIRCLE, LIST_STYLE_TYPE_CIRCLE },
		{ SQUARE, LIST_STYLE_TYPE_SQUARE },
		{ DECIMAL, LIST_STYLE_TYPE_DECIMAL },
		{ DECIMAL_LEADING_ZERO, LIST_STYLE_TYPE_DECIMAL_LEADING_ZERO },
		{ LOWER_ROMAN, LIST_STYLE_TYPE_LOWER_ROMAN },
		{ UPPER_ROMAN, LIST_STYLE_TYPE_UPPER_ROMAN },
		{ LOWER_GREEK, LIST_STYLE_TYPE_LOWER_GREEK },
		{ LOWER_LATIN, LIST_STYLE_TYPE_LOWER_LATIN },
		{ UPPER_LATIN, LIST_STYLE_TYPE_UPPER_LATIN },
		{ ARMENIAN, LIST_STYLE_TYPE_ARMENIAN },
		{ GEORGIAN, LIST_STYLE_TYPE_GEORGIAN },
		{ LOWER_ALPHA, LIST_STYLE_TYPE_LOWER_ALPHA },
		{ UPPER_ALPHA, LIST_STYLE_TYPE_UPPER_ALPHA },
		{ NONE, LIST_STYLE_TYPE_NONE },
		{ BINARY, LIST_STYLE_TYPE_BINARY },
		{ OCTAL, LIST_STYLE_TYPE_OCTAL},
		{ LOWER_HEXADECIMAL, LIST_STYLE_TYPE_LOWER_HEXADECIMAL },
		{ UPPER_HEXADECIMAL, LIST_STYLE_TYPE_UPPER_HEXADECIMAL },
		{ ARABIC_INDIC, LIST_STYLE_TYPE_ARABIC_INDIC },
		{ LOWER_ARMENIAN, LIST_STYLE_TYPE_LOWER_ARMENIAN },
		{ UPPER_ARMENIAN, LIST_STYLE_TYPE_UPPER_ARMENIAN },
		{ BENGALI, LIST_STYLE_TYPE_BENGALI },
		{ CAMBODIAN, LIST_STYLE_TYPE_CAMBODIAN },
		{ KHMER, LIST_STYLE_TYPE_KHMER },
		{ CJK_DECIMAL, LIST_STYLE_TYPE_CJK_DECIMAL },
		{ DEVANAGARI, LIST_STYLE_TYPE_DEVANAGARI },
		{ GUJARATI, LIST_STYLE_TYPE_GUJARATI },
		{ GURMUKHI, LIST_STYLE_TYPE_GURMUKHI },
		{ HEBREW, LIST_STYLE_TYPE_HEBREW },
		{ KANNADA, LIST_STYLE_TYPE_KANNADA },
		{ LAO, LIST_STYLE_TYPE_LAO },
		{ MALAYALAM, LIST_STYLE_TYPE_MALAYALAM },
		{ MONGOLIAN, LIST_STYLE_TYPE_MONGOLIAN },
		{ MYANMAR, LIST_STYLE_TYPE_MYANMAR },
		{ ORIYA, LIST_STYLE_TYPE_ORIYA },
		{ PERSIAN, LIST_STYLE_TYPE_PERSIAN },
		{ TAMIL, LIST_STYLE_TYPE_TAMIL },
		{ TELUGU, LIST_STYLE_TYPE_TELUGU },
		{ THAI, LIST_STYLE_TYPE_THAI },
		{ TIBETAN, LIST_STYLE_TYPE_TIBETAN },
		{ CJK_EARTHLY_BRANCH, LIST_STYLE_TYPE_CJK_EARTHLY_BRANCH },
		{ CJK_HEAVENLY_STEM, LIST_STYLE_TYPE_CJK_HEAVENLY_STEM },
		{ HIAGANA, LIST_STYLE_TYPE_HIAGANA },
		{ HIAGANA_IROHA, LIST_STYLE_TYPE_HIAGANA_IROHA },
		{ KATAKANA, LIST_STYLE_TYPE_KATAKANA },
		{ KATAKANA_IROHA, LIST_STYLE_TYPE_KATAKANA_IROHA },
		{ JAPANESE_INFORMAL, LIST_STYLE_TYPE_JAPANESE_INFORMAL },
		{ JAPANESE_FORMAL, LIST_STYLE_TYPE_JAPANESE_FORMAL },
		{ KOREAN_HANGUL_FORMAL, LIST_STYLE_TYPE_KOREAN_HANGUL_FORMAL },
		{ KOREAN_HANJA_INFORMAL, LIST_STYLE_TYPE_KOREAN_HANJA_INFORMAL },
		{ KOREAN_HANJA_FORMAL, LIST_STYLE_TYPE_KOREAN_HANJA_FORMAL }
	};

	for (midx = 0; midx < MAP_ENTRIES; midx++) {
		if ((lwc_string_caseless_isequal(
				ident->idata,
				c->strings[mapping[midx].stringid],
				&match) == lwc_error_ok && match)) {
			*value = mapping[midx].value;
			return CSS_OK;
		}
	}

	return CSS_INVALID;
}



/**
 * Parse border-{top,right,bottom,left} shorthand
 *
 * \param c	  Parsing context
 * \param vector  Vector of tokens to process
 * \param ctx	  Pointer to vector iteration context
 * \param side	  The side we're parsing for
 * \param result  Pointer to location to receive resulting style
 * \return CSS_OK on success,
 *	   CSS_NOMEM on memory exhaustion,
 *	   CSS_INVALID if the input is not valid
 *
 * Post condition: \a *ctx is updated with the next token to process
 *		   If the input is invalid, then \a *ctx remains unchanged.
 */
css_error css__parse_border_side(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, enum border_side_e side)
{
	return css__parse_border_side_ops(c, vector, ctx, result,
			CSS_PROP_BORDER_TOP_COLOR + side,
			CSS_PROP_BORDER_TOP_STYLE + side,
			CSS_PROP_BORDER_TOP_WIDTH + side);
}

/**
 * Parse a `<line-width> || <line-style> || <color>` border shorthand into
 * three named longhands.
 *
 * The physical sides are handled by css__parse_border_side() above; the
 * flow-relative ones (`border-block-start` and friends, CSS Logical 1) name
 * their longhands here directly, since their opcodes are not an arithmetic
 * offset from the top side's.
 */
css_error css__parse_border_side_ops(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, enum css_properties_e op_color,
		enum css_properties_e op_style, enum css_properties_e op_width)
{
	int32_t orig_ctx = *ctx;
	int prev_ctx;
	const css_token *token;
	css_error error = CSS_OK;
	bool color = true;
	bool style = true;
	bool width = true;
	css_style *color_style;
	css_style *style_style;
	css_style *width_style;

	/* Firstly, handle inherit */
	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	if (is_css_inherit(c, token)) {
		error = css_stylesheet_style_inherit(result, op_color);
		if (error != CSS_OK)
			return error;

		error = css_stylesheet_style_inherit(result, op_style);
		if (error != CSS_OK)
			return error;

		error = css_stylesheet_style_inherit(result, op_width);
		if (error == CSS_OK)
			parserutils_vector_iterate(vector, ctx);

		return error;
	}

	/* allocate styles */
	error = css__stylesheet_style_create(c->sheet, &color_style);
	if (error != CSS_OK)
		return error;

	error = css__stylesheet_style_create(c->sheet, &style_style);
	if (error != CSS_OK) {
		css__stylesheet_style_destroy(color_style);
		return error;
	}

	error = css__stylesheet_style_create(c->sheet, &width_style);
	if (error != CSS_OK) {
		css__stylesheet_style_destroy(color_style);
		css__stylesheet_style_destroy(style_style);
		return error;
	}

	/* Attempt to parse the various longhand properties */
	do {
		prev_ctx = *ctx;
		error = CSS_OK;

		/* Ensure that we're not about to parse another inherit */
		token = parserutils_vector_peek(vector, *ctx);
		if (token != NULL && is_css_inherit(c, token)) {
			error = CSS_INVALID;
			goto css__parse_border_side_cleanup;
		}

		/* Try each property parser in turn, but only if we
		 * haven't already got a value for this property.
		 */
		if ((color) &&
		    (error = css__parse_border_side_color(c, vector, ctx,
			     color_style, op_color)) == CSS_OK) {
			color = false;
		} else if ((style) &&
			   (error = css__parse_border_side_style(c, vector, ctx,
				    style_style, op_style)) == CSS_OK) {
			style = false;
		} else if ((width) &&
			   (error = css__parse_border_side_width(c, vector, ctx,
				    width_style, op_width)) == CSS_OK) {
			width = false;
		}

		if (error == CSS_OK) {
			consumeWhitespace(vector, ctx);

			token = parserutils_vector_peek(vector, *ctx);
		} else {
			/* Forcibly cause loop to exit */
			token = NULL;
		}
	} while (*ctx != prev_ctx && token != NULL);

	if (style) {
		error = css__stylesheet_style_appendOPV(style_style,
				op_style, 0, BORDER_STYLE_NONE);
		if (error != CSS_OK)
			goto css__parse_border_side_cleanup;
	}

	if (width) {
		error = css__stylesheet_style_appendOPV(width_style,
				op_width, 0, BORDER_WIDTH_MEDIUM);
		if (error != CSS_OK)
			goto css__parse_border_side_cleanup;
	}

	if (color) {
		error = css__stylesheet_style_appendOPV(color_style,
				op_color, 0, BORDER_COLOR_CURRENT_COLOR);
		if (error != CSS_OK)
			goto css__parse_border_side_cleanup;
	}

	error = css__stylesheet_merge_style(result, color_style);
	if (error != CSS_OK)
		goto css__parse_border_side_cleanup;

	error = css__stylesheet_merge_style(result, style_style);
	if (error != CSS_OK)
		goto css__parse_border_side_cleanup;

	error = css__stylesheet_merge_style(result, width_style);

css__parse_border_side_cleanup:
	css__stylesheet_style_destroy(color_style);
	css__stylesheet_style_destroy(style_style);
	css__stylesheet_style_destroy(width_style);

	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}


/**
 * Convert Hue Saturation Lightness value to RGB.
 *
 * \param hue Hue in degrees 0..360
 * \param sat Saturation value in percent 0..100
 * \param lit Lightness value in percent 0..100
 * \param r red component
 * \param g green component
 * \param b blue component
 */
static void HSL_to_RGB(css_fixed hue, css_fixed sat, css_fixed lit, uint8_t *r, uint8_t *g, uint8_t *b)
{
	css_fixed min_rgb, max_rgb, chroma;
	css_fixed relative_hue, scaled_hue, mid1, mid2;
	int sextant;

#define ORGB(R, G, B) \
	*r = FIXTOINT(FDIV(FMUL((R), F_255), F_100)); \
	*g = FIXTOINT(FDIV(FMUL((G), F_255), F_100)); \
	*b = FIXTOINT(FDIV(FMUL((B), F_255), F_100))

	/* If saturation is zero there is no hue and r = g = b = lit */
	if (sat == INTTOFIX(0)) {
		ORGB(lit, lit, lit);
		return;
	}

	/* Compute max(r,g,b) */
	if (lit <= INTTOFIX(50)) {
		max_rgb = FDIV(FMUL(lit, FADD(sat, F_100)), F_100);
	} else {
		max_rgb = FDIV(FSUB(FMUL(FADD(lit, sat), F_100), FMUL(lit, sat)), F_100);
	}

	/* Compute min(r,g,b) */
	min_rgb = FSUB(FMUL(lit, INTTOFIX(2)), max_rgb);

	/* We know that the value of at least one of the components is
	 * max(r,g,b) and that the value of at least one of the other
	 * components is min(r,g,b).
	 *
	 * We can determine which components have these values by
	 * considering which the sextant of the hexcone the hue lies
	 * in:
	 *
	 * Sextant:	max(r,g,b):	min(r,g,b):
	 *
	 * 0		r		b
	 * 1		g		b
	 * 2		g		r
	 * 3		b		r
	 * 4		b		g
	 * 5		r		g
	 *
	 * Thus, we need only compute the value of the third component
	 */

	/* Chroma is the difference between min and max */
	chroma = FSUB(max_rgb, min_rgb);

	/* Compute which sextant the hue lies in (truncates result) */
	hue = FDIV(FMUL(hue, INTTOFIX(6)), F_360);
	sextant = FIXTOINT(hue);

	/* Compute offset of hue from start of sextant */
	relative_hue = FSUB(hue, INTTOFIX(sextant));

	/* Scale offset by chroma */
        scaled_hue = FMUL(relative_hue, chroma);

	/* Compute potential values of the third colour component */
        mid1 = FADD(min_rgb, scaled_hue);
        mid2 = FSUB(max_rgb, scaled_hue);

	/* Populate result */
        switch (sextant) {
	case 0: ORGB(max_rgb,   mid1,      min_rgb); break;
	case 1: ORGB(mid2,      max_rgb,   min_rgb); break;
	case 2: ORGB(min_rgb,   max_rgb,   mid1); break;
	case 3: ORGB(min_rgb,   mid2,      max_rgb); break;
	case 4: ORGB(mid1,      min_rgb,   max_rgb); break;
	case 5: ORGB(max_rgb,   min_rgb,   mid2); break;
        }

#undef ORGB
}

/**
 * Convert an sRGB triple to Hue Saturation Lightness.
 *
 * The inverse of HSL_to_RGB(), needed by the relative colour syntax: the base
 * colour arrives as sRGB whatever it was written as, so `hsl(from C h s l)`
 * has to decompose it before its channel keywords mean anything.
 *
 * \param r8   red component, 0..255
 * \param g8   green component, 0..255
 * \param b8   blue component, 0..255
 * \param hue  Hue in degrees 0..360
 * \param sat  Saturation in percent 0..100
 * \param lit  Lightness in percent 0..100
 */
static void RGB_to_HSL(uint8_t r8, uint8_t g8, uint8_t b8,
		css_fixed *hue, css_fixed *sat, css_fixed *lit)
{
	css_fixed r, g, b, max, min, sum, delta;

	r = FDIV(FMUL(INTTOFIX(r8), F_100), F_255);
	g = FDIV(FMUL(INTTOFIX(g8), F_100), F_255);
	b = FDIV(FMUL(INTTOFIX(b8), F_100), F_255);

	max = (r > g) ? ((r > b) ? r : b) : ((g > b) ? g : b);
	min = (r < g) ? ((r < b) ? r : b) : ((g < b) ? g : b);

	sum = FADD(max, min);
	*lit = FDIV(sum, INTTOFIX(2));

	if (max == min) {
		/* Achromatic: no hue, and saturation is zero. */
		*hue = 0;
		*sat = 0;
		return;
	}

	delta = FSUB(max, min);

	if (*lit <= INTTOFIX(50))
		*sat = FDIV(FMUL(delta, F_100), sum);
	else
		*sat = FDIV(FMUL(delta, F_100), FSUB(INTTOFIX(200), sum));

	if (max == r)
		*hue = FMUL(INTTOFIX(60), FDIV(FSUB(g, b), delta));
	else if (max == g)
		*hue = FADD(INTTOFIX(120),
				FMUL(INTTOFIX(60), FDIV(FSUB(b, r), delta)));
	else
		*hue = FADD(INTTOFIX(240),
				FMUL(INTTOFIX(60), FDIV(FSUB(r, g), delta)));

	while (*hue < 0)
		*hue = FADD(*hue, F_360);
	while (*hue >= F_360)
		*hue = FSUB(*hue, F_360);
}

/* --- colour spaces -------------------------------------------------------
 *
 * Everything below converts between sRGB and the spaces CSS Color 4 added, so
 * that `oklch()`, `lab()`, `color()` and `color-mix()` can be reduced to the
 * plain sRGB triple that is the only colour a libcss stylesheet can store.
 *
 * This is the one part of the parser that works in `double` rather than
 * css_fixed. The conversions are matrix products and cube laws over numbers
 * like 0.0041960863, and 22.10 fixed point cannot carry them: the round trip
 * through OKLab loses whole 8-bit steps. It costs nothing to use doubles here
 * because none of it runs during layout -- a colour is converted once, when
 * the declaration is parsed, and what is stored is the 32-bit result.
 *
 * Colours are passed around as sRGB in 0..1 (gamma-encoded, i.e. the same
 * numbers as the hex form), unclamped so that intermediate results outside the
 * gamut survive until the final quantisation.
 */

/** Spaces a colour can be expressed in, or interpolated in. */
enum colour_space {
	SP_SRGB,		/* r g b, 0..1, gamma encoded */
	SP_SRGB_LINEAR,		/* r g b, 0..1, linear light */
	SP_HSL,			/* h 0..360, s 0..100, l 0..100 */
	SP_HWB,			/* h 0..360, w 0..100, b 0..100 */
	SP_LAB,			/* L 0..100, a, b (CIE Lab, D50) */
	SP_LCH,			/* L 0..100, C, H 0..360 */
	SP_OKLAB,		/* L 0..1, a, b */
	SP_OKLCH,		/* L 0..1, C, H 0..360 */
	SP_XYZ_D65,		/* X Y Z */
	SP_XYZ_D50,		/* X Y Z */
	SP_DISPLAY_P3,		/* r g b, 0..1, P3 primaries, sRGB transfer */
	SP_REC2020		/* r g b, 0..1, BT.2020 primaries and transfer */
};

/** True for spaces whose first component is an angle, so it must be
 * interpolated the short way round rather than linearly. */
static bool space_is_polar(enum colour_space sp)
{
	return sp == SP_HSL || sp == SP_HWB ||
			sp == SP_LCH || sp == SP_OKLCH;
}

/** sRGB transfer function, gamma-encoded value to linear light. */
static double srgb_decode(double c)
{
	double sign = (c < 0.0) ? -1.0 : 1.0;

	c = c * sign;

	if (c <= 0.04045)
		return sign * (c / 12.92);

	/* pow() is spelled out through exp/log: the target's libm has a
	 * dependable double exp/log pair, and this avoids relying on pow(). */
	return sign * exp(2.4 * log((c + 0.055) / 1.055));
}

/** sRGB transfer function, linear light to gamma-encoded value. */
static double srgb_encode(double c)
{
	double sign = (c < 0.0) ? -1.0 : 1.0;

	c = c * sign;

	if (c <= 0.0031308)
		return sign * (12.92 * c);

	if (c == 0.0)
		return 0.0;

	return sign * (1.055 * exp(log(c) / 2.4) - 0.055);
}

/** BT.2020 transfer function, gamma-encoded value to linear light. */
static double rec2020_decode(double c)
{
	static const double alpha = 1.09929682680944;
	static const double beta = 0.018053968510807;
	double sign = (c < 0.0) ? -1.0 : 1.0;

	c = c * sign;

	if (c < beta * 4.5)
		return sign * (c / 4.5);

	return sign * exp(log((c + alpha - 1.0) / alpha) / 0.45);
}

/** Multiply a 3-vector by a 3x3 matrix given in row-major order. */
static void mat3(const double m[9], const double v[3], double out[3])
{
	int i;

	for (i = 0; i < 3; i++) {
		out[i] = m[i * 3 + 0] * v[0] + m[i * 3 + 1] * v[1] +
				m[i * 3 + 2] * v[2];
	}
}

/* Linear sRGB <-> XYZ (D65), and the Bradford adaptation to and from D50 that
 * CIE Lab is defined against. */
static const double m_lrgb_to_xyz65[9] = {
	0.41239079926595934, 0.357584339383878,   0.1804807884018343,
	0.21263900587151027, 0.715168678767756,   0.07219231536073371,
	0.01933081871559182, 0.11919477979462598, 0.9505321522496607
};
static const double m_xyz65_to_lrgb[9] = {
	 3.2409699419045226,  -1.537383177570094,   -0.4986107602930034,
	-0.9692436362808796,   1.8759675015077202,   0.04155505740717559,
	 0.05563007969699366, -0.20397695888897652,  1.0569715142428786
};
static const double m_xyz65_to_xyz50[9] = {
	 1.0479298208405488,   0.022946793341019088, -0.05019222954313557,
	 0.029627815688159344, 0.990434484573249,    -0.01707382502938514,
	-0.009243058152591178, 0.015055144896577895,  0.7518742899580008
};
static const double m_xyz50_to_xyz65[9] = {
	 0.9554734527042182,  -0.023098536874261423, 0.0632593086610217,
	-0.028369706963208136, 1.0099954580058226,   0.021041398966943008,
	 0.012314001688319899,-0.020507696433477912, 1.3303659366080753
};
static const double m_p3_to_xyz65[9] = {
	0.4865709486482162, 0.26566769316909306, 0.1982172852343625,
	0.2289745640697488, 0.6917385218365064,  0.079286914093745,
	0.0,                0.04511338185890264, 1.043944368900976
};
static const double m_rec2020_to_xyz65[9] = {
	0.6369580483012914, 0.14461690358620832, 0.1688809751641721,
	0.2627002120112671, 0.6779980715188708,  0.05930171646986196,
	0.0,                0.028072693049087428,1.060985057710791
};

/* OKLab, per Bjorn Ottosson. The forward direction cubes and the reverse takes
 * a cube root; both are done with exp/log rather than cbrt(). */
static const double m_lrgb_to_lms[9] = {
	0.4122214708, 0.5363325363, 0.0514459929,
	0.2119034982, 0.6806995451, 0.1073969566,
	0.0883024619, 0.2817188376, 0.6299787005
};
static const double m_lms_to_oklab[9] = {
	0.2104542553,  0.7936177850, -0.0040720468,
	1.9779984951, -2.4285922050,  0.4505937099,
	0.0259040371,  0.7827717662, -0.8086757660
};
static const double m_oklab_to_lms[9] = {
	1.0, 0.3963377774,  0.2158037573,
	1.0, -0.1055613458, -0.0638541728,
	1.0, -0.0894841775, -1.2914855480
};
static const double m_lms_to_lrgb[9] = {
	 4.0767416621, -3.3077115913,  0.2309699292,
	-1.2684380046,  2.6097574011, -0.3413193965,
	-0.0041960863, -0.7034186147,  1.7076147010
};

/** Signed cube root, for the LMS -> OKLab direction. */
static double cbrt_signed(double v)
{
	double sign = (v < 0.0) ? -1.0 : 1.0;

	v = v * sign;
	if (v == 0.0)
		return 0.0;

	return sign * exp(log(v) / 3.0);
}

/** Rectangular (a, b) to polar (C, H in degrees). */
static void rect_to_polar(double a, double b, double *c, double *h)
{
	*c = sqrt(a * a + b * b);
	*h = atan2(b, a) * (180.0 / 3.14159265358979323846);
	while (*h < 0.0)
		*h += 360.0;
	while (*h >= 360.0)
		*h -= 360.0;
}

/** Polar (C, H in degrees) to rectangular (a, b). */
static void polar_to_rect(double c, double h, double *a, double *b)
{
	double rad = h * (3.14159265358979323846 / 180.0);

	*a = c * cos(rad);
	*b = c * sin(rad);
}

/** HSL (h 0..360, s/l 0..100) to sRGB 0..1, in double. */
static void hsl_to_srgb(const double in[3], double rgb[3])
{
	double h = in[0], s = in[1] / 100.0, l = in[2] / 100.0;
	double c, x, m;
	int sextant;

	while (h < 0.0)
		h += 360.0;
	while (h >= 360.0)
		h -= 360.0;

	if (s < 0.0)
		s = 0.0;

	c = (1.0 - fabs(2.0 * l - 1.0)) * s;
	h /= 60.0;
	sextant = (int) h;
	x = c * (1.0 - fabs(h - 2.0 * (double) (sextant / 2) - 1.0));
	m = l - c / 2.0;

	switch (sextant) {
	case 0:  rgb[0] = c; rgb[1] = x; rgb[2] = 0; break;
	case 1:  rgb[0] = x; rgb[1] = c; rgb[2] = 0; break;
	case 2:  rgb[0] = 0; rgb[1] = c; rgb[2] = x; break;
	case 3:  rgb[0] = 0; rgb[1] = x; rgb[2] = c; break;
	case 4:  rgb[0] = x; rgb[1] = 0; rgb[2] = c; break;
	default: rgb[0] = c; rgb[1] = 0; rgb[2] = x; break;
	}

	rgb[0] += m;
	rgb[1] += m;
	rgb[2] += m;
}

/** sRGB 0..1 to HSL (h 0..360, s/l 0..100), in double. */
static void srgb_to_hsl(const double rgb[3], double out[3])
{
	double max = rgb[0], min = rgb[0], d;
	int i;

	for (i = 1; i < 3; i++) {
		if (rgb[i] > max)
			max = rgb[i];
		if (rgb[i] < min)
			min = rgb[i];
	}

	out[2] = (max + min) / 2.0 * 100.0;
	d = max - min;

	if (d == 0.0) {
		out[0] = 0.0;
		out[1] = 0.0;
		return;
	}

	out[1] = d / (1.0 - fabs(max + min - 1.0)) * 100.0;

	if (max == rgb[0])
		out[0] = 60.0 * (rgb[1] - rgb[2]) / d;
	else if (max == rgb[1])
		out[0] = 120.0 + 60.0 * (rgb[2] - rgb[0]) / d;
	else
		out[0] = 240.0 + 60.0 * (rgb[0] - rgb[1]) / d;

	while (out[0] < 0.0)
		out[0] += 360.0;
	while (out[0] >= 360.0)
		out[0] -= 360.0;
}

/**
 * Convert a colour from an arbitrary space into sRGB.
 *
 * \param in   The three components, in the space's own units
 * \param sp   Space the components are in
 * \param rgb  Receives sRGB, gamma encoded, nominally 0..1 but unclamped
 */
static void space_to_srgb(const double in[3], enum colour_space sp,
		double rgb[3])
{
	double t[3], u[3];
	int i;

	switch (sp) {
	case SP_SRGB:
		rgb[0] = in[0]; rgb[1] = in[1]; rgb[2] = in[2];
		return;

	case SP_SRGB_LINEAR:
		for (i = 0; i < 3; i++)
			rgb[i] = srgb_encode(in[i]);
		return;

	case SP_HSL:
		hsl_to_srgb(in, rgb);
		return;

	case SP_HWB: {
		double h[3], w = in[1] / 100.0, bl = in[2] / 100.0;

		if (w + bl >= 1.0) {
			double grey = w / (w + bl);

			rgb[0] = rgb[1] = rgb[2] = grey;
			return;
		}

		h[0] = in[0]; h[1] = 100.0; h[2] = 50.0;
		hsl_to_srgb(h, rgb);

		for (i = 0; i < 3; i++)
			rgb[i] = rgb[i] * (1.0 - w - bl) + w;
		return;
	}

	case SP_LCH:
		t[0] = in[0];
		polar_to_rect(in[1], in[2], &t[1], &t[2]);
		space_to_srgb(t, SP_LAB, rgb);
		return;

	case SP_LAB: {
		/* Lab -> XYZ (D50). f() is cubic above the linear toe. */
		static const double e = 216.0 / 24389.0;
		static const double k = 24389.0 / 27.0;
		/* D50 white point */
		static const double wp[3] = { 0.3457 / 0.3585, 1.0,
				(1.0 - 0.3457 - 0.3585) / 0.3585 };
		double f[3];

		f[1] = (in[0] + 16.0) / 116.0;
		f[0] = in[1] / 500.0 + f[1];
		f[2] = f[1] - in[2] / 200.0;

		for (i = 0; i < 3; i++) {
			double c = f[i] * f[i] * f[i];

			if (i == 1)
				t[i] = (in[0] > k * e) ? c :
						(in[0] / k);
			else
				t[i] = (c > e) ? c : ((116.0 * f[i] - 16.0) / k);

			t[i] *= wp[i];
		}

		space_to_srgb(t, SP_XYZ_D50, rgb);
		return;
	}

	case SP_OKLCH:
		t[0] = in[0];
		polar_to_rect(in[1], in[2], &t[1], &t[2]);
		space_to_srgb(t, SP_OKLAB, rgb);
		return;

	case SP_OKLAB:
		mat3(m_oklab_to_lms, in, t);
		for (i = 0; i < 3; i++)
			t[i] = t[i] * t[i] * t[i];
		mat3(m_lms_to_lrgb, t, u);
		for (i = 0; i < 3; i++)
			rgb[i] = srgb_encode(u[i]);
		return;

	case SP_XYZ_D50:
		mat3(m_xyz50_to_xyz65, in, t);
		space_to_srgb(t, SP_XYZ_D65, rgb);
		return;

	case SP_XYZ_D65:
		mat3(m_xyz65_to_lrgb, in, t);
		for (i = 0; i < 3; i++)
			rgb[i] = srgb_encode(t[i]);
		return;

	case SP_DISPLAY_P3:
		for (i = 0; i < 3; i++)
			t[i] = srgb_decode(in[i]);
		mat3(m_p3_to_xyz65, t, u);
		space_to_srgb(u, SP_XYZ_D65, rgb);
		return;

	case SP_REC2020:
		for (i = 0; i < 3; i++)
			t[i] = rec2020_decode(in[i]);
		mat3(m_rec2020_to_xyz65, t, u);
		space_to_srgb(u, SP_XYZ_D65, rgb);
		return;
	}

	rgb[0] = rgb[1] = rgb[2] = 0.0;
}

/**
 * Convert an sRGB colour into an arbitrary space.
 *
 * The inverse of space_to_srgb(), needed only by color-mix(), which has to
 * interpolate in the space the author names and come back out again.
 *
 * \param rgb  sRGB, gamma encoded
 * \param sp   Space to convert to
 * \param out  Receives the three components in that space's units
 */
static void srgb_to_space(const double rgb[3], enum colour_space sp,
		double out[3])
{
	double t[3], u[3];
	int i;

	switch (sp) {
	case SP_SRGB:
		out[0] = rgb[0]; out[1] = rgb[1]; out[2] = rgb[2];
		return;

	case SP_SRGB_LINEAR:
		for (i = 0; i < 3; i++)
			out[i] = srgb_decode(rgb[i]);
		return;

	case SP_HSL:
		srgb_to_hsl(rgb, out);
		return;

	case SP_HWB: {
		double max = rgb[0], min = rgb[0];

		srgb_to_hsl(rgb, t);
		for (i = 1; i < 3; i++) {
			if (rgb[i] > max)
				max = rgb[i];
			if (rgb[i] < min)
				min = rgb[i];
		}
		out[0] = t[0];
		out[1] = min * 100.0;
		out[2] = (1.0 - max) * 100.0;
		return;
	}

	case SP_LCH:
		srgb_to_space(rgb, SP_LAB, t);
		out[0] = t[0];
		rect_to_polar(t[1], t[2], &out[1], &out[2]);
		return;

	case SP_LAB: {
		static const double e = 216.0 / 24389.0;
		static const double k = 24389.0 / 27.0;
		static const double wp[3] = { 0.3457 / 0.3585, 1.0,
				(1.0 - 0.3457 - 0.3585) / 0.3585 };
		double f[3];

		srgb_to_space(rgb, SP_XYZ_D50, t);

		for (i = 0; i < 3; i++) {
			double r = t[i] / wp[i];

			f[i] = (r > e) ? cbrt_signed(r) :
					((k * r + 16.0) / 116.0);
		}

		out[0] = 116.0 * f[1] - 16.0;
		out[1] = 500.0 * (f[0] - f[1]);
		out[2] = 200.0 * (f[1] - f[2]);
		return;
	}

	case SP_OKLCH:
		srgb_to_space(rgb, SP_OKLAB, t);
		out[0] = t[0];
		rect_to_polar(t[1], t[2], &out[1], &out[2]);
		return;

	case SP_OKLAB:
		for (i = 0; i < 3; i++)
			t[i] = srgb_decode(rgb[i]);
		mat3(m_lrgb_to_lms, t, u);
		for (i = 0; i < 3; i++)
			u[i] = cbrt_signed(u[i]);
		mat3(m_lms_to_oklab, u, out);
		return;

	case SP_XYZ_D50:
		srgb_to_space(rgb, SP_XYZ_D65, t);
		mat3(m_xyz65_to_xyz50, t, out);
		return;

	case SP_XYZ_D65:
		for (i = 0; i < 3; i++)
			t[i] = srgb_decode(rgb[i]);
		mat3(m_lrgb_to_xyz65, t, out);
		return;

	case SP_DISPLAY_P3:
	case SP_REC2020:
		/* Never used as an interpolation space here. */
		break;
	}

	out[0] = out[1] = out[2] = 0.0;
}

/** Quantise an sRGB double triple and an alpha to the stored AARRGGBB. */
static uint32_t srgb_to_result(const double rgb[3], double alpha)
{
	uint32_t out = 0;
	int i;

	for (i = 0; i < 3; i++) {
		double v = rgb[i] * 255.0 + 0.5;
		int32_t c;

		/* Out-of-gamut results are clipped per channel. Chroma
		 * reduction would be the better answer, but nothing
		 * downstream can represent a wide-gamut colour anyway. */
		if (v < 0.0)
			v = 0.0;
		else if (v > 255.0)
			v = 255.0;

		c = (int32_t) v;
		out |= ((uint32_t) c) << (16 - i * 8);
	}

	alpha = alpha * 255.0 + 0.5;
	if (alpha < 0.0)
		alpha = 0.0;
	else if (alpha > 255.0)
		alpha = 255.0;

	return out | (((uint32_t) alpha) << 24);
}

/**
 * Case-insensitively compare an interned string against an ASCII keyword.
 *
 * The relative colour syntax's channel keywords (`r`, `g`, `b`, `h`, `s`, `l`,
 * `alpha`, and `from` itself) are matched here rather than through the
 * propstring table: they are only ever meaningful inside one function's
 * argument list, so interning eight more strings for the whole library to
 * carry buys nothing.
 *
 * \param s   Interned string to test
 * \param kw  Lowercase ASCII keyword to test against
 * \return true if they match
 */
static bool rel_keyword(lwc_string *s, const char *kw)
{
	const char *d = lwc_string_data(s);
	size_t len = lwc_string_length(s);
	size_t i;

	if (len != strlen(kw))
		return false;

	for (i = 0; i < len; i++) {
		char ch = d[i];

		if (ch >= 'A' && ch <= 'Z')
			ch += 'a' - 'A';

		if (ch != kw[i])
			return false;
	}

	return true;
}

/**
 * Read the leading number of a token as a double.
 *
 * The colour functions do not go through css__number_from_lwc_string() for
 * their components: it returns a css_fixed, and 22.10 fixed point cannot hold
 * them. OKLab chroma lives in 0..0.4, so its 1/1024 quantum is a quarter of a
 * percent of the whole range and shows up as a whole 8-bit step in the result.
 * Everything from here to srgb_to_result() therefore stays in double.
 *
 * \param s         Token data, e.g. "0.15" or "210deg"
 * \param value     Pointer to location to receive the value
 * \param consumed  Pointer to location to receive the length consumed
 * \return true on success, false if there is no number at the start
 */
static bool token_double(lwc_string *s, double *value, size_t *consumed)
{
	char buf[64];
	const char *data = lwc_string_data(s);
	size_t len = lwc_string_length(s);
	char *end = NULL;

	/* lwc strings are counted, not necessarily terminated. */
	if (len >= sizeof(buf))
		return false;

	memcpy(buf, data, len);
	buf[len] = '\0';

	*value = strtod(buf, &end);
	if (end == buf)
		return false;

	*consumed = (size_t) (end - buf);

	return true;
}

/**
 * Read a <dimension> token as an angle in degrees.
 *
 * \param dim  Token data, e.g. "210deg"
 * \param deg  Pointer to location to receive the angle in degrees
 * \return CSS_OK      on success,
 *         CSS_INVALID if the token is not an angle
 */
static css_error angle_degrees(lwc_string *dim, double *deg)
{
	const char *data = lwc_string_data(dim);
	size_t len = lwc_string_length(dim);
	size_t consumed = 0;
	css_error error;
	uint32_t unit;

	if (token_double(dim, deg, &consumed) == false)
		return CSS_INVALID;
	if (consumed == 0 || consumed == len)
		return CSS_INVALID;

	error = css__parse_unit_keyword(data + consumed, len - consumed, &unit);
	if (error != CSS_OK)
		return error;

	switch (unit) {
	case UNIT_DEG:
		break;
	case UNIT_GRAD:
		*deg = *deg * 360.0 / 400.0;
		break;
	case UNIT_RAD:
		*deg = *deg * 180.0 / 3.14159265358979323846;
		break;
	case UNIT_TURN:
		*deg = *deg * 360.0;
		break;
	default:
		return CSS_INVALID;
	}

	return CSS_OK;
}

/**
 * Parse one component of a CSS Color 4 colour function, as a double.
 *
 * A component is a <number>, a <percentage>, `none`, or -- where the channel
 * is a hue -- an <angle>. Percentages are scaled by \a pct_base, which is what
 * 100% denotes for that channel: 1 for the sRGB and OKLab channels, 100 for
 * Lab's lightness, 125 for Lab's a and b, and so on. The scaling is what makes
 * one parser serve every function, since the grammars differ only in units.
 *
 * \param vector    Vector of tokens to process
 * \param ctx       Pointer to vector iteration context
 * \param pct_base  Value 100% denotes, or 0 if percentages are invalid
 * \param angle     Whether an <angle> dimension is accepted
 * \param value     Pointer to location to receive the value
 * \param none      Pointer to location to receive whether the component was
 *                  written `none`, or NULL if the caller does not care
 * \return CSS_OK      on success,
 *         CSS_INVALID if the next token is not a component
 */
static css_error modern_component(const parserutils_vector *vector,
		int32_t *ctx, double pct_base, bool angle, double *value,
		bool *none)
{
	const css_token *token;
	size_t consumed = 0;

	if (none != NULL)
		*none = false;

	consumeWhitespace(vector, ctx);

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	if (token->type == CSS_TOKEN_IDENT) {
		/* A missing component. Its used value is zero -- which is all
		 * a painted colour ever sees -- but color-mix() takes the
		 * other colour's value for it instead, so the caller is told
		 * that this is what it was. */
		if (rel_keyword(token->idata, "none") == false)
			return CSS_INVALID;
		parserutils_vector_iterate(vector, ctx);
		if (none != NULL)
			*none = true;
		*value = 0.0;
		return CSS_OK;
	}

	if (token->type == CSS_TOKEN_DIMENSION) {
		if (angle == false)
			return CSS_INVALID;
		if (angle_degrees(token->idata, value) != CSS_OK)
			return CSS_INVALID;
		parserutils_vector_iterate(vector, ctx);
		return CSS_OK;
	}

	if (token->type != CSS_TOKEN_NUMBER &&
			token->type != CSS_TOKEN_PERCENTAGE)
		return CSS_INVALID;

	if (token->type == CSS_TOKEN_PERCENTAGE && pct_base == 0.0)
		return CSS_INVALID;

	if (token_double(token->idata, value, &consumed) == false)
		return CSS_INVALID;
	if (consumed != lwc_string_length(token->idata))
		return CSS_INVALID;

	parserutils_vector_iterate(vector, ctx);

	if (token->type == CSS_TOKEN_PERCENTAGE)
		*value = *value * pct_base / 100.0;

	return CSS_OK;
}

/** What 100% means for each channel of a colour function, and whether the
 * channel is a hue. Indexed by the components in source order. */
struct channel_spec {
	double pct_base[3];
	bool angle[3];
};

/**
 * Look up the channel units of a CSS Color 4 colour function by name.
 *
 * \param name  Function name, without the '('
 * \param sp    Pointer to location to receive the colour space
 * \param spec  Pointer to location to receive the channel units
 * \return true if the name is a known colour function
 */
static bool colour_function_spec(lwc_string *name, enum colour_space *sp,
		struct channel_spec *spec)
{
	/* Percentage references per CSS Color 4 sec. 5-8. Lab's a/b are +-125,
	 * OKLab's +-0.4, and chroma is 150 and 0.4 respectively. A hue takes
	 * no percentage at all, which `0` here denotes. */
	if (rel_keyword(name, "hwb")) {
		*sp = SP_HWB;
		spec->pct_base[0] = 0.0;
		spec->pct_base[1] = 100.0;
		spec->pct_base[2] = 100.0;
		spec->angle[0] = true;
		spec->angle[1] = spec->angle[2] = false;
		return true;
	}
	if (rel_keyword(name, "lab")) {
		*sp = SP_LAB;
		spec->pct_base[0] = 100.0;
		spec->pct_base[1] = 125.0;
		spec->pct_base[2] = 125.0;
		spec->angle[0] = spec->angle[1] = spec->angle[2] = false;
		return true;
	}
	if (rel_keyword(name, "lch")) {
		*sp = SP_LCH;
		spec->pct_base[0] = 100.0;
		spec->pct_base[1] = 150.0;
		spec->pct_base[2] = 0.0;
		spec->angle[0] = spec->angle[1] = false;
		spec->angle[2] = true;
		return true;
	}
	if (rel_keyword(name, "oklab")) {
		*sp = SP_OKLAB;
		spec->pct_base[0] = 1.0;
		spec->pct_base[1] = 0.4;
		spec->pct_base[2] = 0.4;
		spec->angle[0] = spec->angle[1] = spec->angle[2] = false;
		return true;
	}
	if (rel_keyword(name, "oklch")) {
		*sp = SP_OKLCH;
		spec->pct_base[0] = 1.0;
		spec->pct_base[1] = 0.4;
		spec->pct_base[2] = 0.0;
		spec->angle[0] = spec->angle[1] = false;
		spec->angle[2] = true;
		return true;
	}

	return false;
}

/**
 * Map a colour space keyword, as written in `color()` or `color-mix(in ...)`.
 *
 * \param name  Keyword to map
 * \param sp    Pointer to location to receive the space
 * \return true if the keyword names a space this parser can convert
 */
static bool colour_space_keyword(lwc_string *name, enum colour_space *sp)
{
	if (rel_keyword(name, "srgb"))          { *sp = SP_SRGB; return true; }
	if (rel_keyword(name, "srgb-linear"))   { *sp = SP_SRGB_LINEAR; return true; }
	if (rel_keyword(name, "hsl"))           { *sp = SP_HSL; return true; }
	if (rel_keyword(name, "hwb"))           { *sp = SP_HWB; return true; }
	if (rel_keyword(name, "lab"))           { *sp = SP_LAB; return true; }
	if (rel_keyword(name, "lch"))           { *sp = SP_LCH; return true; }
	if (rel_keyword(name, "oklab"))         { *sp = SP_OKLAB; return true; }
	if (rel_keyword(name, "oklch"))         { *sp = SP_OKLCH; return true; }
	if (rel_keyword(name, "xyz"))           { *sp = SP_XYZ_D65; return true; }
	if (rel_keyword(name, "xyz-d65"))       { *sp = SP_XYZ_D65; return true; }
	if (rel_keyword(name, "xyz-d50"))       { *sp = SP_XYZ_D50; return true; }
	if (rel_keyword(name, "display-p3"))    { *sp = SP_DISPLAY_P3; return true; }
	if (rel_keyword(name, "rec2020"))       { *sp = SP_REC2020; return true; }

	/* a98-rgb and prophoto-rgb have their own transfer functions and no
	 * measurable use on the web; rejecting them is honest. */
	return false;
}

/**
 * Parse the trailing `[ / <alpha> ]` and ')' of a modern colour function.
 *
 * \param vector  Vector of tokens to process
 * \param ctx     Pointer to vector iteration context
 * \param alpha   Pointer to alpha, 0..1; updated only if an alpha is present
 * \param none    Pointer to location to receive whether the alpha was written
 *                `none`, or NULL if the caller does not care
 * \return CSS_OK      on success,
 *         CSS_INVALID if the tokens are not a well-formed tail
 */
static css_error modern_alpha_tail(const parserutils_vector *vector,
		int32_t *ctx, double *alpha, bool *none)
{
	const css_token *token;

	consumeWhitespace(vector, ctx);
	token = parserutils_vector_iterate(vector, ctx);

	if (tokenIsChar(token, '/')) {
		if (modern_component(vector, ctx, 1.0, false, alpha,
				none) != CSS_OK)
			return CSS_INVALID;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_iterate(vector, ctx);
	}

	if (!tokenIsChar(token, ')'))
		return CSS_INVALID;

	return CSS_OK;
}

/* --- CSS Color 4/5: missing components and the relative form -------------- */

/**
 * A parsed colour as its author wrote it.
 *
 * Colour 4 gives a channel written `none` a status of its own: the channel is
 * MISSING, not zero. Painted, the distinction never shows -- a missing channel
 * acts as zero -- but color-mix() carries the OTHER colour's value into it
 * instead of interpolating against a zero, and that is the whole basis of the
 * idiom browserscore.dev builds its badge tints from:
 *
 *     color-mix(in hsl, hsl(from var(--accent) h none none) 100%,
 *               color-mix(in hsl, hsl(from var(--accent) none s none) 60%, BG))
 *
 * -- hue from the accent, saturation part of the way towards it, lightness
 * from the background. Read as zeroes, the first colour is plain black and
 * every mix containing it is black too, which is exactly what the badges came
 * out as.
 *
 * So a colour carries, alongside the AARRGGBB that is all a stylesheet can
 * store, its components in the space they were written in and a mask saying
 * which of them were `none`. Only color-mix() and the relative form look at
 * it; everything else takes the AARRGGBB and never knows this exists.
 */
struct colour_rich {
	bool valid;		/* the fields below describe a colour */
	enum colour_space sp;	/* space \a comp is expressed in */
	double comp[3];		/* a missing channel holds its used value, 0 */
	double alpha;
	uint8_t missing;	/* bit i: comp[i] was written `none`;
				 * CR_ALPHA_MISSING: the alpha was */
};

#define CR_ALPHA_MISSING (1u << 3)

/** Describe a stored AARRGGBB as a rich colour with nothing missing. */
static void colour_rich_srgb(struct colour_rich *r, uint32_t rgba)
{
	if (r == NULL)
		return;

	r->valid = true;
	r->sp = SP_SRGB;
	r->comp[0] = (double) ((rgba >> 16) & 0xff) / 255.0;
	r->comp[1] = (double) ((rgba >> 8) & 0xff) / 255.0;
	r->comp[2] = (double) (rgba & 0xff) / 255.0;
	r->alpha = (double) ((rgba >> 24) & 0xff) / 255.0;
	r->missing = 0;
}

/** Fill in a rich colour from components already in a space. */
static void colour_rich_set(struct colour_rich *r, enum colour_space sp,
		const double comp[3], double alpha, uint8_t missing)
{
	int i;

	if (r == NULL)
		return;

	r->valid = true;
	r->sp = sp;
	for (i = 0; i < 3; i++)
		r->comp[i] = (missing & (1u << i)) ? 0.0 : comp[i];
	r->alpha = (missing & CR_ALPHA_MISSING) ? 0.0 : alpha;
	r->missing = missing;
}

/**
 * Express a parsed colour in a given interpolation space.
 *
 * A missing component only survives when the colour is already in the space
 * being asked for. Colour 4 does carry one between "analogous" channels (a
 * hue stays a hue across hsl and oklch), but every use of the idiom on the
 * web writes the mix in the space it built the colour in, and dropping the
 * flag on a conversion is the conservative half of the choice: the channel
 * then interpolates from its own value rather than from the other colour's.
 *
 * \param in        Rich colour, or NULL/invalid to use \a fallback
 * \param fallback  Stored AARRGGBB to fall back to
 * \param sp        Space to express the colour in
 * \param comp      Receives the three components
 * \param alpha     Receives the alpha, 0..1
 * \param missing   Receives the missing-component mask
 */
static void colour_rich_in_space(const struct colour_rich *in,
		uint32_t fallback, enum colour_space sp,
		double comp[3], double *alpha, uint8_t *missing)
{
	double rgb[3];

	if (in != NULL && in->valid && in->sp == sp) {
		comp[0] = in->comp[0];
		comp[1] = in->comp[1];
		comp[2] = in->comp[2];
		*alpha = in->alpha;
		*missing = in->missing;
		return;
	}

	if (in != NULL && in->valid) {
		space_to_srgb(in->comp, in->sp, rgb);
		*alpha = in->alpha;
	} else {
		rgb[0] = (double) ((fallback >> 16) & 0xff) / 255.0;
		rgb[1] = (double) ((fallback >> 8) & 0xff) / 255.0;
		rgb[2] = (double) (fallback & 0xff) / 255.0;
		*alpha = (double) ((fallback >> 24) & 0xff) / 255.0;
	}

	srgb_to_space(rgb, sp, comp);
	*missing = 0;
}

/**
 * The channel keywords of a colour space, in component order.
 *
 * These are the names the relative form binds to the base colour's channels.
 * A polar space shares its spelling with the rectangular one it is derived
 * from (`lch` is l/c/h against `lab`'s l/a/b), and every rgb-like space
 * `color()` accepts uses r/g/b, so a handful of tables covers them all.
 *
 * \param sp  Colour space
 * \return the three keywords, in component order
 */
static const char * const *space_channel_names(enum colour_space sp)
{
	static const char * const rgb[3] = { "r", "g", "b" };
	static const char * const hsl[3] = { "h", "s", "l" };
	static const char * const hwb[3] = { "h", "w", "b" };
	static const char * const lab[3] = { "l", "a", "b" };
	static const char * const lch[3] = { "l", "c", "h" };
	static const char * const xyz[3] = { "x", "y", "z" };

	switch (sp) {
	case SP_HSL:		return hsl;
	case SP_HWB:		return hwb;
	case SP_LAB:
	case SP_OKLAB:		return lab;
	case SP_LCH:
	case SP_OKLCH:		return lch;
	case SP_XYZ_D65:
	case SP_XYZ_D50:	return xyz;
	default:		break;
	}

	return rgb;
}

/**
 * How one colour function spells its channels.
 *
 * \a scale turns the function's own units into the units this parser's
 * colour spaces use. It is 1 everywhere but `rgb()`, which writes its
 * channels 0..255 while SP_SRGB carries them 0..1.
 */
struct rel_spec {
	const char * const *names;	/* three channel keywords */
	double pct_base[3];		/* what 100% means, 0 = no percentage */
	bool angle[3];			/* channel is a hue, so takes <angle> */
	double scale[3];		/* function unit -> space unit */
};

/**
 * Fill a rel_spec for a space whose channels are 0..1, as `color()` writes
 * them.
 *
 * \param rs  Spec to fill
 * \param sp  Colour space
 */
static void rel_spec_unit(struct rel_spec *rs, enum colour_space sp)
{
	int i;

	rs->names = space_channel_names(sp);
	for (i = 0; i < 3; i++) {
		rs->pct_base[i] = 1.0;
		rs->angle[i] = false;
		rs->scale[i] = 1.0;
	}
}

/**
 * Fill a rel_spec from the channel units of a `hwb()`/`lab()`/... function.
 *
 * \param rs    Spec to fill
 * \param sp    Colour space of the function
 * \param spec  Channel units of the function
 */
static void rel_spec_from_channels(struct rel_spec *rs, enum colour_space sp,
		const struct channel_spec *spec)
{
	int i;

	rs->names = space_channel_names(sp);
	for (i = 0; i < 3; i++) {
		rs->pct_base[i] = spec->pct_base[i];
		rs->angle[i] = spec->angle[i];
		rs->scale[i] = 1.0;
	}
}

/** What a channel keyword stands for while a relative colour is parsed. */
struct rel_env {
	const char * const *names;	/* the three channel keywords */
	double vals[4];			/* base channel values, then alpha */
	double pct_base;		/* for the component being parsed */
	bool angle;			/* ...and whether it takes an angle */
};

static css_error rel_expr(const parserutils_vector *vector, int32_t *ctx,
		const struct rel_env *env, double *value);

/**
 * Parse one factor of a relative colour's arithmetic: a literal, a channel
 * keyword, or a parenthesised sub-expression.
 *
 * \param vector  Vector of tokens to process
 * \param ctx     Pointer to vector iteration context
 * \param env     Channel bindings and the units of this component
 * \param value   Pointer to location to receive the value
 * \return CSS_OK      on success,
 *         CSS_INVALID if the next tokens are not a factor
 */
static css_error rel_factor(const parserutils_vector *vector, int32_t *ctx,
		const struct rel_env *env, double *value)
{
	const css_token *token;
	size_t consumed = 0;
	css_error error;
	int i;

	consumeWhitespace(vector, ctx);

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	if (tokenIsChar(token, '-') || tokenIsChar(token, '+')) {
		bool negate = tokenIsChar(token, '-');

		parserutils_vector_iterate(vector, ctx);

		error = rel_factor(vector, ctx, env, value);
		if (error != CSS_OK)
			return error;

		if (negate)
			*value = -*value;

		return CSS_OK;
	}

	if (token->type == CSS_TOKEN_FUNCTION &&
			rel_keyword(token->idata, "calc")) {
		parserutils_vector_iterate(vector, ctx);

		error = rel_expr(vector, ctx, env, value);
		if (error != CSS_OK)
			return error;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_iterate(vector, ctx);
		if (!tokenIsChar(token, ')'))
			return CSS_INVALID;

		return CSS_OK;
	}

	if (tokenIsChar(token, '(')) {
		parserutils_vector_iterate(vector, ctx);

		error = rel_expr(vector, ctx, env, value);
		if (error != CSS_OK)
			return error;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_iterate(vector, ctx);
		if (!tokenIsChar(token, ')'))
			return CSS_INVALID;

		return CSS_OK;
	}

	if (token->type == CSS_TOKEN_IDENT) {
		for (i = 0; i < 3; i++) {
			if (rel_keyword(token->idata, env->names[i])) {
				parserutils_vector_iterate(vector, ctx);
				*value = env->vals[i];
				return CSS_OK;
			}
		}

		if (rel_keyword(token->idata, "alpha")) {
			parserutils_vector_iterate(vector, ctx);
			*value = env->vals[3];
			return CSS_OK;
		}

		return CSS_INVALID;
	}

	if (token->type == CSS_TOKEN_DIMENSION) {
		double deg;

		if (env->angle == false)
			return CSS_INVALID;
		if (angle_degrees(token->idata, &deg) != CSS_OK)
			return CSS_INVALID;

		parserutils_vector_iterate(vector, ctx);
		*value = deg;
		return CSS_OK;
	}

	if (token->type != CSS_TOKEN_NUMBER &&
			token->type != CSS_TOKEN_PERCENTAGE)
		return CSS_INVALID;

	if (token->type == CSS_TOKEN_PERCENTAGE && env->pct_base == 0.0)
		return CSS_INVALID;

	if (token_double(token->idata, value, &consumed) == false)
		return CSS_INVALID;
	if (consumed != lwc_string_length(token->idata))
		return CSS_INVALID;

	parserutils_vector_iterate(vector, ctx);

	if (token->type == CSS_TOKEN_PERCENTAGE)
		*value = *value * env->pct_base / 100.0;

	return CSS_OK;
}

/**
 * Parse a product or quotient of factors.
 *
 * \param vector  Vector of tokens to process
 * \param ctx     Pointer to vector iteration context
 * \param env     Channel bindings and the units of this component
 * \param value   Pointer to location to receive the value
 * \return CSS_OK      on success,
 *         CSS_INVALID if the tokens are not a well-formed term
 */
static css_error rel_term(const parserutils_vector *vector, int32_t *ctx,
		const struct rel_env *env, double *value)
{
	css_error error = rel_factor(vector, ctx, env, value);

	if (error != CSS_OK)
		return error;

	for (;;) {
		const css_token *token;
		double rhs;
		bool divide;

		consumeWhitespace(vector, ctx);

		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL)
			return CSS_OK;
		if (!tokenIsChar(token, '*') && !tokenIsChar(token, '/'))
			return CSS_OK;

		divide = tokenIsChar(token, '/');
		parserutils_vector_iterate(vector, ctx);

		error = rel_factor(vector, ctx, env, &rhs);
		if (error != CSS_OK)
			return error;

		if (divide) {
			if (rhs == 0.0)
				return CSS_INVALID;
			*value = *value / rhs;
		} else {
			*value = *value * rhs;
		}
	}
}

/**
 * Parse a sum of terms.
 *
 * `+` and `-` are only operators when they stand alone: CSS requires
 * whitespace on both sides of them inside calc(), and without it the
 * tokeniser folds the sign into the number that follows.
 *
 * \param vector  Vector of tokens to process
 * \param ctx     Pointer to vector iteration context
 * \param env     Channel bindings and the units of this component
 * \param value   Pointer to location to receive the value
 * \return CSS_OK      on success,
 *         CSS_INVALID if the tokens are not a well-formed expression
 */
static css_error rel_expr(const parserutils_vector *vector, int32_t *ctx,
		const struct rel_env *env, double *value)
{
	css_error error = rel_term(vector, ctx, env, value);

	if (error != CSS_OK)
		return error;

	for (;;) {
		const css_token *token;
		double rhs;
		bool minus;

		consumeWhitespace(vector, ctx);

		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL)
			return CSS_OK;
		if (!tokenIsChar(token, '+') && !tokenIsChar(token, '-'))
			return CSS_OK;

		minus = tokenIsChar(token, '-');
		parserutils_vector_iterate(vector, ctx);

		error = rel_term(vector, ctx, env, &rhs);
		if (error != CSS_OK)
			return error;

		*value = minus ? *value - rhs : *value + rhs;
	}
}

/**
 * Parse one component of a relative colour function's component list.
 *
 * A component is `none`, a channel keyword, a literal, or a calc() over them.
 * The arithmetic is what the idiom `oklch(from var(--color) calc(l + 0.4) 0
 * 0)` is written in -- lighten this colour and drop its chroma -- which is
 * why this is not simply a keyword-or-literal read.
 *
 * It reads exactly ONE factor: outside calc(), `+ - * /` are not operators
 * here, and in particular the `/` that follows the last component introduces
 * the alpha. Letting the expression parser have it turned
 * `rgb(from C r g b / 50%)` into a blue channel divided by 127.5.
 *
 * \param vector  Vector of tokens to process
 * \param ctx     Pointer to vector iteration context
 * \param env     Channel bindings and the units of this component
 * \param value   Pointer to location to receive the value
 * \param none    Pointer to location to receive whether it was `none`
 * \return CSS_OK      on success,
 *         CSS_INVALID if the next tokens are not a component
 */
static css_error rel_component(const parserutils_vector *vector, int32_t *ctx,
		const struct rel_env *env, double *value, bool *none)
{
	const css_token *token;

	*none = false;

	consumeWhitespace(vector, ctx);

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	if (token->type == CSS_TOKEN_IDENT &&
			rel_keyword(token->idata, "none")) {
		parserutils_vector_iterate(vector, ctx);
		*none = true;
		*value = 0.0;
		return CSS_OK;
	}

	return rel_factor(vector, ctx, env, value);
}

/**
 * Parse the component list of a relative colour, from the first component to
 * the closing ')'.
 *
 * \param vector  Vector of tokens to process
 * \param ctx     Pointer to vector iteration context
 * \param sp      Space the function names
 * \param rspec   How that function spells its channels
 * \param bcomp   The base colour's components, in \a sp's units
 * \param balpha  The base colour's alpha
 * \param result  Pointer to location to receive result (AARRGGBB)
 * \param rich    Pointer to location to receive the rich form, or NULL
 * \return CSS_OK      on success,
 *         CSS_INVALID if the tokens do not form a valid component list
 */
static css_error relative_components(const parserutils_vector *vector,
		int32_t *ctx, enum colour_space sp,
		const struct rel_spec *rspec,
		const double bcomp[3], double balpha,
		uint32_t *result, struct colour_rich *rich)
{
	const css_token *token;
	struct rel_env env;
	double comp[3], rgb[3];
	double alpha = balpha;
	uint8_t missing = 0;
	css_error error;
	int i;

	env.names = rspec->names;
	for (i = 0; i < 3; i++)
		env.vals[i] = bcomp[i] / rspec->scale[i];
	env.vals[3] = balpha;
	env.pct_base = 1.0;
	env.angle = false;

	for (i = 0; i < 3; i++) {
		bool none = false;

		env.pct_base = rspec->pct_base[i];
		env.angle = rspec->angle[i];

		error = rel_component(vector, ctx, &env, &comp[i], &none);
		if (error != CSS_OK)
			return error;

		if (none)
			missing |= 1u << i;

		comp[i] *= rspec->scale[i];
	}

	consumeWhitespace(vector, ctx);
	token = parserutils_vector_peek(vector, *ctx);

	if (tokenIsChar(token, '/')) {
		bool none = false;

		parserutils_vector_iterate(vector, ctx);

		env.pct_base = 1.0;
		env.angle = false;

		error = rel_component(vector, ctx, &env, &alpha, &none);
		if (error != CSS_OK)
			return error;

		if (none)
			missing |= CR_ALPHA_MISSING;
	}

	consumeWhitespace(vector, ctx);
	token = parserutils_vector_iterate(vector, ctx);
	if (!tokenIsChar(token, ')'))
		return CSS_INVALID;

	if (alpha < 0.0)
		alpha = 0.0;
	else if (alpha > 1.0)
		alpha = 1.0;

	/* HSL is the one space whose conversion assumes its inputs are in
	 * range; the rest are unbounded by construction. */
	if (sp == SP_HSL) {
		for (i = 1; i < 3; i++) {
			if (comp[i] < 0.0)
				comp[i] = 0.0;
			else if (comp[i] > 100.0)
				comp[i] = 100.0;
		}
	}

	colour_rich_set(rich, sp, comp, alpha, missing);

	space_to_srgb(comp, sp, rgb);
	*result = srgb_to_result(rgb, alpha);

	return CSS_OK;
}

static css_error parse_colour_rich(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		uint16_t *value, uint32_t *result, struct colour_rich *rich);

/**
 * Parse the relative form of a colour function, from `from` to the ')'.
 *
 * CSS Color 5 lets a colour be written as a modification of another:
 *
 *     hsl(from <color> h s l / 40%)     oklch(from <color> calc(l + .4) c h)
 *
 * The base colour is decomposed into the named function's channels, each
 * keyword stands for the channel it names, and any component may be replaced
 * by a literal or by arithmetic over the keywords. The idiom is how every
 * design system now derives a tint from a single theme token: habr.com draws
 * each article label's border as `1px solid hsl(from var(--label-deluge) h s l
 * / 40%)`, and browserscore.dev lightens a bar's own colour into the progress
 * ring drawn on it with `oklch(from var(--color) calc(l + 0.4) 0 0)`. An
 * unparsable colour takes its whole declaration down, so the labels had no
 * border at all rather than an opaque one, and the ring no stroke.
 *
 * \param c       Parsing context
 * \param vector  Vector of tokens to process, positioned at `from`
 * \param ctx     Pointer to vector iteration context
 * \param sp      Space the function names
 * \param rspec   How that function spells its channels
 * \param result  Pointer to location to receive result (AARRGGBB)
 * \param rich    Pointer to location to receive the rich form, or NULL
 * \return CSS_OK      on success,
 *         CSS_INVALID if the tokens do not form a valid relative colour
 */
static css_error relative_colour(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		enum colour_space sp, const struct rel_spec *rspec,
		uint32_t *result, struct colour_rich *rich)
{
	struct colour_rich base_rich;
	double bcomp[3], balpha;
	uint8_t bmissing;
	uint32_t base;
	uint16_t bvalue;
	css_error error;

	/* Step over `from`. */
	parserutils_vector_iterate(vector, ctx);

	base_rich.valid = false;

	error = parse_colour_rich(c, vector, ctx, &bvalue, &base, &base_rich);
	if (error != CSS_OK)
		return error;

	/* `currentColor` as a base cannot be resolved until the element's
	 * colour is known, which is long after parsing. */
	if (bvalue != COLOR_SET && bvalue != COLOR_TRANSPARENT)
		return CSS_INVALID;

	colour_rich_in_space(&base_rich, base, sp, bcomp, &balpha, &bmissing);

	return relative_components(vector, ctx, sp, rspec, bcomp, balpha,
			result, rich);
}

/**
 * Parse `hwb()`, `lab()`, `lch()`, `oklab()` or `oklch()`.
 *
 * These share one grammar -- three whitespace-separated components and an
 * optional slash-introduced alpha -- and differ only in what the components
 * mean, which colour_function_spec() supplies. `oklch()` is the one that
 * matters most in practice: Tailwind 4 emits its entire default palette in it.
 *
 * \param c       Parsing context
 * \param vector  Vector of tokens to process, positioned after the '('
 * \param ctx     Pointer to vector iteration context
 * \param sp      Colour space of the function
 * \param spec    Channel units of the function
 * \param result  Pointer to location to receive result (AARRGGBB)
 * \param rich    Pointer to location to receive the rich form, or NULL
 * \return CSS_OK      on success,
 *         CSS_INVALID if the tokens are not a valid colour
 */
static css_error parse_space_function(css_language *c,
		const parserutils_vector *vector,
		int32_t *ctx, enum colour_space sp,
		const struct channel_spec *spec, uint32_t *result,
		struct colour_rich *rich)
{
	const css_token *token;
	double comp[3], rgb[3];
	double alpha = 1.0;
	uint8_t missing = 0;
	bool none = false;
	int i;

	/* `oklch(from <color> ...)` and friends: the relative form has a
	 * different grammar from here on. */
	consumeWhitespace(vector, ctx);
	token = parserutils_vector_peek(vector, *ctx);
	if (token != NULL && token->type == CSS_TOKEN_IDENT &&
			rel_keyword(token->idata, "from")) {
		struct rel_spec rspec;

		rel_spec_from_channels(&rspec, sp, spec);

		return relative_colour(c, vector, ctx, sp, &rspec,
				result, rich);
	}

	for (i = 0; i < 3; i++) {
		if (modern_component(vector, ctx, spec->pct_base[i],
				spec->angle[i], &comp[i], &none) != CSS_OK)
			return CSS_INVALID;
		if (none)
			missing |= 1u << i;
	}

	if (modern_alpha_tail(vector, ctx, &alpha, &none) != CSS_OK)
		return CSS_INVALID;
	if (none)
		missing |= CR_ALPHA_MISSING;

	colour_rich_set(rich, sp, comp, alpha, missing);

	space_to_srgb(comp, sp, rgb);
	*result = srgb_to_result(rgb, alpha);

	return CSS_OK;
}

/**
 * Parse `color(<space> c c c [ / <alpha> ])`.
 *
 * \param c       Parsing context
 * \param vector  Vector of tokens to process, positioned after the '('
 * \param ctx     Pointer to vector iteration context
 * \param result  Pointer to location to receive result (AARRGGBB)
 * \param rich    Pointer to location to receive the rich form, or NULL
 * \return CSS_OK      on success,
 *         CSS_INVALID if the tokens are not a valid colour
 */
static css_error parse_color_function(css_language *c,
		const parserutils_vector *vector,
		int32_t *ctx, uint32_t *result, struct colour_rich *rich)
{
	const css_token *token;
	enum colour_space sp;
	double comp[3], rgb[3];
	double alpha = 1.0;
	double pct_base;
	uint8_t missing = 0;
	bool relative = false;
	bool none = false;
	int i;

	consumeWhitespace(vector, ctx);

	/* `color(from <color> <space> ...)`: unlike every other function the
	 * base colour comes BEFORE the thing that names the space, so the
	 * base has to be read here rather than in relative_colour(). */
	token = parserutils_vector_peek(vector, *ctx);
	if (token != NULL && token->type == CSS_TOKEN_IDENT &&
			rel_keyword(token->idata, "from")) {
		relative = true;
		parserutils_vector_iterate(vector, ctx);
	}

	if (relative) {
		struct colour_rich base_rich;
		struct rel_spec rspec;
		double bcomp[3], balpha;
		uint8_t bmissing;
		uint32_t base;
		uint16_t bvalue;

		base_rich.valid = false;

		if (parse_colour_rich(c, vector, ctx, &bvalue, &base,
				&base_rich) != CSS_OK)
			return CSS_INVALID;
		if (bvalue != COLOR_SET && bvalue != COLOR_TRANSPARENT)
			return CSS_INVALID;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_iterate(vector, ctx);
		if (token == NULL || token->type != CSS_TOKEN_IDENT)
			return CSS_INVALID;
		if (colour_space_keyword(token->idata, &sp) == false)
			return CSS_INVALID;

		rel_spec_unit(&rspec, sp);
		colour_rich_in_space(&base_rich, base, sp, bcomp, &balpha,
				&bmissing);

		return relative_components(vector, ctx, sp, &rspec,
				bcomp, balpha, result, rich);
	}

	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL || token->type != CSS_TOKEN_IDENT)
		return CSS_INVALID;

	if (colour_space_keyword(token->idata, &sp) == false)
		return CSS_INVALID;

	/* Every space `color()` accepts takes 0..1 channels, except the XYZ
	 * ones -- where 100% is still 1, the D50/D65 Y of a white surface. */
	pct_base = 1.0;

	for (i = 0; i < 3; i++) {
		if (modern_component(vector, ctx, pct_base, false,
				&comp[i], &none) != CSS_OK)
			return CSS_INVALID;
		if (none)
			missing |= 1u << i;
	}

	if (modern_alpha_tail(vector, ctx, &alpha, &none) != CSS_OK)
		return CSS_INVALID;
	if (none)
		missing |= CR_ALPHA_MISSING;

	colour_rich_set(rich, sp, comp, alpha, missing);

	space_to_srgb(comp, sp, rgb);
	*result = srgb_to_result(rgb, alpha);

	return CSS_OK;
}

/**
 * Parse `color-mix(in <space>, <color> [<pct>], <color> [<pct>])`.
 *
 * The two colours are converted into the named space, interpolated with alpha
 * premultiplied (a hue channel taking the shorter arc), and converted back.
 * Percentages need not sum to 100: they are normalised, and if they sum to
 * less than 100 the shortfall comes off the result's alpha, per Color 5.
 *
 * The idiom this exists for is the one every component library now uses to
 * derive a state colour from a token -- `color-mix(in oklab, var(--accent) 85%,
 * black)` for a hover fill, and so on. Without it the whole declaration is
 * dropped, so the element loses its background rather than its tint.
 *
 * \param c       Parsing context
 * A component either colour wrote as `none` is MISSING rather than zero, and
 * takes the other colour's value for that channel before anything is
 * interpolated (Colour 5, "Interpolating with Missing Components"). That is
 * not a corner: it is how a design system pulls one channel out of a token
 * and leaves the rest alone -- `color-mix(in hsl, hsl(from var(--accent) h
 * none none) 100%, <bg>)` is "the background, at the accent's hue".
 *
 * \param c       Parsing context
 * \param vector  Vector of tokens to process, positioned after the '('
 * \param ctx     Pointer to vector iteration context
 * \param result  Pointer to location to receive result (AARRGGBB)
 * \param rich    Pointer to location to receive the rich form, or NULL
 * \return CSS_OK      on success,
 *         CSS_INVALID if the tokens are not a valid colour
 */
static css_error parse_color_mix(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		uint32_t *result, struct colour_rich *rich)
{
	const css_token *token;
	enum colour_space sp;
	struct colour_rich side[2];
	uint32_t flat[2];
	uint8_t missing[2], out_missing = 0;
	double alpha[2], pct[2];
	bool has_pct[2];
	double coord[2][3], mixed[3], out_rgb[3], out_alpha;
	double sum, w0, w1, mult;
	int i, j;

	consumeWhitespace(vector, ctx);

	/* `in <space>` */
	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL || token->type != CSS_TOKEN_IDENT ||
			rel_keyword(token->idata, "in") == false)
		return CSS_INVALID;

	consumeWhitespace(vector, ctx);
	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL || token->type != CSS_TOKEN_IDENT)
		return CSS_INVALID;
	if (colour_space_keyword(token->idata, &sp) == false)
		return CSS_INVALID;
	if (sp == SP_DISPLAY_P3 || sp == SP_REC2020)
		return CSS_INVALID;

	/* An optional hue interpolation method follows for polar spaces.
	 * Only `shorter hue` is implemented, which is also the default, so
	 * any other spelling fails the function rather than mixing wrongly. */
	consumeWhitespace(vector, ctx);
	token = parserutils_vector_peek(vector, *ctx);
	if (token != NULL && token->type == CSS_TOKEN_IDENT &&
			rel_keyword(token->idata, "shorter")) {
		parserutils_vector_iterate(vector, ctx);
		consumeWhitespace(vector, ctx);
		token = parserutils_vector_iterate(vector, ctx);
		if (token == NULL || token->type != CSS_TOKEN_IDENT ||
				rel_keyword(token->idata, "hue") == false)
			return CSS_INVALID;
	}

	consumeWhitespace(vector, ctx);
	token = parserutils_vector_iterate(vector, ctx);
	if (!tokenIsChar(token, ','))
		return CSS_INVALID;

	for (i = 0; i < 2; i++) {
		uint16_t value;
		uint32_t col;
		double p;

		has_pct[i] = false;
		pct[i] = 50.0;

		consumeWhitespace(vector, ctx);

		/* Color 5 allows the percentage on either side of the colour;
		 * only the trailing form appears in practice, but a leading
		 * one costs one peek. */
		token = parserutils_vector_peek(vector, *ctx);
		if (token != NULL && token->type == CSS_TOKEN_PERCENTAGE) {
			if (modern_component(vector, ctx, 100.0, false,
					&p, NULL) != CSS_OK)
				return CSS_INVALID;
			pct[i] = p;
			has_pct[i] = true;
		}

		side[i].valid = false;

		if (parse_colour_rich(c, vector, ctx, &value, &col,
				&side[i]) != CSS_OK)
			return CSS_INVALID;
		if (value != COLOR_SET && value != COLOR_TRANSPARENT)
			return CSS_INVALID;

		if (has_pct[i] == false) {
			consumeWhitespace(vector, ctx);
			token = parserutils_vector_peek(vector, *ctx);
			if (token != NULL &&
					token->type == CSS_TOKEN_PERCENTAGE) {
				if (modern_component(vector, ctx, 100.0, false,
						&p, NULL) != CSS_OK)
					return CSS_INVALID;
				pct[i] = p;
				has_pct[i] = true;
			}
		}

		flat[i] = col;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_iterate(vector, ctx);

		if (i == 0) {
			if (!tokenIsChar(token, ','))
				return CSS_INVALID;
		} else if (!tokenIsChar(token, ')')) {
			return CSS_INVALID;
		}
	}

	/* One percentage given means the other is its complement. */
	if (has_pct[0] && has_pct[1] == false)
		pct[1] = 100.0 - pct[0];
	else if (has_pct[1] && has_pct[0] == false)
		pct[0] = 100.0 - pct[1];

	if (pct[0] < 0.0 || pct[1] < 0.0)
		return CSS_INVALID;

	sum = pct[0] + pct[1];
	if (sum <= 0.0)
		return CSS_INVALID;

	w0 = pct[0] / sum;
	w1 = pct[1] / sum;
	mult = (sum < 100.0) ? sum / 100.0 : 1.0;

	for (i = 0; i < 2; i++) {
		colour_rich_in_space(&side[i], flat[i], sp, coord[i],
				&alpha[i], &missing[i]);
	}

	/* Carry a missing component across before anything is interpolated:
	 * a channel neither colour states stays missing in the result. */
	for (j = 0; j < 3; j++) {
		bool m0 = (missing[0] & (1u << j)) != 0;
		bool m1 = (missing[1] & (1u << j)) != 0;

		if (m0 && m1)
			out_missing |= 1u << j;
		else if (m0)
			coord[0][j] = coord[1][j];
		else if (m1)
			coord[1][j] = coord[0][j];
	}

	{
		bool a0 = (missing[0] & CR_ALPHA_MISSING) != 0;
		bool a1 = (missing[1] & CR_ALPHA_MISSING) != 0;

		if (a0 && a1)
			out_missing |= CR_ALPHA_MISSING;
		else if (a0)
			alpha[0] = alpha[1];
		else if (a1)
			alpha[1] = alpha[0];
	}

	if (space_is_polar(sp)) {
		/* Shorter arc: move the second hue to within half a turn of
		 * the first before interpolating. */
		double d = coord[1][sp == SP_LCH || sp == SP_OKLCH ? 2 : 0] -
				coord[0][sp == SP_LCH || sp == SP_OKLCH ? 2 : 0];
		int h = (sp == SP_LCH || sp == SP_OKLCH) ? 2 : 0;

		if (d > 180.0)
			coord[1][h] -= 360.0;
		else if (d < -180.0)
			coord[1][h] += 360.0;
	}

	out_alpha = alpha[0] * w0 + alpha[1] * w1;

	for (j = 0; j < 3; j++) {
		bool hue = space_is_polar(sp) &&
				j == ((sp == SP_LCH || sp == SP_OKLCH) ? 2 : 0);

		if (hue || out_alpha == 0.0) {
			/* A hue is an angle, so premultiplying is meaningless;
			 * and with no alpha left there is nothing to divide
			 * back out. */
			mixed[j] = coord[0][j] * w0 + coord[1][j] * w1;
		} else {
			mixed[j] = (coord[0][j] * alpha[0] * w0 +
					coord[1][j] * alpha[1] * w1) /
					out_alpha;
		}
	}

	colour_rich_set(rich, sp, mixed, out_alpha * mult, out_missing);

	space_to_srgb(mixed, sp, out_rgb);
	*result = srgb_to_result(out_rgb, out_alpha * mult);

	return CSS_OK;
}

/**
 * Separator form of a colour function's component list.
 */
enum colour_sep {
	COLOUR_SEP_UNKNOWN,	/* nothing separating anything yet */
	COLOUR_SEP_COMMA,	/* legacy: rgb(R, G, B[, A]) */
	COLOUR_SEP_SLASH	/* modern: rgb(R G B[ / A]) */
};

/**
 * Parse one component of a colour function's component list.
 *
 * A component is a <number>, a <percentage>, or the CSS Color 4 `none`
 * keyword. `none` means "no value for this channel"; for the sRGB and HSL
 * functions the channel is missing rather than transparent, and Color 4 says
 * a missing component becomes zero whenever the colour is used as a plain
 * sRGB colour -- which is the only thing this parser produces -- so it is
 * read as zero here. Its IDENT token type is reported back so the caller can
 * reject it in the legacy comma form, which has no `none` in its grammar.
 *
 * \param c       Parsing context
 * \param vector  Vector of tokens to process
 * \param ctx     Pointer to vector iteration context
 * \param value   Pointer to location to receive the numeric value
 * \param type    Pointer to location to receive the component's token type
 * \return CSS_OK      on success,
 *         CSS_INVALID if the next token is not a component
 */
static css_error colour_component(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_fixed *value, css_token_type *type)
{
	const css_token *token;
	size_t consumed = 0;
	bool match;

	consumeWhitespace(vector, ctx);

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	if (token->type == CSS_TOKEN_IDENT) {
		if (lwc_string_caseless_isequal(token->idata,
				c->strings[NONE], &match) != lwc_error_ok ||
				match == false)
			return CSS_INVALID;
		parserutils_vector_iterate(vector, ctx);
		*value = 0;
		*type = CSS_TOKEN_IDENT;
		return CSS_OK;
	}

	if (token->type == CSS_TOKEN_DIMENSION) {
		/* An <angle>, which is only meaningful for a hue -- so it is
		 * read here and rejected by the caller everywhere else.
		 * `hsl(210deg 50% 40%)` is as common as the unitless spelling
		 * and used to fail outright. */
		double deg;

		if (angle_degrees(token->idata, &deg) != CSS_OK)
			return CSS_INVALID;

		parserutils_vector_iterate(vector, ctx);
		*value = FLTTOFIX(deg);
		*type = CSS_TOKEN_DIMENSION;
		return CSS_OK;
	}

	if (token->type != CSS_TOKEN_NUMBER &&
			token->type != CSS_TOKEN_PERCENTAGE)
		return CSS_INVALID;

	*value = css__number_from_lwc_string(token->idata, false, &consumed);
	if (consumed != lwc_string_length(token->idata))
		return CSS_INVALID;

	parserutils_vector_iterate(vector, ctx);
	*type = token->type;
	return CSS_OK;
}

/**
 * Parse the component list of a colour function, up to and including its ')'.
 *
 * `rgb()`/`rgba()` and `hsl()`/`hsla()` all take three components followed by
 * an optional alpha and differ only in how those three are interpreted, so the
 * separator grammar is parsed once, here. CSS Color 4 gives it two forms:
 *
 *     legacy:  rgb(R, G, B)  rgb(R, G, B, A)   comma between components,
 *                                              alpha introduced by a comma
 *     modern:  rgb(R G B)    rgb(R G B / A)    whitespace between components,
 *                                              alpha introduced by a slash
 *
 * The forms must not be mixed, so the separator following the first component
 * fixes the form for the whole function. Alpha is optional in both forms and
 * for either spelling of the name: Color 4 makes `rgba` a pure alias of `rgb`
 * (and `hsla` of `hsl`), so `rgb(0 0 0 / 50%)` and `rgba(0, 0, 0)` are both
 * well-formed. <alpha-value> is a <number> in 0..1 or a <percentage>.
 *
 * The modern form is what a Tailwind-style theme resolves to: a channel triple
 * lives in a custom property (`--color-primary-500: 216 56 59`) and is spliced
 * into `rgb(var(--color-primary-500))`, with the optional alpha appended by
 * utility classes.
 *
 * \param c       Parsing context
 * \param vector  Vector of tokens to process
 * \param ctx     Pointer to vector iteration context
 * \param comp    Array of 3 to receive the components
 * \param type    Array of 3 to receive each component's token type
 * \param alpha   Pointer to location to receive alpha, 0..255 (255 if absent)
 * \param sep     Pointer to location to receive the separator form used
 * \return CSS_OK      on success,
 *         CSS_INVALID if the tokens do not form a valid component list
 */
static css_error colour_components(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_fixed comp[3], css_token_type type[3],
		int32_t *alpha, enum colour_sep *sep)
{
	const css_token *token;
	css_error error;
	int i;

	*sep = COLOUR_SEP_UNKNOWN;
	*alpha = 255;

	for (i = 0; i < 3; i++) {
		error = colour_component(c, vector, ctx, &comp[i], &type[i]);
		if (error != CSS_OK)
			return error;

		consumeWhitespace(vector, ctx);

		if (i == 2)
			break;	/* what follows is ')' or the alpha separator */

		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL)
			return CSS_INVALID;

		/* The first separator picks the form and the rest must match
		 * it. In the modern form the separator IS the whitespace just
		 * consumed, so there is nothing to step over. */
		if (tokenIsChar(token, ',')) {
			if (*sep == COLOUR_SEP_SLASH)
				return CSS_INVALID;
			*sep = COLOUR_SEP_COMMA;
			parserutils_vector_iterate(vector, ctx);
		} else {
			if (*sep == COLOUR_SEP_COMMA)
				return CSS_INVALID;
			*sep = COLOUR_SEP_SLASH;
		}
	}

	/* `none` exists only in the modern grammar. */
	if (*sep == COLOUR_SEP_COMMA) {
		for (i = 0; i < 3; i++) {
			if (type[i] == CSS_TOKEN_IDENT)
				return CSS_INVALID;
		}
	}

	token = parserutils_vector_iterate(vector, ctx);

	if (tokenIsChar(token, ',') || tokenIsChar(token, '/')) {
		css_fixed a;
		css_token_type atype;

		/* A comma cannot introduce alpha in the modern form, nor a
		 * slash in the legacy one. A lone component triple leaves
		 * `sep` UNKNOWN only if it had no separators at all, which
		 * cannot happen: three components need two. */
		if (tokenIsChar(token, ',') != (*sep == COLOUR_SEP_COMMA))
			return CSS_INVALID;

		error = colour_component(c, vector, ctx, &a, &atype);
		if (error != CSS_OK)
			return error;
		if (atype == CSS_TOKEN_IDENT && *sep == COLOUR_SEP_COMMA)
			return CSS_INVALID;
		if (atype == CSS_TOKEN_DIMENSION)
			return CSS_INVALID;

		/* <number> is 0..1, <percentage> is 0..100. */
		if (atype == CSS_TOKEN_PERCENTAGE)
			a = FDIV(a, F_100);

		*alpha = FIXTOINT(FMUL(a, F_255));
		if (*alpha > 255)
			*alpha = 255;
		else if (*alpha < 0)
			*alpha = 0;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_iterate(vector, ctx);
	}

	if (!tokenIsChar(token, ')'))
		return CSS_INVALID;

	return CSS_OK;
}

/**
 * Parse a colour specifier, reporting the colour as its author wrote it.
 *
 * This is css__parse_colour_specifier() with one extra output: the components
 * in the space they were written in, plus which of them were `none`. Only
 * color-mix() and the relative form need that -- see struct colour_rich --
 * and everything else in the library goes through the wrapper below.
 *
 * \param c       Parsing context
 * \param vector  Vector of tokens to process
 * \param ctx     Pointer to vector iteration context
 * \param value   Pointer to location to receive value
 * \param result  Pointer to location to receive result (AARRGGBB)
 * \param rich    Pointer to location to receive the rich form, or NULL
 * \return CSS_OK      on success,
 *         CSS_INVALID if the input is invalid
 *
 * Post condition: \a *ctx is updated with the next token to process
 *                 If the input is invalid, then \a *ctx remains unchanged.
 */
static css_error parse_colour_rich(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		uint16_t *value, uint32_t *result, struct colour_rich *rich)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	bool match;
	css_error error;

	if (rich != NULL)
		rich->valid = false;

	consumeWhitespace(vector, ctx);

	/* IDENT(<colour name>) |
	 * HASH(rgb | rrggbb) |
	 * FUNCTION(rgb) [ [ NUMBER | PERCENTAGE ] ',' ] {3} ')'
	 * FUNCTION(rgba) [ [ NUMBER | PERCENTAGE ] ',' ] {4} ')'
	 * FUNCTION(hsl) ANGLE ',' PERCENTAGE ',' PERCENTAGE  ')'
	 * FUNCTION(hsla) ANGLE ',' PERCENTAGE ',' PERCENTAGE ',' NUMBER ')'
	 *
	 * For quirks, NUMBER | DIMENSION | IDENT, too
	 * I.E. "123456" -> NUMBER, "1234f0" -> DIMENSION, "f00000" -> IDENT
	 */
	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL || (token->type != CSS_TOKEN_IDENT &&
			token->type != CSS_TOKEN_HASH &&
			token->type != CSS_TOKEN_FUNCTION)) {
		if (c->sheet->quirks_allowed == false ||
				token == NULL ||
				(token->type != CSS_TOKEN_NUMBER &&
				token->type != CSS_TOKEN_DIMENSION))
			goto invalid;
	}

	if (token->type == CSS_TOKEN_IDENT) {
		if ((lwc_string_caseless_isequal(
				token->idata, c->strings[TRANSPARENT],
				&match) == lwc_error_ok && match)) {
			*value = COLOR_TRANSPARENT;
			*result = 0; /* black transparent */
			return CSS_OK;
		} else if ((lwc_string_caseless_isequal(
				token->idata, c->strings[CURRENTCOLOR],
				&match) == lwc_error_ok && match)) {
			*value = COLOR_CURRENT_COLOR;
			*result = 0;
			return CSS_OK;
		}

		error = css__parse_named_colour(c, token->idata, result);
		if (error != CSS_OK && c->sheet->quirks_allowed) {
			error = css__parse_hash_colour(token->idata, result);
			if (error == CSS_OK)
				c->sheet->quirks_used = true;
		}

		if (error != CSS_OK)
			goto invalid;
	} else if (token->type == CSS_TOKEN_HASH) {
		error = css__parse_hash_colour(token->idata, result);
		if (error != CSS_OK)
			goto invalid;
	} else if (c->sheet->quirks_allowed &&
			token->type == CSS_TOKEN_NUMBER) {
		error = css__parse_hash_colour(token->idata, result);
		if (error == CSS_OK)
			c->sheet->quirks_used = true;
		else
			goto invalid;
	} else if (c->sheet->quirks_allowed &&
			token->type == CSS_TOKEN_DIMENSION) {
		error = css__parse_hash_colour(token->idata, result);
		if (error == CSS_OK)
			c->sheet->quirks_used = true;
		else
			goto invalid;
	} else if (token->type == CSS_TOKEN_FUNCTION) {
		uint8_t r = 0, g = 0, b = 0, a = 0xff;
		css_fixed comp[3];
		css_token_type ctype[3];
		enum colour_sep sep;
		int32_t alpha;
		uint8_t missing = 0;
		bool is_rgb = false, is_hsl = false;
		int i;

		/* `rgba` is an alias of `rgb` and `hsla` of `hsl`: Color 4
		 * folded the separate alpha-bearing functions into the base
		 * ones, so the name only selects the colour space, and the
		 * component list (parsed below) decides whether an alpha
		 * channel is present. */
		if ((lwc_string_caseless_isequal(token->idata,
				c->strings[RGB], &match) == lwc_error_ok &&
				match) ||
		    (lwc_string_caseless_isequal(token->idata,
				c->strings[RGBA], &match) == lwc_error_ok &&
				match)) {
			is_rgb = true;
		} else if ((lwc_string_caseless_isequal(token->idata,
				c->strings[HSL], &match) == lwc_error_ok &&
				match) ||
			   (lwc_string_caseless_isequal(token->idata,
				c->strings[HSLA], &match) == lwc_error_ok &&
				match)) {
			is_hsl = true;
		}

		if (is_rgb == false && is_hsl == false) {
			enum colour_space sp;
			struct channel_spec spec;

			/* The CSS Color 4 spaces. Each is converted to sRGB
			 * here and now: a stylesheet has nowhere to keep a
			 * wide-gamut colour, and nothing downstream -- neither
			 * layout nor the framebuffer -- could use one. */
			if (colour_function_spec(token->idata, &sp, &spec)) {
				if (parse_space_function(c, vector, ctx, sp,
						&spec, result, rich) != CSS_OK)
					goto invalid;

				*value = COLOR_SET;
				return CSS_OK;
			}

			if (rel_keyword(token->idata, "color")) {
				if (parse_color_function(c, vector, ctx,
						result, rich) != CSS_OK)
					goto invalid;

				*value = COLOR_SET;
				return CSS_OK;
			}

			if (rel_keyword(token->idata, "color-mix")) {
				if (parse_color_mix(c, vector, ctx,
						result, rich) != CSS_OK)
					goto invalid;

				*value = COLOR_SET;
				return CSS_OK;
			}

			goto invalid;
		}

		/* `rgb(from ...)` / `hsl(from ...)`: the relative form has a
		 * different grammar from here on. */
		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token != NULL && token->type == CSS_TOKEN_IDENT &&
				rel_keyword(token->idata, "from")) {
			/* `rgb()` writes its channels 0..255 where SP_SRGB
			 * carries them 0..1; `hsl()` and SP_HSL agree. */
			static const double rgb_scale = 1.0 / 255.0;
			enum colour_space rsp = is_hsl ? SP_HSL : SP_SRGB;
			struct rel_spec rspec;
			int k;

			rspec.names = space_channel_names(rsp);
			for (k = 0; k < 3; k++) {
				rspec.pct_base[k] = is_hsl ?
					(k == 0 ? 0.0 : 100.0) : 255.0;
				rspec.angle[k] = is_hsl && k == 0;
				rspec.scale[k] = is_hsl ? 1.0 : rgb_scale;
			}

			if (relative_colour(c, vector, ctx, rsp, &rspec,
					result, rich) != CSS_OK)
				goto invalid;

			*value = COLOR_SET;
			return CSS_OK;
		}

		if (colour_components(c, vector, ctx,
				comp, ctype, &alpha, &sep) != CSS_OK)
			goto invalid;

		a = alpha;

		/* `none` arrives as an IDENT: colour_component() reads it as
		 * zero and reports the token type so this can tell a stated
		 * zero from a missing channel. */
		for (i = 0; i < 3; i++) {
			if (ctype[i] == CSS_TOKEN_IDENT)
				missing |= 1u << i;
		}

		if (is_rgb) {
			uint8_t *channel[3] = { &r, &g, &b };

			/* The legacy form takes either three <number>s or
			 * three <percentage>s, not a mix. The modern form
			 * places no such restriction, and adds `none`. */
			for (i = 0; i < 3; i++) {
				int32_t v;

				/* No sRGB channel is an angle. */
				if (ctype[i] == CSS_TOKEN_DIMENSION)
					goto invalid;

				if (sep == COLOUR_SEP_COMMA &&
						ctype[i] != ctype[0])
					goto invalid;

				if (ctype[i] == CSS_TOKEN_PERCENTAGE) {
					v = FIXTOINT(FDIV(
						FMUL(comp[i], F_255), F_100));
				} else {
					v = FIXTOINT(comp[i]);
				}

				if (v > 255)
					v = 255;
				else if (v < 0)
					v = 0;

				*channel[i] = v;
			}
		} else {
			css_fixed hue = comp[0], sat = comp[1], lit = comp[2];

			/* Hue is an angle: a bare <number> in degrees, or a
			 * dimension in any angle unit. A <percentage> is not
			 * an angle and never valid. */
			if (ctype[0] == CSS_TOKEN_PERCENTAGE)
				goto invalid;

			/* Saturation and lightness are percentages. The modern
			 * form also accepts a bare <number>, which means the
			 * same value as that percentage. The legacy form does
			 * not. Neither is ever an angle. */
			if (ctype[1] == CSS_TOKEN_DIMENSION ||
					ctype[2] == CSS_TOKEN_DIMENSION)
				goto invalid;

			if (sep == COLOUR_SEP_COMMA &&
					(ctype[1] != CSS_TOKEN_PERCENTAGE ||
					 ctype[2] != CSS_TOKEN_PERCENTAGE))
				goto invalid;

			/* Normalise hue to [0, 360) and s/l to [0, 100]. */
			while (hue < 0)
				hue += F_360;
			while (hue >= F_360)
				hue -= F_360;

			if (sat < INTTOFIX(0))
				sat = INTTOFIX(0);
			else if (sat > INTTOFIX(100))
				sat = INTTOFIX(100);

			if (lit < INTTOFIX(0))
				lit = INTTOFIX(0);
			else if (lit > INTTOFIX(100))
				lit = INTTOFIX(100);

			HSL_to_RGB(hue, sat, lit, &r, &g, &b);

			if (rich != NULL && missing != 0) {
				double hsl[3];

				hsl[0] = FIXTOFLT(hue);
				hsl[1] = FIXTOFLT(sat);
				hsl[2] = FIXTOFLT(lit);

				colour_rich_set(rich, SP_HSL, hsl,
					(double) a / 255.0, missing);
			}
		}

		*result = ((unsigned)a << 24) | (r << 16) | (g << 8) | b;

		/* Only a `none` makes the components worth keeping: without
		 * one the sRGB result says everything the rich form would. */
		if (rich != NULL && missing != 0 && is_rgb) {
			double srgb[3];

			srgb[0] = (double) r / 255.0;
			srgb[1] = (double) g / 255.0;
			srgb[2] = (double) b / 255.0;

			colour_rich_set(rich, SP_SRGB, srgb,
					(double) a / 255.0, missing);
		}
	}

	*value = COLOR_SET;

	if (rich != NULL && rich->valid == false)
		colour_rich_srgb(rich, *result);

	return CSS_OK;

invalid:
	*ctx = orig_ctx;
	return CSS_INVALID;
}

/**
 * Parse a colour specifier
 *
 * \param c       Parsing context
 * \param vector  Vector of tokens to process
 * \param ctx     Pointer to vector iteration context
 * \param value   Pointer to location to receive value
 * \param result  Pointer to location to receive result (AARRGGBB)
 * \return CSS_OK      on success,
 *         CSS_INVALID if the input is invalid
 *
 * Post condition: \a *ctx is updated with the next token to process
 *                 If the input is invalid, then \a *ctx remains unchanged.
 */
css_error css__parse_colour_specifier(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		uint16_t *value, uint32_t *result)
{
	return parse_colour_rich(c, vector, ctx, value, result, NULL);
}

/**
 * Parse a named colour
 *
 * \param c       Parsing context
 * \param data    Colour name string
 * \param result  Pointer to location to receive result
 * \return CSS_OK      on success,
 *         CSS_INVALID if the colour name is unknown
 */
css_error css__parse_named_colour(css_language *c, lwc_string *data,
		uint32_t *result)
{
	static const uint32_t colourmap[LAST_COLOUR + 1 - FIRST_COLOUR] = {
		0xfff0f8ff, /* ALICEBLUE */
		0xfffaebd7, /* ANTIQUEWHITE */
		0xff00ffff, /* AQUA */
		0xff7fffd4, /* AQUAMARINE */
		0xfff0ffff, /* AZURE */
		0xfff5f5dc, /* BEIGE */
		0xffffe4c4, /* BISQUE */
		0xff000000, /* BLACK */
		0xffffebcd, /* BLANCHEDALMOND */
		0xff0000ff, /* BLUE */
		0xff8a2be2, /* BLUEVIOLET */
		0xffa52a2a, /* BROWN */
		0xffdeb887, /* BURLYWOOD */
		0xff5f9ea0, /* CADETBLUE */
		0xff7fff00, /* CHARTREUSE */
		0xffd2691e, /* CHOCOLATE */
		0xffff7f50, /* CORAL */
		0xff6495ed, /* CORNFLOWERBLUE */
		0xfffff8dc, /* CORNSILK */
		0xffdc143c, /* CRIMSON */
		0xff00ffff, /* CYAN */
		0xff00008b, /* DARKBLUE */
		0xff008b8b, /* DARKCYAN */
		0xffb8860b, /* DARKGOLDENROD */
		0xffa9a9a9, /* DARKGRAY */
		0xff006400, /* DARKGREEN */
		0xffa9a9a9, /* DARKGREY */
		0xffbdb76b, /* DARKKHAKI */
		0xff8b008b, /* DARKMAGENTA */
		0xff556b2f, /* DARKOLIVEGREEN */
		0xffff8c00, /* DARKORANGE */
		0xff9932cc, /* DARKORCHID */
		0xff8b0000, /* DARKRED */
		0xffe9967a, /* DARKSALMON */
		0xff8fbc8f, /* DARKSEAGREEN */
		0xff483d8b, /* DARKSLATEBLUE */
		0xff2f4f4f, /* DARKSLATEGRAY */
		0xff2f4f4f, /* DARKSLATEGREY */
		0xff00ced1, /* DARKTURQUOISE */
		0xff9400d3, /* DARKVIOLET */
		0xffff1493, /* DEEPPINK */
		0xff00bfff, /* DEEPSKYBLUE */
		0xff696969, /* DIMGRAY */
		0xff696969, /* DIMGREY */
		0xff1e90ff, /* DODGERBLUE */
		0xffd19275, /* FELDSPAR */
		0xffb22222, /* FIREBRICK */
		0xfffffaf0, /* FLORALWHITE */
		0xff228b22, /* FORESTGREEN */
		0xffff00ff, /* FUCHSIA */
		0xffdcdcdc, /* GAINSBORO */
		0xfff8f8ff, /* GHOSTWHITE */
		0xffffd700, /* GOLD */
		0xffdaa520, /* GOLDENROD */
		0xff808080, /* GRAY */
		0xff008000, /* GREEN */
		0xffadff2f, /* GREENYELLOW */
		0xff808080, /* GREY */
		0xfff0fff0, /* HONEYDEW */
		0xffff69b4, /* HOTPINK */
		0xffcd5c5c, /* INDIANRED */
		0xff4b0082, /* INDIGO */
		0xfffffff0, /* IVORY */
		0xfff0e68c, /* KHAKI */
		0xffe6e6fa, /* LAVENDER */
		0xfffff0f5, /* LAVENDERBLUSH */
		0xff7cfc00, /* LAWNGREEN */
		0xfffffacd, /* LEMONCHIFFON */
		0xffadd8e6, /* LIGHTBLUE */
		0xfff08080, /* LIGHTCORAL */
		0xffe0ffff, /* LIGHTCYAN */
		0xfffafad2, /* LIGHTGOLDENRODYELLOW */
		0xffd3d3d3, /* LIGHTGRAY */
		0xff90ee90, /* LIGHTGREEN */
		0xffd3d3d3, /* LIGHTGREY */
		0xffffb6c1, /* LIGHTPINK */
		0xffffa07a, /* LIGHTSALMON */
		0xff20b2aa, /* LIGHTSEAGREEN */
		0xff87cefa, /* LIGHTSKYBLUE */
		0xff8470ff, /* LIGHTSLATEBLUE */
		0xff778899, /* LIGHTSLATEGRAY */
		0xff778899, /* LIGHTSLATEGREY */
		0xffb0c4de, /* LIGHTSTEELBLUE */
		0xffffffe0, /* LIGHTYELLOW */
		0xff00ff00, /* LIME */
		0xff32cd32, /* LIMEGREEN */
		0xfffaf0e6, /* LINEN */
		0xffff00ff, /* MAGENTA */
		0xff800000, /* MAROON */
		0xff66cdaa, /* MEDIUMAQUAMARINE */
		0xff0000cd, /* MEDIUMBLUE */
		0xffba55d3, /* MEDIUMORCHID */
		0xff9370db, /* MEDIUMPURPLE */
		0xff3cb371, /* MEDIUMSEAGREEN */
		0xff7b68ee, /* MEDIUMSLATEBLUE */
		0xff00fa9a, /* MEDIUMSPRINGGREEN */
		0xff48d1cc, /* MEDIUMTURQUOISE */
		0xffc71585, /* MEDIUMVIOLETRED */
		0xff191970, /* MIDNIGHTBLUE */
		0xfff5fffa, /* MINTCREAM */
		0xffffe4e1, /* MISTYROSE */
		0xffffe4b5, /* MOCCASIN */
		0xffffdead, /* NAVAJOWHITE */
		0xff000080, /* NAVY */
		0xfffdf5e6, /* OLDLACE */
		0xff808000, /* OLIVE */
		0xff6b8e23, /* OLIVEDRAB */
		0xffffa500, /* ORANGE */
		0xffff4500, /* ORANGERED */
		0xffda70d6, /* ORCHID */
		0xffeee8aa, /* PALEGOLDENROD */
		0xff98fb98, /* PALEGREEN */
		0xffafeeee, /* PALETURQUOISE */
		0xffdb7093, /* PALEVIOLETRED */
		0xffffefd5, /* PAPAYAWHIP */
		0xffffdab9, /* PEACHPUFF */
		0xffcd853f, /* PERU */
		0xffffc0cb, /* PINK */
		0xffdda0dd, /* PLUM */
		0xffb0e0e6, /* POWDERBLUE */
		0xff800080, /* PURPLE */
		0xff663399, /* REBECCAPURPLE */
		0xffff0000, /* RED */
		0xffbc8f8f, /* ROSYBROWN */
		0xff4169e1, /* ROYALBLUE */
		0xff8b4513, /* SADDLEBROWN */
		0xfffa8072, /* SALMON */
		0xfff4a460, /* SANDYBROWN */
		0xff2e8b57, /* SEAGREEN */
		0xfffff5ee, /* SEASHELL */
		0xffa0522d, /* SIENNA */
		0xffc0c0c0, /* SILVER */
		0xff87ceeb, /* SKYBLUE */
		0xff6a5acd, /* SLATEBLUE */
		0xff708090, /* SLATEGRAY */
		0xff708090, /* SLATEGREY */
		0xfffffafa, /* SNOW */
		0xff00ff7f, /* SPRINGGREEN */
		0xff4682b4, /* STEELBLUE */
		0xffd2b48c, /* TAN */
		0xff008080, /* TEAL */
		0xffd8bfd8, /* THISTLE */
		0xffff6347, /* TOMATO */
		0xff40e0d0, /* TURQUOISE */
		0xffee82ee, /* VIOLET */
		0xffd02090, /* VIOLETRED */
		0xfff5deb3, /* WHEAT */
		0xffffffff, /* WHITE */
		0xfff5f5f5, /* WHITESMOKE */
		0xffffff00, /* YELLOW */
		0xff9acd32  /* YELLOWGREEN */
	};
	int i;
	bool match;

	for (i = FIRST_COLOUR; i <= LAST_COLOUR; i++) {
		if (lwc_string_caseless_isequal(data, c->strings[i],
				&match) == lwc_error_ok && match)
			break;
	}

	if (i <= LAST_COLOUR) {
		/* Known named colour */
		*result = colourmap[i - FIRST_COLOUR];
		return CSS_OK;
	}

	/* CSS Color 4 sec. 15 system colours. These are not in the named-colour
	 * table because they are not fixed values -- they name whatever the
	 * host UI uses, and a page is entitled to build its whole form and
	 * selection styling out of them. This port is a light UA with no
	 * system theme to ask, so it answers with the light defaults every
	 * other engine ships; the alternative was to fail the declaration,
	 * which loses the element's colour altogether.
	 *
	 * The deprecated CSS2 system colours (ActiveBorder, ThreeDFace, ...)
	 * are deliberately absent: they were dropped from the spec and any
	 * page still using them is better served by the client callback. */
	{
		static const struct {
			const char *name;
			uint32_t colour;
		} system[] = {
			{ "canvas",          0xffffffff },
			{ "canvastext",      0xff000000 },
			{ "field",           0xffffffff },
			{ "fieldtext",       0xff000000 },
			{ "buttonface",      0xffefefef },
			{ "buttontext",      0xff000000 },
			{ "buttonborder",    0xff767676 },
			{ "graytext",        0xff808080 },
			{ "highlight",       0xffb5d5ff },
			{ "highlighttext",   0xff000000 },
			{ "selecteditem",    0xffb5d5ff },
			{ "selecteditemtext",0xff000000 },
			{ "mark",            0xffffff00 },
			{ "marktext",        0xff000000 },
			{ "linktext",        0xff0000ee },
			{ "visitedtext",     0xff551a8b },
			{ "activetext",      0xffff0000 },
			{ "accentcolor",     0xff0075ff },
			{ "accentcolortext", 0xffffffff }
		};

		for (i = 0; i < (int) (sizeof(system) / sizeof(system[0])); i++) {
			if (rel_keyword(data, system[i].name)) {
				*result = system[i].colour;
				return CSS_OK;
			}
		}
	}

	/* We don't know this colour name; ask the client */
	if (c->sheet->color != NULL)
		return c->sheet->color(c->sheet->color_pw, data, result);

	/* Invalid colour name */
	return CSS_INVALID;
}

/**
 * Parse a hash colour (#rgb, #rgba, #rrggbb or #rrggbbaa)
 *
 * \param data    Pointer to colour string
 * \param result  Pointer to location to receive result (AARRGGBB)
 * \return CSS_OK      on success,
 *         CSS_INVALID if the input is invalid
 */
css_error css__parse_hash_colour(lwc_string *data, uint32_t *result)
{
	uint8_t r = 0, g = 0, b = 0, a = 0xff;
	size_t len = lwc_string_length(data);
	const char *input = lwc_string_data(data);
	size_t i;

	/* All four accepted forms are pure hex digits; validate once. */
	if (len != 3 && len != 4 && len != 6 && len != 8)
		return CSS_INVALID;
	for (i = 0; i < len; i++) {
		if (!isHex(input[i]))
			return CSS_INVALID;
	}

	if (len == 3 || len == 4) {
		/* #rgb / #rgba: each digit is doubled */
		r = charToHex(input[0]);
		g = charToHex(input[1]);
		b = charToHex(input[2]);

		r |= (r << 4);
		g |= (g << 4);
		b |= (b << 4);

		if (len == 4) {
			a = charToHex(input[3]);
			a |= (a << 4);
		}
	} else {
		/* #rrggbb / #rrggbbaa */
		r = (charToHex(input[0]) << 4);
		r |= charToHex(input[1]);
		g = (charToHex(input[2]) << 4);
		g |= charToHex(input[3]);
		b = (charToHex(input[4]) << 4);
		b |= charToHex(input[5]);

		if (len == 8) {
			a = (charToHex(input[6]) << 4);
			a |= charToHex(input[7]);
		}
	}

	*result = ((unsigned)a << 24) | (r << 16) | (g << 8) | b;

	return CSS_OK;
}

/**
 * Parse a calc() whose result is a plain, unitless number.
 *
 * `css__parse_unit_specifier()` maps such a calc() onto the caller's default
 * unit, which is right for a property that only ever takes a length. It is
 * wrong for one where a bare number is a value type of its own -- `line-height`
 * being the case -- because there the number is a multiplier of the font size,
 * not a length. Tailwind writes exactly that: `--text-sm--line-height:
 * calc(1.25 / .875)`, which came out as `line-height: 1px` and collapsed every
 * line box using it to a single pixel.
 *
 * Properties that want the distinction call this first and fall back to
 * `css__parse_unit_specifier()`; it fails, leaving \a ctx untouched, for
 * anything that is not a calc() or that resolves with a unit.
 *
 * \param c       Parsing context
 * \param vector  Vector of tokens to process
 * \param ctx     Pointer to vector iteration context
 * \param value   Pointer to location to receive the number
 * \return CSS_OK      on success,
 *         CSS_INVALID otherwise
 *
 * Post condition: \a *ctx is updated with the next token to process
 *                 If the input is invalid, then \a *ctx remains unchanged.
 */
css_error css__parse_calc_number(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_fixed *value)
{
	int32_t orig_ctx = *ctx;
	const css_token *peek;
	uint32_t index = 0;
	css_unit unit = CSS_UNIT_PX;
	css_fixed result = 0;
	bool resolved = false;

	consumeWhitespace(vector, ctx);

	peek = parserutils_vector_peek(vector, *ctx);
	if (peek == NULL || peek->type != CSS_TOKEN_FUNCTION) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	if (css__parse_calc(c, vector, ctx, &index, &unit, &result,
			&resolved) != CSS_OK) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	/* An unresolved calc() carries units it could not collapse, so it is a
	 * length expression whatever its shape. */
	if (resolved == false || unit != (css_unit) CSS_CALC_NUMBER) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	*value = result;

	return CSS_OK;
}

/**
 * Parse a unit specifier
 *
 * \param c             Parsing context
 * \param vector        Vector of tokens to process
 * \param ctx           Pointer to current vector iteration context
 * \param default_unit  The default unit to use if none specified
 * \param length        Pointer to location to receive length
 * \param unit          Pointer to location to receive unit
 * \return CSS_OK      on success,
 *         CSS_INVALID if the tokens do not form a valid unit
 *
 * Post condition: \a *ctx is updated with the next token to process
 *                 If the input is invalid, then \a *ctx remains unchanged.
 */
css_error css__parse_unit_specifier(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		uint32_t default_unit,
		css_fixed *length, uint32_t *unit)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	css_fixed num;
	size_t consumed = 0;
	css_error error;

	consumeWhitespace(vector, ctx);

	/* calc() stands wherever a length does, so it is handled here rather
	 * than in each of the ~40 property parsers that read one. */
	{
		const css_token *peek = parserutils_vector_peek(vector, *ctx);

		if (peek != NULL && peek->type == CSS_TOKEN_FUNCTION) {
			uint32_t index = 0;
			css_unit calc_unit = CSS_UNIT_PX;
			css_fixed calc_value = 0;
			bool resolved = false;

			error = css__parse_calc(c, vector, ctx, &index,
					&calc_unit, &calc_value, &resolved);
			if (error == CSS_OK) {
				*length = calc_value;

				if (resolved == false) {
					/* The index rides in the value slot
					 * until compute time collapses it. */
					*length = (css_fixed) index;
					*unit = UNIT_CALC;
				} else if (calc_unit == CSS_CALC_NUMBER) {
					*unit = default_unit;
				} else if (calc_unit == CSS_UNIT_PCT) {
					*unit = UNIT_PCT;
				} else if (calc_unit == CSS_UNIT_CQW) {
					*unit = UNIT_CQW;
				} else {
					*unit = UNIT_PX;
				}

				return CSS_OK;
			}

			if (css__is_calc_token(peek)) {
				/* A calc() we cannot represent: the whole
				 * declaration is invalid, not just this
				 * value. */
				*ctx = orig_ctx;
				return CSS_INVALID;
			}
		}
	}

	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL || (token->type != CSS_TOKEN_DIMENSION &&
			token->type != CSS_TOKEN_NUMBER &&
			token->type != CSS_TOKEN_PERCENTAGE)) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	num = css__number_from_lwc_string(token->idata, false, &consumed);

	if (token->type == CSS_TOKEN_DIMENSION) {
		size_t len = lwc_string_length(token->idata);
		const char *data = lwc_string_data(token->idata);
		uint32_t temp_unit = CSS_UNIT_PX;

		error = css__parse_unit_keyword(data + consumed, len - consumed,
				&temp_unit);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}

		*unit = temp_unit;
	} else if (token->type == CSS_TOKEN_NUMBER) {
		/* Non-zero values are permitted in quirks mode */
		if (num != 0) {
			if (c->sheet->quirks_allowed) {
				c->sheet->quirks_used = true;
			} else {
				*ctx = orig_ctx;
				return CSS_INVALID;
			}
		}

		*unit = default_unit;

		if (c->sheet->quirks_allowed) {
			/* Also, in quirks mode, we need to cater for
			 * dimensions separated from their units by whitespace
			 * (e.g. "0 px")
			 */
			int32_t temp_ctx = *ctx;
			uint32_t temp_unit;

			consumeWhitespace(vector, &temp_ctx);

			/* Try to parse the unit keyword, ignoring errors */
			token = parserutils_vector_iterate(vector, &temp_ctx);
			if (token != NULL && token->type == CSS_TOKEN_IDENT) {
				error = css__parse_unit_keyword(
						lwc_string_data(token->idata),
						lwc_string_length(token->idata),
						&temp_unit);
				if (error == CSS_OK) {
					c->sheet->quirks_used = true;
					*ctx = temp_ctx;
					*unit = temp_unit;
				}
			}
		}
	} else {
		/* Percentage -- number must be entire token data */
		if (consumed != lwc_string_length(token->idata)) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}
		*unit = UNIT_PCT;
	}

	*length = num;

	return CSS_OK;
}

/**
 * Parse a unit keyword
 *
 * \param ptr   Pointer to keyword string
 * \param len   Length, in bytes, of string
 * \param unit  Pointer to location to receive computed unit
 * \return CSS_OK      on success,
 *         CSS_INVALID on encountering an unknown keyword
 */
css_error css__parse_unit_keyword(const char *ptr, size_t len, uint32_t *unit)
{
	/* Container query units. The inline ones (cqw/cqi) get a unit of their
	 * own, UNIT_CQW: a slice of the query container's inline size, which
	 * layout measures against the containing block for want of
	 * `@container` support -- the query container usually IS the
	 * containing block.
	 *
	 * They are deliberately NOT percentages, even though the numbers agree
	 * for `width`: a percentage means a different thing per property and
	 * `cqw` does not, it is a slice of the container's INLINE size
	 * wherever it appears. The same value feeds tailwind's `size-*` into
	 * both width and height, and as a percentage the height resolved
	 * against a containing block of indefinite height and collapsed to
	 * nothing -- x.com's `clamp(48px, 25cqw, 136px)` avatar went from too
	 * big to invisible.
	 *
	 * Nor are they viewport units, which is what they used to be: that
	 * made nbcnews' `width: calc(100cqw - 155px)` headline 842px wide
	 * inside a 458px container, so it no longer fitted beside its
	 * thumbnail and wrapped underneath it.
	 *
	 * The block ones (cqh/cqb) and the comparisons (cqmin/cqmax) stay
	 * viewport approximations: there is nothing definite to measure a
	 * container's block size against, and dropping them would take the
	 * whole declaration with them. */
	/* Small / large / dynamic viewport units (CSS Values 4 5.1.1):
	 * svh/lvh/dvh and friends. They differ from vh/vw only in whether the
	 * browser's retracting UI counts towards the viewport, which does not
	 * apply here, so every one of them is the matching classic viewport
	 * unit.
	 *
	 * Rejecting them drops the whole declaration: meta.com's hero section
	 * is `height: 100svh`, and losing it left the section `height: auto`
	 * with nothing but absolutely positioned children in it -- so it
	 * collapsed to 0, its `overflow: hidden` clipped the hero image away
	 * entirely, and the strip below it landed on top of the navbar. */
	if (len == 5 && (ptr[1] == 'v' || ptr[1] == 'V') &&
			(ptr[0] == 's' || ptr[0] == 'S' ||
			 ptr[0] == 'l' || ptr[0] == 'L' ||
			 ptr[0] == 'd' || ptr[0] == 'D')) {
		if (strncasecmp(ptr + 2, "min", 3) == 0) {
			*unit = UNIT_VMIN;
			return CSS_OK;
		}
		if (strncasecmp(ptr + 2, "max", 3) == 0) {
			*unit = UNIT_VMAX;
			return CSS_OK;
		}
	}
	if (len == 3 && (ptr[1] == 'v' || ptr[1] == 'V') &&
			(ptr[0] == 's' || ptr[0] == 'S' ||
			 ptr[0] == 'l' || ptr[0] == 'L' ||
			 ptr[0] == 'd' || ptr[0] == 'D')) {
		switch (ptr[2]) {
		case 'h': case 'H':
			*unit = UNIT_VH;
			return CSS_OK;
		case 'w': case 'W':
			*unit = UNIT_VW;
			return CSS_OK;
		case 'i': case 'I':
			*unit = UNIT_VI;
			return CSS_OK;
		case 'b': case 'B':
			*unit = UNIT_VB;
			return CSS_OK;
		}
	}

	if (len == 5 && strncasecmp(ptr, "cqmin", 5) == 0) {
		*unit = UNIT_VMIN;
		return CSS_OK;
	}
	if (len == 5 && strncasecmp(ptr, "cqmax", 5) == 0) {
		*unit = UNIT_VMAX;
		return CSS_OK;
	}
	if (len == 3 && (ptr[0] == 'c' || ptr[0] == 'C') &&
			(ptr[1] == 'q' || ptr[1] == 'Q')) {
		switch (ptr[2]) {
		case 'w': case 'W':	/* container width  */
		case 'i': case 'I':	/* container inline size */
			*unit = UNIT_CQW;
			return CSS_OK;
		case 'h': case 'H':	/* container height */
		case 'b': case 'B':	/* container block size */
			*unit = UNIT_VH;
			return CSS_OK;
		}
	}

	if (len == 4) {
		if (strncasecmp(ptr, "grad", 4) == 0)
			*unit = UNIT_GRAD;
		else if (strncasecmp(ptr, "turn", 4) == 0)
			*unit = UNIT_TURN;
		else if (strncasecmp(ptr, "dppx", 4) == 0)
			*unit = UNIT_DPPX;
		else if (strncasecmp(ptr, "dpcm", 4) == 0)
			*unit = UNIT_DPCM;
		else if (strncasecmp(ptr, "vmin", 4) == 0)
			*unit = UNIT_VMIN;
		else if (strncasecmp(ptr, "vmax", 4) == 0)
			*unit = UNIT_VMAX;
		else
			return CSS_INVALID;
	} else if (len == 3) {
		if (strncasecmp(ptr, "kHz", 3) == 0)
			*unit = UNIT_KHZ;
		else if (strncasecmp(ptr, "deg", 3) == 0)
			*unit = UNIT_DEG;
		else if (strncasecmp(ptr, "rad", 3) == 0)
			*unit = UNIT_RAD;
		else if (strncasecmp(ptr, "rem", 3) == 0)
			*unit = UNIT_REM;
		else if (strncasecmp(ptr, "dpi", 3) == 0)
			*unit = UNIT_DPI;
		else
			return CSS_INVALID;
	} else if (len == 2) {
		if (strncasecmp(ptr, "fr", 2) == 0)
			*unit = UNIT_GRID_FR;
		else if (strncasecmp(ptr, "Hz", 2) == 0)
			*unit = UNIT_HZ;
		else if (strncasecmp(ptr, "ms", 2) == 0)
			*unit = UNIT_MS;
		else if (strncasecmp(ptr, "px", 2) == 0)
			*unit = UNIT_PX;
		else if (strncasecmp(ptr, "ex", 2) == 0)
			*unit = UNIT_EX;
		else if (strncasecmp(ptr, "em", 2) == 0)
			*unit = UNIT_EM;
		else if (strncasecmp(ptr, "in", 2) == 0)
			*unit = UNIT_IN;
		else if (strncasecmp(ptr, "cm", 2) == 0)
			*unit = UNIT_CM;
		else if (strncasecmp(ptr, "mm", 2) == 0)
			*unit = UNIT_MM;
		else if (strncasecmp(ptr, "pt", 2) == 0)
			*unit = UNIT_PT;
		else if (strncasecmp(ptr, "pc", 2) == 0)
			*unit = UNIT_PC;
		else if (strncasecmp(ptr, "ch", 2) == 0)
			*unit = UNIT_CH;
		else if (strncasecmp(ptr, "lh", 2) == 0)
			*unit = UNIT_LH;
		else if (strncasecmp(ptr, "vh", 2) == 0)
			*unit = UNIT_VH;
		else if (strncasecmp(ptr, "vw", 2) == 0)
			*unit = UNIT_VW;
		else if (strncasecmp(ptr, "vi", 2) == 0)
			*unit = UNIT_VI;
		else if (strncasecmp(ptr, "vb", 2) == 0)
			*unit = UNIT_VB;
		else
			return CSS_INVALID;
	} else if (len == 1) {
		if (strncasecmp(ptr, "s", 1) == 0)
			*unit = UNIT_S;
		else if (strncasecmp(ptr, "q", 1) == 0)
			*unit = UNIT_Q;
		else
			return CSS_INVALID;
	} else
		return CSS_INVALID;

	return CSS_OK;
}

/**
 * Create a string from a list of IDENT/S tokens if the next token is IDENT
 * or references the next token's string if it is a STRING
 *
 * \param c          Parsing context
 * \param vector     Vector containing tokens
 * \param ctx        Vector iteration context
 * \param reserved   Callback to determine if an identifier is reserved
 * \param result     Pointer to location to receive resulting string
 * \return CSS_OK on success, appropriate error otherwise.
 *
 * Post condition: \a *ctx is updated with the next token to process
 *                 If the input is invalid, then \a *ctx remains unchanged.
 *
 *                 The resulting string's reference is passed to the caller
 */
css_error css__ident_list_or_string_to_string(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		bool (*reserved)(css_language *c, const css_token *ident),
		lwc_string **result)
{
	const css_token *token;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	if (token->type == CSS_TOKEN_STRING) {
		token = parserutils_vector_iterate(vector, ctx);
		*result = lwc_string_ref(token->idata);
		return CSS_OK;
	} else	if(token->type == CSS_TOKEN_IDENT) {
		return css__ident_list_to_string(c, vector, ctx, reserved,
				result);
	}

	return CSS_INVALID;
}

/**
 * Create a string from a list of IDENT/S tokens
 *
 * \param c          Parsing context
 * \param vector     Vector containing tokens
 * \param ctx        Vector iteration context
 * \param reserved   Callback to determine if an identifier is reserved
 * \param result     Pointer to location to receive resulting string
 * \return CSS_OK on success, appropriate error otherwise.
 *
 * Post condition: \a *ctx is updated with the next token to process
 *                 If the input is invalid, then \a *ctx remains unchanged.
 *
 *                 The resulting string's reference is passed to the caller
 */
css_error css__ident_list_to_string(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		bool (*reserved)(css_language *c, const css_token *ident),
		lwc_string **result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	css_error error = CSS_OK;
	parserutils_buffer *buffer;
	parserutils_error perror;
	lwc_string *interned;
	lwc_error lerror;

	perror = parserutils_buffer_create(&buffer);
	if (perror != PARSERUTILS_OK)
		return css_error_from_parserutils_error(perror);

	/* We know this token exists, and is an IDENT */
	token = parserutils_vector_iterate(vector, ctx);

	/* Consume all subsequent IDENT or S tokens */
	while (token != NULL && (token->type == CSS_TOKEN_IDENT ||
			token->type == CSS_TOKEN_S)) {
		if (token->type == CSS_TOKEN_IDENT) {
			/* IDENT -- if reserved, reject style */
			if (reserved != NULL && reserved(c, token)) {
				error = CSS_INVALID;
				goto cleanup;
			}

			perror = parserutils_buffer_append(buffer,
					(const uint8_t *) lwc_string_data(token->idata),
					lwc_string_length(token->idata));
		} else {
			/* S */
			perror = parserutils_buffer_append(buffer,
					(const uint8_t *) " ", 1);
		}

		if (perror != PARSERUTILS_OK) {
			error = css_error_from_parserutils_error(perror);
			goto cleanup;
		}

		token = parserutils_vector_iterate(vector, ctx);
	}

	/* Rewind context by one step if we consumed an unacceptable token */
	if (token != NULL)
		*ctx = *ctx - 1;

	/* Strip trailing whitespace */
	while (buffer->length > 0 && buffer->data[buffer->length - 1] == ' ')
		buffer->length--;

	/* Intern the buffer contents */
	lerror = lwc_intern_string((char *) buffer->data, buffer->length, &interned);
	if (lerror != lwc_error_ok) {
		error = css_error_from_lwc_error(lerror);
		goto cleanup;
	}

	*result = interned;

cleanup:
	parserutils_buffer_destroy(buffer);

	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}

/**
 * Parse a comma separated list, converting to bytecode
 *
 * \param c          Parsing context
 * \param vector     Vector of tokens to process
 * \param ctx        Pointer to vector iteration context
 * \param reserved   Callback to determine if an identifier is reserved
 * \param get_value  Callback to retrieve bytecode value for a token
 * \param style      Pointer to output style
 * \return CSS_OK      on success,
 *         CSS_INVALID if the input is invalid
 *
 * Post condition: \a *ctx is updated with the next token to process
 *                 If the input is invalid, then \a *ctx remains unchanged.
 */
css_error css__comma_list_to_style(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		bool (*reserved)(css_language *c, const css_token *ident),
		css_code_t (*get_value)(css_language *c, const css_token *token, bool first),
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	int prev_ctx = orig_ctx;
	const css_token *token;
	bool first = true;
	css_error error = CSS_OK;

	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	while (token != NULL) {
		if (token->type == CSS_TOKEN_IDENT) {
			css_code_t value = get_value(c, token, first);

			if (reserved(c, token) == false) {
				lwc_string *str = NULL;
				uint32_t snumber;

				*ctx = prev_ctx;

				error = css__ident_list_to_string(c, vector, ctx,
						reserved, &str);
				if (error != CSS_OK)
					goto cleanup;

				error = css__stylesheet_string_add(c->sheet,
						str, &snumber);
				if (error != CSS_OK)
					goto cleanup;

				error = css__stylesheet_style_append(result,
						value);
				if (error != CSS_OK)
					goto cleanup;

				error = css__stylesheet_style_append(result,
						snumber);
				if (error != CSS_OK)
					goto cleanup;
			} else {
				error = css__stylesheet_style_append(result,
						value);
				if (error != CSS_OK)
					goto cleanup;
			}
		} else if (token->type == CSS_TOKEN_STRING) {
			css_code_t value = get_value(c, token, first);
			uint32_t snumber;

			error = css__stylesheet_string_add(c->sheet,
					lwc_string_ref(token->idata), &snumber);
			if (error != CSS_OK)
				goto cleanup;

			error = css__stylesheet_style_append(result, value);
			if (error != CSS_OK)
				goto cleanup;

			error = css__stylesheet_style_append(result, snumber);
			if (error != CSS_OK)
				goto cleanup;
		} else {
			error = CSS_INVALID;
			goto cleanup;
		}

		consumeWhitespace(vector, ctx);

		token = parserutils_vector_peek(vector, *ctx);
		if (token != NULL && tokenIsChar(token, ',')) {
			parserutils_vector_iterate(vector, ctx);

			consumeWhitespace(vector, ctx);

			token = parserutils_vector_peek(vector, *ctx);
			if (token == NULL || (token->type != CSS_TOKEN_IDENT &&
					token->type != CSS_TOKEN_STRING)) {
				error = CSS_INVALID;
				goto cleanup;
			}
		} else {
			break;
		}

		first = false;

		prev_ctx = *ctx;

		token = parserutils_vector_iterate(vector, ctx);
	}

cleanup:
	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}

/**
 * Is this token the `stretch` sizing keyword, under any of its spellings?
 *
 * CSS Sizing 4 named it `stretch`, but the box-filling keyword shipped in the
 * engines years earlier as `-webkit-fill-available` and `-moz-available`, and
 * that is overwhelmingly what pages write -- the standard spelling is nearly
 * absent from the web. An unrecognised value drops the whole declaration, so
 * every one of those elements fell back to `width: auto`.
 *
 * sport.rbc.ua's navigation bar is the shape it bites: `.nav-items` is the one
 * in-flow item of a `display:flex` bar, `width:-webkit-fill-available;
 * justify-content:center`. Without the keyword the item shrank to its content
 * and the menu sat hard left, printed on top of the `position:absolute` date
 * ("Середа, 12 серпня 2026") that shares the bar's content-box origin.
 *
 * \param c      Parsing context
 * \param token  Token to test
 * \return true if \a token names `stretch`
 */
bool css__token_is_stretch(css_language *c, const css_token *token)
{
	static const char *const aliases[] = {
		"-webkit-fill-available",
		"-moz-available",
		"fill-available",
		"-webkit-stretch"
	};
	const char *data;
	size_t len, i;
	bool match;

	if (token == NULL || token->type != CSS_TOKEN_IDENT)
		return false;

	if (lwc_string_caseless_isequal(token->idata, c->strings[STRETCH],
			&match) == lwc_error_ok && match)
		return true;

	data = lwc_string_data(token->idata);
	len = lwc_string_length(token->idata);

	for (i = 0; i < sizeof(aliases) / sizeof(aliases[0]); i++) {
		size_t alen = strlen(aliases[i]);

		if (len == alen && strncasecmp(data, aliases[i], alen) == 0)
			return true;
	}

	return false;
}

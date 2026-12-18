/*
 * Copyright 2004 James Bursa <bursa@users.sourceforge.net>
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * NetSurf is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; version 2 of the License.
 *
 * NetSurf is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

/**
 * \file
 * plotter style interfaces, generic styles and style colour helpers.
 */

#ifndef NETSURF_PLOT_STYLE_H
#define NETSURF_PLOT_STYLE_H

#include <stdint.h>
#include <stdint.h>
#include <libwapcaplet/libwapcaplet.h>
#include "netsurf/types.h"

struct bitmap;

/** light grey widget base colour */
#define WIDGET_BASEC 0xd9d9d9

/** black blob colour */
#define WIDGET_BLOBC 0x000000

/** Transparent colour value. */
#define NS_TRANSPARENT 0x01000000

/** 22:10 fixed point */
#define PLOT_STYLE_RADIX (10)

/** Scaling factor for plot styles */
#define PLOT_STYLE_SCALE (1 << PLOT_STYLE_RADIX)

/* type for fixed point numbers */
typedef int32_t plot_style_fixed;

/* Convert an int to fixed point */
#define plot_style_int_to_fixed(v) ((v) << PLOT_STYLE_RADIX)

/* Convert fixed point to int */
#define plot_style_fixed_to_int(v) ((v) >> PLOT_STYLE_RADIX)

/* Convert fixed point to float */
#define plot_style_fixed_to_float(v) (((float)v) / PLOT_STYLE_SCALE)

/* Convert fixed point to double */
#define plot_style_fixed_to_double(v) (((double)v) / PLOT_STYLE_SCALE)

/**
 * Type of plot operation
 */
typedef enum {
	PLOT_OP_TYPE_NONE = 0, /**< No operation */
	PLOT_OP_TYPE_SOLID, /**< Solid colour */
	PLOT_OP_TYPE_DOT, /**< Dotted plot */
	PLOT_OP_TYPE_DASH, /**< Dashed plot */
} plot_operation_type_t;


/**
 * How a stroked path's ends are drawn (SVG `stroke-linecap`).
 */
typedef enum {
	PLOT_LINE_CAP_BUTT = 0, /**< Flat end, the initial value */
	PLOT_LINE_CAP_ROUND,
	PLOT_LINE_CAP_SQUARE,
} plot_line_cap_t;


/**
 * How a stroked path's corners are drawn (SVG `stroke-linejoin`).
 */
typedef enum {
	PLOT_LINE_JOIN_MITER = 0, /**< Sharp corner, the initial value */
	PLOT_LINE_JOIN_ROUND,
	PLOT_LINE_JOIN_BEVEL,
} plot_line_join_t;


/**
 * One region a path plot is confined to (SVG `clip-path`, and the cut-out
 * part of `mask`).
 *
 * The path uses the same opcode stream, and the same coordinate space, as
 * the path being plotted, so the plotter's `transform` applies to both.
 */
typedef struct plot_clip_path_s {
	const float *path;
	unsigned int path_length;
	bool even_odd;	/**< fill rule deciding what is inside */
	bool subtract;	/**< confine to the OUTSIDE of this path */
} plot_clip_path_t;


/**
 * How a gradient's ramp continues outside its own interval.
 */
typedef enum {
	PLOT_GRADIENT_SPREAD_PAD = 0,
	PLOT_GRADIENT_SPREAD_REFLECT,
	PLOT_GRADIENT_SPREAD_REPEAT,
} plot_gradient_spread_t;

typedef enum {
	PLOT_GRADIENT_LINEAR = 0,
	PLOT_GRADIENT_RADIAL,
} plot_gradient_type_t;

typedef struct plot_gradient_stop_s {
	float offset;		/**< 0..1 along the ramp */
	colour color;		/**< opaque colour; alpha lives below */
	unsigned char alpha;	/**< 0 transparent .. 255 opaque */
} plot_gradient_stop_t;

/**
 * A gradient paint for the path plotter.
 *
 * `transform` maps the gradient's own coordinate space -- which is what the
 * geometry below is stated in -- into the space the path's points are in, so
 * the plotter composes it with the path transform and hands both to its paint
 * server. Everything a plotter needs to draw a smooth ramp is here; nothing
 * is baked into geometry.
 */
typedef struct plot_gradient_s {
	plot_gradient_type_t type;
	plot_gradient_spread_t spread;
	/** Linear: the ends of the vector. Radial: centre (x0, y0) with the
	 * focal point at (x1, y1). */
	float x0, y0, x1, y1;
	float r;			/**< radial radius */
	float transform[6];
	const plot_gradient_stop_t *stops;
	unsigned int stop_count;	/**< always at least 2 when set */
} plot_gradient_t;

/**
 * Plot style for stroke/fill plotters
 */
typedef struct plot_style_s {
	plot_operation_type_t stroke_type; /**< Stroke plot type */
	plot_style_fixed stroke_width; /**< Width of stroke, in pixels */
	colour stroke_colour; /**< Colour of stroke */
	plot_operation_type_t fill_type; /**< Fill plot type */
	colour fill_colour; /**< Colour of fill */
	/**
	 * Path fills only: use the even-odd rule rather than non-zero winding.
	 *
	 * Zero (non-zero winding) is what every other plotter call wants, so
	 * the field sits last and the static plot styles scattered around the
	 * core keep working unchanged.
	 */
	bool fill_even_odd;
	/**
	 * Path strokes only: how ends and corners are drawn.
	 *
	 * Both default to zero, which is SVG's initial value (butt / miter)
	 * as well as the least surprising thing for a plotter that does not
	 * care -- so, like fill_even_odd above, the statically initialised
	 * plot styles all over the core stay correct without being touched.
	 */
	plot_line_cap_t stroke_line_cap;
	plot_line_join_t stroke_line_join;
	/**
	 * Path strokes only: SVG's `stroke-dasharray` / `stroke-dashoffset`,
	 * in the path's own units (as stroke_width is).
	 *
	 * `stroke_dash_count` of zero -- what every statically initialised
	 * plot style in the core already has -- means a solid stroke, so the
	 * pointer need not be valid unless the count says otherwise. The
	 * array is always even-length; the caller owns it and it need only
	 * outlive the plotter call.
	 */
	const float *stroke_dashes;
	unsigned int stroke_dash_count;
	float stroke_dash_offset;
	/**
	 * Path plots only: regions the plot is confined to, all of which
	 * apply. A count of zero -- what every statically initialised plot
	 * style already has -- means unconfined, and the pointer is then
	 * not read. The caller owns the array; it need only outlive the
	 * plotter call.
	 */
	const plot_clip_path_t *clip_paths;
	unsigned int clip_path_count;
	/**
	 * Path plots only: gradient paints that REPLACE fill_colour and
	 * stroke_colour.
	 *
	 * NULL -- the default everywhere in the core -- means the flat colour
	 * is the paint. A plotter with no paint server of its own may ignore
	 * these and use the colours, which the SVG handler sets to the ramp's
	 * midpoint for exactly that reason. The caller owns them; they need
	 * only outlive the plotter call.
	 */
	const plot_gradient_t *fill_gradient;
	const plot_gradient_t *stroke_gradient;
	/**
	 * Path plots only: a raster paint that REPLACES fill_colour (an SVG
	 * <image>, whose rectangle is the path). NULL everywhere in the
	 * core. fill_bitmap_transform maps bitmap pixel space onto the
	 * path's own coordinate space -- the space the plotter's `transform`
	 * is then applied to -- so the raster follows the same clip-paths
	 * the path does, which a plain bitmap plot could not.
	 */
	const struct bitmap *fill_bitmap;
	float fill_bitmap_transform[6];
} plot_style_t;


/**
 * Generic font family type
 */
typedef enum {
	PLOT_FONT_FAMILY_SANS_SERIF = 0,
	PLOT_FONT_FAMILY_SERIF,
	PLOT_FONT_FAMILY_MONOSPACE,
	PLOT_FONT_FAMILY_CURSIVE,
	PLOT_FONT_FAMILY_FANTASY,
	PLOT_FONT_FAMILY_COUNT /**< Number of generic families */
} plot_font_generic_family_t;


/**
 * Font plot flags
 */
typedef enum {
	FONTF_NONE = 0,
	FONTF_ITALIC = 1,
	FONTF_OBLIQUE = 2,
	FONTF_SMALLCAPS = 4,
	/** letter_spacing / word_spacing below are meaningful. Only
	 * font_plot_style_from_css() sets this; the many call sites that fill
	 * a stack plot_font_style_t field by field never touch the two fields,
	 * so without the flag they would read stack garbage. */
	FONTF_SPACING = 8,
} plot_font_flags_t;

/**
 * Font style for plotting
 */
typedef struct plot_font_style {
	/**
	 * Array of pointers to font families.
	 *
	 * May be NULL.  Array is NULL terminated.
	 */
	lwc_string * const * families;
	plot_font_generic_family_t family; /**< Generic family to plot with */
	plot_style_fixed size; /**< Font size, in pt */
	/**
	 * Font size layout measured this run at, in pt, or 0 if unknown.
	 *
	 * Zero everywhere the two are the same thing. It differs only when a
	 * page is drawn at a scale other than 1: layout measures text at the
	 * unscaled size and the redraw asks for `size * scale`, and glyph
	 * advances are whole pixels that do NOT scale linearly -- the hinter
	 * grid-fits each one, so summing them at the scaled size gives a
	 * different total from scaling the sum. On bbc.com at 180% the footer's
	 * copyright sentence drew 41px wider than the box layout had given it
	 * and ran under the link that follows it.
	 *
	 * A plotter that positions glyphs itself uses this to step the pen in
	 * unscaled units and scale each position, so a run ends exactly where
	 * the box it was measured for does.
	 */
	plot_style_fixed unscaled_size;
	int weight; /**< Font weight: value in range [100,900] as per CSS */
	plot_font_flags_t flags; /**< Font flags */
	colour background; /**< Background colour to blend to, if appropriate */
	colour foreground; /**< Colour of text */
	/** CSS letter-spacing, device px added after every glyph (FONTF_SPACING) */
	int letter_spacing;
	/** CSS word-spacing, device px added after every space (FONTF_SPACING) */
	int word_spacing;
} plot_font_style_t;

/**
 * Extra advance CSS letter-spacing and word-spacing put after \a ucs4.
 *
 * Every measurer (width, position, split) and the text plotter add this to
 * the glyph's own advance, so a run is drawn exactly as wide as it was
 * measured.
 */
static inline int plot_font_spacing(const plot_font_style_t *fstyle,
		uint32_t ucs4)
{
	int extra;

	if ((fstyle->flags & FONTF_SPACING) == 0)
		return 0;
	extra = fstyle->letter_spacing;
	if (ucs4 == 0x20 || ucs4 == 0xa0)
		extra += fstyle->word_spacing;
	return extra;
}


/* Darken a colour by taking seven eighths of each channel's intensity */
#define half_darken_colour(c1)						\
	((((7 * (c1 & 0xff00ff)) >> 3) & 0xff00ff) |			\
	 (((7 * (c1 & 0x00ff00)) >> 3) & 0x00ff00))

/* Darken a colour by taking three quarters of each channel's intensity */
#define darken_colour(c1)						\
	((((3 * (c1 & 0xff00ff)) >> 2) & 0xff00ff) |			\
	 (((3 * (c1 & 0x00ff00)) >> 2) & 0x00ff00))

/* Darken a colour by taking nine sixteenths of each channel's intensity */
#define double_darken_colour(c1)					\
	((((9 * (c1 & 0xff00ff)) >> 4) & 0xff00ff) |			\
	 (((9 * (c1 & 0x00ff00)) >> 4) & 0x00ff00))

/* Lighten a colour by taking seven eighths of each channel's intensity
 * and adding a full one eighth intensity */
#define half_lighten_colour(c1)						\
	(((((7 * (c1 & 0xff00ff)) >> 3) + 0x200020) & 0xff00ff) |	\
	 ((((7 * (c1 & 0x00ff00)) >> 3) + 0x002000) & 0x00ff00))

/* Lighten a colour by taking 12/16ths of each channel's intensity
 * and adding a full 4/16ths intensity */
#define lighten_colour(c1)						\
	(((((3 * (c1 & 0xff00ff)) >> 2) + 0x400040) & 0xff00ff) |	\
	 ((((3 * (c1 & 0x00ff00)) >> 2) + 0x004000) & 0x00ff00))

/* Lighten a colour by taking 9/16ths of each channel's intensity
 * and adding a full 7/16ths intensity */
#define double_lighten_colour(c1)					\
	(((((9 * (c1 & 0xff00ff)) >> 4) + 0x700070) & 0xff00ff) |	\
	 ((((9 * (c1 & 0x00ff00)) >> 4) + 0x007000) & 0x00ff00))

/* Blend two colours by taking half the intensity of each channel in the first
 * colour and adding them to half the intensity of each channel in the second
 * colour */
#define blend_colour(c0, c1)						\
	(((((c0 & 0xff00ff) + (c1 & 0xff00ff)) >> 1) & 0xff00ff) |	\
	 ((((c0 & 0x00ff00) + (c1 & 0x00ff00)) >> 1) & 0x00ff00))

/**
 * Obtain the luminance of a colour according to ITU BT.601
 *
 * ITU BT.601 formula is
 * Y = 0.299 R + 0.587 G + 0.114 B
 * actual values are
 * Y = 76/255 R + 150/255 G + 29/255 B
 * Y = 0.298 R + 0.588 G + 0.113 B
 *
 * @note if additional performance is required this could be altered to
 *       Y = 0.375 R + 0.5 G + 0.125 B
 *       with
 *       Y = (R << 1 + R + G << 2 + B) >> 3
 */
#define colour_lightness(c0)						\
	((((c0 & 0x0000ff) *  77) >>  8) +				\
	 (((c0 & 0x00ff00) * 151) >> 16) +				\
	 (((c0 & 0xff0000) *  30) >> 24))

/* Choose either black or white, depending on which is nearest to the
 * percieved lightness of the supplied colour, c0. */
#define colour_to_bw_nearest(c0)					\
	((colour_lightness(c0) > (0xff / 2)) ? 0xffffff : 0x000000)

/* Choose either black or white, depending on which is furthest from the
 * percieved lightness of the supplied colour, c0. */
#define colour_to_bw_furthest(c0)					\
	((colour_lightness(c0) > (0xff / 2)) ? 0x000000 : 0xffffff)

/* Mix two colours according to the proportion given by p, where 0 <= p <= 255
 * p = 0 gives result ==> c1,  p = 255 gives result ==> c0 */
#define mix_colour(c0, c1, p)						\
	((((((c1 & 0xff00ff) * (255 - p)) +				\
	    ((c0 & 0xff00ff) * (      p))   ) >> 8) & 0xff00ff) |	\
	 (((((c1 & 0x00ff00) * (255 - p)) +				\
	    ((c0 & 0x00ff00) * (      p))   ) >> 8) & 0x00ff00))

/* Get the red channel from a colour */
#define red_from_colour(c)						\
	((c      ) & 0xff)

/* Get the green channel from a colour */
#define green_from_colour(c)						\
	((c >>  8) & 0xff)

/* Get the blue channel from a colour */
#define blue_from_colour(c)						\
	((c >> 16) & 0xff)

/* Swap red and blue channels in a colour */
#define colour_rb_swap(c)						\
	(((0x000000ff & c) << 16) |					\
	 ((0x0000ff00 & c)      ) |					\
	 ((0x00ff0000 & c) >> 16))

/** Colour components */
enum plot_colour_component {
	PLOT_COLOUR_COMPONENT_RED,
	PLOT_COLOUR_COMPONENT_GREEN,
	PLOT_COLOUR_COMPONENT_BLUE,
	PLOT_COLOUR_COMPONENT_ALPHA,
};

/**
 * Engorge a particular colour channel.
 *
 * \param[in] col   The colour to engorge a component of.
 * \param[in] dark  Whether col is a dark colour.
 * \param[in] comp  Colour component to engorge.
 */
static inline colour colour_engorge_component(
		colour col,
		bool dark,
		enum plot_colour_component comp)
{
	static const colour msk[PLOT_COLOUR_COMPONENT_ALPHA] = {
		[PLOT_COLOUR_COMPONENT_RED]   = 0x0000ff,
		[PLOT_COLOUR_COMPONENT_GREEN] = 0x00ff00,
		[PLOT_COLOUR_COMPONENT_BLUE]  = 0xff0000,
	};
	colour d = dark ? darken_colour(col) : double_darken_colour(col);
	colour l = dark ? double_lighten_colour(col) : lighten_colour(col);

	assert(comp < PLOT_COLOUR_COMPONENT_ALPHA);

	return (msk[comp] & l) | (~msk[comp] & d);
}


/* global fill styles */
extern plot_style_t *plot_style_fill_white;
extern plot_style_t *plot_style_fill_red;
extern plot_style_t *plot_style_fill_black;


/* Box model debug outline styles for content, padding and margin edges */
extern plot_style_t const * const plot_style_content_edge;
extern plot_style_t const * const plot_style_padding_edge;
extern plot_style_t const * const plot_style_margin_edge;


/* Broken object replacement styles */
extern plot_style_t const * const plot_style_broken_object;
extern plot_font_style_t const * const plot_fstyle_broken_object;


/* other styles */
extern plot_style_t *plot_style_caret;
extern plot_style_t *plot_style_fill_wbasec;
extern plot_style_t *plot_style_fill_darkwbasec;
extern plot_style_t *plot_style_fill_lightwbasec;
extern plot_style_t *plot_style_fill_wblobc;
extern plot_style_t *plot_style_stroke_wblobc;
extern plot_style_t *plot_style_stroke_darkwbasec;
extern plot_style_t *plot_style_stroke_lightwbasec;


/* Default font style */
extern plot_font_style_t const * const plot_style_font;


#endif

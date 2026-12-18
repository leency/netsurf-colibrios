/*
 * This file is part of Libsvgtiny
 * Licensed under the MIT License,
 *                http://opensource.org/licenses/mit-license.php
 * Copyright 2008 James Bursa <james@semichrome.net>
 */

#ifndef SVGTINY_H
#define SVGTINY_H

#include <stdbool.h>

typedef int svgtiny_colour;
#define svgtiny_TRANSPARENT 0x1000000
/* `fill="currentColor"`: the `color` property in force on the element. Held
 * as a sentinel through the cascade and resolved when the shape is emitted,
 * because a presentation attribute is read before the sheet rule that sets
 * `color` (and because it must re-resolve wherever `color` changes). */
#define svgtiny_CURRENT_COLOR 0x3000000
#ifdef __riscos__
#define svgtiny_RGB(r, g, b) ((b) << 16 | (g) << 8 | (r))
#define svgtiny_RED(c) ((c) & 0xff)
#define svgtiny_GREEN(c) (((c) >> 8) & 0xff)
#define svgtiny_BLUE(c) (((c) >> 16) & 0xff)
#else
#define svgtiny_RGB(r, g, b) ((r) << 16 | (g) << 8 | (b))
#define svgtiny_RED(c) (((c) >> 16) & 0xff)
#define svgtiny_GREEN(c) (((c) >> 8) & 0xff)
#define svgtiny_BLUE(c) ((c) & 0xff)
#endif

/** Most `<stop>`s kept from one gradient. Logo artwork runs to five or six;
 * past that the ramp is finer than an icon can show. */
#define SVGTINY_MAX_STOPS 16

/** How the ramp continues outside the [0,1] gradient interval
 * (`spreadMethod`). */
enum svgtiny_gradient_spread {
	SVGTINY_SPREAD_PAD = 0,		/**< the initial value */
	SVGTINY_SPREAD_REFLECT,
	SVGTINY_SPREAD_REPEAT
};

enum svgtiny_gradient_type {
	SVGTINY_GRADIENT_LINEAR = 0,
	SVGTINY_GRADIENT_RADIAL
};

struct svgtiny_gradient_stop {
	float offset;			/**< 0..1 along the ramp */
	svgtiny_colour color;
	unsigned char alpha;		/**< `stop-opacity`, 0..255 */
};

/**
 * A gradient paint, referenced by shapes through the diagram's pool.
 *
 * The geometry is in the gradient's OWN coordinate space; `transform` maps
 * that space into the diagram space the shape paths are in, which is where
 * `objectBoundingBox` units and `gradientTransform` end up. A renderer hands
 * both to its paint server unchanged -- no ramp is baked here, so the shape
 * stays one path and the gradient stays smooth at any size.
 */
struct svgtiny_gradient {
	unsigned char type;		/**< enum svgtiny_gradient_type */
	unsigned char spread;		/**< enum svgtiny_gradient_spread */
	unsigned char stop_count;
	/** Linear: the two ends of the vector. Radial: the centre is
	 * (x0, y0) and the focal point (x1, y1), which SVG defaults to the
	 * centre. */
	float x0, y0, x1, y1;
	float r;			/**< radial radius */
	float transform[6];
	struct svgtiny_gradient_stop stop[SVGTINY_MAX_STOPS];
};

/**
 * A raster image referenced by a shape, as a `<image>` element or through the
 * `<pattern>` that fills it.
 *
 * The bytes are NOT decoded here: libsvgtiny has no image decoders and no
 * fetcher, so the reference is handed to the client exactly as it was written
 * -- in practice a `data:image/png;base64,...` URI, which is what every design
 * tool emits when it flattens a mock-up into an SVG.
 */
struct svgtiny_image {
	char *href;
};

/** Longest `stroke-dasharray` kept, after odd-length lists have been doubled.
 * Real dash patterns are two numbers ("4 2"), occasionally four; sixteen is
 * past the point where a longer list would be visible in an icon. */
#define SVGTINY_MAX_DASHES 16

/** Most clip regions one shape can be under: its own `clip-path`/`mask` plus
 * its ancestors'. Deeper nesting than this is rare enough that dropping the
 * outermost entries is a better trade than a per-shape allocation. */
#define SVGTINY_MAX_CLIPS 6

/** How deep a chain of <use> elements will be followed. A <use> of an
 * ancestor is a legal way to write an infinite loop, and sprite sheets nest
 * one deep at most. */
#define SVGTINY_MAX_USE_DEPTH 4

/**
 * One clip region, in the same DEVICE space as a shape's path.
 *
 * A shape is painted where it falls inside EVERY additive region it carries
 * and outside every subtractive one, so `<clipPath>` becomes one additive
 * entry and a `<mask>`'s black cut-outs become subtractive ones. The path
 * uses the same opcode stream as svgtiny_shape::path.
 */
struct svgtiny_clip {
	float *path;
	unsigned int path_length;
	unsigned char even_odd;	/**< fill rule that decides "inside" */
	unsigned char subtract;	/**< clip to the OUTSIDE of this path */
};

struct svgtiny_shape {
	float *path;
	unsigned int path_length;
	char *text;
	float text_x, text_y;
	svgtiny_colour fill;
	svgtiny_colour stroke;
	int stroke_width;
	/* 0..255 straight alpha for the fill/stroke colour (default 255 =
	 * opaque). Carries CSS/SVG opacity so translucent gradient stops and
	 * fill-opacity composite instead of rendering solid. */
	unsigned char fill_opacity;
	unsigned char stroke_opacity;
	/* True when `fill-rule: evenodd` is in force for this shape. SVG's
	 * initial value is nonzero, and the two only differ where a path's
	 * subpaths overlap -- which is exactly how an icon draws a hole.
	 * ebay.com's notification bell and cart are one `fill-rule="evenodd"`
	 * path each whose outer and inner contours wind the SAME way, so a
	 * nonzero fill paints them as solid blobs. */
	unsigned char fill_even_odd;
	/* `stroke-linecap` (0 butt, 1 round, 2 square) and `stroke-linejoin`
	 * (0 miter, 1 round, 2 bevel), both SVG initial values as 0. A
	 * renderer that draws real joins needs these: icon art routinely sets
	 * `stroke-linecap:round`, and drawing it mitred leaves visible spikes
	 * on every open contour. */
	unsigned char stroke_linecap;
	unsigned char stroke_linejoin;
	/* Text shapes only: the used font size in DEVICE px (the element's
	 * font-size through the current transform), and text-anchor as
	 * 0 = start, 1 = middle, 2 = end. */
	float font_size;
	unsigned char text_anchor;
	/* `stroke-dasharray` / `stroke-dashoffset`, in the same DEVICE units
	 * as stroke_width above (i.e. already through the element's
	 * transform). A count of zero -- the SVG initial value `none` -- means
	 * a solid stroke; anything else is an even-length pattern of
	 * on/off run lengths, SVG's odd-length lists having been doubled at
	 * parse time. */
	float stroke_dash[SVGTINY_MAX_DASHES];
	unsigned char stroke_dash_count;
	float stroke_dash_offset;
	/* Indices into svgtiny_diagram::clip of the regions this shape is
	 * clipped to; zero of them means unclipped. */
	unsigned short clip_idx[SVGTINY_MAX_CLIPS];
	unsigned char clip_count;
	/* Indices into svgtiny_diagram::gradient, or -1 for a flat colour.
	 * When set, the gradient replaces `fill` / `stroke` -- those keep the
	 * ramp's midpoint colour so a renderer with no paint server of its own
	 * still draws something sane. */
	short fill_gradient;
	short stroke_gradient;
	/* Index into svgtiny_diagram::image, or -1 for no raster fill. When
	 * set, the shape is painted by drawing that image into the rectangle
	 * below -- which is in the same DEVICE space as `path`, so a renderer
	 * needs no transform of its own -- and `fill` is transparent.
	 *
	 * A `<pattern>` whose content is one image is how Figma (and every
	 * other design tool) exports a photograph or a screenshot embedded in
	 * a drawing: the artwork is a `<rect fill="url(#pattern0)">` and
	 * everything else in the file is the vector chrome around it. */
	short fill_image;
	float image_x, image_y, image_width, image_height;
};

#define SVGTINY_LINECAP_BUTT    0
#define SVGTINY_LINECAP_ROUND   1
#define SVGTINY_LINECAP_SQUARE  2

#define SVGTINY_LINEJOIN_MITER  0
#define SVGTINY_LINEJOIN_ROUND  1
#define SVGTINY_LINEJOIN_BEVEL  2

#define SVGTINY_TEXT_ANCHOR_START  0
#define SVGTINY_TEXT_ANCHOR_MIDDLE 1
#define SVGTINY_TEXT_ANCHOR_END    2

/** How the viewBox is fitted to the box the diagram is drawn into --
 * the `preserveAspectRatio` attribute of the root <svg>, which is the
 * renderer's business rather than the parser's. */
enum svgtiny_par_fit {
	svgtiny_PAR_MEET,	/**< scale to fit, letterbox (default) */
	svgtiny_PAR_SLICE,	/**< scale to cover, crop */
	svgtiny_PAR_NONE	/**< stretch each axis independently */
};

/** Alignment of the scaled viewBox within the box, per axis. */
enum svgtiny_par_align {
	svgtiny_PAR_MIN,
	svgtiny_PAR_MID,	/**< default */
	svgtiny_PAR_MAX
};

struct svgtiny_diagram {
	int width, height;

	/** Root `preserveAspectRatio`, defaulting to "xMidYMid meet". */
	enum svgtiny_par_fit par_fit;
	enum svgtiny_par_align par_align_x, par_align_y;

	/** True when the root <svg> carried no width/height attributes, so
	 * width/height above are a RATIO derived from the viewBox rather than
	 * an intrinsic size. CSS sizes such an image differently (the default
	 * sizing algorithm falls back to `contain`). */
	bool no_intrinsic_dims;

	/** True when the root <svg> carried neither a width/height pair nor a
	 * usable viewBox, so it has no intrinsic ratio EITHER and width/height
	 * above are just the viewport it was parsed into. CSS then sizes it
	 * from the default object size (300x150) rather than from a ratio. */
	bool no_intrinsic_ratio;

	/** Which axis the missing size was on, for the per-axis half of the
	 * CSS default sizing algorithm: an <svg width="60"> with no height
	 * and no viewBox is 60 CSS px wide and as tall as whatever box it is
	 * drawn into, not a square and not a stretch of both axes. */
	bool no_intrinsic_w, no_intrinsic_h;

	struct svgtiny_shape *shape;
	unsigned int shape_count;
	/** Entries `shape` has room for; shape_count of them are in use.
	 * The array grows geometrically and is shrunk to fit once the parse
	 * is over -- see svgtiny_add_shape(). */
	unsigned int shape_alloc;

	/** Clip regions referenced by shape::clip_idx. Shared, because one
	 * `clip-path` on a <g> clips every shape underneath it. */
	struct svgtiny_clip *clip;
	unsigned int clip_count;
	/** Entries `clip` has room for, as shape_alloc is for `shape`. */
	unsigned int clip_alloc;

	/** Gradient paints referenced by shape::fill_gradient and
	 * ::stroke_gradient. Shared the same way clips are. */
	struct svgtiny_gradient *gradient;
	unsigned int gradient_count;

	/** Raster images referenced by shape::fill_image. Shared, because one
	 * `<pattern>` may fill several shapes. */
	struct svgtiny_image *image;
	unsigned int image_count;

	unsigned short error_line;
	const char *error_message;
};

typedef enum {
	svgtiny_OK,
	svgtiny_OUT_OF_MEMORY,
	svgtiny_LIBDOM_ERROR,
	svgtiny_NOT_SVG,
	svgtiny_SVG_ERROR
} svgtiny_code;

enum {
	svgtiny_PATH_MOVE,
	svgtiny_PATH_CLOSE,
	svgtiny_PATH_LINE,
	svgtiny_PATH_BEZIER
};

struct svgtiny_named_color {
	const char *name;
	svgtiny_colour color;
};


struct svgtiny_diagram *svgtiny_create(void);
svgtiny_code svgtiny_parse(struct svgtiny_diagram *diagram,
		const char *buffer, size_t size, const char *url,
		int width, int height);
void svgtiny_free(struct svgtiny_diagram *svg);

/**
 * Distribute the leftover space along one axis when fitting a diagram.
 *
 * \param align  par_align_x or par_align_y of the diagram
 * \param slack  box size minus scaled diagram size (negative when slicing)
 * \return offset to add to the diagram's origin
 */
float svgtiny_par_offset(enum svgtiny_par_align align, float slack);

#endif

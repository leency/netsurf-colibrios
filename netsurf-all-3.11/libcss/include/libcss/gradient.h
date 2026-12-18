/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 */

#ifndef libcss_gradient_h_
#define libcss_gradient_h_

#ifdef __cplusplus
extern "C"
{
#endif

#include <stdbool.h>
#include <stdint.h>

#include <libcss/errors.h>
#include <libcss/types.h>
#include <libcss/fpmath.h>

/**
 * A <gradient> -- CSS Images 3, section 4.
 *
 * Gradients are values of image-valued properties, not a syntax of their own,
 * and this engine used to treat them as one: a pass over the stylesheet source
 * rewrote them into an opaque url() before the parser saw the sheet. That kept
 * them out of the cascade's way but also out of CSSOM's -- nothing the rewrite
 * did was visible to `CSS.supports()` or `element.style` -- and a textual pass
 * over CSS cannot be made reliable.
 *
 * So a gradient is parsed here, by the grammar, and interned. The computed
 * style carries the index; css_computed_background_gradient() hands the
 * descriptor back. What a client does with it -- rasterise it properly, or
 * approximate it -- is the client's business, but it no longer has to re-parse
 * text to find out what was written.
 */

/** How the gradient line is laid out. */
typedef enum css_gradient_kind {
	CSS_GRADIENT_LINEAR,
	CSS_GRADIENT_RADIAL,
	CSS_GRADIENT_CONIC
} css_gradient_kind;

/** Which corner or side a linear gradient runs towards. */
typedef enum css_gradient_side {
	CSS_GRADIENT_SIDE_NONE,		/**< An explicit angle is given */
	CSS_GRADIENT_SIDE_TOP,
	CSS_GRADIENT_SIDE_RIGHT,
	CSS_GRADIENT_SIDE_BOTTOM,
	CSS_GRADIENT_SIDE_LEFT,
	CSS_GRADIENT_SIDE_TOP_LEFT,
	CSS_GRADIENT_SIDE_TOP_RIGHT,
	CSS_GRADIENT_SIDE_BOTTOM_LEFT,
	CSS_GRADIENT_SIDE_BOTTOM_RIGHT
} css_gradient_side;

/** Radial gradient shape. */
typedef enum css_gradient_shape {
	CSS_GRADIENT_SHAPE_ELLIPSE,
	CSS_GRADIENT_SHAPE_CIRCLE
} css_gradient_shape;

/** Radial gradient extent keyword. */
typedef enum css_gradient_extent {
	CSS_GRADIENT_EXTENT_FARTHEST_CORNER,	/**< The initial value */
	CSS_GRADIENT_EXTENT_CLOSEST_SIDE,
	CSS_GRADIENT_EXTENT_CLOSEST_CORNER,
	CSS_GRADIENT_EXTENT_FARTHEST_SIDE,
	CSS_GRADIENT_EXTENT_LENGTH		/**< size_a/size_b give it */
} css_gradient_extent;

/** One colour stop. */
typedef struct css_gradient_stop {
	/* A colour hint carries no colour of its own: it only says where the
	 * midpoint of the transition around it falls. A renderer that does
	 * not implement hints skips these and is no worse off than one that
	 * never saw them. */
	bool is_hint;
	css_color color;		/**< Resolved colour */
	bool has_position;		/**< A position was written */
	css_fixed position;		/**< Its value */
	css_unit unit;			/**< Its unit; PCT unless a length */
} css_gradient_stop;

/** Bound on the stops kept for one gradient. Well past any real stack. */
#define CSS_GRADIENT_MAX_STOPS 16

/**
 * A parsed gradient.
 *
 * Fields not meaningful for the kind are left at zero.
 */
typedef struct css_gradient {
	css_gradient_kind kind;
	bool repeating;			/**< repeating-*-gradient() */

	/* Linear and conic: the angle, clockwise from "to top". */
	css_fixed angle;		/**< In degrees */
	css_gradient_side side;		/**< Set instead of angle, if given */

	/* Radial and conic: the centre, as a position on each axis. */
	bool has_position;
	css_fixed pos_x;
	css_unit pos_x_unit;
	css_fixed pos_y;
	css_unit pos_y_unit;

	/* Radial only. */
	css_gradient_shape shape;
	css_gradient_extent extent;
	css_fixed size_a;		/**< Horizontal radius, if EXTENT_LENGTH */
	css_unit size_a_unit;
	css_fixed size_b;		/**< Vertical radius */
	css_unit size_b_unit;

	uint32_t n_stops;
	css_gradient_stop stops[CSS_GRADIENT_MAX_STOPS];
} css_gradient;

/**
 * Look an interned gradient up by index
 *
 * \param index     Index, as stored in a computed style. Zero means none.
 * \param gradient  Pointer to location to receive the descriptor. The storage
 *                  belongs to the library and lives until css_fini().
 * \return CSS_OK on success, CSS_BADPARM if the index is not known
 */
css_error css_gradient_get(uint32_t index, const css_gradient **gradient);

#ifdef __cplusplus
}
#endif

#endif

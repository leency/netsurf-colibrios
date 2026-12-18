/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 */

#ifndef libcss_shadow_h_
#define libcss_shadow_h_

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
 * A `box-shadow` value -- CSS Backgrounds 3, section 5.
 *
 * A shadow list is far too big to live in a computed style, and the same list
 * is shared by every element of a design system that uses one elevation, so it
 * is interned exactly as a <gradient> is: the computed style carries a
 * one-based index and css_shadow_get() hands the descriptor back.
 *
 * The lengths are kept as they were written, value and unit, because a
 * computed shadow's lengths are absolute only once a font size is known and
 * that belongs to the client's layout, not here.
 */
typedef struct css_shadow {
	bool inset;		/**< `inset` was written: paint inside the
				 *   padding box rather than outside the
				 *   border box */
	bool has_color;		/**< A colour was written; otherwise the
				 *   shadow takes the element's `color` */
	css_color color;

	css_fixed x;		/**< Horizontal offset */
	css_unit x_unit;
	css_fixed y;		/**< Vertical offset */
	css_unit y_unit;
	css_fixed blur;		/**< Blur radius; never negative */
	css_unit blur_unit;
	css_fixed spread;	/**< Spread distance; may be negative */
	css_unit spread_unit;
} css_shadow;

/** Bound on the shadows kept for one property. Well past any real value. */
#define CSS_SHADOW_MAX 8

/** A comma-separated list of shadows, front-most first. */
typedef struct css_shadow_list {
	uint32_t n_shadows;
	css_shadow shadows[CSS_SHADOW_MAX];
} css_shadow_list;

/**
 * Look an interned shadow list up by index
 *
 * \param index  Index, as stored in a computed style. Zero means `none`.
 * \param list   Pointer to location to receive the descriptor. The storage
 *               belongs to the library and lives until css_fini().
 * \return CSS_OK on success, CSS_BADPARM if the index is not known
 */
css_error css_shadow_get(uint32_t index, const css_shadow_list **list);

#ifdef __cplusplus
}
#endif

#endif

/*
 * Copyright 2009 John-Mark Bell <jmb@netsurf-browser.org>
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

#ifndef NETSURF_CSS_UTILS_H_
#define NETSURF_CSS_UTILS_H_

#include <libcss/libcss.h>

#include "netsurf/css.h"

/** DPI of the screen, in fixed point units */
extern css_fixed nscss_screen_dpi;

/**
 * Is this length only knowable once its containing block is?
 *
 * True for a plain percentage, for the container query inline units, and for
 * the one calc() shape libcss cannot finish on its own -- a length plus one of
 * those, which it hands over under CSS_UNIT_CALC. Layout treats them all the
 * same: none is a definite size until there is something to measure the
 * relative part against.
 *
 * \param unit  Unit of the length
 * \return true if the value depends on the containing block
 */
static inline bool nscss_len_is_relative_to_box(css_unit unit)
{
	return unit == CSS_UNIT_PCT || unit == CSS_UNIT_CALC ||
			unit == CSS_UNIT_CQW || unit == CSS_UNIT_CALC_CQW;
}

/**
 * Does this length measure against the inline axis whatever property it is on?
 *
 * `cqw`/`cqi` are a slice of the query container's INLINE size, so a `height`
 * expressed in them still wants the width. Block-axis call sites ask this
 * before choosing which basis to hand nscss_len2px_pct(); everywhere else the
 * basis is the inline one already.
 *
 * \param unit  Unit of the length
 * \return true if the basis is the inline size regardless of the property
 */
static inline bool nscss_len_basis_is_inline(css_unit unit)
{
	return unit == CSS_UNIT_CQW || unit == CSS_UNIT_CALC_CQW;
}

/**
 * Resolve a computed length to device pixels.
 *
 * Handles all three shapes a length property can hold: an absolute or
 * font/viewport-relative length, a percentage, and a length plus a
 * percentage (`calc(100% - 20px)`). A container query inline unit is a
 * percentage of a different thing; the caller says which by what it passes
 * as \a basis -- see nscss_len_basis_is_inline().
 *
 * \param style  Style the value belongs to
 * \param ctx    Unit conversion context
 * \param value  Computed value
 * \param unit   Computed unit
 * \param basis  What a percentage is of, in device pixels
 * \return the used value, in device pixels
 */
/* nscss_len2px_pct() before its final truncation: the exact device-pixel
 * length as a css_fixed. For callers that must round a PAIR of lengths
 * consistently (two `calc((100% - 688px)/2)` paddings are 154.5 each --
 * floored separately they lose a pixel of the 309 they add up to). */
static inline css_fixed nscss_len2fx_pct(
		const css_computed_style *style,
		const css_unit_ctx *ctx,
		css_fixed value, css_unit unit, int basis)
{
	if (unit == CSS_UNIT_PCT || unit == CSS_UNIT_CQW) {
		/* `value` is already scaled by 1<<CSS_RADIX_POINT, so the
		 * product leaves int32 once |percentage x basis| passes about
		 * two million -- and the wrap keeps whatever sign it lands on.
		 * `transform: translateX(-10000%)`, the usual way to park an
		 * accessibility skip-link off-screen, came out as +17843px on a
		 * 241px box and stretched nike.com's canvas to 18094px wide.
		 * Same arithmetic as FDIV(value * basis, F_100), in 64 bits. */
		int64_t px = ((int64_t) value * (int64_t) basis) / 100;

		if (px > INT32_MAX) {
			px = INT32_MAX;
		} else if (px < INT32_MIN) {
			px = INT32_MIN;
		}

		return (css_fixed) px;
	}

	if (unit == CSS_UNIT_CALC || unit == CSS_UNIT_CALC_CQW) {
		/* Device pixels per CSS pixel. Not simply the DPI ratio:
		 * css_unit_len2device_px() rounds it to a whole number of
		 * device pixels, so at this port's 90 dpi it comes out as 1
		 * and CSS pixels and device pixels coincide. */
		css_fixed px_scale = css_unit_len2device_px(style, ctx,
				F_1, CSS_UNIT_PX);
		css_fixed basis_expr = INTTOFIX(basis);
		css_fixed result = 0;

		/* The expression is in CSS pixels and the basis layout hands
		 * us is in device ones, so put the basis in the expression's
		 * terms, resolve, and scale the whole answer back. */
		if (px_scale != F_1 && px_scale != 0) {
			basis_expr = FDIV(basis_expr, px_scale);
		}

		if (css_unit_calc_resolve(value, basis_expr, &result) !=
				CSS_OK) {
			return 0;
		}

		if (px_scale != F_1 && px_scale != 0) {
			result = FMUL(result, px_scale);
		}

		return result;
	}

	return css_unit_len2device_px(style, ctx, value, unit);
}

/**
 * A computed length as an integer number of device pixels.
 *
 * `FIXTOINT()` is an arithmetic shift -- floor() -- and libcss's 22.10 fixed
 * point holds almost no authored fraction exactly: `0.2em` against a 20px
 * font arrives as 4.00390625. Floored, that is `4` one way round and **-5**
 * the other, so every negative length landed a pixel further from zero than
 * its positive twin, on every page, for every property that takes one.
 *
 * acid3 is where it became visible. Its `body { margin: -0.2em 0 0 -0.2em }`
 * put the body one pixel up and left of the geometry the rest of the page is
 * measured against, so the red 20x20 square the body's background paints at
 * `99.8392283% 1px` stayed one pixel proud of the white Ahem block that
 * `map::after` places to cover it exactly -- a red L along the top and left
 * of a mark no correct rendering shows at all.
 *
 * Truncation TOWARDS ZERO rather than rounding to nearest: that is the change
 * that makes `-x` lay out like `x` while moving no positive length anywhere.
 * Rounding to nearest would be defensible too, and would shift every
 * fractional length on every page -- a different change, for a different day.
 *
 * \param len  Length in device-pixel fixed point (css_unit_len2device_px)
 * \return the same length in whole pixels
 */
static inline int nscss_px_trunc(css_fixed len)
{
	/* Truncate, but not across the representation error of the fixed
	 * point format itself: 1.1em of 20px is 21.992 in 22.10, not 22, and
	 * plain truncation turned `left: 1.1em` into 21px (WPT CSS2
	 * line-height-002 and friends are built on such offsets). Anything
	 * within 1/64px of the next whole pixel -- Chrome's LayoutUnit -- is
	 * taken as that pixel. */
	const css_fixed eps = (1 << CSS_RADIX_POINT) / 64;

	/* In 64 bits: libcss saturates a huge length to INT_MAX (Monaco's
	 * `lines-content` is 16777216px), and `+ eps` wrapped it negative,
	 * so the box came out 0x0 and all the editor text was clipped. */
	int64_t l = len;

	return (int) ((l < 0) ? -((-l + eps) >> CSS_RADIX_POINT) :
			((l + eps) >> CSS_RADIX_POINT));
}

static inline int nscss_len2px_pct(
		const css_computed_style *style,
		const css_unit_ctx *ctx,
		css_fixed value, css_unit unit, int basis)
{
	return nscss_px_trunc(nscss_len2fx_pct(style, ctx, value, unit,
			basis));
}

/**
 * nscss_len2px_pct(), but a length the author asked for never becomes zero.
 *
 * Everything that becomes a size floors (see nscss_len2px_pct_round), which
 * turns any sub-pixel length into nothing at all. That is not what a browser
 * does: Chrome keeps a LayoutUnit of 1/64px and paints the hairline, so a
 * `width: 0.0625rem` divider is a visible line there and an invisible box
 * here -- and the difference bites this port in particular, because 1rem is
 * 14.666px rather than 16, so every rule an author wrote as 1/16rem lands
 * BELOW one pixel instead of exactly on it. ibm.com's masthead separates its
 * logo from the nav with `width:.0625rem;height:1.5rem;background:#e0e0e0`,
 * which came out 0px wide and simply was not there.
 *
 * Only a positive result is lifted, and only to one pixel: a percentage of a
 * zero basis, a calc() that resolves to zero and an explicit `0` all stay
 * zero, since it is the author asking for nothing rather than the arithmetic
 * losing it.
 */
static inline int nscss_len2px_pct_min1(
		const css_computed_style *style,
		const css_unit_ctx *ctx,
		css_fixed value, css_unit unit, int basis)
{
	css_fixed fx = nscss_len2fx_pct(style, ctx, value, unit, basis);
	int px = nscss_px_trunc(fx);

	if (px == 0 && fx > 0) {
		px = 1;
	}

	return px;
}

/**
 * Round a fixed-point pixel count to the nearest integer, halves away
 * from zero. FIXTOINT is an arithmetic shift, i.e. floor.
 */
static inline int nscss_px_round(css_fixed px)
{
	const css_fixed half = 1 << (CSS_RADIX_POINT - 1);

	int64_t p = px;

	if (p < 0)
		return (int) -((-p + half) >> CSS_RADIX_POINT);
	return (int) ((p + half) >> CSS_RADIX_POINT);
}

/**
 * nscss_len2px_pct, but rounding to the NEAREST device pixel.
 *
 * Everything that becomes a size truncates, deliberately: three 33.4%
 * columns that each rounded up would overflow their row. This is for the
 * places where the value is neither a size nor something another value has
 * to cancel against -- a background-position within its own tile, a border
 * thickness -- and half a pixel of drift is worse than a rounded one.
 *
 * NOT for box positioning. `left`/`top`/`right`/`bottom` deliberately use
 * the truncating nscss_len2px_pct(), because they have to cancel exactly
 * against a negative margin resolved the same way: see the comment in
 * layout_compute_offsets(), and cnn.com's full-bleed "More from CNN" band.
 */
static inline int nscss_len2px_pct_round(
		const css_computed_style *style,
		const css_unit_ctx *ctx,
		css_fixed value, css_unit unit, int basis)
{
	if (unit == CSS_UNIT_PCT || unit == CSS_UNIT_CQW) {
		return nscss_px_round(nscss_len2fx_pct(style, ctx, value,
				unit, basis));
	}

	if (unit == CSS_UNIT_CALC || unit == CSS_UNIT_CALC_CQW) {
		css_fixed px_scale = css_unit_len2device_px(style, ctx,
				F_1, CSS_UNIT_PX);
		css_fixed basis_expr = INTTOFIX(basis);
		css_fixed result = 0;

		if (px_scale != F_1 && px_scale != 0) {
			basis_expr = FDIV(basis_expr, px_scale);
		}

		if (css_unit_calc_resolve(value, basis_expr, &result) !=
				CSS_OK) {
			return 0;
		}

		if (px_scale != F_1 && px_scale != 0) {
			result = FMUL(result, px_scale);
		}

		return nscss_px_round(result);
	}

	return nscss_px_round(css_unit_len2device_px(style, ctx, value, unit));
}

/**
 * Temporary helper wrappers for for libcss computed style getter, while
 * we don't support all values of display.
 */
static inline uint8_t ns_computed_display(
		const css_computed_style *style, bool root)
{
	uint8_t value = css_computed_display(style, root);

	switch (value) {
	case CSS_DISPLAY_CONTENTS:
		/* box_construct handles display:contents specially (child
		 * promotion); anywhere else treat it as block so the box_map
		 * lookup stays in range. */
		return CSS_DISPLAY_BLOCK;

	default:
		break;
	}

	return value;
}

/**
 * Temporary helper wrappers for for libcss computed style getter, while
 * we don't support all values of display.
 */
static inline uint8_t ns_computed_display_static(
		const css_computed_style *style)
{
	uint8_t value = css_computed_display_static(style);

	switch (value) {
	case CSS_DISPLAY_CONTENTS:
		return CSS_DISPLAY_BLOCK;

	default:
		break;
	}

	return value;
}

static inline uint8_t ns_computed_min_height(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	uint8_t value = css_computed_min_height(style, length, unit);

	if (value == CSS_MIN_HEIGHT_AUTO) {
		value = CSS_MIN_HEIGHT_SET;
		*length = 0;
		*unit = CSS_UNIT_PX;
	}

	return value;
}


static inline uint8_t ns_computed_min_width(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit)
{
	uint8_t value = css_computed_min_width(style, length, unit);

	if (value == CSS_MIN_WIDTH_AUTO) {
		value = CSS_MIN_WIDTH_SET;
		*length = 0;
		*unit = CSS_UNIT_PX;
	}

	return value;
}

#endif

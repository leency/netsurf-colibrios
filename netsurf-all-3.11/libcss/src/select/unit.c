/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 *
 * Copyright 2021 Michael Drake <tlsa@netsurf-browser.org>
 */

#include <libcss/stylesheet.h>

#include "utils/utils.h"

#include "propget.h"
#include "unit.h"

/* Documented in libcss/unit.h. */
css_fixed css_unit_cq_basis;
uint32_t css_unit_cq_font_hits;

/**
 * Map viewport-relative length units to either vh or vw.
 *
 * Non-viewport-relative units are unchanged.
 *
 * \param[in] style            Reference style.
 * \param[in] viewport_height  Viewport height in px.
 * \param[in] viewport_width   Viewport width in px.
 * \param[in] unit             Unit to map.
 * \return the mapped unit.
 */
static inline css_unit css_unit__map_viewport_units(
		const css_computed_style *style,
		const css_fixed viewport_height,
		const css_fixed viewport_width,
		const css_unit unit)
{
	switch (unit) {
	case CSS_UNIT_CQW:
		/* Container query units are not lengths: layout resolves them
		 * against the query container. Anything that reaches here
		 * wanted an absolute length regardless -- font-size,
		 * border-width, a term inside an already-collapsed expression
		 * -- and for those the viewport is the only definite basis
		 * available, which is what they used to get throughout. */
		return CSS_UNIT_VW;

	case CSS_UNIT_VI:
		return (style != NULL && get_writing_mode(style) !=
				CSS_WRITING_MODE_HORIZONTAL_TB) ?
				CSS_UNIT_VH : CSS_UNIT_VW;

	case CSS_UNIT_VB:
		return (style != NULL && get_writing_mode(style) !=
				CSS_WRITING_MODE_HORIZONTAL_TB) ?
				CSS_UNIT_VW : CSS_UNIT_VH;

	case CSS_UNIT_VMIN:
		return (viewport_height < viewport_width) ?
				CSS_UNIT_VH : CSS_UNIT_VW;

	case CSS_UNIT_VMAX:
		return (viewport_height > viewport_width) ?
				CSS_UNIT_VH : CSS_UNIT_VW;

	default:
		return unit;
	}
}

/**
 * Convert an absolute length to points (pt).
 *
 * \param[in] style            Style to get font-size from, or NULL.
 * \param[in] viewport_height  Client viewport height.
 * \param[in] viewport_width   Client viewport width.
 * \param[in] length           Length to convert.
 * \param[in] unit             Current unit of length.
 * \return length in points (pt).
 */
static inline css_fixed css_unit__absolute_len2pt(
		const css_computed_style *style,
		const css_fixed viewport_height,
		const css_fixed viewport_width,
		const css_fixed length,
		const css_unit unit)
{
	/* Length must not be relative */
	assert(unit != CSS_UNIT_EM &&
	       unit != CSS_UNIT_EX &&
	       unit != CSS_UNIT_CH &&
	       unit != CSS_UNIT_REM);

	switch (css_unit__map_viewport_units(style,
			viewport_height,
			viewport_width,
			unit)) {
	case CSS_UNIT_PX:
		return FDIV(FMUL(length, F_72), F_96);

	case CSS_UNIT_IN:
		return FMUL(length, F_72);

	case CSS_UNIT_CM:
		return FMUL(length, FDIV(F_72, FLTTOFIX(2.54)));

	case CSS_UNIT_MM:
		return FMUL(length, FDIV(F_72, FLTTOFIX(25.4)));

	case CSS_UNIT_Q:
		return FMUL(length, FDIV(F_72, FLTTOFIX(101.6)));

	case CSS_UNIT_PT:
		return length;

	case CSS_UNIT_PC:
		return FMUL(length, INTTOFIX(12));

	case CSS_UNIT_VH:
		return FDIV(FMUL(FDIV(FMUL(length, viewport_height), F_100),
				F_72), F_96);

	case CSS_UNIT_VW:
		return FDIV(FMUL(FDIV(FMUL(length, viewport_width), F_100),
				F_72), F_96);

	default:
		return 0;
	}
}

/* Exported function, documented in libcss/unit.h. */
css_fixed css_unit_font_size_len2pt(
		const css_computed_style *style,
		const css_unit_ctx *ctx,
		const css_fixed length,
		const css_unit unit)
{
	return css_unit__absolute_len2pt(
			style,
			ctx->viewport_height,
			ctx->viewport_width,
			length,
			unit);
}

/**
 * Get font size from a style in CSS pixels.
 *
 * The style should have font size in absolute units.
 *
 * \param[in] style              Style to get font-size from, or NULL.
 * \param[in] font_size_default  Client font size for NULL style.
 * \param[in] font_size_minimum  Client minimum font size clamp.
 * \param[in] viewport_height    Client viewport height.
 * \param[in] viewport_width     Client viewport width.
 * \return font-size in CSS pixels.
 */
static inline css_fixed css_unit__font_size_px(
		const css_computed_style *style,
		const css_fixed font_size_default,
		const css_fixed font_size_minimum,
		const css_fixed viewport_height,
		const css_fixed viewport_width)
{
	css_fixed font_length = 0;
	css_unit font_unit = CSS_UNIT_PT;

	if (style == NULL) {
		return font_size_default;
	}

	get_font_size(style, &font_length, &font_unit);

	if (font_unit != CSS_UNIT_PX) {
		font_length = css_unit__absolute_len2pt(style,
				viewport_height,
				viewport_width,
				font_length,
				font_unit);

		/* Convert from pt to CSS pixels.*/
		font_length = FDIV(FMUL(font_length, F_96), F_72);
	}

	/* Clamp to configured minimum.  A computed size of exactly zero is
	 * a deliberate "hide this text" idiom (e.g. an icon span whose
	 * character content is replaced by a background image), so it is
	 * exempt from the clamp, as in other browsers. */
	if (font_length != 0 && font_length < font_size_minimum) {
		font_length = font_size_minimum;
	}

	return font_length;
}

/**
 * Get the number of CSS pixels for a given unit.
 *
 * \param[in] measure            Client callback for font measuring.
 * \param[in] ref_style          Reference style.  (Element or parent, or NULL).
 * \param[in] root_style         Root element style or NULL.
 * \param[in] font_size_default  Client default font size in CSS pixels.
 * \param[in] font_size_minimum  Client minimum font size in CSS pixels.
 * \param[in] viewport_height    Viewport height in CSS pixels.
 * \param[in] viewport_width     Viewport width in CSS pixels.
 * \param[in] unit               The unit to convert from.
 * \param[in] pw                 Client private word for measure callback.
 * \return Number of CSS pixels equivalent to the given unit.
 */
static inline css_fixed css_unit__px_per_unit(
		const css_unit_len_measure measure,
		const css_computed_style *ref_style,
		const css_computed_style *root_style,
		const css_fixed font_size_default,
		const css_fixed font_size_minimum,
		const css_fixed viewport_height,
		const css_fixed viewport_width,
		const css_unit unit,
		void *pw)
{
	switch (css_unit__map_viewport_units(
			ref_style,
			viewport_height,
			viewport_width,
			unit)) {
	case CSS_UNIT_EM:
		return css_unit__font_size_px(
				ref_style,
				font_size_default,
				font_size_minimum,
				viewport_height,
				viewport_width);

	case CSS_UNIT_EX:
		if (measure != NULL) {
			return measure(pw, ref_style, CSS_UNIT_EX);
		}
		return FMUL(css_unit__font_size_px(
				ref_style,
				font_size_default,
				font_size_minimum,
				viewport_height,
				viewport_width), FLTTOFIX(0.6));

	case CSS_UNIT_CH:
		if (measure != NULL) {
			return measure(pw, ref_style, CSS_UNIT_CH);
		}
		return FMUL(css_unit__font_size_px(
				ref_style,
				font_size_default,
				font_size_minimum,
				viewport_height,
				viewport_width), FLTTOFIX(0.4));

	case CSS_UNIT_LH:
		/* One line box of the element's own `line-height`. Only the
		 * client can resolve it: `normal` is a font metric, and a
		 * number or percentage multiplies the used font size, which
		 * is the client's business too (the same reasoning as `ch`
		 * above). Without a measurer, 1.3em -- the flat factor the
		 * layout falls back to for `normal`.
		 *
		 * Falling into the `default: return 0` below is what made
		 * chatgpt.com's composer 1px tall: its textarea is
		 * `height: 1lh`, which resolved to zero, and the textarea
		 * then showed scrollbars around a sliver of a line. */
		if (measure != NULL) {
			return measure(pw, ref_style, CSS_UNIT_LH);
		}
		return FMUL(css_unit__font_size_px(
				ref_style,
				font_size_default,
				font_size_minimum,
				viewport_height,
				viewport_width), FLTTOFIX(1.3));

	case CSS_UNIT_PX:
		return F_1;

	case CSS_UNIT_IN:
		return F_96;

	case CSS_UNIT_CM:
		return FDIV(F_96, FLTTOFIX(2.54));

	case CSS_UNIT_MM:
		return FDIV(F_96, FLTTOFIX(25.4));

	case CSS_UNIT_Q:
		return FDIV(F_96, FLTTOFIX(101.6));

	case CSS_UNIT_PT:
		return FDIV(F_96, F_72);

	case CSS_UNIT_PC:
		return FDIV(F_96, INTTOFIX(6));

	case CSS_UNIT_REM:
		/* No minimum-size clamp on the root reference. The clamp is a
		 * legibility floor for rendered text; `rem` is a plain length
		 * unit, and clamping it silently inflates every padding,
		 * margin and height expressed in rem.
		 *
		 * It bites exactly the sites that need it least: the
		 * `html { font-size: 62.5% }` idiom puts the root at 10px,
		 * below any sane minimum, so on this port (11pt default ->
		 * 9.17px root, 8.5pt minimum -> 11.33px) every rem length came
		 * out 1.2x too big while `font-size: Nrem` -- which does not
		 * take this path -- was correct. webkit.org's hero grew a
		 * 45rem top padding of 495px instead of 412px. */
		return css_unit__font_size_px(
				root_style,
				font_size_default,
				0,
				viewport_height,
				viewport_width);

	case CSS_UNIT_VH:
		return FDIV(viewport_height, F_100);

	case CSS_UNIT_VW:
		return FDIV(viewport_width, F_100);

	default:
		return 0;
	}
}

/**
 * Resolve a viewport-relative length to CSS pixels, exactly.
 *
 * Every other unit is worth a fixed number of pixels, so the conversions
 * below round that per-unit figure to a whole pixel before multiplying (a
 * `1px` border must not come out fractional). A viewport unit is a
 * PERCENTAGE of the viewport, so its per-unit figure is 1/100th of a
 * viewport axis and rounding it to a whole pixel quantises the answer to
 * 100px steps: at a 997x644 viewport, 9.97px/vw rounds to 10 and 6.44px/vh
 * to 6, so `100vw` lays out as 1000 and `100vh` as 600. That is what made
 * the CSS viewport disagree with window.innerWidth/innerHeight, which read
 * the same measurement unrounded.
 *
 * Multiply first and divide by 100 last: FDIV(644, 100) alone is already a
 * hair under 6.44, and 100 of those truncate to 643px.
 *
 * \param[in]  style     Reference style (for the writing mode vi/vb follow).
 * \param[in]  ctx       Unit conversion context.
 * \param[in]  length    Length to convert.
 * \param[in]  unit      Unit the length is in.
 * \param[out] px_out    Updated with the length in CSS pixels, if viewport.
 * \return true if the unit was viewport-relative and px_out was written.
 */
static inline bool css_unit__viewport_len2css_px(
		const css_computed_style *style,
		const css_unit_ctx *ctx,
		const css_fixed length,
		const css_unit unit,
		css_fixed *px_out)
{
	switch (css_unit__map_viewport_units(style,
			ctx->viewport_height,
			ctx->viewport_width,
			unit)) {
	case CSS_UNIT_VH:
		*px_out = FDIV(FMUL(length, ctx->viewport_height), F_100);
		return true;

	case CSS_UNIT_VW:
		*px_out = FDIV(FMUL(length, ctx->viewport_width), F_100);
		return true;

	default:
		return false;
	}
}

/* Exported function, documented in unit.h. */
/**
 * Exact CSS-pixel length of a physical unit (in, cm, mm, Q, pt, pc).
 *
 * Done in floating point from the unit's rational factor: 4/3 or 96/25.4 in
 * the 10-bit fixed format comes out a hair short, so 72pt truncated to 95px
 * and 25.4mm to 95px where both are exactly the 96px inch.
 *
 * \return true if \a unit is physical and \a px_out was set.
 */
static bool css_unit__physical_len2css_px(css_fixed length, css_unit unit,
		css_fixed *px_out)
{
	double f;

	switch (unit) {
	case CSS_UNIT_IN: f = 96.0; break;
	case CSS_UNIT_CM: f = 96.0 / 2.54; break;
	case CSS_UNIT_MM: f = 96.0 / 25.4; break;
	case CSS_UNIT_Q:  f = 96.0 / 101.6; break;
	case CSS_UNIT_PT: f = 96.0 / 72.0; break;
	case CSS_UNIT_PC: f = 16.0; break;
	default: return false;
	}
	/* To the NEAREST whole pixel: every caller truncates what it gets,
	 * and 1cm is 37.8px -- truncated to 37 where Chrome paints 38, so a
	 * `padding-left: 1cm` came up a pixel short of a 38px box (WPT
	 * padding-left-036). calc() uses the _precise variant and keeps the
	 * fraction. */
	{
		double px = (double) length * f / (1 << CSS_RADIX_POINT);
		long whole = (long) (px + (px >= 0 ? 0.5 : -0.5));

		*px_out = (css_fixed) (whole * (1 << CSS_RADIX_POINT));
	}
	return true;
}


css_fixed css_unit_len2px_mq(
		const css_unit_ctx *ctx,
		const css_fixed length,
		const css_unit unit)
{
	css_fixed viewport_px;
	css_fixed px_per_unit;

	/* `(min-width: 50vw)` is worth exactly half the viewport. */
	if (css_unit__viewport_len2css_px(NULL, ctx, length, unit,
			&viewport_px)) {
		return viewport_px;
	}

	/* In the media query context there is no reference or root element
	 * style, so these are hard-coded to NULL.
	 *
	 * The font-relative units are hard-coded too. Media Queries 4 s1.3 says
	 * they resolve against the INITIAL value of font-size -- never against
	 * anything a declaration produced -- and the initial value every
	 * responsive stylesheet in the wild is written for is 16px: Tailwind's
	 * `lg` is 64rem meaning 1024px, and so is everyone else's.
	 *
	 * Passing this port's default font size instead (11pt = 14.67px) made
	 * 64rem worth 938px, so a 997px window took the DESKTOP branch of every
	 * such breakpoint while Chrome took the mobile one. On paypal.com's
	 * "All in the PayPal app" panel that swapped the whole subtree: the
	 * black `button-type-primary` pill is in the `-row-mobile` row, and the
	 * desktop row it showed instead holds a 118px QR block over a
	 * transparent `button-type-tertiary` link -- reported as "the button
	 * lost its background and there is a gap above it".
	 *
	 * The user's font-size preference still sizes text; it just no longer
	 * decides which layout a site serves. nscss's @media pre-processor
	 * sizes a rem the same way (see CP_MQ_FONT_PX in css/customprops.c) --
	 * the two MUST agree or the pruner deletes blocks libcss wants. */
	px_per_unit = css_unit__px_per_unit(
			ctx->measure,
			NULL,
			NULL,
			INTTOFIX(16),
			0,
			ctx->viewport_height,
			ctx->viewport_width,
			unit,
			ctx->pw);

	/* Physical units are exact multiples of the CSS pixel (1pt = 4/3px,
	 * 1mm = 96/25.4px): rounding THEIR per-unit figure to a whole pixel
	 * made 72pt come out as 72px and 25.4mm as 101px instead of the 96px
	 * of the inch they both are (WPT CSS2 height-017, min-height-050 and
	 * friends). Only the font-relative units keep the whole-pixel step. */
	{
		css_fixed exact;

		if (css_unit__physical_len2css_px(length, unit, &exact))
			return css_unit_css2device_px(exact, ctx->device_dpi);
	}

	/* Ensure we round px_per_unit to the nearest whole number of pixels:
	 * the use of FIXTOINT() below will truncate. */
	px_per_unit += F_0_5;

	/* Calculate total number of pixels */
	return FMUL(length, TRUNCATEFIX(px_per_unit));
}

/* Exported function, documented in libcss/unit.h. */
css_fixed css_unit_len2css_px(
		const css_computed_style *style,
		const css_unit_ctx *ctx,
		const css_fixed length,
		const css_unit unit)
{
	css_fixed viewport_px;
	css_fixed px_per_unit;

	if (css_unit__viewport_len2css_px(style, ctx, length, unit,
			&viewport_px)) {
		return viewport_px;
	}

	px_per_unit = css_unit__px_per_unit(
			ctx->measure,
			style,
			ctx->root_style,
			ctx->font_size_default,
			ctx->font_size_minimum,
			ctx->viewport_height,
			ctx->viewport_width,
			unit,
			ctx->pw);

	/* Physical units are exact multiples of the CSS pixel (1pt = 4/3px,
	 * 1mm = 96/25.4px): rounding THEIR per-unit figure to a whole pixel
	 * made 72pt come out as 72px and 25.4mm as 101px instead of the 96px
	 * of the inch they both are (WPT CSS2 height-017, min-height-050 and
	 * friends). Only the font-relative units keep the whole-pixel step. */
	{
		css_fixed exact;

		if (css_unit__physical_len2css_px(length, unit, &exact))
			return exact;
	}

	/* Ensure we round px_per_unit to the nearest whole number of pixels:
	 * the use of FIXTOINT() below will truncate. */
	px_per_unit += F_0_5;

	/* Calculate total number of pixels */
	return FMUL(length, TRUNCATEFIX(px_per_unit));
}

/* Exported function, documented in select/unit.h. */
css_fixed css_unit_len2css_px_precise(
		const css_computed_style *style,
		const css_unit_ctx *ctx,
		const css_fixed length,
		const css_unit unit)
{
	css_fixed viewport_px;
	css_fixed px_per_unit;

	/* Viewport units are exact here as everywhere else. */
	if (css_unit__viewport_len2css_px(style, ctx, length, unit,
			&viewport_px)) {
		return viewport_px;
	}

	px_per_unit = css_unit__px_per_unit(
			ctx->measure,
			style,
			ctx->root_style,
			ctx->font_size_default,
			ctx->font_size_minimum,
			ctx->viewport_height,
			ctx->viewport_width,
			unit,
			ctx->pw);

	/* No whole-pixel rounding of px_per_unit here: inside calc() the
	 * fraction of an em or a pt matters too -- the expression is summed
	 * before anything is committed to a used value. */
	return FMUL(length, px_per_unit);
}

/* Exported function, documented in libcss/unit.h. */
css_fixed css_unit_len2device_px(
		const css_computed_style *style,
		const css_unit_ctx *ctx,
		const css_fixed length,
		const css_unit unit)
{
	css_fixed viewport_px;
	css_fixed px_per_unit;

	/* Scale the whole viewport length, not the per-unit figure: it is a
	 * fraction of a pixel per unit and rounding it quantises `100vh` to
	 * the nearest 100 device pixels (see css_unit__viewport_len2css_px). */
	if (css_unit__viewport_len2css_px(style, ctx, length, unit,
			&viewport_px)) {
		return css_unit_css2device_px(viewport_px, ctx->device_dpi);
	}

	px_per_unit = css_unit__px_per_unit(
			ctx->measure,
			style,
			ctx->root_style,
			ctx->font_size_default,
			ctx->font_size_minimum,
			ctx->viewport_height,
			ctx->viewport_width,
			unit,
			ctx->pw);

	px_per_unit = css_unit_css2device_px(px_per_unit, ctx->device_dpi);

	/* Physical units are exact multiples of the CSS pixel (1pt = 4/3px,
	 * 1mm = 96/25.4px): rounding THEIR per-unit figure to a whole pixel
	 * made 72pt come out as 72px and 25.4mm as 101px instead of the 96px
	 * of the inch they both are (WPT CSS2 height-017, min-height-050 and
	 * friends). Only the font-relative units keep the whole-pixel step. */
	{
		css_fixed exact;

		if (css_unit__physical_len2css_px(length, unit, &exact))
			return css_unit_css2device_px(exact, ctx->device_dpi);
	}

	/* Ensure we round px_per_unit to the nearest whole number of pixels:
	 * the use of FIXTOINT() below will truncate. */
	px_per_unit += F_0_5;

	/* Calculate total number of pixels */
	return FMUL(length, TRUNCATEFIX(px_per_unit));
}

/**
 * Get font size from a computed style.
 *
 * The computed style will have font-size with an absolute unit.
 * If no computed style is given, the client default font-size will be returned.
 *
 * \param[in] style              Reference style.  (Element or parent, or NULL).
 * \param[in] font_size_default  Client default font size in CSS pixels.
 * \return The font size in absolute units.
 */
static inline css_hint_length css_unit__get_font_size(
		const css_computed_style *style,
		css_fixed font_size_default)
{
	css_hint_length size = {
		.value = font_size_default,
		.unit = CSS_UNIT_PX,
	};

	if (style != NULL) {
		enum css_font_size_e status = get_font_size(style,
				&size.value,
				&size.unit);

		UNUSED(status);

		/* The font size must be absolute. */
		assert(status == CSS_FONT_SIZE_DIMENSION);
		assert(size.unit != CSS_UNIT_EM);
		assert(size.unit != CSS_UNIT_EX);
		assert(size.unit != CSS_UNIT_PCT);
	}

	return size;
}

/* Exported function, documented in unit.h. */
css_error css_unit_compute_absolute_font_size(
		const css_hint_length *ref_length,
		const css_computed_style *root_style,
		css_fixed font_size_default,
		css_hint *size)
{
	css_hint_length ref_len = {
		.value = font_size_default,
		.unit = CSS_UNIT_PX,
	};

	if (ref_length != NULL) {
		/* Must be absolute. */
		assert(ref_length->unit != CSS_UNIT_EM);
		assert(ref_length->unit != CSS_UNIT_EX);
		assert(ref_length->unit != CSS_UNIT_PCT);

		ref_len = *ref_length;
	}

	assert(size->status != CSS_FONT_SIZE_INHERIT);

	switch (size->status) {
	case CSS_FONT_SIZE_XX_SMALL: /* Fall-through. */
	case CSS_FONT_SIZE_X_SMALL:  /* Fall-through. */
	case CSS_FONT_SIZE_SMALL:    /* Fall-through. */
	case CSS_FONT_SIZE_MEDIUM:   /* Fall-through. */
	case CSS_FONT_SIZE_LARGE:    /* Fall-through. */
	case CSS_FONT_SIZE_X_LARGE:  /* Fall-through. */
	case CSS_FONT_SIZE_XX_LARGE:
	{
		static const css_fixed factors[CSS_FONT_SIZE_XX_LARGE] = {
			[CSS_FONT_SIZE_XX_SMALL - 1] = FLTTOFIX(0.5625),
			[CSS_FONT_SIZE_X_SMALL  - 1] = FLTTOFIX(0.6250),
			[CSS_FONT_SIZE_SMALL    - 1] = FLTTOFIX(0.8125),
			[CSS_FONT_SIZE_MEDIUM   - 1] = FLTTOFIX(1.0000),
			[CSS_FONT_SIZE_LARGE    - 1] = FLTTOFIX(1.1250),
			[CSS_FONT_SIZE_X_LARGE  - 1] = FLTTOFIX(1.5000),
			[CSS_FONT_SIZE_XX_LARGE - 1] = FLTTOFIX(2.0000),
		};
		assert(CSS_FONT_SIZE_INHERIT  == 0);
		assert(CSS_FONT_SIZE_XX_SMALL == 1);

		size->data.length.value = FMUL(factors[size->status - 1],
				font_size_default);
		size->data.length.unit = CSS_UNIT_PX;
		size->status = CSS_FONT_SIZE_DIMENSION;
		break;
	}
	case CSS_FONT_SIZE_LARGER:
		size->data.length.value = FMUL(ref_len.value, FLTTOFIX(1.2));
		size->data.length.unit = ref_len.unit;
		size->status = CSS_FONT_SIZE_DIMENSION;
		break;

	case CSS_FONT_SIZE_SMALLER:
		size->data.length.value = FDIV(ref_len.value, FLTTOFIX(1.2));
		size->data.length.unit = ref_len.unit;
		size->status = CSS_FONT_SIZE_DIMENSION;
		break;

	case CSS_FONT_SIZE_DIMENSION:
		/* Convert any relative units to absolute. */
		switch (size->data.length.unit) {
		case CSS_UNIT_PCT:
			size->data.length.value = FDIV(FMUL(
					size->data.length.value,
					ref_len.value), INTTOFIX(100));
			size->data.length.unit = ref_len.unit;
			break;

		case CSS_UNIT_EM: /* Fall-through */
		case CSS_UNIT_EX: /* Fall-through */
		case CSS_UNIT_CH:
			/* Parent relative units. */
			size->data.length.value = FMUL(
					size->data.length.value, ref_len.value);

			switch (size->data.length.unit) {
			case CSS_UNIT_EX:
				size->data.length.value = FMUL(
						size->data.length.value,
						FLTTOFIX(0.6));
				break;

			case CSS_UNIT_CH:
				size->data.length.value = FMUL(
						size->data.length.value,
						FLTTOFIX(0.4));
				break;

			default:
				break;
			}
			size->data.length.unit = ref_len.unit;
			break;

		case CSS_UNIT_REM:
			/* Root element relative units. */
			ref_len = css_unit__get_font_size(root_style,
					font_size_default);

			size->data.length.unit = ref_len.unit;
			size->data.length.value = FMUL(
					size->data.length.value, ref_len.value);
			break;

		default:
			break;
		}
	default:
		break;
	}

	return CSS_OK;
}

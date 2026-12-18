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

/**
 * \file
 *
 * HTML internal font handling implementation.
 */

#include "utils/nsoption.h"
#include "netsurf/plot_style.h"
#include "netsurf/layout.h"
#include "desktop/gui_internal.h"
#include "css/utils.h"

#include "html/font.h"
/* layout_internal.h is written to be included after the box tree and the
 * content struct; on its own it does not know `struct box` or html_content. */
#include "html/private.h"
#include "html/box.h"
#include "html/layout_internal.h"	/* lh__line_height_px() for the `lh` unit */

/**
 * Map a generic CSS font family to a generic plot font family
 *
 * \param css Generic CSS font family
 * \return Plot font family
 */
static plot_font_generic_family_t
plot_font_generic_family(enum css_font_family_e css)
{
	plot_font_generic_family_t plot;

	switch (css) {
	case CSS_FONT_FAMILY_SERIF:
		plot = PLOT_FONT_FAMILY_SERIF;
		break;
	case CSS_FONT_FAMILY_MONOSPACE:
		plot = PLOT_FONT_FAMILY_MONOSPACE;
		break;
	case CSS_FONT_FAMILY_CURSIVE:
		plot = PLOT_FONT_FAMILY_CURSIVE;
		break;
	case CSS_FONT_FAMILY_FANTASY:
		plot = PLOT_FONT_FAMILY_FANTASY;
		break;
	case CSS_FONT_FAMILY_SANS_SERIF:
	default:
		plot = PLOT_FONT_FAMILY_SANS_SERIF;
		break;
	}

	return plot;
}

/**
 * Map a CSS font weight to a plot weight value
 *
 * \param css  CSS font weight
 * \return Plot weight
 */
static int plot_font_weight(enum css_font_weight_e css)
{
	int weight;

	switch (css) {
	case CSS_FONT_WEIGHT_100:
		weight = 100;
		break;
	case CSS_FONT_WEIGHT_200:
		weight = 200;
		break;
	case CSS_FONT_WEIGHT_300:
		weight = 300;
		break;
	case CSS_FONT_WEIGHT_400:
	case CSS_FONT_WEIGHT_NORMAL:
	default:
		weight = 400;
		break;
	case CSS_FONT_WEIGHT_500:
		weight = 500;
		break;
	case CSS_FONT_WEIGHT_600:
		weight = 600;
		break;
	case CSS_FONT_WEIGHT_700:
	case CSS_FONT_WEIGHT_BOLD:
		weight = 700;
		break;
	case CSS_FONT_WEIGHT_800:
		weight = 800;
		break;
	case CSS_FONT_WEIGHT_900:
		weight = 900;
		break;
	}

	return weight;
}

/**
 * Map a CSS font style and font variant to plot font flags
 *
 * \param style    CSS font style
 * \param variant  CSS font variant
 * \return Computed plot flags
 */
static plot_font_flags_t plot_font_flags(enum css_font_style_e style,
		enum css_font_variant_e variant)
{
	plot_font_flags_t flags = FONTF_NONE;

	if (style == CSS_FONT_STYLE_ITALIC)
		flags |= FONTF_ITALIC;
	else if (style == CSS_FONT_STYLE_OBLIQUE)
		flags |= FONTF_OBLIQUE;

	if (variant == CSS_FONT_VARIANT_SMALL_CAPS)
		flags |= FONTF_SMALLCAPS;

	return flags;
}


/* exported function documented in html/font.h */
void font_plot_style_from_css(
		const css_unit_ctx *unit_len_ctx,
		const css_computed_style *css,
		plot_font_style_t *fstyle)
{
	lwc_string **families;
	css_fixed length = 0;
	css_unit unit = CSS_UNIT_PX;
	css_color col;

	fstyle->family = plot_font_generic_family(
			css_computed_font_family(css, &families));
	fstyle->families = families;

	css_computed_font_size(css, &length, &unit);
	fstyle->size = FIXTOINT(FMUL(css_unit_font_size_len2pt(css,
				      unit_len_ctx, length, unit),
				      INTTOFIX(PLOT_STYLE_SCALE)));

	/* No page scale is in play at this point: this is the size layout
	 * measures with, and text_redraw() fills the field in when it scales a
	 * copy for drawing. Assigned rather than left alone because callers
	 * hand in a stack local. */
	fstyle->unscaled_size = 0;

	/* Clamp font size to configured minimum.  font-size: 0 is left alone:
	 * it is the usual way of hiding text that a background image
	 * replaces, and clamping it up makes that text show through.
	 *
	 * So is a size set microscopically small, and for the same reason: it
	 * is a layout instruction rather than text meant to be read. This
	 * function measures as well as draws, so raising 1px to the 8.5pt
	 * default made every line box 14px tall -- which is how the Game of
	 * Life page (`/cd2/1/web_sites/gameLive`, 100x100 grid of
	 * `<td style="font-size:1px;height:5px">`) came out with 4x14 cells
	 * instead of 5x5 squares, a table 1701px tall instead of 500. The
	 * cells hold a single space, so nothing was gained by enlarging it
	 * either.
	 *
	 * The floor is where "unreadably small" stops being plausible as
	 * content: below 1.5pt a glyph is under two device pixels tall, and no
	 * page sets that expecting anyone to read it. Ordinary small text --
	 * 9px captions and the like -- is above the floor and still clamped,
	 * which is what the option is for. */
	if (fstyle->size != 0 &&
	    fstyle->size >= (3 * PLOT_STYLE_SCALE) / 2 &&
	    fstyle->size < (nsoption_int(font_min_size) * PLOT_STYLE_SCALE) / 10)
		fstyle->size = (nsoption_int(font_min_size) * PLOT_STYLE_SCALE) / 10;

	fstyle->weight = plot_font_weight(css_computed_font_weight(css));
	fstyle->flags = plot_font_flags(css_computed_font_style(css),
			css_computed_font_variant(css));

	css_computed_color(css, &col);
	fstyle->foreground = nscss_color_to_ns(col);
	fstyle->background = 0;

	/* letter-spacing / word-spacing. libcss has always parsed both, but
	 * nothing measured or drew with them, so `letter-spacing: .1em`
	 * headings came out tight and every WPT reference built from Ahem
	 * glyphs spaced by `word-spacing` (border-001-ref's hollow square,
	 * among dozens) collapsed into a solid bar. */
	fstyle->letter_spacing = 0;
	fstyle->word_spacing = 0;
	/* Nearest px: FIXTOINT floors, so board.kolibrios.org's
	 * `letter-spacing: -0.1px` became -1px a glyph. */
#define FIXTOINT_ROUND(a) FIXTOINT((a) + (1 << (CSS_RADIX_POINT - 1)))
	/* Not re-entrantly. A font-relative spacing (`letter-spacing: .1em`)
	 * is resolved through font_measure_css_unit(), which builds a plot
	 * style of its own through this function -- and without the guard,
	 * resolves the spacing again, forever: steampowered.com ran 29000
	 * levels deep and the kernel killed the process when the exception
	 * frame no longer fit on the stack (2026-09-21). The inner call only
	 * wants the size, which is settled above. */
	static bool in_spacing = false;

	if (!in_spacing) {
		in_spacing = true;
		if (css_computed_letter_spacing(css, &length, &unit) ==
				CSS_LETTER_SPACING_SET) {
			fstyle->letter_spacing = FIXTOINT_ROUND(
					css_unit_len2device_px(css,
					unit_len_ctx, length, unit));
		}
		if (css_computed_word_spacing(css, &length, &unit) ==
				CSS_WORD_SPACING_SET) {
			fstyle->word_spacing = FIXTOINT_ROUND(
					css_unit_len2device_px(css,
					unit_len_ctx, length, unit));
		}
		in_spacing = false;
	}
	if (fstyle->letter_spacing != 0 || fstyle->word_spacing != 0)
		fstyle->flags |= FONTF_SPACING;

	/* Every caller passes a bare stack `plot_font_style_t` and expects
	 * this function to define all of it, so a field left untouched here
	 * is whatever the stack held. `unscaled_size` is the one that bites:
	 * fb_font_plot() takes any positive value as the size the run was
	 * measured at and hands it to FreeType, which then tries to grow a
	 * glyph array for a font tens of millions of points tall. Only
	 * html/redraw.c sets it (deliberately, for scaled redraws); everyone
	 * else -- layout, form.c, interaction.c, textselection.c -- gets it
	 * from here, so zero it here. Zero is the documented "unknown", which
	 * every consumer already reads as "same as size". */
	fstyle->unscaled_size = 0;
}


/* exported function documented in html/font.h */
css_fixed font_measure_css_unit(void *pw,
		const css_computed_style *style,
		const css_unit unit)
{
	const css_unit_ctx *unit_len_ctx = pw;
	plot_font_style_t fstyle;
	css_fixed em;
	int width = 0;

	if (unit_len_ctx == NULL)
		return 0;

	if (style == NULL) {
		em = unit_len_ctx->font_size_default;
	} else {
		font_plot_style_from_css(unit_len_ctx, style, &fstyle);

		/* fstyle.size is in points, scaled by PLOT_STYLE_SCALE. */
		em = FDIV(FMUL(INTTOFIX(fstyle.size), F_96),
				FMUL(INTTOFIX(PLOT_STYLE_SCALE), F_72));
	}

	/* `ch` is the advance of the "0" glyph, which for the monospace faces
	 * a design system sets `max-width: 66ch` in is nearer 0.6em than the
	 * 0.4em libcss assumes without a measurer -- lahuel.neocities.org's
	 * paragraphs came out barely half their intended width, wrapping after
	 * three or four words.
	 *
	 * `ex` is left to the fallback: no frontend exposes an x-height, and
	 * libcss's 0.6em is as good a guess here as anywhere. */
	/* `lh` is the used line-height of the element itself, which is
	 * exactly what the layout computes for a line box. The guard is for
	 * the pathological `line-height: <n>lh`: lh__line_height_px() converts
	 * the declared line-height with the same unit machinery that called
	 * us, so a self-referential declaration would recurse forever. One
	 * level in, fall through to the em-based approximation below. */
	if (unit == CSS_UNIT_LH && style != NULL) {
		static bool in_lh = false;
		int lh;

		if (in_lh == false) {
			in_lh = true;
			lh = lh__line_height_px(unit_len_ctx, style);
			in_lh = false;

			if (lh > 0) {
				return css_unit_device2css_px(INTTOFIX(lh),
						unit_len_ctx->device_dpi);
			}
		}

		return FMUL(em, FLTTOFIX(1.3));
	}

	if (unit == CSS_UNIT_CH && style != NULL &&
			guit != NULL && guit->layout != NULL &&
			guit->layout->width != NULL &&
			guit->layout->width(&fstyle, "0", 1, &width) ==
				NSERROR_OK &&
			width > 0) {
		return css_unit_device2css_px(INTTOFIX(width),
				unit_len_ctx->device_dpi);
	}

	return FMUL(em, (unit == CSS_UNIT_EX) ? FLTTOFIX(0.6) : FLTTOFIX(0.4));
}


/* exported function documented in html/font.h */
int font_normal_line_height(const css_unit_ctx *unit_len_ctx,
		const css_computed_style *style)
{
	plot_font_style_t fstyle;
	int ascent, descent;

	if (unit_len_ctx == NULL || style == NULL ||
			guit == NULL || guit->layout == NULL ||
			guit->layout->metrics == NULL)
		return 0;

	font_plot_style_from_css(unit_len_ctx, style, &fstyle);

	if (guit->layout->metrics(&fstyle, &ascent, &descent) != NSERROR_OK)
		return 0;

	if (ascent + descent <= 0)
		return 0;

	return ascent + descent;
}


/* exported function documented in html/font.h */
int font_baseline(const plot_font_style_t *fstyle, int line_height)
{
	int ascent, descent, half_leading;

	/* Without real metrics the baseline has to be guessed, and three
	 * quarters of the box is the guess this port has always drawn text
	 * with. Keep it as the fallback so a frontend that does not implement
	 * metrics renders exactly as before. */
	if (fstyle == NULL ||
			guit == NULL ||
			guit->layout == NULL ||
			guit->layout->metrics == NULL ||
			guit->layout->metrics(fstyle, &ascent, &descent) !=
					NSERROR_OK)
		return line_height * 3 / 4;

	/* CSS 2.1 10.8.1: the leading is split evenly above and below the
	 * font's content area, so the baseline sits a fixed ascent below the
	 * top of that area wherever line-height puts it. This is what keeps
	 * two runs of the same text on one baseline when their line boxes
	 * differ in height. */
	half_leading = (line_height - (ascent + descent)) / 2;

	return half_leading + ascent;
}


/* exported function documented in html/font.h */
bool font_text_ink_extent(const css_unit_ctx *unit_len_ctx,
		const css_computed_style *style, int box_height,
		int *top, int *bottom)
{
	plot_font_style_t fstyle;
	int ascent, descent, baseline;

	if (unit_len_ctx == NULL || style == NULL ||
			guit == NULL || guit->layout == NULL ||
			guit->layout->metrics == NULL)
		return false;

	font_plot_style_from_css(unit_len_ctx, style, &fstyle);

	if (guit->layout->metrics(&fstyle, &ascent, &descent) != NSERROR_OK)
		return false;

	baseline = font_baseline(&fstyle, box_height);

	*top = baseline - ascent;
	*bottom = baseline + descent;

	return true;
}

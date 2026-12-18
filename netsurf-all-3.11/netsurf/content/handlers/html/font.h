/*
 * Copyright 2014 Vincent Sanders <vince@netsurf-browser.org>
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
 * Internal font handling interfaces.
 *
 * These functions provide font related services. They all work on
 * UTF-8 strings with lengths given.
 */

#ifndef NETSURF_HTML_FONT_H
#define NETSURF_HTML_FONT_H

struct plot_font_style;

/**
 * Populate a font style using data from a computed CSS style
 *
 * \param unit_len_ctx  Length conversion context
 * \param css      Computed style to consider
 * \param fstyle   Font style to populate
 */
void font_plot_style_from_css(const css_unit_ctx *unit_len_ctx,
			      const css_computed_style *css,
			      struct plot_font_style *fstyle);

/**
 * Measure a font-relative unit libcss cannot work out on its own.
 *
 * Plugged into css_unit_ctx::measure. Without it libcss scales `ch` and `ex`
 * off the em size by a fixed factor, which is well out for `ch` in a
 * monospace face.
 *
 * \param pw     The css_unit_ctx the measurement is for
 * \param style  Style to measure the font of, or NULL for the default font
 * \param unit   CSS_UNIT_CH or CSS_UNIT_EX
 * \return the unit's length in CSS pixels
 */
css_fixed font_measure_css_unit(void *pw,
		const css_computed_style *style,
		const css_unit unit);

/**
 * Distance from the top of a line box down to the text baseline.
 *
 * \param fstyle       font the text is drawn in
 * \param line_height  height of the line box, px
 * eturn the baseline offset, px
 */
int font_baseline(const struct plot_font_style *fstyle, int line_height);

/**
 * Used height of `line-height: normal` for a style, from the font's metrics.
 *
 * CSS 2.1 10.8.1 leaves `normal` to the UA, and every other engine answers
 * with the font's own content area (ascent + descent) -- around 1.15em for a
 * text face. This port used to guess a flat 1.3em, which stretched every
 * multi-line block by ~2px per line.
 *
 * \param unit_len_ctx  length conversion context
 * \param style         style whose font to measure
 * \return the line height in device px, or 0 if the frontend has no metrics
 */
int font_normal_line_height(const css_unit_ctx *unit_len_ctx,
		const css_computed_style *style);

/**
 * Vertical extent of the glyphs of a text box, relative to the box's own top.
 *
 * A line box is free to be shorter than the text in it -- `line-height: 0` on a
 * superscript is ordinary authoring -- and the glyphs simply hang out of it.
 * The box geometry alone cannot say by how much, so ask the font.
 *
 * \param unit_len_ctx  length conversion context
 * \param style         style of the text box
 * \param box_height    the text box's own height (its line height), px
 * \param top           receives the topmost ink offset (negative = above)
 * \param bottom        receives the bottommost ink offset
 * \return true if the frontend supplied metrics and \a top / \a bottom are set
 */
bool font_text_ink_extent(const css_unit_ctx *unit_len_ctx,
		const css_computed_style *style, int box_height,
		int *top, int *bottom);

#endif

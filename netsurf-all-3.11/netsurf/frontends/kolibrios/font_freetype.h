/*
 * Copyright 2008 Vincent Sanders <vince@simtec.co.uk>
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

#ifndef NETSURF_FB_FONT_FREETYPE_H
#define NETSURF_FB_FONT_FREETYPE_H

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_GLYPH_H
#include FT_CACHE_H     /* FTC_ScalerRec in struct fb_colr_state */
#include FT_COLOR_H     /* FT_LayerIterator, FT_Color */

extern int ft_load_type;

/**
 * Set on a codepoint that a following U+FE0F asked for the emoji presentation
 * of. Above the Unicode range, so it never collides with a real character.
 *
 * The glyph functions below all take a codepoint in this form and understand
 * the flag; fb_next_ucs4() is what produces it.
 */
#define FB_UCS4_EMOJI 0x80000000u

/**
 * Decode the codepoint at \a *offset, folding a following variation selector
 * into it, and step \a *offset past both.
 *
 * U+FE0F (emoji presentation) and U+FE0E (text presentation) are not
 * characters in their own right: they choose how the character in front of
 * them is drawn. Every loop that walks a run -- measuring, splitting or
 * plotting -- must step through the text this way, or the four disagree about
 * how many glyphs a string has.
 */
uint32_t fb_next_ucs4(const char *string, size_t length, size_t *offset);

FT_Glyph fb_getglyph(const plot_font_style_t *fstyle, uint32_t ucs4);

/**
 * Kerning to insert between two adjacent codepoints, in pixels.
 *
 * Implemented by the kolibrios frontend's font_freetype.c. The plotter must
 * apply it on the same terms as fb_font_width() and friends, or drawn text
 * drifts away from the box it was measured into. Pass 0 as \a left for the
 * first character of a run.
 */
int fb_glyph_kern(const plot_font_style_t *fstyle,
		uint32_t left, uint32_t right);

/**
 * Advance width of \a ucs4 in \a fstyle, in pixels, or -1 if there is no glyph.
 *
 * The cached form of what the plotter reads off the glyph itself, and exactly
 * what fb_font_width() sums. The plotter uses it to step the pen at the size
 * LAYOUT measured with when that differs from the size being drawn -- see
 * plot_font_style_t::unscaled_size.
 */
int fb_glyph_advance(const plot_font_style_t *fstyle, uint32_t ucs4);

/**
 * The single codepoint a whole string collapses to under the selected
 * webfont's GSUB 'liga' feature, or 0.
 *
 * The icon-font idiom (Material Symbols): the element's text is one ligature
 * NAME ("cloud_off"), and the font substitutes the whole run for one glyph it
 * also maps in the Private Use Area. Callers that measure or draw a string
 * check this first and treat a hit as the one glyph; \a string is only ever a
 * candidate when it is 2..47 bytes of [a-z0-9_].
 */
uint32_t fb_liga_match(const plot_font_style_t *fstyle,
		const char *string, size_t length);

/**
 * Colour-layer (COLRv0) iteration state. Filled by fb_colr_begin(); opaque to
 * callers beyond needing automatic storage for it.
 */
struct fb_colr_state {
	void *face;              /* FT_Face the base glyph resolved to */
	FTC_ScalerRec srec;
	FT_LayerIterator iter;
	FT_Color *palette;       /* CPAL palette 0, may be NULL */
	unsigned short n_palette;
	FT_UInt base_gid;
	FT_UInt pending_gid;     /* first layer, yielded by begin() */
	FT_UInt pending_cidx;
	bool have_pending;
	uint32_t foreground;     /* text colour, for palette index 0xFFFF */
};

/**
 * Start colour-layer iteration for \a ucs4.
 *
 * Returns true when the codepoint resolves to a COLRv0 base glyph, after which
 * fb_colr_next() yields the layers in painting order (bottom first). False
 * means the caller should draw the single glyph fb_getglyph() returns, as for
 * any ordinary character. Implemented by the kolibrios frontend.
 */
bool fb_colr_begin(const plot_font_style_t *fstyle, uint32_t ucs4,
		struct fb_colr_state *st);

/**
 * Yield the next layer: a rasterised glyph (owned by the FreeType cache, plot
 * it before any further glyph lookups) and the colour to draw it in. Returns
 * false when the layers are exhausted.
 */
bool fb_colr_next(struct fb_colr_state *st, FT_Glyph *glyph, uint32_t *colour);

#endif /* NETSURF_FB_FONT_FREETYPE_H */

/*
 * Copyright 2004-2008 James Bursa <bursa@users.sourceforge.net>
 * Copyright 2004-2007 John M Bell <jmb202@ecs.soton.ac.uk>
 * Copyright 2004-2007 Richard Wilson <info@tinct.net>
 * Copyright 2005-2006 Adrian Lees <adrianl@users.sourceforge.net>
 * Copyright 2006 Rob Kendrick <rjek@netsurf-browser.org>
 * Copyright 2008 Michael Drake <tlsa@netsurf-browser.org>
 * Copyright 2009 Paul Blokus <paul_pl@users.sourceforge.net>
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
 * Redrawing CONTENT_HTML implementation.
 */

#include "utils/config.h"
#include <assert.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <dom/dom.h>

#include "utils/log.h"
#include "utils/messages.h"
#include "utils/utils.h"
#include "utils/nsoption.h"
#include "utils/corestrings.h"
#include "netsurf/content.h"
#include "netsurf/browser_window.h"
#include "netsurf/plotters.h"
#include "netsurf/bitmap.h"
#include "netsurf/layout.h"
#include "content/content.h"
#include "content/content_protected.h"
#include "content/textsearch.h"
#include <libcss/shadow.h>

#include "css/utils.h"
#include "css/customprops.h"
#include "desktop/knockout.h"
#include "desktop/selection.h"
#include "desktop/print.h"
#include "desktop/scrollbar.h"
#include "desktop/textarea.h"
#include "desktop/gui_internal.h"
#include "image/image.h"

#include "html/html.h"
#include "html/box.h"
#include "html/box_inspect.h"
#include "html/box_manipulate.h"
#include "html/gradient.h"
#include "html/font.h"
#include "html/form_internal.h"
#include "html/private.h"
#include "html/layout.h"
#include "html/dom_event.h"
#include "html/css.h"

#include "kolibrios/offscreen.h"
#include "kolibrios/kolibri_prof.h"


bool html_redraw_debug = false;
unsigned int nsk_paint_boxes = 0;
/* The most boxes any one paint visited since the frontend last cleared
 * it. nsk_paint_boxes is reset at the top of every html_redraw(), so it
 * describes the LAST paint -- and a damage-rect repaint of a spinner or a
 * caret visits two boxes on a page that painted a thousand a moment
 * earlier. The autotest's "nothing on screen yet" rule read that 2 and
 * held pcworld.com (2 MB screenshot) for the full 30 s mutation wait,
 * 2026-09-06 sweep, seven sites, 79 s. This is the number that question
 * wants. */
unsigned int nsk_paint_boxes_hwm = 0;


/**
 * Convert a CSS angle to degrees.
 */
static float html_angle_to_degrees(css_fixed value, css_unit unit)
{
	float v = FIXTOFLT(value);

	switch (unit) {
	case CSS_UNIT_GRAD:
		return v * 360.0f / 400.0f;
	case CSS_UNIT_RAD:
		return v * 180.0f / (float) M_PI;
	case CSS_UNIT_TURN:
		return v * 360.0f;
	case CSS_UNIT_DEG:
	default:
		return v;
	}
}


/**
 * Reduce a box's computed transform to a whole number of quarter turns.
 *
 * Only rotation is acted on, and only where it lands on a right angle: that
 * is a permutation of the raster, so it costs no sharpness and needs no
 * resampling. Everything else in the list -- translate, scale, skew, and
 * rotations at other angles -- is ignored rather than approximated, because a
 * half-applied transform puts content somewhere it belongs in no rendering.
 * The computed value keeps the whole function list, so widening this later
 * does not disturb what is stored.
 *
 * \param style  computed style to read
 * \return turns clockwise, 0 if there is nothing to do
 */
static int html_transform_quarter_turns(const css_computed_style *style)
{
	const css_computed_transform_item *items = NULL;
	float degrees = 0.0f;
	int turns;
	int i;

	if (box_transform_items(NULL, style, &items) == false)
		return 0;

	for (i = 0; items[i].type != CSS_TRANSFORM_FN_END; i++) {
		if (items[i].type != CSS_TRANSFORM_FN_ROTATE)
			continue;

		degrees += html_angle_to_degrees(items[i].args[0],
				(css_unit) items[i].units[0]);
	}

	/* Fold into [0,360) and snap, tolerating the rounding a stylesheet
	 * writing 89.999deg would produce. */
	degrees = fmodf(degrees, 360.0f);
	if (degrees < 0.0f)
		degrees += 360.0f;

	turns = (int) ((degrees + 45.0f) / 90.0f) % 4;

	if (fabsf(degrees - turns * 90.0f) > 1.0f &&
	    fabsf(degrees - turns * 90.0f - 360.0f) > 1.0f)
		return 0;

	return turns;
}


/**
 * Reduce a box's computed transform to one uniform scale factor.
 *
 * Layout does not resize a scaled box -- it keeps its laid-out size and the
 * scale is a paint-time mapping, which is what the property means. Ignoring it
 * is only harmless while the box has nothing under it: paypal.com's home page
 * draws its phone mock-up as a 1253x1742 opaque white sheet with
 * `transform: scale(.35)` on it, so at full size that sheet covered the entire
 * cyan hero -- headline, photograph and all.
 *
 * Only a uniform, positive, finite factor is reported. A non-uniform scale
 * cannot be expressed by the single \a scale the redraw carries, and the sign
 * belongs to html_transform_flips() above; a zero scale is already turned into
 * `visibility: hidden` before the sheet is parsed.
 *
 * \param style  computed style to read
 * \param k      updated with the factor
 * \return true if \a k is anything other than 1
 */
static bool html_transform_scale(const css_computed_style *style, float *k)
{
	const css_computed_transform_item *items = NULL;
	float sx = 1.0f, sy = 1.0f;
	int i;

	*k = 1.0f;

	if (box_transform_items(NULL, style, &items) == false)
		return false;

	for (i = 0; items[i].type != CSS_TRANSFORM_FN_END; i++) {
		float a, b;

		if (items[i].type != CSS_TRANSFORM_FN_SCALE)
			continue;

		/* scale(s) is scale(s, s). The arguments are plain numbers,
		 * so the fixed-point value converts directly. */
		a = FIXTOFLT(items[i].args[0]);
		b = items[i].n_args > 1 ? FIXTOFLT(items[i].args[1]) : a;

		sx *= a < 0 ? -a : a;
		sy *= b < 0 ? -b : b;
	}

	if (sx != sy)
		return false;

	/* Guard the arithmetic below: 1/k has to stay meaningful, and a wild
	 * factor would put the subtree somewhere no clip could contain. */
	if (sx < 0.02f || sx > 50.0f)
		return false;

	if (sx > 0.999f && sx < 1.001f)
		return false;

	*k = sx;

	return true;
}

/**
 * Offset that keeps a scaled box's transform origin where it was.
 *
 * Truncating this bled the box towards the top-left: the shift is a quarter
 * of an absolute PAGE coordinate at k=0.8, so dropping its fraction moves the
 * box by up to a whole device pixel once the scale is applied. The chevron
 * beside "Browser" on www.firefox.com is a 15px masked icon scaled to 12, and
 * it landed a pixel and a half above where a centre origin puts it -- clear of
 * the text's middle, which is where the eye expects it.
 */
static inline int lh__round_shift(float v)
{
	return (int) (v < 0.0f ? v - 0.5f : v + 0.5f);
}

/**
 * A box's scale factor and the point it scales about, in unscaled document
 * coordinates.
 *
 * `transform-origin` is a real property (libcss parses it as a <position>,
 * like `background-position`, and defaults it to `50% 50%`), so the point is
 * whatever the sheet asked for rather than always the border box's centre.
 * paypal.com's phone mock-up scales about `50% 100%` at this viewport -- the
 * BOTTOM edge -- and with the centre instead the shrunken card rose ~230px and
 * sat over the headline.
 *
 * Text and anonymous boxes borrow their parent's computed style, so they would
 * apply the same scale a second time; only a box that owns its style is
 * transformed.
 *
 * \param html      content the box belongs to, for the unit context
 * \param box       box to inspect
 * \param x_parent  parent's origin, unscaled
 * \param y_parent  parent's origin, unscaled
 * \param k         updated with the scale factor
 * \param bx        updated with the transform origin's x
 * \param by        updated with the transform origin's y
 * \return true if the box is scaled
 */
static bool html_transform_scale_origin(const html_content *html,
		struct box *box, int x_parent, int y_parent,
		float *k, float *bx, float *by)
{
	css_fixed ox = 0, oy = 0;
	css_unit ou = CSS_UNIT_PX, ov = CSS_UNIT_PX;
	int bw, bh;

	if (box->type == BOX_TEXT ||
	    (box->parent != NULL && box->style == box->parent->style))
		return false;

	if (!html_transform_scale(box->style, k))
		return false;

	bw = box->border[LEFT].width + box->padding[LEFT] + box->width +
			box->padding[RIGHT] + box->border[RIGHT].width;
	bh = box->border[TOP].width + box->padding[TOP] + box->height +
			box->padding[BOTTOM] + box->border[BOTTOM].width;

	css_computed_transform_origin(box->style, &ox, &ou, &oy, &ov);

	*bx = (float) (x_parent + box->x - box->border[LEFT].width) +
		nscss_len2px_pct(box->style, &html->unit_len_ctx, ox, ou, bw);
	*by = (float) (y_parent + box->y - box->border[TOP].width) +
		nscss_len2px_pct(box->style, &html->unit_len_ctx, oy, ov, bh);

	return true;
}

/**
 * Reduce a box's computed transform to a pair of axis mirrors.
 *
 * A negative scale factor is a reflection, and like a quarter turn it is a
 * permutation of the raster: exact, and free of resampling. It is how one
 * chevron glyph serves as both arrows of a carousel -- investing.com's
 * `<svg class="w-5 -scale-x-100">` for `previous` -- so without it the two
 * buttons point the same way. The magnitude of the scale is layout's business
 * and is ignored here; only the sign is a paint-time permutation.
 *
 * \param style   computed style to read
 * \param flip_x  updated with whether the box is mirrored horizontally
 * \param flip_y  updated with whether it is mirrored vertically
 * \return true if either axis is mirrored
 */
static bool html_transform_flips(const css_computed_style *style,
		bool *flip_x, bool *flip_y)
{
	const css_computed_transform_item *items = NULL;
	int i;

	*flip_x = *flip_y = false;

	if (box_transform_items(NULL, style, &items) == false)
		return false;

	for (i = 0; items[i].type != CSS_TRANSFORM_FN_END; i++) {
		/* A half turn about a horizontal or vertical axis is a mirror
		 * across it, exactly. (Any other angle is a foreshortening by
		 * cos(a), which is a resample, so it is left alone -- and the
		 * half turn is what pages ask for: it is how a flip-card
		 * shows its back and how `rotateX(180deg)` points a chevron
		 * the other way.) */
		if (items[i].type == CSS_TRANSFORM_FN_ROTATE_X ||
		    items[i].type == CSS_TRANSFORM_FN_ROTATE_Y) {
			float a = html_angle_to_degrees(items[i].args[0],
					(css_unit) items[i].units[0]);

			a = fmodf(a, 360.0f);
			if (a < 0.0f)
				a += 360.0f;

			if (fabsf(a - 180.0f) > 1.0f)
				continue;

			if (items[i].type == CSS_TRANSFORM_FN_ROTATE_X)
				*flip_y = !*flip_y;
			else
				*flip_x = !*flip_x;
			continue;
		}

		if (items[i].type != CSS_TRANSFORM_FN_SCALE)
			continue;

		/* scale(sx) is scale(sx, sx), so a lone negative argument
		 * mirrors both axes. Successive scales compose, hence the
		 * toggle rather than a plain assignment. */
		if (items[i].args[0] < 0)
			*flip_x = !*flip_x;
		if (items[i].n_args > 1 ? items[i].args[1] < 0 :
				items[i].args[0] < 0)
			*flip_y = !*flip_y;
	}

	return *flip_x || *flip_y;
}

/* The box whose permutation html_redraw_box() is applying itself -- to the
 * whole subtree through an off-screen layer, or by mirroring the box's own
 * edges. The painters inside it read the same computed style and would
 * otherwise apply the turn a second time. */
static const struct box *html_turn_outer;


/** html_transform_quarter_turns() for a box, honouring html_turn_outer. */
static int html_box_quarter_turns(const struct box *box)
{
	if (box == html_turn_outer)
		return 0;

	return html_transform_quarter_turns(box->style);
}


/** html_transform_flips() for a box, honouring html_turn_outer. */
static bool html_box_flips(const struct box *box, bool *flip_x, bool *flip_y)
{
	if (box == html_turn_outer) {
		*flip_x = *flip_y = false;
		return false;
	}

	return html_transform_flips(box->style, flip_x, flip_y);
}


/**
 * Reduce a box's computed transform to the 2x2 matrix of its skews.
 *
 * skewX()/skewY() are the one part of the transform list that layout cannot
 * express by moving a box: they shear it. Translation is already applied as
 * an offset by layout_apply_transforms(), and rotation is handled where it
 * lands on a right angle (html_transform_quarter_turns()), so only the skews
 * are collected here -- in list order, since transforms compose left to
 * right.
 *
 * \param style  computed style to read
 * \param m      updated with the matrix, row-major: x' = m[0]x + m[1]y,
 *               y' = m[2]x + m[3]y
 * \return true if the box is skewed, false if \a m is the identity
 */
static bool html_transform_skew_matrix(const css_computed_style *style,
		float m[4])
{
	const css_computed_transform_item *items = NULL;
	bool skewed = false;
	int i;

	m[0] = 1.0f; m[1] = 0.0f;
	m[2] = 0.0f; m[3] = 1.0f;

	if (box_transform_items(NULL, style, &items) == false)
		return false;

	for (i = 0; items[i].type != CSS_TRANSFORM_FN_END; i++) {
		float ax, ay, sb, sc, a, b, c, d;

		if (items[i].type != CSS_TRANSFORM_FN_SKEW)
			continue;

		ax = html_angle_to_degrees(items[i].args[0],
				(css_unit) items[i].units[0]);
		ay = items[i].n_args > 1 ?
			html_angle_to_degrees(items[i].args[1],
				(css_unit) items[i].units[1]) : 0.0f;

		/* tan() runs away at a right angle; a shear that steep is
		 * past anything the fill could usefully show, so cap it. */
		sb = tanf(ax * (float) M_PI / 180.0f);
		sc = tanf(ay * (float) M_PI / 180.0f);
		if (!(sb > -100.0f && sb < 100.0f) ||
		    !(sc > -100.0f && sc < 100.0f))
			continue;
		if (sb == 0.0f && sc == 0.0f)
			continue;

		/* m = m * skew */
		a = m[0]; b = m[1]; c = m[2]; d = m[3];
		m[0] = a + b * sc;
		m[1] = a * sb + b;
		m[2] = c + d * sc;
		m[3] = c * sb + d;

		skewed = true;
	}

	return skewed;
}


/**
 * Fill a skewed box's background as a parallelogram.
 *
 * A sheared box is no longer a rectangle, so the plain fill would paint the
 * wrong shape. The corners are mapped about the centre of the area being
 * filled (transform-origin defaults to the centre of the border box and is
 * not itself implemented) and handed to the polygon plotter.
 *
 * Only the fill is sheared: descendants and text keep their upright layout
 * position. That covers what shearing is normally used for -- drawing shapes
 * out of empty, background-only elements, as the OLX logo does for its "X" --
 * and leaves text legible where a sheet skews a box that has content.
 *
 * \return true if the parallelogram was painted, false to fall back to a
 *         plain rect
 */
static bool html_redraw_skewed_fill(const struct box *box, int x, int y,
		int width, int height, colour fill,
		const struct rect *clip,
		const struct redraw_context *ctx)
{
	plot_style_t pstyle = {
		.fill_type = PLOT_OP_TYPE_SOLID,
		.fill_colour = fill,
	};
	float m[4], cx, cy;
	int p[8];
	int i;

	if (width <= 0 || height <= 0 ||
	    !html_transform_skew_matrix(box->style, m))
		return false;

	/* The sheared corners leave the fill rectangle, so the clip the
	 * plain fill relied on being pre-intersected has to be applied. */
	if (ctx->plot->clip(ctx, clip) != NSERROR_OK)
		return false;

	cx = x + width / 2.0f;
	cy = y + height / 2.0f;

	for (i = 0; i < 4; i++) {
		/* corners clockwise from the top left */
		float px = (i == 1 || i == 2) ? x + width : x;
		float py = (i >= 2) ? y + height : y;
		float dx = px - cx;
		float dy = py - cy;

		p[i * 2]     = (int) (cx + m[0] * dx + m[1] * dy);
		p[i * 2 + 1] = (int) (cy + m[2] * dx + m[3] * dy);
	}

	return ctx->plot->polygon(ctx, &pstyle, p, 4) == NSERROR_OK;
}


/**
 * The blend mode a box's background is composited with.
 *
 * `background-blend-mode` names it directly; `mix-blend-mode` blends the whole
 * element, which for the boxes this handles (a background layer over its
 * parent) comes out the same, so either one selects the compositor.
 */
static int html_blend_mode(const css_computed_style *style)
{
	uint8_t m;

	if (style == NULL)
		return CSS_BLEND_MODE_NORMAL;

	m = css_computed_background_blend_mode(style);
	if (m == CSS_BLEND_MODE_NORMAL)
		m = css_computed_mix_blend_mode(style);

	return m;
}


/**
 * A custom property's text, or NULL. Caller frees.
 */
static char *html_custom_prop(const css_computed_style *style,
		const char *name, size_t len)
{
	lwc_string *iname = NULL;
	char *value = NULL;

	if (lwc_intern_string(name, len, &iname) != lwc_error_ok)
		return NULL;

	if (css_computed_custom_property(style, iname, &value) != CSS_OK)
		value = NULL;

	lwc_string_unref(iname);

	return value;
}


/**
 * Follow `var(--name[, <fallback>])` down to the text it stands for.
 *
 * A custom property's value is kept as the tokens the author wrote --
 * libcss substitutes var() only where a REAL property uses it -- so the
 * carrier this reads can still be a reference, and a reference to a
 * reference. Bounded rather than recursive: a cycle is the author's
 * problem, not ours.
 *
 * \param style  computed style to resolve against
 * \param value  in/out: the text, replaced (and the old one freed) each hop
 * \return the final text, or NULL
 */
static char *html_custom_deref(const css_computed_style *style, char *value)
{
	unsigned hop;

	for (hop = 0; hop < 4 && value != NULL; hop++) {
		const char *p = value;
		const char *ns, *ne, *fb = NULL;
		unsigned depth;
		char *next;

		while (*p == ' ' || *p == '\t')
			p++;
		if (strncasecmp(p, "var(", 4) != 0)
			break;

		p += 4;
		while (*p == ' ' || *p == '\t')
			p++;
		ns = p;
		while (*p != '\0' && *p != ',' && *p != ')' &&
		       *p != ' ' && *p != '\t')
			p++;
		ne = p;
		while (*p == ' ' || *p == '\t')
			p++;

		/* The fallback, if the reference has one: everything between
		 * the first comma and the ')' that closes this var(). */
		if (*p == ',') {
			fb = ++p;
			depth = 1;
			while (*p != '\0') {
				if (*p == '(') {
					depth++;
				} else if (*p == ')' && --depth == 0) {
					break;
				}
				p++;
			}
		}

		if (ne == ns || ns[0] != '-' || ns[1] != '-')
			break;

		next = html_custom_prop(style, ns, (size_t) (ne - ns));
		if ((next == NULL || next[0] == '\0') && fb != NULL) {
			free(next);
			next = strndup(fb, (size_t) (p - fb));
		}
		if (next == NULL)
			break;

		free(value);
		value = next;
	}

	return value;
}


/**
 * The invert amount (0..255) a box's `filter: invert()` asks for, or 0.
 *
 * Rides in `column-rule-color` as the sentinel #4e54<amount>
 * (see nscss_rewrite_filter_invert()).
 */
static int html_filter_invert(const css_computed_style *style)
{
	css_color c = 0;
	char *value;
	double frac;
	char *end = NULL;

	if (style == NULL ||
	    css_computed_column_rule_color(style, &c) !=
			CSS_COLUMN_RULE_COLOR_COLOR)
		return 0;

	if (NSCSS_INVERT_IS_CARRIER(c))
		return NSCSS_INVERT_OF_CARRIER(c);

	/* `filter: invert(var(--x))`: the rewrite runs over the sheet's TEXT
	 * and cannot know the number, so it left the reference in a custom
	 * property of ours and this second sentinel to say so. The sentinel
	 * is what keeps the read -- which allocates -- off every other box on
	 * the page. */
	if (!NSCSS_INVERT_IS_VAR_CARRIER(c))
		return 0;

	value = html_custom_prop(style, NSCSS_INVERT_VAR_PROP,
			sizeof(NSCSS_INVERT_VAR_PROP) - 1);
	value = html_custom_deref(style, value);
	if (value == NULL)
		return 0;

	frac = strtod(value, &end);
	if (end == value) {
		frac = 0.0;
	} else {
		while (*end == ' ' || *end == '\t')
			end++;
		if (*end == '%')
			frac /= 100.0;
	}
	free(value);

	if (frac <= 0.0)
		return 0;
	if (frac > 1.0)
		frac = 1.0;

	return (int) (frac * 255.0 + 0.5);
}


/**
 * Substitute every `var(--name[, <fallback>])` in \a value, to a fixed depth.
 *
 * html_custom_deref() only follows a value that IS one reference. A
 * backdrop-filter is a list with a reference per function -- Tailwind writes
 * `var(--tw-backdrop-blur,) var(--tw-backdrop-brightness,) ...`, each of
 * which holds e.g. `blur(var(--blur-sm))` -- so every reference is replaced
 * where it stands, and the whole string again until none is left.
 *
 * \param style  computed style to resolve against
 * \param value  the text; freed
 * \return the substituted text, or NULL
 */
static char *html_custom_subst(const css_computed_style *style, char *value)
{
	unsigned round;

	for (round = 0; round < 6 && value != NULL; round++) {
		const char *v = strstr(value, "var(");
		const char *ns, *ne, *fb = NULL, *fe = NULL, *p;
		unsigned depth = 1;
		char *rep, *out;
		size_t head, replen, taillen;

		if (v == NULL)
			break;

		p = v + 4;
		while (*p == ' ' || *p == '\t')
			p++;
		ns = p;
		while (*p != '\0' && *p != ',' && *p != ')' && *p != ' ')
			p++;
		ne = p;
		while (*p == ' ' || *p == '\t')
			p++;
		if (*p == ',')
			fb = p + 1;
		/* the ')' closing this var() */
		while (*p != '\0') {
			if (*p == '(') {
				depth++;
			} else if (*p == ')' && --depth == 0) {
				break;
			}
			p++;
		}
		if (*p != ')') {
			free(value);
			return NULL;
		}
		if (fb != NULL)
			fe = p;

		rep = (ne - ns > 2 && ns[0] == '-' && ns[1] == '-') ?
				html_custom_prop(style, ns, (size_t) (ne - ns)) :
				NULL;
		if (rep == NULL && fb != NULL)
			rep = strndup(fb, (size_t) (fe - fb));
		if (rep == NULL) {
			/* no value, no fallback: the declaration is invalid
			 * at computed-value time */
			free(value);
			return NULL;
		}

		head = (size_t) (v - value);
		replen = strlen(rep);
		taillen = strlen(p + 1);
		out = malloc(head + replen + taillen + 1);
		if (out != NULL) {
			memcpy(out, value, head);
			memcpy(out + head, rep, replen);
			memcpy(out + head + replen, p + 1, taillen + 1);
		}
		free(rep);
		free(value);
		value = out;
	}

	return value;
}


/**
 * Read one filter-function argument: a number, a percentage (as a fraction)
 * or a length (px/em/rem, in CSS px). An empty argument is \a dflt.
 */
static float html_bdf_arg(const char *s, const char *e, float dflt,
		float font_px)
{
	char buf[48];
	size_t n;
	char *end = NULL;
	double v;

	while (s < e && (*s == ' ' || *s == '\t'))
		s++;
	while (e > s && (e[-1] == ' ' || e[-1] == '\t'))
		e--;
	if (s == e)
		return dflt;
	n = (size_t) (e - s);
	if (n >= sizeof(buf))
		n = sizeof(buf) - 1;
	memcpy(buf, s, n);
	buf[n] = '\0';

	v = strtod(buf, &end);
	if (end == buf)
		return dflt;
	if (*end == '%')
		v /= 100.0;
	else if (strncasecmp(end, "rem", 3) == 0 ||
		 strncasecmp(end, "em", 2) == 0)
		v *= font_px;
	else if (strncasecmp(end, "turn", 4) == 0)
		v *= 360.0;
	else if (strncasecmp(end, "rad", 3) == 0)
		v *= 180.0 / 3.14159265;
	return (float) v;
}


/**
 * Parse a backdrop-filter function list into \a ops.
 *
 * \return the number of functions read; 0 for `none` or a list this does
 *         not understand (an unknown function makes the whole value invalid,
 *         as it does in CSS -- `url()` references to SVG filters among them)
 */
static int html_bdf_parse(const char *s, float font_px,
		struct nsk_bdf_op *ops, int max)
{
	static const struct {
		const char *name;
		enum nsk_bdf_kind kind;
		float dflt;
	} fns[] = {
		{ "brightness", NSK_BDF_BRIGHTNESS, 1.0f },
		{ "contrast",   NSK_BDF_CONTRAST,   1.0f },
		{ "grayscale",  NSK_BDF_GRAYSCALE,  1.0f },
		{ "saturate",   NSK_BDF_SATURATE,   1.0f },
		{ "sepia",      NSK_BDF_SEPIA,      1.0f },
		{ "invert",     NSK_BDF_INVERT,     1.0f },
		{ "hue-rotate", NSK_BDF_HUE_ROTATE, 0.0f },
		{ "opacity",    NSK_BDF_BRIGHTNESS, 1.0f },	/* see below */
		{ "blur",       NSK_BDF_BRIGHTNESS, 1.0f }	/* see below */
	};
	int n = 0;

	while (*s != '\0') {
		const char *ns, *a, *e;
		size_t len, k;

		while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r')
			s++;
		if (*s == '\0')
			break;
		if (strncasecmp(s, "none", 4) == 0 && n == 0)
			return 0;
		if (strncasecmp(s, "!important", 10) == 0)
			break;

		ns = s;
		while (*s != '\0' && *s != '(' && *s != ' ')
			s++;
		if (*s != '(')
			return 0;
		len = (size_t) (s - ns);
		a = s + 1;
		e = strchr(a, ')');
		if (e == NULL)
			return 0;
		s = e + 1;

		for (k = 0; k < sizeof(fns) / sizeof(fns[0]); k++) {
			if (strlen(fns[k].name) == len &&
			    strncasecmp(ns, fns[k].name, len) == 0)
				break;
		}
		if (k == sizeof(fns) / sizeof(fns[0]))
			return 0;

		/* opacity() fades the filtered backdrop towards what the
		 * element's own background replaces anyway; with nothing to
		 * fade to here, it is dropped rather than guessed at. blur()
		 * is dropped for cost: it is the one function that is not a
		 * colour matrix (see nsk_fb_backdrop_filter()). A list of
		 * nothing else costs nothing -- no flush, no read-back. */
		if (strcmp(fns[k].name, "opacity") == 0 ||
		    strcmp(fns[k].name, "blur") == 0)
			continue;
		if (n == max)
			break;

		ops[n].kind = fns[k].kind;
		ops[n].amount = html_bdf_arg(a, e, fns[k].dflt, font_px);
		n++;
	}

	return n;
}


/**
 * Apply a box's `backdrop-filter` to what is painted under its border box.
 *
 * Runs before the box paints anything of its own: the backdrop is exactly
 * what the page has painted by then. The value arrives through the carrier
 * in customprops.h (NSCSS_BDF_CARRIER / NSCSS_BDF_PROP).
 *
 * tailwindcss.com's "Filters" demo is the case: a carousel of squares, each
 * a translucent white `backdrop-grayscale` / `backdrop-sepia` /
 * `backdrop-contrast-150` ... tile, slides over one photo, and the tile in the
 * middle is supposed to show the photo through its filter. Without this the
 * label above the tile changed and the photo never did. (Its `backdrop-blur-sm`
 * tile stays sharp: blur() is not done, see html_bdf_parse().)
 */
static void html_redraw_backdrop_filter(const html_content *html,
		struct box *box, int bx0, int by0, int bx1, int by1,
		const struct rect *clip, const struct redraw_context *ctx)
{
	css_color c = 0;
	char *value;
	struct nsk_bdf_op ops[16];
	int n;
	float font_px;

	if (box->style == NULL ||
	    css_computed_column_rule_color(box->style, &c) !=
			CSS_COLUMN_RULE_COLOR_COLOR ||
	    !NSCSS_BDF_IS_CARRIER(c))
		return;

	value = html_custom_prop(box->style, NSCSS_BDF_PROP,
			sizeof(NSCSS_BDF_PROP) - 1);
	value = html_custom_subst(box->style, value);
	if (value == NULL)
		return;

	font_px = FIXTOFLT(html->unit_len_ctx.font_size_default);
	if (font_px <= 0.0f)
		font_px = 16.0f;
	n = html_bdf_parse(value, font_px, ops,
			(int) (sizeof(ops) / sizeof(ops[0])));
	free(value);
	if (n == 0)
		return;

	if (bx0 < clip->x0) bx0 = clip->x0;
	if (by0 < clip->y0) by0 = clip->y0;
	if (bx1 > clip->x1) bx1 = clip->x1;
	if (by1 > clip->y1) by1 = clip->y1;
	if (bx0 >= bx1 || by0 >= by1)
		return;

	/* The pixels have to be on the surface before they can be read. */
	if (!knockout_plot_sync(ctx))
		return;
	nsk_fb_backdrop_filter(bx0, by0, bx1, by1, ops, n);
}


/**
 * Opacity inherited from the ancestors currently being painted, 0..255.
 *
 * CSS opacity applies to the element as a GROUP: everything in the subtree
 * fades with it, which is why a disabled `opacity-50` <button> must dim the
 * icon inside it, not just its own background. A true group needs the
 * subtree composited off-screen and blended once; multiplying the factor
 * down the tree instead is exact for a subtree whose parts do not overlap
 * -- an icon in a faded button -- and too light where they do.
 *
 * A module global rather than another recursion parameter, like
 * nsk_textclip: html_redraw_box() saves and restores it around the subtree.
 */
static int html_redraw_group_opacity = 255;


/**
 * Does this box merely BORROW the computed style of the element above it?
 *
 * Text boxes and the anonymous boxes layout generates share their parent's
 * style pointer rather than owning one, so any property read off them is the
 * parent element's answer a second time. For a property that composes down
 * the tree -- opacity, transform -- reading it again squares it.
 */
static bool html_box_borrows_style(const struct box *box)
{
	return box->type == BOX_TEXT ||
	       (box->parent != NULL && box->style == box->parent->style);
}


/**
 * Whether an ancestor has painted a background IMAGE over the flat colour the
 * redraw carries down as `current_background_color`.
 *
 * Only the rounded overflow clip reads it, and only to decline: it repaints
 * the corners of a box in that colour, which is honest over a flat backdrop
 * and a lie over a photograph. Set where the background is painted, saved and
 * restored around the subtree by html_redraw_box(), exactly like
 * html_redraw_group_opacity above.
 *
 * A gradient does not set it. It updates `current_background_color` to its
 * own average as it paints, so the colour is at least the right family, and
 * a card on a gradient is common enough that declining there would take most
 * of the feature with it.
 */
static bool html_redraw_bg_imaged = false;


/**
 * A box's own CSS opacity as 0..255 (255 = fully opaque).
 */
static int html_box_opacity(const css_computed_style *style)
{
	css_fixed o = INTTOFIX(1);
	int op;

	if (style == NULL ||
	    css_computed_opacity(style, &o) != CSS_OPACITY_SET)
		return 255;

	op = FIXTOINT(FMUL(o, INTTOFIX(255)));
	if (op < 0) op = 0;
	if (op > 255) op = 255;
	return op;
}


/* border-radius ----------------------------------------------------------
 *
 * The plot API's clip is a plain rectangle, so a rounded box cannot be
 * clipped the way the CSS model describes it. Instead the paint is split
 * into horizontal bands: for each run of rows whose horizontal extent inside
 * the rounded border box is the same, one band is handed to a callback. A box
 * with no radii is a single band, so the ordinary path stays a single
 * rectangle plot; a rounded one costs one band per row of its corner arcs and
 * still one for the straight middle.
 *
 * Three things follow the arcs, all through html_redraw_box_radii() and so
 * all under the one setting: the background fill and its gradient (below),
 * the frame (html_redraw_rounded_border()), and the corners of a box that
 * clips its own overflow (html_redraw_round_clip()). Not the box's shadow,
 * which stays a rectangle -- see the box-shadow commentary further down.
 *
 * OFF BY DEFAULT (the enable_border_radius setting; turned off wholesale on
 * 2026-07-31, given back as a switch on 2026-09-04): too slow to be the
 * default, and the result did not look good enough to pay for on every page.
 * Note that the cost is not only in the rounded boxes -- deciding whether a
 * box is rounded at all means reading four properties and resolving eight
 * lengths, and that runs for every box with a background on every repaint,
 * rounded or not. The gate in html_redraw_box_radii() is before that work, so
 * with the setting off nothing here costs anything.
 *
 * The libcss side is live either way: the four corner longhands always parse
 * and cascade, which costs nothing extra and keeps `border-radius` from being
 * an unknown property. Turning the setting on is what makes them paint.
 */

/* The rounded shape of one box: its border box in device px, plus the corner
 * radii indexed top-left, top-right, bottom-right, bottom-left (h is along
 * the box's horizontal axis, v the vertical). */
struct html_radii {
	int bx, by, bw, bh;
	int h[4];
	int v[4];
};

enum { RAD_TL = 0, RAD_TR, RAD_BR, RAD_BL };

/**
 * Read a box's border-radius into device px.
 *
 * Percentages resolve against the border box (horizontal radii against its
 * width, vertical against its height), and overlapping radii are scaled down
 * together per CSS Backgrounds 3 5.5, so that adjacent corners never claim
 * more than the side between them.
 *
 * \param style         computed style of the box being painted
 * \param unit_len_ctx  length conversion context
 * \param bx            border box left edge in device px
 * \param by            border box top edge in device px
 * \param bw            border box width in device px
 * \param bh            border box height in device px
 * \param out           receives the radii
 * \return true if any radius is non-zero; false leaves \a out undefined and
 *         means the caller should take its plain rectangle path -- which is
 *         always the answer while enable_border_radius is off
 */
/* `box-shadow` -- CSS Backgrounds 3, section 5.
 *
 * The plotters have no blur, so a shadow is painted as a small stack of flat
 * rectangles: the blur radius becomes HTML_SHADOW_STEPS nested bands, each
 * plotted TRANSLUCENT with the share of the shadow's opacity it has to add
 * over the wider bands under it, so the opacity falls off outwards. That is
 * exact for the `blur 0` case, which is the one pages use to draw a solid
 * outline, an inset frame, or (as `inset 0 0 0 100px white`) a cover.
 *
 * The bands used to be flattened against the background colour handed down
 * the redraw instead, on the grounds that the plotters had no per-pixel
 * alpha. They do -- libnsfb's fill blends a translucent colour -- and the
 * guessed backdrop was wrong wherever a box casts its shadow outside the
 * ancestor that painted that colour: cnn.com's `More` menu hangs out of the
 * black header onto the white page, so its `0 3px 8px #6a73810f` -- six per
 * cent of a pale grey, invisible in any other browser -- was flattened
 * against #0c0c0c and came out as a near-black nine-pixel band down each
 * side of the popup.
 *
 * Corner radii are not followed: the shadow is a rectangle even when the box
 * is round.
 */
#define HTML_SHADOW_STEPS 4

/** Fill one rectangle of a shadow, clipped. */
static void html_shadow_rect(const struct redraw_context *ctx, colour fill,
		int x0, int y0, int x1, int y1, const struct rect *clip)
{
	plot_style_t pstyle = {
		.fill_type = PLOT_OP_TYPE_SOLID,
		.fill_colour = fill,
	};
	struct rect r;

	if (x0 < clip->x0)
		x0 = clip->x0;
	if (y0 < clip->y0)
		y0 = clip->y0;
	if (x1 > clip->x1)
		x1 = clip->x1;
	if (y1 > clip->y1)
		y1 = clip->y1;

	if (x0 >= x1 || y0 >= y1)
		return;

	r.x0 = x0;
	r.y0 = y0;
	r.x1 = x1;
	r.y1 = y1;

	ctx->plot->rectangle(ctx, &pstyle, &r);
}

/** Fill the frame between an outer and an inner rectangle. */
static void html_shadow_frame(const struct redraw_context *ctx, colour fill,
		const struct rect *o, const struct rect *i,
		const struct rect *clip)
{
	/* The knock-out is only meaningful where it overlaps the shadow. An
	 * offset larger than the box -- `box-shadow: 0 -7px` on a 2px bar,
	 * which is how a page draws the second and third rules of a burger
	 * icon -- puts it entirely outside, and then the whole shadow shows.
	 * Clamping first also keeps the four bands from spanning the gap
	 * between the two rectangles. */
	struct rect in = *i;
	int iy0, iy1;

	if (in.x0 < o->x0) in.x0 = o->x0;
	if (in.y0 < o->y0) in.y0 = o->y0;
	if (in.x1 > o->x1) in.x1 = o->x1;
	if (in.y1 > o->y1) in.y1 = o->y1;

	if (in.x0 >= in.x1 || in.y0 >= in.y1) {
		/* Nothing survives inside: the whole box is shadow. */
		html_shadow_rect(ctx, fill, o->x0, o->y0, o->x1, o->y1, clip);
		return;
	}

	iy0 = in.y0;
	iy1 = in.y1;

	html_shadow_rect(ctx, fill, o->x0, o->y0, o->x1, iy0, clip);
	html_shadow_rect(ctx, fill, o->x0, iy1, o->x1, o->y1, clip);
	html_shadow_rect(ctx, fill, o->x0, iy0, in.x0, iy1, clip);
	html_shadow_rect(ctx, fill, in.x1, iy0, o->x1, iy1, clip);
}

/**
 * Paint the box-shadows of a box.
 *
 * \param inset_pass  false for the outer shadows, which go under the
 *                    background; true for the `inset` ones, which go over it
 *                    and under the content
 * \param bx,by,bw,bh the box the shadow is cast from -- the border box for an
 *                    outer shadow, the padding box for an inset one
 * \param clip        the clip already set on the plotter -- the box and its
 *                    descendants
 * \param hard_clip   the caller's clip, which an outer shadow may use the
 *                    whole of; NULL on the inset pass
 */
static void html_redraw_box_shadow(const struct box *box,
		const html_content *html, bool inset_pass,
		int bx, int by, int bw, int bh,
		const struct rect *clip, const struct rect *hard_clip,
		const struct redraw_context *ctx)
{
	const css_shadow_list *list = NULL;
	const struct rect *paint_clip = clip;
	struct rect wide;
	bool widened = false;
	uint32_t index;
	int n;

	if (box->style == NULL || bw <= 0 || bh <= 0)
		return;

	/* Fast mode: no shadows. One shadow is up to HTML_SHADOW_STEPS bands
	 * of four rectangles each -- sixteen fills for one decoration, on
	 * every repaint of every card on the page -- and the four lengths
	 * behind them are resolved before any of that is known to be
	 * visible. Both passes come through here, so this is the whole of it.
	 *
	 * Note it takes the covers with it: `inset 0 0 0 100px <colour>` is
	 * an idiom for flooding a box, and a box relying on that shows its
	 * own background instead. Accepted -- it is a decoration either way,
	 * and the alternative is a rule that keeps some shadows and not
	 * others, which is harder to predict than "off". */
	if (nsoption_bool(fast_mode))
		return;

	index = css_computed_box_shadow(box->style);
	if (index == 0)
		return;

	if (css_shadow_get(index, &list) != CSS_OK || list == NULL)
		return;

	/* An outer shadow lies OUTSIDE the box, so the clip the caller set --
	 * the box plus its descendants -- cuts it off; `overflow` clips a
	 * box's content, never the shadow the box itself casts. Widen the clip
	 * to cover the shadows, bounded by the caller's own clip, and put it
	 * back before returning. */
	if (inset_pass == false && hard_clip != NULL) {
		wide = *clip;

		for (n = 0; n < (int) list->n_shadows; n++) {
			const css_shadow *s = &list->shadows[n];
			const css_unit_ctx *uc = &html->unit_len_ctx;
			int dx, dy, blur, spread, out;

			if (s->inset)
				continue;

			dx = nscss_len2px_pct(box->style, uc, s->x, s->x_unit,
					0);
			dy = nscss_len2px_pct(box->style, uc, s->y, s->y_unit,
					0);
			blur = nscss_len2px_pct(box->style, uc, s->blur,
					s->blur_unit, 0);
			spread = nscss_len2px_pct(box->style, uc, s->spread,
					s->spread_unit, 0);
			out = (blur < 0 ? 0 : blur) + spread;

			if (bx + dx - out < wide.x0)
				wide.x0 = bx + dx - out;
			if (by + dy - out < wide.y0)
				wide.y0 = by + dy - out;
			if (bx + dx + bw + out > wide.x1)
				wide.x1 = bx + dx + bw + out;
			if (by + dy + bh + out > wide.y1)
				wide.y1 = by + dy + bh + out;
		}

		if (wide.x0 < hard_clip->x0) wide.x0 = hard_clip->x0;
		if (wide.y0 < hard_clip->y0) wide.y0 = hard_clip->y0;
		if (wide.x1 > hard_clip->x1) wide.x1 = hard_clip->x1;
		if (wide.y1 > hard_clip->y1) wide.y1 = hard_clip->y1;

		if (wide.x0 < wide.x1 && wide.y0 < wide.y1 &&
				(wide.x0 != clip->x0 || wide.y0 != clip->y0 ||
				 wide.x1 != clip->x1 || wide.y1 != clip->y1)) {
			if (ctx->plot->clip(ctx, &wide) == NSERROR_OK) {
				paint_clip = &wide;
				widened = true;
			}
		}
	}

	/* The list paints back to front: the first shadow written is the one
	 * on top. */
	for (n = (int) list->n_shadows - 1; n >= 0; n--) {
		const css_shadow *s = &list->shadows[n];
		const css_unit_ctx *uc = &html->unit_len_ctx;
		colour col;
		unsigned alpha;
		int dx, dy, blur, spread, step;

		if (s->inset != inset_pass)
			continue;

		if (s->has_color) {
			col = nscss_color_to_ns(s->color);
		} else {
			css_color cc;

			css_computed_color(box->style, &cc);
			col = nscss_color_to_ns(cc);
		}

		/* NetSurf colours carry INVERSE alpha in the top byte. */
		alpha = 255 - ((col >> 24) & 0xff);
		if (alpha == 0)
			continue;
		col &= 0x00ffffffu;

		dx = nscss_len2px_pct(box->style, uc, s->x, s->x_unit, 0);
		dy = nscss_len2px_pct(box->style, uc, s->y, s->y_unit, 0);
		blur = nscss_len2px_pct(box->style, uc, s->blur,
				s->blur_unit, 0);
		spread = nscss_len2px_pct(box->style, uc, s->spread,
				s->spread_unit, 0);

		if (blur < 0)
			blur = 0;

		for (step = HTML_SHADOW_STEPS - 1; step >= 0; step--) {
			/* Band `step` sits blur*step/STEPS beyond the sharp
			 * edge and carries the corresponding fraction of the
			 * shadow's opacity. With no blur only band 0 exists
			 * and it is the sharp shadow itself. */
			int out = (blur * step) / HTML_SHADOW_STEPS;
			unsigned want = alpha * (HTML_SHADOW_STEPS - step) /
					HTML_SHADOW_STEPS;
			unsigned had = alpha *
					(HTML_SHADOW_STEPS - step - 1) /
					HTML_SHADOW_STEPS;
			unsigned a;
			colour fill;
			struct rect o, i;

			if (step > 0 && blur == 0)
				continue;

			/* The bands are nested -- band `step` covers
			 * everything the narrower ones do -- so what this one
			 * has to add is only the difference between the
			 * opacity wanted here and the opacity the wider bands
			 * already laid down, composited: a = (want - had) /
			 * (1 - had). With no blur only band 0 is drawn and it
			 * carries the whole alpha. */
			if (blur == 0 || had >= 255)
				a = alpha;
			else
				a = (255u * (want - had)) / (255u - had);

			if (a == 0)
				continue;

			fill = col | ((255u - a) << 24);

			if (inset_pass == false) {
				o.x0 = bx + dx - spread - out;
				o.y0 = by + dy - spread - out;
				o.x1 = bx + dx + bw + spread + out;
				o.y1 = by + dy + bh + spread + out;

				/* Knock the box itself out, so a translucent
				 * shadow does not darken what is about to be
				 * painted over it anyway, and so a shadow
				 * offset to one side does not fill the box
				 * when the box's own background is
				 * transparent. */
				i.x0 = bx;
				i.y0 = by;
				i.x1 = bx + bw;
				i.y1 = by + bh;

				html_shadow_frame(ctx, fill, &o, &i,
						paint_clip);
			} else {
				/* The shadow is the part of the padding box
				 * NOT covered by the box shifted by the
				 * offset and pulled in by spread + blur. */
				o.x0 = bx;
				o.y0 = by;
				o.x1 = bx + bw;
				o.y1 = by + bh;

				i.x0 = bx + dx + spread + out;
				i.y0 = by + dy + spread + out;
				i.x1 = bx + dx + bw - spread - out;
				i.y1 = by + dy + bh - spread - out;

				if (i.x0 < o.x0)
					i.x0 = o.x0;
				if (i.y0 < o.y0)
					i.y0 = o.y0;
				if (i.x1 > o.x1)
					i.x1 = o.x1;
				if (i.y1 > o.y1)
					i.y1 = o.y1;

				html_shadow_frame(ctx, fill, &o, &i,
						paint_clip);
			}
		}
	}

	if (widened)
		ctx->plot->clip(ctx, clip);
}

/**
 * Paint the CSS outline of a box.
 *
 * `outline` was parsed, cascaded and computed all along -- F8 shows
 * `outline-style: solid outline-width: 1px outline-color: #ffc6c6c6` on the
 * box -- and then nothing ever drew it. Nobody noticed for as long as the
 * property was only a focus ring, but a design system draws the frame of a
 * card with it: Carbon's tile is `border: 0` plus
 * `outline: 1px solid var(--cds-border-tile-01)`, so every card on ibm.com's
 * "Save big on top products" row came out as floating text with no box round
 * it. Tailwind's `ring-*` and Material's outlined variants are the same
 * shape.
 *
 * The outline lies OUTSIDE the border box, offset by `outline-offset`, and it
 * is not clipped by the box's own `overflow` -- that clips content -- so the
 * clip is widened the way an outer box-shadow's is, bounded by the caller's.
 *
 * Approximations, both shared with the shadow painter above: the frame is
 * square even when the box has a border-radius, and every visible
 * outline-style is drawn solid (a dotted focus ring comes out solid, which is
 * visible in the right place rather than absent).
 *
 * \param bx,by,bw,bh the border box, in device px
 * \param clip        the clip already set on the plotter
 * \param hard_clip   the caller's clip, which the outline may use all of
 */
/* True when the box's outline reaches INTO its border box: any negative
 * `outline-offset` pulls the ring inward, so some of it lies over the box's
 * own background and children. Such a ring has to be painted AFTER them. */
static bool html_outline_is_inset(const struct box *box,
		const html_content *html)
{
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;

	if (box->style == NULL ||
	    css_computed_outline_style(box->style) == CSS_OUTLINE_STYLE_NONE)
		return false;
	if (css_computed_outline_offset(box->style, &value, &unit) !=
			CSS_OUTLINE_OFFSET_SET)
		return false;
	return FIXTOINT(css_unit_len2device_px(box->style,
			&html->unit_len_ctx, value, unit)) < 0;
}

/* A dotted or dashed outline ring between  o and  i, as runs of
 * rectangles -- the same lengths the border code uses: a dot is one
 * thickness long, a dash three, each followed by a gap of its own length.
 * The top and bottom runs span the corners; the sides fill in between. */
static void html_outline_dashes(const struct redraw_context *ctx, colour fill,
		const struct rect *o, const struct rect *i, int on,
		const struct rect *clip)
{
	int p;

	if (on < 1)
		on = 1;
	for (p = o->x0; p < o->x1; p += 2 * on) {
		int e = (p + on < o->x1) ? p + on : o->x1;

		html_shadow_rect(ctx, fill, p, o->y0, e, i->y0, clip);
		html_shadow_rect(ctx, fill, p, i->y1, e, o->y1, clip);
	}
	for (p = i->y0 + on; p < i->y1; p += 2 * on) {
		int e = (p + on < i->y1) ? p + on : i->y1;

		html_shadow_rect(ctx, fill, o->x0, p, i->x0, e, clip);
		html_shadow_rect(ctx, fill, i->x1, p, o->x1, e, clip);
	}
}

static void html_redraw_outline(const struct box *box,
		const html_content *html,
		int bx, int by, int bw, int bh,
		const struct rect *clip, const struct rect *hard_clip,
		const struct redraw_context *ctx)
{
	const struct rect *paint_clip = clip;
	struct rect outer, inner, wide;
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;
	css_color ccol = 0;
	bool widened = false;
	colour col;
	int w, off;

	if (box->style == NULL || bw <= 0 || bh <= 0)
		return;

	if (css_computed_outline_style(box->style) == CSS_OUTLINE_STYLE_NONE)
		return;

	css_computed_outline_width(box->style, &value, &unit);
	w = FIXTOINT(css_unit_len2device_px(box->style, &html->unit_len_ctx,
			value, unit));
	if (w <= 0)
		return;

	value = 0;
	unit = CSS_UNIT_PX;
	if (css_computed_outline_offset(box->style, &value, &unit) ==
			CSS_OUTLINE_OFFSET_SET) {
		off = FIXTOINT(css_unit_len2device_px(box->style,
				&html->unit_len_ctx, value, unit));
	} else {
		off = 0;
	}

	/* `invert` is the initial value and CSS 2.1's "XOR the pixels
	 * underneath"; no plotter can do that and no modern browser tries,
	 * so it means the element's own colour here -- which is also what
	 * `outline-color: auto` computes to. */
	switch (css_computed_outline_color(box->style, &ccol)) {
	case CSS_OUTLINE_COLOR_COLOR:
		break;
	default:
		css_computed_color(box->style, &ccol);
		break;
	}
	col = nscss_color_to_ns(ccol);

	/* `outline: 2px solid transparent` is the High Contrast idiom -- a ring
	 * that shows only where the OS repaints it. The plotters blend on the
	 * transparency byte, so it would come to nothing anyway; not asking
	 * them is cheaper and does not depend on every one of them agreeing. */
	if ((col & 0xff000000) == 0xff000000)
		return;

	/* A negative offset can eat the whole box; there is nothing left to
	 * draw once the inner edge has crossed the outer one. */
	inner.x0 = bx - off;
	inner.y0 = by - off;
	inner.x1 = bx + bw + off;
	inner.y1 = by + bh + off;

	outer.x0 = inner.x0 - w;
	outer.y0 = inner.y0 - w;
	outer.x1 = inner.x1 + w;
	outer.y1 = inner.y1 + w;

	if (outer.x0 >= outer.x1 || outer.y0 >= outer.y1)
		return;

	wide = *clip;
	if (outer.x0 < wide.x0) wide.x0 = outer.x0;
	if (outer.y0 < wide.y0) wide.y0 = outer.y0;
	if (outer.x1 > wide.x1) wide.x1 = outer.x1;
	if (outer.y1 > wide.y1) wide.y1 = outer.y1;

	if (hard_clip != NULL) {
		if (wide.x0 < hard_clip->x0) wide.x0 = hard_clip->x0;
		if (wide.y0 < hard_clip->y0) wide.y0 = hard_clip->y0;
		if (wide.x1 > hard_clip->x1) wide.x1 = hard_clip->x1;
		if (wide.y1 > hard_clip->y1) wide.y1 = hard_clip->y1;
	}

	if (wide.x0 >= wide.x1 || wide.y0 >= wide.y1)
		return;

	if ((wide.x0 != clip->x0 || wide.y0 != clip->y0 ||
	     wide.x1 != clip->x1 || wide.y1 != clip->y1) &&
			ctx->plot->clip(ctx, &wide) == NSERROR_OK) {
		paint_clip = &wide;
		widened = true;
	}

	/* The ring used to be solid whatever the style: the dashed focus
	 * rings and the `outline: 1px dashed` debugging frames were drawn as
	 * plain rules. double/groove/ridge/inset/outset stay solid. */
	switch (css_computed_outline_style(box->style)) {
	case CSS_OUTLINE_STYLE_DOTTED:
		html_outline_dashes(ctx, col, &outer, &inner, w, paint_clip);
		break;
	case CSS_OUTLINE_STYLE_DASHED:
		html_outline_dashes(ctx, col, &outer, &inner, 3 * w, paint_clip);
		break;
	default:
		html_shadow_frame(ctx, col, &outer, &inner, paint_clip);
		break;
	}

	if (widened)
		ctx->plot->clip(ctx, clip);
}

/* Set while a box is painted with its edges mirrored (HTML_TURN_FLIP).
 * border-radius is read from the computed style rather than held on the box,
 * so the corners are exchanged where they are resolved. */
static bool html_turn_mirror_x, html_turn_mirror_y;


static bool html_redraw_box_radii(const css_computed_style *style,
		const css_unit_ctx *unit_len_ctx,
		int bx, int by, int bw, int bh,
		struct html_radii *out)
{
	static const struct {
		uint8_t (*get)(const css_computed_style *style,
				css_fixed *h, css_unit *hu,
				css_fixed *v, css_unit *vu);
	} corner[4] = {
		{ css_computed_border_top_left_radius },
		{ css_computed_border_top_right_radius },
		{ css_computed_border_bottom_right_radius },
		{ css_computed_border_bottom_left_radius }
	};
	double f = 1.0;
	bool any = false;
	int i;

	/* The switch is read here, before the four property reads and eight
	 * length resolutions below: off has to cost nothing on a page that
	 * never wanted rounded corners. Part of the fast mode bundle -- the
	 * per-box probe is exactly the kind of per-repaint work that mode is
	 * for. */
	if (!nsoption_fast_off(enable_border_radius))
		return false;

	if (style == NULL || bw <= 0 || bh <= 0)
		return false;

	out->bx = bx;
	out->by = by;
	out->bw = bw;
	out->bh = bh;

	for (i = 0; i < 4; i++) {
		css_fixed h = 0, v = 0;
		css_unit hu = CSS_UNIT_PX, vu = CSS_UNIT_PX;

		corner[i].get(style, &h, &hu, &v, &vu);

		out->h[i] = nscss_len2px_pct(style, unit_len_ctx, h, hu, bw);
		out->v[i] = nscss_len2px_pct(style, unit_len_ctx, v, vu, bh);

		if (out->h[i] < 0)
			out->h[i] = 0;
		if (out->v[i] < 0)
			out->v[i] = 0;

		/* A corner needs both radii to round at all. */
		if (out->h[i] == 0 || out->v[i] == 0)
			out->h[i] = out->v[i] = 0;

		if (out->h[i] > 0)
			any = true;
	}

	if (!any)
		return false;

	/* A mirrored box's corners swap across the axis it is mirrored in --
	 * the same permutation its borders get, and the reason a half-turned
	 * leaf needs no raster at all. */
	if (html_turn_mirror_x || html_turn_mirror_y) {
		static const uint8_t across_x[4] = { RAD_TR, RAD_TL,
						     RAD_BL, RAD_BR };
		static const uint8_t across_y[4] = { RAD_BL, RAD_BR,
						     RAD_TR, RAD_TL };
		int h[4], v[4];

		for (i = 0; i < 4; i++) {
			int j = i;

			if (html_turn_mirror_x)
				j = across_x[j];
			if (html_turn_mirror_y)
				j = across_y[j];

			h[i] = out->h[j];
			v[i] = out->v[j];
		}

		for (i = 0; i < 4; i++) {
			out->h[i] = h[i];
			out->v[i] = v[i];
		}
	}

	/* Scale-down factor: the smallest ratio of a side's length to the sum
	 * of the two radii along it. */
	{
		const int sum[4] = {
			out->h[RAD_TL] + out->h[RAD_TR],	/* top */
			out->v[RAD_TR] + out->v[RAD_BR],	/* right */
			out->h[RAD_BL] + out->h[RAD_BR],	/* bottom */
			out->v[RAD_TL] + out->v[RAD_BL]		/* left */
		};
		const int side[4] = { bw, bh, bw, bh };

		for (i = 0; i < 4; i++) {
			if (sum[i] > side[i]) {
				double r = (double) side[i] / sum[i];
				if (r < f)
					f = r;
			}
		}
	}

	if (f < 1.0) {
		for (i = 0; i < 4; i++) {
			out->h[i] = (int) (out->h[i] * f);
			out->v[i] = (int) (out->v[i] * f);
		}
	}

	return true;
}


/**
 * Horizontal extent of a rounded border box at one row.
 *
 * \param rad  corner radii
 * \param bx   border box left edge (device px)
 * \param by   border box top edge
 * \param bw   border box width
 * \param bh   border box height
 * \param y    row to measure
 * \param x0   receives the left edge of the box at \a y
 * \param x1   receives the right edge (exclusive)
 */
static void html_redraw_radii_row(const struct html_radii *rad,
		int bx, int by, int bw, int bh, int y, int *x0, int *x1)
{
	int left = 0, right = 0;
	int i;

	for (i = 0; i < 4; i++) {
		int rh = rad->h[i];
		int rv = rad->v[i];
		int dy;		/* distance from the row to the arc's centre */
		double t, inset;

		if (rh == 0 || rv == 0)
			continue;

		if (i == RAD_TL || i == RAD_TR) {
			int centre = by + rv;
			if (y >= centre)
				continue;
			dy = centre - y;
		} else {
			int centre = by + bh - rv;
			if (y < centre)
				continue;
			dy = y - centre + 1;	/* row covers [y, y+1) */
		}

		if (dy > rv)
			dy = rv;

		/* x = rh * (1 - sqrt(1 - (dy/rv)^2)) in from the side */
		t = (double) dy / rv;
		inset = rh * (1.0 - sqrt(1.0 - t * t));

		if (i == RAD_TL || i == RAD_BL) {
			if ((int) inset > left)
				left = (int) inset;
		} else {
			if ((int) inset > right)
				right = (int) inset;
		}
	}

	*x0 = bx + left;
	*x1 = bx + bw - right;
}


/**
 * Split a rounded box into horizontal bands and hand each to \a paint.
 *
 * Rows whose extent is identical are coalesced, so the straight middle of the
 * box is one band and only the corner arcs cost a band per row.
 *
 * \param rad    the box's rounded shape, or NULL for a plain rectangle
 * \param clip   region being painted; bands never leave it
 * \param paint  called per band; returns false to abort
 * \param pw     opaque argument for \a paint
 * \return false if \a paint failed
 */
static bool html_redraw_rounded_bands(const struct html_radii *rad,
		const struct rect *clip,
		bool (*paint)(void *pw, const struct rect *band), void *pw)
{
	struct rect band;
	int bx, by, bw, bh;
	int y;

	if (rad == NULL)
		return paint(pw, clip);

	bx = rad->bx;
	by = rad->by;
	bw = rad->bw;
	bh = rad->bh;

	y = clip->y0;
	while (y < clip->y1) {
		int x0, x1, y2;

		html_redraw_radii_row(rad, bx, by, bw, bh, y, &x0, &x1);

		/* coalesce the rows that share this extent */
		y2 = y + 1;
		while (y2 < clip->y1) {
			int nx0, nx1;
			html_redraw_radii_row(rad, bx, by, bw, bh, y2,
					&nx0, &nx1);
			if (nx0 != x0 || nx1 != x1)
				break;
			y2++;
		}

		if (x0 < clip->x0)
			x0 = clip->x0;
		if (x1 > clip->x1)
			x1 = clip->x1;

		if (x0 < x1) {
			band.x0 = x0;
			band.x1 = x1;
			band.y0 = y;
			band.y1 = y2;
			if (!paint(pw, &band))
				return false;
		}

		y = y2;
	}

	return true;
}


struct html_radii_fill {
	const struct redraw_context *ctx;
	plot_style_t pstyle;
};

static bool html_redraw_radii_fill_band(void *pw, const struct rect *band)
{
	struct html_radii_fill *f = pw;

	return f->ctx->plot->rectangle(f->ctx, &f->pstyle, band) ==
			NSERROR_OK;
}


/* Rounded frames, and rounded overflow clipping ---------------------------
 *
 * Both are the background fill's trick again: the plotters clip to a
 * rectangle, so anything that has to follow a corner arc is emitted as a
 * stack of horizontal bands, one per run of rows that share an extent. Both
 * are reached only through html_redraw_box_radii(), so both are off with the
 * enable_border_radius setting and cost nothing there.
 */

/** Fill one band of a rounded shape, clipped. */
static void html_radii_band(const struct redraw_context *ctx,
		plot_style_t *pstyle, colour c,
		int x0, int y0, int x1, int y1, const struct rect *clip)
{
	struct rect r;

	if (x0 < clip->x0) x0 = clip->x0;
	if (y0 < clip->y0) y0 = clip->y0;
	if (x1 > clip->x1) x1 = clip->x1;
	if (y1 > clip->y1) y1 = clip->y1;

	if (x0 >= x1 || y0 >= y1)
		return;

	pstyle->fill_colour = c;
	r.x0 = x0;
	r.y0 = y0;
	r.x1 = x1;
	r.y1 = y1;

	ctx->plot->rectangle(ctx, pstyle, &r);
}


/**
 * Which side's colour a sliver of the frame takes.
 *
 * Normally its own. A frame written as one edge -- `border-bottom` under a
 * rounded box, the underline idiom -- has no colour on the sides it curves
 * through, and drawing nothing there would break the curve in two, so the
 * near horizontal edge lends it one.
 *
 * \return a side index, or -1 for nothing to draw
 */
static int html_radii_seg_side(const bool *has, int s, bool top_half)
{
	if (has[s])
		return s;
	if (top_half)
		return has[TOP] ? TOP : -1;
	return has[BOTTOM] ? BOTTOM : -1;
}


/* Antialiased arcs --------------------------------------------------------
 *
 * The bands are exact along a straight edge and a staircase around an arc.
 * The frontend has a rasteriser that can do better: framebuffer_plot_path()
 * puts the path through plutovg, which resolves coverage analytically -- 256
 * levels, not the handful supersampling would buy -- and composites the
 * result over the framebuffer with alpha.
 *
 * It is handed the arcs and nothing else. plutovg rasterises per pixel over
 * the path's bounding box and blits the result, so giving it a whole card
 * would be far dearer than the runs libnsfb fills for the straight parts. So
 * the box is cut at the four corner squares: each corner is one small path
 * whose bounding box is that square, and everything between them is
 * rectangles. That is FEWER plot calls than the bands it replaces, not more
 * -- at most four paths and seven rectangles for a background, four paths and
 * four rectangles for a frame, four paths and nothing else for the overflow
 * clip, against one band per row of every arc.
 *
 * Two things stay on the bands. A gradient background is painted by
 * nsk_gradient_plot() band by band and there is no paint server here to hand
 * it to; a frame whose sides differ in colour would need each corner split
 * along its diagonal, which a single fill cannot do. Their arcs keep the
 * staircase, and both are rare enough that it is not worth more than this
 * sentence.
 */

/** Bezier handle length for a quarter circle, as a fraction of the radius. */
#define NSK_KAPPA 0.5523f

/** Floats one corner contour needs; see html_radii_quarter(). */
#define HTML_RADII_QUARTER_FLOATS 14
/** Floats a corner square's own rectangle needs, as a closed contour. */
#define HTML_RADII_RECT_FLOATS 13


/**
 * Can this shape be cut into four corner squares and a set of rectangles?
 *
 * The cut needs the four squares to be pairwise disjoint. Opposite corners on
 * one side are already kept apart by the scale-down in
 * html_redraw_box_radii(), but corners across a diagonal are not: a shape
 * like `border-radius: 100% 0 100% 0` has a top-left square covering the
 * whole box. Such a shape keeps the bands.
 */
static bool html_radii_aa_ok(const struct redraw_context *ctx,
		const struct html_radii *r)
{
	int t, bo, l, ri;

	if (ctx->plot->path == NULL)
		return false;

	t  = (r->v[RAD_TL] > r->v[RAD_TR]) ? r->v[RAD_TL] : r->v[RAD_TR];
	bo = (r->v[RAD_BL] > r->v[RAD_BR]) ? r->v[RAD_BL] : r->v[RAD_BR];
	l  = (r->h[RAD_TL] > r->h[RAD_BL]) ? r->h[RAD_TL] : r->h[RAD_BL];
	ri = (r->h[RAD_TR] > r->h[RAD_BR]) ? r->h[RAD_TR] : r->h[RAD_BR];

	return (t + bo <= r->bh) && (l + ri <= r->bw);
}


/** Centre of one corner's arc; the square it lives in is centre-to-edge. */
static void html_radii_centre(const struct html_radii *r, int i,
		float *cx, float *cy, float *sx, float *sy)
{
	*sx = (i == RAD_TL || i == RAD_BL) ? -1.0f : 1.0f;
	*sy = (i == RAD_TL || i == RAD_TR) ? -1.0f : 1.0f;
	*cx = (*sx < 0.0f) ? (float) (r->bx + r->h[i])
			   : (float) (r->bx + r->bw - r->h[i]);
	*cy = (*sy < 0.0f) ? (float) (r->by + r->v[i])
			   : (float) (r->by + r->bh - r->v[i]);
}


/**
 * One corner's quarter ellipse as a closed contour: the arc, and the two
 * radii back to its centre.
 *
 * \param p   destination, at least HTML_RADII_QUARTER_FLOATS floats
 * \param cx  arc centre
 * \param cy  arc centre
 * \param sx  -1 for a corner on the left of the box, +1 on the right
 * \param sy  -1 for a corner at the top, +1 at the bottom
 * \param rh  horizontal radius
 * \param rv  vertical radius
 * \return number of floats written
 */
static unsigned int html_radii_quarter(float *p, float cx, float cy,
		float sx, float sy, float rh, float rv)
{
	unsigned int i = 0;

	p[i++] = PLOTTER_PATH_MOVE;
	p[i++] = cx;                 p[i++] = cy;
	p[i++] = PLOTTER_PATH_LINE;
	p[i++] = cx + sx * rh;       p[i++] = cy;
	p[i++] = PLOTTER_PATH_BEZIER;
	p[i++] = cx + sx * rh;             p[i++] = cy + sy * rv * NSK_KAPPA;
	p[i++] = cx + sx * rh * NSK_KAPPA; p[i++] = cy + sy * rv;
	p[i++] = cx;                       p[i++] = cy + sy * rv;
	p[i++] = PLOTTER_PATH_CLOSE;

	return i;
}


/** One corner square as a closed rectangular contour. */
static unsigned int html_radii_corner_rect(float *p, float cx, float cy,
		float sx, float sy, float rh, float rv)
{
	unsigned int i = 0;

	p[i++] = PLOTTER_PATH_MOVE;
	p[i++] = cx;           p[i++] = cy;
	p[i++] = PLOTTER_PATH_LINE;
	p[i++] = cx + sx * rh; p[i++] = cy;
	p[i++] = PLOTTER_PATH_LINE;
	p[i++] = cx + sx * rh; p[i++] = cy + sy * rv;
	p[i++] = PLOTTER_PATH_LINE;
	p[i++] = cx;           p[i++] = cy + sy * rv;
	p[i++] = PLOTTER_PATH_CLOSE;

	return i;
}


/**
 * Hand one corner contour to the path plotter.
 *
 * \a clip is passed as the plot's own clip path rather than by moving the
 * plotter's clip rectangle. The plotter clip already holds the damage rect
 * this repaint is confined to, and the callers must not disturb it -- but
 * they are working inside something narrower than that (the background
 * positioning area, which `background-clip` can pull in to the padding edge),
 * and a corner arc has to stay inside it too.
 */
static void html_radii_aa_plot(const struct redraw_context *ctx, colour c,
		const float *p, unsigned int n, const struct rect *clip)
{
	static const float ident[6] = { 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f };
	plot_style_t pstyle = {
		.fill_type = PLOT_OP_TYPE_SOLID,
		.stroke_type = PLOT_OP_TYPE_NONE,
		/* framebuffer_plot_path() ignores stroke_type -- svgtiny never
		 * sets it -- and decides by the colour instead. A zeroed
		 * stroke_colour is not "no pen": zero is opaque black in the
		 * inverse-alpha encoding, and a zero width is then widened to
		 * a hairline, so every contour came back outlined. */
		.stroke_colour = NS_TRANSPARENT,
		.fill_even_odd = true,
	};
	plot_clip_path_t cp;
	float box[HTML_RADII_RECT_FLOATS];
	unsigned int i = 0;

	box[i++] = PLOTTER_PATH_MOVE;
	box[i++] = (float) clip->x0; box[i++] = (float) clip->y0;
	box[i++] = PLOTTER_PATH_LINE;
	box[i++] = (float) clip->x1; box[i++] = (float) clip->y0;
	box[i++] = PLOTTER_PATH_LINE;
	box[i++] = (float) clip->x1; box[i++] = (float) clip->y1;
	box[i++] = PLOTTER_PATH_LINE;
	box[i++] = (float) clip->x0; box[i++] = (float) clip->y1;
	box[i++] = PLOTTER_PATH_CLOSE;

	cp.path = box;
	cp.path_length = i;
	cp.even_odd = false;
	cp.subtract = false;

	pstyle.fill_colour = c;
	pstyle.clip_paths = &cp;
	pstyle.clip_path_count = 1;

	ctx->plot->path(ctx, &pstyle, p, n, ident);
}


/**
 * Paint a rounded shape in one flat colour, arcs antialiased.
 *
 * Seven rectangles for everything that is not a corner -- the middle slab,
 * the strip between each pair of corners, and the two fillers beside a corner
 * whose neighbour is rounder than it is -- and one quarter ellipse per
 * corner. Every piece is disjoint from every other, which matters: the fill
 * colour can be translucent (`opacity` is folded into it), and an overlap
 * would blend twice.
 *
 * \return false if the shape cannot be cut this way; the caller keeps bands
 */
static bool html_radii_aa_solid(const struct redraw_context *ctx, colour c,
		const struct html_radii *r, const struct rect *clip)
{
	plot_style_t pstyle = {
		.fill_type = PLOT_OP_TYPE_SOLID,
		.stroke_type = PLOT_OP_TYPE_NONE,
	};
	const int x0 = r->bx, y0 = r->by;
	const int x1 = r->bx + r->bw, y1 = r->by + r->bh;
	int t, bo, i;

	if (!html_radii_aa_ok(ctx, r))
		return false;

	t  = (r->v[RAD_TL] > r->v[RAD_TR]) ? r->v[RAD_TL] : r->v[RAD_TR];
	bo = (r->v[RAD_BL] > r->v[RAD_BR]) ? r->v[RAD_BL] : r->v[RAD_BR];

	/* the middle slab, full width */
	html_radii_band(ctx, &pstyle, c, x0, y0 + t, x1, y1 - bo, clip);

	/* between the two top corners, and beside whichever is the shorter */
	html_radii_band(ctx, &pstyle, c, x0 + r->h[RAD_TL], y0,
			x1 - r->h[RAD_TR], y0 + t, clip);
	html_radii_band(ctx, &pstyle, c, x0, y0 + r->v[RAD_TL],
			x0 + r->h[RAD_TL], y0 + t, clip);
	html_radii_band(ctx, &pstyle, c, x1 - r->h[RAD_TR],
			y0 + r->v[RAD_TR], x1, y0 + t, clip);

	/* and the same along the bottom */
	html_radii_band(ctx, &pstyle, c, x0 + r->h[RAD_BL], y1 - bo,
			x1 - r->h[RAD_BR], y1, clip);
	html_radii_band(ctx, &pstyle, c, x0, y1 - bo,
			x0 + r->h[RAD_BL], y1 - r->v[RAD_BL], clip);
	html_radii_band(ctx, &pstyle, c, x1 - r->h[RAD_BR], y1 - bo,
			x1, y1 - r->v[RAD_BR], clip);

	for (i = 0; i < 4; i++) {
		float p[HTML_RADII_QUARTER_FLOATS];
		float cx, cy, sx, sy;

		if (r->h[i] == 0 || r->v[i] == 0)
			continue;

		html_radii_centre(r, i, &cx, &cy, &sx, &sy);
		html_radii_aa_plot(ctx, c, p,
				html_radii_quarter(p, cx, cy, sx, sy,
					(float) r->h[i], (float) r->v[i]),
				clip);
	}

	return true;
}


/**
 * Paint a rounded frame in one flat colour, arcs antialiased.
 *
 * Four straight strips and, per corner, the annulus between the two arcs --
 * which are concentric, because the inner radius is the outer one less the
 * border in front of it. A corner whose border is thicker than its radius has
 * no inner arc there at all: the padding box does not reach into that square,
 * so the whole quarter is frame.
 *
 * Unlike the fill above, the pieces here are allowed to touch: the colour has
 * already been flattened against the backdrop by the caller, so painting a
 * pixel twice paints it the same.
 *
 * \return false if the shape cannot be cut this way; the caller keeps bands
 */
static bool html_radii_aa_ring(const struct redraw_context *ctx, colour c,
		const struct html_radii *out, const struct html_radii *in,
		int bl, int bt, int br, int bb, const struct rect *clip)
{
	plot_style_t pstyle = {
		.fill_type = PLOT_OP_TYPE_SOLID,
		.stroke_type = PLOT_OP_TYPE_NONE,
	};
	const int x0 = out->bx, y0 = out->by;
	const int x1 = out->bx + out->bw, y1 = out->by + out->bh;
	int i;

	if (!html_radii_aa_ok(ctx, out))
		return false;

	html_radii_band(ctx, &pstyle, c, x0 + out->h[RAD_TL], y0,
			x1 - out->h[RAD_TR], y0 + bt, clip);
	html_radii_band(ctx, &pstyle, c, x0 + out->h[RAD_BL], y1 - bb,
			x1 - out->h[RAD_BR], y1, clip);
	html_radii_band(ctx, &pstyle, c, x0, y0 + out->v[RAD_TL],
			x0 + bl, y1 - out->v[RAD_BL], clip);
	html_radii_band(ctx, &pstyle, c, x1 - br, y0 + out->v[RAD_TR],
			x1, y1 - out->v[RAD_BR], clip);

	for (i = 0; i < 4; i++) {
		float p[2 * HTML_RADII_QUARTER_FLOATS];
		float cx, cy, sx, sy;
		unsigned int n;

		if (out->h[i] == 0 || out->v[i] == 0)
			continue;

		html_radii_centre(out, i, &cx, &cy, &sx, &sy);
		n = html_radii_quarter(p, cx, cy, sx, sy,
				(float) out->h[i], (float) out->v[i]);

		/* The hole, when the padding box reaches this far out. */
		if (in->h[i] > 0 && in->v[i] > 0)
			n += html_radii_quarter(p + n, cx, cy, sx, sy,
					(float) in->h[i], (float) in->v[i]);

		html_radii_aa_plot(ctx, c, p, n, clip);
	}

	return true;
}


/**
 * Cut the four corners off a box, arcs antialiased.
 *
 * The wedge is the corner square with the quarter ellipse taken out of it:
 * two contours filled even-odd, so no clip juggling is needed and the path's
 * bounding box is the square rather than the whole box.
 *
 * \return false if the shape cannot be cut this way; the caller keeps bands
 */
static bool html_radii_aa_wedges(const struct redraw_context *ctx, colour c,
		const struct html_radii *r, const struct rect *clip)
{
	int i;

	if (!html_radii_aa_ok(ctx, r))
		return false;

	for (i = 0; i < 4; i++) {
		float p[HTML_RADII_RECT_FLOATS + HTML_RADII_QUARTER_FLOATS];
		float cx, cy, sx, sy;
		unsigned int n;

		if (r->h[i] == 0 || r->v[i] == 0)
			continue;

		html_radii_centre(r, i, &cx, &cy, &sx, &sy);
		n = html_radii_corner_rect(p, cx, cy, sx, sy,
				(float) r->h[i], (float) r->v[i]);
		n += html_radii_quarter(p + n, cx, cy, sx, sy,
				(float) r->h[i], (float) r->v[i]);

		html_radii_aa_plot(ctx, c, p, n, clip);
	}

	return true;
}


/**
 * Paint the frame of a box that has border-radius.
 *
 * The frame is the ring between two rounded rectangles: the border box, and
 * the padding box with every radius reduced by the border standing in front
 * of it (CSS Backgrounds 3, 5.4 -- a radius smaller than its own border
 * leaves that corner square on the inside, which is what the spec asks for
 * and what makes a thick frame look mitred). Both are measured per row, so a
 * row inside the padding box contributes two bands, one down each side, and a
 * row above or below it one band spanning the whole width.
 *
 * Only a frame whose sides are all `solid` (or absent) is painted here.
 * `dotted`, `dashed`, `double` and the 3D styles go back to the square
 * painter in redraw_border.c: they are drawn as a patterned stroke along a
 * straight line, which a stack of bands cannot carry.
 *
 * Corner colour is decided by row rather than by mitre -- a row above the
 * padding box is the top colour, one below it the bottom, the side bands
 * between them their own side's. Exact for the single-colour frame every
 * rounded box in the wild wears; a horizontal split rather than a diagonal
 * one where the four colours differ.
 *
 * \param box            the box being framed
 * \param unit_len_ctx   length conversion context
 * \param bx,by,bw,bh    its border box in device px
 * \param bl,bt,br,bb    its border widths in device px
 * \param bg             backdrop, for flattening a translucent border colour
 * \param clip           region being painted; bands never leave it
 * \param ctx            current redraw context
 * \return false if this is not a frame the function can paint, and the caller
 *         must fall back to html_redraw_borders()
 */
static bool html_redraw_rounded_border(struct box *box,
		const css_unit_ctx *unit_len_ctx,
		int bx, int by, int bw, int bh,
		int bl, int bt, int br, int bb,
		colour bg, const struct rect *clip,
		const struct redraw_context *ctx)
{
	plot_style_t pstyle = {
		.fill_type = PLOT_OP_TYPE_SOLID,
		.stroke_type = PLOT_OP_TYPE_NONE,
	};
	const int w[4] = { bt, br, bb, bl };	/* TOP RIGHT BOTTOM LEFT */
	struct html_radii out, in;
	colour col[4];
	bool has[4];
	int ibx, iby, ibw, ibh;
	int y, ylim;
	int i;

	/* `border-image` replaces the colour paint outright; that is the
	 * square painter's own extension and it keeps it. */
	if (box->border_gradient != NULL)
		return false;

	if (!html_redraw_box_radii(box->style, unit_len_ctx,
			bx, by, bw, bh, &out))
		return false;

	for (i = 0; i < 4; i++) {
		enum css_border_style_e st = box->border[i].style;

		has[i] = (w[i] > 0) &&
			 (st != CSS_BORDER_STYLE_NONE) &&
			 (st != CSS_BORDER_STYLE_HIDDEN) &&
			 (nscss_color_is_transparent(box->border[i].c) ==
					false);

		if (has[i] && st != CSS_BORDER_STYLE_SOLID)
			return false;

		col[i] = has[i] ? nsk_blend_bg(
				nscss_color_to_ns(box->border[i].c), bg) : 0;
	}

	if (!has[TOP] && !has[RIGHT] && !has[BOTTOM] && !has[LEFT])
		return true;	/* rounded, and nothing to draw */

	ibx = bx + bl;
	iby = by + bt;
	ibw = bw - bl - br;
	ibh = bh - bt - bb;

	in = out;
	in.bx = ibx;
	in.by = iby;
	in.bw = ibw;
	in.bh = ibh;
	in.h[RAD_TL] = out.h[RAD_TL] - bl;  in.v[RAD_TL] = out.v[RAD_TL] - bt;
	in.h[RAD_TR] = out.h[RAD_TR] - br;  in.v[RAD_TR] = out.v[RAD_TR] - bt;
	in.h[RAD_BR] = out.h[RAD_BR] - br;  in.v[RAD_BR] = out.v[RAD_BR] - bb;
	in.h[RAD_BL] = out.h[RAD_BL] - bl;  in.v[RAD_BL] = out.v[RAD_BL] - bb;

	for (i = 0; i < 4; i++) {
		if (in.h[i] < 0)
			in.h[i] = 0;
		if (in.v[i] < 0)
			in.v[i] = 0;
		/* a corner needs both radii to round at all */
		if (in.h[i] == 0 || in.v[i] == 0)
			in.h[i] = in.v[i] = 0;
	}

	/* One colour on every visible side is what a rounded frame is in
	 * practice, and it is the case the arc rasteriser can take: a single
	 * fill per corner. Four different colours would need each corner cut
	 * along its diagonal, so those keep the bands below. */
	{
		colour one = 0;
		bool have = false;
		bool uniform = true;

		for (i = 0; i < 4; i++) {
			if (!has[i])
				continue;
			if (!have) {
				one = col[i];
				have = true;
			} else if (col[i] != one) {
				uniform = false;
			}
		}

		if (have && uniform && html_radii_aa_ring(ctx, one, &out, &in,
				bl, bt, br, bb, clip))
			return true;
	}

	y = (by > clip->y0) ? by : clip->y0;
	ylim = (by + bh < clip->y1) ? by + bh : clip->y1;

	while (y < ylim) {
		int ox0, ox1, ix0 = 0, ix1 = 0;
		bool hole = (ibw > 0) && (ibh > 0) &&
				(y >= iby) && (y < iby + ibh);
		int y2;

		html_redraw_radii_row(&out, bx, by, bw, bh, y, &ox0, &ox1);
		if (hole)
			html_redraw_radii_row(&in, ibx, iby, ibw, ibh, y,
					&ix0, &ix1);

		/* coalesce the rows that share this pair of extents */
		for (y2 = y + 1; y2 < ylim; y2++) {
			int nox0, nox1, nix0 = 0, nix1 = 0;
			bool nhole = (ibw > 0) && (ibh > 0) &&
					(y2 >= iby) && (y2 < iby + ibh);

			html_redraw_radii_row(&out, bx, by, bw, bh, y2,
					&nox0, &nox1);
			if (nhole)
				html_redraw_radii_row(&in, ibx, iby, ibw, ibh,
						y2, &nix0, &nix1);

			if (nox0 != ox0 || nox1 != ox1 || nhole != hole ||
					nix0 != ix0 || nix1 != ix1)
				break;
		}

		if (!hole) {
			/* the cap above or below the padding box */
			int s = (y < iby) ? TOP : BOTTOM;

			if (has[s])
				html_radii_band(ctx, &pstyle, col[s],
						ox0, y, ox1, y2, clip);
		} else {
			bool top_half = (y - by) * 2 < bh;
			int s;

			if (ix0 > ox0) {
				s = html_radii_seg_side(has, LEFT, top_half);
				if (s >= 0)
					html_radii_band(ctx, &pstyle, col[s],
							ox0, y, ix0, y2, clip);
			}
			if (ix1 < ox1) {
				s = html_radii_seg_side(has, RIGHT, top_half);
				if (s >= 0)
					html_radii_band(ctx, &pstyle, col[s],
							ix1, y, ox1, y2, clip);
			}
		}

		y = y2;
	}

	return true;
}


/**
 * Round off the corners of a box that clips its overflow.
 *
 * `overflow: hidden` on a rounded box clips its children to the rounded
 * shape, not to the padding rectangle. The plotters cannot do that -- their
 * clip is a rectangle and the subtree is painted once -- so the corners are
 * cut afterwards instead: the four wedges between the padding rectangle and
 * the rounded shape are painted back out to the backdrop, and the frame is
 * put back on top of them, because the children were clipped to the padding
 * box and one of them may have covered it.
 *
 * The wedges are the one place in the whole feature that has to guess. What
 * belongs there is whatever an ancestor painted, and the only thing the
 * redraw carries down is a flat colour: exact under the flat page or card
 * this idiom is nearly always used on, an average under a gradient. Under a
 * background IMAGE it would be a wrong-coloured wedge over a photograph --
 * worse than the square corner it set out to fix -- so the caller skips this
 * entirely there and the box keeps the corners it has today.
 *
 * Cost is the wedges only: the rows that are neither a corner arc nor beside
 * one produce no band at all.
 */
static void html_redraw_round_clip(struct box *box,
		const css_unit_ctx *unit_len_ctx,
		int bx, int by, int bw, int bh,
		int bl, int bt, int br, int bb,
		colour bg, const struct rect *clip,
		const struct redraw_context *ctx)
{
	plot_style_t pstyle = {
		.fill_type = PLOT_OP_TYPE_SOLID,
		.stroke_type = PLOT_OP_TYPE_NONE,
	};
	struct html_radii out;
	int y, ylim;

	if (!html_redraw_box_radii(box->style, unit_len_ctx,
			bx, by, bw, bh, &out))
		return;

	if (html_radii_aa_wedges(ctx, bg, &out, clip))
		goto frame;

	y = (by > clip->y0) ? by : clip->y0;
	ylim = (by + bh < clip->y1) ? by + bh : clip->y1;

	while (y < ylim) {
		int x0, x1, y2;

		html_redraw_radii_row(&out, bx, by, bw, bh, y, &x0, &x1);

		for (y2 = y + 1; y2 < ylim; y2++) {
			int nx0, nx1;

			html_redraw_radii_row(&out, bx, by, bw, bh, y2,
					&nx0, &nx1);
			if (nx0 != x0 || nx1 != x1)
				break;
		}

		if (x0 > bx)
			html_radii_band(ctx, &pstyle, bg, bx, y, x0, y2, clip);
		if (x1 < bx + bw)
			html_radii_band(ctx, &pstyle, bg, x1, y, bx + bw, y2,
					clip);

		y = y2;
	}

frame:
	if (bl != 0 || bt != 0 || br != 0 || bb != 0)
		html_redraw_rounded_border(box, unit_len_ctx, bx, by, bw, bh,
				bl, bt, br, bb, bg, clip, ctx);
}


/**
 * Where a gradient's tile sits inside a background positioning area.
 *
 * A gradient has no intrinsic size, so `background-size: auto` (and
 * cover/contain) make the tile exactly the positioning area -- which is why
 * the paint used to ignore the property outright. An explicit size does not.
 * nbcnews' masthead is
 * `linear-gradient(to bottom,#102039 0,#102039 50%,#fff 50%,#fff 100%)` under
 * `background-size: 100% 200%`, so only the navy half of the ramp falls inside
 * the 60px bar and the white half waits below for the scroll animation to
 * slide it up. Stretched across the bar instead, the ramp put its white half
 * over the bottom of the nav -- the peacock and every link were cut in two.
 *
 * A tile SMALLER than the area on a repeating axis keeps the old full-area
 * stretch: painting one small tile and leaving the rest bare would be worse
 * than what is there now, and tiling a gradient is not implemented.
 *
 * \param style         computed style naming the background
 * \param bgsz          background-size type
 * \param szw/szwu      background-size width component
 * \param szh/szhu      background-size height component
 * \param hpos/hunit    background-position horizontal component
 * \param vpos/vunit    background-position vertical component
 * \param repeat_x      whether the horizontal axis tiles
 * \param repeat_y      whether the vertical axis tiles
 * \param area_w        width of the positioning area
 * \param area_h        height of the positioning area
 * \param unit_len_ctx  length conversion context
 * \param off_x         receives the tile's offset from the area's left
 * \param off_y         receives the tile's offset from the area's top
 * \param tile_w        receives the tile width
 * \param tile_h        receives the tile height
 */
static void html_gradient_tile(const css_computed_style *style,
		uint8_t bgsz, css_fixed szw, css_unit szwu,
		css_fixed szh, css_unit szhu,
		css_fixed hpos, css_unit hunit,
		css_fixed vpos, css_unit vunit,
		bool repeat_x, bool repeat_y,
		int area_w, int area_h, const css_unit_ctx *unit_len_ctx,
		int *off_x, int *off_y, int *tile_w, int *tile_h)
{
	int w = area_w, h = area_h;

	if (bgsz == CSS_BACKGROUND_SIZE_DIMS) {
		/* A negative length is an `auto` component; with neither an
		 * intrinsic size nor a ratio to preserve, that is the area. */
		if (szw >= 0)
			w = nscss_len2px_pct(style, unit_len_ctx,
					szw, szwu, area_w);
		if (szh >= 0)
			h = nscss_len2px_pct(style, unit_len_ctx,
					szh, szhu, area_h);
	}

	if (w < 1)
		w = 1;
	if (h < 1)
		h = 1;

	if (w < area_w && repeat_x)
		w = area_w;
	if (h < area_h && repeat_y)
		h = area_h;

	*off_x = (w == area_w) ? 0 : nscss_len2px_pct(style, unit_len_ctx,
			hpos, hunit, area_w - w);
	*off_y = (h == area_h) ? 0 : nscss_len2px_pct(style, unit_len_ctx,
			vpos, vunit, area_h - h);
	*tile_w = w;
	*tile_h = h;
}

/* A linear-gradient() background painted band by band. nsk_gradient_plot
 * derives each strip's colour from the whole box, so restricting it to a band
 * changes where it paints, not what colour lands there. */
struct html_radii_gradient {
	const struct redraw_context *ctx;
	void *grad;
	int bx, by, bw, bh;
	float scale;
	colour bg;
};

static bool html_redraw_radii_gradient_band(void *pw, const struct rect *band)
{
	struct html_radii_gradient *g = pw;

	return nsk_gradient_plot(g->ctx, g->grad, g->bx, g->by, g->bw, g->bh,
			g->scale, g->bg, band);
}


/**
 * Apply one separable CSS blend mode to a single 0..255 channel.
 *
 * \param mode  one of enum nscss_blend_mode
 * \param cs    source (the layer being drawn) channel
 * \param cb    backdrop channel
 * \return the blended channel, 0..255
 */
static unsigned html_blend_channel(int mode, unsigned cs, unsigned cb)
{
	switch (mode) {
	case CSS_BLEND_MODE_MULTIPLY:
		return cs * cb / 255;
	case CSS_BLEND_MODE_SCREEN:
		return 255 - (255 - cs) * (255 - cb) / 255;
	case CSS_BLEND_MODE_OVERLAY:
		return html_blend_channel(CSS_BLEND_MODE_HARD_LIGHT, cb, cs);
	case CSS_BLEND_MODE_DARKEN:
		return cs < cb ? cs : cb;
	case CSS_BLEND_MODE_LIGHTEN:
		return cs > cb ? cs : cb;
	case CSS_BLEND_MODE_COLOR_DODGE:
		if (cb == 0)
			return 0;
		if (cs >= 255)
			return 255;
		return cb * 255 / (255 - cs) > 255 ? 255 :
				cb * 255 / (255 - cs);
	case CSS_BLEND_MODE_COLOR_BURN:
		if (cb >= 255)
			return 255;
		if (cs == 0)
			return 0;
		return 255 - ((255 - cb) * 255 / cs > 255 ? 255 :
				(255 - cb) * 255 / cs);
	case CSS_BLEND_MODE_HARD_LIGHT:
		return cs <= 127 ?
			2 * cs * cb / 255 :
			255 - 2 * (255 - cs) * (255 - cb) / 255;
	case CSS_BLEND_MODE_SOFT_LIGHT: {
		/* The spec's formula, in 0..1: with a light source the
		 * backdrop is pulled towards d(cb), with a dark one towards
		 * cb^2. Done in doubles because d() needs a square root. */
		double s = cs / 255.0, b = cb / 255.0, d, r;

		if (b <= 0.25)
			d = ((16.0 * b - 12.0) * b + 4.0) * b;
		else
			d = sqrt(b);

		if (s <= 0.5)
			r = b - (1.0 - 2.0 * s) * b * (1.0 - b);
		else
			r = b + (2.0 * s - 1.0) * (d - b);

		if (r < 0.0) r = 0.0;
		if (r > 1.0) r = 1.0;
		return (unsigned) (r * 255.0 + 0.5);
	}
	case CSS_BLEND_MODE_DIFFERENCE:
		return cs > cb ? cs - cb : cb - cs;
	case CSS_BLEND_MODE_EXCLUSION:
		return cs + cb - 2 * cs * cb / 255;
	default:
		return cs;
	}
}


/**
 * Blend one NetSurf colour over an opaque backdrop under a CSS blend mode.
 *
 * NetSurf colours are 0xAABBGGRR with an *inverse* alpha byte; the source
 * alpha weights the blend against the plain backdrop, exactly as the
 * compositing formula's `(1 - as) x cb + as x B(cb, cs)` does. The result is
 * opaque, since the backdrop is.
 */
static colour html_blend_colour(int mode, colour src, colour backdrop)
{
	unsigned inva = (src >> 24) & 0xff;	/* 0 = opaque */
	unsigned op = 255 - inva;
	unsigned out = 0;
	int ch;

	for (ch = 0; ch < 3; ch++) {
		unsigned cs = (src >> (ch * 8)) & 0xff;
		unsigned cb = (backdrop >> (ch * 8)) & 0xff;
		unsigned r = html_blend_channel(mode, cs, cb);

		r = (cb * inva + r * op + 127) / 255;
		if (r > 255)
			r = 255;
		out |= r << (ch * 8);
	}

	return out;	/* inverse alpha 0: opaque */
}


struct html_blend_ctx {
	struct hlcache_handle *content;
	int dx, dy;		/* image origin, relative to the raster */
	int dw, dh;		/* image size */
	int rw;			/* raster width before supersampling */
	bool repeat_x, repeat_y;
};


/**
 * Draw a box's background image into an off-screen raster.
 */
static void html_redraw_blend_draw(const struct redraw_context *ctx, void *pw,
		int width, int height)
{
	struct html_blend_ctx *b = pw;
	struct content_redraw_data data;
	struct rect clip = { 0, 0, width, height };
	/* nsk_offscreen_raster() hands back a supersampled size; everything
	 * placed in it has to be scaled to match. */
	float s = (float) width / (float) (b->rw > 0 ? b->rw : width);

	memset(&data, 0, sizeof(data));
	data.x = (int) (b->dx * s);
	data.y = (int) (b->dy * s);
	data.width = (int) (b->dw * s);
	data.height = (int) (b->dh * s);
	data.background_colour = 0xffffff;
	data.scale = s;
	data.repeat_x = b->repeat_x;
	data.repeat_y = b->repeat_y;

	content_redraw(b->content, &data, &clip, ctx);
}


/**
 * Blend a coverage layer into what is really painted under it.
 *
 * \param bm    layer, A<<24 | B<<16 | G<<8 | R, A = coverage
 * \param lx,ly where its top-left lands, surface pixels
 * \return false if the surface cannot be read back
 */
static bool html_blend_onto_surface(struct bitmap *bm, int lx, int ly,
		int mode, const struct rect *clip,
		const struct redraw_context *ctx)
{
	const uint8_t *buf = guit->bitmap->get_buffer(bm);
	int bstride = guit->bitmap->get_rowstride(bm) / 4;
	int bw = guit->bitmap->get_width(bm);
	int bh = guit->bitmap->get_height(bm);
	uint32_t *fb;
	int fstride, fw, fh;
	int x0, y0, x1, y1, x, y;
	bool abgr;

	if (buf == NULL || !knockout_plot_sync(ctx) ||
	    !nsk_fb_surface(&fb, &fstride, &fw, &fh, &abgr))
		return false;

	x0 = lx > clip->x0 ? lx : clip->x0;
	y0 = ly > clip->y0 ? ly : clip->y0;
	x1 = lx + bw < clip->x1 ? lx + bw : clip->x1;
	y1 = ly + bh < clip->y1 ? ly + bh : clip->y1;
	if (x0 < 0) x0 = 0;
	if (y0 < 0) y0 = 0;
	if (x1 > fw) x1 = fw;
	if (y1 > fh) y1 = fh;

	for (y = y0; y < y1; y++) {
		const uint32_t *s = (const uint32_t *) (const void *)
				buf + (size_t) (y - ly) * bstride - lx;
		uint32_t *d = fb + (size_t) y * fstride;

		for (x = x0; x < x1; x++) {
			uint32_t p = s[x], q = d[x];
			unsigned a = p >> 24;
			colour cb, o;

			if (a == 0)
				continue;
			if (abgr && (q >> 24) == 0) {
				/* nothing under it: plain source-over */
				d[x] = p;
				continue;
			}
			cb = abgr ? (q & 0x00ffffffu) :
				((q >> 24) & 0xffu) | ((q >> 8) & 0xff00u) |
				((q << 8) & 0xff0000u);
			o = html_blend_colour(mode, (p & 0x00ffffffu) |
					((255u - a) << 24), cb);
			d[x] = abgr ? (q & 0xff000000u) | o :
				((o & 0xffu) << 24) | ((o & 0xff00u) << 8) |
				((o & 0xff0000u) >> 8) | (q & 0xffu);
		}
	}

	return true;
}


/**
 * Paint a box's background image through opacity, `filter: invert()` and a
 * CSS blend mode.
 *
 * The image is rasterised once over the box's padding box -- a size that does
 * not change as the page scrolls, so the composite survives in the cache --
 * and the result is plotted as a bitmap.
 *
 * Opacity and invert are exact: they touch only the layer's own pixels, so
 * the raster keeps its coverage as real alpha and the plotter blends it with
 * whatever is genuinely on screen.
 *
 * A blend mode needs the backdrop as *input* to its formula. The layer keeps
 * its coverage and is blended into the surface pixels themselves
 * (html_blend_onto_surface()): t.me's wallpaper is an `overlay` pattern over
 * a JS-drawn <canvas>, and blending it against the wrap's flat white buried
 * the canvas under an opaque white sheet. Only where the surface cannot be
 * read back is the layer blended against the flat colour
 * \a backdrop and plotted opaque. That is exact whenever the backdrop is the
 * box's own solid background, which is the arrangement every "ambient banner"
 * uses; over a photo or text it is an approximation, but a far closer one
 * than ignoring the mode. It also means the whole padding box is overpainted
 * with \a backdrop, so it must not be taken for the no-blend case: a small
 * transparent element (webkit.org's `filter: invert(100%)` menu chevron) sits
 * over an ancestor's colour, not over the propagated document background, and
 * painting the latter left it as a pale rectangle.
 *
 * \param box       box being painted, holding the composite cache
 * \param mode      blend mode, one of enum css_blend_mode_e
 * \param op        element opacity, 0..255 (255 = opaque)
 * \param inv       `filter: invert()` amount, 0..255 (0 = none)
 * \param x         left edge of the padding box, in screen coordinates
 * \param y         top edge of the padding box
 * \param width     width of the padding box
 * \param height    height of the padding box
 * \param img       where the image itself is drawn, relative to (x, y)
 * \param perm      quarter turns clockwise in bits 0-1 and axis mirrors in
 *                  bits 2 (x) and 3 (y), applied to the finished composite
 * \param backdrop  opaque colour already showing behind the box
 * \param clip      current clip rectangle, screen coordinates
 * \param ctx       current redraw context
 * \return true if painted, false to fall back to drawing the image plainly
 */
static bool html_redraw_blended_bg(struct box *box, int mode, int op, int inv,
		int perm, int x, int y, int width, int height,
		const struct html_blend_ctx *img, colour backdrop,
		const struct rect *clip, const struct redraw_context *ctx)
{
	/* mode, opacity, invert and the permutation share one key slot */
	int key = mode | (op << 8) | (inv << 16) | (perm << 24);
	int vx0, vy0, vx1, vy1;		/* visible part, box-local */
	int sx = 0, sy = 0;		/* raster window, box-local */
	int sw = width, sh = height;
	uint32_t *sfb;
	int sfs, sfw, sfh;
	bool sfabgr;
	/* blend into the real backdrop at plot time */
	bool live = mode != CSS_BLEND_MODE_NORMAL &&
			nsk_fb_surface(&sfb, &sfs, &sfw, &sfh, &sfabgr);

	if (live)
		backdrop = NS_TRANSPARENT;	/* not baked into the layer */

	if (width <= 0 || height <= 0 ||
	    (long) width * height > NSK_OFFSCREEN_MAX_PIXELS)
		return false;

	/* What this redraw can actually show of the padding box. */
	vx0 = clip->x0 - x;
	vy0 = clip->y0 - y;
	vx1 = clip->x1 - x;
	vy1 = clip->y1 - y;
	if (vx0 < 0) vx0 = 0;
	if (vy0 < 0) vy0 = 0;
	if (vx1 > width) vx1 = width;
	if (vy1 > height) vy1 = height;
	if (vx1 <= vx0 || vy1 <= vy0)
		return true;	/* clipped out entirely; nothing to paint */

	/* A box over the budget is rasterised only around the visible part.
	 * docs.google.com's icon sprite is a 10000x338 padding box showing a
	 * 20x20 icon: the whole-box raster was 13 MB (times four while it
	 * builds), remade for every box the re-box storm replaced. The
	 * margin lets one window absorb small scrolls; the sizes are tried
	 * largest first so the window is as forgiving as the budget allows.
	 *
	 * Rotation and mirroring permute the FINISHED composite, so a window
	 * would have to be transformed along with it; a box this big
	 * carrying perm keeps the whole-box raster, bounded by the cap
	 * above. */
	if ((long) width * height > NSK_OFFSCREEN_BLEND_PIXELS && perm == 0) {
		int vw = vx1 - vx0;
		int vh = vy1 - vy0;
		/* Margin proportional to what is visible: a sprite cell
		 * showing 18x18 keeps a window a few cells wide, a viewport-
		 * sized banner gets the full 512 so scrolling stays inside
		 * it. Any repaint of the SAME visible rect is a cache hit
		 * regardless of the margin -- the margin only buys movement. */
		int m = 4 * (vw > vh ? vw : vh);

		if (m > 512) m = 512;
		if (m < 32) m = 32;

		sx = vx0; sy = vy0;
		sw = vw; sh = vh;
		for (;; m /= 2) {
			int gx0 = vx0 - m, gy0 = vy0 - m;
			int gx1 = vx1 + m, gy1 = vy1 + m;

			if (gx0 < 0) gx0 = 0;
			if (gy0 < 0) gy0 = 0;
			if (gx1 > width) gx1 = width;
			if (gy1 > height) gy1 = height;
			if ((long) (gx1 - gx0) * (gy1 - gy0) <=
					NSK_OFFSCREEN_BLEND_PIXELS || m == 0) {
				sx = gx0; sy = gy0;
				sw = gx1 - gx0; sh = gy1 - gy0;
				break;
			}
		}
	}

	if (box->blend_bg != NULL &&
	    (box->blend_bg_width != width ||
	     box->blend_bg_height != height ||
	     box->blend_bg_mode != key ||
	     box->blend_bg_backdrop != backdrop ||
	     vx0 < box->blend_bg_x ||
	     vy0 < box->blend_bg_y ||
	     vx1 > box->blend_bg_x + box->blend_bg_rw ||
	     vy1 > box->blend_bg_y + box->blend_bg_rh)) {
		/* Stale, or the visible part left the cached window.
		 * Mid-redraw discard: the knockout plotter may still hold
		 * this pointer, so the destroy is deferred. */
		nsk_bitmap_retire(box->blend_bg);
		box->blend_bg = NULL;
	}

	if (box->blend_bg == NULL) {
		struct html_blend_ctx bctx = *img;
		struct bitmap *bm;
		uint8_t *buffer;
		int stride_words;
		int px, py;

		/* Content placement is relative to the raster: shift it by
		 * the window's origin. rw is the un-supersampled raster
		 * width, which the window IS now. */
		bctx.dx = img->dx - sx;
		bctx.dy = img->dy - sy;
		bctx.rw = sw;

		/* A windowed raster draws at ss=1: the whole-box raster it
		 * replaces was over the pixel cap, where supersampling was
		 * already forced off -- and windows small enough to slip
		 * back under the cap must not win it back, at nine times
		 * the pixels and two full passes per icon (the 34s menu
		 * frame of 2026-08-31). These are bitmap backgrounds; there
		 * is nothing for supersampling to smooth. */
		bm = (sw != width || sh != height) ?
				nsk_offscreen_raster_ss(sw, sh, 1,
						html_redraw_blend_draw, &bctx) :
				nsk_offscreen_raster(sw, sh,
						html_redraw_blend_draw, &bctx);
		if (bm == NULL)
			return false;

		buffer = guit->bitmap->get_buffer(bm);
		stride_words = guit->bitmap->get_rowstride(bm) / 4;
		if (buffer == NULL) {
			guit->bitmap->destroy(bm);
			return false;
		}

		/* The raster's pixels and NetSurf colours agree on channel
		 * order in the low 24 bits; the top byte is coverage. Invert
		 * and opacity rewrite the layer in place and the coverage is
		 * kept, so uncovered pixels stay transparent. Only a blend
		 * mode folds in the backdrop, and then the whole box is
		 * opaque -- coverage becomes the inverse alpha weighting the
		 * blend, which is what html_blend_colour() reads. */
		for (py = 0; py < sh; py++) {
			uint32_t *row = (uint32_t *) (void *)
					(buffer + (size_t) py *
					 stride_words * 4);

			for (px = 0; px < sw; px++) {
				uint32_t p = row[px];
				uint32_t rgb = p & 0x00ffffff;
				unsigned a = (p >> 24) & 0xff;

				if (a == 0 && (mode == CSS_BLEND_MODE_NORMAL ||
						live)) {
					row[px] = 0;
					continue;
				}

				if (inv != 0) {
					uint32_t r = 0;
					int ch;

					for (ch = 0; ch < 3; ch++) {
						unsigned c = (rgb >>
							(ch * 8)) & 0xff;
						c = (c * (255 - inv) +
						     (255 - c) * inv) / 255;
						r |= c << (ch * 8);
					}
					rgb = r;
				}

				a = a * op / 255;

				if (mode == CSS_BLEND_MODE_NORMAL || live) {
					row[px] = (a << 24) | rgb;
					continue;
				}

				row[px] = 0xff000000u |
					html_blend_colour(mode,
						rgb | ((255 - a) << 24),
						backdrop);
			}
		}

		guit->bitmap->modified(bm);

		/* Rotation and mirroring go last, on the finished composite:
		 * both are permutations of the pixels, so applying them here
		 * is exact and independent of what produced them. */
		nsk_offscreen_rotate(bm, perm & 3);
		nsk_offscreen_flip(bm, (perm & 4) != 0, (perm & 8) != 0);

		box->blend_bg = bm;
		box->blend_bg_width = width;
		box->blend_bg_height = height;
		box->blend_bg_mode = key;
		box->blend_bg_backdrop = backdrop;
		box->blend_bg_x = sx;
		box->blend_bg_y = sy;
		box->blend_bg_rw = sw;
		box->blend_bg_rh = sh;

		if (sw != width || sh != height) {
			extern void nsk_log(const char *);
			static int budget = 200;

			if (budget > 0) {
				char b[120];

				budget--;
				snprintf(b, sizeof(b),
					 "BLENDWIN box=%dx%d win=%d,%d %dx%d"
					 " clip=%d,%d %d,%d\n",
					 width, height, sx, sy, sw, sh,
					 clip->x0, clip->y0,
					 clip->x1, clip->y1);
				nsk_log(b);
			}
		}
	}

	/* Plot the CACHED window: on a hit it may be larger than the one
	 * computed above. */
	if (live)
		return html_blend_onto_surface(box->blend_bg,
				x + box->blend_bg_x, y + box->blend_bg_y,
				mode, clip, ctx);
	return ctx->plot->bitmap(ctx, box->blend_bg,
			x + box->blend_bg_x, y + box->blend_bg_y,
			box->blend_bg_rw, box->blend_bg_rh,
			backdrop, BITMAPF_NONE) == NSERROR_OK;
}


static bool html_box_has_effects(const struct box *box);

struct html_mask_ctx {
	struct hlcache_handle *mask;
	int css_width;		/**< box size in CSS px (the raster is scaled) */
	int css_height;
};


/**
 * Draw the mask image into an off-screen raster, scaled to fit and centred.
 */
static void html_redraw_mask_draw(const struct redraw_context *ctx, void *pw,
		int width, int height)
{
	struct html_mask_ctx *m = pw;
	struct content_redraw_data data;
	struct rect clip = { 0, 0, width, height };
	int mw, mh;
	int dw = width;
	int dh = height;

	/* A mask with no intrinsic size fills the mask positioning area --
	 * `mask-size: auto` on a sizeless image is `100% 100%` (css-masking-1
	 * 4.3 via css-backgrounds-3 3.9). For an SVG that also decides what its
	 * percentages mean, so it has to be RE-PARSED at the box's size rather
	 * than scaled from whatever nominal viewport it first saw.
	 *
	 * nytimes' loading skeletons are the case: a 261x40 grey block masked
	 * by `<svg><rect height="16" width="100%"/><rect height="16"
	 * width="100%" y="24"/></svg>` -- no width, height or viewBox. Parsed
	 * once at 800x600 and then fitted by aspect ratio, its two 16px bars
	 * came out barely one pixel tall, so the whole placeholder rendered as
	 * nothing at all. */
	if (content_get_no_intrinsic_dims(m->mask) &&
			m->css_width > 0 && m->css_height > 0) {
		/* At the box's CSS size, not the raster's: the raster is in
		 * DEVICE pixels, and re-parsing against that would leave the
		 * SVG's absolute lengths (`height="16"`) meaning 16 device px
		 * -- a third of their size at 3x. Sized in CSS px, the fit
		 * below scales the whole diagram up to the raster instead, so
		 * percentages and absolute lengths both come out right. */
		content_reformat(m->mask, false, m->css_width, m->css_height);
	}

	mw = content_get_width(m->mask);
	mh = content_get_height(m->mask);

	if (mw > 0 && mh > 0) {
		/* Fit inside the box, preserving the mask's aspect ratio. */
		if ((long) mw * height > (long) mh * width) {
			dw = width;
			dh = (int) ((long) mh * width / mw);
		} else {
			dh = height;
			dw = (int) ((long) mw * height / mh);
		}
		if (dw < 1) dw = 1;
		if (dh < 1) dh = 1;
	}

	memset(&data, 0, sizeof(data));
	data.x = (width - dw) / 2;
	data.y = (height - dh) / 2;
	data.width = dw;
	data.height = dh;
	data.background_colour = 0xffffff;
	data.scale = 1.0;
	data.repeat_x = false;
	data.repeat_y = false;

	content_redraw(m->mask, &data, &clip, ctx);
}


/**
 * Paint a box's background colour through its CSS mask-image.
 *
 * The idiom this serves is an element sized like an icon, filled with a flat
 * colour and clipped to the shape of an SVG: without mask support the fill
 * paints as a solid rectangle (brave.com's FAQ chevrons rendered as black
 * squares). Only the colour fill is masked; a box carrying both a mask and a
 * background *image* still draws the image unmasked.
 *
 * mask-size / mask-position / mask-repeat are not implemented. The mask is
 * scaled to fit inside the box preserving its aspect ratio and centred, which
 * is what `mask-size:100%; mask-position:center; mask-repeat:no-repeat` -- the
 * combination every icon set uses -- resolves to.
 *
 * \param box     box being painted, holding the mask and the composite cache
 * \param x       left edge of the area to fill, in screen coordinates
 * \param y       top edge of the area to fill
 * \param width   width of the area to fill
 * \param height  height of the area to fill
 * \param fill    background colour to paint through the mask
 * \param ctx     current redraw context
 * \return true if the fill was painted, false to fall back to a plain rect
 */
static bool html_redraw_masked_fill(struct box *box, int x, int y,
		int width, int height, colour fill,
		const struct rect *clip,
		const struct redraw_context *ctx)
{
	int turns;

	if (box->mask == NULL || width <= 0 || height <= 0 ||
	    content_get_status(box->mask) != CONTENT_STATUS_DONE ||
	    (long) width * height > NSK_OFFSCREEN_MAX_PIXELS)
		return false;

	/* A box the layer path masks (html_apply_box_effects) paints its
	 * fill plainly inside that layer: masking it here as well would
	 * apply this path's fit-and-centre on top of the real mask-size. */
	if (html_box_has_effects(box))
		return false;

	turns = html_box_quarter_turns(box);


	if (box->mask_fill != NULL &&
	    (box->mask_fill_width != width ||
	     box->mask_fill_height != height ||
	     box->mask_fill_turns != turns ||
	     box->mask_fill_colour != fill)) {
		/* Mid-redraw discard: the knockout plotter may still hold
		 * this pointer, so the destroy is deferred. */
		nsk_bitmap_retire(box->mask_fill);
		box->mask_fill = NULL;
	}

	if (box->mask_fill == NULL) {
		struct html_mask_ctx mctx = { box->mask,
			box->padding[LEFT] + box->width + box->padding[RIGHT],
			box->padding[TOP] + box->height + box->padding[BOTTOM] };
		struct bitmap *bm;
		uint8_t *buffer;
		int stride_words;
		int px, py;

		bm = nsk_offscreen_raster(width, height,
				html_redraw_mask_draw, &mctx);
		if (bm == NULL)
			return false;

		buffer = guit->bitmap->get_buffer(bm);
		stride_words = guit->bitmap->get_rowstride(bm) / 4;
		if (buffer == NULL) {
			guit->bitmap->destroy(bm);
			return false;
		}

		/* Keep the coverage the raster recovered, discard its colour,
		 * and substitute the fill. NetSurf colours and the bitmap
		 * plotter's pixels agree on channel order in the low 24 bits,
		 * so only the alpha byte has to be carried over. */
		for (py = 0; py < height; py++) {
			uint32_t *row = (uint32_t *) (void *)
					(buffer + (size_t) py *
					 stride_words * 4);

			for (px = 0; px < width; px++) {
				row[px] = (row[px] & 0xff000000) |
						(fill & 0x00ffffff);
			}
		}

		guit->bitmap->modified(bm);

		/* Rotation is applied to the finished composite rather than
		 * to the mask before it is drawn: at a right angle it is a
		 * permutation of the pixels, so doing it last is both exact
		 * and independent of what produced them. */
		nsk_offscreen_rotate(bm, turns);

		box->mask_fill = bm;
		box->mask_fill_width = width;
		box->mask_fill_height = height;
		box->mask_fill_turns = turns;
		box->mask_fill_colour = fill;
	}

	return ctx->plot->bitmap(ctx, box->mask_fill, x, y, width, height,
			fill, BITMAPF_NONE) == NSERROR_OK;
}

/**
 * Composite a possibly semi-transparent background colour over the opaque
 * colour already showing behind it, returning an opaque colour.
 *
 * NetSurf colours are 0xAABBGGRR where the top byte is the *inverse* alpha
 * (0x00 = opaque, 0xFF = fully transparent). The ColibriOS framebuffer fill
 * plotter ignores that byte and paints opaquely, so an rgba()/translucent
 * background (e.g. a subtle rgba(0,0,0,0.05) tint) was rendered as a solid
 * block (black). Pre-blend here so translucent backgrounds look right.
 */
/**
 * Fold a CSS opacity factor (0..255, 255 = opaque) into a colour's
 * inverse-alpha byte.
 *
 * The background IMAGE path composites through the group opacity, but the
 * plain colour fill went to the plotter untouched, so `opacity` on a box
 * with only a background-color did nothing: fancybox's page overlay is an
 * opaque #666 with `opacity: 0.3`, and it painted as a solid grey sheet.
 */
static colour nsk_colour_apply_opacity(colour c, int opacity)
{
	unsigned inva, op;

	if (opacity >= 255)
		return c;
	inva = (c >> 24) & 0xff;
	op = (255u - inva) * (unsigned)opacity / 255u;
	return (c & 0x00ffffffU) | ((255u - op) << 24);
}

colour nsk_blend_bg(colour fg, colour bg)
{
	unsigned inva = (fg >> 24) & 0xff;	/* inverse alpha: 0 = opaque */
	unsigned op, r, g, b;

	if (inva == 0)
		return fg & 0x00ffffffU;	/* already opaque */
	op = 255U - inva;			/* opacity 0..255 */
	b = (((fg      ) & 0xff) * op + ((bg      ) & 0xff) * inva) / 255U;
	g = (((fg >>  8) & 0xff) * op + ((bg >>  8) & 0xff) * inva) / 255U;
	r = (((fg >> 16) & 0xff) * op + ((bg >> 16) & 0xff) * inva) / 255U;
	return (b & 0xff) | ((g & 0xff) << 8) | ((r & 0xff) << 16);
}

/**
 * Determine if a box has a background that needs drawing
 *
 * \param box  Box to consider
 * \return True if box has a background, false otherwise.
 */
static bool html_redraw_box_has_background(struct box *box)
{
	if (box->background != NULL)
		return true;

	/* ColibriOS extension: a linear-gradient() background counts even
	 * when there is no background-image or background-colour. */
	if (box->gradient != NULL)
		return true;

	/* So does a layer beneath them: a box whose only background is the
	 * second half of `background: none, linear-gradient(...)` still has
	 * something to paint. */
	if (box->n_bg_layers > 0) {
		unsigned int i;

		for (i = 0; i < box->n_bg_layers; i++) {
			if (box->bg_layers[i].content != NULL ||
			    box->bg_layers[i].gradient != NULL)
				return true;
		}
	}

	if (box->style != NULL) {
		css_color colour;

		css_computed_background_color(box->style, &colour);

		if (nscss_color_is_transparent(colour) == false)
			return true;
	}

	return false;
}

/**
 * How far past its own right edge a full-bleed band should paint, in layout px.
 *
 * A page whose content is wider than the window -- here nearly always because
 * some wrapper carries `min-width: 1180px` -- scrolls horizontally, but the
 * blocks that hang directly off the canvas do NOT get wider: their containing
 * block is the initial containing block, so `width: auto` is the WINDOW width.
 * Chrome agrees (`getComputedStyle(.header).width` is the viewport width
 * there too), and the result is that scrolling right walks off the end of the
 * site header, the nav bar and the footer -- their background stops and the
 * canvas colour shows through, while their own `min-width` children carry on.
 *
 * A deliberate departure from that, and a paint-time one: the band's colour is
 * carried across the full scrollable width, and nothing about layout, box
 * geometry or hit testing changes. Only a box that IS one of those bands
 * qualifies -- in flow, block, starting at the canvas' left edge, exactly as
 * wide as the layout viewport, with every ancestor up to the root the same.
 * On a page that does not overflow horizontally the answer is always 0, so
 * this costs a comparison and nothing else.
 *
 * \param html  The document being painted
 * \param box   Box about to have its background painted
 * \return extra width in layout px, or 0 if \a box is not such a band
 */
static int html_canvas_band_extra(const html_content *html,
		const struct box *box)
{
	const struct box *root;
	const struct box *b;
	int own_w;

	if (html == NULL || box == NULL)
		return 0;

	root = html->layout;
	if (root == NULL || box == root || root->width <= 0)
		return 0;

	/* Nothing to do unless the canvas really is wider than the layout
	 * viewport. This is the fast reject: on an ordinary page it is the
	 * only line that runs. */
	if (root->descendant_x1 <= root->width)
		return 0;

	own_w = box->border[LEFT].width + box->padding[LEFT] + box->width +
			box->padding[RIGHT] + box->border[RIGHT].width;
	if (own_w != root->width)
		return 0;

	for (b = box; b != root; b = b->parent) {
		if (b->parent == NULL)
			return 0;	/* not under the root at all */
		if (b->type != BOX_BLOCK)
			return 0;
		if (b->x != 0 || b->margin[LEFT] != 0)
			return 0;
		if (b->style != NULL) {
			enum css_position_e pos =
					css_computed_position(b->style);

			if (pos == CSS_POSITION_ABSOLUTE ||
			    pos == CSS_POSITION_FIXED)
				return 0;
			if (css_computed_float(b->style) != CSS_FLOAT_NONE)
				return 0;
		}
	}

	return root->descendant_x1 - root->width;
}


/**
 * Find the background box for a box
 *
 * \param box  Box to find background box for
 * \return Pointer to background box, or NULL if there is none
 */
static struct box *html_redraw_find_bg_box(struct box *box)
{
	/* Thanks to backwards compatibility, CSS defines the following:
	 *
	 * + If the box is for the root element and it has a background,
	 *   use that (and then process the body box with no special case)
	 * + If the box is for the root element and it has no background,
	 *   then use the background (if any) from the body element as if
	 *   it were specified on the root. Then, when the box for the body
	 *   element is processed, ignore the background.
	 * + For any other box, just use its own styling.
	 */
	if (box->parent == NULL) {
		/* Root box */
		if (html_redraw_box_has_background(box))
			return box;

		/* No background on root box: consider body box, if any */
		if (box->children != NULL) {
			if (html_redraw_box_has_background(box->children))
				return box->children;
		}
	} else if (box->parent != NULL && box->parent->parent == NULL) {
		/* Body box: only render background if root has its own */
		if (html_redraw_box_has_background(box) &&
				html_redraw_box_has_background(box->parent))
			return box;
	} else {
		/* Any other box */
		if (html_redraw_box_has_background(box))
			return box;
	}

	return NULL;
}

/**
 * Redraw a short text string, complete with highlighting
 * (for selection/search)
 *
 * \param utf8_text pointer to UTF-8 text string
 * \param utf8_len  length of string, in bytes
 * \param offset    byte offset within textual representation
 * \param space     width of space that follows string (0 = no space)
 * \param fstyle    text style to use (pass text size unscaled)
 * \param x         x ordinate at which to plot text
 * \param y         y ordinate at which to plot text
 * \param clip      pointer to current clip rectangle
 * \param height    height of text string
 * \param scale     current display scale (1.0 = 100%)
 * \param excluded  exclude this text string from the selection
 * \param c         Content being redrawn.
 * \param sel       Selection context
 * \param search    Search context
 * \param ctx	    current redraw context
 * \return true iff successful and redraw should proceed
 */

static bool
text_redraw(const char *utf8_text,
	    size_t utf8_len,
	    size_t offset,
	    int space,
	    const plot_font_style_t *fstyle,
	    int x,
	    int y,
	    const struct rect *clip,
	    int height,
	    float scale,
	    bool excluded,
	    struct content *c,
	    const struct selection *sel,
	    const struct redraw_context *ctx)
{
	bool highlighted = false;
	plot_font_style_t plot_fstyle = *fstyle;
	nserror res;

	/* `color: transparent` (or any fully transparent computed colour):
	 * the text keeps its box and baseline, it is just not painted. The
	 * plotters cannot be taught this -- fbtk hands them UI colours whose
	 * top byte means the opposite thing (opaque, ARGB-style
	 * FB_COLOUR_BLACK) -- so the alpha is honoured here, where every
	 * colour has been through nscss_color_to_ns() and the top byte is
	 * reliably (1-A). Fully transparent only: partial alpha still paints
	 * solid, the glyph plotters having no way to scale coverage. Acid3's
	 * hidden "FAIL" markers are exactly this. */
	const bool text_invisible =
		(plot_fstyle.foreground & 0xff000000) == 0xff000000;

	/* Need scaled text size to pass to plotters. The size layout measured
	 * with goes along with it: see plot_font_style_t::unscaled_size -- a
	 * plotter stepping the pen by grid-fitted advances at the scaled size
	 * drifts out of the box that was measured at the unscaled one. */
	plot_fstyle.unscaled_size = plot_fstyle.size;
	plot_fstyle.size *= scale;

	/* is this box part of a selection? */
	if (!excluded && ctx->interactive == true) {
		unsigned len = utf8_len + (space ? 1 : 0);
		unsigned start_idx;
		unsigned end_idx;

		/* first try the browser window's current selection */
		if (selection_highlighted(sel,
					  offset,
					  offset + len,
					  &start_idx,
					  &end_idx)) {
			highlighted = true;
		}

		/* what about the current search operation, if any? */
		if (!highlighted &&
		    (c->textsearch.context != NULL) &&
		    content_textsearch_ishighlighted(c->textsearch.context,
						     offset,
						     offset + len,
						     &start_idx,
						     &end_idx)) {
			highlighted = true;
		}

		/* \todo make search terms visible within selected text */
		if (highlighted) {
			struct rect r;
			unsigned endtxt_idx = end_idx;
			bool clip_changed = false;
			bool text_visible = true;
			int startx, endx;
			plot_style_t pstyle_fill_hback = *plot_style_fill_white;
			plot_font_style_t fstyle_hback = plot_fstyle;

			if (end_idx > utf8_len) {
				/* adjust for trailing space, not present in
				 * utf8_text */
				assert(end_idx == utf8_len + 1);
				endtxt_idx = utf8_len;
			}

			res = guit->layout->width(fstyle,
						  utf8_text, start_idx,
						  &startx);
			if (res != NSERROR_OK) {
				startx = 0;
			}

			res = guit->layout->width(fstyle,
						  utf8_text, endtxt_idx,
						  &endx);
			if (res != NSERROR_OK) {
				endx = 0;
			}

			/* is there a trailing space that should be highlighted
			 * as well? */
			if (end_idx > utf8_len) {
					endx += space;
			}

			if (scale != 1.0) {
				startx *= scale;
				endx *= scale;
			}

			/* draw any text preceding highlighted portion */
			if ((start_idx > 0) &&
			    (text_invisible == false) &&
			    (ctx->plot->text(ctx,
					     &plot_fstyle,
					     x,
					     y + (int)(font_baseline(fstyle, height) * scale),
					     utf8_text,
					     start_idx) != NSERROR_OK))
				return false;

			pstyle_fill_hback.fill_colour = fstyle->foreground;

			/* highlighted portion */
			r.x0 = x + startx;
			r.y0 = y;
			r.x1 = x + endx;
			r.y1 = y + height * scale;
			res = ctx->plot->rectangle(ctx, &pstyle_fill_hback, &r);
			if (res != NSERROR_OK) {
				return false;
			}

			if (start_idx > 0) {
				int px0 = max(x + startx, clip->x0);
				int px1 = min(x + endx, clip->x1);

				if (px0 < px1) {
					r.x0 = px0;
					r.y0 = clip->y0;
					r.x1 = px1;
					r.y1 = clip->y1;
					res = ctx->plot->clip(ctx, &r);
					if (res != NSERROR_OK) {
						return false;
					}

					clip_changed = true;
				} else {
					text_visible = false;
				}
			}

			fstyle_hback.background =
				pstyle_fill_hback.fill_colour;
			fstyle_hback.foreground = colour_to_bw_furthest(
				pstyle_fill_hback.fill_colour);

			if (text_visible &&
			    (ctx->plot->text(ctx,
					     &fstyle_hback,
					     x,
					     y + (int)(font_baseline(fstyle, height) * scale),
					     utf8_text,
					     endtxt_idx) != NSERROR_OK)) {
				return false;
			}

			/* draw any text succeeding highlighted portion */
			if (endtxt_idx < utf8_len) {
				int px0 = max(x + endx, clip->x0);
				if (px0 < clip->x1) {

					r.x0 = px0;
					r.y0 = clip->y0;
					r.x1 = clip->x1;
					r.y1 = clip->y1;
					res = ctx->plot->clip(ctx, &r);
					if (res != NSERROR_OK) {
						return false;
					}

					clip_changed = true;

					if (text_invisible == false) {
						res = ctx->plot->text(ctx,
							      &plot_fstyle,
							      x,
							      y + (int)(font_baseline(fstyle, height) * scale),
							      utf8_text,
							      utf8_len);
						if (res != NSERROR_OK) {
							return false;
						}
					}
				}
			}

			if (clip_changed &&
			    (ctx->plot->clip(ctx, clip) != NSERROR_OK)) {
				return false;
			}
		}
	}

	if (!highlighted && !text_invisible) {
		res = ctx->plot->text(ctx,
				      &plot_fstyle,
				      x,
				      y + (int) (font_baseline(fstyle, height) * scale),
				      utf8_text,
				      utf8_len);
		if (res != NSERROR_OK) {
			return false;
		}
	}
	return true;
}


/**
 * Palette for the natively drawn form widgets (checkbox, radio).
 *
 * NetSurf colours are 0xAABBGGRR, so these read backwards from the hex a
 * designer would quote. The old widgets used WIDGET_BASEC/WIDGET_BLOBC with
 * a bevel of light and dark edges -- a Windows 95 look that had nothing to do
 * with any page it appeared on. These are the flat shapes every current
 * browser draws instead: a hairline well when off, a solid accent tile with a
 * white tick when on.
 */
#define NSK_WIDGET_ACCENT	0x00f56e2b	/**< #2b6ef5 */
#define NSK_WIDGET_BORDER	0x00a89e94	/**< #949ea8 */
#define NSK_WIDGET_FILL		0x00ffffff	/**< #ffffff */
#define NSK_WIDGET_TICK		0x00ffffff	/**< #ffffff */
#define NSK_WIDGET_DIS_FILL	0x00ededed	/**< #ededed */
#define NSK_WIDGET_DIS_BORDER	0x00bcbcbc	/**< #bcbcbc */
#define NSK_WIDGET_DIS_ACCENT	0x00bdb8b3	/**< #b3b8bd */
#define NSK_WIDGET_DIS_MARK	0x00f5f5f5	/**< #f5f5f5 */

/**
 * Smallest a checkbox or radio is ever drawn, in device pixels.
 *
 * The widget is painted into the CONTENT box, so author padding eats it: a
 * `input[type=checkbox] { padding: 6px }` against the 1em default leaves a
 * couple of pixels, and tomshardware's consent opt-ins came out 0x3 -- an
 * invisible control the user cannot tell is there, let alone whether it is
 * ticked. Browsers do not let that happen: the native control keeps its own
 * size and the padding surrounds it. Growing back to a floor around the
 * content box's centre is the same bargain, and it is the only size rule that
 * makes "nothing was drawn" impossible.
 */
#define NSK_WIDGET_MIN_SIDE 10


/** Identity transform for the path plotter. */
static const float nsk_widget_identity[6] = { 1, 0, 0, 1, 0, 0 };


/**
 * The accent a checkbox or radio is filled with when it is on.
 *
 * `accent-color` (CSS UI 4) is what a page uses to put its own brand on the
 * UA's widgets, and it inherits -- so a themed wrapper colours everything
 * inside it. `auto` leaves the choice here.
 *
 * \param  style  computed style of the control, may be NULL
 * \return the accent colour
 */
static colour html_widget_accent(const css_computed_style *style)
{
	css_color c;

	if (style != NULL &&
	    css_computed_accent_color(style, &c) == CSS_ACCENT_COLOR_COLOR) {
		return nscss_color_to_ns(c);
	}

	return NSK_WIDGET_ACCENT;
}


/**
 * Scale a colour's channels, for deriving an edge from a fill.
 *
 * \param  c    the colour
 * \param  num  numerator of the scaling fraction
 * \param  den  denominator of the scaling fraction
 * \return the scaled colour, alpha byte preserved
 */
static colour html_widget_shade(colour c, unsigned num, unsigned den)
{
	unsigned i, out = c & 0xff000000;

	for (i = 0; i < 24; i += 8) {
		unsigned ch = ((c >> i) & 0xff) * num / den;

		if (ch > 255) {
			ch = 255;
		}
		out |= ch << i;
	}

	return out;
}


/**
 * Pick a mark colour that can be seen against a fill.
 *
 * An author accent can be anything, including pale yellow, and a white tick
 * on that is an empty box as far as the user is concerned.
 *
 * \param  fill  the colour the mark sits on
 * \return white or near-black
 */
static colour html_widget_mark(colour fill)
{
	/* Rec. 601 luma, in 0..255. NetSurf colours are 0xAABBGGRR. */
	unsigned luma = (( fill        & 0xff) * 77 +
			 ((fill >>  8) & 0xff) * 151 +
			 ((fill >> 16) & 0xff) * 28) >> 8;

	return (luma > 150) ? 0x00202020 : NSK_WIDGET_TICK;
}


/**
 * Grow a widget's box to the minimum drawable size, about its own centre.
 *
 * \param  x	   left coordinate, updated
 * \param  y	   top coordinate, updated
 * \param  width   width, updated
 * \param  height  height, updated
 */
static void nsk_widget_min_size(int *x, int *y, int *width, int *height)
{
	if (*width < NSK_WIDGET_MIN_SIDE) {
		*x -= (NSK_WIDGET_MIN_SIDE - *width) / 2;
		*width = NSK_WIDGET_MIN_SIDE;
	}

	if (*height < NSK_WIDGET_MIN_SIDE) {
		*y -= (NSK_WIDGET_MIN_SIDE - *height) / 2;
		*height = NSK_WIDGET_MIN_SIDE;
	}
}


/**
 * Build a rounded rectangle as a plotter path.
 *
 * \param  p   destination, at least 44 floats
 * \param  x0  left edge
 * \param  y0  top edge
 * \param  x1  right edge
 * \param  y1  bottom edge
 * \param  r   corner radius
 * \return number of floats written
 */
static unsigned int
nsk_widget_round_rect(float *p, float x0, float y0, float x1, float y1, float r)
{
	float o = r * (1.0f - NSK_KAPPA);
	unsigned int i = 0;

	p[i++] = PLOTTER_PATH_MOVE;   p[i++] = x0 + r; p[i++] = y0;
	p[i++] = PLOTTER_PATH_LINE;   p[i++] = x1 - r; p[i++] = y0;
	p[i++] = PLOTTER_PATH_BEZIER;
	p[i++] = x1 - o; p[i++] = y0;
	p[i++] = x1;     p[i++] = y0 + o;
	p[i++] = x1;     p[i++] = y0 + r;
	p[i++] = PLOTTER_PATH_LINE;   p[i++] = x1;     p[i++] = y1 - r;
	p[i++] = PLOTTER_PATH_BEZIER;
	p[i++] = x1;     p[i++] = y1 - o;
	p[i++] = x1 - o; p[i++] = y1;
	p[i++] = x1 - r; p[i++] = y1;
	p[i++] = PLOTTER_PATH_LINE;   p[i++] = x0 + r; p[i++] = y1;
	p[i++] = PLOTTER_PATH_BEZIER;
	p[i++] = x0 + o; p[i++] = y1;
	p[i++] = x0;     p[i++] = y1 - o;
	p[i++] = x0;     p[i++] = y1 - r;
	p[i++] = PLOTTER_PATH_LINE;   p[i++] = x0;     p[i++] = y0 + r;
	p[i++] = PLOTTER_PATH_BEZIER;
	p[i++] = x0;     p[i++] = y0 + o;
	p[i++] = x0 + o; p[i++] = y0;
	p[i++] = x0 + r; p[i++] = y0;
	p[i++] = PLOTTER_PATH_CLOSE;

	return i;
}


/**
 * Build a circle as a plotter path.
 *
 * \param  p   destination, at least 32 floats
 * \param  cx  centre
 * \param  cy  centre
 * \param  r   radius
 * \return number of floats written
 */
static unsigned int
nsk_widget_circle(float *p, float cx, float cy, float r)
{
	float k = r * NSK_KAPPA;
	unsigned int i = 0;

	p[i++] = PLOTTER_PATH_MOVE;   p[i++] = cx;     p[i++] = cy - r;
	p[i++] = PLOTTER_PATH_BEZIER;
	p[i++] = cx + k; p[i++] = cy - r;
	p[i++] = cx + r; p[i++] = cy - k;
	p[i++] = cx + r; p[i++] = cy;
	p[i++] = PLOTTER_PATH_BEZIER;
	p[i++] = cx + r; p[i++] = cy + k;
	p[i++] = cx + k; p[i++] = cy + r;
	p[i++] = cx;     p[i++] = cy + r;
	p[i++] = PLOTTER_PATH_BEZIER;
	p[i++] = cx - k; p[i++] = cy + r;
	p[i++] = cx - r; p[i++] = cy + k;
	p[i++] = cx - r; p[i++] = cy;
	p[i++] = PLOTTER_PATH_BEZIER;
	p[i++] = cx - r; p[i++] = cy - k;
	p[i++] = cx - k; p[i++] = cy - r;
	p[i++] = cx;     p[i++] = cy - r;
	p[i++] = PLOTTER_PATH_CLOSE;

	return i;
}


/**
 * Fill and/or stroke a widget path.
 *
 * \param  ctx     current redraw context
 * \param  p       path elements
 * \param  n       number of path elements
 * \param  fill    fill colour, or NS_TRANSPARENT for none
 * \param  stroke  stroke colour, or NS_TRANSPARENT for none
 * \param  swidth  stroke width in pixels
 * \return true if successful, false otherwise
 */
static bool
nsk_widget_plot(const struct redraw_context *ctx,
		const float *p, unsigned int n,
		colour fill, colour stroke, float swidth)
{
	plot_style_t style;

	memset(&style, 0, sizeof(style));

	style.fill_type = (fill == NS_TRANSPARENT) ?
			PLOT_OP_TYPE_NONE : PLOT_OP_TYPE_SOLID;
	style.fill_colour = fill;
	style.stroke_type = (stroke == NS_TRANSPARENT) ?
			PLOT_OP_TYPE_NONE : PLOT_OP_TYPE_SOLID;
	style.stroke_colour = stroke;
	style.stroke_width = (plot_style_fixed) (swidth * PLOT_STYLE_SCALE);
	style.stroke_line_cap = PLOT_LINE_CAP_ROUND;
	style.stroke_line_join = PLOT_LINE_JOIN_ROUND;

	return ctx->plot->path(ctx, &style, p, n,
			       nsk_widget_identity) == NSERROR_OK;
}


/**
 * Plot a checkbox.
 *
 * A flat tile: hairline border over a white well when off, filled with the
 * accent colour and carrying a white tick when on. Drawn through the path
 * plotter so the corners and the tick are anti-aliased -- the rectangle and
 * line plotters have no anti-aliasing, and at the 13px a checkbox usually
 * gets, a stair-stepped tick is the whole reason the old widget looked
 * broken.
 *
 * \param  x	     left coordinate
 * \param  y	     top coordinate
 * \param  width     dimensions of checkbox
 * \param  height    dimensions of checkbox
 * \param  selected  the checkbox is selected
 * \param  indeterminate  the checkbox is in the third state
 * \param  disabled  the control is disabled
 * \param  accent    fill colour when it is on
 * \param  ctx	     current redraw context
 * \return true if successful, false otherwise
 */

static bool html_redraw_checkbox(int x, int y, int width, int height,
		bool selected, bool indeterminate, bool disabled,
		colour accent, const struct redraw_context *ctx)
{
	float p[44];
	unsigned int n;
	float side;
	float sw, r, half;
	colour fill, edge, mark;
	/* The third state hides whatever `checked` says, as in every other
	 * browser: a "some of the below are ticked" box must not also look
	 * ticked. */
	bool on = selected || indeterminate;

	nsk_widget_min_size(&x, &y, &width, &height);
	side = (float) ((width < height) ? width : height);

	/* Border weight tracks the widget: a hairline at the usual small
	 * sizes, thicker once the box is large enough that 1px would look
	 * like a scratch. */
	sw = side / 13.0f;
	if (sw < 1.0f) {
		sw = 1.0f;
	} else if (sw > 2.0f) {
		sw = 2.0f;
	}
	half = sw / 2.0f;

	r = side * 0.18f;
	if (r < 1.5f) {
		r = 1.5f;
	} else if (r > 4.5f) {
		r = 4.5f;
	}

	if (on) {
		fill = disabled ? NSK_WIDGET_DIS_ACCENT : accent;
		edge = disabled ? NSK_WIDGET_DIS_ACCENT :
				html_widget_shade(accent, 7, 8);
		mark = disabled ? NSK_WIDGET_DIS_MARK : html_widget_mark(fill);
	} else {
		fill = disabled ? NSK_WIDGET_DIS_FILL : NSK_WIDGET_FILL;
		edge = disabled ? NSK_WIDGET_DIS_BORDER : NSK_WIDGET_BORDER;
		mark = NSK_WIDGET_TICK;
	}

	/* The stroke straddles the path, so inset by half of it to keep the
	 * whole widget inside the box it was given. */
	n = nsk_widget_round_rect(p,
				  x + half, y + half,
				  x + width - half, y + height - half,
				  r);
	if (!nsk_widget_plot(ctx, p, n, fill, edge, sw)) {
		return false;
	}

	if (on) {
		float tw = side / 7.0f;
		unsigned int i = 0;

		if (tw < 1.2f) {
			tw = 1.2f;
		}

		if (indeterminate) {
			/* A bar across the middle, the third state's mark
			 * everywhere else. */
			p[i++] = PLOTTER_PATH_MOVE;
			p[i++] = x + width * 0.26f;
			p[i++] = y + height * 0.5f;
			p[i++] = PLOTTER_PATH_LINE;
			p[i++] = x + width * 0.74f;
			p[i++] = y + height * 0.5f;

			return nsk_widget_plot(ctx, p, i, NS_TRANSPARENT,
					       mark, tw);
		}

		/* A tick with its elbow low and left, the proportions every
		 * other browser uses. Below about 8px there is no room for
		 * one, so the widget wears a plain blob instead. */
		if (side < 8.0f) {
			float inset = side * 0.28f;

			n = nsk_widget_round_rect(p,
					x + inset, y + inset,
					x + width - inset, y + height - inset,
					1.0f);
			return nsk_widget_plot(ctx, p, n, mark,
					       NS_TRANSPARENT, 0.0f);
		}

		p[i++] = PLOTTER_PATH_MOVE;
		p[i++] = x + width * 0.24f;
		p[i++] = y + height * 0.52f;
		p[i++] = PLOTTER_PATH_LINE;
		p[i++] = x + width * 0.43f;
		p[i++] = y + height * 0.72f;
		p[i++] = PLOTTER_PATH_LINE;
		p[i++] = x + width * 0.77f;
		p[i++] = y + height * 0.30f;

		if (!nsk_widget_plot(ctx, p, i, NS_TRANSPARENT, mark, tw)) {
			return false;
		}
	}

	return true;
}


/**
 * Plot a radio icon.
 *
 * The same flat treatment as the checkbox: a ring over a white well, and when
 * selected an accent disc with a white dot punched out of it. Path-plotted
 * for the anti-aliasing -- the disc and arc plotters draw hard-edged circles,
 * which at 13px is a visible polygon rather than a circle.
 *
 * \param  x	     left coordinate
 * \param  y	     top coordinate
 * \param  width     dimensions of radio icon
 * \param  height    dimensions of radio icon
 * \param  selected  the radio icon is selected
 * \param  disabled  the control is disabled
 * \param  accent    fill colour when it is on
 * \param  ctx	     current redraw context
 * \return true if successful, false otherwise
 */
static bool html_redraw_radio(int x, int y, int width, int height,
		bool selected, bool disabled, colour accent,
		const struct redraw_context *ctx)
{
	float p[32];
	unsigned int n;
	float side, cx, cy;
	float sw, r;
	colour fill, edge, mark;

	nsk_widget_min_size(&x, &y, &width, &height);
	side = (float) ((width < height) ? width : height);
	cx = x + width * 0.5f;
	cy = y + height * 0.5f;

	sw = side / 13.0f;
	if (sw < 1.0f) {
		sw = 1.0f;
	} else if (sw > 2.0f) {
		sw = 2.0f;
	}

	/* A non-square radio still has to be a circle -- the shorter axis is
	 * what it can fit in. */
	r = side * 0.5f - sw * 0.5f;
	if (r <= 0.0f) {
		return true;
	}

	if (selected) {
		fill = disabled ? NSK_WIDGET_DIS_ACCENT : accent;
		edge = disabled ? NSK_WIDGET_DIS_ACCENT :
				html_widget_shade(accent, 7, 8);
		mark = disabled ? NSK_WIDGET_DIS_MARK : html_widget_mark(fill);
	} else {
		fill = disabled ? NSK_WIDGET_DIS_FILL : NSK_WIDGET_FILL;
		edge = disabled ? NSK_WIDGET_DIS_BORDER : NSK_WIDGET_BORDER;
		mark = NSK_WIDGET_TICK;
	}

	n = nsk_widget_circle(p, cx, cy, r);
	if (!nsk_widget_plot(ctx, p, n, fill, edge, sw)) {
		return false;
	}

	if (selected) {
		float dot = side * 0.22f;

		if (dot < 1.0f) {
			dot = 1.0f;
		}

		n = nsk_widget_circle(p, cx, cy, dot);
		if (!nsk_widget_plot(ctx, p, n, mark, NS_TRANSPARENT, 0.0f)) {
			return false;
		}
	}

	return true;
}


/**
 * Plot a range slider: a rounded track, accent-filled up to the thumb, and
 * a round thumb in the accent colour. The thumb's centre travels between
 * one radius in from either end, which is what the mouse code in
 * interaction.c maps back from.
 *
 * \param  x, y, width, height  the content box
 * \param  frac      thumb position along the track, 0..1
 * \param  themed    our own track; false for `appearance: none`, whose
 *                   track is the box the page styled
 * \param  disabled  the control is disabled
 * \param  accent    colour of the filled part and the thumb
 * \param  ctx       current redraw context
 * \return true if successful, false otherwise
 */
static bool html_redraw_range(int x, int y, int width, int height,
		double frac, bool themed, bool disabled, colour accent,
		const struct redraw_context *ctx)
{
	float p[44];
	unsigned int n;
	float cy, r, th, x0, x1, tx;
	colour on, off, edge;

	if (width < 4 || height < 4) {
		return true;
	}
	if (frac < 0.0) {
		frac = 0.0;
	} else if (frac > 1.0) {
		frac = 1.0;
	}

	cy = y + height * 0.5f;
	r = form_range_thumb_radius(height, themed);
	if (r * 2.0f > width) {
		r = width * 0.5f;
	}
	th = (height >= 10) ? 4.0f : 2.0f;
	x0 = x + r;
	x1 = x + width - r;
	tx = x0 + (x1 - x0) * (float) frac;

	on = disabled ? NSK_WIDGET_DIS_ACCENT : accent;
	off = disabled ? NSK_WIDGET_DIS_FILL : 0xefefef;
	edge = disabled ? NSK_WIDGET_DIS_BORDER : NSK_WIDGET_BORDER;

	/* The whole track, then its filled part over it -- unless the page
	 * styled the box itself as the track (`appearance: none`): then only
	 * the thumb, since its ::-webkit-slider-thumb is not supported and a
	 * slider with no thumb shows no value at all. */
	if (themed) {
		n = nsk_widget_round_rect(p, x + 0.5f, cy - th * 0.5f,
				x + width - 0.5f, cy + th * 0.5f, th * 0.5f);
		if (!nsk_widget_plot(ctx, p, n, off, edge, 1.0f)) {
			return false;
		}
		if (tx > x + 1.0f) {
			n = nsk_widget_round_rect(p, x + 0.5f, cy - th * 0.5f,
					tx, cy + th * 0.5f, th * 0.5f);
			if (!nsk_widget_plot(ctx, p, n, on, NS_TRANSPARENT,
					0.0f)) {
				return false;
			}
		}
	}

	n = nsk_widget_circle(p, tx, cy, r - 0.5f);
	return nsk_widget_plot(ctx, p, n, on,
			disabled ? NSK_WIDGET_DIS_ACCENT :
				html_widget_shade(accent, 7, 8), 1.0f);
}


/**
 * Plot a dropdown's arrow.
 *
 * The UA stylesheet asks for this as `select:after { content: "\25bc" }`, and
 * has since NetSurf 2 -- but box_select() ends with `*convert_children =
 * false` and marks the box IS_REPLACED, and box_construct.c generates no
 * ::after for either, so the glyph has never once been emitted. What DOES
 * happen is that layout reserves SCROLLBAR_WIDTH beside the option text for
 * it (layout.c, `b->width += SCROLLBAR_WIDTH`), so every dropdown on every
 * page has carried sixteen empty pixels where its arrow should be.
 *
 * Painting it here rather than fixing the pseudo element is the same choice
 * already made for the checkbox and the radio: the control is the frontend's
 * to draw, and a chevron drawn through the path plotter is anti-aliased,
 * scales with the control and does not depend on the font having U+25BC.
 *
 * \param  x	   left coordinate of the content box
 * \param  y	   top coordinate of the content box
 * \param  width   width of the content box
 * \param  height  height of the content box
 * \param  fg	   colour to draw it in
 * \param  ctx	   current redraw context
 * \return true if successful, false otherwise
 */
static bool html_redraw_select_arrow(int x, int y, int width, int height,
		colour fg, const struct redraw_context *ctx)
{
	float p[9];
	float cx, cy, w, h;

	/* Centred in the width layout set aside at the right of the content
	 * box. On a control too narrow to have it the option text runs under
	 * the chevron instead, which is what Chrome does too. */
	cx = (float) (x + width) - SCROLLBAR_WIDTH / 2.0f;
	cy = (float) y + (float) height / 2.0f;

	/* A wide, shallow chevron: 9x4 at the usual sizes, shrinking with the
	 * control so a small one still has a mark rather than a smudge. */
	w = (float) height * 0.30f;
	if (w > 4.5f) {
		w = 4.5f;
	} else if (w < 2.0f) {
		w = 2.0f;
	}
	h = w * 0.5f;

	p[0] = PLOTTER_PATH_MOVE; p[1] = cx - w; p[2] = cy - h;
	p[3] = PLOTTER_PATH_LINE; p[4] = cx;     p[5] = cy + h;
	p[6] = PLOTTER_PATH_LINE; p[7] = cx + w; p[8] = cy - h;

	return nsk_widget_plot(ctx, p, 9, NS_TRANSPARENT, fg,
			(w > 3.5f) ? 1.6f : 1.2f);
}


/**
 * An element attribute as a double, or  dflt when absent or unparseable.
 *
 * The same reflection the DOM accessors do, done again here because a
 * <progress> is painted straight from its attributes -- there is no gadget
 * and no widget state to keep in step.
 */
static double nsk_bar_attr(dom_node *node, dom_string *name, double dflt)
{
	dom_string *val = NULL;
	const char *str;
	char *end = NULL;
	size_t len;
	double d;

	if (node == NULL ||
	    dom_element_get_attribute((dom_element *) node, name, &val) !=
			DOM_NO_ERR || val == NULL) {
		return dflt;
	}

	str = (const char *) dom_string_data(val);
	len = dom_string_byte_length(val);
	if (len == 0) {
		dom_string_unref(val);
		return dflt;
	}

	d = strtod(str, &end);
	if (end == str || end == NULL || (size_t) (end - str) != len ||
	    !(d == d)) {
		dom_string_unref(val);
		return dflt;
	}
	dom_string_unref(val);

	return d;
}


/**
 * Plot a <progress> or <meter> bar.
 *
 * A flat track with a rounded fill, matching the checkbox and radio widgets
 * next to it rather than any particular desktop theme. <progress> fills in
 * the accent colour; <meter> picks green, amber or red from where the value
 * sits against low/high/optimum, which is the only reason to use a <meter>
 * instead of a <progress> in the first place.
 *
 * A <progress> with no value attribute is indeterminate: the spec has no
 * value to draw, and there is no animation loop here, so it gets a short
 * block a third of the way along -- visibly "running", not "empty".
 *
 * \param  x       left coordinate of the content box
 * \param  y       top coordinate of the content box
 * \param  width   content width
 * \param  height  content height
 * \param  box     the box being painted
 * \param  ctx     current redraw context
 * \return true if successful, false otherwise
 */
static bool html_redraw_bar(int x, int y, int width, int height,
		struct box *box, const struct redraw_context *ctx)
{
	static const colour TRACK  = 0x00e4e4e4;
	static const colour EDGE   = 0x00b4b4b4;
	static const colour GOOD   = 0x004caf50; /* 0xAABBGGRR: green */
	static const colour FAIR   = 0x0000a5ff; /* amber */
	static const colour POOR   = 0x004040e0; /* red */
	dom_node *node = box->node;
	float p[44];
	unsigned int n;
	float r, fx0, fx1;
	double frac;
	colour fill;
	bool indeterminate = false;

	if (width < 3 || height < 3) {
		return true;
	}

	r = (float) height / 2.0f;
	if (r > (float) width / 2.0f) {
		r = (float) width / 2.0f;
	}

	if (box->flags & METER_BAR) {
		double min = nsk_bar_attr(node, corestring_dom_min, 0.0);
		double max = nsk_bar_attr(node, corestring_dom_max, 1.0);
		double value, low, high, optimum;

		if (max < min) {
			max = min;
		}
		value = nsk_bar_attr(node, corestring_dom_value, 0.0);
		if (value < min) {
			value = min;
		}
		if (value > max) {
			value = max;
		}
		low = nsk_bar_attr(node, corestring_dom_low, min);
		high = nsk_bar_attr(node, corestring_dom_high, max);
		if (low < min) {
			low = min;
		}
		if (high > max) {
			high = max;
		}
		if (high < low) {
			high = low;
		}
		optimum = nsk_bar_attr(node, corestring_dom_optimum,
				       (min + max) / 2.0);

		frac = (max > min) ? (value - min) / (max - min) : 0.0;

		/* Which end is "good" is decided by where optimum sits. */
		if (optimum < low) {
			fill = (value <= low) ? GOOD :
			       (value <= high) ? FAIR : POOR;
		} else if (optimum > high) {
			fill = (value >= high) ? GOOD :
			       (value >= low) ? FAIR : POOR;
		} else {
			fill = (value >= low && value <= high) ? GOOD : FAIR;
		}
	} else {
		dom_string *val = NULL;
		double max = nsk_bar_attr(node, corestring_dom_max, 1.0);
		double value;

		if (max <= 0.0) {
			max = 1.0;
		}

		if (node == NULL ||
		    dom_element_get_attribute((dom_element *) node,
				corestring_dom_value, &val) != DOM_NO_ERR ||
		    val == NULL || dom_string_byte_length(val) == 0) {
			indeterminate = true;
		}
		if (val != NULL) {
			dom_string_unref(val);
		}

		value = nsk_bar_attr(node, corestring_dom_value, 0.0);
		if (value < 0.0) {
			value = 0.0;
		}
		if (value > max) {
			value = max;
		}

		frac = indeterminate ? 0.0 : value / max;
		fill = html_widget_accent(box->style);
	}

	/* Track. */
	n = nsk_widget_round_rect(p, (float) x, (float) y,
				  (float) (x + width), (float) (y + height), r);
	if (!nsk_widget_plot(ctx, p, n, TRACK, EDGE, 1.0f)) {
		return false;
	}

	if (indeterminate) {
		fx0 = (float) x + (float) width * 0.30f;
		fx1 = (float) x + (float) width * 0.55f;
	} else {
		fx0 = (float) x;
		fx1 = (float) x + (float) width * (float) frac;
	}

	/* Nothing to fill, or so little that a rounded rect would invert. */
	if (fx1 - fx0 < 1.0f) {
		return true;
	}
	if (fx1 - fx0 < r * 2.0f) {
		r = (fx1 - fx0) / 2.0f;
	}

	n = nsk_widget_round_rect(p, fx0, (float) y, fx1,
				  (float) (y + height), r);

	return nsk_widget_plot(ctx, p, n, fill, NS_TRANSPARENT, 0.0f);
}


/**
 * Plot a file upload input.
 *
 * \param  x	     left coordinate
 * \param  y	     top coordinate
 * \param  width     dimensions of input
 * \param  height    dimensions of input
 * \param  box	     box of input
 * \param  scale     scale for redraw
 * \param  background_colour  current background colour
 * \param  unit_len_ctx   Length conversion context
 * \param  ctx	     current redraw context
 * \return true if successful, false otherwise
 */

static bool html_redraw_file(int x, int y, int width, int height,
		struct box *box, float scale, colour background_colour,
		const css_unit_ctx *unit_len_ctx,
		const struct redraw_context *ctx)
{
	int text_width;
	const char *text;
	size_t length;
	plot_font_style_t fstyle;
	nserror res;

	font_plot_style_from_css(unit_len_ctx, box->style, &fstyle);
	fstyle.background = background_colour;

	if (box->gadget->value) {
		text = box->gadget->value;
	} else {
		text = messages_get("Form_Drop");
	}
	length = strlen(text);

	res = guit->layout->width(&fstyle, text, length, &text_width);
	if (res != NSERROR_OK) {
		return false;
	}
	text_width *= scale;
	if (width < text_width + 8) {
		x = x + width - text_width - 4;
	} else {
		x = x + 4;
	}

	res = ctx->plot->text(ctx, &fstyle, x,
			      y + font_baseline(&fstyle, height), text, length);
	if (res != NSERROR_OK) {
		return false;
	}
	return true;
}


/**
 * The size a background image is drawn at, per `background-size`.
 *
 * NetSurf otherwise always draws a background at the image's natural size.
 * Shared by the block and inline paths: an inline drawing at its natural size
 * is just as wrong, and webkit.org's "Read more" links (an 18x32 chevron
 * asked to be `background-size: 0.5rem`) rendered arrows several times the
 * height of their own text.
 *
 * \param style         computed style naming the background
 * \param image         the background image content
 * \param area_w        width of the background positioning area
 * \param area_h        height of the positioning area
 * \param unit_len_ctx  length conversion context
 * \param used_w        receives the width to draw at
 * \param used_h        receives the height to draw at
 * \param repeat_x      cleared if the used size never tiles
 * \param repeat_y      cleared if the used size never tiles
 */
static void html_background_used_size_v(const css_computed_style *style,
		uint8_t bgsz, css_fixed szw, css_unit szwu,
		css_fixed szh, css_unit szhu,
		struct hlcache_handle *image,
		int area_w, int area_h, const css_unit_ctx *unit_len_ctx,
		int *used_w, int *used_h, bool *repeat_x, bool *repeat_y)
{
	int bg_used_w = content_get_width(image);
	int bg_used_h = content_get_height(image);

	if (bgsz == CSS_BACKGROUND_SIZE_DIMS &&
	    bg_used_w > 0 && bg_used_h > 0) {
		/* Explicit dimensions; a negative length is an `auto`
		 * component, resolved to preserve the image's natural aspect
		 * ratio. Percentages are relative to the positioning area. */
		int natural_w = bg_used_w;
		int natural_h = bg_used_h;
		int w = -1, h = -1;

		if (szw >= 0)
			w = nscss_len2px_pct(style, unit_len_ctx,
					szw, szwu, area_w);
		if (szh >= 0)
			h = nscss_len2px_pct(style, unit_len_ctx,
					szh, szhu, area_h);

		if (w < 0 && h >= 0)
			w = (h * natural_w + natural_h / 2) / natural_h;
		if (h < 0 && w >= 0)
			h = (w * natural_h + natural_w / 2) / natural_w;

		if (w >= 0 && h >= 0) {
			bg_used_w = w > 0 ? w : 1;
			bg_used_h = h > 0 ? h : 1;
		}
	} else if (bgsz == CSS_BACKGROUND_SIZE_AUTO &&
		   content_get_no_intrinsic_dims(image) &&
		   bg_used_w > 0 && bg_used_h > 0 &&
		   area_w > 0 && area_h > 0) {
		/* CSS default sizing algorithm (Backgrounds 3 section 3.9),
		 * for an image with no intrinsic size. It is NOT drawn at
		 * some made-up natural size -- webkit.org's masthead is a
		 * viewBox-only `webkit.svg` in an 89x28 box, and drawn at the
		 * ratio numbers svgtiny reports it landed far outside the box
		 * and nothing appeared.
		 *
		 * With a ratio, `contain`. With NO ratio either -- an <svg>
		 * with neither width/height nor viewBox -- the used size is
		 * the positioning area itself, both axes (WPT CSS2
		 * background-intrinsic-001: a `background` of such an SVG has
		 * to cover the whole 80x100 padding box, and sized as
		 * `contain` it left a 5px strip of the red control showing). */
		if (content_get_no_intrinsic_ratio(image)) {
			bool no_w = true, no_h = true;

			/* Per axis: a size the image does have is kept, and
			 * only the missing one comes from the area
			 * (background-intrinsic-002/003 give the SVG a width
			 * or a height and nothing else). */
			content_get_no_intrinsic_axes(image, &no_w, &no_h);
			if (no_w)
				bg_used_w = area_w;
			if (no_h)
				bg_used_h = area_h;
		} else {
			float fx = (float) area_w / bg_used_w;
			float fy = (float) area_h / bg_used_h;
			float f = (fx < fy) ? fx : fy;

			bg_used_w = (int) (bg_used_w * f + 0.5f);
			bg_used_h = (int) (bg_used_h * f + 0.5f);
			if (bg_used_w < 1)
				bg_used_w = 1;
			if (bg_used_h < 1)
				bg_used_h = 1;
		}
	} else if ((bgsz == CSS_BACKGROUND_SIZE_COVER ||
		    bgsz == CSS_BACKGROUND_SIZE_CONTAIN) &&
		   bg_used_w > 0 && bg_used_h > 0 &&
		   area_w > 0 && area_h > 0) {
		float fx = (float) area_w / bg_used_w;
		float fy = (float) area_h / bg_used_h;
		float f = (bgsz == CSS_BACKGROUND_SIZE_COVER) ?
			(fx > fy ? fx : fy) : (fx < fy ? fx : fy);

		bg_used_w = (int) (bg_used_w * f + 0.5f);
		bg_used_h = (int) (bg_used_h * f + 0.5f);
		if (bg_used_w < 1)
			bg_used_w = 1;
		if (bg_used_h < 1)
			bg_used_h = 1;
		/* cover/contain never tile */
		*repeat_x = *repeat_y = false;
	}

	*used_w = bg_used_w;
	*used_h = bg_used_h;
}


/**
 * Per-axis tiling for background-repeat (CSS Backgrounds 3 section 3.4).
 *
 * `round` rescales the tile so that a whole number of them fits the
 * positioning area; `space` keeps the tile and spreads the leftover between
 * the tiles, the first and last flush with the area's edges -- unless only
 * one fits, in which case it is placed like no-repeat. `repeat` and
 * `no-repeat` are what they were.
 *
 * \param mode    css_bg_repeat_axis_e for this axis
 * \param area    length of the positioning area on this axis, layout px
 * \param used    in: the tile's used length; out: the rounded one
 * \param repeat  out: whether the plotter tiles this axis itself
 * \param count   out: tiles to plot explicitly (1 unless spacing)
 * \param pitch   out: distance between explicit tiles
 */
static void html_bg_axis_tiling(uint8_t mode, int area, int *used,
		bool *repeat, int *count, int *pitch)
{
	*count = 1;
	*pitch = 0;
	if (*used <= 0 || area <= 0) {
		*repeat = (mode == CSS_BG_REPEAT_AXIS_REPEAT);
		return;
	}
	switch (mode) {
	case CSS_BG_REPEAT_AXIS_ROUND: {
		int n = (area + *used / 2) / *used;

		if (n < 1)
			n = 1;
		*used = area / n;
		if (*used < 1)
			*used = 1;
		*repeat = true;
		break;
	}
	case CSS_BG_REPEAT_AXIS_SPACE: {
		int n = area / *used;

		*repeat = false;
		if (n >= 2) {
			*count = n;
			*pitch = *used + (area - n * *used) / (n - 1);
		}
		break;
	}
	case CSS_BG_REPEAT_AXIS_REPEAT:
		*repeat = true;
		break;
	default:
		*repeat = false;
		break;
	}
}

/**
 * Resolve a css_background_repeat_e into per-axis modes, taking `cover` and
 * `contain` (which never tile) into account.
 */
static void html_bg_repeat_modes(uint8_t rep, uint8_t bgsz, uint8_t *mx,
		uint8_t *my)
{
	css_background_repeat_axes(rep, mx, my);
	if (bgsz == CSS_BACKGROUND_SIZE_COVER ||
			bgsz == CSS_BACKGROUND_SIZE_CONTAIN)
		*mx = *my = CSS_BG_REPEAT_AXIS_NO_REPEAT;
}

/**
 * Plot one background image as \a nx by \a ny explicitly placed tiles (the
 * `space` layout) with the plotter tiling the axes that repeat.
 */
static void html_bg_plot_tiles(struct hlcache_handle *image,
		struct content_redraw_data *data, const struct rect *clip,
		int nx, int px, int ny, int py, float scale,
		const struct redraw_context *ctx)
{
	int x0 = data->x, y0 = data->y;
	int ix, iy;

	for (iy = 0; iy < ny; iy++) {
		for (ix = 0; ix < nx; ix++) {
			data->x = x0 + (int) (ix * px * scale);
			data->y = y0 + (int) (iy * py * scale);
			/* a failed tile is not fatal, as before */
			content_redraw(image, data, clip, ctx);
		}
	}
}

/**
 * Paint a placeholder where a <video> with no poster and no fallback sits.
 *
 * A soft fill, a play badge, and a one-line notice when the box is big
 * enough to carry them; smaller boxes shed the text first and then the
 * badge, so a thumbnail-sized video degrades to just the tinted panel
 * rather than a clipped glyph. The panel itself is image_plot_holder(),
 * shared with the placeholders for the image formats the user has switched
 * off (see nsoption enable_svg / enable_webp).
 *
 * \param x       left of the box's padding box, device pixels
 * \param y       top of the box's padding box, device pixels
 * \param width   content width, device pixels
 * \param height  content height, device pixels
 * \param ctx     redraw context
 * \return true on success, false to abort the redraw
 */
static bool
html_redraw_video_holder(struct box *box, int x, int y, int width, int height,
		const struct redraw_context *ctx)
{
	dom_html_element_type tag = DOM_HTML_ELEMENT_TYPE__UNKNOWN;

	/* An <audio controls> whose media is still on its way, or never
	 * came: a plain bar, no play badge (nothing is playable yet) and no
	 * sentence about video. */
	if (box->node != NULL &&
	    dom_html_element_get_tag_type(box->node, &tag) == DOM_NO_ERR &&
	    tag == DOM_HTML_ELEMENT_TYPE_AUDIO) {
		return image_plot_holder(NULL, false, x, y, width, height,
				ctx);
	}

	return image_plot_holder("Video is not supported", true,
			x, y, width, height, ctx);
}


/**
 * Paint the background layers that sit beneath a box's own background.
 *
 * CSS paints a comma-separated background bottom-up: the colour first, then
 * the last layer, then its way forward to layer 0 -- which is the one the
 * rest of this file calls "the" background. So this runs between the colour
 * fill and that, and walks the list in reverse.
 *
 * A field a layer did not name falls back to the box's own value for it,
 * which is what the shorter-list-repeats rule of the CSS grammar comes to
 * when the other longhands are single-valued. The `background` shorthand
 * fills every field in, so this only bites for `background-image: a, b`.
 *
 * \param ox     Left of the box's padding box, device pixels
 * \param oy     Top of the box's padding box, device pixels
 * \param box    Box being painted (geometry) -- background comes from  bg
 * \param bg     Box the background details come from, usually  box
 * \param scale  Redraw scale
 * \param clip   Clip rectangle for the whole background
 * \param background_colour  Colour already painted underneath
 * \param unit_len_ctx  Length conversion context
 * \param ctx    Redraw context
 * \return true on success, false to abort the redraw
 */
static bool html_redraw_bg_layers(int ox, int oy, struct box *box,
		struct box *bg, float scale, const struct rect *clip,
		const struct rect *border_rect,
		colour background_colour, const css_unit_ctx *unit_len_ctx,
		const struct redraw_context *ctx)
{
	const css_computed_bg_layer *layers = NULL;
	int width, height;
	unsigned int i;

	if (bg->n_bg_layers == 0 || bg->style == NULL)
		return true;

	if (css_computed_background_layers(bg->style, &layers) !=
			CSS_BACKGROUND_LAYERS_SET) {
		return true;
	}

	width = box->padding[LEFT] + box->width + box->padding[RIGHT];
	height = box->padding[TOP] + box->height + box->padding[BOTTOM];

	for (i = bg->n_bg_layers; i-- > 0; ) {
		const struct box_bg_layer *slot = &bg->bg_layers[i];
		const css_computed_bg_layer *layer;
		struct content_redraw_data data;
		struct rect r = *clip;
		bool repeat_x = false, repeat_y = false;
		css_fixed hpos = 0, vpos = 0;
		css_unit hunit = CSS_UNIT_PX, vunit = CSS_UNIT_PX;
		css_fixed szw = 0, szh = 0;
		css_unit szwu = CSS_UNIT_PX, szhu = CSS_UNIT_PX;
		uint8_t bgsz, rep;
		uint8_t mode_x = 0, mode_y = 0;
		int nx = 1, ny = 1, px = 0, py = 0;
		int used_w = 0, used_h = 0;
		int lx, ly, lw, lh;
		int x, y;

		/* The list is shorter than n_bg_layers only if the style
		 * changed under a box that kept its slots; nothing to paint
		 * for a slot with no layer left. */
		if (layers[i].set == 0)
			continue;

		layer = &layers[i];

		/* This layer's own background-clip box. The single-<box>
		 * form of the shorthand sets origin and clip together, so
		 * the same box is what the layer is painted into -- which is
		 * the whole point of `linear-gradient(...) border-box`
		 * showing through a padding-box layer above it. */
		lx = ox;
		ly = oy;
		lw = (int) (width * scale);
		lh = (int) (height * scale);

		if (((layer->set & CSS_BG_LAYER_CLIP) ? layer->clip :
				css_computed_background_clip(bg->style)) ==
				CSS_BACKGROUND_CLIP_BORDER_BOX) {
			lx = border_rect->x0;
			ly = border_rect->y0;
			lw = border_rect->x1 - border_rect->x0;
			lh = border_rect->y1 - border_rect->y0;
		}

		if (r.x0 < lx) r.x0 = lx;
		if (r.y0 < ly) r.y0 = ly;
		if (r.x1 > lx + lw) r.x1 = lx + lw;
		if (r.y1 > ly + lh) r.y1 = ly + lh;

		if (r.x0 >= r.x1 || r.y0 >= r.y1)
			continue;

		if (slot->gradient != NULL) {
			/* A gradient has no intrinsic size, but it still has a
			 * tile: see html_gradient_tile(). */
			int gx = 0, gy = 0, gw = lw, gh = lh;

			if (layer->set & CSS_BG_LAYER_SIZE) {
				bgsz = layer->size_type;
				szw = layer->size_a;
				szh = layer->size_b;
				szwu = layer->size_unit_a;
				szhu = layer->size_unit_b;
			} else {
				bgsz = css_computed_background_size(bg->style,
						&szw, &szwu, &szh, &szhu);
			}

			if (layer->set & CSS_BG_LAYER_POSITION) {
				hpos = layer->position_a;
				vpos = layer->position_b;
				hunit = layer->position_unit_a;
				vunit = layer->position_unit_b;
			} else {
				css_computed_background_position(bg->style,
						&hpos, &hunit, &vpos, &vunit);
			}

			rep = (layer->set & CSS_BG_LAYER_REPEAT) ?
					layer->repeat :
					css_computed_background_repeat(bg->style);

			html_gradient_tile(bg->style, bgsz, szw, szwu, szh, szhu,
					hpos, hunit, vpos, vunit,
					rep == CSS_BACKGROUND_REPEAT_REPEAT ||
						rep == CSS_BACKGROUND_REPEAT_REPEAT_X,
					rep == CSS_BACKGROUND_REPEAT_REPEAT ||
						rep == CSS_BACKGROUND_REPEAT_REPEAT_Y,
					(int) (lw / scale), (int) (lh / scale),
					unit_len_ctx, &gx, &gy, &gw, &gh);

			{
				/* Only the tile: `no-repeat` paints one and
				 * leaves the rest bare. A repeating axis has
				 * the whole area for its tile, so this narrows
				 * nothing there. */
				int tx = lx + (int) (gx * scale);
				int ty = ly + (int) (gy * scale);
				int tw = (int) (gw * scale);
				int th = (int) (gh * scale);
				struct rect gr = r;

				if (gr.x0 < tx)
					gr.x0 = tx;
				if (gr.y0 < ty)
					gr.y0 = ty;
				if (gr.x1 > tx + tw)
					gr.x1 = tx + tw;
				if (gr.y1 > ty + th)
					gr.y1 = ty + th;

				if (gr.x0 >= gr.x1 || gr.y0 >= gr.y1)
					continue;
				if (ctx->plot->clip(ctx, &gr) != NSERROR_OK)
					return false;

				nsk_gradient_plot(ctx, slot->gradient,
						tx, ty, tw, th,
						scale, background_colour, &gr);
			}
			continue;
		}

		if (slot->content == NULL)
			continue;

		rep = (layer->set & CSS_BG_LAYER_REPEAT) ? layer->repeat :
				css_computed_background_repeat(bg->style);

		if (layer->set & CSS_BG_LAYER_SIZE) {
			bgsz = layer->size_type;
			szw = layer->size_a;
			szh = layer->size_b;
			szwu = layer->size_unit_a;
			szhu = layer->size_unit_b;
		} else {
			bgsz = css_computed_background_size(bg->style,
					&szw, &szwu, &szh, &szhu);
		}

		html_bg_repeat_modes(rep, bgsz, &mode_x, &mode_y);
		repeat_x = (mode_x == CSS_BG_REPEAT_AXIS_REPEAT);
		repeat_y = (mode_y == CSS_BG_REPEAT_AXIS_REPEAT);

		html_background_used_size_v(bg->style, bgsz, szw, szwu,
				szh, szhu, slot->content,
				width, height, unit_len_ctx,
				&used_w, &used_h, &repeat_x, &repeat_y);

		/* space / round: `round` on one axis with an auto size on the
		 * other scales that other axis too, keeping the image's
		 * ratio (section 3.4). */
		{
			int old_w = used_w, old_h = used_h;

			html_bg_axis_tiling(mode_x, width, &used_w, &repeat_x,
					&nx, &px);
			html_bg_axis_tiling(mode_y, height, &used_h, &repeat_y,
					&ny, &py);
			if (bgsz == CSS_BACKGROUND_SIZE_AUTO) {
				if (mode_x == CSS_BG_REPEAT_AXIS_ROUND &&
				    mode_y != CSS_BG_REPEAT_AXIS_ROUND &&
				    old_w > 0)
					used_h = old_h * used_w / old_w;
				else if (mode_y == CSS_BG_REPEAT_AXIS_ROUND &&
					 mode_x != CSS_BG_REPEAT_AXIS_ROUND &&
					 old_h > 0)
					used_w = old_w * used_h / old_h;
				if (used_w < 1)
					used_w = 1;
				if (used_h < 1)
					used_h = 1;
			}
		}

		if (layer->set & CSS_BG_LAYER_POSITION) {
			hpos = layer->position_a;
			vpos = layer->position_b;
			hunit = layer->position_unit_a;
			vunit = layer->position_unit_b;
		} else {
			css_computed_background_position(bg->style,
					&hpos, &hunit, &vpos, &vunit);
		}

		/* spaced tiles are pinned to the area's edges: the position
		 * only applies where a single tile is placed */
		x = ox + (nx > 1 ? 0 : (int) (nscss_len2px_pct_round(bg->style,
				unit_len_ctx, hpos, hunit,
				width - used_w) * scale));
		y = oy + (ny > 1 ? 0 : (int) (nscss_len2px_pct_round(bg->style,
				unit_len_ctx, vpos, vunit,
				height - used_h) * scale));

		if (!repeat_x) {
			int span = (nx - 1) * px + used_w;

			if (r.x0 < x)
				r.x0 = x;
			if (r.x1 > x + span * scale)
				r.x1 = x + span * scale;
		}
		if (!repeat_y) {
			int span = (ny - 1) * py + used_h;

			if (r.y0 < y)
				r.y0 = y;
			if (r.y1 > y + span * scale)
				r.y1 = y + span * scale;
		}

		if (r.x0 >= r.x1 || r.y0 >= r.y1)
			continue;

		if (ctx->plot->clip(ctx, &r) != NSERROR_OK)
			return false;

		memset(&data, 0, sizeof(data));
		data.x = x;
		data.y = y;
		data.width = ceilf(used_w * scale);
		data.height = ceilf(used_h * scale);
		data.background_colour = background_colour;
		data.scale = scale;
		data.repeat_x = repeat_x;
		data.repeat_y = repeat_y;

		/* As for layer 0: a failed redraw is not fatal. */
		html_bg_plot_tiles(slot->content, &data, &r, nx, px, ny, py,
				scale, ctx);
	}

	return true;
}


/**
 * html_background_used_size_v() for a box's own (layer 0) background-size.
 */
static void html_background_used_size(const css_computed_style *style,
		struct hlcache_handle *image,
		int area_w, int area_h, const css_unit_ctx *unit_len_ctx,
		int *used_w, int *used_h, bool *repeat_x, bool *repeat_y)
{
	css_fixed szw = 0, szh = 0;
	css_unit szwu = CSS_UNIT_PX, szhu = CSS_UNIT_PX;
	uint8_t bgsz;

	bgsz = css_computed_background_size(style, &szw, &szwu, &szh, &szhu);

	html_background_used_size_v(style, bgsz, szw, szwu, szh, szhu,
			image, area_w, area_h, unit_len_ctx,
			used_w, used_h, repeat_x, repeat_y);
}


/**
 * Plot background images.
 *
 * The reason for the presence of \a background is the backwards compatibility
 * mess that is backgrounds on &lt;body&gt;. The background will be drawn relative
 * to \a box, using the background information contained within \a background.
 *
 * \param  x	  coordinate of box
 * \param  y	  coordinate of box
 * \param  box	  box to draw background image of
 * \param  scale  scale for redraw
 * \param  clip   current clip rectangle
 * \param  background_colour  current background colour
 * \param  background  box containing background details (usually \a box)
 * \param  radii   the box's rounded shape, or NULL if it has no border-radius
 * \param  unit_len_ctx  Length conversion context
 * \param  ctx      current redraw context
 * \return true if successful, false otherwise
 */

/**
 * Paint the column-group and column backgrounds under a table cell.
 *
 * CSS 2.1 17.5.1 layers them between the table and the row groups; a cell
 * covers its own part of every column it starts in, so painting the column's
 * colour over the cell's border box before the cell's own background comes
 * to the same picture. Colours only: a column has no box to hang a fetched
 * background image on.
 */
static void html_redraw_table_col_bg(struct box *cell, int bx, int by,
		int bw, int bh, const struct rect *clip,
		const struct redraw_context *ctx)
{
	struct box *table;
	struct box_table_cols *tc;
	unsigned int c;
	int pass;

	if (cell->parent == NULL || cell->parent->parent == NULL)
		return;
	table = cell->parent->parent->parent;
	if (table == NULL || table->type != BOX_TABLE ||
			table->table_cols == NULL)
		return;
	tc = table->table_cols;
	c = cell->start_column;
	if (c >= tc->n)
		return;

	for (pass = 0; pass < 2; pass++) {
		const css_computed_style *s = pass == 0 ? tc->group[c] :
				tc->col[c];
		css_color bgcol;
		plot_style_t pstyle = {
			.fill_type = PLOT_OP_TYPE_SOLID,
		};
		struct rect r;

		if (s == NULL)
			continue;
		css_computed_background_color(s, &bgcol);
		if (nscss_color_is_transparent(bgcol))
			continue;
		pstyle.fill_colour = nscss_color_to_ns(bgcol);
		r.x0 = bx > clip->x0 ? bx : clip->x0;
		r.y0 = by > clip->y0 ? by : clip->y0;
		r.x1 = bx + bw < clip->x1 ? bx + bw : clip->x1;
		r.y1 = by + bh < clip->y1 ? by + bh : clip->y1;
		if (r.x0 < r.x1 && r.y0 < r.y1)
			ctx->plot->rectangle(ctx, &pstyle, &r);
	}
}

static bool html_redraw_cell_hidden(const struct box *box);

static bool html_redraw_background(int x, int y, struct box *box, float scale,
		const struct rect *clip, const struct rect *clip_border,
		const struct rect *border_rect, colour *background_colour,
		struct box *background,
		const struct html_radii *radii,
		const css_unit_ctx *unit_len_ctx,
		const struct redraw_context *ctx)
{
	bool repeat_x = false;
	bool repeat_y = false;
	bool plot_colour = true;
	bool plot_content;
	bool clip_to_children = false;
	struct box *clip_box = box;
	int ox = x, oy = y;
	int width, height;
	int bg_used_w = 0, bg_used_h = 0;
	uint8_t bg_mode_x = 0, bg_mode_y = 0;
	bool bg_size_auto = false;
	int bg_nx = 1, bg_ny = 1, bg_px = 0, bg_py = 0;
	css_fixed hpos = 0, vpos = 0;
	css_unit hunit = CSS_UNIT_PX, vunit = CSS_UNIT_PX;
	struct box *parent;
	struct rect r = *clip;
	css_color bgcol;
	int blend_mode = html_blend_mode(background->style);
	int bg_opacity = html_redraw_group_opacity;
	int bg_invert = html_filter_invert(background->style);
	/* A quarter turn or a mirror of this box, in the same bit layout the
	 * composite below takes: an icon that IS a background-image gets the
	 * turn its sheet asked for, through the machinery the same icon
	 * already gets when it is an <img>. */
	int bg_perm = 0;
	plot_style_t pstyle_fill_bg = {
		.fill_type = PLOT_OP_TYPE_SOLID,
		.fill_colour = *background_colour,
	};
	nserror res;

	if (ctx->background_images == false)
		return true;

	{
		bool fx = false, fy = false;

		bg_perm = html_box_quarter_turns(box);
		html_box_flips(box, &fx, &fy);
		bg_perm |= (fx ? 4 : 0) | (fy ? 8 : 0);

		/* A quarter turn of a box that is not square would throw away
		 * the corners that fall outside it; those go through
		 * html_redraw_box()'s layer instead. */
		if ((bg_perm & 3) != 0 &&
		    box->width + box->padding[LEFT] + box->padding[RIGHT] !=
		    box->height + box->padding[TOP] + box->padding[BOTTOM])
			bg_perm = 0;
	}

	plot_content = (background->background != NULL);

	/* TEMPORARY: a box whose style names a background image but which has
	 * no content to draw -- the fetch never completed, or the object was
	 * never attached. Distinguishes "not fetched" from "drawn wrong". */
	if (!plot_content && background->style != NULL) {
		lwc_string *bgu = NULL;

		if (css_computed_background_image(background->style, &bgu) ==
				CSS_BACKGROUND_IMAGE_IMAGE && bgu != NULL) {
			extern void nsk_log(const char *);
			static int bgnone_n;

			if (bgnone_n < 40) {
				char b[200];
				bgnone_n++;
				snprintf(b, sizeof(b),
					"BGNONE id=%.16s '%.100s'\n",
					box->id ? lwc_string_data(box->id) : "-",
					lwc_string_data(bgu));
				nsk_log(b);
			}
		}
	}

	if (plot_content) {
		if (!box->parent) {
			/* Root element, special case:
			 * background origin calc. is based on margin box */
			x -= box->margin[LEFT] * scale;
			y -= box->margin[TOP] * scale;
			width = box->margin[LEFT] + box->padding[LEFT] +
					box->width + box->padding[RIGHT] +
					box->margin[RIGHT];
			height = box->margin[TOP] + box->padding[TOP] +
					box->height + box->padding[BOTTOM] +
					box->margin[BOTTOM];
		} else {
			width = box->padding[LEFT] + box->width +
					box->padding[RIGHT];
			height = box->padding[TOP] + box->height +
					box->padding[BOTTOM];

			/* `background-origin` moves the positioning area --
			 * what background-position and percentage/cover/
			 * contain sizes resolve against -- out to the border
			 * box or in to the content box. x/y arrive as the
			 * padding box's corner in device pixels, widths in
			 * layout pixels, so the offsets are scaled and the
			 * sizes are not. libcss has carried the value since
			 * background_origin.c; nothing here read it, so every
			 * origin painted as padding-box. background-clip is
			 * a separate question, answered by the caller's
			 * clip rectangles. */
			switch (css_computed_background_origin(
					background->style)) {
			case CSS_BACKGROUND_ORIGIN_BORDER_BOX:
				x -= box->border[LEFT].width * scale;
				y -= box->border[TOP].width * scale;
				width += box->border[LEFT].width +
						box->border[RIGHT].width;
				height += box->border[TOP].width +
						box->border[BOTTOM].width;
				break;
			case CSS_BACKGROUND_ORIGIN_CONTENT_BOX:
				x += box->padding[LEFT] * scale;
				y += box->padding[TOP] * scale;
				width = box->width;
				height = box->height;
				break;
			default:
				break;
			}
		}
		/* handle background-repeat */
		{
			css_fixed szw = 0, szh = 0;
			css_unit szwu = CSS_UNIT_PX, szhu = CSS_UNIT_PX;
			uint8_t bgsz = css_computed_background_size(
					background->style, &szw, &szwu,
					&szh, &szhu);

			html_bg_repeat_modes(css_computed_background_repeat(
					background->style), bgsz,
					&bg_mode_x, &bg_mode_y);
			bg_size_auto = (bgsz == CSS_BACKGROUND_SIZE_AUTO);
		}
		repeat_x = (bg_mode_x == CSS_BG_REPEAT_AXIS_REPEAT);
		repeat_y = (bg_mode_y == CSS_BG_REPEAT_AXIS_REPEAT);
		if (repeat_x && repeat_y) {
			/* optimisation: only plot the colour if
			 * bitmap is not opaque */
			plot_colour = !content_get_opaque(background->background);
		}

		html_background_used_size(background->style,
				background->background,
				width, height, unit_len_ctx,
				&bg_used_w, &bg_used_h,
				&repeat_x, &repeat_y);

		/* space / round (see html_bg_axis_tiling) */
		{
			int old_w = bg_used_w, old_h = bg_used_h;

			html_bg_axis_tiling(bg_mode_x, width, &bg_used_w,
					&repeat_x, &bg_nx, &bg_px);
			html_bg_axis_tiling(bg_mode_y, height, &bg_used_h,
					&repeat_y, &bg_ny, &bg_py);
			if (bg_size_auto) {
				if (bg_mode_x == CSS_BG_REPEAT_AXIS_ROUND &&
				    bg_mode_y != CSS_BG_REPEAT_AXIS_ROUND &&
				    old_w > 0)
					bg_used_h = old_h * bg_used_w / old_w;
				else if (bg_mode_y == CSS_BG_REPEAT_AXIS_ROUND &&
					 bg_mode_x != CSS_BG_REPEAT_AXIS_ROUND &&
					 old_h > 0)
					bg_used_w = old_w * bg_used_h / old_h;
				if (bg_used_w < 1)
					bg_used_w = 1;
				if (bg_used_h < 1)
					bg_used_h = 1;
			}
		}

		/* handle background-position */
		css_computed_background_position(background->style,
				&hpos, &hunit, &vpos, &vunit);
		if (bg_nx > 1)
			hpos = 0, hunit = CSS_UNIT_PX;
		if (bg_ny > 1)
			vpos = 0, vunit = CSS_UNIT_PX;
		/* ROUNDED, not floored: a background-position percentage is an
		 * offset, not a size, so nothing is packed against it -- and
		 * acid3 leans on the difference. Its `99.8392283%` against a
		 * 622px span is 621.0 on paper and 620.9977 in 22.10 fixed
		 * point, so flooring put the red 20x20 marker one pixel left of
		 * the white block `map::after` places to cover it, and left a
		 * red line down the page's top right corner. Same reasoning as
		 * nscss_len2px_pct_round()'s own comment. */
		x += (int) (nscss_len2px_pct_round(background->style,
				unit_len_ctx, hpos, hunit,
				width - bg_used_w) * scale);

		y += (int) (nscss_len2px_pct_round(background->style,
				unit_len_ctx, vpos, vunit,
				height - bg_used_h) * scale);
	}

	/* special case for table rows as their background needs
	 * to be clipped to all the cells */
	if (box->type == BOX_TABLE_ROW) {
		css_fixed h = 0, v = 0;
		css_unit hu = CSS_UNIT_PX, vu = CSS_UNIT_PX;

		for (parent = box->parent;
			((parent) && (parent->type != BOX_TABLE));
				parent = parent->parent);
		assert(parent && (parent->style));

		css_computed_border_spacing(parent->style, &h, &hu, &v, &vu);

		clip_to_children = (h > 0) || (v > 0);

		/* `empty-cells: hide` takes the row's background out from
		 * behind a hidden cell too (CSS 2.1 17.6.1.1), which needs the
		 * per-cell pass even when no spacing asked for it. */
		if (!clip_to_children) {
			const struct box *c;

			for (c = box->children; c != NULL; c = c->next) {
				if (html_redraw_cell_hidden(c)) {
					clip_to_children = true;
					break;
				}
			}
		}

		if (clip_to_children)
			clip_box = box->children;
	}

	for (; clip_box; clip_box = clip_box->next) {
		/* clip to child boxes if needed */
		if (clip_to_children) {
			assert(clip_box->type == BOX_TABLE_CELL);

			/* update clip.* to the child cell */
			r.x0 = ox + (clip_box->x * scale);
			r.y0 = oy + (clip_box->y * scale);
			r.x1 = r.x0 + (clip_box->padding[LEFT] +
					clip_box->width +
					clip_box->padding[RIGHT]) * scale;
			r.y1 = r.y0 + (clip_box->padding[TOP] +
					clip_box->height +
					clip_box->padding[BOTTOM]) * scale;

			if (r.x0 < clip->x0) r.x0 = clip->x0;
			if (r.y0 < clip->y0) r.y0 = clip->y0;
			if (r.x1 > clip->x1) r.x1 = clip->x1;
			if (r.y1 > clip->y1) r.y1 = clip->y1;

			css_computed_background_color(clip_box->style, &bgcol);

			/* <td> attributes override <tr> */
			/* if the background content is opaque there
			 * is no need to plot underneath it.
			 */
			if ((r.x0 >= r.x1) ||
			    (r.y0 >= r.y1) ||
			    html_redraw_cell_hidden(clip_box) ||
			    (nscss_color_is_transparent(bgcol) == false) ||
			    ((clip_box->background != NULL) &&
			     content_get_opaque(clip_box->background)))
				continue;
		}

		/* plot the background colour */
		css_computed_background_color(background->style, &bgcol);

		if (nscss_color_is_transparent(bgcol) == false) {
			colour raw = nsk_colour_apply_opacity(
					nscss_color_to_ns(bgcol), bg_opacity);

			*background_colour = nsk_blend_bg(raw,
					*background_colour);
			/* The rectangle plotter blends over the pixels that
			 * are actually there, which is the only way a
			 * translucent tint over a background *image* comes
			 * out right: the tracked background colour knows
			 * nothing about images, and pre-blending against it
			 * turned samsung.com's rgba(0,0,0,.2) offer bar into
			 * flat #ccc over its hero photo. The pre-blended
			 * opaque value is still what text antialiasing and
			 * the bitmap fills below want. */
			pstyle_fill_bg.fill_colour = raw;
			if (plot_colour) {
				/* A mask-image clips this box's own fill to
				 * the shape of an image; only then is the
				 * plain rectangle wrong. */
				if (background == box &&
				    html_redraw_masked_fill(box, ox, oy,
						(box->padding[LEFT] +
						 box->width +
						 box->padding[RIGHT]) * scale,
						(box->padding[TOP] +
						 box->height +
						 box->padding[BOTTOM]) * scale,
						*background_colour,
						&r, ctx)) {
					/* painted through the mask */
				} else if (background == box &&
					   html_redraw_skewed_fill(box, ox, oy,
						(box->padding[LEFT] +
						 box->width +
						 box->padding[RIGHT]) * scale,
						(box->padding[TOP] +
						 box->height +
						 box->padding[BOTTOM]) * scale,
						*background_colour,
						&r, ctx)) {
					/* painted as a parallelogram */
				} else if (radii != NULL &&
					   html_radii_aa_solid(ctx,
						pstyle_fill_bg.fill_colour,
						radii, &r)) {
					/* border-radius, arcs antialiased */
				} else if (radii != NULL) {
					/* border-radius: the fill follows the
					 * corner arcs instead of the box. */
					struct html_radii_fill f;

					f.ctx = ctx;
					f.pstyle = pstyle_fill_bg;

					if (!html_redraw_rounded_bands(radii,
							&r,
							html_redraw_radii_fill_band,
							&f)) {
						return false;
					}
				} else {
					res = ctx->plot->rectangle(ctx,
							&pstyle_fill_bg, &r);
					if (res != NSERROR_OK) {
						return false;
					}
				}
			}
		}
		/* Then the layers underneath this box's own background, last
		 * one first -- see html_redraw_bg_layers(). They go between
		 * the colour and the image, which is where CSS puts them. */
		if (background->n_bg_layers > 0) {
			/* clip_border, not r: r has already been pulled in
			 * to layer 0's background-clip box, and a layer
			 * underneath may legitimately reach past it. */
			if (!html_redraw_bg_layers(ox, oy, box, background,
					scale, clip_border, border_rect,
					*background_colour,
					unit_len_ctx, ctx)) {
				return false;
			}

			/* The clip is left wherever the last layer put it. */
			if (ctx->plot->clip(ctx, &r) != NSERROR_OK)
				return false;
		}

		/* and plot the image */
		if (plot_content) {
			/* bg_used_w/h == natural size unless background-size
			 * (cover/contain) rescaled it above. */
			width = bg_used_w;
			height = bg_used_h;

			/* ensure clip area only as large as required */
			if (!repeat_x) {
				int span = (bg_nx - 1) * bg_px + width;

				if (r.x0 < x)
					r.x0 = x;
				if (r.x1 > x + span * scale)
					r.x1 = x + span * scale;
			}
			if (!repeat_y) {
				int span = (bg_ny - 1) * bg_py + height;

				if (r.y0 < y)
					r.y0 = y;
				if (r.y1 > y + span * scale)
					r.y1 = y + span * scale;
			}
			/* valid clipping rectangles only */
			if ((r.x0 < r.x1) && (r.y0 < r.y1)) {
				struct content_redraw_data bg_data;

				res = ctx->plot->clip(ctx, &r);
				if (res != NSERROR_OK) {
					return false;
				}

				bg_data.x = x;
				bg_data.y = y;
				bg_data.width = ceilf(width * scale);
				bg_data.height = ceilf(height * scale);
				bg_data.background_colour = *background_colour;
				bg_data.scale = scale;
				bg_data.repeat_x = repeat_x;
				bg_data.repeat_y = repeat_y;

				/* A blend mode composites the image with what
				 * is behind it rather than covering it. Only
				 * the box's own background is handled: for an
				 * inherited one there is no single box to
				 * cache the composite on. */
				if ((blend_mode != CSS_BLEND_MODE_NORMAL ||
				     bg_opacity < 255 || bg_invert != 0 ||
				     bg_perm != 0) &&
				    background == box && box->parent != NULL) {
					struct html_blend_ctx img;
					int pw = (box->padding[LEFT] +
						  box->width +
						  box->padding[RIGHT]) * scale;
					int ph = (box->padding[TOP] +
						  box->height +
						  box->padding[BOTTOM]) * scale;

					img.content = background->background;
					img.dx = x - ox;
					img.dy = y - oy;
					img.dw = bg_data.width;
					img.dh = bg_data.height;
					img.rw = 0;
					img.repeat_x = repeat_x;
					img.repeat_y = repeat_y;

					if (html_redraw_blended_bg(box,
							blend_mode, bg_opacity,
							bg_invert, bg_perm,
							ox, oy,
							pw, ph, &img,
							*background_colour,
							&r, ctx))
						goto blended;
				}

				/* We just continue if redraw fails */
				html_bg_plot_tiles(background->background,
						&bg_data, &r, bg_nx, bg_px,
						bg_ny, bg_py, scale, ctx);
			blended:
				;
			}
		}

		/* only <tr> rows being clipped to child boxes loop */
		if (!clip_to_children)
			return true;
	}
	return true;
}


/**
 * Plot an inline's background and/or background image.
 *
 * \param  x	  coordinate of box
 * \param  y	  coordinate of box
 * \param  box	  BOX_INLINE which created the background
 * \param  scale  scale for redraw
 * \param  clip	  coordinates of clip rectangle
 * \param  b	  coordinates of border edge rectangle
 * \param  first  true if this is the first rectangle associated with the inline
 * \param  last   true if this is the last rectangle associated with the inline
 * \param  background_colour  updated to current background colour if plotted
 * \param  unit_len_ctx  Length conversion context
 * \param  ctx      current redraw context
 * \return true if successful, false otherwise
 */

static bool html_redraw_inline_background(int x, int y, struct box *box,
		float scale, const struct rect *clip, struct rect b,
		bool first, bool last, colour *background_colour,
		const css_unit_ctx *unit_len_ctx,
		const struct redraw_context *ctx)
{
	struct rect r = *clip;
	bool repeat_x = false;
	bool repeat_y = false;
	bool plot_colour = true;
	bool plot_content;
	int bg_used_w = 0, bg_used_h = 0;
	css_fixed hpos = 0, vpos = 0;
	css_unit hunit = CSS_UNIT_PX, vunit = CSS_UNIT_PX;
	css_color bgcol;
	plot_style_t pstyle_fill_bg = {
		.fill_type = PLOT_OP_TYPE_SOLID,
		.fill_colour = *background_colour,
	};
	nserror res;

	plot_content = (box->background != NULL);

	if (html_redraw_printing && nsoption_bool(remove_backgrounds))
		return true;

	/* `background-clip: text` on an inline: its text boxes take the
	 * paint (html_redraw_text_box()), so there is no plate to lay. An
	 * image background cannot be handed down and is painted as ever. */
	if (!plot_content && box->style != NULL &&
			css_computed_background_clip(box->style) ==
					CSS_BACKGROUND_CLIP_TEXT)
		return true;

	if (plot_content) {
		/* handle background-repeat */
		switch (css_computed_background_repeat(box->style)) {
		case CSS_BACKGROUND_REPEAT_REPEAT:
			repeat_x = repeat_y = true;
			/* optimisation: only plot the colour if
			 * bitmap is not opaque
			 */
			plot_colour = !content_get_opaque(box->background);
			break;

		case CSS_BACKGROUND_REPEAT_REPEAT_X:
			repeat_x = true;
			break;

		case CSS_BACKGROUND_REPEAT_REPEAT_Y:
			repeat_y = true;
			break;

		case CSS_BACKGROUND_REPEAT_NO_REPEAT:
			break;

		default:
			break;
		}

		html_background_used_size(box->style, box->background,
				b.x1 - b.x0, b.y1 - b.y0, unit_len_ctx,
				&bg_used_w, &bg_used_h,
				&repeat_x, &repeat_y);

		/* handle background-position */
		css_computed_background_position(box->style,
				&hpos, &hunit, &vpos, &vunit);
		x += (int) nscss_len2px_pct_round(box->style, unit_len_ctx,
				hpos, hunit, b.x1 - b.x0 -
					bg_used_w * scale);

		/* A tile pinned to either edge of a non-repeating background
		 * is not drawn on the pieces it does not reach. Only a plain
		 * percentage says where it sits without measuring anything. */
		if (hunit == CSS_UNIT_PCT && !repeat_x &&
				((hpos < 2 && !first) ||
					(hpos > 98 && !last))) {
			plot_content = false;
		}

		y += (int) nscss_len2px_pct(box->style, unit_len_ctx,
				vpos, vunit, b.y1 - b.y0 -
					bg_used_h * scale);
	}

	/* plot the background colour */
	css_computed_background_color(box->style, &bgcol);

	if (nscss_color_is_transparent(bgcol) == false) {
		colour raw = nsk_colour_apply_opacity(
				nscss_color_to_ns(bgcol),
				html_redraw_group_opacity);

		*background_colour = nsk_blend_bg(raw, *background_colour);
		/* Translucent fills go to the plotter as-is; see the same
		 * spot in html_redraw_background(). */
		pstyle_fill_bg.fill_colour = raw;

		if (plot_colour) {
			if (html_redraw_masked_fill(box, b.x0, b.y0,
					b.x1 - b.x0, b.y1 - b.y0,
					*background_colour, &r,
					ctx)) {
				/* painted through the mask */
			} else if (html_redraw_skewed_fill(box, b.x0, b.y0,
					b.x1 - b.x0, b.y1 - b.y0,
					*background_colour, &r,
					ctx)) {
				/* painted as a parallelogram */
			} else {
				res = ctx->plot->rectangle(ctx,
						&pstyle_fill_bg, &r);
				if (res != NSERROR_OK) {
					return false;
				}
			}
		}
	}
	/* ColibriOS extension: a linear-gradient() background, over the
	 * colour and under the image, exactly as the block path does it.
	 * Without this a non-replaced inline whose ONLY background is a
	 * gradient painted nothing: hellomagazine.com masks the frame line
	 * running behind its section titles with
	 * `linear-gradient(180deg,transparent 20%,#fff 0)` on the heading
	 * span, so the rule ran straight through "WEDDINGS". The inline has
	 * no border-radius plumbing here, hence the NULL radii -- the bands
	 * degenerate to the one clipped rectangle. */
	if (box->gradient != NULL) {
		struct html_radii_gradient g;
		/* The tile, not the whole box: `background-size` and
		 * `background-position` mean the same thing for an inline's
		 * gradient as for a block's, and painting across the fragment
		 * regardless turned every underline idiom into a highlight.
		 * CodeMirror's merge view marks changed words with
		 * `background: linear-gradient(#ee443366,#ee443366)
		 * bottom/100% 2px no-repeat` -- a two-pixel bar along the
		 * bottom edge -- and codemirror.net/try painted the whole word
		 * red instead (2026-09-04). Same call the block path makes;
		 * the positioning area is this fragment's border box, which is
		 * `box-decoration-break: clone` rather than the spec's default
		 * slice, and for a bar pinned to one edge the two agree. */
		css_fixed gszw = 0, gszh = 0;
		css_unit gszwu = CSS_UNIT_PX, gszhu = CSS_UNIT_PX;
		css_fixed ghp = 0, gvp = 0;
		css_unit ghu = CSS_UNIT_PX, gvu = CSS_UNIT_PX;
		uint8_t gsz;
		enum css_background_repeat_e grep;
		int gx = 0, gy = 0, gw = 0, gh = 0;

		gsz = css_computed_background_size(box->style, &gszw, &gszwu,
				&gszh, &gszhu);
		css_computed_background_position(box->style, &ghp, &ghu,
				&gvp, &gvu);
		grep = css_computed_background_repeat(box->style);

		html_gradient_tile(box->style, gsz, gszw, gszwu, gszh, gszhu,
				ghp, ghu, gvp, gvu,
				grep == CSS_BACKGROUND_REPEAT_REPEAT ||
					grep == CSS_BACKGROUND_REPEAT_REPEAT_X,
				grep == CSS_BACKGROUND_REPEAT_REPEAT ||
					grep == CSS_BACKGROUND_REPEAT_REPEAT_Y,
				(int) ((b.x1 - b.x0) / scale),
				(int) ((b.y1 - b.y0) / scale),
				unit_len_ctx, &gx, &gy, &gw, &gh);

		g.ctx = ctx;
		g.grad = box->gradient;
		g.bx = b.x0 + (int) (gx * scale);
		g.by = b.y0 + (int) (gy * scale);
		g.bw = (int) (gw * scale);
		g.bh = (int) (gh * scale);
		g.scale = scale;
		g.bg = *background_colour;

		{
			/* Nothing outside the tile: `no-repeat` paints one
			 * tile and leaves the rest bare. On a repeating axis
			 * the tile is the whole area (html_gradient_tile makes
			 * it so), and this narrows nothing. */
			struct rect gr = r;

			if (gr.x0 < g.bx)
				gr.x0 = g.bx;
			if (gr.y0 < g.by)
				gr.y0 = g.by;
			if (gr.x1 > g.bx + g.bw)
				gr.x1 = g.bx + g.bw;
			if (gr.y1 > g.by + g.bh)
				gr.y1 = g.by + g.bh;

			if (gr.x0 < gr.x1 && gr.y0 < gr.y1 &&
			    ctx->plot->clip(ctx, &gr) == NSERROR_OK) {
				html_redraw_rounded_bands(NULL, &gr,
						html_redraw_radii_gradient_band,
						&g);
			}
			/* Whatever follows expects the fragment's clip. */
			if (ctx->plot->clip(ctx, &r) != NSERROR_OK)
				return false;
		}
		/* The backdrop text over this box is anti-aliased against.
		 * In fast mode the box really is one flat colour, so use that
		 * one rather than the stop mean -- otherwise the glyph edges
		 * are blended towards a colour that is nowhere on the box. */
		*background_colour = nsk_blend_bg(nsoption_bool(fast_mode) ?
			nsk_gradient_flat(box->gradient,
					  b.x1 - b.x0, b.y1 - b.y0, scale) :
			nsk_gradient_avg(box->gradient), *background_colour);
	}

	/* and plot the image */
	if (plot_content) {
		/* the used size, which is the natural one unless
		 * background-size rescaled it above */
		int width = bg_used_w;
		int height = bg_used_h;

		if (!repeat_x) {
			if (r.x0 < x)
				r.x0 = x;
			if (r.x1 > x + width * scale)
				r.x1 = x + width * scale;
		}
		if (!repeat_y) {
			if (r.y0 < y)
				r.y0 = y;
			if (r.y1 > y + height * scale)
				r.y1 = y + height * scale;
		}
		/* valid clipping rectangles only */
		if ((r.x0 < r.x1) && (r.y0 < r.y1)) {
			struct content_redraw_data bg_data;

			res = ctx->plot->clip(ctx, &r);
			if (res != NSERROR_OK) {
				return false;
			}

			bg_data.x = x;
			bg_data.y = y;
			bg_data.width = ceilf(width * scale);
			bg_data.height = ceilf(height * scale);
			bg_data.background_colour = *background_colour;
			bg_data.scale = scale;
			bg_data.repeat_x = repeat_x;
			bg_data.repeat_y = repeat_y;

			/* We just continue if redraw fails */
			content_redraw(box->background, &bg_data, &r, ctx);
		}
	}

	return true;
}


/**
 * Plot one horizontal run of a decoration line, \a thick pixels deep.
 *
 * A filled rectangle rather than a stroked line: libnsfb's line plotter
 * ignores the pen's width as well as its pattern, so a thick line drawn as a
 * line comes out one pixel deep.
 */

static bool
html_redraw_decoration_run(const struct redraw_context *ctx,
			   colour colour, int x0, int x1, int y, int thick)
{
	plot_style_t pstyle = {
		.fill_type = PLOT_OP_TYPE_SOLID,
		.fill_colour = colour,
		.stroke_type = PLOT_OP_TYPE_NONE,
	};
	struct rect rect;

	if (x1 <= x0 || thick < 1) {
		return true;
	}

	rect.x0 = x0;
	rect.x1 = x1;
	rect.y0 = y;
	rect.y1 = y + thick;

	return ctx->plot->rectangle(ctx, &pstyle, &rect) == NSERROR_OK;
}


/**
 * Plot one decoration line, in the style text-decoration-style asks for.
 *
 * Coordinates are already scaled, as is \a thick, which is the used value of
 * text-decoration-thickness: it sets the depth of the line and the metrics of
 * everything derived from it -- dash lengths, the gap of `double`, the
 * amplitude of `wavy`.
 *
 * \param  ctx     current redraw context
 * \param  colour  colour for the line
 * \param  style   CSS_TEXT_DECORATION_STYLE_* value
 * \param  x0      left edge
 * \param  x1      right edge
 * \param  y       vertical position of the line
 * \param  thick   line thickness in device pixels, at least 1
 * \return true if successful, false otherwise
 */

static bool
html_redraw_decoration_line(const struct redraw_context *ctx,
			    colour colour,
			    uint8_t style,
			    int x0, int x1, int y,
			    int thick)
{
	if (thick < 1) {
		thick = 1;
	}

	switch (style) {
	case CSS_TEXT_DECORATION_STYLE_DOTTED:
	case CSS_TEXT_DECORATION_STYLE_DASHED:
	{
		/* The dashes are emitted here rather than left to
		 * PLOT_OP_TYPE_DOT/DASH: libnsfb's line plotter ignores the
		 * pen's stroke pattern, and the CSS dash metrics scale with
		 * the line thickness, which a fixed 32-bit device pattern
		 * cannot express.
		 *
		 * Dots are one thickness long, dashes three, each followed by
		 * a gap of its own length. */
		int on = (style == CSS_TEXT_DECORATION_STYLE_DOTTED) ?
				thick : 3 * thick;
		int cx = x0;

		while (cx < x1) {
			if (!html_redraw_decoration_run(ctx, colour, cx,
					(cx + on > x1) ? x1 : cx + on,
					y, thick)) {
				return false;
			}

			cx += 2 * on;
		}
		return true;
	}

	case CSS_TEXT_DECORATION_STYLE_DOUBLE:
		/* Two lines, the first where the single line would be and
		 * the second a thickness-wide gap below it. */
		return html_redraw_decoration_run(ctx, colour, x0, x1,
					y, thick) &&
		       html_redraw_decoration_run(ctx, colour, x0, x1,
					y + 2 * thick, thick);

	case CSS_TEXT_DECORATION_STYLE_WAVY:
	{
		/* Zigzag between y-thick and y+thick; one segment per half
		 * period, drawn as `thick` stacked lines because the plotter
		 * cannot widen a diagonal either. */
		plot_style_t pstyle = {
			.stroke_type = PLOT_OP_TYPE_SOLID,
			.stroke_colour = colour,
		};
		struct rect rect;
		int cx = x0;
		bool up = true;

		while (cx < x1) {
			int nx = cx + 2 * thick;
			int i;

			if (nx > x1) {
				nx = x1;
			}

			rect.x0 = cx;
			rect.x1 = nx;

			for (i = 0; i != thick; i++) {
				rect.y0 = (up ? y + thick : y - thick) + i;
				rect.y1 = (up ? y - thick : y + thick) + i;

				if (ctx->plot->line(ctx, &pstyle, &rect) !=
						NSERROR_OK) {
					return false;
				}
			}

			cx = nx;
			up = !up;
		}
		return true;
	}

	default:
		break;
	}

	return html_redraw_decoration_run(ctx, colour, x0, x1, y, thick);
}


/**
 * Distance from the top of a text box down to its baseline.
 *
 * Decorations hang off the baseline rather than off a fraction of each box's
 * own height: a run in a smaller font sits in a shorter box, and measuring
 * from its own top put its underline lower than the surrounding text's. The
 * baselines are what line up, so that is what the line has to follow.
 */

static int
html_redraw_decoration_baseline(struct box *c,
				const css_unit_ctx *unit_len_ctx)
{
	plot_font_style_t fstyle;

	if (c->style == NULL) {
		return c->height * 3 / 4;
	}

	font_plot_style_from_css(unit_len_ctx, c->style, &fstyle);

	return font_baseline(&fstyle, c->height);
}



/* ---- skip-ink ----------------------------------------------------------
 *
 * The underline used to sit 0.24em under the baseline -- well clear of every
 * descender -- because a line drawn where a browser draws it (0.05em, all but
 * touching the text) would be cut straight through every p, g and y. Browsers
 * get away with it because they punch a gap around the descending ink
 * (`text-decoration-skip-ink: auto`, the initial value).
 *
 * So do this now. Which glyphs descend is read off the character, not off the
 * font: the layout table exposes advances, not glyph bounding boxes, so a
 * per-glyph outline query would mean a new frontend entry point. The set below
 * is the Latin and Cyrillic descenders; anything outside it is treated as
 * sitting on the baseline, which is the safe direction (a missed descender
 * gets a line through its tail, exactly as before this existed).
 *
 * Cost is two width() measurements per descending character in a DECORATED
 * run -- link text, mostly -- and nothing at all for a run with no descenders,
 * which is the common case.
 */

/* Does this code point drop below the baseline in a typical face? */
static bool html_redraw_glyph_descends(uint32_t c)
{
	switch (c) {
	/* Latin */
	case 'g': case 'j': case 'p': case 'q': case 'y':
	/* Latin, less common but real */
	case 0x00df:			/* sharp s */
	case 0x00fd: case 0x00ff:	/* y acute, y diaeresis */
	case 0x0135:			/* j circumflex */
	/* Cyrillic */
	case 0x0434:			/* de */
	case 0x0437:			/* ze */
	case 0x0440:			/* er */
	case 0x0443:			/* u */
	case 0x0444:			/* ef */
	case 0x0446:			/* tse */
	case 0x0449:			/* shcha */
	case 0x045f:			/* dzhe */
	case 0x0426:			/* TSE */
	case 0x0429:			/* SHCHA */
		return true;
	default:
		return false;
	}
}

#define DECORATION_MAX_SKIPS 24

/**
 * Draw one underline run, punching a gap around each descending glyph.
 *
 * Falls back to a plain line whenever the text cannot be measured, so a
 * frontend without a width() is exactly as it was.
 *
 * \param  ctx     current redraw context
 * \param  colour  line colour
 * \param  dstyle  CSS_TEXT_DECORATION_STYLE_* value
 * \param  c       the TEXT box the line runs under
 * \param  unit_len_ctx  length conversion context
 * \param  scale   redraw scale
 * \param  x0      left edge of the run, device px
 * \param  x1      right edge of the run, device px
 * \param  y       line position, device px
 * \param  thick   line thickness, device px
 * 
eturn true if successful, false otherwise
 */
static bool
html_redraw_decoration_skip_ink(const struct redraw_context *ctx,
				colour colour,
				uint8_t dstyle,
				struct box *c,
				const css_unit_ctx *unit_len_ctx,
				float scale,
				int x0, int x1, int y,
				int thick)
{
	plot_font_style_t fstyle;
	int cut[DECORATION_MAX_SKIPS][2];
	unsigned int ncut = 0;
	size_t i = 0;
	int gap;
	int pen;

	if (c->style == NULL || c->text == NULL || c->length == 0 ||
			guit == NULL || guit->layout == NULL ||
			guit->layout->width == NULL) {
		return html_redraw_decoration_line(ctx, colour, dstyle,
				x0, x1, y, thick);
	}

	font_plot_style_from_css(unit_len_ctx, c->style, &fstyle);

	/* The gap either side of the ink. Chrome's is about a sixth of the
	 * line's own thickness plus a little; a whole pixel is the smallest
	 * that reads as a gap at this size. */
	gap = thick;
	if (gap < 1)
		gap = 1;

	while (i < c->length && ncut < DECORATION_MAX_SKIPS) {
		uint32_t ch = (unsigned char) c->text[i];
		size_t clen = 1;
		int wa = 0, wb = 0;

		/* Minimal UTF-8 decode: the set above only reaches U+04xx. */
		if (ch >= 0xc0) {
			if ((ch & 0xe0) == 0xc0 && i + 1 < c->length) {
				clen = 2;
				ch = ((ch & 0x1f) << 6) |
					(c->text[i + 1] & 0x3f);
			} else if ((ch & 0xf0) == 0xe0 && i + 2 < c->length) {
				clen = 3;
				ch = ((ch & 0x0f) << 12) |
					((c->text[i + 1] & 0x3f) << 6) |
					(c->text[i + 2] & 0x3f);
			} else if ((ch & 0xf8) == 0xf0 && i + 3 < c->length) {
				clen = 4;
				ch = 0;		/* far outside the set */
			}
		}

		if (html_redraw_glyph_descends(ch) == false) {
			i += clen;
			continue;
		}

		/* A zero-length measurement is zero; not every backend
		 * agrees, so do not ask. */
		if (i > 0 && guit->layout->width(&fstyle, c->text, i, &wa) !=
					NSERROR_OK) {
			break;			/* unmeasurable: plain line */
		}
		if (guit->layout->width(&fstyle, c->text, i + clen, &wb) !=
					NSERROR_OK) {
			break;
		}

		cut[ncut][0] = x0 + (int) (wa * scale) - gap;
		cut[ncut][1] = x0 + (int) (wb * scale) + gap;
		if (cut[ncut][1] > cut[ncut][0])
			ncut++;

		i += clen;
	}

	if (ncut == 0) {
		return html_redraw_decoration_line(ctx, colour, dstyle,
				x0, x1, y, thick);
	}

	/* The cuts come out in order and may touch; draw what is left. */
	pen = x0;
	for (i = 0; i < ncut; i++) {
		int a = cut[i][0], b = cut[i][1];

		if (a > pen) {
			if (a > x1)
				a = x1;
			if (!html_redraw_decoration_line(ctx, colour, dstyle,
					pen, a, y, thick)) {
				return false;
			}
		}
		if (b > pen)
			pen = b;
	}

	if (pen < x1) {
		return html_redraw_decoration_line(ctx, colour, dstyle,
				pen, x1, y, thick);
	}

	return true;
}

/**
 * One decoration run over a TEXT box: skip the descending ink, but only for
 * an underline. An overline is above the ascenders and a line-through is
 * meant to strike the glyphs, so both stay solid.
 */
static bool
html_redraw_decoration_run_for_text(const struct redraw_context *ctx,
				    colour colour,
				    uint8_t dstyle,
				    struct box *c,
				    const css_unit_ctx *unit_len_ctx,
				    float scale,
				    bool under,
				    int x0, int x1, int y,
				    int thick)
{
	if (under) {
		return html_redraw_decoration_skip_ink(ctx, colour, dstyle,
				c, unit_len_ctx, scale, x0, x1, y, thick);
	}

	return html_redraw_decoration_line(ctx, colour, dstyle,
			x0, x1, y, thick);
}


/**
 * Plot text decoration for an inline box.
 *
 * \param  box     box to plot decorations for, of type BOX_INLINE
 * \param  x       x coordinate of parent of box
 * \param  y       y coordinate of parent of box
 * \param  scale   scale for redraw
 * \param  colour  colour for decorations
 * \param  dstyle  CSS_TEXT_DECORATION_STYLE_* value
 * \param  thick   line thickness in device pixels
 * \param  offset  position of the line relative to the baseline, layout px
 * \param  under   this run is an underline, so skip the descending ink
 * \param  unit_len_ctx  length conversion context
 * \param  ctx	   current redraw context
 * \return true if successful, false otherwise
 */

/**
 * Where a decoration line sits for one text box, layout px from the box's
 * top: at \a offset from the baseline, or -- `text-underline-position:
 * under` (CSS Text Decoration 3 section 2.4) -- at the bottom of the box,
 * clear of every descender, which is where the box's line-height ends.
 */
static int html_redraw_decoration_y(const struct box *c, int offset,
		bool at_bottom, int thick_layout,
		const css_unit_ctx *unit_len_ctx)
{
	if (at_bottom) {
		int y = c->height - thick_layout;

		return y > 0 ? y : 0;
	}
	return offset + html_redraw_decoration_baseline(c, unit_len_ctx);
}

static bool
html_redraw_text_decoration_inline(struct box *box,
				   int x, int y,
				   float scale,
				   colour colour,
				   uint8_t dstyle,
				   int thick,
				   int offset,
				   bool under,
				   bool at_bottom,
				   const css_unit_ctx *unit_len_ctx,
				   const struct redraw_context *ctx)
{
	struct box *c;
	int thick_layout = (int) (thick / scale + 0.5);
	/* A block inside the inline puts the rest of the run in a later
	 * inline container; dx/dy carry the step to it, so its text is
	 * underlined where it is drawn (box_inline_run_next). */
	bool split = box_inline_run_is_split(box);
	int dx = 0, dy = 0;

	for (c = split ? box_inline_run_next(box, &dx, &dy) : box->next;
	     c && c != box->inline_end;
	     c = split ? box_inline_run_next(c, &dx, &dy) : c->next) {
		if (c->type != BOX_TEXT) {
			continue;
		}
		if (!html_redraw_decoration_run_for_text(ctx, colour, dstyle,
				c, unit_len_ctx, scale, under,
				(x + dx + c->x) * scale,
				(x + dx + c->x + c->width) * scale,
				(y + dy + c->y + html_redraw_decoration_y(c, offset,
					at_bottom, thick_layout,
					unit_len_ctx)) * scale,
				thick)) {
			return false;
		}
	}
	return true;
}


/**
 * Plot text decoration for an non-inline box.
 *
 * \param  box     box to plot decorations for, of type other than BOX_INLINE
 * \param  x       x coordinate of box
 * \param  y       y coordinate of box
 * \param  scale   scale for redraw
 * \param  colour  colour for decorations
 * \param  dstyle  CSS_TEXT_DECORATION_STYLE_* value
 * \param  thick   line thickness in device pixels
 * \param  offset  position of the line relative to the baseline, layout px
 * \param  under   this run is an underline, so skip the descending ink
 * \param  unit_len_ctx  length conversion context
 * \param  ctx	   current redraw context
 * \return true if successful, false otherwise
 */

static bool
html_redraw_text_decoration_block(struct box *box,
				  int x, int y,
				  float scale,
				  colour colour,
				  uint8_t dstyle,
				  int thick,
				  int offset,
				  bool under,
				  bool at_bottom,
				  const css_unit_ctx *unit_len_ctx,
				  const struct redraw_context *ctx)
{
	struct box *c;
	int thick_layout = (int) (thick / scale + 0.5);

	/* draw through text descendants */
	for (c = box->children; c; c = c->next) {
		if (c->type == BOX_TEXT) {
			if (!html_redraw_decoration_run_for_text(ctx, colour,
					dstyle, c, unit_len_ctx, scale, under,
					(x + c->x) * scale,
					(x + c->x + c->width) * scale,
					(y + c->y + html_redraw_decoration_y(c,
						offset, at_bottom, thick_layout,
						unit_len_ctx)) * scale,
					thick)) {
				return false;
			}
		} else if ((c->type == BOX_INLINE_CONTAINER) || (c->type == BOX_BLOCK)) {
			if (!html_redraw_text_decoration_block(c,
					x + c->x, y + c->y,
					scale, colour, dstyle, thick, offset,
					under, at_bottom, unit_len_ctx, ctx))
				return false;
		}
	}
	return true;
}


/**
 * Plot text decoration for a box.
 *
 * \param  box       box to plot decorations for
 * \param  x_parent  x coordinate of parent of box
 * \param  y_parent  y coordinate of parent of box
 * \param  scale     scale for redraw
 * \param  background_colour  current background colour
 * \param  unit_len_ctx  length conversion context
 * \param  ctx	     current redraw context
 * \return true if successful, false otherwise
 */

static bool html_redraw_text_decoration(struct box *box,
		int x_parent, int y_parent, float scale,
		colour background_colour, const css_unit_ctx *unit_len_ctx,
		const struct redraw_context *ctx)
{
	static const enum css_text_decoration_e decoration[] = {
		CSS_TEXT_DECORATION_UNDERLINE, CSS_TEXT_DECORATION_OVERLINE,
		CSS_TEXT_DECORATION_LINE_THROUGH };
	/* Where each line sits relative to the baseline, as a fraction of the
	 * DECORATING box's em -- not of each descendant's own box height. It
	 * is the decorating box that owns the decoration, so a smaller inline
	 * inside it (a <code> at 13px in 16px text) must not drag the line
	 * down to its own metrics: in every other browser the two run on.
	 *
	 * The underline sits just under the baseline, where a browser puts it
	 * (Chrome: baseline + 0.05em). It used to be pushed down to 0.24em,
	 * clear of every descender, because a line this close would otherwise
	 * be cut through every p and g -- and now it is not:
	 * html_redraw_decoration_skip_ink() punches a gap around the
	 * descending glyphs, which is what `text-decoration-skip-ink: auto`
	 * (the initial value) asks for. The overline still clears the
	 * ascenders. */
	static const float line_offset[] = { 0.08, -0.88, -0.28 };
	colour fgcol;
	unsigned int i;
	css_color col;
	uint8_t dstyle;
	css_fixed tlen = 0;
	css_unit tunit = CSS_UNIT_PX;
	int thick = 1;
	bool zero = false;
	int em;
	/* text-underline-position: under puts the underline below the
	 * descenders; from-font and auto keep the baseline offset (there is
	 * no underline metric in the font backend to read). */
	bool under_pos = (css_computed_text_underline_position(box->style) &
			CSS_TEXT_UNDERLINE_POSITION_UNDER) != 0;

	/* text-decoration-color, which resolves to the computed `color` when
	 * it is currentColor (its initial value) */
	css_computed_text_decoration_color(box->style, &col);
	fgcol = nscss_color_to_ns(col);

	em = FIXTOINT(css_unit_len2device_px(box->style, unit_len_ctx,
			INTTOFIX(1), CSS_UNIT_EM));

	dstyle = css_computed_text_decoration_style(box->style);

	/* text-decoration-thickness. `auto` is a tenth of the em truncated to
	 * whole pixels, which is what Chrome draws: measured over 12..200px it
	 * is exactly max(1, floor(size/10)), and identical in Arial, Times,
	 * Verdana and monospace -- so it is a function of the size, not of the
	 * font's underline metric. `from-font` lands here too: there is no
	 * underline thickness in this port's font backend to read.
	 *
	 * Chrome then puts that line at baseline+0.05em; we keep it below the
	 * descenders instead, because it skips the ink around them and we do
	 * not. A percentage is of 1em (CSS Text Decoration 4, 2.2). */
	thick = em / 10;

	if (css_computed_text_decoration_thickness(box->style, &tlen, &tunit) ==
			CSS_TEXT_DECORATION_THICKNESS_SET) {
		/* Rounded, not floored. A line is not a box: nothing is
		 * packed against it, so there is no column-overflow reason to
		 * truncate, and truncating loses a whole pixel of a
		 * two-pixel line. browserscore.dev underlines "Recognized"
		 * with `dotted .13em`, which is 1.9px at this port's default
		 * font size -- floored to 1, that is a row of single pixels
		 * every other column in a pale grey, which is to say nothing
		 * at all. Chrome draws the 2px it rounds to. */
		thick = nscss_len2px_pct_round(box->style, unit_len_ctx,
				tlen, tunit, em);
		zero = (tlen == 0);
	}

	thick = (int) (thick * scale + 0.5);

	/* A declared thickness that rounds away must still be drawn; only a
	 * literal zero switches the line off entirely. */
	if (thick < 1)
		thick = zero ? 0 : 1;

	if (thick < 1)
		return true;

	/* antialias colour for under/overline */
	if (html_redraw_printing == false)
		fgcol = blend_colour(background_colour, fgcol);

	if (box->type == BOX_INLINE) {
		if (!box->inline_end)
			return true;
		for (i = 0; i != NOF_ELEMENTS(decoration); i++)
			if (css_computed_text_decoration(box->style) &
					decoration[i])
				if (!html_redraw_text_decoration_inline(box,
						x_parent, y_parent, scale,
						fgcol, dstyle, thick,
						(int) (line_offset[i] * em),
						i == 0, i == 0 && under_pos,
						unit_len_ctx, ctx))
					return false;
	} else {
		for (i = 0; i != NOF_ELEMENTS(decoration); i++)
			if (css_computed_text_decoration(box->style) &
					decoration[i])
				if (!html_redraw_text_decoration_block(box,
						x_parent + box->x,
						y_parent + box->y,
						scale,
						fgcol, dstyle, thick,
						(int) (line_offset[i] * em),
						i == 0, i == 0 && under_pos,
						unit_len_ctx, ctx))
					return false;
	}

	return true;
}


/**
 * Read the computed `object-fit` of a box.
 *
 * \param  box  Box to inspect
 * \return the fit mode; FILL (the CSS initial value) when there is no style
 */
static uint8_t html_redraw_object_fit(struct box *box)
{
	if (box->style == NULL)
		return CSS_OBJECT_FIT_FILL;

	return css_computed_object_fit(box->style);
}


/**
 * Size and centre a replaced element inside its box per object-fit.
 *
 * `cover` scales the intrinsic size up until it covers both axes and lets the
 * overflow be clipped away by the padding-edge clip html_redraw_box has
 * already installed for object boxes; `contain` scales it down until it fits
 * and centres it, leaving the box background showing on the short axis.
 * `none` paints at the intrinsic size, and `scale-down` is whichever of `none`
 * and `contain` yields the smaller box. All are centred.
 *
 * Sizes are in device pixels and are left untouched when the object has no
 * usable intrinsic size (so an SVG or nested HTML keeps filling its box).
 *
 * \param  fit  Fit mode, a CSS_OBJECT_FIT_* value
 * \param  iw   Intrinsic width of the object
 * \param  ih   Intrinsic height of the object
 * \param  bw   Width of the content box
 * \param  bh   Height of the content box
 * \param  ox   Updated with the x offset to apply within the box
 * \param  oy   Updated with the y offset to apply within the box
 * \param  ow   Updated with the width to paint the object at
 * \param  oh   Updated with the height to paint the object at
 */
/**
 * Place the fitted object within its box per `object-position`.
 *
 * The offset is the position expressed as "this point of the object sits on
 * that point of the box" (CSS Images 3 s5.2), which for a percentage is the
 * same formula background-position uses -- and which is why a percentage on an
 * object BIGGER than its box moves it the other way, exactly as intended: the
 * crop then keeps that end of the picture.
 *
 * \param style  the replaced element's style, or NULL for the initial centre
 * \param slack  box size minus object size on this axis (may be negative)
 * \param horz   reading the horizontal half
 */
static int html_redraw_object_offset(const css_computed_style *style,
		int slack, bool horz)
{
	css_fixed h = 0, v = 0;
	css_unit hu = CSS_UNIT_PX, vu = CSS_UNIT_PX;
	css_fixed val;
	css_unit unit;

	if (style == NULL)
		return slack / 2;

	css_computed_object_position(style, &h, &hu, &v, &vu);
	val = horz ? h : v;
	unit = horz ? hu : vu;

	if (unit == CSS_UNIT_PCT) {
		/* In 64 bits: a css_fixed 100% is already 4.2e8, so scaling it
		 * up to divide would overflow the 32-bit type. */
		return (int) (((int64_t) slack * (int64_t) val) /
				(int64_t) INTTOFIX(100));
	}

	/* A length is measured from the box's own edge. */
	return FIXTOINT(val);
}

static void html_redraw_fit_object(uint8_t fit,
		const css_computed_style *style,
		int iw, int ih, int bw, int bh,
		int *ox, int *oy, int *ow, int *oh)
{
	int nw, nh;

	*ox = *oy = 0;
	*ow = bw;
	*oh = bh;

	if (fit == CSS_OBJECT_FIT_FILL || iw <= 0 || ih <= 0 ||
	    bw <= 0 || bh <= 0)
		return;

	/* scale-down is defined as the smaller of `none` and `contain`, which
	 * is `none` exactly when the intrinsic size already fits. */
	if (fit == CSS_OBJECT_FIT_SCALE_DOWN)
		fit = (iw <= bw && ih <= bh) ?
			CSS_OBJECT_FIT_NONE : CSS_OBJECT_FIT_CONTAIN;

	if (fit == CSS_OBJECT_FIT_NONE) {
		*ow = iw;
		*oh = ih;
		*ox = html_redraw_object_offset(style, bw - iw, true);
		*oy = html_redraw_object_offset(style, bh - ih, false);
		return;
	}

	/* Scale to match the box on one axis and derive the other from the
	 * intrinsic ratio. Which axis is the driver flips between the modes:
	 * cover takes whichever leaves no gap, contain whichever avoids the
	 * overflow. The comparison is the two cross-products of the ratios,
	 * done in 64-bit so a large image in a large box cannot overflow. */
	if (((int64_t) iw * bh > (int64_t) ih * bw) ==
	    (fit == CSS_OBJECT_FIT_CONTAIN)) {
		/* driven by width */
		nw = bw;
		nh = (int) (((int64_t) ih * bw + iw / 2) / iw);
	} else {
		/* driven by height */
		nh = bh;
		nw = (int) (((int64_t) iw * bh + ih / 2) / ih);
	}

	if (nw <= 0 || nh <= 0)
		return;			/* degenerate; keep the stretch */

	*ow = nw;
	*oh = nh;
	*ox = html_redraw_object_offset(style, bw - nw, true);
	*oy = html_redraw_object_offset(style, bh - nh, false);
}


/**
 * Redraw the text content of a box, possibly partially highlighted
 * because the text has been selected, or matches a search operation.
 *
 * \param html The html content to redraw text within.
 * \param  box      box with text content
 * \param  x        x co-ord of box
 * \param  y        y co-ord of box
 * \param  clip     current clip rectangle
 * \param  scale    current scale setting (1.0 = 100%)
 * \param  current_background_color
 * \param  ctx	    current redraw context
 * \return true iff successful and redraw should proceed
 */

/* ColibriOS extension: the paint handed down by `background-clip: text`.
 *
 * The plotter has no alpha mask, so the background cannot be clipped to the
 * glyphs. Instead the box's background layer is suppressed and its paint is
 * given to the text below it: html_redraw_box() records the source box's
 * border-box geometry here, and html_redraw_text_box() draws each run in
 * bands along the gradient's axis, one clip + one text draw per band. A solid
 * colour collapses to a single ordinary draw.
 *
 * A module global, not another recursion parameter: html_redraw_box() saves
 * and restores it around every box, which scopes it to the subtree without
 * touching a dozen call sites. `background-clip` is not inherited in CSS, but
 * its effect on descendant text is, and that is what this propagates.
 *
 * Only text that is itself transparent takes the paint. The clip is *under*
 * the glyphs, so opaque text hides it -- shopify.com styles a `bg-clip-text`
 * heading in white and grey and only turns the text transparent on hover,
 * which is the gradient's whole purpose there. Handing the paint to every
 * descendant run repainted that heading in the gradient's blue.
 */
struct nsk_textclip {
	bool active;
	void *grad;		/**< gradient to sample, or NULL */
	colour flat;		/**< solid colour, when grad == NULL */
	int bx, by, bw, bh;	/**< border box the paint is measured over */
	float scale;
};

static struct nsk_textclip nsk_textclip;

/** Bands per text run. Enough for a smooth ramp across a heading; runs of
 * equal colour are coalesced, so a flat "gradient" still costs one draw. */
#define NSK_TEXTCLIP_BANDS 24

/**
 * Draw one text box with the `background-clip: text` paint (see above).
 */
static bool html_redraw_text_clipped(const html_content *html, struct box *box,
		int x, int y, const struct rect *clip, float scale,
		plot_font_style_t *fstyle, bool excluded,
		const struct redraw_context *ctx)
{
	bool horizontal, ok = true;
	int lo, hi, span, i;

	if (nsk_textclip.grad == NULL) {
		fstyle->foreground = nsk_textclip.flat;

		return text_redraw(box->text, box->length, box->byte_offset,
				box->space, fstyle, x, y, clip, box->height,
				scale, excluded, (struct content *) html,
				html->sel, ctx);
	}

	/* Band only over the run itself: outside it there are no glyphs to
	 * paint, and the colour is sampled from absolute coordinates anyway. */
	horizontal = nsk_gradient_is_horizontal(nsk_textclip.grad);
	if (horizontal) {
		lo = max(clip->x0, x);
		hi = min(clip->x1, x + (int) (box->width * scale) + box->space);
	} else {
		lo = max(clip->y0, y);
		hi = min(clip->y1, y + (int) (box->height * scale));
	}
	if (lo >= hi)
		return true;

	span = hi - lo;

	for (i = 0; i < NSK_TEXTCLIP_BANDS && ok; ) {
		struct rect band = *clip;
		int a = lo + (int) ((long) span * i / NSK_TEXTCLIP_BANDS);
		int b;
		colour c;
		int j;

		c = nsk_gradient_colour_at(nsk_textclip.grad,
				nsk_textclip.bx, nsk_textclip.by,
				nsk_textclip.bw, nsk_textclip.bh,
				nsk_textclip.scale, a);

		/* coalesce the following bands of the same colour */
		for (j = i + 1; j <= NSK_TEXTCLIP_BANDS; j++) {
			int t = lo + (int) ((long) span * j /
					NSK_TEXTCLIP_BANDS);

			if (j == NSK_TEXTCLIP_BANDS)
				break;
			if (nsk_gradient_colour_at(nsk_textclip.grad,
					nsk_textclip.bx, nsk_textclip.by,
					nsk_textclip.bw, nsk_textclip.bh,
					nsk_textclip.scale, t) != c)
				break;
		}
		b = lo + (int) ((long) span * j / NSK_TEXTCLIP_BANDS);
		i = j;

		if (a >= b)
			continue;

		if (horizontal) {
			band.x0 = a;
			band.x1 = b;
		} else {
			band.y0 = a;
			band.y1 = b;
		}

		if (ctx->plot->clip(ctx, &band) != NSERROR_OK) {
			ok = false;
			break;
		}

		fstyle->foreground = c;

		ok = text_redraw(box->text, box->length, box->byte_offset,
				box->space, fstyle, x, y, &band, box->height,
				scale, excluded, (struct content *) html,
				html->sel, ctx);
	}

	/* restore the caller's clip whatever happened */
	if (ctx->plot->clip(ctx, clip) != NSERROR_OK)
		ok = false;

	return ok;
}

/*
 * text-overflow (CSS UI 3 section 7.3) is a rendering property: layout keeps
 * the line as it is, and the paint of the box that crosses its block
 * container's end edge stops short of it with a marker in the gap. The
 * block is found from the box's parents (the anonymous inline container and
 * any inline ancestors), and only a block with `overflow` other than visible
 * clips at all -- exactly the condition the spec puts on the property.
 *
 * \param box     the text box
 * \param x       its absolute x
 * \param limit   receives the block's content edge the text must stop at
 * \param marker  receives the author's marker string, or NULL for the
 *                ellipsis
 * \return the end that applies (css_text_overflow_end_e), CLIP for none
 */
static uint8_t html_text_overflow_end(const struct box *box, int x, int *limit,
		lwc_string **marker)
{
	const struct box *p = box->parent;
	int block_x = x - box->x;
	uint8_t start, end;
	lwc_string *strings[2] = { NULL, NULL };

	*marker = NULL;
	while (p != NULL && (p->type == BOX_INLINE ||
			p->type == BOX_INLINE_CONTAINER ||
			p->type == BOX_BR || p->type == BOX_TEXT)) {
		block_x -= p->x;
		p = p->parent;
	}
	if (p == NULL || p->style == NULL)
		return CSS_TEXT_OVERFLOW_END_CLIP;
	if (css_computed_overflow_x(p->style) == CSS_OVERFLOW_VISIBLE)
		return CSS_TEXT_OVERFLOW_END_CLIP;
	if (css_computed_text_overflow(p->style, &start, &end, strings, NULL,
			NULL) != CSS_TEXT_OVERFLOW_SET)
		return CSS_TEXT_OVERFLOW_END_CLIP;
	/* `block_x` is the block's PADDING origin: a child's x already counts
	 * its parent's left padding (a <button> with `padding: 0 11px` puts
	 * its inline container at x=11), and the walk above only undid the
	 * inline ancestors' own offsets. The content edge is therefore that
	 * origin plus the left padding -- without it the limit sat one
	 * padding-left short of the truth and any padded control ellipsised
	 * text that fitted perfectly well. reddit.com's "Join" button
	 * (content 24px, text 24px, padding 11px) painted as "J...". */
	if (css_computed_direction(p->style) == CSS_DIRECTION_RTL) {
		*limit = block_x + p->padding[LEFT];
		*marker = strings[0];
		return start;
	}
	*limit = block_x + p->padding[LEFT] + p->width;
	*marker = strings[1];
	return end;
}

/*
 * Paint a text box that crosses its block's end edge under text-overflow:
 * the part that fits, then the marker. Returns false only on a plot error;
 * `*done` says whether the box was handled here at all.
 */
static bool html_redraw_text_overflow(const html_content *html,
		struct box *box, int x, int y, const struct rect *clip,
		float scale, bool excluded, const plot_font_style_t *fstyle,
		int limit, uint8_t end, lwc_string *marker, bool *done,
		const struct redraw_context *ctx)
{
	static const char ellipsis[] = "\xe2\x80\xa6";
	const char *mark = ellipsis;
	size_t mark_len = 3;
	/* Right-to-left blocks overflow at their left edge; the marker goes
	 * to the other end of the text. */
	bool rtl = limit <= x;
	bool overflows = rtl ? (x < limit) : (x + box->width > limit);
	int mark_w = 0, avail, ax = 0;
	size_t co = 0;
	bool ok;

	*done = false;
	if (!overflows)
		return true;

	if (end == CSS_TEXT_OVERFLOW_END_STRING && marker != NULL) {
		mark = lwc_string_data(marker);
		mark_len = lwc_string_length(marker);
	}
	if (guit->layout->width(fstyle, mark, mark_len, &mark_w) != NSERROR_OK)
		mark_w = 0;

	/* How much of the text fits beside the marker. */
	avail = rtl ? (x + box->width) - limit - mark_w : limit - x - mark_w;
	if (avail < 0)
		avail = 0;
	if (guit->layout->position(fstyle, box->text, box->length, avail,
			&co, &ax) != NSERROR_OK)
		co = box->length;
	/* A box that begins where the marker sits shows nothing of itself:
	 * the marker stands for it and everything after it. */
	if (!rtl && x >= limit - mark_w)
		co = 0;
	if (rtl && x + box->width <= limit + mark_w)
		co = 0;

	/* Two plots, no copy: the knockout plotter keeps the text POINTER
	 * until it replays, so anything drawn has to outlive this call --
	 * the box's own text and the marker (a static string or an interned
	 * one) both do. The RTL tail is a suffix of the box's text, which is
	 * a pointer into it too. */
	if (rtl) {
		size_t skip = box->length - co;

		ok = text_redraw(mark, mark_len, box->byte_offset, 0, fstyle,
				limit, y, clip, box->height, scale, excluded,
				(struct content *) html, html->sel, ctx);
		if (ok && co > 0)
			ok = text_redraw(box->text + skip, co,
					box->byte_offset + skip, 0, fstyle,
					limit + mark_w, y, clip, box->height,
					scale, excluded, (struct content *) html,
					html->sel, ctx);
	} else {
		ok = true;
		if (co > 0)
			ok = text_redraw(box->text, co, box->byte_offset, 0,
					fstyle, x, y, clip, box->height, scale,
					excluded, (struct content *) html,
					html->sel, ctx);
		if (ok)
			ok = text_redraw(mark, mark_len, box->byte_offset, 0,
					fstyle, x + ax, y, clip, box->height,
					scale, excluded,
					(struct content *) html, html->sel, ctx);
	}
	*done = true;
	return ok;
}

static bool html_redraw_text_emphasis(const html_content *html,
		struct box *box, int x, int y, const struct rect *clip,
		float scale, const plot_font_style_t *fstyle,
		const struct redraw_context *ctx);

/**
 * The BOX_INLINE a text box belongs to, for `background-clip: text`: walk
 * back along the line's siblings, stepping over closed inline runs, to the
 * nearest still-open inline that has the same style as the text.
 */
static struct box *html_redraw_text_clip_owner(struct box *box)
{
	struct box *c;
	unsigned closed = 0;

	for (c = box->prev; c != NULL; c = c->prev) {
		if (c->type == BOX_INLINE_END) {
			closed++;
		} else if (c->type == BOX_INLINE && c->inline_end != NULL) {
			if (closed > 0) {
				closed--;
			} else if (c->style == box->style) {
				return c;
			}
		}
	}
	return NULL;
}

static bool html_redraw_text_box(const html_content *html, struct box *box,
		int x, int y, const struct rect *clip, float scale,
		colour current_background_color,
		const struct redraw_context *ctx)
{
	bool excluded = (box->object != NULL);
	plot_font_style_t fstyle;
	int limit = 0;
	uint8_t overflow_end;
	lwc_string *marker = NULL;

	font_plot_style_from_css(&html->unit_len_ctx, box->style, &fstyle);
	fstyle.background = current_background_color;

	/* `opacity` on an ancestor fades the TEXT as well -- it fades the
	 * element as a group. Only the background, the background image and
	 * replaced objects used to read the group factor, so a rule whose
	 * whole effect is to grey out a label did nothing at all:
	 * photopea.com writes `.contextpanel .disab { opacity: .4 }`, and its
	 * File menu therefore offered Save, Share and Export in the same live
	 * white as New and Open with no document loaded.
	 *
	 * The glyph plotter takes an opaque colour, so the fade is composited
	 * against the background the redraw is carrying down rather than
	 * handed over as alpha. */
	if (html_redraw_group_opacity < 255) {
		fstyle.foreground = nsk_blend_bg(
				nsk_colour_apply_opacity(fstyle.foreground,
						html_redraw_group_opacity),
				current_background_color);
	}

	overflow_end = html_text_overflow_end(box, x, &limit, &marker);
	if (overflow_end != CSS_TEXT_OVERFLOW_END_CLIP && box->text != NULL &&
			box->length > 0 && scale == 1.0 &&
			!nsk_textclip.active) {
		bool done = false;

		if (!html_redraw_text_overflow(html, box, x, y, clip, scale,
				excluded, &fstyle, limit, overflow_end, marker,
				&done, ctx))
			return false;
		if (done)
			return true;
	}

	/* The clipped paint sits under the glyphs: it only shows where the
	 * text itself is transparent. `colour` carries alpha inverted, so
	 * 0xff is the fully transparent one. */
	if (nsk_textclip.active && (fstyle.foreground >> 24) == 0xff)
		return html_redraw_text_clipped(html, box, x, y, clip, scale,
				&fstyle, excluded, ctx);

	/* The same on an INLINE. Its text is a sibling of the BOX_INLINE, not
	 * a child, so the paint set up in html_redraw_box() was restored
	 * before the text came to be drawn, and the inline laid its gradient
	 * as a slab instead. Google's AI Overview "processing" label is
	 * `<span style="color:transparent; background-clip:text;
	 * background-image:linear-gradient(...)">` -- a dark bar with no
	 * words. A text box shares its inline's computed style, so the style
	 * says whether this applies; the inline supplies the gradient. The
	 * paint is measured over this text box, which for a label on one
	 * line is the inline itself. */
	if (!nsk_textclip.active && (fstyle.foreground >> 24) == 0xff &&
			box->style != NULL &&
			css_computed_background_clip(box->style) ==
					CSS_BACKGROUND_CLIP_TEXT) {
		struct box *ow = html_redraw_text_clip_owner(box);
		css_color bgcol;
		bool ok;

		if (ow != NULL && (ow->gradient != NULL ||
				(css_computed_background_color(ow->style,
						&bgcol),
				 !nscss_color_is_transparent(bgcol)))) {
			nsk_textclip.active = true;
			nsk_textclip.grad = ow->gradient;
			nsk_textclip.flat = ow->gradient != NULL ? 0 :
					nscss_color_to_ns(bgcol) & 0x00ffffffu;
			nsk_textclip.bx = x;
			nsk_textclip.by = y;
			nsk_textclip.bw = box->width * scale;
			nsk_textclip.bh = box->height * scale;
			nsk_textclip.scale = scale;
			ok = html_redraw_text_clipped(html, box, x, y, clip,
					scale, &fstyle, excluded, ctx);
			nsk_textclip.active = false;
			return ok;
		}
	}

	if (!text_redraw(box->text,
			 box->length,
			 box->byte_offset,
			 box->space,
			 &fstyle,
			 x, y,
			 clip,
			 box->height,
			 scale,
			 excluded,
			 (struct content *)html,
			 html->sel,
			 ctx))
		return false;

	if (!html_redraw_text_emphasis(html, box, x, y, clip, scale, &fstyle,
			ctx))
		return false;

	return true;
}

/**
 * Draw the text-emphasis marks over (or under) a text box's characters
 * (CSS Text Decoration 3 section 3.1).
 *
 * One mark per character that is not white space, drawn in the box's own
 * font at half its size (3.1.4), centred on the character's advance and
 * coloured by text-emphasis-color (currentcolor by default). The marks are
 * the Unicode characters the spec names for each shape and fill; a
 * <string> is drawn as given.
 *
 * Layout has already made the box half an em taller for the marks
 * (lh__emphasis_mark_height()); `over` puts them in the room above the
 * ascenders, `under` below the descenders.
 */
static bool html_redraw_text_emphasis(const html_content *html,
		struct box *box, int x, int y, const struct rect *clip,
		float scale, const plot_font_style_t *fstyle,
		const struct redraw_context *ctx)
{
	/* filled then open, indexed by css_text_emphasis_shape_e */
	static const char *const marks[2][6] = {
		{ "\xe2\x80\xa2", "\xe2\x80\xa2", "\xe2\x97\x8f",
		  "\xe2\x97\x89", "\xe2\x96\xb2", "\xef\xb9\x85" },
		{ "\xe2\x97\xa6", "\xe2\x97\xa6", "\xe2\x97\x8b",
		  "\xe2\x97\x8e", "\xe2\x96\xb3", "\xef\xb9\x86" } };
	plot_font_style_t mstyle = *fstyle;
	const char *mark;
	size_t mark_len;
	uint8_t fill = 0, shape = 0, type, pos;
	lwc_string *str = NULL;
	css_color col;
	int mark_w = 0, em, baseline, mark_y;
	size_t i;

	if (box->text == NULL || box->length == 0 || box->style == NULL ||
			guit == NULL || guit->layout == NULL ||
			guit->layout->width == NULL)
		return true;

	type = css_computed_text_emphasis_style(box->style, &fill, &shape,
			&str);
	if (type == CSS_TEXT_EMPHASIS_STYLE_STRING) {
		if (str == NULL || lwc_string_length(str) == 0)
			return true;
		mark = lwc_string_data(str);
		mark_len = lwc_string_length(str);
	} else if (type == CSS_TEXT_EMPHASIS_STYLE_KEYWORD) {
		mark = marks[fill == CSS_TEXT_EMPHASIS_OPEN ? 1 : 0]
				[shape < 6 ? shape : 0];
		mark_len = strlen(mark);
	} else {
		return true;
	}

	if (css_computed_text_emphasis_color(box->style, &col) ==
			CSS_TEXT_EMPHASIS_COLOR_COLOR)
		mstyle.foreground = nscss_color_to_ns(col);
	mstyle.size = fstyle->size / 2;
	mstyle.unscaled_size = 0;
	if (mstyle.size < plot_style_int_to_fixed(4))
		return true;		/* nothing legible to draw */

	if (guit->layout->width(&mstyle, mark, mark_len, &mark_w) !=
			NSERROR_OK)
		return true;

	em = FIXTOINT(css_unit_len2device_px(box->style, &html->unit_len_ctx,
			INTTOFIX(1), CSS_UNIT_EM));
	baseline = font_baseline(fstyle, box->height);
	pos = css_computed_text_emphasis_position(box->style);
	/* the mark's own baseline: above the ascenders, or below the
	 * descenders, of the text it annotates */
	if (pos & CSS_TEXT_EMPHASIS_POSITION_UNDER)
		mark_y = baseline + em / 2 + em / 4;
	else
		mark_y = baseline - em;

	mstyle.size = (plot_style_fixed) (mstyle.size * scale);

	for (i = 0; i < box->length; ) {
		uint32_t ch = (unsigned char) box->text[i];
		size_t clen = 1;
		int wa = 0, wb = 0, cx;

		if (ch >= 0xc0) {
			if ((ch & 0xe0) == 0xc0)
				clen = 2;
			else if ((ch & 0xf0) == 0xe0)
				clen = 3;
			else if ((ch & 0xf8) == 0xf0)
				clen = 4;
			if (i + clen > box->length)
				clen = box->length - i;
		}

		/* marks go on the characters, not on the spaces between */
		if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' ||
				(clen == 2 && ch == 0xc2 &&
				 (unsigned char) box->text[i + 1] == 0xa0)) {
			i += clen;
			continue;
		}

		if (i > 0 && guit->layout->width(fstyle, box->text, i, &wa) !=
				NSERROR_OK)
			return true;
		if (guit->layout->width(fstyle, box->text, i + clen, &wb) !=
				NSERROR_OK)
			return true;

		cx = x + (int) (((wa + wb) / 2 - mark_w / 2) * scale);
		if (ctx->plot->text(ctx, &mstyle, cx,
				y + (int) (mark_y * scale), mark, mark_len) !=
				NSERROR_OK)
			return false;

		i += clen;
	}

	return true;
}

bool html_redraw_box(const html_content *html, struct box *box,
		int x_parent, int y_parent,
		const struct rect *clip, float scale,
		colour current_background_color,
		const struct redraw_context *ctx);

/**
 * Draw the various children of a box.
 *
 * \param  html	     html content
 * \param  box	     box to draw children of
 * \param  x_parent  coordinate of parent box
 * \param  y_parent  coordinate of parent box
 * \param  clip      clip rectangle
 * \param  scale     scale for redraw
 * \param  current_background_color  background colour under this box
 * \param  ctx	     current redraw context
 * \return true if successful, false otherwise
 */

/* The grid-as-table proxy (box_normalise.c) wraps each bare grid item in an
 * anonymous row + cell, so a positioned grid item is no longer a direct child
 * of its container and would be invisible to the stacking passes below --
 * e.g. a card's absolutely positioned caption (z-index:1) and gradient scrim
 * would paint in tree order instead of z order. Pierce chains of anonymous
 * (no DOM node) single-child table wrappers to the box that carries the
 * author's style. */
static const struct box *html_box_stack_target(const struct box *c)
{
	while (c != NULL && c->node == NULL &&
	       (c->type == BOX_TABLE_ROW_GROUP ||
		c->type == BOX_TABLE_ROW ||
		c->type == BOX_TABLE_CELL) &&
	       c->children != NULL && c->children == c->last)
		c = c->children;
	return c;
}

/* True for a box that takes part in its containing block's z-ordered stacking
 * passes rather than painting in plain tree order:
 *
 *  - out-of-flow positioned boxes (absolute/fixed), which must paint AFTER
 *    their in-flow siblings regardless of document order;
 *  - in-flow relative/sticky boxes carrying an explicit NON-ZERO z-index.
 *    These keep their in-flow geometry but must paint above z-index:0
 *    positioned siblings, e.g. apple.com's hero, where
 *    `.tile-copy-wrapper{position:relative;z-index:2}` holds the headline and
 *    the following `.tile-image-wrapper{position:absolute}` stretches a
 *    full-height photo over the whole tile -- painting the copy in tree order
 *    let the photo's blank upper half bury the headline, subhead and button.
 *    A NEGATIVE one is the same rule read the other way (CSS 2.1 Appendix E
 *    step 3): it paints before all the in-flow content of its stacking
 *    context, so an ancestor's background covers it. That is what makes
 *    `img{position:relative;z-index:-1}` inside a span whose `box-shadow:
 *    inset 0 0 0 100px white` is meant to hide it actually hidden.
 */
static bool html_box_is_stacked(const struct box *c)
{
	uint8_t pos;
	int32_t z;
	const struct box *parent = c->parent;

	/* A text run is not an element. It carries its parent inline's
	 * computed style only so the glyphs are drawn with it -- `position`
	 * was never applied to the run itself, and CSS has nothing for it to
	 * apply to. Reading position off that borrowed style made every run
	 * inside an absolutely positioned box hoist out of its own parent, as
	 * if it were a positioned box in its own right. A hoisted box paints
	 * from its COLLECTOR's clip, and the collector here is the parent
	 * itself, whose pass starts with no accumulated clip at all -- so the
	 * run escaped every overflow clip above it while its own box, painted
	 * normally, was clipped correctly.
	 *
	 * tests/sbclip.html is the shape, and css3test.com's sidebar was the
	 * report (2026-09-09): each row's score emoticon is
	 * `li::after { position: absolute }` inside a scrolling list. Scroll
	 * the list and the emoticons of the rows that had gone past its
	 * bottom edge went on being painted, in a column down the page below
	 * it -- the boxes clipped away, the ':D' left behind. The trace says
	 * it in one line: the INLINE_BLOCK came out `clipped=1` with the
	 * list's rect on it, the TEXT inside it `clipped=0`.
	 *
	 * BOX_INLINE_END and BOX_BR borrow a style the same way and are just
	 * as much not elements. */
	if (c->type == BOX_TEXT || c->type == BOX_INLINE_END ||
			c->type == BOX_BR) {
		const struct box *p = c->parent;

		while (p != NULL && p->type == BOX_INLINE_CONTAINER)
			p = p->parent;

		/* The box above the run is itself lifted: it paints its own
		 * subtree, the run included, under its own clip -- so lifting
		 * the run a second time is both redundant and wrong.
		 *
		 * An inline ELEMENT's run is the other case, and the reason
		 * this is not simply "never lift a run": an inline owns no box
		 * the stacking passes can lift (its run is a SIBLING of its
		 * BOX_INLINE, not a child), so there the run is how the
		 * element's z-index gets honoured at all, and the box found
		 * here is the plain block around it, which is not lifted.
		 * tests/stackfix.html case 5 is exactly that -- refusing every
		 * run took "TV & FILM" off the page. */
		if (p != NULL && p->style != NULL && html_box_is_stacked(p))
			return false;
	}

	c = html_box_stack_target(c);
	if (c == NULL || c->style == NULL)
		return false;
	pos = css_computed_position(c->style);
	if (pos == CSS_POSITION_ABSOLUTE || pos == CSS_POSITION_FIXED)
		return true;
	if (css_computed_z_index(c->style, &z) != CSS_Z_INDEX_SET || z == 0)
		return false;
	if (pos == CSS_POSITION_RELATIVE || pos == CSS_POSITION_STICKY)
		return true;
	/* A FLEX ITEM honours z-index even while position:static (css-flexbox
	 * 1 s4.3: "z-index values other than auto create a stacking context").
	 * apple.com's hero Shop button lives in a static
	 * `.tile-ctas{display:grid;z-index:3}` flex item. */
	return parent != NULL && (parent->type == BOX_FLEX ||
				  parent->type == BOX_INLINE_FLEX ||
				  parent->type == BOX_GRID ||
				  parent->type == BOX_INLINE_GRID);
}

/* The highest z-index carried by a positioned descendant of B that CSS would
 * have let compete outside B -- i.e. one reachable without crossing a box that
 * really is a stacking context. 0 if there is none.
 *
 * `budget` bounds the walk: this runs per collected box per paint, and the
 * answer only ever comes from the handful of boxes an overlay wrapper holds.
 */
static bool html_box_has_own_content(const struct box *c)
{
	css_color bgcol;

	if (c->object != NULL || c->gadget != NULL || c->iframe != NULL)
		return true;
	if (c->text != NULL && c->length > 0)
		return true;
	if (c->background != NULL || c->gradient != NULL)
		return true;
	if (c->style == NULL)
		return false;

	css_computed_background_color(c->style, &bgcol);

	/* CSS alpha, and only that. nscss_color_to_ns() stores (1 - A) in the
	 * top byte, so an OPAQUE colour has 0 there: the second half of this
	 * test used to read `(nscss_color_to_ns(bgcol) >> 24) != 0` and so
	 * answered "no content" for exactly the backgrounds that paint --
	 * true only for a PARTLY transparent one. youtube.com's <ytd-app> is
	 * the whole page's opaque white canvas and came out contentless,
	 * which let html_box_zindex() treat it as a portal and hoist it over
	 * the fixed masthead. */
	return nscss_color_is_transparent(bgcol) == false;
}

/* ==================== stacking predicate cache ====================
 *
 * The predicates below -- html_box_trapped_zindex()'s usable level, the
 * html_box_stacks_in_place() verdict with its html_box_prior_oof() scan, the
 * subtree-hoists and subtree-has-fixed tests -- read only styles and tree
 * structure, yet were recomputed for the same boxes on every paint pass,
 * every hit test, and (the subtree ones) once per SIBLING scanning them.
 * Anything that can change their answers goes through a reformat, so
 * layout_document() bumps this generation and each verdict is computed at
 * most once in between.
 *
 * Boxes are created with nsk_stack_gen = 0 and the counter starts at 1 and
 * only grows, so a fresh box tree always misses. */
uint32_t nsk_stack_cache_gen = 1;

#define NSK_SF_INPLACE_VALID	0x0001
#define NSK_SF_INPLACE		0x0002
#define NSK_SF_TRAPPED_VALID	0x0004
#define NSK_SF_SUBHOISTS_VALID	0x0008
#define NSK_SF_SUBHOISTS	0x0010
#define NSK_SF_SUBFIXED_VALID	0x0020
#define NSK_SF_SUBFIXED		0x0040

/* The box's cached-verdict flags, cleared on first sight each generation.
 * The predicates take const boxes; the cache is the one mutable thing about
 * them, which is what the cast is for. */
static unsigned short *nsk_stack_cache(const struct box *cb)
{
	struct box *b = (struct box *) cb;

	if (b->nsk_stack_gen != nsk_stack_cache_gen) {
		b->nsk_stack_gen = nsk_stack_cache_gen;
		b->nsk_stack_flags = 0;
	}
	return &b->nsk_stack_flags;
}

/* `isolation: isolate` -- a stacking context whatever its z-index says. */
static bool html_box_isolated(const struct box *b)
{
	return b != NULL && b->style != NULL &&
			css_computed_isolation(b->style) == CSS_ISOLATION_ISOLATE;
}

static int html_box_trapped_zindex(const struct box *b, int *budget,
		bool *loose)
{
	const struct box *c;
	int best = 0;

	for (c = b->children; c != NULL && *budget > 0; c = c->next) {
		const struct box *t = html_box_stack_target(c);
		bool own_context = false;
		int32_t z;

		(*budget)--;

		if (t != NULL && t->style != NULL) {
			uint8_t pos = css_computed_position(t->style);
			bool positioned = (pos != CSS_POSITION_STATIC);

			if (positioned && css_computed_z_index(t->style, &z) ==
					CSS_Z_INDEX_SET) {
				if ((int) z > best)
					best = (int) z;
				own_context = true;
			} else if (html_box_opacity(t->style) < 255 ||
				   html_box_isolated(t) ||
				   (positioned &&
				    (box_used_overflow_x(t) !=
						CSS_OVERFLOW_VISIBLE ||
				     box_used_overflow_y(t) !=
						CSS_OVERFLOW_VISIBLE))) {
				/* A stacking context of its own with nothing to
				 * contribute: what is inside belongs to it. */
				own_context = true;

				/* ...but a positioned CLIPPER paints at level 0
				 * right here, and lifting the wrapper drags it up.
				 * web.telegram.org's chat: `.Transition{relative;
				 * overflow:hidden}` holds the scrolling MessageList
				 * and the `z-index:11` composer footer, borrowed 11,
				 * and, later in tree order than the `z-index:11`
				 * MiddleHeader, painted the whole message feed over
				 * the chat header. */
				if (positioned && html_box_opacity(t->style) == 255 &&
						!html_box_isolated(t) &&
						t->width > 0 && t->height > 0)
					*loose = true;
			}
		}

		if (!own_context) {
			int sub;

			/* Content the z-indexed descendant does NOT hold: it
			 * belongs where the wrapper is, so lifting the whole
			 * unit would take it along. */
			if (html_box_has_own_content(c))
				*loose = true;

			sub = html_box_trapped_zindex(c, budget, loose);

			if (sub > best)
				best = sub;
		}
	}

	return best;
}

/* html_box_trapped_zindex()'s USABLE answer: the level itself when it is
 * positive and nothing loose rides along, else 0. Cached per generation --
 * html_box_stacks_in_place() needs it to decide the lift, the collector
 * needs it again for the entry's key, and html_box_zindex()'s portal
 * heuristic asks for the same boxes on every collection; each used to walk
 * the subtree afresh. */
static int html_box_trapped_level(const struct box *b)
{
	unsigned short *f = nsk_stack_cache(b);

	if ((*f & NSK_SF_TRAPPED_VALID) == 0) {
		int budget = 256;
		bool loose = false;
		/* An isolated box is a real stacking context: what is z-indexed
		 * inside it stays inside and never sets the box's own level.
		 * reddit's feed video wrapper (`relative overflow-hidden
		 * isolate` around a `z-[3]` layer) borrowed that 3 and covered
		 * the post's `z-index:1` overflow menu. */
		int trapped = html_box_isolated(b) ? 0 :
				html_box_trapped_zindex(b, &budget, &loose);

		((struct box *) b)->nsk_trapped =
				(trapped > 0 && loose == false) ? trapped : 0;
		*f |= NSK_SF_TRAPPED_VALID;
	}
	return b->nsk_trapped;
}

/* Computed z-index (auto/inherit treated as 0) for stacking order. */
static int html_box_zindex(const struct box *c)
{
	int32_t z = 0;
	bool z_is_auto;
	c = html_box_stack_target(c);
	if (c == NULL || c->style == NULL)
		return 0;
	/* An explicit z-index decides, EXCEPT `z-index: 0`, which orders a box
	 * exactly where `auto` does (CSS 2.1 Appendix E paints both in step 8,
	 * in tree order) and so meets the same heuristic below. compressor.io's
	 * "Get Web Compressor Pro" banner is the case: a 1250x761 empty
	 * `position:absolute; z-index:0` span carrying the grey triangle
	 * artwork, followed in tree order by the `position:relative` "Subscribe
	 * to Pro" link. A browser paints the link over the artwork because it
	 * comes later; here the artwork was hoisted to step 8 and the link
	 * stayed in the in-flow pass, so the artwork covered it -- invisibly,
	 * its own SVG being transparent there, but the hit test follows the
	 * paint order exactly, so the click landed on the artwork and the
	 * button was dead. */
	z_is_auto = (css_computed_z_index(c->style, &z) != CSS_Z_INDEX_SET);
	if (!z_is_auto && z != 0)
		return (int)z;

	/* `z-index: auto` on an out-of-flow box does NOT create a stacking
	 * context (CSS 2.1 Appendix E): a positioned descendant carrying its
	 * own z-index competes in the nearest ancestor that does. This engine
	 * paints an out-of-flow box as a UNIT, so such a descendant is trapped
	 * and ordered by the wrapper's 0 instead of by its own value.
	 *
	 * The portal idiom is where that shows. ant-design renders
	 * `.ant-popover{position:absolute; z-index:1030}` into a bare
	 * `<div style="position:absolute">` appended to the body, and on
	 * compressor.io the "What compression do I choose?" popover came out
	 * UNDERNEATH the upload panel and the file list -- both
	 * `position:relative; z-index:5`, so both beat the wrapper's 0.
	 *
	 * Give the wrapper the highest z-index its trapped descendants would
	 * have reached, so the unit paints where its contents were meant to.
	 * That is exact whenever the wrapper is a pure portal holding the one
	 * overlay, which is the whole point of the idiom; a wrapper mixing a
	 * high-z and a low-z child is the case it approximates. */
	if (z_is_auto && c->children != NULL) {
		uint8_t pos = css_computed_position(c->style);

		if (pos == CSS_POSITION_ABSOLUTE || pos == CSS_POSITION_FIXED) {
			int trapped = html_box_trapped_level(c);

			/* ...only when the z-indexed descendant is ALL the
			 * wrapper holds. A wrapper that also carries content
			 * of its own is not a portal, and lifting the unit
			 * drags that content up with it -- past boxes CSS
			 * leaves in front of it.
			 *
			 * discord.com's "always have something to do
			 * together" character is one `position:absolute;
			 * z-index:auto` box holding the woman's two halves:
			 * her torso is `position:relative; z-index:4` and her
			 * legs are z-index:auto, so the section's
			 * `z-index:2` purple panel belongs BETWEEN them --
			 * torso in front of the panel, legs behind it. The
			 * whole unit hoisted to 4 and her legs were painted
			 * down the front of the panel.
			 *
			 * html_box_trapped_level() asks that of the
			 * DESCENDANTS only -- it never looks at the wrapper
			 * itself, so a wrapper that paints is still a portal
			 * to it. youtube.com's <ytd-app> is exactly that:
			 * `position:absolute; inset:0; background:#fff`, the
			 * page's whole white canvas, holding one fixed
			 * `.ytSnackbarContainerHost{z-index:2202}`. Every
			 * visible thing under it sits behind a stacking
			 * context of its own, so nothing came out loose and
			 * the canvas hoisted to 2202 -- over the fixed
			 * masthead (2020) and the mini-guide rail (2028),
			 * which are collected at the ROOT and so paint
			 * before it. The header and the left menu were laid
			 * out, painted, and then buried under ytd-app's
			 * white background. */
			if (trapped > 0 && html_box_has_own_content(c) == false)
				return trapped;
		}
	}

	/* z-index auto or 0. An out-of-flow box with NO content of its own -- no
	 * child boxes and no replaced object, i.e. an empty div carrying only a
	 * CSS background/border and stretched over its container -- is a
	 * decorative BACKGROUND LAYER (e.g. BBC's message-banner
	 * `.StyledBackground{position:absolute;inset:0;background-size:cover}`
	 * that sits behind the card's text). netsurf paints per-box and cannot
	 * hoist the card's nested, relatively-positioned text up into THIS box's
	 * stacking level to paint it on top in tree order (CSS 2.1 E step 6), so
	 * the layer would otherwise cover the text. Sink it behind the in-flow
	 * content. A positioned box that actually has content (dropdowns,
	 * captions, an absolute <img>) is untouched and still paints on top. */
	if (c->children == NULL && c->object == NULL) {
		uint8_t pos = css_computed_position(c->style);
		css_color bgcol;

		/* ...unless the layer is TRANSLUCENT, in which case sinking it
		 * makes it pointless: a scrim exists to shade the content it
		 * covers, and behind that content it contributes nothing at
		 * all. notebookcheck.com's carousel captions sit on
		 * `.introa_grid_item_bg{position:absolute;inset:0;background:
		 * linear-gradient(rgba(0,0,0,0),rgba(0,0,0,0.8))}` -- an empty
		 * div by exactly the BBC test above -- and sinking it put the
		 * whole gradient under the card photo, leaving white captions
		 * on a bright image. The BBC layer this heuristic was written
		 * for is opaque, so it still sinks. */
		if (nsk_gradient_is_translucent(c->gradient))
			return 0;
		css_computed_background_color(c->style, &bgcol);
		if (nscss_color_is_transparent(bgcol) == false &&
				(nscss_color_to_ns(bgcol) >> 24) != 0)
			return 0;

		/* ...and only when the layer really is a BACKDROP, i.e. it
		 * covers (near enough) the whole of its containing block. An
		 * empty opaque absolute box that covers a corner or an edge is
		 * decoration meant to sit ON TOP of the content, which is
		 * where tree order already puts it.
		 *
		 * theguardian.com underlines the current footer pillar with
		 * `a::after{position:absolute;bottom:0;left:0;right:0;
		 * height:5px;background:<pillar colour>}` -- empty, opaque and
		 * absolute, so every test above accepted it -- and sinking the
		 * 5px bar put it behind the link's own opaque navy background.
		 * No pillar was ever underlined. */
		if (pos == CSS_POSITION_ABSOLUTE || pos == CSS_POSITION_FIXED) {
			const struct box *cb = c->parent;
			int bw = c->padding[LEFT] + c->width +
					c->padding[RIGHT];
			int bh = c->padding[TOP] + c->height +
					c->padding[BOTTOM];
			int cbw, cbh;

			/* The containing block is the nearest positioned
			 * ancestor (or the root), which is what the box's
			 * offsets were resolved against. */
			while (cb != NULL && cb->parent != NULL &&
					(cb->style == NULL ||
					 css_computed_position(cb->style) ==
							CSS_POSITION_STATIC))
				cb = cb->parent;

			if (cb == NULL)
				return 0;

			cbw = cb->padding[LEFT] + cb->width + cb->padding[RIGHT];
			cbh = cb->padding[TOP] + cb->height + cb->padding[BOTTOM];

			if (cbw <= 0 || cbh <= 0 ||
					bw * 10 < cbw * 9 ||
					bh * 10 < cbh * 9)
				return 0;

			return -1;
		}
	}
	return 0;
}

/* Did this box BORROW its stacking level from a descendant, and does it paint
 * nothing of its own?
 *
 * html_box_zindex() lifts a `z-index: auto` portal wrapper to the level its
 * trapped descendant asked for, because this engine paints an out-of-flow box
 * as one unit and cannot let the descendant hoist out of it alone. That is a
 * painting compromise, and the hit test follows the paint order exactly -- so
 * the wrapper, which in the portal idiom paints nothing at all, also takes
 * every pointer event at the borrowed level, and everything CSS leaves
 * between the wrapper's real level and that one goes dead.
 *
 * coffee-stream is the case in hand. Three coffee beans live in
 * `#grain-wrapper{position:absolute;top:0;width:1080px;height:100%}` -- no
 * background, no border -- and carry z-index 3, 11 and 11. The wrapper
 * borrowed 11, which is over the `z-index:10` header, so a transparent
 * full-page box sat across the whole document: no element under it ever
 * became the hovered node, the menu never saw a mouseover, and its slider
 * never moved.
 *
 * A box that borrowed its level and paints nothing is therefore pointer-
 * transparent. Its descendants are still hit at the borrowed level -- they
 * are what the borrow exists for -- and the wrapper itself is simply not an
 * answer, exactly as it would not be at its own level of 0.
 */
static bool html_box_hit_phantom(const struct box *b)
{
	const struct box *t = html_box_stack_target(b);
	int32_t own = 0;

	if (t == NULL || t->style == NULL) {
		return false;
	}
	if (css_computed_z_index(t->style, &own) == CSS_Z_INDEX_SET &&
	    own != 0) {
		return false;	/* its own level; nothing was borrowed */
	}
	if (html_box_zindex(b) <= 0) {
		return false;	/* not lifted (or deliberately sunk) */
	}
	if (html_box_has_own_content(t)) {
		return false;
	}

	return t->border[LEFT].width == 0 && t->border[TOP].width == 0 &&
		t->border[RIGHT].width == 0 && t->border[BOTTOM].width == 0;
}

/* Maximum out-of-flow positioned children handled with proper z-index
 * ordering per containing box; excess falls back to tree order (very rare). */
#define HTML_REDRAW_MAX_STACKED 128

/* True if BOX is a stacking root: the point the out-of-flow descendants below
 * it hoist to, and where descent from an ancestor's collection stops.
 *
 * The root box and out-of-flow boxes (absolute/fixed) always qualify -- an
 * absolute box is collected as a UNIT by its own containing block, so it has
 * to take charge of the positioned descendants inside it.
 *
 * An in-flow relative/sticky box only qualifies when it carries an explicit
 * z-index. `position:relative; z-index:auto` is a containing block but NOT a
 * stacking context (CSS 2.1 Appendix E), so collection must see straight
 * through it: apple.com's hero nests the headline in
 * `.tile-copy-wrapper{position:relative;z-index:2}` inside a plain
 * `.tile-content{position:relative}`, itself inside
 * `.tile-wrapper{position:relative}` which also holds the absolute
 * full-height hero photo. Treating .tile-content as a stacking root trapped
 * the z-index:2 copy in its own little context, painted in tree order before
 * the photo -- so the photo's blank upper half buried the headline, subhead
 * and Shop button. */
static bool html_box_is_stack_root(const struct box *b)
{
	uint8_t pos;
	int32_t z;
	const struct box *parent = b->parent;
	if (b->parent == NULL)
		return true;
	/* A float that is ITSELF a stacked box paints its whole subtree
	 * from the float pass and is never collected as an entry, so it has
	 * to run the stacking passes itself or a positioned descendant with
	 * a z-index is skipped by everyone: osnews.com's masthead is
	 * `header{float:left;position:relative;z-index:99}` and the whole
	 * banner vanished, leaving a body-coloured gap.
	 *
	 * A PLAIN float is not. CSS 2.1 Appendix E makes a float a paint
	 * step (5), not a stacking context: a positioned descendant inside
	 * one competes in the nearest ancestor stacking context, against
	 * that context's other positioned boxes. Making every float a root
	 * trapped those descendants inside it, and the whole float then
	 * painted in step 5 -- under everything in step 8. imgur.com's post
	 * grid is the case: each `.Grid-column` is a float holding a
	 * `position:relative; z-index:1` tile, and the tag cover
	 * (`position:absolute`, z-index auto, 451px tall) painted straight
	 * over the top of the first row of thumbnails. The collector walks
	 * through a plain float now (html_collect_stacked()), so nothing
	 * inside it needs a root here. */
	if (b->type == BOX_FLOAT_LEFT || b->type == BOX_FLOAT_RIGHT) {
		if (html_box_is_stacked(b))
			return true;
		/* otherwise the ordinary tests below decide, exactly as they
		 * would for the same box unfloated */
	}
	b = html_box_stack_target(b);
	if (b == NULL || b->style == NULL)
		return false;
	pos = css_computed_position(b->style);
	if (pos == CSS_POSITION_ABSOLUTE || pos == CSS_POSITION_FIXED)
		return true;
	if (pos != CSS_POSITION_RELATIVE && pos != CSS_POSITION_STICKY) {
		/* A static FLEX ITEM with an explicit z-index does create a
		 * stacking context (css-flexbox 1 s4.3), so it has to collect
		 * the boxes that hoist inside it. html_box_is_stacked() takes
		 * those out of the tree-order pass, and with no root of their
		 * own nothing ever painted them: bbc.com's
		 * `.lkxsBq *{z-index:4000}` puts z-index:4000 on every box in
		 * the masthead, whose flex-item chain is all position:static,
		 * and the BBC logo vanished. Every box html_box_is_stacked()
		 * accepts must be a stack root, or it is painted by nobody. */
		return css_computed_z_index(b->style, &z) == CSS_Z_INDEX_SET &&
			z != 0 && parent != NULL &&
			(parent->type == BOX_FLEX ||
			 parent->type == BOX_INLINE_FLEX ||
			 parent->type == BOX_GRID ||
			 parent->type == BOX_INLINE_GRID);
	}
	if (css_computed_z_index(b->style, &z) == CSS_Z_INDEX_SET)
		return true;
	/* `opacity` below 1 creates a stacking context (CSS Color 3 s3.2), and
	 * this box is also the containing block of its absolute descendants --
	 * so they belong here and nowhere else. Letting them hoist to a further
	 * ancestor painted them from a context that never saw the opacity at
	 * all, which for `opacity: 0` means a hidden panel drawn in full.
	 *
	 * vimeo.com's mobile bottom bar holds its closed menu that way: an
	 * `opacity:0` wrapper around an `absolute inset-0` <nav>. The nav
	 * hoisted out and painted its dark panel and close button across the
	 * page above the bar. html_redraw_box() already refuses to paint an
	 * opacity:0 subtree; the box just has to still own the subtree. */
	if (html_box_opacity(b->style) < 255)
		return true;
	/* A positioned box with non-visible overflow is the containing block of
	 * its absolute descendants AND clips them. Hoisting them out to a
	 * further ancestor would paint them from a context that never applied
	 * this clip, letting a full-bleed layer escape its section -- an
	 * apple.com `theme-dark` tile's black backdrop spilled over the page
	 * footer that way. Keep them here. */
	return box_used_overflow_x(b) != CSS_OVERFLOW_VISIBLE ||
	       box_used_overflow_y(b) != CSS_OVERFLOW_VISIBLE;
}

/* True for an IN-FLOW positioned box that html_box_is_stack_root() accepted
 * only because it clips -- relative/sticky, `z-index: auto`, non-visible
 * overflow.
 *
 * Overflow does not create a stacking context in CSS; the box is a stack root
 * here purely so its absolute descendants stay inside its clip. But it is
 * still a POSITIONED box, so CSS 2.1 Appendix E paints it (and its whole
 * subtree, atomically) in step 8 with the other z-index:auto positioned boxes,
 * in tree order -- not down in step 4 with the in-flow content.
 *
 * paypal.com's hero is exactly the case the two orders disagree on. The phone
 * mock-up holds an opaque white panel (`position:absolute`) followed by the
 * photograph's container (`position:relative; overflow:clip`). In tree order
 * the photograph is second, so it paints ON TOP. Painting it in step 4 put it
 * under the panel instead, and the card came out blank white.
 */
static bool html_box_prior_oof(const struct box *b);

/* True when the boxes written INSIDE b are floats of an ancestor's float
 * list, so lifting b to step 8 would leave them behind in step 5.
 *
 * A float is painted -- and hit-tested -- from the pass of its
 * float_container, the nearest block formatting context, which for a plain
 * `position:relative` wrapper is some ancestor and not the wrapper itself.
 * Everything else about a lifted unit is atomic: the collection walk takes
 * the box and its subtree out of the in-flow pass and replays them in step 8.
 * Its floats cannot come along, and they end up painted BELOW the very box
 * they are written inside.
 *
 * Nothing shows, because such a wrapper is normally transparent -- but the
 * hit test runs the same passes backwards, and there the wrapper is a solid
 * rectangle tried BEFORE the floats it swallowed. Whatever is in them stops
 * answering the pointer.
 *
 * hackaday.com is the whole page: `#content.site-content{position:relative}`
 * holds `#primary` (float:left, the article river) and `#secondary`
 * (float:right, the "IF YOU MISSED IT" sidebar), and BODY carries the float
 * list because `overflow-x:hidden` makes IT the formatting context. An
 * absolutely positioned box earlier in the header put html_box_prior_oof()
 * over the line, #content was lifted, and every click in the sidebar landed
 * on #content itself: the sidebar's links, its search box and its social
 * buttons were all dead. The article river survived only because each of its
 * widgets is separately `position:relative` and so reaches step 8 on its own.
 *
 * So refuse the lift here. The box stays in the in-flow pass, where this
 * engine leaves every other `z-index:auto` positioned box anyway, and it
 * paints and answers in tree order together with its floats.
 */
static bool html_box_holds_foreign_float(const struct box *b)
{
	const struct box *cont, *f;

	/* Its own formatting context: the floats written inside it are on its
	 * own list and travel with it. */
	if (b->float_children != NULL)
		return false;

	for (cont = b->parent; cont != NULL && cont->float_children == NULL;
			cont = cont->parent)
		;
	if (cont == NULL)
		return false;

	for (f = cont->float_children; f != NULL; f = f->next_float) {
		const struct box *p;

		for (p = f->parent; p != NULL && p != cont; p = p->parent)
			if (p == b)
				return true;
	}

	return false;
}

static bool html_box_stacks_in_place_compute(const struct box *b)
{
	uint8_t pos;
	int32_t z;

	if (b == NULL || b->style == NULL || b->parent == NULL)
		return false;
	if (b->type == BOX_FLOAT_LEFT || b->type == BOX_FLOAT_RIGHT)
		return false;
	/* absolute/fixed are out of flow and reach step 8 as hoisted boxes */
	pos = css_computed_position(b->style);
	if (pos != CSS_POSITION_RELATIVE && pos != CSS_POSITION_STICKY)
		return false;
	/* `z-index: 0` is NOT "already handled": CSS 2.1 Appendix E puts a
	 * positioned box with z-index 0 in step 8 alongside the `auto` ones,
	 * ordered by tree position -- but html_box_is_stacked() takes only a
	 * NON-ZERO z-index from an in-flow positioned box, so a zero one
	 * reached neither pass and stayed down in step 4. Any out-of-flow
	 * sibling before it then painted over it, however far up tree order
	 * put it. imgur.com's tag cover is the case: `.TagsCover-bg`
	 * (absolute) is the first child and `.Cover-metadata`
	 * (`position:relative; z-index:0`) holds the tag's title, so the
	 * cover photo painted straight over the name. Its `z-index: auto`
	 * sibling `.CoverChangeGallery` was lifted and came out on top,
	 * which is what the two look like side by side.
	 *
	 * A non-zero one is a level of its own and belongs to the z-ordered
	 * pass, which already has it. */
	if (css_computed_z_index(b->style, &z) == CSS_Z_INDEX_SET && z != 0)
		return false;
	if (html_box_opacity(b->style) < 255)
		return false;	/* likewise, and its own rules apply */

	/* Overflow used to be required here -- the box had to be a stack root
	 * already, so that lifting it changed only WHERE it painted and not
	 * WHETHER anyone painted it. It is not required, and demanding it lost
	 * airbnb.com's header controls.
	 *
	 * That header is
	 *
	 *   <header>                                   flex, static
	 *     <div class=l12pedmr>                     the logo
	 *     <form class=f1hztvqy>                    absolute, z-index:0
	 *       <div class=i1hf2lh8>                   the grey gradient, 997x80
	 *     <div class=nnv65up><nav class=cg7l307>   position:relative
	 *
	 * -- and the nav holds the language globe and the hamburger. The form
	 * carries a z-index, so it reaches step 8; the nav is `z-index: auto`
	 * with visible overflow, so it stayed down in step 4 and the form's
	 * opaque gradient painted straight over both buttons. CSS 2.1
	 * Appendix E puts the two in the SAME step, ordered by tree position,
	 * and the nav comes second.
	 *
	 * Dropping the requirement also makes the lift uniform across a run of
	 * positioned `z-index: auto` siblings, which is what the paragraph
	 * below was afraid of losing: with the overflow test, the one sibling
	 * that happened to clip was lifted alone and painted over the rest.
	 * Now either all of them qualify -- and step 8 keeps them in tree
	 * order, which is the order CSS asks for -- or none does. */

	/* ...and only when step 8 is where the box is actually needed.
	 *
	 * Lifting it there is not free: this engine leaves every OTHER
	 * `z-index: auto` positioned box -- every plain `position: relative`
	 * one -- down in the in-flow pass, so a box that joins step 8 paints
	 * over all of them no matter where tree order puts it. edition.cnn.com
	 * is where that bites. A "CNN Shorts" card is
	 *
	 *   .image__container   position:relative; overflow:hidden   <- the photo
	 *   .card__label-container  position:relative               <- "0:40"
	 *   .container__text        position:relative; bottom:90px  <- the caption
	 *
	 * -- three positioned z-index:auto siblings that CSS paints in tree
	 * order, the caption last and white, over a scrim. Only the photo
	 * clips, so only the photo reached step 8, and it painted over the
	 * badge and the caption: the bottom half of every Shorts card was a
	 * bare photograph.
	 *
	 * Two things genuinely need the lift, and nothing else does:
	 *
	 *  - a z-indexed descendant trapped inside (the unit borrows its
	 *    level; bbc.com's consent dialog, see html_box_zindex());
	 *  - an out-of-flow box EARLIER in tree order under the same stacking
	 *    root, which is already in step 8 and would otherwise paint on top
	 *    of this box although tree order puts this box above it. That is
	 *    paypal.com's hero: an opaque absolute white panel followed by the
	 *    `position:relative; overflow:clip` photograph, which came out
	 *    blank white when the photograph painted in step 4.
	 *
	 * With neither, nothing in step 8 precedes the box, so painting it in
	 * flow -- in tree order, with the positioned siblings this engine
	 * keeps there -- is both cheaper and the order CSS asks for. */
	if (html_box_trapped_level(b) == 0 && html_box_prior_oof(b) == false)
		return false;

	/* ...and only when the lift can carry the whole unit. A box whose
	 * content is floats of an ancestor's list cannot be replayed in step 8
	 * without leaving them behind -- see html_box_holds_foreign_float().
	 * Asked last: it walks a float list, and only a box the two tests
	 * above already want lifted ever pays for it. */
	return html_box_holds_foreign_float(b) == false;
}

static bool html_box_stacks_in_place(const struct box *b)
{
	unsigned short *f;

	if (b == NULL)
		return false;

	f = nsk_stack_cache(b);
	if ((*f & NSK_SF_INPLACE_VALID) == 0) {
		if (html_box_stacks_in_place_compute(b))
			*f |= NSK_SF_INPLACE;
		*f |= NSK_SF_INPLACE_VALID;
	}
	return (*f & NSK_SF_INPLACE) != 0;
}

/* A hoisted out-of-flow box and the parent-coordinate origin to paint it
 * with (accumulated through the in-flow wrappers it was lifted out of). */
struct html_stacked_ent {
	struct box *b;
	int ox, oy;
	/* Painting order key. Normally html_box_zindex(b), but a float that
	 * lives inside a hoisted subtree borrows its owner's key so it paints
	 * with that subtree instead of in the plain float pass. */
	int z;
	/* Accumulated `transform: scale()` of the boxes the collection walk
	 * descended THROUGH to reach this one, origin shift already folded
	 * into ox/oy. A hoisted box paints from the stacking root, not from
	 * its tree parent, so the wrapper in html_redraw_box() never sees the
	 * scaled ancestor: paypal.com's phone mock-up is `position:sticky`
	 * with z-index:auto -- no stacking root -- and its absolutely
	 * positioned white panel hoisted right past the `scale(.35)` and
	 * painted over the whole hero at full size. */
	float k;
	/* Padding box of the nearest ancestor BELOW the collector that clips,
	 * in the same unscaled space as ox/oy, or an empty flag when there is
	 * none. A hoisted box paints from the collector's clip, and CSS only
	 * lets an OUT-OF-FLOW box escape the overflow of the static wrappers
	 * it was written inside -- an in-flow one, and any box whose
	 * containing block is inside the clipper, is still clipped by it.
	 * git.kolibrios.org's branch dropdown is the case: every `.item` is
	 * `position:relative; overflow:hidden`, which makes it a stack root
	 * only because it clips, so the walk collects it right through the
	 * `.scrolling.menu` (max-height + overflow-y:auto) it lives in -- and
	 * the branch names painted over the filter box above the list and the
	 * "View all branches" row below it. */
	bool clipped;
	struct rect clip;
};

static void html_stacked_set_clip(struct html_stacked_ent *e,
		const struct rect *clipacc)
{
	if (clipacc != NULL) {
		e->clipped = true;
		e->clip = *clipacc;
	} else {
		e->clipped = false;
	}
}

/* Fold BOX's padding box, in the coordinate space its own children are
 * collected in, into the clip an entry below it will carry. */
/* The strip a drawn scrollbar occupies inside the padding box. Layout reserves
 * it by adding SCROLLBAR_WIDTH to padding[RIGHT] / padding[BOTTOM], and
 * html_redraw_box() paints the bar over exactly those pixels -- before its own
 * children, and long before anything the stacking pass paints. A descendant
 * clipped to the whole padding box therefore paints straight over the bar.
 *
 * youtube's guide menu is that: `#guide-inner-content{overflow-y:auto}` holds
 * a fixed 240px `ytd-guide-renderer` and `#sections` inside it is
 * `position:relative`, so the section separators land in the stacking pass and
 * every one of their 1px bottom borders was drawn across the scrollbar.
 *
 * Keyed on the bar that is actually drawn rather than on the reservation,
 * which cannot be told apart from the author's own padding. Where the bar was
 * NOT reserved for, this clips content the bar covers anyway. */
static int html_box_scrollbar_gutter(const struct box *b, bool vertical)
{
	if (box_scrollbars_hidden(b)) {
		return 0;
	}
	return (vertical ? b->scroll_y : b->scroll_x) != NULL ?
			SCROLLBAR_WIDTH : 0;
}

static void html_stacked_add_clip(const struct box *box, int ox, int oy,
		const struct rect *in, struct rect *out)
{
	struct rect r;

	r.x0 = ox + box->x;
	r.y0 = oy + box->y;
	r.x1 = r.x0 + box->padding[LEFT] + box->width + box->padding[RIGHT] -
			html_box_scrollbar_gutter(box, true);
	r.y1 = r.y0 + box->padding[TOP] + box->height + box->padding[BOTTOM] -
			html_box_scrollbar_gutter(box, false);

	if (in != NULL) {
		if (r.x0 < in->x0) r.x0 = in->x0;
		if (r.y0 < in->y0) r.y0 = in->y0;
		if (in->x1 < r.x1) r.x1 = in->x1;
		if (in->y1 < r.y1) r.y1 = in->y1;
	}

	*out = r;
}

/* Collect out-of-flow positioned boxes for the stacking passes: BOX's own
 * positioned children plus positioned descendants reached through chains of
 * in-flow, non-positioned wrappers. In CSS an absolutely positioned box
 * belongs to its CONTAINING BLOCK (nearest positioned ancestor / root), not
 * to the static <div> that happens to wrap it in the DOM: it paints in that
 * context's z-order, above in-flow content that FOLLOWS the wrapper (e.g.
 * apple.com's #globalnav{position:absolute;z-index:9999} inside a static
 * #globalheader followed by <main> -- painting it inside the wrapper's turn
 * let main's opaque background bury the whole menu bar), and it escapes
 * overflow clips of the static wrappers. Descent stops at positioned
 * descendants -- they hoist to their own containing block. */
static bool html_box_clips(const struct box *b)
{
	if (b->style == NULL)
		return false;
	return box_used_overflow_x(b) != CSS_OVERFLOW_VISIBLE ||
	       box_used_overflow_y(b) != CSS_OVERFLOW_VISIBLE;
}

/* TEMPORARY clip trace, armed by F11 alongside the redraw/DOM tracing.
 *
 * A box that clips, and every child of one, prints the clip it was handed and
 * the clip it passes on. Everything else is silent: on a page like gitea this
 * is a few dozen lines per repaint instead of thousands. */
int nsk_redraw_clip_trace = 0;
static int nsk_redraw_clip_budget = 0;

void nsk_redraw_clip_trace_arm(int on);
void nsk_redraw_clip_trace_arm(int on)
{
	nsk_redraw_clip_trace = on;
	nsk_redraw_clip_budget = on ? 400 : 0;
}

/* The box whose stacking pass is painting right now, if any: a hoisted box is
 * painted from ITS COLLECTOR's clip rather than its tree parent's, so this is
 * what names the pass a CLIPLOST box arrived through. */
static const struct box *nsk_stack_paint_root = NULL;


/* TEMPORARY (compressor.io: the CUSTOM panel's CLOSE button is laid out at
 * 978,471 78x29 and nothing is painted there). The STACKED trace below runs
 * off a budget the page LOAD spends entirely, so it never records the
 * collection that matters. Armed from the F10 full-page render as well, so
 * the shot traces its own paint: STACKED says who collected a box and at what
 * z, ZPAINT says whether that entry was then painted. A box in neither is a
 * box nobody owns. Take both back out once they have answered. */
static int nsk_stacked_trace = 0;

void nsk_stacked_trace_arm(void);
void nsk_stacked_trace_arm(void)
{
	nsk_stacked_trace = 4000;
}


/* TEMPORARY, and armed always: the escape itself, not the whole paint.
 *
 * A box handed a clip TALLER OR WIDER than the nearest ancestor that clips is
 * a box that can paint outside that ancestor -- exactly what the gitea branch
 * dropdown does. Logging the condition rather than the traffic means the
 * repro needs no key pressed at the right moment. */
static void nsk_redraw_clip_lost(const struct box *box, const struct rect *in)
{
	extern void nsk_log(const char *);
	static int budget = 300;
	const struct box *anc;
	dom_string *cls = NULL;
	char b[256];
	int aw, ah;

	if (budget <= 0)
		return;

	/* An out-of-flow box is CLIPPED by its containing block's chain, not by
	 * the static wrappers it was written inside, and netsurf hoists it past
	 * those on purpose -- a wide clip there is the design, not the bug. */
	if (box->style != NULL) {
		uint8_t pos = css_computed_position(box->style);

		if (pos == CSS_POSITION_ABSOLUTE || pos == CSS_POSITION_FIXED)
			return;
	}

	for (anc = box->parent; anc != NULL; anc = anc->parent) {
		if (html_box_clips(anc))
			break;
	}
	if (anc == NULL)
		return;

	aw = anc->padding[LEFT] + anc->width + anc->padding[RIGHT];
	ah = anc->padding[TOP] + anc->height + anc->padding[BOTTOM];

	if (in->x1 - in->x0 <= aw && in->y1 - in->y0 <= ah)
		return;

	budget--;

	if (box->node != NULL) {
		dom_element_get_attribute((dom_element *) box->node,
					  corestring_dom_class, &cls);
	}
	snprintf(b, sizeof b,
		 "CLIPLOST box=%p cls=[%s] type=%d y=%d h=%d in=(%d,%d %d,%d) "
		 "anc=%p ancwh=%dx%d stackroot=%p\n",
		 (const void *) box,
		 cls != NULL ? dom_string_data(cls) : "-",
		 (int) box->type, box->y, box->height,
		 in->x0, in->y0, in->x1, in->y1,
		 (const void *) anc, aw, ah,
		 (const void *) nsk_stack_paint_root);
	if (cls != NULL)
		dom_string_unref(cls);
	nsk_log(b);
}

static void nsk_redraw_clip_trace_box(const struct box *box,
		const struct rect *in, const struct rect *out, bool plotted)
{
	extern void nsk_log(const char *);
	dom_string *cls = NULL;
	char b[256];
	int self_clips, parent_clips;

	nsk_redraw_clip_lost(box, in);

	if (nsk_redraw_clip_trace == 0 || nsk_redraw_clip_budget <= 0)
		return;

	self_clips = html_box_clips(box);
	parent_clips = box->parent != NULL && html_box_clips(box->parent);
	if (!self_clips && !parent_clips)
		return;

	nsk_redraw_clip_budget--;

	if (box->node != NULL) {
		dom_element_get_attribute((dom_element *) box->node,
					  corestring_dom_class, &cls);
	}

	snprintf(b, sizeof b,
		 "CLIPBOX box=%p cls=[%s] type=%d self=%d par=%d plot=%d "
		 "in=(%d,%d %d,%d) out=(%d,%d %d,%d)\n",
		 (const void *) box,
		 cls != NULL ? dom_string_data(cls) : "-",
		 (int) box->type, self_clips, parent_clips, (int) plotted,
		 in->x0, in->y0, in->x1, in->y1,
		 out->x0, out->y0, out->x1, out->y1);
	if (cls != NULL)
		dom_string_unref(cls);
	nsk_log(b);
}

/* True for a box taken OUT of flow: its containing block is further up, so CSS
 * says the overflow of the static wrappers it was written inside never applied
 * to it. An in-flow box collected for its z-index is the other case -- it IS
 * clipped by those ancestors, and hoisting it out unclipped painted apple.com's
 * `.media-gallery-wrapper-link{position:relative;z-index:4;height:100%;
 * overflow:hidden;background-color:#000}` black backdrop over the page footer.
 * Both hoist today; what separates them is the clip html_collect_stacked()
 * pins on the entry (html_stacked_ent::clipped). */
static bool html_box_is_out_of_flow(const struct box *c)
{
	uint8_t pos;
	c = html_box_stack_target(c);
	if (c == NULL || c->style == NULL)
		return false;
	pos = css_computed_position(c->style);
	return pos == CSS_POSITION_ABSOLUTE || pos == CSS_POSITION_FIXED;
}

/* True for a box position:fixed takes out of flow -- the one kind whose
 * containing block is the VIEWPORT, not the positioned ancestor it is written
 * inside. */
static bool html_box_fixed_pos(const struct box *c)
{
	c = html_box_stack_target(c);
	return c != NULL && c->style != NULL &&
		css_computed_position(c->style) == CSS_POSITION_FIXED;
}

/* True for a fixed box with no fixed box above it.
 *
 * Layout leaves every fixed box at the document origin plus its insets, and
 * the viewport offset is added back once, when its subtree starts painting.
 * A fixed box nested inside another one is painted from an origin that
 * already carries the offset, so adding it again would move it twice.
 */
static bool html_box_fixed_outermost(const struct box *b)
{
	const struct box *p;

	for (p = b->parent; p != NULL; p = p->parent) {
		if (html_box_fixed_pos(p)) {
			return false;
		}
	}

	return true;
}

/* Does a FIXED descendant belong to B's stacking passes?
 *
 * CSS stacks a fixed box in the nearest ancestor that establishes a REAL
 * stacking context -- explicit z-index on a positioned box or flex/grid item,
 * opacity below 1 -- or failing those, the root; and no overflow between the
 * two clips it, because the clipper is never in its containing-block chain.
 * html_box_is_stack_root() is much looser than that on purpose (an absolute
 * z-index:auto box, or one that merely clips, collects its ABSOLUTE
 * descendants), so a fixed box collected there paints inside a clip CSS says
 * it escapes. deepstatemap.live's welcome veil is the case: a fixed
 * `.overlay-backdrop` (z-index 1000) written inside the search sidebar --
 * `position:absolute; overflow-y:auto; width:370px` -- painted only in the
 * sidebar's 370px strip, and the map covered the rest of it.
 *
 * Floats answer true not because CSS says so but because nothing descends
 * into a float's subtree from outside: a fixed box in there has no other
 * collector.
 *
 * An ANONYMOUS box is the opposite case and used to be lumped in with them.
 * It has no style, so it can be no kind of stacking context, and -- being
 * nobody's element -- it runs no collection pass of its own: answering true
 * told html_collect_fixed() "its own passes hunt below it" when no such pass
 * exists, and every fixed box under it was painted by nobody at all.
 * youtube.com hangs both `<tp-yt-app-drawer id=guide>` and
 * `<ytd-mini-guide-renderer>` off `ytd-app`'s content div as
 * `display:inline-block`, so box construction wraps them in an anonymous
 * BOX_INLINE_CONTAINER -- and the left icon rail and the whole guide drawer
 * never reached the root's stacking list (no `z=2028`/`z=2030` entry in the
 * paint trace at all) however correctly they were laid out. Descend
 * through it. */
static bool html_box_fixed_container(const struct box *b)
{
	uint8_t pos;
	int32_t z;
	const struct box *parent = b->parent;

	if (parent == NULL)
		return true;
	if (b->type == BOX_FLOAT_LEFT || b->type == BOX_FLOAT_RIGHT)
		return true;
	if (b->node == NULL && b->style == NULL)
		return false;	/* anonymous: transparent to the hunt */
	b = html_box_stack_target(b);
	if (b == NULL || b->style == NULL)
		return true;
	if (html_box_opacity(b->style) < 255)
		return true;
	pos = css_computed_position(b->style);
	/* A fixed box is a fixed container even at `z-index: auto`. CSS says
	 * auto is not a stacking context, but the viewport offset is applied
	 * exactly once, at the OUTERMOST fixed box (html_box_fixed_outermost()),
	 * so a nested fixed box must paint from inside its fixed ancestor's
	 * subtree -- hunted out to a further pass it would either double the
	 * offset or (hunted by nobody: html_collect_fixed() never descends
	 * into a fixed box) not paint at all. */
	if (pos == CSS_POSITION_FIXED)
		return true;
	if (pos == CSS_POSITION_ABSOLUTE ||
	    pos == CSS_POSITION_RELATIVE || pos == CSS_POSITION_STICKY)
		return css_computed_z_index(b->style, &z) == CSS_Z_INDEX_SET;
	/* a static flex/grid item with an explicit non-zero z-index is a
	 * stacking context too (css-flexbox 1 s4.3) */
	return css_computed_z_index(b->style, &z) == CSS_Z_INDEX_SET &&
		z != 0 &&
		(parent->type == BOX_FLEX || parent->type == BOX_INLINE_FLEX ||
		 parent->type == BOX_GRID || parent->type == BOX_INLINE_GRID);
}

/* Is there a `position: fixed` box at or below B? Gates the
 * html_collect_fixed() hunts: a take_fixed pass launches one at every
 * stop-point unit, so a page with one fixed cookie bar re-walked essentially
 * its whole tree per paint to find nothing. Cached per generation, all the
 * hunts together now cost one walk of the subtrees that answer "no", and the
 * hunt itself descends only where a fixed box actually is. */
static bool html_box_subtree_fixed(const struct box *b)
{
	unsigned short *f = nsk_stack_cache(b);

	if ((*f & NSK_SF_SUBFIXED_VALID) == 0) {
		*f |= NSK_SF_SUBFIXED_VALID;
		if (html_box_fixed_pos(b)) {
			*f |= NSK_SF_SUBFIXED;
		} else {
			const struct box *c;

			for (c = b->children; c != NULL; c = c->next) {
				if (html_box_subtree_fixed(c)) {
					*f |= NSK_SF_SUBFIXED;
					break;
				}
			}
		}
	}
	return (*f & NSK_SF_SUBFIXED) != 0;
}

/* Does anything under B hoist out of flow? A box that is a stacking root of
 * its own keeps its out-of-flow descendants, so the walk does not enter it.
 *
 * Cached per generation: html_box_prior_oof() asks this about the same
 * preceding siblings for EVERY in-place candidate after them, which made the
 * combined scan quadratic. Each subtree is now walked once per generation
 * however many candidates ask, so the walk no longer needs the old shared
 * budget -- and with it went the budget's conservative "deep subtree answers
 * yes", so huge flat pages stop mass-lifting on depth alone. */
static bool html_box_subtree_hoists(const struct box *b)
{
	unsigned short *f = nsk_stack_cache(b);

	if ((*f & NSK_SF_SUBHOISTS_VALID) == 0) {
		const struct box *c;

		*f |= NSK_SF_SUBHOISTS_VALID;
		for (c = b->children; c != NULL; c = c->next) {
			if (html_box_is_out_of_flow(c) ||
					(html_box_is_stack_root(c) == false &&
					 html_box_subtree_hoists(c))) {
				*f |= NSK_SF_SUBHOISTS;
				break;
			}
		}
	}
	return (*f & NSK_SF_SUBHOISTS) != 0;
}

/* Is any box PRECEDING B in tree order, up to the stacking root that would
 * collect B, out of flow -- i.e. is there anything already in step 8 for B to
 * be mis-ordered against? See html_box_stacks_in_place(). */
static bool html_box_prior_oof(const struct box *b)
{
	const struct box *p;
	/* Steps here are cheap now (each sibling's subtree answer is cached),
	 * so this cap is only a pathology guard; runs once per box per
	 * generation, the stacks-in-place cache holds the verdict. */
	int budget = 4096;

	for (p = b; p != NULL && p->parent != NULL; p = p->parent) {
		const struct box *s;

		for (s = p->parent->children; s != NULL && s != p; s = s->next) {
			if (s->type == BOX_FLOAT_LEFT ||
					s->type == BOX_FLOAT_RIGHT)
				continue;
			if (--budget <= 0)
				return true;
			if (html_box_is_out_of_flow(s))
				return true;
			if (html_box_is_stack_root(s))
				continue;
			if (html_box_subtree_hoists(s))
				return true;
		}
		if (html_box_is_stack_root(p->parent))
			break;		/* this is the collector */
	}

	return false;
}

/* True if BOX takes part in its stacking root's z-ordered passes rather than
 * painting in tree order: everything html_box_is_stacked() accepts.
 *
 * An in-flow box collected for its z-index IS still clipped by every ancestor
 * it was written inside, and this used to refuse to lift one past a clipping
 * ancestor for exactly that reason. It no longer has to: html_collect_stacked()
 * folds each clipper it descends through into `clipacc` and pins the result on
 * the entry (html_stacked_set_clip()), so the clip travels with the box.
 *
 * Refusing was not merely redundant, it lost the z-order comparison the box
 * was collected FOR. The out-of-flow box an in-flow z-index has to beat hoists
 * past a clipping ancestor unconditionally, so the two landed in different
 * passes and the stacked one always won, whatever the z-indices said.
 * accounts.google.com is the case: the "Email or phone" <input> is a static
 * flex item with `z-index: 1` and the Material outline over it,
 * `.i9lrp.mIZh1c{position:absolute; top:0; bottom:0}`, is a plain z-index:auto
 * sibling -- but a `overflow:hidden` wrapper high in the card kept the input
 * in the in-flow pass, so every click on the field landed on the outline,
 * which is no gadget, and the field could not be focused or typed into. */
static bool html_box_hoists(const struct box *c)
{
	return html_box_is_stacked(c);
}

/* May a html_box_stacks_in_place() box actually be collected by the stacking
 * root above it?
 *
 * It is IN FLOW, so every ancestor's overflow still clips it, and unlike a box
 * html_box_hoists() lifts, this one has no z-index asking to be ordered out
 * here -- nothing is lost by leaving it where the clips already apply. Where an
 * ancestor does clip, the box stays in the in-flow pass instead.
 *
 * Getting this wrong is not a z-order nuance but a disappearance: the in-flow
 * pass skips such a box on the assumption that SOMEONE collected it, and the
 * collection walk stops dead at it (html_box_is_stack_root() accepts it, so
 * the walk neither takes it nor descends into it), so nobody paints it at all.
 * xe.com's "Xe currency tools" is five `relative .. overflow-hidden` cards,
 * and the whole half of the page below that heading came out blank.
 *
 * This is only the CLIPPER half of that test; every caller pairs it with the
 * html_box_stacks_in_place() verdict it already holds. The two used to be one
 * function, and each caller that needed both answers paid for stacks_in_place()
 * -- now a pair of bounded tree walks, the most expensive test on this path --
 * twice per box. */
static bool html_box_stack_path_clear(const struct box *c)
{
	const struct box *p;

	for (p = c->parent; p != NULL && !html_box_is_stack_root(p);
			p = p->parent) {
		if (html_box_clips(p))
			return false;
	}

	return true;
}

/* A relative/sticky box that does NOT create a stacking context (z-index:auto,
 * overflow:visible, so html_box_is_stack_root() rejects it) is still the
 * CONTAINING BLOCK of its absolutely positioned descendants, and they paint in
 * ITS place in tree order -- above its own background, below whatever follows
 * it. Letting them hoist past it to a far ancestor loses that: an empty
 * decorative layer also picks up the synthetic z-index of -1 below, so it ended
 * up behind the whole document instead of just behind its own container's
 * content, and any opaque background in between buried it. That is habr's
 * comment notice, whose green bar is
 * `.tm-notice{position:relative}` + `.tm-notice:before{content:"";
 * position:absolute;left:0;width:16px;background:var(--accent-positive-hover)}`:
 * the bar painted first of all, then the notice's own white card over it.
 *
 * Such a box therefore runs the stacking passes for the OUT-OF-FLOW
 * descendants that the synthetic z-index SANK (HTML_OOF_SUNK) -- exactly the
 * ones the paragraph above is about. Everything else keeps hoisting through it
 * to the real stacking context: a `position:relative; z-index:auto` box is not
 * a stacking context, so a positioned descendant with z-index auto/0 belongs to
 * the nearest ancestor that IS one and paints in its step-8 pass, i.e. ABOVE
 * the in-flow content of everything that follows (CSS 2.1 Appendix E). Trapping
 * those too put meta.com's hero photo -- an absolute <img> inside
 * `{position:relative}` wrappers -- underneath the section that follows it, so
 * the "Explore the Meta Store" heading, which the hero's -64px bottom margin
 * pulls back over the photo, painted on top of the model's face instead of
 * being covered by the photo as in other browsers.
 *
 * In-flow boxes collected for their z-index likewise keep hoisting through --
 * that is what keeps apple.com's
 * `.tile-copy-wrapper{position:relative;z-index:2}` headline above the absolute
 * hero photo held by an outer `.tile-wrapper{position:relative}`. */
static bool html_box_is_abs_container(const struct box *b)
{
	uint8_t pos;

	b = html_box_stack_target(b);
	if (b == NULL || b->style == NULL)
		return false;

	pos = css_computed_position(b->style);

	return pos == CSS_POSITION_RELATIVE || pos == CSS_POSITION_STICKY;
}

/* Which out-of-flow descendants a collection pass wants. HTML_OOF_NONSUNK is
 * what a real stacking root uses once the descent has crossed a non-stacking
 * relative/sticky box: the boxes that box keeps (HTML_OOF_SUNK) are its own,
 * everything else still belongs here. */
enum html_oof_want {
	HTML_OOF_NONE,		/* no out-of-flow descendants at all */
	HTML_OOF_ALL,		/* every out-of-flow descendant */
	HTML_OOF_NONSUNK,	/* all but the synthetically sunk ones */
	HTML_OOF_SUNK		/* only the synthetically sunk ones */
};

/* True for an out-of-flow box that html_box_zindex() sank behind the in-flow
 * content: a childless, objectless decorative layer. These stay with the
 * nearest relative/sticky containing block instead of hoisting to the real
 * stacking context, or the synthetic -1 would push them behind the whole
 * document rather than behind that container's own content. */
static bool html_box_oof_sunk(const struct box *c)
{
	const struct box *t;
	int32_t z = 0;

	if (html_box_zindex(c) >= 0)
		return false;

	/* ...only the SYNTHETIC -1. An author who WRITES `z-index:-1` has
	 * asked for stacking level -1 of the nearest stacking context, and
	 * CSS 2.1 Appendix E paints that in step 3 -- before step 4, the
	 * backgrounds of the in-flow descendants, which includes the
	 * containing block's own background when the containing block is not
	 * itself a stacking context.
	 *
	 * ventusky.com's temperature legend is the case. Each row is
	 * `#u span{position:relative}` carrying the band's colour as its
	 * background, with `#u span:before{content:""; position:absolute;
	 * inset:0; background:linear-gradient(90deg,#555,#999,#555);
	 * z-index:-1}` as the fallback wash underneath. Trapping the pseudo
	 * at the row painted it AFTER the row's background, so the grey ramp
	 * covered all sixteen colours and the scale came out plain grey. The
	 * row is `z-index:auto`, so the pseudo belongs to `#u`
	 * (`position:absolute; z-index:6`) and paints behind every row
	 * there. */
	t = html_box_stack_target(c);
	if (t != NULL && t->style != NULL &&
	    css_computed_z_index(t->style, &z) == CSS_Z_INDEX_SET && z < 0)
		return false;

	return true;
}

static bool html_oof_wanted(const struct box *c, enum html_oof_want want)
{
	switch (want) {
	case HTML_OOF_ALL:	return true;
	case HTML_OOF_NONSUNK:	return !html_box_oof_sunk(c);
	case HTML_OOF_SUNK:	return html_box_oof_sunk(c);
	default:		return false;
	}
}

/* The hoisted ancestor, if any, that a float of BOX's float list is written
 * inside -- the box whose stacking pass should paint it. The outermost one
 * below BOX is the one that appears in BOX's stacked list, so keep walking. */
static struct box *html_float_stack_owner(struct box *f, struct box *box)
{
	struct box *p, *owner = NULL;

	for (p = f->parent; p != NULL && p != box; p = p->parent)
		if (html_box_hoists(p))
			owner = p;
	return owner;
}

/* Append one entry to a stacked-collection array, growing it as needed. */
static bool html_stacked_push(struct html_stacked_ent **ents, int *n, int *cap,
		struct box *b, int ox, int oy, int z, float k,
		const struct rect *clipacc)
{
	if (*n == *cap) {
		int ncap = *cap ? *cap * 2 : 32;
		struct html_stacked_ent *ne = realloc(*ents,
				ncap * sizeof(**ents));
		if (ne == NULL)
			return false;
		*ents = ne;
		*cap = ncap;
	}
	(*ents)[*n].b = b;
	(*ents)[*n].ox = ox;
	(*ents)[*n].oy = oy;
	(*ents)[*n].z = z;
	(*ents)[*n].k = k;
	html_stacked_set_clip(&(*ents)[*n], clipacc);
	(*n)++;
	return true;
}

/* Fish the FIXED boxes out of a subtree the normal collection walk stops at.
 *
 * Called at the walk's stop points -- a collected hoisting unit, a
 * stacks-in-place unit, a bare stack root -- when the stopped-at box is not a
 * fixed container (html_box_fixed_container()): whatever fixed boxes are in
 * there belong to the CALLING pass, not to the unit's own. The descent
 * mirrors the normal walk's through-a-box arithmetic, minus two things CSS
 * says never apply to a fixed box: ancestor scroll offsets and the
 * accumulated overflow clip (entries are stored clipless on purpose). Descent
 * stops at fixed containers -- their own passes run this same hunt -- and at
 * the fixed boxes themselves, which paint their subtree from their own
 * passes. */
static bool html_collect_fixed(const html_content *html, struct box *box,
		int ox, int oy, float kacc,
		struct html_stacked_ent **ents, int *n, int *cap)
{
	struct box *c;

	for (c = box->children; c; c = c->next) {
		int cox = ox, coy = oy;
		float ck = kacc, k2 = 1.0f, bx = 0.0f, by = 0.0f;

		if (c->type == BOX_FLOAT_LEFT || c->type == BOX_FLOAT_RIGHT)
			continue;
		if (html_box_subtree_fixed(c) == false)
			continue;	/* nothing to hunt below */
		if (html_box_fixed_pos(c)) {
			if (!html_stacked_push(ents, n, cap, c, ox, oy,
					html_box_zindex(c), kacc, NULL))
				return false;
			continue;	/* paints its own subtree */
		}
		if (html_box_fixed_container(c))
			continue;	/* its own passes hunt below it */
		if (c->children == NULL)
			continue;

		if (html_transform_scale_origin(html, c, cox, coy,
				&k2, &bx, &by)) {
			float shift = 1.0f / k2 - 1.0f;

			cox += lh__round_shift(bx * shift);
			coy += lh__round_shift(by * shift);
			ck *= k2;
		}

		if (!html_collect_fixed(html, c, cox + c->x, coy + c->y, ck,
				ents, n, cap))
			return false;
	}
	return true;
}

static bool html_collect_stacked(const html_content *html, struct box *box,
		int ox, int oy, float kacc,
		struct html_stacked_ent **ents, int *n, int *cap,
		enum html_oof_want want_oof, bool want_inflow, bool want_zflow,
		bool take_fixed, const struct rect *clipacc);

/* Continue the collection walk THROUGH C, into its children.
 *
 * Two things have to travel down with the walk, exactly as html_redraw_box()
 * carries them for its own subtree, or a box collected below C paints in the
 * wrong place: C's `transform: scale()` (folded into the accumulated factor,
 * its origin shift into the offsets) and C's overflow clip (a box lifted out
 * of a clipper is still clipped by it, so the rect is pinned on the entry).
 *
 * \param want_oof  which out-of-flow descendants the CHILDREN pass wants --
 *                  the caller has already decided, since it knows whether C
 *                  keeps the sunk ones for itself.
 */
static int html_collect_sticky_enter(const html_content *html,
		const struct box *c, int *coy, int saved[3]);
static void html_collect_sticky_leave(const int saved[3]);

static bool html_collect_through(const html_content *html, struct box *c,
		int ox, int oy, float kacc,
		struct html_stacked_ent **ents, int *n, int *cap,
		enum html_oof_want want_oof, bool want_inflow, bool want_zflow,
		bool take_fixed, const struct rect *clipacc)
{
	int cox = ox, coy = oy;
	float ck = kacc, k2 = 1.0f, bx = 0.0f, by = 0.0f;
	const struct rect *cclipp = clipacc;
	struct rect cclip;
	int port[3];
	int fox, foy;
	bool ok, hunt_fixed;

	if (html_transform_scale_origin(html, c, cox, coy, &k2, &bx, &by)) {
		float shift = 1.0f / k2 - 1.0f;

		cox += lh__round_shift(bx * shift);
		coy += lh__round_shift(by * shift);
		ck *= k2;
	}

	/* A fixed box below C that this pass takes must NOT inherit C's clip
	 * or C's scroll offset: C is not on its containing-block chain, so
	 * C's overflow clips nothing of it. The walk below would pin both on
	 * the entry, and everything the fixed box paints inherits the entry's
	 * clip -- so when C clips or scrolls, leave the fixed boxes to the
	 * hunt, which stores them clipless and unscrolled
	 * (html_collect_fixed()).
	 *
	 * music.youtube.com's mobile player page (2026-09-21) is the shape,
	 * tests/fixedclip.html the reduction: the page is `position:fixed`
	 * (so its pass takes fixed boxes), its `.content` wrapper is
	 * `overflow-y:auto` and 64px tall, and the player panel inside it is
	 * `position:fixed` too. The panel's entry carried the wrapper's 64px,
	 * so of the panel's contents only the collapse chevron and the menu
	 * button (y=8) showed. The origin is taken before the sticky shift:
	 * a stuck box does not carry a fixed one with it. */
	fox = cox + c->x;
	foy = coy + c->y;
	hunt_fixed = take_fixed && html->nsk_nfixed != 0 &&
		(html_box_clips(c) || c->scroll_x != NULL ||
		 c->scroll_y != NULL) &&
		html_box_subtree_fixed(c);

	/* A stuck sticky box takes its subtree along, and a hoisted box in
	 * that subtree is painted from HERE, not from the sticky box's own
	 * paint -- so the walk has to move it the same way. Without it the
	 * root's pass painted css3test's lifted `li::after` emoticons (and
	 * clipped them to the scrolled list) where the sidebar would sit
	 * unstuck: a second column of them below the list, for exactly the
	 * range of page scroll where the stuck sidebar is close enough to
	 * its flow position for both to be on screen (tests/sbclip.html,
	 * page scrolled to ~1000 of 1223). */
	html_collect_sticky_enter(html, c, &coy, port);

	if (html_box_clips(c)) {
		html_stacked_add_clip(c, cox, coy, clipacc, &cclip);
		cclipp = &cclip;
	}

	ok = html_collect_stacked(html, c,
			cox + c->x - scrollbar_get_offset(c->scroll_x),
			coy + c->y - box_scroll_offset_y(c),
			ck, ents, n, cap,
			want_oof, want_inflow, want_zflow,
			hunt_fixed ? false : take_fixed, cclipp);
	html_collect_sticky_leave(port);
	if (ok && hunt_fixed)
		ok = html_collect_fixed(html, c, fox, foy, ck, ents, n, cap);
	return ok;
}

/**
 * \param want_oof     which out-of-flow descendants (those whose containing
 *                     block is BOX, or which hoist through it) to collect
 * \param want_inflow  collect in-flow descendants stacked by z-index
 * \param take_fixed   the pass owner is a fixed container: collect fixed
 *                     descendants here (and hunt them out of the units the
 *                     walk stops at); otherwise leave every fixed box to an
 *                     ancestor's pass
 */
static bool html_collect_stacked(const html_content *html, struct box *box,
		int ox, int oy, float kacc,
		struct html_stacked_ent **ents, int *n, int *cap,
		enum html_oof_want want_oof, bool want_inflow, bool want_zflow,
		bool take_fixed, const struct rect *clipacc)
{
	struct box *c;

	for (c = box->children; c; c = c->next) {
		bool in_place = false;

		if (c->type == BOX_FLOAT_LEFT || c->type == BOX_FLOAT_RIGHT) {
			/* The float itself is never an entry -- it paints in
			 * document order in the float pass (CSS 2.1 Appendix E
			 * step 5). But a float is not a stacking context, so the
			 * positioned boxes INSIDE it belong to this collection.
			 * Skipping the subtree wholesale left them to the float's
			 * own pass, which paints in step 5 -- under every step 8
			 * box, however far up tree order put it.
			 *
			 * A float that IS a stack root (it is positioned with a
			 * z-index, or it clips) still owns its subtree; walking
			 * into it would take the boxes it has to paint itself. */
			int fx = ox, fy = oy;
			struct box *p;

			/* A float's x,y are measured from its float_container
			 * -- the nearest ancestor holding a float list, which
			 * is normally several boxes above its tree parent --
			 * and the float pass paints it from exactly there.
			 * This walk carries tree-parent offsets, which already
			 * include every box in between, so handing them to
			 * html_collect_through() charged that stretch a second
			 * time and everything positioned inside the float
			 * painted at twice its own offset.
			 *
			 * hackaday.com's <nav> is `float:left; width:100%`
			 * with a 5px white bottom border, and each menu item
			 * is a `position:relative` float inside it. The rule
			 * painted in flow where layout put it, at y=203, while
			 * HOME/BLOG/... were collected at y=318 -- 25 (header)
			 * + 119 (branding) counted once down the tree and
			 * again inside the float's own coordinates. The whole
			 * menu came out BELOW the rule it belongs above, and
			 * the article river below it dropped 228px likewise.
			 *
			 * Wind the offsets back up to the container first, the
			 * same "nearest ancestor with float_children" rule
			 * layout_position_absolute() uses to do the reverse. */
			for (p = box; p != NULL && p->float_children == NULL;
					p = p->parent) {
				fx -= p->x;
				fy -= p->y;
			}

			if (html_box_is_stack_root(c) == false &&
					c->children != NULL &&
					!html_collect_through(html, c, fx, fy, kacc,
						ents, n, cap, want_oof, want_inflow,
						want_zflow, take_fixed, clipacc))
				return false;
			continue;
		}
		if (html_box_hoists(c) ||
				(want_inflow &&
				 (in_place = html_box_stacks_in_place(c)) &&
				 html_box_stack_path_clear(c))) {
			/* A fixed box under a pass that is not a real
			 * stacking context: CSS stacks it further up, so the
			 * ancestor pass that IS one hunts it out of here
			 * (html_collect_fixed()) -- collecting it now would
			 * paint it inside this unit's clip. */
			if (take_fixed == false && html->nsk_nfixed != 0 &&
					html_box_fixed_pos(c))
				continue;
			/* Not ours: a nearer containing block collects it, or
			 * it hoists past us to the real stacking context.
			 * `want_zflow` gates only the html_box_hoists() kind
			 * of in-flow box -- the z-indexed flex/grid item an
			 * abs container's own pass owns. A stacks-here unit is
			 * gated by want_inflow in the condition above and is
			 * collected at any depth: it reaches this walk only
			 * because no pass closer to it will run a want_inflow
			 * collection, so dropping it on the zflow flag left it
			 * painted by nobody at all (tests/stackfix.html case 4
			 * lost the whole dialog unit that way). */
			if (html_box_is_out_of_flow(c) ?
					!html_oof_wanted(c, want_oof) :
					(html_box_hoists(c) && !want_zflow))
				continue;
			if (*n == *cap) {
				int ncap = *cap ? *cap * 2 : 32;
				struct html_stacked_ent *ne = realloc(*ents,
						ncap * sizeof(**ents));
				if (ne == NULL)
					return false;
				*ents = ne;
				*cap = ncap;
			}
			(*ents)[*n].b = c;
			(*ents)[*n].ox = ox;
			(*ents)[*n].oy = oy;
			(*ents)[*n].z = html_box_zindex(c);
			/* A stacks-here unit that IS a stack root (it clips)
			 * paints its z-indexed descendant itself, so it borrows
			 * that level -- same rule, same reasons as the
			 * behind-a-clipper branch below (bbc's consent dialog).
			 * html_box_zindex() cannot say this: its portal
			 * heuristic only reads through absolute/fixed wrappers.
			 * A non-root unit is walked THROUGH instead and the
			 * descendant carries its own level. */
			if (in_place && html_box_is_stack_root(c)) {
				int trapped = html_box_trapped_level(c);

				if (trapped > 0)
					(*ents)[*n].z = trapped;
			}
			(*ents)[*n].k = kacc;
			/* A fixed box escapes the overflow of every wrapper the
			 * walk came through -- none of them is in its
			 * containing-block chain -- so the accumulated clip
			 * must not be pinned to it. */
			html_stacked_set_clip(&(*ents)[*n],
					(html->nsk_nfixed != 0 &&
					 html_box_fixed_pos(c)) ?
						NULL : clipacc);
			(*n)++;
			{ extern void nsk_log(const char *);
			  static int budget = 200;
			  if (budget > 0 || nsk_stacked_trace > 0) {
				char b[160]; dom_string *cls = NULL;
				if (budget > 0) budget--;
				else nsk_stacked_trace--;
				if (c->node != NULL)
					dom_element_get_attribute(
						(dom_element *) c->node,
						corestring_dom_class, &cls);
				snprintf(b, sizeof b,
					"STACKED by=%p z=%d k=%.3f o=%d,%d wh=%dx%d %.60s\n",
					(void *) box,
					(*ents)[*n - 1].z, kacc, ox, oy,
					c->width, c->height,
					cls ? dom_string_data(cls) : "-");
				if (cls != NULL) dom_string_unref(cls);
				nsk_log(b); } }
			/* A lifted box that is NEITHER out of flow NOR a stack
			 * root does not own everything under it. Its own
			 * children pass runs as html_box_is_abs_container(),
			 * which collects only the out-of-flow descendants the
			 * synthetic z-index sank -- so if the walk stopped
			 * here, every OTHER thing in there that needs a
			 * collector (a non-sunk absolute, a nested box that
			 * stacks in place) would be painted by nobody: the
			 * in-flow pass skips them believing "the real root
			 * above has it".
			 *
			 * airbnb.com's header nav is one: `position:relative`
			 * with visible overflow, holding two buttons that are
			 * themselves `position:relative` with an absolute
			 * decorative pseudo each. Keep walking, and they land
			 * in this same list just after their parent -- which
			 * is the tree order step 8 wants anyway. */
			if (html_box_is_out_of_flow(c) == false &&
					html_box_is_stack_root(c) == false) {
				if (c->children != NULL &&
						!html_collect_through(html, c,
							ox, oy, kacc,
							ents, n, cap,
							HTML_OOF_NONSUNK,
							want_inflow,
							/* same rule as the
							 * plain descent below:
							 * an abs container is
							 * NOT a stacking
							 * context, so its
							 * z-flow items belong
							 * to this collection,
							 * not to its own pass */
							want_zflow,
							take_fixed, clipacc))
					return false;
				continue;
			}
			/* The unit paints its own subtree -- but when it is
			 * not a real stacking context, whatever FIXED boxes
			 * are inside it stack out here, not in there. */
			if (take_fixed && html_box_subtree_fixed(c) &&
					html_box_fixed_pos(c) == false &&
					html_box_fixed_container(c) == false &&
					!html_collect_fixed(html, c,
						ox + c->x, oy + c->y, kacc,
						ents, n, cap))
				return false;
			continue;	/* paints its own subtree */
		}
		/* A stacks-in-place box the walk reached PAST a clipping
		 * ancestor used to be collected here, on the reasoning that
		 * the in-flow pass had already skipped it -- true when this
		 * was written for paypal.com's hero, and untrue since
		 * html_box_stack_path_clear() arrived: that test makes the
		 * in-flow pass paint exactly this box itself ("Nobody
		 * collects it -- paint it here, in flow"), so collecting it
		 * as well painted it TWICE. The two copies are not even in
		 * the same place. A float's x,y are measured from its
		 * float_container, which is the nearest block formatting
		 * context and can be several boxes above its tree parent,
		 * and the float pass paints it from there -- while this walk
		 * accumulates tree-parent offsets and so also charges the
		 * boxes in between. notebookcheck.com's teasers are
		 * `float:left; position:relative; overflow:hidden` inside an
		 * <a> whose <article> sits at (2,2), under an
		 * `overflow-y:hidden` column: every teaser paragraph came out
		 * as two copies of itself 2px apart, subpixel-antialiased
		 * text smeared into a solid band.
		 *
		 * Leave it where the clips already apply, exactly as
		 * html_redraw_box_children() decided. A stack root below
		 * paints its own subtree; anything else the walk goes
		 * through, same as any other in-flow box. */
		/* relative/sticky boxes are in-flow but are themselves the
		 * containing block for their positioned descendants: those
		 * hoist to THEM (their own children pass), not to us */
		if (html_box_is_stack_root(c)) {
			if (take_fixed && html_box_subtree_fixed(c) &&
					html_box_fixed_container(c) == false &&
					!html_collect_fixed(html, c,
						ox + c->x, oy + c->y, kacc,
						ents, n, cap))
				return false;
			continue;
		}
		if (c->children != NULL) {
			/* Below a relative/sticky box only the SUNK
			 * out-of-flow descendants belong to THAT box; the rest
			 * are not a stacking context's worth of trapping and
			 * still hoist to us.
			 *
			 * The in-flow boxes its subtree HOISTS keep hoisting
			 * to US. `position:relative; z-index:auto` is a
			 * containing block but NOT a stacking context (CSS 2.1
			 * Appendix E), so a z-indexed descendant of it competes
			 * in the nearest ancestor that IS one -- the same place
			 * the absolute descendants above hoist to, which is the
			 * whole point: the two have to be ordered against each
			 * other, and they cannot be if one is trapped in a pass
			 * of the wrapper's own.
			 *
			 * hellomagazine.com's section titles are that pairing.
			 * `.blTiBl{position:relative}` holds the heading span
			 * (`display:inline; position:relative; z-index:1`,
			 * masking the frame's rule with its own white
			 * background) and the rule itself,
			 * `.blTiBl:after{position:absolute; top:0;
			 * height:3rem; background:#fff;
			 * border-bottom:1px solid #000}`. With the heading
			 * trapped in the wrapper's pass and the rule hoisted
			 * out to the real root, the white block painted last
			 * and took the top half of "TV & FILM" with it.
			 *
			 * The wrapper's own pass therefore does NOT collect
			 * z-flow items (`want_zflow` is false there), so each
			 * is still collected exactly once. */
			if (!html_collect_through(html, c, ox, oy, kacc,
					ents, n, cap,
					(want_oof != HTML_OOF_NONE &&
					 html_box_is_abs_container(c)) ?
						HTML_OOF_NONSUNK : want_oof,
					want_inflow,
					want_zflow,
					take_fixed, clipacc))
				return false;
		}
	}
	return true;
}

/* BOX's floats in the order they must PAINT: document order.
 *
 * The list itself is sorted by descending bottom edge, so reversing it lands
 * on document order for the ordinary case of block floats stacked down the
 * page, and a stamped-at-placement box->float_seq settles the rest; filling
 * backwards first leaves the insertion sort with almost nothing to do.
 *
 * Writes into BUF when the floats fit (the overwhelmingly common case, and no
 * allocation on the redraw path); otherwise allocates and points *OUT at the
 * allocation, which the caller frees when it is not BUF. On allocation
 * failure it falls back to list order rather than dropping floats: a wrong
 * z-order is survivable, an unpainted float is not.
 */
static int html_float_paint_order(struct box *box, struct box **buf, int nbuf,
		struct box ***out)
{
	struct box **v = buf;
	struct box *c;
	int n = 0, i;

	for (c = box->float_children; c != NULL; c = c->next_float)
		n++;
	if (n == 0) {
		*out = buf;
		return 0;
	}

	if (n > nbuf) {
		v = malloc(n * sizeof(*v));
		if (v == NULL) {
			/* Out of memory: say so, and let the caller walk the
			 * list itself. A wrong z-order is survivable; a float
			 * left unpainted is not. */
			*out = NULL;
			return -1;
		}
	}

	i = n;
	for (c = box->float_children; c != NULL; c = c->next_float)
		v[--i] = c;

	for (i = 1; i < n; i++) {
		struct box *key = v[i];
		int j = i - 1;

		while (j >= 0 && v[j]->float_seq > key->float_seq) {
			v[j + 1] = v[j];
			j--;
		}
		v[j + 1] = key;
	}

	*out = v;
	return n;
}

/* Paint one collected entry. A box that hoisted past an ancestor which clips
 * carries that ancestor's rect (struct html_stacked_ent::clip): narrow the
 * collector's clip to it, and install the narrowed rect on the plotter too --
 * the entry may not clip anything itself, in which case nothing else would
 * ever replace the collector's plot clip and the pixels would still land
 * outside. */
/* Which ancestors clip an out-of-flow box: one step of the climb.
 *
 * Call with *esc = HTML_OOF_ESC_ABS and each ancestor in turn, starting at
 * the box's parent; true means ANC's overflow clips the box. The static
 * wrappers below a box's containing block are the ones it escapes (CSS 2.1
 * 11.1.2), and the containing block and everything above it clip it -- until
 * the climb passes a block that is out of flow ITSELF. The wrappers between
 * that block and its own containing block clip neither it nor anything inside
 * it, so the escape starts over: to the next positioned ancestor for an
 * absolute block, to the next transformed one (or all the way out, the
 * viewport) for a fixed block.
 *
 * music.youtube.com's mobile player page (2026-09-21, tests/fixedclip.html):
 * the artwork row and the title/controls block are `position:absolute` in a
 * `position:fixed` panel that sits in a 64px `overflow-y:auto` wrapper. Both
 * climbs stopped at the panel as the containing block and then clipped every
 * scroller above it, the wrapper included: the collapse chevron and the menu
 * button (y=8) showed and nothing from y=64 down did -- a black player. */
enum { HTML_OOF_ESC_NONE, HTML_OOF_ESC_ABS, HTML_OOF_ESC_FIXED };

static bool html_oof_clip_step(const struct box *anc, int *esc)
{
	bool clips;

	if (anc->style == NULL)
		return false;
	if (*esc == HTML_OOF_ESC_ABS) {
		if (css_computed_position(anc->style) == CSS_POSITION_STATIC)
			return false;
		*esc = HTML_OOF_ESC_NONE;
	} else if (*esc == HTML_OOF_ESC_FIXED) {
		if (box_transform_items(anc, anc->style, NULL) == false)
			return false;
		*esc = HTML_OOF_ESC_NONE;
	}

	clips = html_box_clips(anc);

	switch (css_computed_position(anc->style)) {
	case CSS_POSITION_ABSOLUTE:
		*esc = HTML_OOF_ESC_ABS;
		break;
	case CSS_POSITION_FIXED:
		*esc = HTML_OOF_ESC_FIXED;
		break;
	default:
		break;
	}
	return clips;
}

/*
 * Pinned areas: what stays put on the viewport when the document scrolls.
 *
 * A front end that scrolls by moving the pixels it already has (the split
 * shell does, while the page process is busy) moves a `position: fixed`
 * header with them, and the repaint then puts it back: the header blinks on
 * every wheel notch. A compositor keeps such boxes on layers of their own;
 * this is the part of that the front end needs -- where they are.
 *
 * Recorded while painting, because only the paint knows where a box ends
 * up (stacking passes, transforms, the sticky shift). One entry per
 * outermost fixed box and per sticky box stuck to the viewport: the union of
 * everything in its subtree that plots something, so a transparent
 * full-viewport wrapper around one toast pins the toast, not the page.
 */
#define NSK_PINS_MAX 16
struct nsk_pin {
	const struct box *key;	/* compared, never dereferenced */
	struct rect r;		/* device px, as painted; x1 <= x0 = empty */
	int adj;		/* painted -> pinned position, device px */
	int smin, smax;		/* scroll range it is pinned over */
};
static struct {
	const html_content *owner;
	int n;
	int vx, vy;		/* viewport origin, device px */
	int scroll;		/* scroll the paint was made at */
	int port_y0, port_y1;	/* the viewport as a sticky port */
	bool on;		/* this paint records */
	int cur;		/* entry the walk is in; -1 unknown, -2 none */
	struct nsk_pin p[NSK_PINS_MAX];
} nsk_pins = { .cur = -1 };
static int nsk_pin_depth;	/* html_redraw() nesting: iframes */
static int nsk_pin_layer;	/* inside an off-screen layer raster */

static int html_pin_entry(const struct box *key, int adj, int smin, int smax)
{
	struct nsk_pin *e;
	int i;

	for (i = 0; i < nsk_pins.n; i++)
		if (nsk_pins.p[i].key == key)
			return i;
	if (nsk_pins.n >= NSK_PINS_MAX)
		return -2;
	e = &nsk_pins.p[nsk_pins.n];
	e->key = key;
	e->r.x0 = e->r.y0 = e->r.x1 = e->r.y1 = 0;
	e->adj = adj;
	e->smin = smin;
	e->smax = smax;
	return nsk_pins.n++;
}

/* The entry of the nearest pinned ancestor, for a box the walk reached
 * from a stacking pass rather than through that ancestor. */
static int html_pin_of_ancestors(const struct box *box)
{
	const struct box *a;
	int i;

	for (a = box->parent; a != NULL; a = a->parent) {
		if (a->style == NULL || html_box_borrows_style(a))
			continue;
		switch (css_computed_position(a->style)) {
		case CSS_POSITION_FIXED:
			return html_pin_entry(a, 0, INT_MIN, INT_MAX);
		case CSS_POSITION_STICKY:
			for (i = 0; i < nsk_pins.n; i++)
				if (nsk_pins.p[i].key == a)
					return i;
			break;
		default:
			break;
		}
	}
	return -2;
}

static bool html_pin_box_plots(struct box *box)
{
	if (box->style != NULL && css_computed_visibility(box->style) !=
			CSS_VISIBILITY_VISIBLE)
		return false;
	if (box->text != NULL || box->object != NULL || box->gadget != NULL)
		return true;
	if (html_box_borrows_style(box))
		return false;
	if (box->border[TOP].width > 0 || box->border[RIGHT].width > 0 ||
	    box->border[BOTTOM].width > 0 || box->border[LEFT].width > 0)
		return true;
	return html_redraw_box_has_background(box);
}

/* Grow the current entry by BOX's border box, as far as CLIP shows it. */
static void html_pin_add(struct box *box, int xp, int yp, float sc,
		const struct rect *clip)
{
	struct nsk_pin *e = &nsk_pins.p[nsk_pins.cur];
	struct rect r;

	if (box->width <= 0 || box->height <= 0 ||
	    box->width > (1 << 24) || box->height > (1 << 24) ||
	    !html_pin_box_plots(box))
		return;

	r.x0 = (int) ((xp + box->x - box->border[LEFT].width) * sc);
	r.y0 = (int) ((yp + box->y - box->border[TOP].width) * sc);
	r.x1 = (int) ((xp + box->x + box->padding[LEFT] + box->width +
			box->padding[RIGHT] + box->border[RIGHT].width) * sc);
	r.y1 = (int) ((yp + box->y + box->padding[TOP] + box->height +
			box->padding[BOTTOM] + box->border[BOTTOM].width) * sc);
	if (sc != 1.0f) {
		r.x1++;
		r.y1++;
	}
	if (r.x0 < clip->x0) r.x0 = clip->x0;
	if (r.y0 < clip->y0) r.y0 = clip->y0;
	if (r.x1 > clip->x1) r.x1 = clip->x1;
	if (r.y1 > clip->y1) r.y1 = clip->y1;
	if (r.x1 <= r.x0 || r.y1 <= r.y0)
		return;

	if (e->r.x1 <= e->r.x0) {
		e->r = r;
		return;
	}
	if (r.x0 < e->r.x0) e->r.x0 = r.x0;
	if (r.y0 < e->r.y0) e->r.y0 = r.y0;
	if (r.x1 > e->r.x1) e->r.x1 = r.x1;
	if (r.y1 > e->r.y1) e->r.y1 = r.y1;
}

/* Layout threw the boxes away: nothing recorded describes them. */
void html_redraw_pins_reset(const html_content *html);
void html_redraw_pins_reset(const html_content *html)
{
	if (nsk_pins.owner == html)
		nsk_pins.n = 0;
}

/* Exported interface documented in html/html.h */
int html_get_pinned_rects(struct content *c, struct html_pinned_rect *out,
		int max)
{
	int i, n = 0;

	if (c == NULL || (const html_content *) c != nsk_pins.owner)
		return 0;
	for (i = 0; i < nsk_pins.n && n < max; i++) {
		const struct nsk_pin *e = &nsk_pins.p[i];

		if (e->r.x1 <= e->r.x0 || e->r.y1 <= e->r.y0)
			continue;
		out[n].x0 = e->r.x0 - nsk_pins.vx;
		out[n].x1 = e->r.x1 - nsk_pins.vx;
		out[n].y0 = e->r.y0 - nsk_pins.vy + e->adj;
		out[n].y1 = e->r.y1 - nsk_pins.vy + e->adj;
		out[n].scroll_min = e->smin;
		out[n].scroll_max = e->smax;
		n++;
	}
	return n;
}

static bool html_redraw_stacked_ent(const html_content *html,
		const struct html_stacked_ent *e, const struct rect *clip,
		float scale, colour current_background_color,
		const struct redraw_context *ctx)
{
	struct rect r = *clip;
	float sk = scale * e->k;
	int ox = e->ox, oy = e->oy;
	bool reclip = false;
	bool ok;

	/* A `position: fixed` box is anchored to the VIEWPORT. Layout has no
	 * scroll position to work with, so it leaves the box at the document
	 * origin plus its insets; put it back on the viewport here, which is
	 * the one place every fixed box is painted from.
	 *
	 * Without this a fixed box was only in the right place at the top of
	 * the page and scrolled away with the document like any other box.
	 * airbnb.com's language and currency dialogs are the case: opened
	 * from the footer they rendered in full -- backdrop, panel, the
	 * language list -- 2400px above the viewport, so the click appeared
	 * to do nothing at all. */
	if (html->nsk_nfixed != 0 && html_box_fixed_pos(e->b)) {
		if (html_box_fixed_outermost(e->b)) {
			ox += html->fixed_ox;
			oy += html->fixed_oy;
		}

		/* The viewport is its containing block, so NO ancestor's
		 * overflow is in its clip chain -- but the pass painting it
		 * belongs to some enclosing box, and that box's clip is
		 * already narrowed by every clipper above it. The entry
		 * carries no clip of its own (html_collect_stacked() and
		 * html_collect_fixed() store NULL for a fixed box), which
		 * stops a clip being ADDED but cannot undo the one the pass
		 * already runs under -- so widen back to the rect paint was
		 * asked for, on the plotter as well as in `r`.
		 *
		 * ibm.com's masthead is the case: clicking "Support" opens
		 * `ul.cds--header__menu`, which `c4d-top-nav-menu::part(
		 * menu-body)` makes `position:fixed; inline-size:100vw`
		 * hanging below the header -- and `.masthead c4d-masthead
		 * c4d-top-nav{overflow:hidden}` (a rule live between 800px
		 * and 66rem) is 48px tall. The 997x490 flyout was built,
		 * collected and painted at the right place, into a 48px
		 * slot: the arrow flipped and nothing else happened. */
		r = html->fixed_clip;
		if (r.x1 <= r.x0 || r.y1 <= r.y0)
			return true;
		reclip = true;
	}

	/* Clip the entry to the scrollers its CONTAINING BLOCK sits inside,
	 * from the box tree, rather than trusting the rect the collection
	 * accumulated.
	 *
	 * CSS clips an absolutely positioned box by the overflow of every
	 * ancestor of its containing block -- the static wrappers it merely
	 * sits inside are the ones it escapes, and those are all BELOW that
	 * block, so starting the walk there is the whole distinction. The
	 * collection does try to pin the same rect on the entry, but only
	 * along the path it happened to walk: a repaint that starts from a
	 * box inside the scroller never walks through the scroller, so the
	 * entry comes out with no rect at all and paints wherever it falls.
	 *
	 * css3test.com's sidebar is the report and tests/sbclip.html the
	 * reduction (2026-09-09): scroll the list, and the score emoticon of
	 * every row that had gone past the bottom edge went on being painted,
	 * in a column down the page below the list.
	 *
	 * A FIXED box is the exception the whole rule turns on -- the viewport
	 * is its containing block, so no ancestor's overflow is in its chain
	 * at all -- and it is handled above.
	 *
	 * box_coords_safe() answers in document space (scroll offsets already
	 * subtracted) while ox/oy are the paint origin, so the two are related
	 * by one constant offset, taken from the entry's own box. */
	if (html_box_fixed_pos(e->b) == false) {
		const struct box *anc;
		int bx = 0, by = 0;
		int esc = HTML_OOF_ESC_ABS;

		if (box_coords_safe((struct box *) e->b, &bx, &by)) {
			int dx = ox + e->b->x - bx;
			int dy = oy + e->b->y - by;

			for (anc = e->b->parent; anc != NULL;
					anc = anc->parent) {
				int ax, ay, aw, ah, nx0, ny0, nx1, ny1;

				if (html_oof_clip_step(anc, &esc) == false)
					continue;
				if (box_coords_safe((struct box *) anc,
						&ax, &ay) == false)
					continue;

				aw = anc->padding[LEFT] + anc->width +
						anc->padding[RIGHT];
				ah = anc->padding[TOP] + anc->height +
						anc->padding[BOTTOM];

				nx0 = (int) ((ax + dx) * sk);
				ny0 = (int) ((ay + dy) * sk);
				nx1 = (int) ((ax + dx + aw) * sk);
				ny1 = (int) ((ay + dy + ah) * sk);

				if (r.x0 < nx0) r.x0 = nx0;
				if (r.y0 < ny0) r.y0 = ny0;
				if (nx1 < r.x1) r.x1 = nx1;
				if (ny1 < r.y1) r.y1 = ny1;

				if (r.x1 <= r.x0 || r.y1 <= r.y0)
					return true;	/* nothing of it shows */

				reclip = true;
			}
		}
	}

	if (e->clipped) {
		struct rect n;

		n.x0 = e->clip.x0 * sk;
		n.y0 = e->clip.y0 * sk;
		n.x1 = e->clip.x1 * sk;
		n.y1 = e->clip.y1 * sk;

		if (r.x0 < n.x0) r.x0 = n.x0;
		if (r.y0 < n.y0) r.y0 = n.y0;
		if (n.x1 < r.x1) r.x1 = n.x1;
		if (n.y1 < r.y1) r.y1 = n.y1;

		if (r.x1 <= r.x0 || r.y1 <= r.y0)
			return true;

		reclip = true;
	}

	if (reclip && ctx->plot->clip(ctx, &r) != NSERROR_OK)
		return false;

	{
		/* Hoisted: a pinned box may sit between this pass's box and
		 * the one painted, so "none" has to be asked again. */
		int pin = nsk_pins.cur;

		if (pin == -2)
			nsk_pins.cur = -1;
		ok = html_redraw_box(html, e->b, ox, oy, &r, sk,
				current_background_color, ctx);
		nsk_pins.cur = pin;
	}

	if (reclip && ctx->plot->clip(ctx, clip) != NSERROR_OK)
		return false;

	return ok;
}

/* True for a box html_box_is_stack_root() accepts ONLY because it clips: an
 * in-flow relative/sticky box, z-index:auto, opacity 1, with non-visible
 * overflow. Overflow is not a stacking context in CSS -- the box is a root
 * here purely so its absolute descendants stay inside its clip -- so CSS 2.1
 * Appendix E orders a negative-z descendant of it against the NEAREST REAL
 * stacking context, where step 3 comes before step 4 and this box's own
 * background is step 4 content.
 *
 * ventusky.com's temperature legend is the case. Every band is
 * `#u span{position:relative; overflow:hidden}` carrying the band's colour as
 * its background, with `#u span:before{content:""; position:absolute; inset:0;
 * background:linear-gradient(90deg,#555,#999,#555); z-index:-1}` as the wash
 * underneath it. The negative pass in html_redraw_box_children() runs after
 * html_redraw_box() has painted the span's background, so the grey ramp
 * covered all sixteen colours and the whole scale came out plain grey. */
static bool html_box_clip_only_root(const struct box *b)
{
	uint8_t pos;
	int32_t z;

	if (b == NULL || b->parent == NULL || b->style == NULL)
		return false;
	if (b->type == BOX_FLOAT_LEFT || b->type == BOX_FLOAT_RIGHT)
		return false;
	b = html_box_stack_target(b);
	if (b == NULL || b->style == NULL)
		return false;
	pos = css_computed_position(b->style);
	if (pos != CSS_POSITION_RELATIVE && pos != CSS_POSITION_STICKY)
		return false;
	if (css_computed_z_index(b->style, &z) == CSS_Z_INDEX_SET)
		return false;
	if (html_box_opacity(b->style) < 255)
		return false;
	return box_used_overflow_x(b) != CSS_OVERFLOW_VISIBLE ||
	       box_used_overflow_y(b) != CSS_OVERFLOW_VISIBLE;
}

/* An out-of-flow box whose negative z-index the AUTHOR wrote, as opposed to
 * the synthetic -1 html_box_zindex() gives a decorative layer. Only the
 * written one means "stacking level -1 of the nearest stacking context", and
 * so only it paints below a clip-only root's own background. */
static bool html_box_neg_below_bg(const struct box *c)
{
	const struct box *t;
	int32_t z = 0;

	if (!html_box_is_out_of_flow(c))
		return false;
	t = html_box_stack_target(c);
	return t != NULL && t->style != NULL &&
		css_computed_z_index(t->style, &z) == CSS_Z_INDEX_SET && z < 0;
}

/**
 * Paint the html_box_neg_below_bg() descendants of a clip-only stack root,
 * before that root paints its own background.
 *
 * Called from html_redraw_box(); html_redraw_box_children() then skips the
 * same entries in its own negative pass, so each is painted exactly once.
 */
static bool html_redraw_neg_below_bg(const html_content *html, struct box *box,
		int x_parent, int y_parent,
		const struct rect *clip, float scale,
		colour current_background_color,
		const struct redraw_context *ctx)
{
	struct html_stacked_ent *stacked = NULL;
	int nstacked = 0, capstacked = 0;
	int cx = x_parent + box->x - scrollbar_get_offset(box->scroll_x);
	int cy = y_parent + box->y - box_scroll_offset_y(box);
	bool ok = true;
	int i;

	if (!html_collect_stacked(html, box, cx, cy, 1.0f,
			&stacked, &nstacked, &capstacked,
			HTML_OOF_ALL, false, true, false, NULL)) {
		free(stacked);
		return true;	/* OOM: the ordinary pass still paints them */
	}

	for (i = 0; ok && i < nstacked; i++) {
		if (!html_box_neg_below_bg(stacked[i].b))
			continue;
		ok = html_redraw_stacked_ent(html, &stacked[i], clip, scale,
				current_background_color, ctx);
	}

	free(stacked);
	return ok;
}

static bool html_redraw_box_children(const html_content *html, struct box *box,
		int x_parent, int y_parent,
		const struct rect *clip, float scale,
		colour current_background_color,
		const struct redraw_context *ctx)
{
	struct box *c;
	struct html_stacked_ent *stacked = NULL;
	int nstacked = 0, capstacked = 0;
	bool stacking = false, stack_oom = false, oof_only = false;
	/* Loop invariants, hoisted: is this pass a fixed container at all
	 * (only meaningful when the tree holds fixed boxes), and did
	 * html_redraw_neg_below_bg() already paint this box's negative
	 * entries. */
	bool box_fixedc = false, below_bg = false;
	int i, j;
	int cx = x_parent + box->x - scrollbar_get_offset(box->scroll_x);
	int cy = y_parent + box->y - box_scroll_offset_y(box);

	/* Pass 0: at a stacking root, collect the out-of-flow positioned
	 * descendants that hoist here, then paint the NEGATIVE z-index ones
	 * first -- they stack behind the in-flow content (CSS 2.1 Appendix E;
	 * e.g. joyreactor's #bg strip is position:absolute; z-index:-1 and
	 * must not cover the page).
	 *
	 * `want_zflow` -- the IN-FLOW half of html_box_hoists(): a box that
	 * keeps its in-flow geometry but carries an explicit z-index (a
	 * relative one, or a static flex/grid item) -- follows `want_inflow`
	 * exactly. An `oof_only` pass runs for a box that is a containing
	 * block WITHOUT being a stacking context, and CSS 2.1 Appendix E
	 * orders a z-indexed descendant of such a box in the nearest ancestor
	 * that IS one. So this pass does not take them; the real root above
	 * does, which is also where this box's non-sunk absolute descendants
	 * hoist to -- the one place the two can be ordered against each other
	 * (hellomagazine.com's framed section titles; see
	 * html_collect_stacked()).
	 *
	 * Both halves have to say the same thing or a box is painted twice or
	 * not at all: html_collect_stacked() passes `want_zflow` straight
	 * through an abs container, so the descent that reaches the box and
	 * the pass that owns it agree by construction. Pass 1 below skips
	 * every html_box_hoists() child of an `oof_only` box on the grounds
	 * that "the real root above has it", which is now true of the in-flow
	 * ones as well.
	 *
	 * They did once disagree, and the box was painted by nobody:
	 * speedtest.net's GO gauge is `<div class="z-10 col-start-1
	 * row-start-1 flex ...">`, position:static, inside `.relative grid
	 * place-items-center`. Every ancestor up to the stacking root is a
	 * plain `position:relative` wrapper, so with the flag stopped at each
	 * of them the whole button -- circle, ring and the word GO -- was
	 * missing while hit testing still found it. It travels the whole way
	 * now.
	 *
	 * `want_inflow` gates html_box_stacks_in_place() too, and lifting a
	 * relative z-index:auto wrapper into an `oof_only` pass is a different
	 * question with different sites behind it; turning that on here took
	 * speedtest.net's own ISP panel off the page. */
	if (html_box_is_stack_root(box) ||
			(oof_only = html_box_is_abs_container(box))) {
		box_fixedc = html->nsk_nfixed != 0 &&
				html_box_fixed_container(box);
		if (html_collect_stacked(html, box, cx, cy, 1.0f,
				&stacked, &nstacked, &capstacked,
				oof_only ? HTML_OOF_SUNK : HTML_OOF_ALL,
				!oof_only, !oof_only,
				!oof_only && box_fixedc,
				NULL)) {
			stacking = true;
		} else {
			/* OOM: degrade to plain in-flow painting */
			free(stacked);
			stacked = NULL;
			nstacked = 0;
			stack_oom = true;
		}
	}

	/* A float is laid out against the nearest block formatting context,
	 * which is usually far above the box it is written inside: the logo of
	 * kos.maniasoft.ru is `header > .left {float:left}` and ends up in the
	 * root box's float list. If that <header> hoists (it is
	 * `position:sticky; z-index:9000`) the plain float pass below runs
	 * BEFORE the header's stacking pass, so the header's own background
	 * painted straight over the logo and it vanished. Floats paint in the
	 * stacking context of their nearest such ancestor, so hand each one the
	 * owner's sort key; appending after the collection keeps the stable
	 * sort putting it just after the owner's subtree. */
	for (c = box->float_children; stacking && c; c = c->next_float) {
		struct box *owner = html_float_stack_owner(c, box);
		int z = 0;

		if (owner == NULL)
			continue;
		for (j = 0; j < nstacked; j++)
			if (stacked[j].b == owner)
				break;
		if (j == nstacked)
			continue;	/* painted somewhere else entirely */
		z = stacked[j].z;

		if (nstacked == capstacked) {
			int ncap = capstacked ? capstacked * 2 : 32;
			struct html_stacked_ent *ne = realloc(stacked,
					ncap * sizeof(*ne));
			if (ne == NULL)
				break;	/* degrade: paint in the float pass */
			stacked = ne;
			capstacked = ncap;
		}
		stacked[nstacked].b = c;
		stacked[nstacked].ox = cx;
		stacked[nstacked].oy = cy;
		stacked[nstacked].z = z;
		stacked[nstacked].k = 1.0f;
		stacked[nstacked].clipped = false;
		nstacked++;
	}

	/* stable sort by ascending z-index */
	for (i = 1; i < nstacked; i++) {
		struct html_stacked_ent key = stacked[i];
		int kz = key.z;
		j = i - 1;
		while (j >= 0 && stacked[j].z > kz) {
			stacked[j + 1] = stacked[j];
			j--;
		}
		stacked[j + 1] = key;
	}

	/* TEMPORARY, same investigation as CLIPBOX: who collected which box,
	 * and with what clip the stacking pass will paint it. A hoisted box is
	 * painted from ITS COLLECTOR's clip, so an entry whose own ancestors
	 * clip tighter than this rect is one that escapes them. */
	if (nsk_redraw_clip_trace != 0 && nstacked > 0 &&
			nsk_redraw_clip_budget > 0) {
		extern void nsk_log(const char *);
		char b[224];

		nsk_redraw_clip_budget--;
		snprintf(b, sizeof b,
			 "CLIPSTK root=%p n=%d oof_only=%d clip=(%d,%d %d,%d)\n",
			 (void *) box, nstacked, (int) oof_only,
			 clip->x0, clip->y0, clip->x1, clip->y1);
		nsk_log(b);

		for (i = 0; i < nstacked && nsk_redraw_clip_budget > 0; i++) {
			dom_string *cls = NULL;
			struct box *e = stacked[i].b;

			nsk_redraw_clip_budget--;
			if (e->node != NULL) {
				dom_element_get_attribute(
					(dom_element *) e->node,
					corestring_dom_class, &cls);
			}
			snprintf(b, sizeof b,
				 "CLIPSTK   ent=%p cls=[%s] z=%d o=%d,%d "
				 "yh=%d+%d\n",
				 (void *) e,
				 cls != NULL ? dom_string_data(cls) : "-",
				 stacked[i].z, stacked[i].ox, stacked[i].oy,
				 e->y, e->height);
			if (cls != NULL)
				dom_string_unref(cls);
			nsk_log(b);
		}
	}

	below_bg = html->nsk_nnegz != 0 && html_box_clip_only_root(box);

	for (i = 0; i < nstacked; i++) {
		const struct box *saved_root = nsk_stack_paint_root;
		bool ok;

		if (stacked[i].z >= 0)
			break;

		/* Already painted, below this box's own background, by
		 * html_redraw_neg_below_bg(). */
		if (below_bg && html_box_neg_below_bg(stacked[i].b))
			continue;

		nsk_stack_paint_root = box;
		ok = html_redraw_stacked_ent(html, &stacked[i], clip, scale,
				current_background_color, ctx);
		nsk_stack_paint_root = saved_root;
		if (!ok) {
			free(stacked);
			return false;
		}
	}

	/* Pass 1: in-flow, non-float children in document order. Out-of-flow
	 * positioned children paint from their containing block's stacking
	 * passes instead (either ours above/below, or -- when BOX is a static
	 * wrapper -- an ancestor's, which collected them through us). */
	for (c = box->children; c; c = c->next) {
		if (c->type == BOX_FLOAT_LEFT || c->type == BOX_FLOAT_RIGHT)
			continue;

		/* Painted with the positioned boxes (step 8) by the nearest
		 * stacking root, not here in the in-flow pass. */
		if (html_box_stacks_in_place(c)) {
			bool taken;

			if (stack_oom || html_box_stack_path_clear(c) == false) {
				/* Nobody collects it -- either the stacking
				 * passes are off, or a clipping ancestor
				 * stands between it and the stacking root and
				 * html_collect_stacked() rightly left it
				 * alone. Paint it here, in flow. */
				taken = false;
			} else if (oof_only) {
				taken = true;	/* the real root above has it */
			} else if (stacking) {
				taken = false;
				for (j = 0; j < nstacked; j++)
					if (stacked[j].b == c) {
						taken = true;
						break;
					}
			} else {
				/* No pass of ours ran, but stacks_here just
				 * verified the path up to the stacking root:
				 * no clipper in between, so that root's
				 * collection walk reached this box and took
				 * it. The defensive "duplicate is survivable"
				 * answer here painted every such unit twice --
				 * invisible on opaque content, but any
				 * translucent unit came out darker
				 * (tests/stackfix.html case 2). The one thing
				 * still able to strand the box is an OOM in
				 * the root's collect, which the root cannot
				 * signal down to us; that trade is taken. */
				taken = true;
			}
			if (taken)
				continue;
		}

		if (html_box_hoists(c)) {
			bool hoisted;
			if (stack_oom) {
				hoisted = false;   /* degrade: paint in flow */
			} else if (oof_only) {
				/* We only run passes for our own out-of-flow
				 * descendants; anything else that hoists is
				 * painted further up. */
				hoisted = true;
			} else if (stacking) {
				/* A fixed child our own passes refused
				 * (take_fixed was false) is not in the list,
				 * but an ancestor's hunt has it -- painting it
				 * here as well would put a clipped duplicate
				 * under everything that follows. */
				hoisted = box_fixedc == false &&
					html->nsk_nfixed != 0 &&
					html_box_fixed_pos(c);
				for (j = 0; j < nstacked; j++)
					if (stacked[j].b == c) {
						hoisted = true;
						break;
					}
			} else {
				hoisted = true;	   /* static wrapper: painted
						    * by an ancestor's passes */
			}
			if (hoisted)
				continue;
		}

		if (!html_redraw_box(html, c, cx, cy, clip, scale,
				current_background_color, ctx)) {
			free(stacked);
			return false;
		}
	}

	/* Pass 2: floats, except the ones handed to a hoisted owner above.
	 *
	 * In DOCUMENT order (CSS 2.1 Appendix E step 5), which float_children
	 * is not: add_float_to_container() sorts it by descending bottom edge
	 * for find_sides(), so a page built out of `float:left; width:100%`
	 * sections holds them back to front and each section painted over the
	 * one before it. neocities.org's footer cats are
	 * `.footer-icon{position:absolute; top:-70px}` reaching up out of the
	 * footer, and the teal band ABOVE the footer painted after it and cut
	 * them off. html_float_paint_order() puts the list back. */
	{
		struct box *fbuf[32];
		struct box **forder = fbuf;
		int nfloat = html_float_paint_order(box, fbuf,
				(int) (sizeof fbuf / sizeof fbuf[0]),
				&forder);

		i = 0;
		c = (nfloat < 0) ? box->float_children : NULL;
		while ((nfloat < 0) ? (c != NULL) : (i < nfloat)) {
			bool deferred = false;
			struct box *f = (nfloat < 0) ? c : forder[i];

			if (nfloat < 0)
				c = c->next_float;
			else
				i++;

			for (j = 0; j < nstacked; j++)
				if (stacked[j].b == f) {
					deferred = true;
					break;
				}
			if (deferred)
				continue;

			if (!html_redraw_box(html, f, cx, cy, clip, scale,
					current_background_color, ctx)) {
				if (forder != NULL && forder != fbuf)
					free(forder);
				free(stacked);
				return false;
			}
		}

		if (forder != NULL && forder != fbuf)
			free(forder);
	}

	/* Pass 3: positioned boxes with non-negative z-index (already sorted
	 * ascending above) paint last, on top. */
	for (i = 0; i < nstacked; i++) {
		const struct box *saved_root = nsk_stack_paint_root;
		bool ok;

		if (stacked[i].z < 0)
			continue;
		if (nsk_stacked_trace > 0) {
			extern void nsk_log(const char *);
			char tb[160];

			nsk_stacked_trace--;
			snprintf(tb, sizeof tb,
				"ZPAINT by=%p b=%p z=%d o=%d,%d wh=%dx%d "
				"clip=(%d,%d %d,%d)\n",
				(void *) box, (void *) stacked[i].b,
				stacked[i].z, stacked[i].ox, stacked[i].oy,
				stacked[i].b->width, stacked[i].b->height,
				clip->x0, clip->y0, clip->x1, clip->y1);
			nsk_log(tb);
		}
		nsk_stack_paint_root = box;
		ok = html_redraw_stacked_ent(html, &stacked[i], clip, scale,
				current_background_color, ctx);
		nsk_stack_paint_root = saved_root;
		if (!ok) {
			free(stacked);
			return false;
		}
	}

	free(stacked);
	return true;
}


/* ======================== hit testing ========================
 *
 * The topmost box under a point, asked of the paint order above run BACKWARDS.
 *
 * The hit test used to re-state the paint order in its own words (a "slice"
 * heuristic over positioned ancestries) and the two dialects kept drifting
 * apart -- github's header, tippy popups, apple's hero each needed their own
 * patch on the hit side after the paint side already got them right. Running
 * the SAME passes -- html_collect_stacked(), the same hoist/in-place/deferral
 * decisions, the same sort -- in reverse makes disagreement impossible: what
 * paints on top is, by construction, what the click lands on.
 */

static struct box *html_hit_box(const html_content *html, struct box *b,
		int x, int y);

/* Floats of one float list in reverse paint order (the last float painted is
 * the top one). Entries deferred to a hoisted owner's turn are skipped, same
 * as the painter's pass 2.
 *
 * Paint order is html_float_paint_order()'s, not the list's -- run backwards
 * here so the click lands on whatever painted on top. */
static struct box *html_hit_floats_rev(const html_content *html,
		struct box *box, const struct html_stacked_ent *stacked,
		int nstacked, int x, int y)
{
	struct box *fbuf[32];
	struct box **forder = fbuf;
	struct box *r = NULL;
	int nfloat, i, j;

	nfloat = html_float_paint_order(box, fbuf,
			(int) (sizeof fbuf / sizeof fbuf[0]), &forder);
	if (nfloat < 0) {
		/* Out of memory: list order, which is at least every float. */
		struct box *c;

		for (c = box->float_children; c != NULL; c = c->next_float) {
			for (j = 0; j < nstacked; j++)
				if (stacked[j].b == c)
					break;
			if (j != nstacked)
				continue;
			r = html_hit_box(html, c, x, y);
			if (r != NULL)
				break;
		}
		return r;
	}

	for (i = nfloat - 1; i >= 0; i--) {
		struct box *c = forder[i];

		for (j = 0; j < nstacked; j++)
			if (stacked[j].b == c)
				break;
		if (j != nstacked)
			continue;	/* tested in the ents pass instead */

		r = html_hit_box(html, c, x, y);
		if (r != NULL)
			break;
	}

	if (forder != fbuf)
		free(forder);

	return r;
}

/* html_redraw_box_children() backwards: pass 3, pass 2, pass 1, pass 0. Every
 * skip condition is copied from the painter verbatim -- a box the painter
 * defers to another pass is deferred here too, and one it paints in flow is
 * tested in flow. */
bool nsk_hit_trace = false;

static struct box *html_hit_children(const html_content *html, struct box *box,
		int x, int y)
{
	{ extern void nsk_log(const char *); static int budget = 200;
	  if (nsk_hit_trace && budget > 0) { budget--; char lb[160];
		snprintf(lb, sizeof lb,
			"HITCH box=%p stackroot=%d abscont=%d nkids=%p\n",
			(void *) box, (int) html_box_is_stack_root(box),
			(int) html_box_is_abs_container(box),
			(void *) box->children);
		nsk_log(lb); } }
	struct box *c, *r;
	struct html_stacked_ent *stacked = NULL;
	int nstacked = 0, capstacked = 0;
	bool stacking = false, stack_oom = false, oof_only = false;
	bool box_fixedc = false;	/* as the painter's loop invariant */
	int i, j;

	if (html_box_is_stack_root(box) ||
			(oof_only = html_box_is_abs_container(box))) {
		/* Origins and accumulated scales in the ents are the painter's
		 * business; the hit test recomputes geometry per box from the
		 * tree (box_coords + the scale chain), so 0/1 placeholders. */
		box_fixedc = html->nsk_nfixed != 0 &&
				html_box_fixed_container(box);
		if (html_collect_stacked(html, box, 0, 0, 1.0f,
				&stacked, &nstacked, &capstacked,
				oof_only ? HTML_OOF_SUNK : HTML_OOF_ALL,
				!oof_only, !oof_only, /* as the painter's Pass 0 */
				!oof_only && box_fixedc,
				NULL)) {
			stacking = true;
		} else {
			free(stacked);
			stacked = NULL;
			nstacked = 0;
			stack_oom = true;
		}
	}

	/* Floats owned by a hoisted subtree take that subtree's turn. */
	for (c = box->float_children; stacking && c; c = c->next_float) {
		struct box *owner = html_float_stack_owner(c, box);
		int z;

		if (owner == NULL)
			continue;
		for (j = 0; j < nstacked; j++)
			if (stacked[j].b == owner)
				break;
		if (j == nstacked)
			continue;
		z = stacked[j].z;

		if (nstacked == capstacked) {
			int ncap = capstacked ? capstacked * 2 : 32;
			struct html_stacked_ent *ne = realloc(stacked,
					ncap * sizeof(*ne));
			if (ne == NULL)
				break;	/* degrade: tested in the float pass */
			stacked = ne;
			capstacked = ncap;
		}
		stacked[nstacked].b = c;
		stacked[nstacked].ox = 0;
		stacked[nstacked].oy = 0;
		stacked[nstacked].z = z;
		stacked[nstacked].k = 1.0f;
		stacked[nstacked].clipped = false;
		nstacked++;
	}

	/* stable sort by ascending z-index, exactly as painted */
	for (i = 1; i < nstacked; i++) {
		struct html_stacked_ent key = stacked[i];
		int kz = key.z;
		j = i - 1;
		while (j >= 0 && stacked[j].z > kz) {
			stacked[j + 1] = stacked[j];
			j--;
		}
		stacked[j + 1] = key;
	}

	{ extern void nsk_log(const char *); static int budget = 200;
	  if (nsk_hit_trace && budget > 0 && nstacked > 0) { budget--; char lb[160];
		snprintf(lb, sizeof lb,
			"HITST box=%p n=%d oof_only=%d stacking=%d oom=%d\n",
			(void *) box, nstacked, (int) oof_only,
			(int) stacking, (int) stack_oom);
		nsk_log(lb); } }

	/* Reverse of pass 3: non-negative z, the last-painted entry first. */
	for (i = nstacked - 1; i >= 0; i--) {
		if (stacked[i].z < 0)
			continue;
		r = html_hit_box(html, stacked[i].b, x, y);
		{ extern void nsk_log(const char *); static int budget = 200;
		  if (nsk_hit_trace && budget > 0) { budget--; char lb[160];
			int ox = 0, oy = 0;
			box_coords(stacked[i].b, &ox, &oy);
			snprintf(lb, sizeof lb,
				"HITZ  b=%p z=%d at=%d,%d org=%d,%d wh=%dx%d hit=%p\n",
				(void *) stacked[i].b, stacked[i].z, x, y,
				ox, oy, stacked[i].b->width,
				stacked[i].b->height, (void *) r);
			nsk_log(lb); } }
		if (r != NULL) {
			free(stacked);
			return r;
		}
	}

	/* Reverse of pass 2: floats. */
	r = html_hit_floats_rev(html, box, stacked, nstacked, x, y);
	if (r != NULL) {
		free(stacked);
		return r;
	}

	/* Cells sit above every row of their group (CSS 2.1 17.5.1), and a
	 * rowspan cell reaches into later rows: ask all rows' cells before
	 * any row accepts the point itself. websdr.org popup: the link in a
	 * rowspan=2 cell hit the second <tr> and was dead. */
	if (box->type == BOX_TABLE_ROW_GROUP) {
		for (c = box->last; c != NULL; c = c->prev) {
			if (c->type != BOX_TABLE_ROW ||
			    html_box_stacks_in_place(c) ||
			    html_box_hoists(c) || c->sticky_dy != 0)
				continue;
			r = html_hit_children(html, c, x, y);
			if (r != NULL) {
				free(stacked);
				return r;
			}
		}
	}

	/* Reverse of pass 1: in-flow children, later siblings on top. */
	for (c = box->last; c != NULL; c = c->prev) {
		if (c->type == BOX_FLOAT_LEFT || c->type == BOX_FLOAT_RIGHT)
			continue;

		if (html_box_stacks_in_place(c)) {
			bool taken;

			if (stack_oom || html_box_stack_path_clear(c) == false) {
				taken = false;
			} else if (oof_only) {
				taken = true;
			} else if (stacking) {
				taken = false;
				for (j = 0; j < nstacked; j++)
					if (stacked[j].b == c) {
						taken = true;
						break;
					}
			} else {
				/* mirror of the painter: the stacking root
				 * above collected it through us */
				taken = true;
			}
			if (taken)
				continue;
		}

		if (html_box_hoists(c)) {
			bool hoisted;

			if (stack_oom) {
				hoisted = false;
			} else if (oof_only) {
				hoisted = true;
			} else if (stacking) {
				/* mirror of the painter: a fixed child our
				 * passes refused belongs to an ancestor's
				 * hunt, not to the in-flow leg */
				hoisted = box_fixedc == false &&
					html->nsk_nfixed != 0 &&
					html_box_fixed_pos(c);
				for (j = 0; j < nstacked; j++)
					if (stacked[j].b == c) {
						hoisted = true;
						break;
					}
			} else {
				hoisted = true;
			}
			if (hoisted)
				continue;
		}

		r = html_hit_box(html, c, x, y);
		if (r != NULL) {
			free(stacked);
			return r;
		}
	}

	/* Reverse of pass 0: negative z, least negative first. */
	for (i = nstacked - 1; i >= 0; i--) {
		if (stacked[i].z >= 0)
			continue;
		r = html_hit_box(html, stacked[i].b, x, y);
		if (r != NULL) {
			free(stacked);
			return r;
		}
	}

	free(stacked);
	return NULL;
}

/* The style that governs a box's own hit acceptance.
 *
 * Anonymous boxes -- inline containers, text boxes, the wrappers box
 * construction inserts -- carry no style of their own. Both gates below
 * inherit, so the answer is the nearest styled ancestor's; reading NULL as
 * "no gate applies" accepts exactly the boxes that should be invisible to
 * the pointer.
 *
 * That is what let a click through a hidden overlay. The vetka game keeps
 * three stacked `.Message` panels and shows one at a time by toggling
 * `visibility: hidden`; the topmost in tree order is the hidden records
 * panel, so the reverse-paint walk tried it first, descended past its hidden
 * card (correctly -- a descendant may turn visibility back on) and accepted
 * an anonymous inline container inside it. The hit "landed" on a box with no
 * node, every styled ancestor on the way back was hidden and contributed
 * nothing, and the whole click folded up as the outer panel with no gadget:
 * the record-name field could not be focused or typed into.
 */
static const css_computed_style *html_hit_gate_style(const struct box *b)
{
	while (b != NULL && b->style == NULL) {
		b = b->parent;
	}

	return (b != NULL) ? b->style : NULL;
}


/* One box: its content (via the passes above) sits over its own background,
 * so children are asked first and the box itself accepts only a physical hit.
 *
 * visibility:hidden and pointer-events:none remove the BOX from hit testing
 * but not its subtree -- both can be overridden back on a descendant -- so
 * they gate acceptance, never descent. opacity:0 stays hittable: that is the
 * spec, and pages build invisible click-catchers out of exactly that.
 */
static struct box *html_hit_box(const html_content *html, struct box *b,
		int x, int y);

/* The boxes an inline element wraps are its SIBLINGS: layout flattens
 * `<div class="dropdown"><a>...</a></div>` into a zero-width BOX_INLINE
 * opener, the <a>, and a BOX_INLINE_END, all three children of the same
 * inline container. box_contains_point() lets the opener stand in for that
 * whole run -- without it a padded link is dead everywhere but on its
 * glyphs -- so the opener physically covers the boxes it opened.
 *
 * That is harmless while the opener sits in the flow: the reverse in-flow
 * walk reaches the later siblings first. It is not harmless once the inline
 * is positioned, because then the opener is hit-tested from the stacked
 * pass, ABOVE the run, and answers for content it does not draw.
 *
 * board.kolibrios.org is that case. The smilies button is
 * `<div class="dropdown d-inline" style="position:relative">
 *  <a id="bbcode" data-bs-toggle="dropdown"><svg class="fa-smile"></a>...`,
 * and every click on the smiley landed on the wrapper DIV. Bootstrap's
 * delegated handler walks target.parentNode looking for the toggle, and the
 * toggle is the wrapper's CHILD, so the walk never met it: the button did
 * nothing at all.
 *
 * So before an opener accepts the point, the run it opened is offered it,
 * last box first -- the paint order of the content it stands in for.
 */
static struct box *html_hit_inline_run(const html_content *html,
		struct box *b, int x, int y)
{
	struct box *end;
	struct box *c;
	struct box *last = NULL;
	struct box *r;

	if (b->type != BOX_INLINE) {
		return NULL;
	}

	end = b->inline_end;
	if (end == NULL) {
		return NULL;
	}

	for (c = b->next; c != NULL && c != end; c = c->next) {
		last = c;
	}

	for (c = last; c != NULL && c != b; c = c->prev) {
		r = html_hit_box(html, c, x, y);
		if (r != NULL) {
			extern bool nsk_hit_trace;
			extern void nsk_log(const char *);
			static int budget = 40;

			if (nsk_hit_trace && budget > 0) {
				char lb[128];

				budget--;
				snprintf(lb, sizeof lb,
					"HITRUN opener=%p -> run box=%p\n",
					(void *) b, (void *) r);
				nsk_log(lb);
			}
			return r;
		}
	}

	return NULL;
}

static struct box *html_hit_box(const html_content *html, struct box *b,
		int x, int y)
{
	int ox, oy;
	int px, py;
	bool phys = false;
	struct box *r;

	/* The painter puts a fixed box back on the viewport
	 * (html_redraw_stacked_ent()); the point has to make the same trip,
	 * for this box and for everything below it. The offset is kept in
	 * target px, and this walk works in document px. */
	if (html->nsk_nfixed != 0 && html_box_fixed_pos(b) &&
			html_box_fixed_outermost(b)) {
		float k = (html->fixed_scale > 0.0f) ? html->fixed_scale : 1.0f;

		x -= (int) (html->fixed_ox / k);
		y -= (int) (html->fixed_oy / k);
	}

	/* Same trip for a stuck box: the paint moved it and everything below
	 * it off the flow position box_coords() reports. */
	if (b->sticky_dy != 0) {
		y -= b->sticky_dy;
	}

	px = x;
	py = y;

	/* A box painted through `transform: scale()` is not where layout put
	 * it; map the point back with the same helper the painter uses. */
	if ((b->flags & SCALED_HIT) != 0) {
		html_hit_untransform_point(html, b, &px, &py);
	}

	box_coords(b, &ox, &oy);

	if (!box_contains_point(&html->unit_len_ctx, b, px - ox, py - oy,
				&phys)) {
		return NULL;
	}

	r = html_hit_children(html, b, x, y);
	if (r != NULL) {
		return r;
	}

	if (!phys) {
		return NULL;
	}

	r = html_hit_inline_run(html, b, x, y);
	if (r != NULL) {
		return r;
	}

	{
		const css_computed_style *gate = html_hit_gate_style(b);

		if (gate != NULL) {
			if (css_computed_visibility(gate) ==
					CSS_VISIBILITY_HIDDEN) {
				return NULL;
			}
			if (css_computed_pointer_events(gate) ==
					CSS_POINTER_EVENTS_NONE) {
				return NULL;
			}
		}
	}

	/* A borrowed stacking level is a painting compromise; it must not make
	 * a box that paints nothing swallow the pointer. */
	if (html_box_hit_phantom(b)) {
		return NULL;
	}

	return b;
}

/* exported interface documented in html/private.h */
struct box *html_hit_test_box(const html_content *html, int x, int y)
{
	if (html->layout == NULL) {
		return NULL;
	}

	return html_hit_box(html, html->layout, x, y);
}

/**
 * Recursively draw a box.
 *
 * \param  html	     html content
 * \param  box	     box to draw
 * \param  x_parent  coordinate of parent box
 * \param  y_parent  coordinate of parent box
 * \param  clip      clip rectangle
 * \param  scale     scale for redraw
 * \param  current_background_color  background colour under this box
 * \param  ctx	     current redraw context
 * \return true if successful, false otherwise
 *
 * x, y, clip_[xy][01] are in target coordinates.
 */

static bool html_redraw_box_impl(const html_content *html, struct box *box,
		int x_parent, int y_parent,
		const struct rect *clip, const float scale,
		colour current_background_color,
		const struct redraw_context *ctx);

/* exported interface documented in html/private.h */
void html_hit_untransform_point(const html_content *html, struct box *box,
		int *x, int *y)
{
	float k, bx, by;
	int gx, gy;

	if (box == NULL) {
		return;
	}

	/* Outermost scale first: each origin is expressed in untransformed
	 * document coordinates, so the inverses compose in the same order the
	 * scales themselves do. */
	html_hit_untransform_point(html, box->parent, x, y);

	box_coords(box, &gx, &gy);

	if (html_transform_scale_origin(html, box, gx - box->x, gy - box->y,
			&k, &bx, &by) && k != 0.0f) {
		*x = (int) (bx + ((float) *x - bx) / k);
		*y = (int) (by + ((float) *y - by) / k);
	}
}

/** Largest box this is willing to turn through an off-screen layer, in device
 * pixels. The raster is drawn TWICE (nsk_offscreen_raster() recovers the
 * alpha from the difference) and it is not cached, so the cost falls on every
 * repaint -- which is right for the arrows, badges, close crosses and
 * vertical sidebar labels that are what a page actually rotates, and not
 * worth paying for a hero panel. Over this, the box paints unturned, as it
 * did before any of this existed. */
#define NSK_TURN_LAYER_MAX_PIXELS (512 * 512)


/**
 * How a box's quarter turn and mirrors are going to be painted.
 */
enum html_turn_mode {
	HTML_TURN_NONE,		/**< nothing to do */
	HTML_TURN_INNER,	/**< the painter that composites the box's one
				 *   piece of content applies the permutation
				 *   itself, on a raster it caches */
	HTML_TURN_FLIP,		/**< a mirror of a box that is nothing but
				 *   borders and a flat fill: an exchange of
				 *   its edges, no raster at all */
	HTML_TURN_LAYER		/**< everything else: the whole subtree
				 *   through an off-screen layer */
};


/**
 * Has this box nothing in it but its own decoration?
 *
 * The cheap paths below rewrite a box's own edges or hand its single content
 * to a compositor; neither can reach a child, a text run or a list marker.
 */
static bool html_box_has_effects(const struct box *box);

static bool html_box_is_bare(const struct box *box)
{
	return box->children == NULL && box->float_children == NULL &&
			box->list_marker == NULL && box->text == NULL;
}


/**
 * Decide how a box's transform permutation is painted, if at all.
 *
 * Only the permutations are acted on: quarter turns and mirrors are
 * rearrangements of the raster, exact and free of resampling, which is why
 * they are worth having at all when nothing else in the transform list is.
 * An even turn is TWO mirrors, and mirrors compose with the ones a negative
 * scale() asked for -- so `rotate(180deg) scaleX(-1)` comes out as a single
 * vertical mirror, and `rotate(180deg)` written by an animation library as
 * `matrix(-1,0,0,-1,0,0)` comes out the same as the one written by hand.
 *
 * \param box    box to inspect
 * \param turns  updated with the quarter turns clockwise still to apply
 * \param mx     updated with whether the box is mirrored horizontally
 * \param my     updated with whether it is mirrored vertically
 * \return which path paints it
 */
static enum html_turn_mode html_box_turn_mode(struct box *box,
		int *turns, bool *mx, bool *my)
{
	bool fx = false, fy = false;
	int t;

	*turns = 0;
	*mx = *my = false;

	/* Text and anonymous boxes borrow their parent's computed style, so
	 * they would apply the same transform a second time. */
	if (box->style == NULL || box->type == BOX_TEXT ||
	    (box->parent != NULL && box->style == box->parent->style))
		return HTML_TURN_NONE;

	/* Through the box, not the style: inside a layer this is the SAME box
	 * again, and reading the style directly would build another layer for
	 * it, and another, until the stack ran out. */
	t = html_box_quarter_turns(box);
	html_box_flips(box, &fx, &fy);

	/* `writing-mode: vertical-rl` / `vertical-lr`. Layout laid the line
	 * out along the horizontal and exchanged the box's axes afterwards
	 * (see layout_box_is_vertical()); the quarter turn that makes that
	 * true of the pixels is this one, and it composes with whatever the
	 * sheet asked for on top. mspaintmeme.com's rail label adds
	 * `rotate(180deg)`, and a turn plus a half turn is the three-quarter
	 * turn that reads bottom-to-top. */
	if (box != html_turn_outer && (box->flags & VERTICAL_WM) != 0)
		t += 1;

	if ((t & 1) == 0) {
		*mx = (t == 2) != fx;
		*my = (t == 2) != fy;
	} else {
		*turns = t;
		*mx = fx;
		*my = fy;
	}

	/* A clip-path or a mask needs the whole subtree as one layer, turned
	 * or not (html_apply_box_effects, run on the raster). Inside that
	 * layer the same box comes round again, and it must paint plainly
	 * there, or it would open another layer, and another, until memory
	 * ran out. */
	if (box != html_turn_outer && html_box_has_effects(box))
		return HTML_TURN_LAYER;

	if (*turns == 0 && !*mx && !*my)
		return HTML_TURN_NONE;

	/* A sideways box has its two axes exchanged, which only the layer can
	 * express: the cheap paths below all paint into the box's own
	 * rectangle. */
	if ((box->flags & VERTICAL_WM) != 0)
		return HTML_TURN_LAYER;

	if (html_box_is_bare(box) && box->gradient == NULL) {
		bool square = box->width + box->padding[LEFT] +
				box->padding[RIGHT] ==
			      box->height + box->padding[TOP] +
				box->padding[BOTTOM];

		/* A replaced object, a background image or a mask: each is
		 * already composited off-screen for opacity and blending, and
		 * the permutation rides along on the cached result. A quarter
		 * turn of a box that is not square would lose the corners
		 * that fall outside it, so that goes through a layer. */
		if (box->object != NULL && box->background == NULL &&
		    content_get_type(box->object) != CONTENT_HTML)
			return (*turns == 0 || square) ?
					HTML_TURN_INNER : HTML_TURN_LAYER;

		if (box->object == NULL &&
		    (box->background != NULL || box->mask != NULL))
			return (*turns == 0 || square) ?
					HTML_TURN_INNER : HTML_TURN_LAYER;

		/* Nothing but borders, a flat fill and rounded corners. A
		 * mirror of that is a rearrangement of four numbers -- which
		 * is the whole of the commonest rotation on the web: a CSS
		 * triangle, built out of borders on a zero-sized box, turned
		 * to point the other way. A box-shadow is cast from offsets
		 * this does not touch, so one with a shadow takes the layer. */
		if (box->object == NULL && box->background == NULL &&
		    box->mask == NULL && *turns == 0 &&
		    css_computed_box_shadow(box->style) == 0)
			return HTML_TURN_FLIP;
	}

	return HTML_TURN_LAYER;
}


/* Painting a subtree into an off-screen layer re-enters html_redraw_box() for
 * the same box, with the surface swapped underneath it. */
struct html_turn_ctx {
	const html_content *html;
	struct box *box;
	int xp, yp;
	float scale;
	colour background;
};

static void html_turn_layer_draw(const struct redraw_context *ctx, void *pw,
		int width, int height)
{
	struct html_turn_ctx *t = pw;
	struct rect clip = { 0, 0, width, height };
	bool sideways = (t->box->flags & VERTICAL_WM) != 0;

	/* A sideways box holds the size the FLOW sees, which is the size its
	 * line was laid out at with the two axes exchanged. Put them back for
	 * the duration of the raster: the subtree's own coordinates were
	 * settled in that frame, and the quarter turn below returns the
	 * result to the flow's. */
	if (sideways) {
		int t2 = t->box->width;
		t->box->width = t->box->height;
		t->box->height = t2;
	}

	nsk_pin_layer++;	/* layer coordinates are not the window's */
	html_redraw_box(t->html, t->box, t->xp, t->yp, &clip, t->scale,
			t->background, ctx);
	nsk_pin_layer--;

	if (sideways) {
		int t2 = t->box->width;
		t->box->width = t->box->height;
		t->box->height = t2;
	}
}


/**
 * Paint a box's whole subtree through an off-screen layer, permuted.
 *
 * This is the only way to turn anything that is not a single image: text,
 * borders and children have no compositor of their own to hand a permutation
 * to. The layer is rasterised at 1:1 -- the page's own painters antialias
 * already, so supersampling it would be paying several times over for
 * nothing -- and then rotated and mirrored, which for a quarter turn is a
 * permutation of the pixels and costs no sharpness.
 *
 * A quarter turn takes the box's width into its height, so the layer is the
 * square that holds the border box either way round, centred on it; that is
 * where a rotation about the box's centre puts the result, and it is why
 * nothing is lost when the box is not square.
 *
 * \return true if the layer was painted (or deliberately skipped as
 *         off-screen); false to fall back to painting the box in place, which
 *         is what a box too large for a layer gets
 */

/* ===================================================================== */
/* CSS Masking 1: clip-path and mask-image on HTML boxes.
 *
 * Both are element-level effects: the whole subtree is painted, then
 * shown through a coverage. That is exactly the shape of the turn layer
 * path (html_redraw_box_layer): the subtree goes to an offscreen bitmap and
 * the bitmap is plotted back. A masked or clipped box takes that path
 * with no rotation, and between the raster and the plot the bitmap's alpha
 * is multiplied by a coverage built here:
 *
 *   clip-path   the <basic-shape> (or geometry box) rasterised through
 *               plutovg -- analytic coverage, so a circle's edge is smooth
 *               at any size -- against its reference box (section 5.1);
 *   mask-image  every layer painted into its own offscreen through the
 *               background-image machinery (gradients, and the fetched
 *               image of the first url() layer), read as alpha or
 *               luminance per mask-mode, and composited top-down per
 *               mask-composite (section 7.5) -- the first layer is the
 *               top-most, so the last is painted first.
 *
 * The bare-box url() case -- the masked icon idiom -- keeps its own cached
 * path (html_redraw_box_mask): it is far cheaper and is what every icon
 * font replacement hits.
 */

#include "kolibrios/plutovg/plutovg.h"

/* The layer's geometry in device pixels: border box at (0,0), size bw x bh,
 * border and padding widths on each side, margins outside. */
struct html_effect_geom {
	int ox, oy;		/* the border box's origin in the layer */
	int bw, bh;
	int border[4];		/* TOP RIGHT BOTTOM LEFT */
	int padding[4];
	int margin[4];
	float scale;
};

/**
 * Does the first mask layer's mask-size resolve to "fit inside the box"?
 *
 * `contain`, the initial `auto`, and `100%` (alone or with `auto` / `100%`)
 * are what the cached bare-box path reproduces; anything else -- a length,
 * `cover`, a percentage other than 100 -- is not.
 */
static bool html_mask_size_is_fit(const css_computed_mask *m)
{
	const css_mask_size_item *s;

	if (m->n_size == 0)
		return true;
	s = &m->size[0];
	switch (s->type) {
	case CSS_BACKGROUND_SIZE_CONTAIN:
	case CSS_BACKGROUND_SIZE_AUTO:
		return true;
	case CSS_BACKGROUND_SIZE_DIMS:
		if (s->a < 0 && s->b < 0)
			return true;
		if (s->a == INTTOFIX(100) && s->ua == CSS_UNIT_PCT &&
		    (s->b < 0 || (s->b == INTTOFIX(100) &&
				  s->ub == CSS_UNIT_PCT)))
			return true;
		return false;
	default:
		return false;
	}
}

static bool html_box_has_effects(const struct box *box)
{
	const css_computed_mask *m;
	unsigned int i;

	/* web.telegram.org, 2026-09-13: a click on a file icon blurred the
	 * composer, the paint-time flush re-boxed it, and this paint then
	 * read clip-path through a freed style ("Robo" in eax). Name the box
	 * and paint it as plain rather than fault. */
	if (box_style_sound(box, box->style, "paint") == false)
		return false;

	if (css_computed_clip_path_get(box->style) != NULL)
		return true;

	m = css_computed_mask_get(box->style);
	if (m == NULL || m->n_image == 0 || box->n_mask_layers == 0)
		return false;

	/* One url() mask on a bare box: the cached inner path draws it --
	 * but only when what it draws is what the style asks for. That path
	 * fits the image inside the box and centres it, which is `contain`
	 * (and `100%` of a box shaped like its icon); a mask-size that names
	 * a length, or `cover`, needs the real mask-size / mask-position
	 * arithmetic of the layer path. willy.radio's buttons and live panel
	 * are edged by 24px pseudo-elements masked with a 24x88 SVG at
	 * `mask-size: 24px; mask-position: bottom`: fitted by aspect into
	 * 24x48 the slab came out 12px wide, centred, leaving a 6px hole
	 * between it and the button. */
	if (html_box_is_bare(box) && m->n_image == 1 &&
	    box->mask_layers[0].gradient == NULL &&
	    html_mask_size_is_fit(m))
		return false;

	for (i = 0; i < box->n_mask_layers; i++) {
		if (box->mask_layers[i].gradient != NULL)
			return true;
		if (i == 0 && box->mask != NULL &&
		    content_get_status(box->mask) == CONTENT_STATUS_DONE)
			return true;
	}

	return false;
}

/**
 * A <geometry-box> as a rectangle in layer coordinates.
 */
static void html_effect_ref_box(const struct html_effect_geom *g, uint8_t box,
		int *x, int *y, int *w, int *h)
{
	switch (box) {
	case CSS_MASK_BOX_CONTENT:
		*x = g->border[LEFT] + g->padding[LEFT];
		*y = g->border[TOP] + g->padding[TOP];
		*w = g->bw - *x - g->border[RIGHT] - g->padding[RIGHT];
		*h = g->bh - *y - g->border[BOTTOM] - g->padding[BOTTOM];
		break;
	case CSS_MASK_BOX_PADDING:
		*x = g->border[LEFT];
		*y = g->border[TOP];
		*w = g->bw - g->border[LEFT] - g->border[RIGHT];
		*h = g->bh - g->border[TOP] - g->border[BOTTOM];
		break;
	case CSS_MASK_BOX_MARGIN:
		*x = -g->margin[LEFT];
		*y = -g->margin[TOP];
		*w = g->bw + g->margin[LEFT] + g->margin[RIGHT];
		*h = g->bh + g->margin[TOP] + g->margin[BOTTOM];
		break;
	default:
		*x = 0;
		*y = 0;
		*w = g->bw;
		*h = g->bh;
		break;
	}
	*x += g->ox;
	*y += g->oy;
	if (*w < 0) *w = 0;
	if (*h < 0) *h = 0;
}

/** A shape length against its basis, in layer pixels. */
static float html_effect_len(const css_computed_style *style,
		const css_unit_ctx *unit_len_ctx, float scale,
		css_fixed v, uint8_t unit, int basis)
{
	if (unit == CSS_UNIT_PCT)
		return FIXTOFLT(v) * basis / 100.0f;
	return FIXTOFLT(nscss_len2fx_pct(style, unit_len_ctx, v,
			(css_unit) unit, 0)) * scale;
}

/** Append a rounded rectangle (per-corner elliptical radii) to the canvas. */
static void html_effect_round_rect(plutovg_canvas_t *cv, float x, float y,
		float w, float h, const float r[8])
{
	const float k = 1.0f - 0.5523f;
	float tlh = r[0], tlv = r[1], trh = r[2], trv = r[3];
	float brh = r[4], brv = r[5], blh = r[6], blv = r[7];
	float f;

	/* CSS Backgrounds 3 section 5.5: scale every radius down by the same
	 * factor if any pair overlaps. */
	f = 1.0f;
	if (tlh + trh > w && w > 0) f = fminf(f, w / (tlh + trh));
	if (blh + brh > w && w > 0) f = fminf(f, w / (blh + brh));
	if (tlv + blv > h && h > 0) f = fminf(f, h / (tlv + blv));
	if (trv + brv > h && h > 0) f = fminf(f, h / (trv + brv));
	tlh *= f; tlv *= f; trh *= f; trv *= f;
	brh *= f; brv *= f; blh *= f; blv *= f;

	plutovg_canvas_move_to(cv, x + tlh, y);
	plutovg_canvas_line_to(cv, x + w - trh, y);
	if (trh > 0 && trv > 0)
		plutovg_canvas_cubic_to(cv, x + w - trh * k, y,
				x + w, y + trv * k, x + w, y + trv);
	plutovg_canvas_line_to(cv, x + w, y + h - brv);
	if (brh > 0 && brv > 0)
		plutovg_canvas_cubic_to(cv, x + w, y + h - brv * k,
				x + w - brh * k, y + h, x + w - brh, y + h);
	plutovg_canvas_line_to(cv, x + blh, y + h);
	if (blh > 0 && blv > 0)
		plutovg_canvas_cubic_to(cv, x + blh * k, y + h,
				x, y + h - blv * k, x, y + h - blv);
	plutovg_canvas_line_to(cv, x, y + tlv);
	if (tlh > 0 && tlv > 0)
		plutovg_canvas_cubic_to(cv, x, y + tlv * k,
				x + tlh * k, y, x + tlh, y);
	plutovg_canvas_close_path(cv);
}

/**
 * Rasterise the box's clip-path into `cov` (one byte per layer pixel).
 *
 * \return true if a shape was drawn, false to leave the coverage alone
 */
static bool html_clip_path_coverage(const struct box *box,
		const css_unit_ctx *unit_len_ctx,
		const struct html_effect_geom *g, uint8_t *cov, int lw, int lh)
{
	const css_computed_style *style = box->style;
	const css_computed_clip_path *cp = css_computed_clip_path_get(style);
	plutovg_surface_t *surface;
	plutovg_canvas_t *cv;
	int rx, ry, rw, rh;
	const unsigned char *data;
	int x, y;
	bool drawn = true;

	if (cp == NULL)
		return false;

	if (cp->type == CSS_CLIP_PATH_URI)
		return false;	/* an SVG <clipPath>: not resolved here */

	surface = plutovg_surface_create(lw, lh);
	if (surface == NULL)
		return false;
	cv = plutovg_canvas_create(surface);
	if (cv == NULL) {
		plutovg_surface_destroy(surface);
		return false;
	}

	/* Default reference box: border-box for HTML elements (section
	 * 5.1); a box keyword alone clips to that box. */
	html_effect_ref_box(g, cp->box == CSS_MASK_BOX_NONE ?
			CSS_MASK_BOX_BORDER : cp->box, &rx, &ry, &rw, &rh);

	plutovg_canvas_set_rgba(cv, 1.0f, 1.0f, 1.0f, 1.0f);
	plutovg_canvas_set_fill_rule(cv, cp->fill_rule == CSS_CLIP_FILL_EVENODD ?
			PLUTOVG_FILL_RULE_EVEN_ODD : PLUTOVG_FILL_RULE_NON_ZERO);

#define L(idx, basis) html_effect_len(style, unit_len_ctx, g->scale, \
		cp->v[idx], cp->u[idx], basis)

	switch (cp->type) {
	case CSS_CLIP_PATH_BOX:
		plutovg_canvas_rect(cv, (float) rx, (float) ry, (float) rw,
				(float) rh);
		plutovg_canvas_fill(cv);
		break;

	case CSS_CLIP_PATH_INSET:
	{
		/* insets: top right bottom left, then the radii */
		float t = L(0, rh), r = L(1, rw), b = L(2, rh), l = L(3, rw);
		float rad[8];
		int i;

		for (i = 0; i < 4; i++) {
			rad[2 * i] = L(4 + 2 * i, rw);
			rad[2 * i + 1] = L(5 + 2 * i, rh);
		}
		html_effect_round_rect(cv, rx + l, ry + t, rw - l - r, rh - t - b,
				rad);
		plutovg_canvas_fill(cv);
		break;
	}

	case CSS_CLIP_PATH_CIRCLE:
	case CSS_CLIP_PATH_ELLIPSE:
	{
		int pi = (cp->type == CSS_CLIP_PATH_CIRCLE) ? 1 : 2;
		float cx = rx + L(pi, rw), cy = ry + L(pi + 1, rh);
		float radx, rady;
		float dl = cx - rx, dr = rx + rw - cx;
		float dt = cy - ry, db = ry + rh - cy;

		if (cp->type == CSS_CLIP_PATH_CIRCLE) {
			if (cp->radius_kind[0] == CSS_CLIP_RADIUS_LENGTH) {
				/* Percentages resolve against
				 * sqrt(w^2 + h^2) / sqrt(2) (Shapes 1 5.1). */
				float basis = sqrtf((float) rw * rw +
						(float) rh * rh) / 1.41421356f;
				radx = (cp->u[0] == CSS_UNIT_PCT) ?
					FIXTOFLT(cp->v[0]) * basis / 100.0f :
					L(0, 0);
			} else if (cp->radius_kind[0] ==
					CSS_CLIP_RADIUS_CLOSEST_SIDE) {
				radx = fminf(fminf(dl, dr), fminf(dt, db));
			} else {
				radx = fmaxf(fmaxf(dl, dr), fmaxf(dt, db));
			}
			rady = radx;
		} else {
			if (cp->radius_kind[0] == CSS_CLIP_RADIUS_LENGTH)
				radx = L(0, rw);
			else if (cp->radius_kind[0] == CSS_CLIP_RADIUS_CLOSEST_SIDE)
				radx = fminf(dl, dr);
			else
				radx = fmaxf(dl, dr);
			if (cp->radius_kind[1] == CSS_CLIP_RADIUS_LENGTH)
				rady = L(1, rh);
			else if (cp->radius_kind[1] == CSS_CLIP_RADIUS_CLOSEST_SIDE)
				rady = fminf(dt, db);
			else
				rady = fmaxf(dt, db);
		}
		if (radx > 0 && rady > 0) {
			plutovg_canvas_ellipse(cv, cx, cy, radx, rady);
			plutovg_canvas_fill(cv);
		}
		break;
	}

	case CSS_CLIP_PATH_POLYGON:
	{
		int i;

		for (i = 0; i + 1 < cp->n; i += 2) {
			float px = rx + L(i, rw), py = ry + L(i + 1, rh);

			if (i == 0)
				plutovg_canvas_move_to(cv, px, py);
			else
				plutovg_canvas_line_to(cv, px, py);
		}
		plutovg_canvas_close_path(cv);
		plutovg_canvas_fill(cv);
		break;
	}

	case CSS_CLIP_PATH_PATH:
	{
		plutovg_path_t *path = plutovg_path_create();

		if (path != NULL && cp->uri != NULL &&
		    plutovg_path_parse(path, lwc_string_data(cp->uri),
				(int) lwc_string_length(cp->uri))) {
			/* Path data is in the reference box's px, at the
			 * layer's scale. */
			plutovg_canvas_translate(cv, (float) rx, (float) ry);
			plutovg_canvas_scale(cv, g->scale, g->scale);
			plutovg_canvas_fill_path(cv, path);
			plutovg_canvas_reset_matrix(cv);
		}
		if (path != NULL)
			plutovg_path_destroy(path);
		break;
	}

	default:
		drawn = false;
		break;
	}
#undef L

	if (drawn) {
		data = plutovg_surface_get_data(surface);
		for (y = 0; y < lh; y++) {
			const unsigned char *row = data + (size_t) y * lw * 4;

			for (x = 0; x < lw; x++)
				cov[(size_t) y * lw + x] = row[x * 4 + 3];
		}
	}

	plutovg_canvas_destroy(cv);
	plutovg_surface_destroy(surface);

	return drawn;
}

/* One mask layer's painting job, for the 1:1 offscreen raster: everything
 * here is in layer pixels, so the raster must not supersample. */
struct html_mask_layer_ctx {
	const struct box *box;
	const css_unit_ctx *unit_len_ctx;
	void *gradient;
	struct hlcache_handle *image;
	int ox, oy, ow, oh;		/* mask-origin box in layer px */
	int cx, cy, cw, ch;		/* mask-clip box */
	float scale;
	uint8_t size_type;
	css_fixed size_a, size_b;
	uint8_t size_ua, size_ub;
	css_fixed pos_a, pos_b;
	uint8_t pos_ua, pos_ub;
	uint8_t repeat;
};

static void html_mask_layer_draw(const struct redraw_context *ctx, void *pw,
		int width, int height)
{
	struct html_mask_layer_ctx *m = pw;
	struct rect clip = { m->cx, m->cy, m->cx + m->cw, m->cy + m->ch };
	bool rep_x = (m->repeat == CSS_BACKGROUND_REPEAT_REPEAT ||
			m->repeat == CSS_BACKGROUND_REPEAT_REPEAT_X);
	bool rep_y = (m->repeat == CSS_BACKGROUND_REPEAT_REPEAT ||
			m->repeat == CSS_BACKGROUND_REPEAT_REPEAT_Y);

	if (clip.x0 < 0) clip.x0 = 0;
	if (clip.y0 < 0) clip.y0 = 0;
	if (clip.x1 > width) clip.x1 = width;
	if (clip.y1 > height) clip.y1 = height;
	if (clip.x0 >= clip.x1 || clip.y0 >= clip.y1)
		return;
	if (ctx->plot->clip(ctx, &clip) != NSERROR_OK)
		return;

	if (m->gradient != NULL) {
		int gx = 0, gy = 0, gw = m->ow, gh = m->oh;

		html_gradient_tile(m->box->style, m->size_type,
				m->size_a, m->size_ua, m->size_b, m->size_ub,
				m->pos_a, m->pos_ua, m->pos_b, m->pos_ub,
				rep_x, rep_y,
				(int) (m->ow / m->scale), (int) (m->oh / m->scale),
				m->unit_len_ctx, &gx, &gy, &gw, &gh);
		nsk_gradient_plot(ctx, m->gradient,
				m->ox + (int) (gx * m->scale),
				m->oy + (int) (gy * m->scale),
				(int) (gw * m->scale), (int) (gh * m->scale),
				m->scale, 0xffffff, &clip);
		return;
	}

	if (m->image != NULL) {
		struct content_redraw_data data;
		int iw = content_get_width(m->image);
		int ih = content_get_height(m->image);
		int used_w, used_h;

		if (content_get_no_intrinsic_dims(m->image) && m->ow > 0 &&
				m->oh > 0) {
			content_reformat(m->image, false,
					(int) (m->ow / m->scale),
					(int) (m->oh / m->scale));
			iw = content_get_width(m->image);
			ih = content_get_height(m->image);
		}
		if (iw <= 0 || ih <= 0)
			return;

		/* mask-size, CSS Backgrounds 3 section 3.9 */
		used_w = (int) (iw * m->scale);
		used_h = (int) (ih * m->scale);
		switch (m->size_type) {
		case CSS_BACKGROUND_SIZE_COVER:
		case CSS_BACKGROUND_SIZE_CONTAIN:
		{
			bool cover = (m->size_type == CSS_BACKGROUND_SIZE_COVER);
			long by_w = (long) m->ow * ih / iw;

			if ((by_w >= m->oh) == cover) {
				used_w = m->ow;
				used_h = (int) by_w;
			} else {
				used_h = m->oh;
				used_w = (int) ((long) m->oh * iw / ih);
			}
			break;
		}
		case CSS_BACKGROUND_SIZE_DIMS:
		{
			int sw = m->size_a < 0 ? -1 : (int) html_effect_len(
					m->box->style, m->unit_len_ctx, m->scale,
					m->size_a, m->size_ua, m->ow);
			int sh = m->size_b < 0 ? -1 : (int) html_effect_len(
					m->box->style, m->unit_len_ctx, m->scale,
					m->size_b, m->size_ub, m->oh);

			if (sw >= 0 && sh >= 0) {
				used_w = sw; used_h = sh;
			} else if (sw >= 0) {
				used_w = sw; used_h = (int) ((long) sw * ih / iw);
			} else if (sh >= 0) {
				used_h = sh; used_w = (int) ((long) sh * iw / ih);
			}
			break;
		}
		default:
			break;
		}
		if (used_w < 1) used_w = 1;
		if (used_h < 1) used_h = 1;

		memset(&data, 0, sizeof(data));
		data.x = m->ox + (int) html_effect_len(m->box->style,
				m->unit_len_ctx, m->scale, m->pos_a, m->pos_ua,
				m->ow - used_w);
		data.y = m->oy + (int) html_effect_len(m->box->style,
				m->unit_len_ctx, m->scale, m->pos_b, m->pos_ub,
				m->oh - used_h);
		data.width = used_w;
		data.height = used_h;
		data.background_colour = 0xffffff;
		data.scale = (float) used_w / iw;
		data.repeat_x = rep_x;
		data.repeat_y = rep_y;
		content_redraw(m->image, &data, &clip, ctx);
	}
}

/**
 * Build the mask coverage of the box into `cov`.
 *
 * \return true if any layer painted, false to leave the coverage alone
 */
static bool html_mask_coverage(const struct box *box,
		const css_unit_ctx *unit_len_ctx,
		const struct html_effect_geom *g, uint8_t *cov, int lw, int lh)
{
	const css_computed_mask *m = css_computed_mask_get(box->style);
	uint8_t *layer_cov;
	bool any = false;
	int i;

	if (m == NULL || m->n_image == 0 || box->n_mask_layers == 0)
		return false;

	layer_cov = malloc((size_t) lw * lh);
	if (layer_cov == NULL)
		return false;

	/* Last layer first: it is the bottom of the stack. */
	for (i = (int) m->n_image - 1; i >= 0; i--) {
		struct html_mask_layer_ctx lc;
		struct bitmap *bm;
		uint8_t *buffer;
		int stride_words, x, y;
		uint8_t mode, composite, clip_box, origin_box;

		if ((unsigned int) i >= box->n_mask_layers)
			continue;

		memset(&lc, 0, sizeof(lc));
		lc.box = box;
		lc.unit_len_ctx = unit_len_ctx;
		lc.scale = g->scale;
		lc.gradient = box->mask_layers[i].gradient;
		lc.image = (i == 0 && lc.gradient == NULL &&
				m->image[0].type == CSS_BACKGROUND_IMAGE_IMAGE &&
				box->mask != NULL &&
				content_get_status(box->mask) ==
					CONTENT_STATUS_DONE) ? box->mask : NULL;
		if (lc.gradient == NULL && lc.image == NULL)
			continue;

		/* The shorter lists repeat to mask-image's length. */
#define AT(list, n, dflt) ((m->n > 0) ? m->list[i % m->n] : (dflt))
		mode = AT(mode, n_mode, CSS_MASK_MODE_MATCH_SOURCE);
		composite = AT(composite, n_composite, CSS_MASK_COMPOSITE_ADD);
		clip_box = AT(clip, n_clip, CSS_MASK_BOX_BORDER);
		origin_box = AT(origin, n_origin, CSS_MASK_BOX_BORDER);
		lc.repeat = AT(repeat, n_repeat, CSS_BACKGROUND_REPEAT_REPEAT);
		if (m->n_size > 0) {
			const css_mask_size_item *s = &m->size[i % m->n_size];

			lc.size_type = s->type;
			lc.size_a = s->a; lc.size_b = s->b;
			lc.size_ua = s->ua; lc.size_ub = s->ub;
		} else {
			lc.size_type = CSS_BACKGROUND_SIZE_AUTO;
			lc.size_a = lc.size_b = -1;
		}
		if (m->n_position > 0) {
			const css_mask_position_item *p =
					&m->position[i % m->n_position];

			lc.pos_a = p->a; lc.pos_b = p->b;
			lc.pos_ua = p->ua; lc.pos_ub = p->ub;
		} else {
			lc.pos_ua = lc.pos_ub = CSS_UNIT_PCT;
		}
#undef AT
		html_effect_ref_box(g, origin_box, &lc.ox, &lc.oy, &lc.ow,
				&lc.oh);
		if (clip_box == CSS_MASK_BOX_NO_CLIP) {
			lc.cx = 0; lc.cy = 0; lc.cw = lw; lc.ch = lh;
		} else {
			html_effect_ref_box(g, clip_box, &lc.cx, &lc.cy,
					&lc.cw, &lc.ch);
		}

		/* 1:1, like the layer this coverage is multiplied into.
		 * nsk_offscreen_raster() supersamples: it hands the callback a
		 * surface ss times larger and box-filters it back down, so a
		 * callback has to paint at the size it is GIVEN. This one
		 * paints from `g`, which is in layer pixels, so at ss = 3 the
		 * whole mask landed in the top-left third of the surface and
		 * came back a third of the size -- speedtest.net's Download
		 * button, a gradient border drawn by the
		 * `mask-composite: exclude` idiom, was a 47x13 ring around a
		 * 140x38 button. Nothing is lost by dropping it: the coverage
		 * is only as fine as the layer it multiplies, and the
		 * gradient and image plotters antialias their own edges. */
		bm = nsk_offscreen_raster_ss(lw, lh, 1,
				html_mask_layer_draw, &lc);
		if (bm == NULL)
			continue;
		buffer = guit->bitmap->get_buffer(bm);
		stride_words = guit->bitmap->get_rowstride(bm) / 4;
		if (buffer == NULL) {
			guit->bitmap->destroy(bm);
			continue;
		}

		/* Alpha, or luminance x alpha (section 7.1: luminance uses the
		 * linear-light coefficients of the colour). */
		for (y = 0; y < lh; y++) {
			const uint32_t *row = (const uint32_t *) (const void *)
					(buffer + (size_t) y * stride_words * 4);

			for (x = 0; x < lw; x++) {
				uint32_t px = row[x];
				unsigned a = px >> 24;

				if (mode == CSS_MASK_MODE_LUMINANCE) {
					unsigned r = (px >> 16) & 0xff;
					unsigned gg = (px >> 8) & 0xff;
					unsigned b = px & 0xff;
					unsigned l = (2126 * r + 7152 * gg +
							722 * b) / 10000;

					a = a * l / 255;
				}
				layer_cov[(size_t) y * lw + x] = (uint8_t) a;
			}
		}
		guit->bitmap->destroy(bm);

		if (!any) {
			memcpy(cov, layer_cov, (size_t) lw * lh);
			any = true;
			continue;
		}

		/* This layer (source) over what is below (destination). */
		for (y = 0; y < lh; y++) {
			for (x = 0; x < lw; x++) {
				size_t k = (size_t) y * lw + x;
				unsigned s = layer_cov[k], d = cov[k], r;

				switch (composite) {
				case CSS_MASK_COMPOSITE_SUBTRACT:
					r = s * (255 - d) / 255;
					break;
				case CSS_MASK_COMPOSITE_INTERSECT:
					r = s * d / 255;
					break;
				case CSS_MASK_COMPOSITE_EXCLUDE:
					r = s + d - 2 * s * d / 255;
					break;
				default:
					r = s + d - s * d / 255;
					break;
				}
				cov[k] = (uint8_t) (r > 255 ? 255 : r);
			}
		}
	}

	free(layer_cov);

	return any;
}

/**
 * Apply the box's clip-path and mask to its painted layer.
 */
static void html_apply_box_effects(const html_content *html,
		const struct box *box, struct bitmap *bm, int lw, int lh,
		const struct html_effect_geom *g)
{
	uint8_t *cov, *cov2 = NULL;
	uint8_t *buffer;
	int stride_words, x, y;
	bool clipped, masked;

	cov = malloc((size_t) lw * lh);
	if (cov == NULL)
		return;
	memset(cov, 0, (size_t) lw * lh);

	clipped = html_clip_path_coverage(box, &html->unit_len_ctx, g, cov,
			lw, lh);

	if (css_computed_mask_get(box->style) != NULL) {
		cov2 = malloc((size_t) lw * lh);
		if (cov2 != NULL) {
			memset(cov2, 0, (size_t) lw * lh);
			masked = html_mask_coverage(box, &html->unit_len_ctx, g,
					cov2, lw, lh);
			if (masked && clipped) {
				for (y = 0; y < lw * lh; y++)
					cov[y] = (uint8_t) (cov[y] * cov2[y] / 255);
			} else if (masked) {
				memcpy(cov, cov2, (size_t) lw * lh);
				clipped = true;
			}
			free(cov2);
		}
	}

	if (!clipped) {
		free(cov);
		return;
	}

	buffer = guit->bitmap->get_buffer(bm);
	stride_words = guit->bitmap->get_rowstride(bm) / 4;
	if (buffer != NULL) {
		for (y = 0; y < lh; y++) {
			uint32_t *row = (uint32_t *) (void *)
					(buffer + (size_t) y * stride_words * 4);

			for (x = 0; x < lw; x++) {
				unsigned a = row[x] >> 24;
				unsigned c = cov[(size_t) y * lw + x];

				a = a * c / 255;
				row[x] = (row[x] & 0x00ffffff) | (a << 24);
			}
		}
		guit->bitmap->modified(bm);
	}

	free(cov);
}


static bool html_redraw_box_layer(const html_content *html, struct box *box,
		int x_parent, int y_parent, const struct rect *clip,
		float scale, colour background,
		int turns, bool mx, bool my,
		const struct redraw_context *ctx)
{
	struct html_turn_ctx tctx;
	const struct box *outer;
	struct bitmap *bm;
	/* The FLOW frame: the border box as everything outside this box sees
	 * it. */
	int x, y, bx, by, bw, bh;
	/* The LAYOUT frame: the border box the subtree was laid out in, which
	 * differs only for a sideways box, where the content's two axes are
	 * exchanged. Borders and padding stay physical -- they are not turned
	 * with the content. */
	int cw, ch;
	/* The layer, and where the box's border box sits inside it. */
	int lw, lh, lx, ly, ox, oy;
	int bl, bt, br, bb, pw, ph, cpw, cph;

	if (scale == 1.0f) {
		x = x_parent + box->x;
		y = y_parent + box->y;
		bl = box->border[LEFT].width;
		bt = box->border[TOP].width;
		br = box->border[RIGHT].width;
		bb = box->border[BOTTOM].width;
		pw = box->padding[LEFT] + box->width + box->padding[RIGHT];
		ph = box->padding[TOP] + box->height + box->padding[BOTTOM];
		cpw = box->padding[LEFT] + box->height + box->padding[RIGHT];
		cph = box->padding[TOP] + box->width + box->padding[BOTTOM];
	} else {
		x = (int) ((x_parent + box->x) * scale);
		y = (int) ((y_parent + box->y) * scale);
		bl = nsk_scaled_border(box->border[LEFT].width, scale);
		bt = nsk_scaled_border(box->border[TOP].width, scale);
		br = nsk_scaled_border(box->border[RIGHT].width, scale);
		bb = nsk_scaled_border(box->border[BOTTOM].width, scale);
		pw = (int) ((box->padding[LEFT] + box->width +
				box->padding[RIGHT]) * scale);
		ph = (int) ((box->padding[TOP] + box->height +
				box->padding[BOTTOM]) * scale);
		cpw = (int) ((box->padding[LEFT] + box->height +
				box->padding[RIGHT]) * scale);
		cph = (int) ((box->padding[TOP] + box->width +
				box->padding[BOTTOM]) * scale);
	}

	bw = bl + pw + br;
	bh = bt + ph + bb;

	if ((box->flags & VERTICAL_WM) != 0) {
		cw = bl + cpw + br;
		ch = bt + cph + bb;
	} else {
		cw = bw;
		ch = bh;
	}

	if (bw <= 0 || bh <= 0 || cw <= 0 || ch <= 0)
		return false;

	bx = x - bl;
	by = y - bt;

	/* A quarter turn takes the layout frame's width into its height, and a
	 * sideways box has already had that done to it by layout, so either
	 * way the layer is the square that holds the box whichever way round
	 * it ends up. Both frames share a centre -- that is what a rotation
	 * about the box's centre means -- so the square is centred on the
	 * FLOW box and the layout frame is centred inside the square. */
	if (turns != 0 || cw != bw || ch != bh) {
		lw = lh = (cw > ch ? cw : ch);
	} else {
		lw = cw;
		lh = ch;
	}

	ox = (lw - cw) / 2;
	oy = (lh - ch) / 2;
	lx = bx + (bw - lw) / 2;
	ly = by + (bh - lh) / 2;

	if ((long) lw * lh > NSK_TURN_LAYER_MAX_PIXELS)
		return false;

	/* Nothing of it is on screen. Say it is painted rather than falling
	 * back: the fallback would paint the box unturned, and a layer is far
	 * too dear to build for something outside the damage rectangle. */
	if (clip->x1 <= lx || clip->x0 >= lx + lw ||
	    clip->y1 <= ly || clip->y0 >= ly + lh)
		return true;

	tctx.html = html;
	tctx.box = box;
	tctx.scale = scale;
	tctx.background = background;
	/* The box's border box has to land at (ox, oy) of the layer, whose
	 * own origin is the target's (lx, ly); shift the parent origin by the
	 * difference, in the unscaled coordinates it is given in. */
	tctx.xp = x_parent + lh__round_shift((float) (ox - bx) / scale);
	tctx.yp = y_parent + lh__round_shift((float) (oy - by) / scale);

	outer = html_turn_outer;
	html_turn_outer = box;
	bm = nsk_offscreen_raster_ss(lw, lh, 1, html_turn_layer_draw, &tctx);
	html_turn_outer = outer;

	if (bm == NULL)
		return false;

	/* clip-path / mask: the layer's border box sits at (ox, oy) and is
	 * bw x bh; everything else in the geometry is scaled the same way. */
	if (html_box_has_effects(box)) {
		struct html_effect_geom g;

		g.ox = ox;
		g.oy = oy;
		g.bw = bw;
		g.bh = bh;
		g.border[TOP] = bt;
		g.border[RIGHT] = br;
		g.border[BOTTOM] = bb;
		g.border[LEFT] = bl;
		g.padding[TOP] = (int) (box->padding[TOP] * scale);
		g.padding[RIGHT] = (int) (box->padding[RIGHT] * scale);
		g.padding[BOTTOM] = (int) (box->padding[BOTTOM] * scale);
		g.padding[LEFT] = (int) (box->padding[LEFT] * scale);
		g.margin[TOP] = (int) (box->margin[TOP] * scale);
		g.margin[RIGHT] = (int) (box->margin[RIGHT] * scale);
		g.margin[BOTTOM] = (int) (box->margin[BOTTOM] * scale);
		g.margin[LEFT] = (int) (box->margin[LEFT] * scale);
		g.scale = scale;

		html_apply_box_effects(html, box, bm, lw, lh, &g);
	}

	nsk_offscreen_rotate(bm, turns);
	nsk_offscreen_flip(bm, mx, my);

	if (ctx->plot->clip(ctx, clip) == NSERROR_OK) {
		ctx->plot->bitmap(ctx, bm, lx, ly, lw, lh, background,
				BITMAPF_NONE);
	}

	/* The knockout plotter holds the pointer until it replays, so the
	 * destroy waits for the scheduler. */
	nsk_bitmap_retire(bm);

	return true;
}


/** Exchange two of a box's edges. */
static void html_turn_swap_edge(struct box *box, int a, int b)
{
	struct box_border tb = box->border[a];
	int tp = box->padding[a];

	box->border[a] = box->border[b];
	box->border[b] = tb;
	box->padding[a] = box->padding[b];
	box->padding[b] = tp;
}


/*
 * `position: sticky`.
 *
 * A sticky box lays out in flow exactly as a relative one does, and is then
 * pushed as far as its insets demand against the scrollport it lives in --
 * and no further than its containing block allows. That has to happen at
 * PAINT time: the same layout is painted at every scroll position, so there
 * is no one place in layout where the answer exists.
 *
 * Only the block axis is handled, which is what the property is used for in
 * practice: headers and toolbars stuck to the top, and the note under a chat
 * composer stuck to the bottom. A sticky first table column would want the
 * same treatment on the inline axis and does not get it.
 *
 * The scrollport is the nearest ancestor that scrolls its own overflow, or
 * the viewport. It is carried down the walk rather than looked up from the
 * box, because the walk is the only place a box's PAINTED position is known
 * -- deriving it afterwards would mean redoing every ancestor's scroll
 * offset and transform. Same shape as nsk_textclip above: a module global
 * saved and restored by html_redraw_box() around the subtree.
 *
 * chatgpt.com is the case that found this missing: its
 * "ChatGPT is AI and can make mistakes" line is
 * `{position:sticky; bottom:152px}` inside the thread's scroller, so with
 * sticky ignored it stayed at the bottom of the thread and was drawn
 * through the composer's border instead of above it.
 */
/* layout's AUTO sentinel (layout_internal.h, which is not for this file):
 * an `auto` margin or an unresolved height reads as INT_MIN, and adding one
 * to an offset underflows into nonsense. */
#define NSK_LAYOUT_AUTO INT_MIN

struct nsk_stickyport {
	bool valid;
	int y0, y1;	/**< padding box, unscaled, in the walk's coordinates */
};
static struct nsk_stickyport nsk_stickyport;

/** True for a box whose overflow makes it the scrollport of its descendants. */
static bool html_box_is_scrollport(const struct box *box)
{
	return box->style != NULL && box->parent != NULL &&
		box_used_overflow_y(box) != CSS_OVERFLOW_VISIBLE;
}

/** A used margin, with `auto` (INT_MIN) read as nothing. */
static int html_sticky_margin(const struct box *box, int side)
{
	return (box->margin[side] == NSK_LAYOUT_AUTO) ? 0 : box->margin[side];
}

/** A sticky box's insets and the two boxes they are weighed against. */
struct nsk_sticky_geom {
	bool has_top, has_bottom;
	int top, bottom;	/* the insets */
	int y0, y1;		/* its margin box, where the flow left it */
	int cb0, cb1;		/* its containing block's content box */
};

/**
 * \param y_parent  origin its padding box is measured from, unscaled
 * \return false when the box cannot stick at all
 */
static bool html_sticky_geom(const html_content *html, const struct box *box,
		int y_parent, struct nsk_sticky_geom *g)
{
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;
	int cb_h;

	if (!nsk_stickyport.valid || box->style == NULL || box->parent == NULL)
		return false;

	/* A percentage inset resolves against the containing block's height,
	 * which for an in-flow box is its parent's content box. */
	cb_h = (box->parent->height == NSK_LAYOUT_AUTO) ? 0 : box->parent->height;

	g->top = g->bottom = 0;
	g->has_top = css_computed_top(box->style, &value, &unit) !=
			CSS_TOP_AUTO;
	if (g->has_top) {
		g->top = nscss_len2px_pct(box->style, &html->unit_len_ctx,
				value, unit, cb_h);
	}

	g->has_bottom = css_computed_bottom(box->style, &value, &unit) !=
			CSS_BOTTOM_AUTO;
	if (g->has_bottom) {
		g->bottom = nscss_len2px_pct(box->style, &html->unit_len_ctx,
				value, unit, cb_h);
	}

	if (!g->has_top && !g->has_bottom)
		return false;

	/* box->y is the padding box origin, box->height the content height. */
	g->y0 = y_parent + box->y - box->border[TOP].width -
			html_sticky_margin(box, TOP);
	g->y1 = y_parent + box->y + box->padding[TOP] +
			(box->height == NSK_LAYOUT_AUTO ? 0 : box->height) +
			box->padding[BOTTOM] + box->border[BOTTOM].width +
			html_sticky_margin(box, BOTTOM);

	g->cb0 = y_parent + box->parent->padding[TOP];
	g->cb1 = g->cb0 + cb_h;
	return true;
}

/**
 * How far a sticky box has to move to honour its insets.
 *
 * \param html      document, for length conversion
 * \param box       the sticky box
 * \param y_parent  origin its padding box is measured from, unscaled
 * \return shift in unscaled px; negative moves it up, 0 leaves it in flow
 */
static int html_sticky_shift(const html_content *html, const struct box *box,
		int y_parent)
{
	const struct nsk_stickyport *p = &nsk_stickyport;
	struct nsk_sticky_geom g;
	int shift = 0;

	if (!html_sticky_geom(html, box, y_parent, &g))
		return 0;

	/* `top` is resolved last so that it wins when both insets apply and
	 * the box is taller than the room between them (CSS Position 3
	 * s3.3): a stuck header stays visible and its bottom edge leaves the
	 * scrollport, not the other way round. */
	if (g.has_bottom && g.y1 > p->y1 - g.bottom)
		shift = (p->y1 - g.bottom) - g.y1;
	if (g.has_top && g.y0 + shift < p->y0 + g.top)
		shift = (p->y0 + g.top) - g.y0;

	if (shift == 0)
		return 0;

	/* ...but never outside the containing block: that is the whole
	 * difference between sticky and fixed. */
	if (shift > 0) {
		int room = g.cb1 - g.y1;

		if (shift > room)
			shift = room;
		if (shift < 0)
			shift = 0;
	} else {
		int room = g.cb0 - g.y0;

		if (shift < room)
			shift = room;
		if (shift > 0)
			shift = 0;
	}

	return shift;
}

/**
 * Where a sticky box is pinned on the viewport, and over which scroll.
 *
 * \param y_parent  origin of its padding box BEFORE the sticky shift
 * \param dy        the shift this paint applied
 * \param adj       receives painted -> pinned position, unscaled
 * \param lo, hi    receive the scroll range, relative to this paint's
 * \return false when it does not stick to the viewport at all
 */
static bool html_sticky_pin(const html_content *html, const struct box *box,
		int y_parent, int dy, int *adj, int *lo, int *hi)
{
	const struct nsk_stickyport *p = &nsk_stickyport;
	struct nsk_sticky_geom g;

	/* Only the viewport's own port: a box stuck inside a scroller moves
	 * with the page like the scroller does. */
	if (!p->valid || p->y0 != nsk_pins.port_y0 ||
	    p->y1 != nsk_pins.port_y1 ||
	    !html_sticky_geom(html, box, y_parent, &g))
		return false;

	if (g.has_top) {
		/* Sticks once its flow position has gone above the inset,
		 * until its containing block's end pushes it out. */
		*adj = (p->y0 + g.top) - (g.y0 + dy);
		*lo = g.y0 - p->y0 - g.top;
		*hi = *lo + (g.cb1 - g.y1);
	} else {
		*adj = (p->y1 - g.bottom) - (g.y1 + dy);
		*hi = g.y1 - p->y1 + g.bottom;
		*lo = *hi - (g.y0 - g.cb0);
	}
	return *hi >= *lo;
}

/**
 * The collection walk's half of what html_redraw_box_impl() does for a sticky
 * box and a scrollport: shift *COY by the sticky offset, and make C the port
 * its sticky descendants stick in. Recomputed rather than read back from
 * box->sticky_dy, which the paint of THIS frame has not written yet when a
 * collector runs ahead of it.
 *
 * \param saved  receives the port to hand back to html_collect_sticky_leave()
 * \return the sticky shift applied
 */
static int html_collect_sticky_enter(const html_content *html,
		const struct box *c, int *coy, int saved[3])
{
	int dy = 0;

	saved[0] = nsk_stickyport.valid;
	saved[1] = nsk_stickyport.y0;
	saved[2] = nsk_stickyport.y1;

	if (c->style != NULL && c->parent != NULL &&
			css_computed_position(c->style) == CSS_POSITION_STICKY) {
		dy = html_sticky_shift(html, c, *coy);
		*coy += dy;
	}

	if (html_box_is_scrollport(c)) {
		nsk_stickyport.valid = true;
		nsk_stickyport.y0 = *coy + c->y;
		nsk_stickyport.y1 = nsk_stickyport.y0 + c->padding[TOP] +
				((c->height == NSK_LAYOUT_AUTO) ? 0 : c->height) +
				c->padding[BOTTOM];
	}

	return dy;
}

static void html_collect_sticky_leave(const int saved[3])
{
	nsk_stickyport.valid = saved[0] != 0;
	nsk_stickyport.y0 = saved[1];
	nsk_stickyport.y1 = saved[2];
}


/**
 * Does a table cell hold anything `empty-cells` counts as content?
 *
 * CSS 2.1 17.6.1.1: a cell is empty when it has no visible content, where
 * only the ASCII white space that collapses away (space, tab, CR, LF, FF)
 * does not count -- `&nbsp;` does, and so do Chrome, Firefox and Safari.
 * Any element box inside the cell counts too, even an empty `<span>`: that
 * is what all three engines do, and it keeps this a question about the box
 * tree rather than about pixels.
 *
 * So the only things that do NOT make a cell non-empty are the anonymous
 * inline container, the closing marker of an inline, and a text box made of
 * collapsible white space (or of nothing at all).
 *
 * \param  b  the cell, or an inline container inside it
 * \return true if something inside counts as content
 */
static bool html_redraw_cell_has_content(const struct box *b)
{
	const struct box *c;

	for (c = b->children; c != NULL; c = c->next) {
		switch (c->type) {
		case BOX_INLINE_CONTAINER:
			if (html_redraw_cell_has_content(c))
				return true;
			break;

		case BOX_INLINE_END:
			break;

		case BOX_TEXT:
			if (c->object != NULL || c->gadget != NULL)
				return true;
			if (c->text != NULL) {
				size_t i;

				for (i = 0; i < c->length; i++) {
					char ch = c->text[i];

					if (ch != ' ' && ch != '\t' &&
					    ch != '\n' && ch != '\r' &&
					    ch != '\f')
						return true;
				}
			}
			break;

		default:
			return true;
		}
	}

	return false;
}


/**
 * Is this a cell whose borders and backgrounds `empty-cells: hide` removes?
 *
 * Only in the separated borders model -- under `border-collapse: collapse`
 * the property does nothing, because a cell's edges are shared with its
 * neighbours. Both properties inherit, so the cell's own computed values are
 * the table's unless an author set them on the cell itself.
 *
 * The cell keeps its slot: this only decides what is painted, never what is
 * laid out, so the neighbours stay where they are.
 *
 * \param  box  box being painted
 * \return true to skip the cell's column/row, own background and border
 */
static bool html_redraw_cell_hidden(const struct box *box)
{
	if (box->type != BOX_TABLE_CELL || box->style == NULL)
		return false;
	if (css_computed_empty_cells(box->style) != CSS_EMPTY_CELLS_HIDE)
		return false;
	if (css_computed_border_collapse(box->style) !=
			CSS_BORDER_COLLAPSE_SEPARATE)
		return false;

	return !html_redraw_cell_has_content(box);
}

bool html_redraw_box(const html_content *html, struct box *box,
		int x_parent, int y_parent,
		const struct rect *clip, const float scale,
		colour current_background_color,
		const struct redraw_context *ctx)
{
	/* Scope any `background-clip: text` paint to this box's subtree. The
	 * save/restore lives here so the body below can set it at the one
	 * place the geometry is known and return from wherever it likes. */
	struct nsk_textclip saved = nsk_textclip;
	struct nsk_stickyport saved_port = nsk_stickyport;
	const int saved_pin = nsk_pins.cur;
	int saved_opacity = html_redraw_group_opacity;
	bool saved_bg_imaged = html_redraw_bg_imaged;
	float k = 1.0f, bx = 0.0f, by = 0.0f;
	int xp = x_parent, yp = y_parent;
	nsk_paint_boxes++;
	if (nsk_paint_boxes > nsk_paint_boxes_hwm)
		nsk_paint_boxes_hwm = nsk_paint_boxes;
	float sc = scale;
	bool ok;

	/* n only (recursive; the profiler's once-guard keeps the time on the
	 * outermost box, which is the page raster's anyway): how many boxes a
	 * repaint walked, against how many it plotted. */
	if (nsk_prof_enabled)
		nsk_prof_calls[NSK_PROF_REDRAW_BOX]++;

	/* Not for a box that borrows its parent's style: it would apply the
	 * same factor a second time, and a `.disab { opacity: .4 }` menu row
	 * would fade its own label to .16 (photopea.com's File menu greys
	 * every action the page has no document for). */
	html_redraw_group_opacity = saved_opacity *
			(html_box_borrows_style(box) ? 255 :
			 html_box_opacity(box->style)) / 255;

	/* A `transform: scale()` on this box maps the whole subtree. The
	 * redraw already carries a scale (it is how page zoom works), and it
	 * is applied to the DOCUMENT coordinate `x_parent + box->x`, so
	 * multiplying it here would scale about the document origin rather
	 * than about the box. Shifting the parent origin by the same affine
	 * amount puts it back: with an outer scale s, an inner s*k and a
	 * transform origin B (all in unscaled coordinates),
	 *
	 *      B*s + (x_parent + box->x - B) * s*k  ==  (x_parent' + box->x) * s*k
	 *
	 * holds for every descendant when x_parent' = x_parent + B*(1/k - 1),
	 * which is a constant. B comes from `transform-origin` (the computed
	 * value defaults to the border box's centre, 50% 50%): github.com's
	 * floating email label shrinks with `transform-origin: 0 0`, and a
	 * centre origin walked it ~12px to the right, off the typed text.
	 *
	 * Text and anonymous boxes borrow their parent's computed style, so
	 * they would apply the same scale a second time; only a box that owns
	 * its style is transformed. */
	if (html_transform_scale_origin(html, box, x_parent, y_parent,
			&k, &bx, &by)) {
		float shift = 1.0f / k - 1.0f;

		xp += lh__round_shift(bx * shift);
		yp += lh__round_shift(by * shift);
		sc *= k;

		/* Diagnosis for the paypal phone frame: prove on the device
		 * that this hook actually fires, and with what factor. */
		{ extern void nsk_log(const char *); static int budget = 8;
		  if (budget > 0) { char b[96]; budget--;
			snprintf(b, sizeof b, "SCALEDRAW k=%.3f box=%p\n",
				k, (void *) box);
			nsk_log(b); } }
	}

	/* `position: sticky`: push the box (and with it the whole subtree,
	 * which is why this rides on the parent origin) to where the scroll
	 * position puts it. See html_sticky_shift(). */
	if (box->style != NULL && box->parent != NULL &&
	    css_computed_position(box->style) == CSS_POSITION_STICKY) {
		int dy = html_sticky_shift(html, box, yp);
		int adj, lo, hi;

		box->sticky_dy = dy;	/* read back by html_hit_box() */
		if (nsk_pins.on && nsk_pin_layer == 0 && nsk_pins.cur < 0 &&
		    html_sticky_pin(html, box, yp, dy, &adj, &lo, &hi)) {
			nsk_pins.cur = html_pin_entry(box, (int) (adj * sc),
					nsk_pins.scroll + (int) (lo * sc),
					nsk_pins.scroll + (int) (hi * sc));
		}
		yp += dy;
	}

	/* See nsk_pins: is this box, or what it is inside, held on the
	 * viewport? */
	if (nsk_pins.on && nsk_pin_layer == 0) {
		if (nsk_pins.cur < 0 && box->style != NULL &&
		    !html_box_borrows_style(box) &&
		    css_computed_position(box->style) == CSS_POSITION_FIXED)
			nsk_pins.cur = html_pin_entry(box, 0, INT_MIN, INT_MAX);
		if (nsk_pins.cur == -1)
			nsk_pins.cur = html_pin_of_ancestors(box);
		if (nsk_pins.cur >= 0 && html_redraw_group_opacity > 0)
			html_pin_add(box, xp, yp, sc, clip);
	}

	/* A box that scrolls its overflow is the scrollport its sticky
	 * descendants are stuck inside. Recorded in the walk's own
	 * coordinates: box->y is the padding box origin, and the port does
	 * NOT move with the box's scroll offset -- that is the point of it. */
	if (html_box_is_scrollport(box)) {
		nsk_stickyport.valid = true;
		nsk_stickyport.y0 = yp + box->y;
		nsk_stickyport.y1 = nsk_stickyport.y0 + box->padding[TOP] +
				((box->height == NSK_LAYOUT_AUTO) ? 0 : box->height) +
				box->padding[BOTTOM];
	}

	/* A quarter turn or a mirror of this box. Read after the scale above,
	 * so a box that is both scaled and turned is rasterised at the size it
	 * will actually be seen at. */
	{
		int turns = 0;
		bool mx = false, my = false;
		enum html_turn_mode mode =
				html_box_turn_mode(box, &turns, &mx, &my);

		if (mode == HTML_TURN_LAYER) {
			if (html_redraw_box_layer(html, box, xp, yp, clip, sc,
					current_background_color,
					turns, mx, my, ctx)) {
				html_redraw_group_opacity = saved_opacity;
				nsk_textclip = saved;
				nsk_stickyport = saved_port;
				nsk_pins.cur = saved_pin;
				return true;
			}
			/* Too big for a layer: paint it where it is. */
			mode = HTML_TURN_NONE;
		}

		if (mode == HTML_TURN_FLIP) {
			struct box_border sb[4];
			int sp[4];
			int sd[4];
			bool smx = html_turn_mirror_x;
			bool smy = html_turn_mirror_y;
			const struct box *outer = html_turn_outer;
			int i;

			for (i = 0; i < 4; i++) {
				sb[i] = box->border[i];
				sp[i] = box->padding[i];
			}
			sd[0] = box->descendant_x0;
			sd[1] = box->descendant_x1;
			sd[2] = box->descendant_y0;
			sd[3] = box->descendant_y1;

			/* Mirroring exchanges the two edges but leaves the
			 * border box where it is, so the content origin the
			 * painter works from moves by the difference -- and
			 * the descendant box, which is measured from that
			 * origin and is what the damage rectangle is cut
			 * from, has to move back by the same amount. Without
			 * the second half a CSS triangle painted as a sliver
			 * of itself: its content origin sits 60px inside its
			 * border box, so the clip landed 60px below it. */
			if (mx) {
				int d = box->border[RIGHT].width -
						box->border[LEFT].width;

				xp += d;
				box->descendant_x0 -= d;
				box->descendant_x1 -= d;
				html_turn_swap_edge(box, LEFT, RIGHT);
			}
			if (my) {
				int d = box->border[BOTTOM].width -
						box->border[TOP].width;

				yp += d;
				box->descendant_y0 -= d;
				box->descendant_y1 -= d;
				html_turn_swap_edge(box, TOP, BOTTOM);
			}

			html_turn_mirror_x = mx;
			html_turn_mirror_y = my;
			html_turn_outer = box;

			ok = html_redraw_box_impl(html, box, xp, yp, clip, sc,
					current_background_color, ctx);

			html_turn_outer = outer;
			html_turn_mirror_x = smx;
			html_turn_mirror_y = smy;

			for (i = 0; i < 4; i++) {
				box->border[i] = sb[i];
				box->padding[i] = sp[i];
			}
			box->descendant_x0 = sd[0];
			box->descendant_x1 = sd[1];
			box->descendant_y0 = sd[2];
			box->descendant_y1 = sd[3];

			html_redraw_group_opacity = saved_opacity;
			html_redraw_bg_imaged = saved_bg_imaged;
			nsk_textclip = saved;
			nsk_stickyport = saved_port;
			nsk_pins.cur = saved_pin;

			return ok;
		}
	}

	ok = html_redraw_box_impl(html, box, xp, yp, clip, sc,
			current_background_color, ctx);

	html_redraw_group_opacity = saved_opacity;
	html_redraw_bg_imaged = saved_bg_imaged;
	nsk_textclip = saved;
	nsk_stickyport = saved_port;
	nsk_pins.cur = saved_pin;

	return ok;
}

/**
 * Paint the selection behind a list box's chosen options.
 *
 * A list box is drawn by the ordinary box machinery -- one line per option,
 * scrolled by the box's own scrollbar -- so the only thing missing is which
 * of those lines are selected. The options and the child boxes are in the
 * same order by construction (box_select()), so they walk in step.
 *
 * Runs before the children so the text lands on top of the highlight.
 *
 * \param  box            the select's box
 * \param  x              padding box origin, scaled
 * \param  y              padding box origin, scaled
 * \param  padding_width  width of the padding box, scaled
 * \param  scale          scale for everything measured off the box
 * \param  ctx            current redraw context
 * \return true on success, false on plotter error
 */
static bool html_redraw_select_listbox(struct box *box, int x, int y,
		int padding_width, float scale,
		const struct redraw_context *ctx)
{
	/* The same soft blue form.c fills a selected menu entry with. */
	static const plot_style_t style_fill_selected = {
		.fill_type = PLOT_OP_TYPE_SOLID,
		.fill_colour = 0xDB9370,
	};
	struct form_option *option;
	struct box *line;
	int oy, right;

	if (form_control_is_listbox(box->gadget) == false) {
		return true;
	}

	oy = y - scrollbar_get_offset(box->scroll_y) * scale;
	right = x + padding_width -
			(box->scroll_y != NULL ? SCROLLBAR_WIDTH * scale : 0);

	/* TEMPORARY: pairs with LISTPAINT -- reaching here means the box was
	 * not clipped away and its children are about to be painted. */
	{
		extern void nsk_log(const char *);
		static int budget = 24;

		if (budget > 0) {
			char b[160];
			struct box *k = box->children;
			int first_y = k != NULL ? k->y : -1;

			budget--;
			snprintf(b, sizeof(b),
				"LISTKIDS box=%p oy=%d right=%d firsty=%d "
				"scroll=%d text=[%.20s]\n",
				(void *) box, oy, right, first_y,
				scrollbar_get_offset(box->scroll_y),
				(k != NULL && k->children != NULL &&
				 k->children->text != NULL) ?
					k->children->text : "(none)");
			nsk_log(b);
		}
	}

	for (option = box->gadget->data.select.items, line = box->children;
	     option != NULL && line != NULL;
	     option = option->next, line = line->next) {
		struct rect rect;

		if (option->selected == false) {
			continue;
		}

		rect.x0 = x;
		rect.y0 = oy + line->y * scale;
		rect.x1 = right;
		rect.y1 = oy + (line->y + line->height) * scale;

		if (ctx->plot->rectangle(ctx, &style_fill_selected,
				&rect) != NSERROR_OK) {
			return false;
		}
	}

	return true;
}


/**
 * Is this box painted entirely by the UA widget theme?
 *
 * Checkboxes and radios are drawn natively, and every browser treats the
 * control as opaque to the author's box decoration: with the default
 * `appearance: auto` a `border` or `background-color` on the input is
 * discarded, because the theme owns those pixels. NetSurf used to paint both,
 * so a page that colours its checkboxes -- gitea's task lists set
 * `border: 1px solid` plus a fill -- got the CSS box as a square ring around
 * the widget's own rounded frame, i.e. a double outline with the corners
 * poking out.
 *
 * `appearance: none` is the author saying the theme does NOT own them, and
 * libcss computes that property now: such a control is an ordinary box, with
 * its background, its border and its generated content, and nothing native
 * painted over the top. box_input() drops IS_REPLACED for the same reason --
 * a replaced element has no ::before to give it an icon.
 *
 * \param  box  the box
 * \return true if the CSS background and border must not be painted
 */
static bool html_redraw_is_themed_widget(const struct box *box)
{
	return box->gadget != NULL &&
			(box->gadget->type == GADGET_CHECKBOX ||
			 box->gadget->type == GADGET_RADIO) &&
			box_appearance_is_none(box) == false;
}


/**
 * Paint the `column-rule` of a multi-column container.
 *
 * The columns are the grid engine's (box.h IS_MULTICOL) and nothing of them
 * outlives layout, so they are read back off the children: every distinct
 * left margin edge is a column, and a rule goes midway between one column's
 * right edge and the next one's left, as tall as that run of columns. A
 * `column-span: all` child ends the run; the rules start again below it.
 *
 * \param box   the multicol grid
 * \param x, y  its padding-edge origin on the plot surface
 */
static bool html_redraw_column_rules(const html_content *html,
		const struct box *box, int x, int y, float scale,
		const struct redraw_context *ctx)
{
	enum { MAXCOL = 32 };
	const struct box *src = box, *c;
	plot_style_t pstyle = {
		.fill_type = PLOT_OP_TYPE_SOLID,
		.stroke_type = PLOT_OP_TYPE_NONE,
	};
	css_color cc = 0;
	css_fixed len = 0;
	css_unit unit = CSS_UNIT_PX;
	uint8_t rstyle;
	int w, n = 0, top = 0, bottom = 0, i;
	int left[MAXCOL], right[MAXCOL];

	if (box->type != BOX_GRID || (box->flags & IS_MULTICOL) == 0)
		return true;
	/* the column-* properties stay on the container when the proxy was
	 * moved down onto its only child (see grid_multicol_style()) */
	if (box->parent != NULL && (box->parent->flags & IS_MULTICOL) != 0 &&
			box->parent->type != BOX_GRID &&
			box->parent->style != NULL)
		src = box->parent;
	if (src->style == NULL)
		return true;

	rstyle = css_computed_column_rule_style(src->style);
	if (rstyle == CSS_COLUMN_RULE_STYLE_INHERIT ||
			rstyle == CSS_COLUMN_RULE_STYLE_NONE ||
			rstyle == CSS_COLUMN_RULE_STYLE_HIDDEN)
		return true;

	switch (css_computed_column_rule_width(src->style, &len, &unit)) {
	case CSS_COLUMN_RULE_WIDTH_THIN:
		w = 1;
		break;
	case CSS_COLUMN_RULE_WIDTH_MEDIUM:
		w = 3;
		break;
	case CSS_COLUMN_RULE_WIDTH_THICK:
		w = 5;
		break;
	case CSS_COLUMN_RULE_WIDTH_WIDTH:
		w = FIXTOINT(css_unit_len2device_px(src->style,
				&html->unit_len_ctx, len, unit));
		break;
	default:
		return true;
	}
	w = (int) (w * scale);
	if (w < 1)
		return true;

	if (css_computed_column_rule_color(src->style, &cc) !=
			CSS_COLUMN_RULE_COLOR_COLOR)
		css_computed_color(src->style, &cc);
	/* the colour doubles as a carrier for filter rewrites */
	else if (NSCSS_INVERT_IS_CARRIER(cc) ||
			NSCSS_INVERT_IS_VAR_CARRIER(cc) ||
			NSCSS_BDF_IS_CARRIER(cc))
		return true;
	if (nscss_color_is_transparent(cc))
		return true;
	pstyle.fill_colour = nscss_color_to_ns(cc);

	for (c = box->children; ; c = c->next) {
		bool spanner = false, skip = false;

		if (c != NULL && c->style != NULL) {
			uint8_t pos = css_computed_position(c->style);

			skip = (pos == CSS_POSITION_ABSOLUTE ||
					pos == CSS_POSITION_FIXED);
			spanner = !skip && css_computed_column_span(c->style) ==
					CSS_COLUMN_SPAN_ALL;
		}

		if (c == NULL || spanner) {
			/* end of a run: rule off its columns */
			for (i = 0; i + 1 < n; i++) {
				struct rect r;
				int cx = (right[i] + left[i + 1]) / 2;
				int step = (rstyle == CSS_COLUMN_RULE_STYLE_DOTTED) ?
						w * 2 :
					   (rstyle == CSS_COLUMN_RULE_STYLE_DASHED) ?
						w * 5 : 0;
				int on = (rstyle == CSS_COLUMN_RULE_STYLE_DOTTED) ?
						w : w * 3;
				int y0 = y + (int) (top * scale);
				int y1 = y + (int) (bottom * scale);

				r.x0 = x + (int) (cx * scale) - w / 2;
				r.x1 = r.x0 + w;
				for (r.y0 = y0; r.y0 < y1;
						r.y0 += (step ? step : y1 - y0)) {
					r.y1 = step ? r.y0 + on : y1;
					if (r.y1 > y1)
						r.y1 = y1;
					if (ctx->plot->rectangle(ctx, &pstyle,
							&r) != NSERROR_OK)
						return false;
				}
			}
			n = 0;
			if (c == NULL)
				break;
			continue;
		}
		if (skip)
			continue;

		{
			int ml = (c->margin[LEFT] == NSK_LAYOUT_AUTO) ? 0 :
					c->margin[LEFT];
			int mr = (c->margin[RIGHT] == NSK_LAYOUT_AUTO) ? 0 :
					c->margin[RIGHT];
			int l = c->x - c->border[LEFT].width - ml;
			int rgt = c->x + c->padding[LEFT] + c->width +
					c->padding[RIGHT] +
					c->border[RIGHT].width + mr;
			int t = c->y - c->border[TOP].width;
			int b = c->y + c->padding[TOP] + c->height +
					c->padding[BOTTOM] +
					c->border[BOTTOM].width;

			if (c->width == NSK_LAYOUT_AUTO ||
					c->height == NSK_LAYOUT_AUTO)
				continue;

			/* items come column by column, left to right */
			if (n == 0 || l > left[n - 1]) {
				if (n == MAXCOL)
					continue;
				left[n] = l;
				right[n] = rgt;
				if (n == 0) {
					top = t;
					bottom = b;
				}
				n++;
			} else if (rgt > right[n - 1]) {
				right[n - 1] = rgt;
			}
			if (t < top)
				top = t;
			if (b > bottom)
				bottom = b;
		}
	}

	return true;
}


static bool html_redraw_box_impl(const html_content *html, struct box *box,
		int x_parent, int y_parent,
		const struct rect *clip, const float scale,
		colour current_background_color,
		const struct redraw_context *ctx)
{
	const struct plotter_table *plot = ctx->plot;
	int x, y;
	int width, height;
	int padding_left, padding_top, padding_width, padding_height;
	int border_left, border_top, border_right, border_bottom;
	struct rect r;
	struct rect rect;
	struct rect oofclip;
	int x_scrolled, y_scrolled;
	struct box *bg_box = NULL;
	bool cell_hidden = false;
	colour border_background_color = 0;
	bool border_bg_pinned = false;
	css_computed_clip_rect css_rect;
	/* `clip: rect()` on an absolute box: remembered so the padding-edge
	 * clip installed for replaced content below narrows it rather than
	 * replacing it. It did replace it, so every <img> ignored its clip:
	 * tailwindcss.com's dark-mode demo lays a light screenshot clipped to
	 * `rect(0, var(--midpoint), ...)` over a dark one, and the light one
	 * covered both halves. */
	struct rect css_clip_r = { 0, 0, 0, 0 };
	bool has_css_clip = false;
	enum css_overflow_e overflow_x = CSS_OVERFLOW_VISIBLE;
	enum css_overflow_e overflow_y = CSS_OVERFLOW_VISIBLE;
	/* Full-bleed band widening, in device px; see html_canvas_band_extra(). */
	int band_extra = 0;
	dom_exception exc;
	dom_html_element_type tag_type;
	/* Self time: everything this box does apart from painting its
	 * children (and its text, which has a zone of its own). Recursion
	 * makes an inclusive zone useless here, so the three legs are
	 * timed by hand and charged on the way out. */
	uint64_t self_t0 = nsk_prof_enabled ? nsk_prof_tsc() : 0;
	uint64_t self_ns = 0;
	/* What is behind this box, taken before the box paints over it: the
	 * rounded overflow clip at the bottom repaints its own corners in it,
	 * long after current_background_color has been moved on to this box's
	 * own background. */
	const colour backdrop = current_background_color;
	const bool backdrop_imaged = html_redraw_bg_imaged;
	/* A fieldset's rendered legend, and how far down the block-start
	 * border has to move to run through its middle. Zero for every other
	 * box, which is all of them. */
	struct box *legend = NULL;
	int legend_shift = 0;		/* layout px */
	int legend_shift_dev = 0;	/* the same, scaled */
	int legend_x0 = 0, legend_x1 = 0;


	if (html_redraw_printing && (box->flags & PRINTED))
		return true;

	/* fully transparent boxes (and their subtree) are not painted.
	 * Sites hide off-screen widgets -- skip links, dropdown panels --
	 * with opacity:0 and only reveal them on :focus-within/:hover, so
	 * without this they render on top of the page. */
	if (box->style != NULL) {
		css_fixed opacity = INTTOFIX(1);

		if (css_computed_opacity(box->style, &opacity) ==
				CSS_OPACITY_SET && opacity <= 0)
			return true;

		overflow_x = box_used_overflow_x(box);
		overflow_y = box_used_overflow_y(box);
	}

	/* An out-of-flow box is clipped by the overflow of every ancestor of
	 * its CONTAINING BLOCK. The stacking passes pin that rect on the entry
	 * they lift, but a box can reach this function by other roads -- a
	 * repaint that starts inside the scroller never passes the scroller on
	 * the way down, and then no clip carries its rect and the box paints
	 * wherever it falls.
	 *
	 * css3test.com's sidebar is the report, tests/sbclip.html the
	 * reduction (2026-09-09): scroll the list and the score emoticon of
	 * every row that had gone past the bottom edge went on being painted,
	 * in a column down the page below it. Asking here, where every road
	 * meets, is what makes the answer the same on all of them.
	 *
	 * The static wrappers BELOW the containing block are the ones such a
	 * box legitimately escapes, which is why the walk starts at the block
	 * and not at the box. `position: fixed` is left alone entirely: the
	 * viewport is its containing block, so no ancestor's overflow is in
	 * its chain at all.
	 *
	 * box_coords_safe() answers in document space with the scroll offsets
	 * already taken out, and the paint coordinates differ from it by one
	 * constant, read off this box. */
	if (box->style != NULL &&
			css_computed_position(box->style) ==
				CSS_POSITION_ABSOLUTE) {
		const struct box *b = box, *anc;
		struct rect acc = *clip;
		int esc = HTML_OOF_ESC_ABS;
		bool narrowed = false;
		int sx = x_parent + box->x;
		int sy = y_parent + box->y;

		/* Climb to the root, carrying each ancestor's PAINT position.
		 *
		 * One shared document-to-paint delta cannot be used here: a box
		 * inside a scroller has that scroller's offset in its own chain,
		 * while the scroller itself does not, so the delta taken off the
		 * box moved the scroller's rect by exactly the amount it was
		 * scrolled -- and the emoticons of the rows below the list then
		 * fell inside a clip that had slid down with them (2026-09-09,
		 * `in=(749,413 973,633)` for a list drawn at 313..533).
		 *
		 * box_coords_safe() defines the relation between a box and its
		 * parent as `coord(child) = coord(parent) + child->x -
		 * scroll(parent)`, so one step up is the same identity read
		 * backwards -- and it stays true whatever is scrolled on the
		 * way. */
		for (anc = box->parent; anc != NULL; anc = anc->parent) {
			int aw, ah, nx0, ny0, nx1, ny1;

			sx = sx - b->x + scrollbar_get_offset(anc->scroll_x);
			sy = sy - b->y + scrollbar_get_offset(anc->scroll_y);
			b = anc;

			/* Only the ancestors on its containing-block chain clip
			 * it; see html_oof_clip_step(). */
			if (html_oof_clip_step(anc, &esc) == false)
				continue;

			aw = anc->padding[LEFT] + anc->width + anc->padding[RIGHT];
			ah = anc->padding[TOP] + anc->height + anc->padding[BOTTOM];

			nx0 = (int) (sx * scale);
			ny0 = (int) (sy * scale);
			nx1 = (int) ((sx + aw) * scale);
			ny1 = (int) ((sy + ah) * scale);

			if (acc.x0 < nx0) acc.x0 = nx0;
			if (acc.y0 < ny0) acc.y0 = ny0;
			if (nx1 < acc.x1) acc.x1 = nx1;
			if (ny1 < acc.y1) acc.y1 = ny1;
			narrowed = true;
		}

		if (narrowed) {
			if (acc.x1 <= acc.x0 || acc.y1 <= acc.y0)
				return true;	/* nothing of it shows */
			oofclip = acc;
			clip = &oofclip;
		}
	}

	/* avoid trivial FP maths */
	if (scale == 1.0) {
		x = x_parent + box->x;
		y = y_parent + box->y;
		width = box->width;
		height = box->height;
		padding_left = box->padding[LEFT];
		padding_top = box->padding[TOP];
		padding_width = padding_left + box->width + box->padding[RIGHT];
		padding_height = padding_top + box->height +
				box->padding[BOTTOM];
		border_left = box->border[LEFT].width;
		border_top = box->border[TOP].width;
		border_right = box->border[RIGHT].width;
		border_bottom = box->border[BOTTOM].width;
	} else {
		/* Scale the box's EDGES, never its origin and its size
		 * separately. Two boxes that share a document coordinate must
		 * come out sharing a device one, and they only do that if the
		 * same coordinate goes through the same function: taking
		 * `origin*scale` and `size*scale` apart truncates twice, and
		 * the two truncations do not add up to the truncation of the
		 * far edge.
		 *
		 * At 90% on bbc.com/sport the masthead is 54 CSS px at y=54:
		 * origin 48.6 -> 48, size 48.6 -> 48, so its yellow stopped at
		 * device row 95, while the nav bar's 1px top border below it
		 * landed at 97 (its own origin, 109 -> 98, less the border) --
		 * one white row of page background straight across the page.
		 * The same double truncation shaved the last row off the 4px
		 * `bottom:0` underline under the active nav item, putting a
		 * yellow hairline between it and the black bar. Scaling the
		 * far edge instead makes the masthead 49 rows and the
		 * underline 4, and both meet their neighbour exactly.
		 *
		 * Borders keep nsk_scaled_border(): a hairline that has to
		 * survive as one device pixel is a different question from
		 * where two boxes meet. */
		const int ux = x_parent + box->x;
		const int uy = y_parent + box->y;
		const int upad_w = box->padding[LEFT] + box->width +
				box->padding[RIGHT];
		const int upad_h = box->padding[TOP] + box->height +
				box->padding[BOTTOM];

		x = ux * scale;
		y = uy * scale;
		/* left and top padding values are normally zero,
		 * so avoid trivial FP maths */
		padding_left = box->padding[LEFT] ?
				(int) ((ux + box->padding[LEFT]) * scale) - x
				: 0;
		padding_top = box->padding[TOP] ?
				(int) ((uy + box->padding[TOP]) * scale) - y
				: 0;
		width = (int) ((ux + box->padding[LEFT] + box->width) * scale)
				- x - padding_left;
		height = (int) ((uy + box->padding[TOP] + box->height) * scale)
				- y - padding_top;
		padding_width = (int) ((ux + upad_w) * scale) - x;
		padding_height = (int) ((uy + upad_h) * scale) - y;
		border_left = nsk_scaled_border(box->border[LEFT].width, scale);
		border_top = nsk_scaled_border(box->border[TOP].width, scale);
		border_right = nsk_scaled_border(box->border[RIGHT].width, scale);
		border_bottom = nsk_scaled_border(box->border[BOTTOM].width,
				scale);
	}

	/* A fieldset with a rendered legend: layout has put the legend's
	 * border box on the fieldset's, and the fieldset's block-start border
	 * runs through the legend's middle with a gap behind it (HTML
	 * rendering, "The fieldset and legend elements"). So the painted
	 * border box starts lower than the layout box does -- by half a
	 * legend, less half a border -- and the whole background and border
	 * paint moves down with it. */
	if (border_top > 0 && box->children != NULL &&
			(box->children->flags & IS_LEGEND) != 0) {
		int lh, centre;

		legend = box->children;

		lh = legend->border[TOP].width + legend->padding[TOP] +
				legend->height + legend->padding[BOTTOM] +
				legend->border[BOTTOM].width;
		centre = legend->y - legend->border[TOP].width + lh / 2;

		legend_shift = centre + box->border[TOP].width -
				box->border[TOP].width / 2;

		/* Nothing to move for a legend whose middle already sits at
		 * or above the border, which is what an empty one comes to. */
		if (legend_shift <= 0) {
			legend_shift = 0;
			legend = NULL;
		} else {
			int lx = legend->x - legend->border[LEFT].width;
			int lw = legend->border[LEFT].width +
					legend->padding[LEFT] +
					legend->width +
					legend->padding[RIGHT] +
					legend->border[RIGHT].width;

			legend_shift_dev = (scale == 1.0) ? legend_shift :
					(int) (legend_shift * scale);

			if (scale != 1.0) {
				lx = (int) (lx * scale);
				lw = (int) (lw * scale);
			}

			legend_x0 = x + lx;
			legend_x1 = legend_x0 + lw;
		}
	}

	/* calculate rectangle covering this box and descendants */
	if (box->style && overflow_x != CSS_OVERFLOW_VISIBLE &&
			box->parent != NULL) {
		/* box contents clipped to box size */
		r.x0 = x - border_left;
		r.x1 = x + padding_width + border_right;
	} else {
		/* box contents can hang out of the box; use descendant box */
		if (scale == 1.0) {
			r.x0 = x + box->descendant_x0;
			r.x1 = x + box->descendant_x1 + 1;
		} else {
			r.x0 = x + box->descendant_x0 * scale;
			r.x1 = x + box->descendant_x1 * scale + 1;
		}

		/* A band that fills the window on a page wider than it keeps
		 * painting to the end of the canvas. Only here, in the
		 * visible-overflow branch: a band that clips its own children
		 * must keep the clip it asked for. */
		band_extra = html_canvas_band_extra(html, box);
		if (band_extra > 0) {
			int bx1;

			if (scale != 1.0)
				band_extra = band_extra * scale;

			bx1 = x + padding_width + border_right + band_extra;
			if (r.x1 < bx1)
				r.x1 = bx1;
		}
		if (!box->parent) {
			/* root element */
			int margin_left, margin_right;
			if (scale == 1.0) {
				margin_left = box->margin[LEFT];
				margin_right = box->margin[RIGHT];
			} else {
				margin_left = box->margin[LEFT] * scale;
				margin_right = box->margin[RIGHT] * scale;
			}
			r.x0 = x - border_left - margin_left < r.x0 ?
					x - border_left - margin_left : r.x0;
			r.x1 = x + padding_width + border_right +
					margin_right > r.x1 ?
					x + padding_width + border_right +
					margin_right : r.x1;
		}
	}

	/* calculate rectangle covering this box and descendants */
	if (box->style && overflow_y != CSS_OVERFLOW_VISIBLE &&
			box->parent != NULL) {
		/* box contents clipped to box size */
		r.y0 = y - border_top;
		r.y1 = y + padding_height + border_bottom;
	} else {
		/* box contents can hang out of the box; use descendant box */
		if (scale == 1.0) {
			r.y0 = y + box->descendant_y0;
			r.y1 = y + box->descendant_y1 + 1;
		} else {
			r.y0 = y + box->descendant_y0 * scale;
			r.y1 = y + box->descendant_y1 * scale + 1;
		}
		if (!box->parent) {
			/* root element */
			int margin_top, margin_bottom;
			if (scale == 1.0) {
				margin_top = box->margin[TOP];
				margin_bottom = box->margin[BOTTOM];
			} else {
				margin_top = box->margin[TOP] * scale;
				margin_bottom = box->margin[BOTTOM] * scale;
			}
			r.y0 = y - border_top - margin_top < r.y0 ?
					y - border_top - margin_top : r.y0;
			r.y1 = y + padding_height + border_bottom +
					margin_bottom > r.y1 ?
					y + padding_height + border_bottom +
					margin_bottom : r.y1;
		}
	}

	/* TEMPORARY (listbox.html: the first list box paints nothing at all,
	 * not even its border, while the one beside it is fine). Say what
	 * this box's own rect and the clip handed to it are, and whether the
	 * test below throws it away. */
	if (form_control_is_listbox(box->gadget)) {
		extern void nsk_log(const char *);
		static int budget = 24;

		if (budget > 0) {
			char b[220];
			int nkids = 0;
			struct box *k;

			budget--;
			for (k = box->children; k != NULL; k = k->next)
				nkids++;
			snprintf(b, sizeof(b),
				"LISTPAINT box=%p kids=%d xy=%d,%d wh=%dx%d "
				"pad=%d,%d,%d,%d r=%d,%d..%d,%d "
				"clip=%d,%d..%d,%d out=%d vis=%d op=%d\n",
				(void *) box, nkids, x, y, width, height,
				box->padding[TOP], box->padding[LEFT],
				box->padding[BOTTOM], box->padding[RIGHT],
				r.x0, r.y0, r.x1, r.y1,
				clip->x0, clip->y0, clip->x1, clip->y1,
				(clip->y1 < r.y0 || r.y1 < clip->y0 ||
				 clip->x1 < r.x0 || r.x1 < clip->x0) ? 1 : 0,
				box->style != NULL ?
					(int) css_computed_visibility(box->style)
					: -1,
				(int) html_redraw_group_opacity);
			nsk_log(b);
		}
	}

	/* return if the rectangle is completely outside the clip rectangle */
	if (clip->y1 < r.y0 || r.y1 < clip->y0 ||
			clip->x1 < r.x0 || r.x1 < clip->x0)
		return true;

	/*if the rectangle is under the page bottom but it can fit in a page,
	don't print it now*/
	if (html_redraw_printing) {
		if (r.y1 > html_redraw_printing_border) {
			if (r.y1 - r.y0 <= html_redraw_printing_border &&
					(box->type == BOX_TEXT ||
					box->type == BOX_TABLE_CELL
					|| box->object || box->gadget)) {
				/*remember the highest of all points from the
				not printed elements*/
				if (r.y0 < html_redraw_printing_top_cropped)
					html_redraw_printing_top_cropped = r.y0;
				return true;
			}
		}
		else box->flags |= PRINTED; /*it won't be printed anymore*/
	}

	/* if visibility is hidden render children only */
	if (box->style && css_computed_visibility(box->style) ==
			CSS_VISIBILITY_HIDDEN) {
		if ((ctx->plot->group_start) &&
		    (ctx->plot->group_start(ctx, "hidden box") != NSERROR_OK))
			return false;
		/* `r` is still the raw box+descendants hull from above, which
		 * for a box whose content hangs outside it is WIDER than the
		 * clip we were handed. Every other path below intersects the
		 * two before handing one on; this one passed the hull straight
		 * through, and a clip can only ever shrink as the descent goes
		 * deeper. soundcloud.com parks its player as
		 * `.playControls{position:fixed;bottom:0;visibility:hidden}`
		 * with `.playControls__inner{visibility:visible;
		 * transform:translateY(100%)}` -- the bar is pushed a full
		 * 48px BELOW the viewport, where the browser clips it away.
		 * Here the widened clip let it through, and the row of player
		 * buttons painted over the status bar. */
		if (r.x0 < clip->x0) r.x0 = clip->x0;
		if (r.y0 < clip->y0) r.y0 = clip->y0;
		if (clip->x1 < r.x1) r.x1 = clip->x1;
		if (clip->y1 < r.y1) r.y1 = clip->y1;
		if (r.x1 <= r.x0 || r.y1 <= r.y0)
			return ((!ctx->plot->group_end) ||
				(ctx->plot->group_end(ctx) == NSERROR_OK));
		if (!html_redraw_box_children(html, box, x_parent, y_parent,
				&r, scale, current_background_color, ctx))
			return false;
		return ((!ctx->plot->group_end) || (ctx->plot->group_end(ctx) == NSERROR_OK));
	}

	if ((ctx->plot->group_start) &&
	    (ctx->plot->group_start(ctx,"vis box") != NSERROR_OK)) {
		return false;
	}

	if (box->style != NULL &&
			css_computed_position(box->style) ==
					CSS_POSITION_ABSOLUTE &&
			css_computed_clip(box->style, &css_rect) ==
					CSS_CLIP_RECT) {
		/* We have an absolutly positioned box with a clip rect */
		if (css_rect.left_auto == false)
			r.x0 = x - border_left + FIXTOINT(css_unit_len2device_px(
					box->style, &html->unit_len_ctx,
					css_rect.left, css_rect.lunit));

		if (css_rect.top_auto == false)
			r.y0 = y - border_top + FIXTOINT(css_unit_len2device_px(
					box->style, &html->unit_len_ctx,
					css_rect.top, css_rect.tunit));

		if (css_rect.right_auto == false)
			r.x1 = x - border_left + FIXTOINT(css_unit_len2device_px(
					box->style, &html->unit_len_ctx,
					css_rect.right, css_rect.runit));

		if (css_rect.bottom_auto == false)
			r.y1 = y - border_top + FIXTOINT(css_unit_len2device_px(
					box->style, &html->unit_len_ctx,
					css_rect.bottom, css_rect.bunit));

		/* find intersection of clip rectangle and box */
		if (r.x0 < clip->x0) r.x0 = clip->x0;
		if (r.y0 < clip->y0) r.y0 = clip->y0;
		if (clip->x1 < r.x1) r.x1 = clip->x1;
		if (clip->y1 < r.y1) r.y1 = clip->y1;
		/* Nothing to do for invalid rectangles */
		if (r.x0 >= r.x1 || r.y0 >= r.y1)
			/* not an error */
			return ((!ctx->plot->group_end) ||
				(ctx->plot->group_end(ctx) == NSERROR_OK));
		/* clip to it */
		if (ctx->plot->clip(ctx, &r) != NSERROR_OK)
			return false;
		css_clip_r = r;
		has_css_clip = true;

	} else if (box->type == BOX_BLOCK || box->type == BOX_INLINE_BLOCK ||
			box->type == BOX_TABLE_CELL || box->object ||
			/* A flex or grid container clips its content just as
			 * firmly; the box type says how its children are laid
			 * out, not whether `overflow` applies to them.
			 * theguardian.com's footer pillars are
			 * `li{display:flex;overflow:hidden}` hiding a 5px
			 * underline parked below the item until it is hovered,
			 * and with no clip every pillar wore one. */
			((overflow_x != CSS_OVERFLOW_VISIBLE ||
			  overflow_y != CSS_OVERFLOW_VISIBLE) &&
			 (box->type == BOX_FLEX ||
			  box->type == BOX_INLINE_FLEX ||
			  box->type == BOX_GRID ||
			  box->type == BOX_INLINE_GRID))) {
		/* With visible overflow the descendant rect is only a redraw
		 * OPTIMISATION -- CSS says such a box never clips its content --
		 * and at scale != 1.0 it is not even an upper bound. Layout
		 * measures text at the CSS font size, where fb_glyph_advance()
		 * has already rounded every advance to a whole pixel, and the
		 * clip is that sum multiplied by the scale; painting re-measures
		 * at the scaled size and rounds each advance again, so the drawn
		 * run is sum(round(adv*scale)), which drifts up to half a pixel
		 * per glyph above round(sum(adv)*scale). Over a heading's worth
		 * of glyphs that is several pixels, and the tail was sliced off
		 * mid-glyph -- meta.com's "Explore the Meta Store" lost its
		 * final "e" after one Ctrl+-. Keep the caller's clip instead;
		 * the cull above has already rejected boxes that are fully
		 * outside it. */
		if (scale != 1.0 &&
				overflow_x == CSS_OVERFLOW_VISIBLE &&
				overflow_y == CSS_OVERFLOW_VISIBLE)
			r = *clip;
		/* find intersection of clip rectangle and box */
		if (r.x0 < clip->x0) r.x0 = clip->x0;
		if (r.y0 < clip->y0) r.y0 = clip->y0;
		if (clip->x1 < r.x1) r.x1 = clip->x1;
		if (clip->y1 < r.y1) r.y1 = clip->y1;
		/* no point trying to draw 0-width/height boxes */
		if (r.x0 == r.x1 || r.y0 == r.y1)
			/* not an error */
			return ((!ctx->plot->group_end) ||
				(ctx->plot->group_end(ctx) == NSERROR_OK));
		/* clip to it */
		if (ctx->plot->clip(ctx, &r) != NSERROR_OK)
			return false;
	} else {
		/* clip box is fine, clip to it */
		r = *clip;
		if (ctx->plot->clip(ctx, &r) != NSERROR_OK)
			return false;
	}

	/* CSS 2.1 Appendix E: a box that is a stack root only because it
	 * CLIPS is not a stacking context, so an explicitly-negative-z
	 * out-of-flow descendant of it is ordered in the nearest real one --
	 * step 3 there, below this box's own background, which is step 4
	 * content. html_redraw_box_children() skips the same entries in its
	 * negative pass, so each is painted exactly once. */
	if (html->nsk_nnegz != 0 && html_box_clip_only_root(box)) {
		if (!html_redraw_neg_below_bg(html, box, x_parent, y_parent,
				&r, scale, current_background_color, ctx))
			return false;
		if (ctx->plot->clip(ctx, &r) != NSERROR_OK)
			return false;
	}

	/* background colour and image for block level content and replaced
	 * inlines */

	/* backdrop-filter: what is under the border box, before the box paints
	 * anything of its own over it. */
	if (box->type != BOX_TEXT && box->type != BOX_INLINE_END &&
			box->type != BOX_BR)
		html_redraw_backdrop_filter(html, box,
				x - border_left, y - border_top,
				x + padding_width + border_right,
				y + padding_height + border_bottom,
				clip, ctx);

	/* Outer box-shadows go under the background, cast from the border
	 * box. Text and the closing half of an inline own no box to cast
	 * from. A non-replaced inline casts from the rectangles its
	 * background is painted in, further down. */
	if (box->type != BOX_TEXT && box->type != BOX_INLINE_END &&
			box->type != BOX_BR &&
			!(box->type == BOX_INLINE && box->inline_end != NULL))
		html_redraw_box_shadow(box, html, false,
				x - border_left, y - border_top,
				border_left + padding_width + border_right,
				border_top + padding_height + border_bottom,
				&r, clip, ctx);

	/* The outline sits outside the border box too, and over whatever is
	 * there rather than under it -- but the two never overlap (one is
	 * outside the border edge, the other outside that again), so painting
	 * it here, where the widened clip is already put back for us, is the
	 * same picture and one less place that has to restore it. Boxes that
	 * own no border box of their own are skipped, as they are above.
	 *
	 * ...as long as the ring really is outside. A negative
	 * `outline-offset` pulls it in over the box's own background and
	 * children, and painted here it is simply covered by them: the
	 * `outline: 1px solid rgba(0,0,0,.05); outline-offset: -1px` that
	 * daily.bandcamp.com frames its album art and merch photos with
	 * vanished under the <img> that fills each box. Those are painted at
	 * the end of this function, after everything the box holds. */
	if (box->type != BOX_TEXT && box->type != BOX_INLINE_END &&
			box->type != BOX_BR && box->type != BOX_INLINE &&
			!html_outline_is_inset(box, html))
		html_redraw_outline(box, html,
				x - border_left, y - border_top,
				border_left + padding_width + border_right,
				border_top + padding_height + border_bottom,
				&r, clip, ctx);

	/* `empty-cells: hide`: no column/row background under the cell, none
	 * of its own, and no border. See html_redraw_cell_hidden(). */
	cell_hidden = html_redraw_cell_hidden(box);

	if (box->type == BOX_TABLE_CELL && !cell_hidden)
		html_redraw_table_col_bg(box, x - border_left, y - border_top,
				border_left + padding_width + border_right,
				border_top + padding_height + border_bottom,
				&r, ctx);

	bg_box = cell_hidden ? NULL : html_redraw_find_bg_box(box);

	/* ColibriOS extension: `background-clip: text` -- nearly always
	 * written `-webkit-background-clip`, and nearly always paired with
	 * `color: transparent`, which is why ignoring it used to leave a
	 * solid slab where a page wanted coloured lettering.
	 *
	 * Suppress the background layer and hand its paint to the text below
	 * (see struct nsk_textclip). If there is nothing to hand down -- an
	 * image background, which cannot be sampled, or no background at all
	 * -- leave the box alone: blanking it would only lose the text. */
	if (bg_box != NULL && bg_box->style != NULL &&
			css_computed_background_clip(bg_box->style) ==
					CSS_BACKGROUND_CLIP_TEXT) {
		css_color bgcol;

		nsk_textclip.active = true;
		nsk_textclip.grad = bg_box->gradient;
		nsk_textclip.flat = 0;
		nsk_textclip.bx = x - border_left;
		nsk_textclip.by = y - border_top;
		nsk_textclip.bw = border_left + padding_width + border_right;
		nsk_textclip.bh = border_top + padding_height + border_bottom;
		nsk_textclip.scale = scale;

		if (bg_box->gradient == NULL) {
			css_computed_background_color(bg_box->style, &bgcol);

			if (nscss_color_is_transparent(bgcol))
				nsk_textclip.active = false;
			else
				nsk_textclip.flat = nscss_color_to_ns(bgcol) &
						0x00ffffffu;
		}

		if (nsk_textclip.active)
			bg_box = NULL;
	}

	/* bg_box == NULL implies that this box should not have
	* its background rendered. Otherwise filter out linebreaks,
	* optimize away non-differing inlines, only plot background
	* for BOX_TEXT it's in an inline */
	if (bg_box && bg_box->type != BOX_BR &&
			bg_box->type != BOX_TEXT &&
			bg_box->type != BOX_INLINE_END &&
			!html_redraw_is_themed_widget(bg_box) &&
			(bg_box->type != BOX_INLINE || bg_box->object ||
			bg_box->flags & IFRAME || box->flags & REPLACE_DIM ||
			(bg_box->gadget != NULL &&
			(bg_box->gadget->type == GADGET_TEXTAREA ||
			bg_box->gadget->type == GADGET_TEXTBOX ||
			bg_box->gadget->type == GADGET_PASSWORD)))) {
		/* find intersection of clip box and border edge */
		struct rect p;
		struct rect p_border;
		p.x0 = x - border_left < r.x0 ? r.x0 : x - border_left;
		p.y0 = y - border_top + legend_shift_dev < r.y0 ?
				r.y0 : y - border_top + legend_shift_dev;
		p.x1 = x + padding_width + border_right + band_extra < r.x1 ?
				x + padding_width + border_right + band_extra :
				r.x1;
		p.y1 = y + padding_height + border_bottom < r.y1 ?
				y + padding_height + border_bottom : r.y1;
		if (!box->parent) {
			/* Root element, special case:
			 * background covers margins too */
			int m_left, m_top, m_right, m_bottom;
			if (scale == 1.0) {
				m_left = box->margin[LEFT];
				m_top = box->margin[TOP];
				m_right = box->margin[RIGHT];
				m_bottom = box->margin[BOTTOM];
			} else {
				m_left = box->margin[LEFT] * scale;
				m_top = box->margin[TOP] * scale;
				m_right = box->margin[RIGHT] * scale;
				m_bottom = box->margin[BOTTOM] * scale;
			}
			p.x0 = p.x0 - m_left < r.x0 ? r.x0 : p.x0 - m_left;
			p.y0 = p.y0 - m_top < r.y0 ? r.y0 : p.y0 - m_top;
			p.x1 = p.x1 + m_right < r.x1 ? p.x1 + m_right : r.x1;
			p.y1 = p.y1 + m_bottom < r.y1 ? p.y1 + m_bottom : r.y1;
		}
		/* Everything below layer 0 needs the rect as it was before
		 * the inset: background-clip is per layer, and layer 0's
		 * padding-box is exactly what the gradient-border idiom
		 * puts over a border-box layer underneath. */
		p_border = p;

		/* ColibriOS extension: `background-clip: padding-box` and
		 * `content-box` pull the background's clip in off the border,
		 * and off the padding as well. Only ever visible through a
		 * border that is translucent, dashed or otherwise not solid --
		 * which is exactly what the value gets used for. `text` never
		 * reaches here: it cleared bg_box above. */
		if (bg_box->style != NULL) {
			uint8_t bgclip =
				css_computed_background_clip(bg_box->style);
			int in_l = 0, in_t = 0, in_r = 0, in_b = 0;

			if (bgclip == CSS_BACKGROUND_CLIP_PADDING_BOX ||
					bgclip ==
					CSS_BACKGROUND_CLIP_CONTENT_BOX) {
				in_l = border_left;
				in_t = border_top;
				in_r = border_right;
				in_b = border_bottom;
			}
			if (bgclip == CSS_BACKGROUND_CLIP_CONTENT_BOX) {
				in_l += padding_left;
				in_t += padding_top;
				in_r += nsk_scaled_padding(box->padding[RIGHT],
						scale);
				in_b += nsk_scaled_padding(box->padding[BOTTOM],
						scale);
			}

			if (in_l != 0 || in_t != 0 || in_r != 0 || in_b != 0) {
				int e_x0 = x - border_left + in_l;
				/* A translucent border is pre-blended against
				 * the tracked background colour rather than
				 * the framebuffer (redraw_border.c). The fill
				 * no longer reaches under the border, so that
				 * colour must stay whatever was behind the
				 * box -- otherwise the border comes out tinted
				 * with a fill that is not there. */
				border_background_color =
						current_background_color;
				border_bg_pinned = true;
				int e_y0 = y - border_top + in_t;
				int e_x1 = x + padding_width + border_right -
						in_r;
				int e_y1 = y + padding_height + border_bottom -
						in_b;

				if (p.x0 < e_x0) p.x0 = e_x0;
				if (p.y0 < e_y0) p.y0 = e_y0;
				if (p.x1 > e_x1) p.x1 = e_x1;
				if (p.y1 > e_y1) p.y1 = e_y1;
			}
		}

		/* valid clipping rectangles only */
		if ((p.x0 < p.x1) && (p.y0 < p.y1)) {
			struct html_radii radii;
			const struct html_radii *rad = NULL;
			int bx = x - border_left;
			int by = y - border_top + legend_shift_dev;
			int bw = border_left + padding_width +
					border_right + band_extra;
			int bh = border_top + padding_height + border_bottom -
					legend_shift_dev;

			/* border-radius, if the box has any: both the colour
			 * fill and a gradient follow the corner arcs. */
			if (html_redraw_box_radii(bg_box->style,
					&html->unit_len_ctx,
					bx, by, bw, bh, &radii))
				rad = &radii;

			/* plot background */
			struct rect brect;

			brect.x0 = bx;
			brect.y0 = by;
			brect.x1 = bx + bw;
			brect.y1 = by + bh;

			if (!html_redraw_background(x, y, box, scale, &p,
					&p_border, &brect,
					&current_background_color, bg_box,
					rad, &html->unit_len_ctx, ctx))
				return false;
				/* ColibriOS extension: paint a linear-gradient()
				 * background over the background colour. */
				if (bg_box->gradient != NULL) {
					if (ctx->plot->clip(ctx, &p) == NSERROR_OK) {
						struct html_radii_gradient g;
						css_fixed gszw = 0, gszh = 0;
						css_unit gszwu = CSS_UNIT_PX;
						css_unit gszhu = CSS_UNIT_PX;
						css_fixed ghp = 0, gvp = 0;
						css_unit ghu = CSS_UNIT_PX;
						css_unit gvu = CSS_UNIT_PX;
						uint8_t gsz;
						enum css_background_repeat_e grep;
						int gx, gy, gw, gh;

						gsz = css_computed_background_size(
							bg_box->style, &gszw, &gszwu,
							&gszh, &gszhu);
						css_computed_background_position(
							bg_box->style, &ghp, &ghu,
							&gvp, &gvu);
						grep = css_computed_background_repeat(
							bg_box->style);

						html_gradient_tile(bg_box->style, gsz,
							gszw, gszwu, gszh, gszhu,
							ghp, ghu, gvp, gvu,
							grep == CSS_BACKGROUND_REPEAT_REPEAT ||
								grep == CSS_BACKGROUND_REPEAT_REPEAT_X,
							grep == CSS_BACKGROUND_REPEAT_REPEAT ||
								grep == CSS_BACKGROUND_REPEAT_REPEAT_Y,
							bw, bh, &html->unit_len_ctx,
							&gx, &gy, &gw, &gh);

						struct rect gp = p;

						g.ctx = ctx;
						g.grad = bg_box->gradient;
						g.bx = bx + gx;
						g.by = by + gy;
						g.bw = gw;
						g.bh = gh;
						g.scale = scale;
						g.bg = current_background_color;

						/* Nothing outside the tile:
						 * `no-repeat` paints one tile
						 * and leaves the rest bare. A
						 * repeating axis has the whole
						 * area for its tile, so this
						 * narrows nothing there. */
						if (gp.x0 < g.bx)
							gp.x0 = g.bx;
						if (gp.y0 < g.by)
							gp.y0 = g.by;
						if (gp.x1 > g.bx + g.bw)
							gp.x1 = g.bx + g.bw;
						if (gp.y1 > g.by + g.bh)
							gp.y1 = g.by + g.bh;

						if (gp.x0 < gp.x1 &&
						    gp.y0 < gp.y1 &&
						    ctx->plot->clip(ctx, &gp) ==
								NSERROR_OK) {
							html_redraw_rounded_bands(
								rad, &gp,
								html_redraw_radii_gradient_band,
								&g);
						}
						if (ctx->plot->clip(ctx, &p) !=
								NSERROR_OK)
							return false;
					}
					current_background_color =
						nsk_blend_bg(nsk_gradient_avg(
							bg_box->gradient),
						current_background_color);
				}
			/* restore previous graphics window */
			if (ctx->plot->clip(ctx, &r) != NSERROR_OK)
				return false;
		}
	}

	/* From here down the subtree, the flat colour is no longer the whole
	 * truth about what is on screen. */
	if (bg_box != NULL && bg_box->background != NULL)
		html_redraw_bg_imaged = true;

	/* borders for block level content and replaced inlines */
	if (box->style && !cell_hidden &&
	    box->type != BOX_TEXT &&
	    box->type != BOX_INLINE_END &&
	    !html_redraw_is_themed_widget(box) &&
	    (box->type != BOX_INLINE || box->object ||
	     box->flags & IFRAME || box->flags & REPLACE_DIM ||
	     (box->gadget != NULL &&
	      (box->gadget->type == GADGET_TEXTAREA ||
	       box->gadget->type == GADGET_TEXTBOX ||
	       box->gadget->type == GADGET_PASSWORD))) &&
	    (border_top || border_right || border_bottom || border_left)) {
		uint64_t bt0 = nsk_prof_begin();
		colour bcol = border_bg_pinned ? border_background_color :
				current_background_color;
		/* The frame, in three clipped passes when a legend has to
		 * show through the block-start border and one otherwise:
		 * everything below that border, then the border itself to
		 * either side of the legend. Splitting the CLIP rather than
		 * the geometry keeps both painters -- and the corner arcs --
		 * exactly as they are. */
		struct rect bclip[3];
		int nclip = 1;
		bool bok = true;
		int i;

		bclip[0] = r;

		if (legend != NULL) {
			int bt = y - border_top + legend_shift_dev;

			/* Below the block-start border: the whole frame bar
			 * its top edge. */
			bclip[0].y0 = bt + border_top > r.y0 ?
					bt + border_top : r.y0;

			/* The top edge, left and right of the legend. */
			bclip[1] = r;
			bclip[1].y1 = bt + border_top < r.y1 ?
					bt + border_top : r.y1;
			bclip[1].x1 = legend_x0 < r.x1 ? legend_x0 : r.x1;

			bclip[2] = r;
			bclip[2].y1 = bclip[1].y1;
			bclip[2].x0 = legend_x1 > r.x0 ? legend_x1 : r.x0;

			nclip = 3;
		}

		for (i = 0; bok && i < nclip; i++) {
			if (bclip[i].x0 >= bclip[i].x1 ||
					bclip[i].y0 >= bclip[i].y1) {
				continue;
			}

			/* A rounded frame follows the corner arcs and is
			 * painted as bands; anything the band painter cannot
			 * carry -- a dashed edge, a border-image, a box with
			 * no radius at all -- comes straight back and takes
			 * the square path below. */
			bok = html_redraw_rounded_border(box,
					&html->unit_len_ctx,
					x - border_left,
					y - border_top + legend_shift_dev,
					border_left + padding_width +
						border_right,
					border_top + padding_height +
						border_bottom - legend_shift_dev,
					border_left, border_top, border_right,
					border_bottom, bcol, &bclip[i], ctx);

			if (!bok) {
				bok = html_redraw_borders(box, x_parent,
						y_parent + legend_shift,
						padding_width,
						padding_height - legend_shift_dev,
						&bclip[i], scale, bcol, ctx);
			}
		}

		nsk_prof_end(NSK_PROF_REDRAW_BORDER, bt0);
		if (!bok)
			return false;
	}

	/* Inset box-shadows go over the background and under the content,
	 * cast from the padding box. */
	if (box->type != BOX_TEXT && box->type != BOX_INLINE_END &&
			box->type != BOX_BR)
		html_redraw_box_shadow(box, html, true, x, y,
				padding_width, padding_height,
				&r, NULL, ctx);

	/* backgrounds and borders for non-replaced inlines */
	if (box->style && box->type == BOX_INLINE && box->inline_end &&
			(html_redraw_box_has_background(box) ||
			css_computed_box_shadow(box->style) != 0 ||
			border_top || border_right ||
			border_bottom || border_left)) {
		/* inline backgrounds and borders span other boxes and may
		 * wrap onto separate lines */
		struct box *ib;
		struct rect b; /* border edge rectangle */
		struct rect p; /* clipped rect */
		bool first = true;
		int ib_x;
		int ib_y = y;
		int ib_p_width;
		int ib_b_left, ib_b_right;
		int ib_dx, ib_dy;
		bool ib_split;
		struct box *ib_ic;
		/* Trim of the line box above and below the content area */
		int lead_top = 0, lead_bottom = 0;
		int ink_top, ink_bottom;

		/* CSS 2.1 10.6.1: `height` does not apply to a non-replaced
		 * inline, and its background and borders cover the CONTENT
		 * AREA -- the font's own ascent+descent -- not the line box.
		 * layout gives such a box the line height, because that is
		 * what the line has to reserve; painting the border at the
		 * bottom of THAT put the underline of premium-park's
		 * "Киевстар" (line-height 1.5) a good 6px below the text,
		 * and moved it whenever the line-height changed. The leading
		 * is split evenly, so drop half of it at each end. */
		if (box->object == NULL &&
				(box->flags & REPLACE_DIM) == 0 &&
				font_text_ink_extent(&html->unit_len_ctx,
					box->style, box->height,
					&ink_top, &ink_bottom) &&
				ink_top >= 0 && ink_bottom <= box->height &&
				ink_bottom > ink_top) {
			lead_top = ink_top;
			lead_bottom = box->height - ink_bottom;
			if (scale != 1.0) {
				lead_top = lead_top * scale;
				lead_bottom = lead_bottom * scale;
			}
		}

		b.x0 = x - border_left;
		b.x1 = x + padding_width + border_right;
		b.y0 = y + lead_top - border_top;
		b.y1 = y + padding_height - lead_bottom + border_bottom;

		p.x0 = b.x0 < r.x0 ? r.x0 : b.x0;
		p.x1 = b.x1 < r.x1 ? b.x1 : r.x1;
		p.y0 = b.y0 < r.y0 ? r.y0 : b.y0;
		p.y1 = b.y1 < r.y1 ? b.y1 : r.y1;
		/* A block inside the inline carries the rest of the run
		 * into a later inline container (box_inline_run_next): its
		 * coordinates are that container's, shifted by ib_dx/ib_dy,
		 * and entering it starts a new fragment just as a wrap
		 * does. */
		ib_split = box_inline_run_is_split(box);
		ib_dx = ib_dy = 0;
		ib_ic = box->parent;
		for (ib = box; ib; ib = ib_split ?
				box_inline_run_next(ib, &ib_dx, &ib_dy) :
				ib->next) {
			bool ib_crossed = ib->parent != ib_ic;

			ib_ic = ib->parent;
			/* to get extents of rectangle(s) associated with
			 * inline, cycle though all boxes in inline, skipping
			 * over floats */
			if (ib->type == BOX_FLOAT_LEFT ||
					ib->type == BOX_FLOAT_RIGHT)
				continue;
			if (scale == 1.0) {
				ib_x = x_parent + ib_dx + ib->x;
				ib_y = y_parent + ib_dy + ib->y;
				ib_p_width = ib->padding[LEFT] + ib->width +
						ib->padding[RIGHT];
				ib_b_left = ib->border[LEFT].width;
				ib_b_right = ib->border[RIGHT].width;
			} else {
				ib_x = (x_parent + ib_dx + ib->x) * scale;
				ib_y = (y_parent + ib_dy + ib->y) * scale;
				ib_p_width = (ib->padding[LEFT] + ib->width +
						ib->padding[RIGHT]) * scale;
				ib_b_left = ib->border[LEFT].width * scale;
				ib_b_right = ib->border[RIGHT].width * scale;
			}

			if (((ib->flags & NEW_LINE) || ib_crossed) &&
					ib != box) {
				/* inline element has wrapped, plot background
				 * and borders */
				html_redraw_box_shadow(box, html, false,
						b.x0, b.y0, b.x1 - b.x0,
						b.y1 - b.y0, &r, clip, ctx);
				if (!html_redraw_inline_background(
						x, b.y0 + border_top, box,
						scale, &p, b,
						first, false,
						&current_background_color,
						&html->unit_len_ctx, ctx))
					return false;
				/* restore previous graphics window */
				if (ctx->plot->clip(ctx, &r) != NSERROR_OK)
					return false;
				if (!html_redraw_inline_borders(box, b, &r,
						scale, first, false,
						current_background_color, ctx))
					return false;
				/* reset coords */
				b.x0 = ib_x - ib_b_left;
				b.y0 = ib_y + lead_top - border_top -
						padding_top;
				b.y1 = ib_y + padding_height - padding_top -
						lead_bottom + border_bottom;

				p.x0 = b.x0 < r.x0 ? r.x0 : b.x0;
				p.y0 = b.y0 < r.y0 ? r.y0 : b.y0;
				p.y1 = b.y1 < r.y1 ? b.y1 : r.y1;

				first = false;
			}

			/* increase width for current box */
			b.x1 = ib_x + ib_p_width + ib_b_right;
			p.x1 = b.x1 < r.x1 ? b.x1 : r.x1;

			if (ib == box->inline_end)
				/* reached end of BOX_INLINE span */
				break;
		}
		/* plot background and borders for last rectangle of
		 * the inline.
		 *
		 * The origin is the top of the trimmed CONTENT AREA (b.y0 is
		 * its border edge), not the top of the line box: a
		 * `background-position` length is measured from the same box
		 * the background is painted in. webkit.org's "Read more"
		 * chevron is `background-position-y: 0.6rem` on an <a> with
		 * `line-height: 3rem`, so measuring from the line box put it
		 * a half-leading -- here 5px on an 8px icon -- above the
		 * text it labels.
		 *
		 * The outer shadow is cast from the same rectangle, under it.
		 * Cast from the box's own geometry it was the first fragment
		 * at full line height: xkcd.com's comicNav buttons
		 * (`box-shadow: 0 0 5px 0 gray` on an inline <a> with
		 * padding) wore a grey plate shorter than the button and
		 * shifted up-left from it (2026-09-11). */
		html_redraw_box_shadow(box, html, false, b.x0, b.y0,
				b.x1 - b.x0, b.y1 - b.y0, &r, clip, ctx);
		if (!html_redraw_inline_background(x, b.y0 + border_top, box,
				scale, &p, b,
				first, true, &current_background_color,
				&html->unit_len_ctx, ctx))
			return false;
		/* restore previous graphics window */
		if (ctx->plot->clip(ctx, &r) != NSERROR_OK)
			return false;
		if (!html_redraw_inline_borders(box, b, &r, scale, first, true,
				current_background_color, ctx))
			return false;

	}

	/* Debug outlines */
	if (html_redraw_debug) {
		int margin_left, margin_right;
		int margin_top, margin_bottom;
		if (scale == 1.0) {
			/* avoid trivial fp maths */
			margin_left = box->margin[LEFT];
			margin_top = box->margin[TOP];
			margin_right = box->margin[RIGHT];
			margin_bottom = box->margin[BOTTOM];
		} else {
			margin_left = box->margin[LEFT] * scale;
			margin_top = box->margin[TOP] * scale;
			margin_right = box->margin[RIGHT] * scale;
			margin_bottom = box->margin[BOTTOM] * scale;
		}
		/* Content edge -- blue */
		rect.x0 = x + padding_left;
		rect.y0 = y + padding_top;
		rect.x1 = x + padding_left + width;
		rect.y1 = y + padding_top + height;
		if (ctx->plot->rectangle(ctx, plot_style_content_edge, &rect) != NSERROR_OK)
			return false;

		/* Padding edge -- red */
		rect.x0 = x;
		rect.y0 = y;
		rect.x1 = x + padding_width;
		rect.y1 = y + padding_height;
		if (ctx->plot->rectangle(ctx, plot_style_padding_edge, &rect) != NSERROR_OK)
			return false;

		/* Margin edge -- green */
		rect.x0 = x - border_left - margin_left;
		rect.y0 = y - border_top - margin_top;
		rect.x1 = x + padding_width + border_right + margin_right;
		rect.y1 = y + padding_height + border_bottom + margin_bottom;
		if (ctx->plot->rectangle(ctx, plot_style_margin_edge, &rect) != NSERROR_OK)
			return false;
	}

	/* clip to the padding edge for objects, or boxes with overflow hidden
	 * or scroll, unless it's the root element */
	bool traced_clip = false;
	if (box->parent != NULL) {
		bool need_clip = false;
		/* An <img> whose picture has not arrived -- a fetch still in
		 * flight, or one that failed -- but which declared its size
		 * holds that box open (REPLACE_DIM) and paints its alt text
		 * inside it, down at the box->text branch below. The text is
		 * not laid out to fit: it is one unbroken run that layout never
		 * measured, so anything longer than the reserved width would
		 * paint over whatever follows the image. Browsers clip the alt
		 * text to the box; so do we. */
		bool alt_in_box = (box->object == NULL) &&
				(box->flags & REPLACE_DIM) &&
				(box->text != NULL);

		if (box->object || box->flags & IFRAME || alt_in_box ||
				(overflow_x != CSS_OVERFLOW_VISIBLE &&
				 overflow_y != CSS_OVERFLOW_VISIBLE)) {
			r.x0 = x;
			r.y0 = y;
			r.x1 = x + padding_width -
				html_box_scrollbar_gutter(box, true);
			r.y1 = y + padding_height -
				html_box_scrollbar_gutter(box, false);
			if (r.x0 < clip->x0) r.x0 = clip->x0;
			if (r.y0 < clip->y0) r.y0 = clip->y0;
			if (clip->x1 < r.x1) r.x1 = clip->x1;
			if (clip->y1 < r.y1) r.y1 = clip->y1;
			if (has_css_clip) {
				if (r.x0 < css_clip_r.x0) r.x0 = css_clip_r.x0;
				if (r.y0 < css_clip_r.y0) r.y0 = css_clip_r.y0;
				if (css_clip_r.x1 < r.x1) r.x1 = css_clip_r.x1;
				if (css_clip_r.y1 < r.y1) r.y1 = css_clip_r.y1;
			}
			if (r.x1 <= r.x0 || r.y1 <= r.y0) {
				return (!ctx->plot->group_end ||
					(ctx->plot->group_end(ctx) == NSERROR_OK));
			}
			need_clip = true;

		} else if (overflow_x != CSS_OVERFLOW_VISIBLE) {
			r.x0 = x;
			r.y0 = clip->y0;
			r.x1 = x + padding_width -
				html_box_scrollbar_gutter(box, true);
			r.y1 = clip->y1;
			if (r.x0 < clip->x0) r.x0 = clip->x0;
			if (clip->x1 < r.x1) r.x1 = clip->x1;
			if (r.x1 <= r.x0) {
				return (!ctx->plot->group_end ||
					(ctx->plot->group_end(ctx) == NSERROR_OK));
			}
			need_clip = true;

		} else if (overflow_y != CSS_OVERFLOW_VISIBLE) {
			r.x0 = clip->x0;
			r.y0 = y;
			r.x1 = clip->x1;
			r.y1 = y + padding_height -
				html_box_scrollbar_gutter(box, false);
			if (r.y0 < clip->y0) r.y0 = clip->y0;
			if (clip->y1 < r.y1) r.y1 = clip->y1;
			if (r.y1 <= r.y0) {
				return (!ctx->plot->group_end ||
					(ctx->plot->group_end(ctx) == NSERROR_OK));
			}
			need_clip = true;
		}

		if (need_clip &&
		    (box->type == BOX_BLOCK ||
		     box->type == BOX_INLINE_BLOCK ||
		     box->type == BOX_TABLE_CELL || box->object ||
		     alt_in_box)) {
			if (ctx->plot->clip(ctx, &r) != NSERROR_OK)
				return false;
			traced_clip = true;
		}
	}

	/* TEMPORARY (git.kolibrios.org: the branch names paint below the
	 * scrolling dropdown, over the "View all branches" row). Records the
	 * clip a box was HANDED against the clip it hands its own children, for
	 * every box that clips and every child of one. If the escape is a lost
	 * plot clip, the item lines carry the scroll box's rect and the pixels
	 * still land outside it; if the items are painted from somewhere else
	 * entirely, their in= is the far ancestor's rect instead. */
	nsk_redraw_clip_trace_box(box, clip, &r, traced_clip);

	/* text decoration */
	if ((box->type != BOX_TEXT) &&
	    box->style &&
	    css_computed_text_decoration(box->style) !=	CSS_TEXT_DECORATION_NONE) {
		if (!html_redraw_text_decoration(box, x_parent, y_parent,
				scale, current_background_color,
				&html->unit_len_ctx, ctx))
			return false;
	}

	if (box->node != NULL) {
		exc = dom_html_element_get_tag_type(box->node, &tag_type);
		if (exc != DOM_NO_ERR) {
			tag_type = DOM_HTML_ELEMENT_TYPE__UNKNOWN;
		}
	} else {
		tag_type = DOM_HTML_ELEMENT_TYPE__UNKNOWN;
	}

	/* HUNTING google maps: a <canvas> box that never reaches the plot
	 * branch below -- because an object took priority, or REPLACE_DIM is
	 * absent -- paints nothing and looks exactly like a canvas that was
	 * never drawn into. */
	/* Per-paint census of <img> boxes, read out on the REDRAWFB end
	 * line (gui.c): drawn with a bitmap / object but zero box size /
	 * no object at all (alt text or blank). cnn.com showed its pictures,
	 * lost them all, then showed them again, and nothing in the log
	 * said which of the three states the boxes were in meanwhile. */
	if (tag_type == DOM_HTML_ELEMENT_TYPE_IMG) {
		extern int nsk_imgdraw_drawn, nsk_imgdraw_nosize,
			nsk_imgdraw_noobj;

		if (box->object == NULL)
			nsk_imgdraw_noobj++;
		else if (width == 0 || height == 0)
			nsk_imgdraw_nosize++;
		else
			nsk_imgdraw_drawn++;
	}

	if (tag_type == DOM_HTML_ELEMENT_TYPE_CANVAS) {
		extern void nsk_log(const char *);
		static int budget = 60;

		if (budget > 0) {
			char b[160];

			budget--;
			snprintf(b, sizeof(b),
				 "CVBOX node=%p wh=%dx%d dim=%d obj=%p "
				 "rd=%d\n",
				 (void *) box->node, width, height,
				 (box->flags & REPLACE_DIM) ? 1 : 0,
				 (void *) box->object,
				 (box->object && width != 0 && height != 0) ?
					1 : 0);
			nsk_log(b);
		}
	}

	if (box->object && width != 0 && height != 0) {
		struct content_redraw_data obj_data;
		bool obj_faded = false;
		int obj_opacity;
		int obj_invert;
		int obj_turns, obj_perm;
		bool obj_flip_x, obj_flip_y;

		x_scrolled = x - scrollbar_get_offset(box->scroll_x) * scale;
		y_scrolled = y - scrollbar_get_offset(box->scroll_y) * scale;

		obj_data.x = x_scrolled + padding_left;
		obj_data.y = y_scrolled + padding_top;
		obj_data.width = width;
		obj_data.height = height;
		obj_data.background_colour = current_background_color;
		obj_data.scale = scale;
		obj_data.repeat_x = false;
		obj_data.repeat_y = false;

		/* object-fit: crop or letterbox rather than stretch. Nested
		 * documents are laid out to their box, not scaled into it, so
		 * they are left alone. The overflow a `cover` produces is
		 * clipped by the padding-edge clip installed above, which is
		 * unconditional for object boxes with a parent. */
		if (content_get_type(box->object) != CONTENT_HTML &&
		    box->parent != NULL) {
			uint8_t fit = html_redraw_object_fit(box);

			if (fit != CSS_OBJECT_FIT_FILL) {
				int ox, oy, ow, oh;

				html_redraw_fit_object(fit, box->style,
					content_get_width(box->object),
					content_get_height(box->object),
					width, height,
					&ox, &oy, &ow, &oh);

				obj_data.x += ox;
				obj_data.y += oy;
				obj_data.width = ow;
				obj_data.height = oh;
			}
		}

		if (content_get_type(box->object) == CONTENT_HTML) {
			obj_data.x /= scale;
			obj_data.y /= scale;
		}

		/* A replaced element under `opacity` or `filter: invert()`
		 * goes through the same off-screen layer the backgrounds use
		 * -- the plot API has no global alpha and no way to recolour
		 * what a content draws, so the only way to fade or invert an
		 * image is to rasterise it and rewrite its pixels.
		 *
		 * brave.com's giant wordmark is an `opacity: .05` SVG behind
		 * the hero and was painting at full strength, straight over
		 * the headline. The invert half is how a site puts ONE black
		 * icon or wordmark on both a light and a dark background:
		 * abcnews.com's footer is `<img src=logo.svg>` (a black
		 * wordmark, no fill of its own) with `filter: invert(1)` over
		 * navy, and without this it stayed black on the dark band.
		 *
		 * Skipped when the box also has a background image: the two
		 * share one composite cache slot and would evict each other
		 * on every repaint. Nested documents are skipped too, since
		 * they are laid out to the box rather than drawn into it. */
		obj_opacity = html_redraw_group_opacity;
		obj_invert = html_filter_invert(box->style);

		/* A transform that is a permutation of the raster is applied
		 * to the object through the same off-screen composite: an
		 * icon flipped with `-scale-x-100`, or turned by `rotate-180`.
		 * A quarter turn of a non-square box would lose the corners
		 * that fall outside it, so those are left alone. */
		obj_turns = html_box_quarter_turns(box);
		if (obj_turns % 2 != 0 && width != height)
			obj_turns = 0;
		html_box_flips(box, &obj_flip_x, &obj_flip_y);
		obj_perm = obj_turns | (obj_flip_x ? 4 : 0) |
				(obj_flip_y ? 8 : 0);

		if ((obj_opacity < 255 || obj_invert != 0 || obj_perm != 0) &&
		    box->background == NULL &&
		    content_get_type(box->object) != CONTENT_HTML) {
			struct html_blend_ctx bctx;
			int lx = x_scrolled + padding_left;
			int ly = y_scrolled + padding_top;

			memset(&bctx, 0, sizeof(bctx));
			bctx.content = box->object;
			bctx.dx = obj_data.x - lx;
			bctx.dy = obj_data.y - ly;
			bctx.dw = obj_data.width;
			bctx.dh = obj_data.height;

			obj_faded = html_redraw_blended_bg(box,
					CSS_BLEND_MODE_NORMAL, obj_opacity,
					obj_invert, obj_perm,
					lx, ly, width, height, &bctx,
					current_background_color, &r, ctx);
		}

		if (obj_faded) {
			/* already painted through the layer */
		} else if (!content_redraw(box->object, &obj_data, &r, ctx)) {
			/* Show image fail */
			/* Unicode (U+FFFC) 'OBJECT REPLACEMENT CHARACTER' */
			const char *obj = "\xef\xbf\xbc";
			int obj_width;
			int obj_x = x + padding_left;
			nserror res;

			rect.x0 = x + padding_left;
			rect.y0 = y + padding_top;
			rect.x1 = x + padding_left + width - 1;
			rect.y1 = y + padding_top + height - 1;
			res = ctx->plot->rectangle(ctx, plot_style_broken_object, &rect);
			if (res != NSERROR_OK) {
				return false;
			}

			res = guit->layout->width(plot_fstyle_broken_object,
						  obj,
						  sizeof(obj) - 1,
						  &obj_width);
			if (res != NSERROR_OK) {
				obj_x += 1;
			} else {
				obj_x += width / 2 - obj_width / 2;
			}

			if (ctx->plot->text(ctx,
					    plot_fstyle_broken_object,
					    obj_x, y + padding_top +
					    font_baseline(plot_fstyle_broken_object,
							  height),
					    obj, sizeof(obj) - 1) != NSERROR_OK)
				return false;
		}
	} else if (tag_type == DOM_HTML_ELEMENT_TYPE_CANVAS &&
		   box->node != NULL &&
		   box->flags & REPLACE_DIM) {
		/* Canvas to draw */
		struct bitmap *bitmap = NULL;
		exc = dom_node_get_user_data(box->node,
					     corestring_dom___ns_key_canvas_node_data,
					     &bitmap);
		if (exc != DOM_NO_ERR) {
			bitmap = NULL;
		}
		/* HUNTING google maps: the tiles demonstrably land in a
		 * canvas bitmap (C2DIMG wrote=65536 per tile, opaque) and
		 * the map still paints white. Say which bitmap this box
		 * actually plots, and what is in the middle of it. */
		{
			extern void nsk_log(const char *);
			static int budget = 60;

			if (budget > 0) {
				char b[200];
				unsigned mid = 0;
				int bw = 0, bh = 0;

				budget--;
				if (bitmap != NULL) {
					const uint8_t *p =
						guit->bitmap->get_buffer(bitmap);
					size_t st = guit->bitmap->get_rowstride(bitmap);

					bw = guit->bitmap->get_width(bitmap);
					bh = guit->bitmap->get_height(bitmap);
					if (p != NULL) {
						p += (size_t)(bh / 2) * st +
						     (size_t)(bw / 2) * 4;
						mid = ((unsigned)p[0] << 24) |
						      ((unsigned)p[1] << 16) |
						      ((unsigned)p[2] << 8) | p[3];
					}
				}
				snprintf(b, sizeof(b),
					 "CVPLOT node=%p bm=%p bm=%dx%d "
					 "box=%dx%d at=%d,%d op=%d mid=%08x\n",
					 (void *) box->node, (void *) bitmap,
					 bw, bh, width, height,
					 x + padding_left, y + padding_top,
					 bitmap != NULL ?
					   (int) guit->bitmap->get_opaque(bitmap) : -1,
					 mid);
				nsk_log(b);
			}
		}
		if (bitmap != NULL &&
		    ctx->plot->bitmap(ctx, bitmap, x + padding_left, y + padding_top,
				      width, height, current_background_color,
				      BITMAPF_SMOOTH) != NSERROR_OK)
			return false;
	} else if (box->flags & (PROGRESS_BAR | METER_BAR) &&
			width > 0 && height > 0) {
		if (!html_redraw_bar(x + padding_left, y + padding_top,
				width, height, box, ctx))
			return false;

	} else if (box->flags & VIDEO_HOLDER && width > 0 && height > 0) {
		if (!html_redraw_video_holder(box, x + padding_left,
				y + padding_top, width, height, ctx))
			return false;

	} else if (box->iframe) {
		/* Offset is passed to browser window redraw unscaled */
		browser_window_redraw(box->iframe,
				x + padding_left,
				y + padding_top, &r, ctx);

	} else if (box->gadget && (box->gadget->type == GADGET_CHECKBOX ||
			box->gadget->type == GADGET_RADIO) &&
			box_appearance_is_none(box) == false) {
		/* The theme owns the whole border box, since neither the CSS
		 * border nor the background was painted for it above. Taking
		 * the padding too is what browsers do -- `appearance: auto`
		 * discards it -- and it is what keeps a heavily padded control
		 * (tomshardware's consent opt-ins) at its natural size instead
		 * of squeezed down to the NSK_WIDGET_MIN_SIDE floor. */
		int wx = x - border_left;
		int wy = y - border_top;
		int ww = border_left + padding_width + border_right;
		int wh = border_top + padding_height + border_bottom;

		if (box->gadget->type == GADGET_CHECKBOX) {
			if (!html_redraw_checkbox(wx, wy, ww, wh,
					box->gadget->selected,
					box->gadget->indeterminate,
					form_control_disabled(box->gadget),
					html_widget_accent(box->style), ctx))
				return false;
		} else {
			if (!html_redraw_radio(wx, wy, ww, wh,
					box->gadget->selected,
					form_control_disabled(box->gadget),
					html_widget_accent(box->style), ctx))
				return false;
		}

	} else if (box->gadget && box->gadget->type == GADGET_RANGE) {
		if (!html_redraw_range(x + padding_left, y + padding_top,
				width, height,
				form_range_fraction(box->gadget),
				box_appearance_is_none(box) == false,
				form_control_disabled(box->gadget),
				html_widget_accent(box->style), ctx))
			return false;

	} else if (box->gadget && box->gadget->type == GADGET_FILE) {
		if (!html_redraw_file(x + padding_left, y + padding_top,
				width, height, box, scale,
				current_background_color, &html->unit_len_ctx, ctx))
			return false;

	} else if (box->gadget &&
			(box->gadget->type == GADGET_TEXTAREA ||
			box->gadget->type == GADGET_PASSWORD ||
			box->gadget->type == GADGET_TEXTBOX)) {
		textarea_redraw(box->gadget->data.text.ta, x, y,
				current_background_color, scale, &r, ctx);

	} else if (box->text) {
		uint64_t tt0;

		if (self_t0 != 0) {
			self_ns += nsk_prof_tsc() - self_t0;
			tt0 = nsk_prof_tsc();
		} else {
			tt0 = 0;
		}
		if (!html_redraw_text_box(html, box, x, y, &r, scale,
				current_background_color, ctx))
			return false;
		if (self_t0 != 0) {
			nsk_prof_cycles[NSK_PROF_REDRAW_TEXTBOX] +=
					nsk_prof_tsc() - tt0;
			nsk_prof_calls[NSK_PROF_REDRAW_TEXTBOX]++;
			self_t0 = nsk_prof_tsc();
		}

	} else {
		if (self_t0 != 0) {
			self_ns += nsk_prof_tsc() - self_t0;
		}
		/* A dropdown's arrow. Drawn HERE rather than as a branch of
		 * its own further up, because this final `else` is the only
		 * arm of the chain that goes on to paint the box's children --
		 * and a select's children are its option label. Taking a
		 * branch above cost every dropdown its text. A list box has
		 * no menu behind it and gets no arrow; neither does a control
		 * the author is drawing themselves. */
		if (box->gadget != NULL &&
				box->gadget->type == GADGET_SELECT &&
				form_control_is_listbox(box->gadget) == false &&
				box_appearance_is_none(box) == false &&
				width > 0 && height > 0) {
			css_color acol;
			colour arrow;

			css_computed_color(box->style, &acol);
			arrow = nscss_color_to_ns(acol);

			if (form_control_disabled(box->gadget)) {
				arrow = blend_colour(current_background_color,
						arrow);
			}

			if (!html_redraw_select_arrow(x + padding_left,
					y + padding_top, width, height,
					arrow, ctx))
				return false;
		}

		if (!html_redraw_select_listbox(box, x, y, padding_width,
				scale, ctx))
			return false;
		if ((box->flags & IS_MULTICOL) != 0 &&
				!html_redraw_column_rules(html, box, x, y, scale,
						ctx))
			return false;
		if (!html_redraw_box_children(html, box, x_parent, y_parent, &r,
				scale, current_background_color, ctx))
			return false;
		if (self_t0 != 0) {
			self_t0 = nsk_prof_tsc();
		}
	}

	/* The button face's bevel: a light line just inside the top border and
	 * a dark one just inside the bottom. The ramp alone reads as flat at
	 * the ~20px a button actually is -- two pixels of contrast at the
	 * edges are what make it look raised.
	 *
	 * Drawn on the PADDING box, which is exactly one border inside the
	 * frame, and corner to corner -- the UA face has square corners, so
	 * there is no curve for an end pixel to poke out of and no reason to
	 * inset. After the label rather than before it: the label never
	 * reaches the outermost row, and the press wash below then dims the
	 * highlight along with everything else, which is what a pressed button
	 * should look like. */
	if ((box->flags & UA_BUTTON_FACE) &&
			padding_width > 8 && padding_height > 4) {
		static const plot_style_t bevel_top = {
			.fill_type = PLOT_OP_TYPE_SOLID,
			.fill_colour = 0x00ffffff,
			.stroke_type = PLOT_OP_TYPE_NONE,
		};
		plot_style_t bevel_bottom = {
			.fill_type = PLOT_OP_TYPE_SOLID,
			.stroke_type = PLOT_OP_TYPE_NONE,
		};
		css_color face, shade;

		/* The shade below is the face itself, darkened -- grey under
		 * the system face, blue under a default action's -- so the
		 * accent button is the same button and not a flat blue slab.
		 * box_construct only sets the flag for a face colour it
		 * recognises, so this cannot pick up an author's background. */
		if (css_computed_background_color(box->style, &face) !=
				CSS_BACKGROUND_COLOR_COLOR)
			face = UA_FACE_GREY;
		shade = ua_face_shade(face & 0xffffff, -53) | 0xff000000;
		bevel_bottom.fill_colour = nscss_color_to_ns(shade);

		rect.x0 = x;
		rect.x1 = x + padding_width;
		rect.y0 = y;
		rect.y1 = y + 1;
		if (ctx->plot->rectangle(ctx, &bevel_top, &rect) != NSERROR_OK)
			return false;

		rect.y0 = y + padding_height - 1;
		rect.y1 = y + padding_height;
		if (ctx->plot->rectangle(ctx, &bevel_bottom, &rect) !=
				NSERROR_OK)
			return false;
	}

	/* A button under the pointer, or held down, wears a wash over its
	 * padding box, label and all. Neither :hover nor :active is
	 * implemented -- both callbacks answer false and nothing restyles on
	 * a mouse event -- so the feedback is painted rather than cascaded,
	 * which has the side benefit of showing up on a button the author
	 * styled from scratch. interaction.c owns the two node slots. */
	if (box->gadget != NULL && box->node != NULL &&
			(box->node == html->pressed_node ||
			 box->node == html->hovered_node)) {
		/* NetSurf colours carry an inverse alpha, so the byte is how
		 * much of the black to LEAVE OUT: a quarter of it under the
		 * press, a twentieth under the pointer alone. */
		static const plot_style_t press_wash = {
			.fill_type = PLOT_OP_TYPE_SOLID,
			.fill_colour = 0xc0000000,
			.stroke_type = PLOT_OP_TYPE_NONE,
		};
		static const plot_style_t hover_wash = {
			.fill_type = PLOT_OP_TYPE_SOLID,
			.fill_colour = 0xf3000000,
			.stroke_type = PLOT_OP_TYPE_NONE,
		};

		rect.x0 = x;
		rect.y0 = y;
		rect.x1 = x + padding_width;
		rect.y1 = y + padding_height;

		if (ctx->plot->rectangle(ctx,
				(box->node == html->pressed_node) ?
					&press_wash : &hover_wash,
				&rect) != NSERROR_OK)
			return false;
	}

	if (box->type == BOX_BLOCK || box->type == BOX_INLINE_BLOCK ||
			box->type == BOX_TABLE_CELL || box->type == BOX_INLINE)
		if (ctx->plot->clip(ctx, clip) != NSERROR_OK)
			return false;

	/* list marker */
	if (box->list_marker) {
		if (!html_redraw_box(html, box->list_marker,
				x_parent + box->x -
				scrollbar_get_offset(box->scroll_x),
				y_parent + box->y -
				scrollbar_get_offset(box->scroll_y),
				clip, scale, current_background_color, ctx))
			return false;
	}

	/* scrollbars. Which boxes get them, and on which axis, is
	 * box_ensure_scrollbars()' decision -- shared with the CSSOM-view
	 * bindings, which have to answer element.scrollTop before the box has
	 * ever been painted.
	 */
	{
		nserror res = box_ensure_scrollbars((struct content *)html, box);

		if (res != NSERROR_OK) {
			NSLOG(netsurf, INFO, "%s", messages_get_errorcode(res));
			return false;
		}

		/* scrollbar-color: the box's own, currentcolor being its
		 * `color` (CSS Scrollbars 1 section 2.1) */
		if (box->style != NULL &&
				(box->scroll_x != NULL || box->scroll_y != NULL)) {
			css_color ct = 0, ck = 0, cur = 0;
			uint8_t types[2];
			bool custom = css_computed_scrollbar_color(box->style,
					&ct, &ck, types) ==
					CSS_SCROLLBAR_COLOR_COLORS;

			if (custom) {
				css_computed_color(box->style, &cur);
				if (types[0] ==
						CSS_SCROLLBAR_COLOUR_CURRENT_COLOR)
					ct = cur;
				if (types[1] ==
						CSS_SCROLLBAR_COLOUR_CURRENT_COLOR)
					ck = cur;
			}
			scrollbar_set_colours(box->scroll_x, custom,
					nscss_color_to_ns(ct),
					nscss_color_to_ns(ck));
			scrollbar_set_colours(box->scroll_y, custom,
					nscss_color_to_ns(ct),
					nscss_color_to_ns(ck));
		}

		/* HUNTING (chatgpt.com: the thread's scrollbar keeps appearing
		 * and disappearing while an answer streams in). Say when an
		 * overflow-y:auto/scroll element's bar changes between drawn,
		 * absent and hidden -- once per change, per element. */
		if (box->node != NULL && box->style != NULL &&
		    box->type != BOX_TEXT && box->type != BOX_INLINE_END &&
		    (box_used_overflow_y(box) == CSS_OVERFLOW_AUTO ||
		     box_used_overflow_y(box) == CSS_OVERFLOW_SCROLL)) {
			extern void nsk_log(const char *);
			static struct {
				void *node;
				int st;
			} seen[16];
			static int seen_next = 0, budget = 200;
			int st = box->scroll_y == NULL ? 0 :
				box_scrollbars_hidden(box) ? 2 : 1;
			int k;

			for (k = 0; k < 16 && seen[k].node != box->node; k++)
				;
			if (k == 16) {
				k = seen_next;
				seen_next = (seen_next + 1) % 16;
				seen[k].node = box->node;
				seen[k].st = -1;
			}
			if (seen[k].st != st && budget > 0) {
				dom_string *v = NULL;
				char tag[16] = "?", cls[40] = "", s[200];

				budget--;
				if (dom_node_get_node_name(box->node, &v) ==
						DOM_NO_ERR && v != NULL) {
					snprintf(tag, sizeof(tag), "%.15s",
						 dom_string_data(v));
					dom_string_unref(v);
					v = NULL;
				}
				if (dom_element_get_attribute(
						(dom_element *) box->node,
						corestring_dom_class, &v) ==
						DOM_NO_ERR && v != NULL) {
					snprintf(cls, sizeof(cls), "%.39s",
						 dom_string_data(v));
					dom_string_unref(v);
				}
				snprintf(s, sizeof(s),
					 "SCRLPAINT <%s> %s->%s h=%d sy1=%d "
					 "off=%d cls=%s\n", tag,
					 seen[k].st == 1 ? "drawn" :
					 seen[k].st == 2 ? "hidden" :
					 seen[k].st == 0 ? "nobar" : "new",
					 st == 1 ? "drawn" :
					 st == 2 ? "hidden" : "nobar",
					 box->height, box->scroll_y1,
					 box->scroll_y != NULL ?
					 scrollbar_get_offset(box->scroll_y) : -1,
					 cls);
				nsk_log(s);
			}
			seen[k].st = st;
		}

		/* The bars go in the box's OWN clip, not the one its children
		 * were painted in. That one has the bar's strip taken off
		 * (html_box_scrollbar_gutter()), and the restore above only
		 * runs for block, inline-block, table-cell and inline boxes --
		 * so a flex or grid scroller plotted its bar entirely clipped
		 * away. It showed only in the frame that CREATED the bar, whose
		 * children had been clipped while there was no strip to take
		 * off: chatgpt's thread (a flex column) had no scrollbar at
		 * rest and flashed one on every re-box while an answer
		 * streamed in. */
		if ((box->scroll_x != NULL || box->scroll_y != NULL) &&
		    ctx->plot->clip(ctx, clip) != NSERROR_OK)
			return false;

		/* scrollbar-width:none -- the objects exist (they hold the
		 * scroll offset), the bars are not drawn. */
		if (box->scroll_x != NULL && !box_scrollbars_hidden(box))
			scrollbar_redraw(box->scroll_x,
					x_parent + box->x,
					y_parent + box->y + box->padding[TOP] +
					box->height + box->padding[BOTTOM] -
					SCROLLBAR_WIDTH, clip, scale, ctx);
		if (box->scroll_y != NULL && !box_scrollbars_hidden(box)) {
			/* HUNTING (chatgpt thread bar flickers while the
			 * answer streams): remember where the tallest bar of
			 * this frame went, so fb_redraw() can read those
			 * pixels back once the whole frame is down. */
			extern int nsk_barprobe_x, nsk_barprobe_y,
				   nsk_barprobe_len, nsk_barprobe_drawn;
			int blen = box->padding[TOP] + box->height +
				box->padding[BOTTOM];

			if (blen >= 300 && blen >= nsk_barprobe_len) {
				nsk_barprobe_x = x_parent + box->x +
					box->padding[LEFT] + box->width +
					box->padding[RIGHT] - SCROLLBAR_WIDTH;
				nsk_barprobe_y = y_parent + box->y;
				nsk_barprobe_len = blen;
				nsk_barprobe_drawn++;
			}
			scrollbar_redraw(box->scroll_y,
					x_parent + box->x + box->padding[LEFT] +
					box->width + box->padding[RIGHT] -
					SCROLLBAR_WIDTH,
					y_parent + box->y, clip, scale, ctx);
		}
	}

	if (box->type == BOX_BLOCK || box->type == BOX_INLINE_BLOCK ||
	    box->type == BOX_TABLE_CELL || box->type == BOX_INLINE) {
		if (ctx->plot->clip(ctx, clip) != NSERROR_OK)
			return false;
	}

	/* `overflow: hidden` (or an <img>, or an iframe) on a rounded box: the
	 * subtree has been painted, clipped to the padding RECTANGLE, so a
	 * child that fills the box -- an avatar's picture, a card's cover
	 * photo -- still has square corners standing outside the rounded
	 * shape. Cut them off now. See html_redraw_round_clip() for what the
	 * backdrop test is protecting against. */
	if (box->parent != NULL && box->style != NULL && !backdrop_imaged &&
	    (box->object != NULL || (box->flags & IFRAME) != 0 ||
	     (overflow_x != CSS_OVERFLOW_VISIBLE &&
	      overflow_y != CSS_OVERFLOW_VISIBLE))) {
		if (ctx->plot->clip(ctx, clip) != NSERROR_OK)
			return false;

		html_redraw_round_clip(box, &html->unit_len_ctx,
				x - border_left, y - border_top,
				border_left + padding_width + border_right,
				border_top + padding_height + border_bottom,
				border_left, border_top, border_right,
				border_bottom, backdrop, clip, ctx);
	}

	/* The inset outline deferred above: over the children, as CSS
	 * Overflow 3 has it (the outline is painted after the element's
	 * content and descendants). */
	if (box->type != BOX_TEXT && box->type != BOX_INLINE_END &&
			box->type != BOX_BR && box->type != BOX_INLINE &&
			html_outline_is_inset(box, html)) {
		if (ctx->plot->clip(ctx, clip) != NSERROR_OK)
			return false;
		html_redraw_outline(box, html,
				x - border_left, y - border_top,
				border_left + padding_width + border_right,
				border_top + padding_height + border_bottom,
				clip, clip, ctx);
	}

	if (self_t0 != 0) {
		self_ns += nsk_prof_tsc() - self_t0;
		nsk_prof_cycles[NSK_PROF_REDRAW_SELF] += self_ns;
		nsk_prof_calls[NSK_PROF_REDRAW_SELF]++;
	}
	return ((!plot->group_end) || (ctx->plot->group_end(ctx) == NSERROR_OK));
}

/**
 * Draw a CONTENT_HTML using the current set of plotters (plot).
 *
 * \param  c	 content of type CONTENT_HTML
 * \param  data	 redraw data for this content redraw
 * \param  clip	 current clip region
 * \param  ctx	 current redraw context
 * \return true if successful, false otherwise
 *
 * x, y, clip_[xy][01] are in target coordinates.
 */

/* TEMPORARY: see the call in html_redraw(). Logs every out-of-flow box with
 * its document coordinates, so the frame that puts a popup in the corner is
 * distinguishable from the one that puts it where it belongs. */
void nsk_redraw_trace_boxes(struct box *box);
void nsk_redraw_trace_boxes(struct box *box)
{
	extern int nsk_dom_trace_ever;
	extern void nsk_dom_trace_always(const char *, const char *);
	struct box *child;

	if (box == NULL || nsk_dom_trace_ever == 0)
		return;

	if (box->style != NULL && box->node != NULL) {
		enum css_position_e pos = css_computed_position(box->style);

		if (pos == CSS_POSITION_ABSOLUTE || pos == CSS_POSITION_FIXED) {
			dom_string *cls = NULL;
			char b[256];
			int x = 0, y = 0;

			box_coords(box, &x, &y);
			dom_element_get_attribute((dom_element *)box->node,
						  corestring_dom_class, &cls);
			char chain[128];
			int cl = 0;
			struct box *up;

			/* TEMPORARY (vetka: the pieces jump 8px down and
			 * back on every click): an out-of-flow box moves
			 * because an ancestor's height changed under it, so
			 * name the chain that placed it -- own offset and
			 * height at each level, nearest first. */
			chain[0] = '\0';
			for (up = box; up != NULL && cl < 100 &&
					up->parent != NULL; up = up->parent) {
				cl += snprintf(chain + cl, sizeof(chain) - cl,
					       "%d+%d%s(%d) ", up->y,
					       up->height,
					       up->type == BOX_INLINE_CONTAINER ?
							"ic" : "",
					       (int) up->type);
			}

			snprintf(b, sizeof(b),
				 "%s x=%d y=%d w=%d h=%d vis=%d cls=[%s] up=%s",
				 pos == CSS_POSITION_FIXED ? "fixed" : "abs",
				 x, y, box->width, box->height,
				 (int)css_computed_visibility(box->style),
				 cls != NULL ? dom_string_data(cls) : "-",
				 chain);
			if (cls != NULL)
				dom_string_unref(cls);
			nsk_dom_trace_always("  box", b);
		}
	}

	for (child = box->children; child != NULL; child = child->next)
		nsk_redraw_trace_boxes(child);
	for (child = box->float_children; child != NULL;
	     child = child->next_float)
		nsk_redraw_trace_boxes(child);
}

static bool html_redraw_doc(struct content *c,
		struct content_redraw_data *data,
		const struct rect *clip, const struct redraw_context *ctx);

bool html_redraw(struct content *c, struct content_redraw_data *data,
		const struct rect *clip, const struct redraw_context *ctx)
{
	html_content *html = (html_content *) c;
	const bool was_on = nsk_pins.on;
	const int was_cur = nsk_pins.cur;
	bool ok;

	/* Pinned areas are the window's: recorded by the paint that goes to
	 * the screen, of the document the window scrolls -- not by a
	 * thumbnail, and not by an iframe, whose fixed boxes ride its frame. */
	nsk_pins.on = false;
	nsk_pins.cur = -1;
	if (nsk_pin_depth == 0 && nsk_pin_layer == 0 && ctx->interactive) {
		const float s = (data->scale > 0.0f) ? data->scale : 1.0f;
		const int vh = (html->layout_viewport_height > 0) ?
				html->layout_viewport_height : 0;

		if (nsk_pins.owner != html) {
			nsk_pins.owner = html;
			nsk_pins.n = 0;
		}
		nsk_pins.port_y0 = data->y + data->scroll_y;
		nsk_pins.port_y1 = nsk_pins.port_y0 + vh;
		nsk_pins.vx = (int) ((data->x + data->scroll_x) * s);
		nsk_pins.vy = (int) (nsk_pins.port_y0 * s);
		nsk_pins.scroll = data->scroll_y;
		/* A repaint of the whole viewport sees every pinned box
		 * there is; a partial one only adds to what is known. */
		if (clip->x0 <= nsk_pins.vx && clip->y0 <= nsk_pins.vy &&
		    clip->y1 >= (int) (nsk_pins.port_y1 * s))
			nsk_pins.n = 0;
		/* The same test the front end scrolls by: without such a
		 * box it moves pixels freely and asks for nothing. */
		nsk_pins.on = html->has_fixed_boxes;
		if (!nsk_pins.on)
			nsk_pins.n = 0;
	}

	nsk_pin_depth++;
	ok = html_redraw_doc(c, data, clip, ctx);
	nsk_pin_depth--;
	nsk_pins.on = was_on;
	nsk_pins.cur = was_cur;
	return ok;
}

static bool html_redraw_doc(struct content *c,
		struct content_redraw_data *data,
		const struct rect *clip, const struct redraw_context *ctx)
{
	html_content *html = (html_content *) c;
	struct box *box;
	bool result = true;
	bool select, select_only;
	plot_style_t pstyle_fill_bg = {
		.fill_type = PLOT_OP_TYPE_SOLID,
		.fill_colour = data->background_colour,
	};

	/* Never paint a tree that has unapplied mutations.
	 *
	 * A style written from JS only reaches layout at the next re-box, and
	 * that is debounced by tens of milliseconds -- while redraws keep
	 * arriving on their own (an image finishing, a scroll). Every one of
	 * them painted the stale tree. Gitea's clone popup is the visible
	 * case: it is shown first and positioned by a second style write, so
	 * it was painted repeatedly at (0,0) -- the top-left corner -- until
	 * the debounce finally expired and it jumped to (419,235).
	 *
	 * Browsers resolve style and layout before each paint, so the corner
	 * frame never exists. Do the same: run the pending re-box here, then
	 * take the layout. The flush is a no-op when nothing is pending, it
	 * refuses to run inside another conversion, and being a synchronous
	 * one it defers its own repaint rather than recursing into this.
	 *
	 * One exception, and it is the browser's own rule, not a budget: a
	 * script's inline <style> applies synchronously in a browser, so
	 * there is no frame in which the old sheet is gone and the new one
	 * not yet there. Here the inline sheet goes through the x-ns-css
	 * fetcher, and a paint landing in that window flushed a FULL re-box
	 * against the incomplete sheet set -- speedtest.net's theme toggle
	 * swapped its emotion sheet and paid two 1.4s rebuilds, the first
	 * one without the new rules (`SELCTX skip-inflight i=8` inside the
	 * REDRAWFB bracket). While an inline sheet is in flight the paint
	 * shows the previous tree instead, which is the frame a browser
	 * would show too; the sheet's own completion schedules the rebuild
	 * that this one would have been, and the wait is bounded (see
	 * html_css_inline_sheet_inflight). Network <link> sheets do not
	 * hold the paint. */
	if (html->kos_reconvert_pending &&
	    html_css_inline_sheet_inflight(html)) {
		/* stale frame by choice; see above */
	} else {
		html_kos_flush_reconvert(html);
	}

	/* Remember where the viewport is, for the fixed boxes below and for
	 * the hit test that answers the next click on one of them. */
	html->fixed_ox = data->scroll_x;
	html->fixed_oy = data->scroll_y;

	/* The outermost scrollport, for `position: sticky` boxes that are not
	 * inside one of their own -- which is most of them, since a sticky
	 * header sticks to the window. The document origin is at data->y and
	 * the scroll has already been taken off it, so adding it back gives
	 * where the viewport's top edge lands in the walk's coordinates. */
	nsk_stickyport.valid = true;
	nsk_stickyport.y0 = data->y + data->scroll_y;
	nsk_stickyport.y1 = nsk_stickyport.y0 +
			((html->layout_viewport_height > 0) ?
			 html->layout_viewport_height : 0);
	if (nsk_stickyport.y1 <= nsk_stickyport.y0)
		nsk_stickyport.valid = false;
	html->fixed_scale = (data->scale > 0.0f) ? data->scale : 1.0f;
	html->fixed_clip = *clip;

	box = html->layout;
	assert(box);
	{
		extern void nsk_log(const char *);
		extern unsigned int nsk_paint_boxes;
		static int budget = 60;

		nsk_paint_boxes = 0;
		if (budget > 0 && content__get_status(c) != CONTENT_STATUS_DONE) {
			char b[160];

			budget--;
			snprintf(b, sizeof(b),
				 "HTMLPAINT st=%d root=%p %dx%d at %d,%d kids=%p style=%p ever=%d x=%d y=%d\n",
				 (int) content__get_status(c), (void *) box,
				 box->width, box->height, box->x, box->y,
				 (void *) box->children, (void *) box->style,
				 (int) html->kos_ever_had_layout,
				 data->x, data->y);
			nsk_log(b);
		}
	}

	/* color-scheme: dark on the root element, with no light alternative
	 * for this (light) user agent to prefer, asks for the dark canvas
	 * (CSS Color Adjust 1 section 2.2). Chromium's Canvas in the dark
	 * scheme is #121212. A background the document sets itself replaces
	 * this below, as it does the frontend's colour. */
	if (html->unit_len_ctx.root_style != NULL) {
		lwc_string **idents = NULL;
		uint8_t cs = css_computed_color_scheme(
				html->unit_len_ctx.root_style, &idents);

		if ((cs & CSS_COLOR_SCHEME_DARK) &&
				(cs & CSS_COLOR_SCHEME_LIGHT) == 0 &&
				cs != CSS_COLOR_SCHEME_INHERIT)
			pstyle_fill_bg.fill_colour = 0x121212;
	}

	/* TEMPORARY: report where the out-of-flow boxes are on every paint,
	 * so two consecutive paints of a popup can be compared directly --
	 * which one draws it in the corner, and what moved between them.
	 * Budget-gated by the click trace, same as the rest. */
	{
		extern int nsk_dom_trace_ever;
		extern void nsk_redraw_trace_boxes(struct box *);

		if (nsk_dom_trace_ever != 0) {
			extern void nsk_dom_trace_always(const char *,
							 const char *);
			nsk_dom_trace_always("paint", "---");
			nsk_redraw_trace_boxes(box);
		}
	}

	/* The select menu needs special treating because, when opened, it
	 * reaches beyond its layout box.
	 */
	select = false;
	select_only = false;
	if (ctx->interactive && html->visible_select_menu != NULL) {
		struct form_control *control = html->visible_select_menu;
		select = true;
		/* check if the redraw rectangle is completely inside of the
		   select menu */
		select_only = form_clip_inside_select_menu(control,
				data->scale, clip);
	}

	if (!select_only) {
		/* clear to background colour */
		result = (ctx->plot->clip(ctx, clip) == NSERROR_OK);

		/* The canvas takes the ROOT element's background; body's is
		 * only propagated to it when the root paints nothing of its
		 * own (CSS 2.1 14.2). Only body's was ever consulted -- see
		 * box_body() -- so a page that colours :root and gives <body>
		 * a different colour had the whole window painted in body's.
		 * Acid3 is silver over white, and the white ran to the edges
		 * of the window instead of stopping at the page. */
		if (box != NULL && box->style != NULL) {
			css_color rootcol = 0;

			css_computed_background_color(box->style, &rootcol);
			if (nscss_color_is_transparent(rootcol) == false) {
				pstyle_fill_bg.fill_colour =
					nscss_color_to_ns(rootcol);
			} else if (html->background_colour != NS_TRANSPARENT) {
				pstyle_fill_bg.fill_colour =
					html->background_colour;
			}
		} else if (html->background_colour != NS_TRANSPARENT) {
			pstyle_fill_bg.fill_colour = html->background_colour;
		}

		/* A transparent canvas is what an IFRAME whose document paints
		 * no background of its own is handed (browser_window_redraw()):
		 * whatever is underneath in the PARENT document must show
		 * through, so paint nothing at all. Boxes below still composite
		 * against white -- it is the only guess available here, and the
		 * one every plotter made before this was skippable. */
		if (pstyle_fill_bg.fill_colour != NS_TRANSPARENT) {
			result &= (ctx->plot->rectangle(ctx, &pstyle_fill_bg,
					clip) == NSERROR_OK);
		}

		result &= html_redraw_box(html, box, data->x, data->y, clip,
				data->scale,
				pstyle_fill_bg.fill_colour == NS_TRANSPARENT ?
					0xFFFFFF : pstyle_fill_bg.fill_colour,
				ctx);
	}

	if (select) {
		int menu_x, menu_y;
		box = html->visible_select_menu->box;
		box_coords(box, &menu_x, &menu_y);

		menu_x -= box->border[LEFT].width;
		menu_y += box->height + box->border[BOTTOM].width +
				box->padding[BOTTOM] + box->padding[TOP];
		result &= form_redraw_select_menu(html->visible_select_menu,
				data->x + menu_x, data->y + menu_y,
				data->scale, clip, ctx);
	}

	{
		extern void nsk_log(const char *);
		extern unsigned int nsk_paint_boxes;
		static int budget = 60;

		if (budget > 0 && content__get_status(c) != CONTENT_STATUS_DONE) {
			char b[64];

			budget--;
			snprintf(b, sizeof(b), "HTMLPAINT end boxes=%u\n",
				 nsk_paint_boxes);
			nsk_log(b);
		}
	}
	return result;

}

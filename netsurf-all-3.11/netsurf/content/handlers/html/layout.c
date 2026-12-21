/*
 * Copyright 2005 Richard Wilson <info@tinct.net>
 * Copyright 2006 James Bursa <bursa@users.sourceforge.net>
 * Copyright 2008 Michael Drake <tlsa@netsurf-browser.org>
 * Copyright 2003 Phil Mellor <monkeyson@users.sourceforge.net>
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
 * HTML layout implementation.
 *
 * Layout is carried out in two stages:
 *
 * 1. + calculation of minimum / maximum box widths, and
 *    + determination of whether block level boxes will have >zero height
 *
 * 2. + layout (position and dimensions)
 *
 * In most cases the functions for the two stages are a corresponding pair
 * layout_minmax_X() and layout_X().
 */

#include <assert.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <dom/dom.h>

#include "utils/log.h"
#include "utils/talloc.h"
#include "utils/utils.h"
#include "utils/linebreak.h"
#include "utils/utf8.h"
#include "utils/nsoption.h"
#include "utils/corestrings.h"
#include "utils/nsurl.h"
#include "netsurf/inttypes.h"
#include "netsurf/content.h"
#include "netsurf/browser_window.h"
#include "netsurf/layout.h"
#include "content/content.h"
#include "content/content_protected.h"
#include "css/utils.h"
#include "css/customprops.h"
#include "desktop/scrollbar.h"
#include "desktop/textarea.h"

#include "html/html.h"
#include "html/html_save.h"
#include "html/private.h"
#include "html/box.h"
#include "html/box_construct.h"
#include "html/box_inspect.h"
#include "html/font.h"
#include "html/form_internal.h"
#include "html/layout.h"
#include "html/layout_internal.h"
#include "html/table.h"
#include "kolibrios/kolibri_prof.h"
#include "content/fetchers/https_kolibri.h"
#include "kolibrios/kolibri_debug.h"

/** Array of per-side access functions for computed style margins. */
const css_len_func margin_funcs[4] = {
	[TOP]    = css_computed_margin_top,
	[RIGHT]  = css_computed_margin_right,
	[BOTTOM] = css_computed_margin_bottom,
	[LEFT]   = css_computed_margin_left,
};

/** Array of per-side access functions for computed style paddings. */
const css_len_func padding_funcs[4] = {
	[TOP]    = css_computed_padding_top,
	[RIGHT]  = css_computed_padding_right,
	[BOTTOM] = css_computed_padding_bottom,
	[LEFT]   = css_computed_padding_left,
};

/** Array of per-side access functions for computed style border_widths. */
const css_len_func border_width_funcs[4] = {
	[TOP]    = css_computed_border_top_width,
	[RIGHT]  = css_computed_border_right_width,
	[BOTTOM] = css_computed_border_bottom_width,
	[LEFT]   = css_computed_border_left_width,
};

/** Array of per-side access functions for computed style border styles. */
const css_border_style_func border_style_funcs[4] = {
	[TOP]    = css_computed_border_top_style,
	[RIGHT]  = css_computed_border_right_style,
	[BOTTOM] = css_computed_border_bottom_style,
	[LEFT]   = css_computed_border_left_style,
};

static bool lh__box_min_height_positive(const struct box *box);

/** Array of per-side access functions for computed style border colors. */
const css_border_color_func border_color_funcs[4] = {
	[TOP]    = css_computed_border_top_color,
	[RIGHT]  = css_computed_border_right_color,
	[BOTTOM] = css_computed_border_bottom_color,
	[LEFT]   = css_computed_border_left_color,
};

/* forward declaration to break cycles */
static void layout_minmax_block_inner(
		struct box *block,
		const struct gui_layout_table *font_func,
		const html_content *content);

static void layout_minmax_block(
		struct box *block,
		const struct gui_layout_table *font_func,
		const html_content *content)
{
	uint64_t nsk_t0 = nsk_prof_begin_once(NSK_PROF_LAY_MINMAX);
	layout_minmax_block_inner(block, font_func, content);
	nsk_prof_end_once(NSK_PROF_LAY_MINMAX, nsk_t0);
}

/* Is \a d the anonymous block box_construct puts inside a float to hold a
 * floated table together with its lifted caption(s)? Caption(s) first, the
 * table last. The float's width is the table's; the captions follow it. */
static bool layout_float_caption_wrap(const struct box *d)
{
	return d != NULL && d->type == BOX_BLOCK && d->node == NULL &&
			d->last != NULL && d->children != d->last &&
			d->last->type == BOX_TABLE;
}

static void layout_minmax_block_inner(
		struct box *block,
		const struct gui_layout_table *font_func,
		const html_content *content);

/**
 * Recover the translation part of a declared `transform`.
 *
 * The whole function list is walked and every translate() summed, which is
 * what composing them left to right amounts to while the other functions are
 * left to redraw (rotation at right angles, skew) or ignored. Percentages
 * resolve against the box's own border box, per css-transforms-1 6.
 *
 * A stylesheet reaches this through var() as often as not -- Tailwind writes
 * `transform: translate(var(--tw-translate-x), var(--tw-translate-y)) ...` --
 * so the value has to be read from the computed style, after substitution,
 * rather than off the declaration text.
 *
 * \param  unit_len_ctx  Unit conversion context
 * \param  box  Box to inspect
 * \param  tx   Updated with the horizontal offset in pixels
 * \param  ty   Updated with the vertical offset in pixels
 * \return true if the box is translated
 */
static bool layout_get_translate_style(const css_unit_ctx *unit_len_ctx,
		struct box *box, const css_computed_style *style,
		int *tx, int *ty)
{
	const css_computed_transform_item *items = NULL;
	int width, height;
	bool found = false;
	int i;

	*tx = 0;
	*ty = 0;

	if (box_transform_items(box, style, &items) == false)
		return false;

	width = box->width + box->padding[LEFT] + box->padding[RIGHT] +
			box->border[LEFT].width + box->border[RIGHT].width;
	height = box->height + box->padding[TOP] + box->padding[BOTTOM] +
			box->border[TOP].width + box->border[BOTTOM].width;

	for (i = 0; items[i].type != CSS_TRANSFORM_FN_END; i++) {
		if (items[i].type != CSS_TRANSFORM_FN_TRANSLATE)
			continue;

		/* Both axes are always stored: the single-axis spellings are
		 * written out as their two-argument parent. */
		*tx += nscss_len2px_pct(style, unit_len_ctx,
				items[i].args[0], (css_unit) items[i].units[0],
				width);

		if (items[i].n_args > 1) {
			*ty += nscss_len2px_pct(style, unit_len_ctx,
					items[i].args[1],
					(css_unit) items[i].units[1], height);
		}

		found = true;
	}

	return found;
}


static bool layout_get_translate(const css_unit_ctx *unit_len_ctx,
		struct box *box, int *tx, int *ty)
{
	return layout_get_translate_style(unit_len_ctx, box, box->style,
			tx, ty);
}


/**
 * Shift every translated box by its transform, after layout has placed it.
 *
 * A translation moves the box (and its descendants, which are positioned
 * relative to it) without affecting anything else's layout, so it is applied
 * as a final offset -- before the descendant bounding boxes are calculated, so
 * that redraw and hit testing both see the moved position.
 */
/**
 * Does this box own the computed style it points at?
 *
 * Text and anonymous boxes share their parent's style rather than having one
 * of their own, so a property set on an element is visible on them too. For
 * the translate carrier that meant the offset was applied twice -- once to
 * the element's box and again to the content inside it -- and a percentage
 * was resolved a second time against the text's width instead of the
 * element's.
 */
static bool layout_box_owns_style(const struct box *box)
{
	if (box->style == NULL || box->type == BOX_TEXT) {
		return false;
	}

	return box->parent == NULL || box->style != box->parent->style;
}


/**
 * Does this box carry a `transform: scale()`?
 *
 * Only whether, not by how much: the factor is redraw's business (it owns the
 * sign and zero rules). This just decides whether the subtree needs the
 * SCALED_HIT gate, so that hit testing knows to undo the scale before asking
 * whether a box contains the pointer. Translation needs none of this -- it is
 * baked into box->x/y right here, so layout, redraw and the hit test already
 * agree about it.
 */
static bool layout_box_scales(struct box *box)
{
	const css_computed_transform_item *items = NULL;
	int i;

	if (box_transform_items(box, box->style, &items) == false) {
		return false;
	}

	for (i = 0; items[i].type != CSS_TRANSFORM_FN_END; i++) {
		if (items[i].type == CSS_TRANSFORM_FN_SCALE) {
			return true;
		}
	}

	return false;
}

/**
 * Is this box collapsed to nothing by a zero `transform: scale()`?
 *
 * A zero scale maps the box -- and everything under it -- onto a single
 * point, so it occupies no pixels and contributes no scrollable overflow.
 * Layout keeps the box at its laid-out size (the scale is a paint-time
 * mapping, see html_transform_scale() in redraw.c), so without asking here
 * the full-size box still reaches its ancestors' scroll extent.
 *
 * support.google.com's help pages carry the Material popup menu idiom --
 * `.material-menu { position:absolute; visibility:hidden; transform:scale(0) }`,
 * shown by adding a class that sets `scale(1)`. The feedback menu hangs off
 * the right end of the footer, so its 238px of collapsed width landed past
 * the viewport edge and gave the whole document a horizontal scrollbar.
 *
 * \param  box  Box to inspect
 * \return true if the box is scaled to nothing
 */
static bool layout_box_scale_is_zero(const struct box *box)
{
	const css_computed_transform_item *items = NULL;
	int i;

	if (box_transform_items(box, box->style, &items) == false) {
		return false;
	}

	for (i = 0; items[i].type != CSS_TRANSFORM_FN_END; i++) {
		if (items[i].type != CSS_TRANSFORM_FN_SCALE) {
			continue;
		}

		/* scale(s) is scale(s, s); either axis at zero collapses the
		 * box, which is the whole point of the idiom -- the CSS text
		 * pass already reads any of them as `visibility: hidden`
		 * (cp_block_has_zero_scale() in customprops.c). */
		if (items[i].args[0] == 0) {
			return true;
		}
		if (items[i].n_args > 1 && items[i].args[1] == 0) {
			return true;
		}
	}

	return false;
}


/**
 * Scale factors of a box's `transform`, magnitudes only.
 *
 * The sign is a mirror and belongs to redraw (html_transform_flips()); what is
 * wanted here is how much bigger or smaller the box is drawn.
 */
static bool layout_get_scale(const css_computed_style *style,
		float *sx, float *sy)
{
	const css_computed_transform_item *items = NULL;
	float x = 1.0f, y = 1.0f;
	bool found = false;
	int i;

	*sx = *sy = 1.0f;

	if (box_transform_items(NULL, style, &items) == false)
		return false;

	for (i = 0; items[i].type != CSS_TRANSFORM_FN_END; i++) {
		float a, b;

		if (items[i].type != CSS_TRANSFORM_FN_SCALE)
			continue;

		/* scale(s) is scale(s, s); successive scales compose. */
		a = FIXTOFLT(items[i].args[0]);
		b = items[i].n_args > 1 ? FIXTOFLT(items[i].args[1]) : a;

		x *= a < 0.0f ? -a : a;
		y *= b < 0.0f ? -b : b;
		found = true;
	}

	*sx = x;
	*sy = y;

	return found;
}


static int layout_scale_round(float v)
{
	return (int) (v < 0.0f ? v - 0.5f : v + 0.5f);
}


/**
 * Is this subtree nothing but geometry?
 *
 * A scale baked into box metrics moves edges; it cannot make a glyph, a
 * bitmap or a native widget any bigger, so a subtree holding one of those
 * would come out stretched around unstretched content. Those keep the old
 * behaviour -- the transform is ignored, as it was before -- and only boxes
 * that are pure colour take the bake.
 *
 * Bounded, because the answer is wanted for every scaled box on the page and
 * a decorative layer is never deep.
 */
static bool layout_scale_geometry_only(struct box *box, int *budget)
{
	struct box *c;

	if (--(*budget) < 0)
		return false;

	if (box->type == BOX_TEXT || box->object != NULL ||
			box->gadget != NULL || box->iframe != NULL ||
			box->list_marker != NULL ||
			box->float_children != NULL)
		return false;

	for (c = box->children; c != NULL; c = c->next) {
		if (!layout_scale_geometry_only(c, budget))
			return false;
	}

	return true;
}


/** Multiply one box's own metrics, leaving its position to the caller. */
static void layout_scale_metrics(struct box *box, float sx, float sy)
{
	if (box->width != AUTO && box->width != UNKNOWN_WIDTH &&
			box->width >= 0)
		box->width = layout_scale_round(box->width * sx);
	if (box->height != AUTO && box->height >= 0)
		box->height = layout_scale_round(box->height * sy);

	box->padding[LEFT] = layout_scale_round(box->padding[LEFT] * sx);
	box->padding[RIGHT] = layout_scale_round(box->padding[RIGHT] * sx);
	box->padding[TOP] = layout_scale_round(box->padding[TOP] * sy);
	box->padding[BOTTOM] = layout_scale_round(box->padding[BOTTOM] * sy);

	box->border[LEFT].width =
		layout_scale_round(box->border[LEFT].width * sx);
	box->border[RIGHT].width =
		layout_scale_round(box->border[RIGHT].width * sx);
	box->border[TOP].width =
		layout_scale_round(box->border[TOP].width * sy);
	box->border[BOTTOM].width =
		layout_scale_round(box->border[BOTTOM].width * sy);
}


/* Every descendant's position is relative to the box being scaled, so under a
 * scale about a point in that box they are simply multiplied. */
static void layout_scale_descendants(struct box *box, float sx, float sy)
{
	struct box *c;

	for (c = box->children; c != NULL; c = c->next) {
		c->x = layout_scale_round(c->x * sx);
		c->y = layout_scale_round(c->y * sy);
		layout_scale_metrics(c, sx, sy);
		layout_scale_descendants(c, sx, sy);
	}
}


/**
 * Bake a NON-UNIFORM `transform: scale()` into a box's laid-out geometry.
 *
 * Redraw maps a scaled box at paint time, but through a single factor -- the
 * same one the display scale rides on -- so html_transform_scale() reports
 * only a uniform scale and drops `scale(sx, sy)` with sx != sy entirely. Two
 * of these on airbnb.com's header alone, both of them the same idiom, a solid
 * decorative box stretched along ONE axis:
 *
 *  - the active tab's underline is three `<span>`s -- two 3px round caps and
 *    a 10px middle with `transform: translate(13px,0) scaleX(5.7998);
 *    transform-origin:left`. Without the scale the middle stayed 10px, so the
 *    bar under "All" was a stub instead of running the width of the tab.
 *  - the grey header wash is `position:absolute; top:0; height:80px` with a
 *    gradient, `transform-origin:top`, and `scaleY()` from the page's own
 *    script -- 2.5 with the search bar open. Without it the band stopped at
 *    80px, half way up the search bar it is supposed to sit behind.
 *
 * Layout can express this exactly, and it runs after everything is placed, so
 * multiplying the box out here changes nothing but where its edges are --
 * which is also what makes the hit test agree for free. It is only correct
 * because html_transform_scale() will go on refusing this transform: a
 * uniform scale must NOT come through here, or redraw would apply it twice.
 */
static void layout_bake_scale(const css_unit_ctx *unit_len_ctx,
		struct box *box, float sx, float sy)
{
	css_fixed ox = 0, oy = 0;
	css_unit ou = CSS_UNIT_PX, ov = CSS_UNIT_PX;
	int bw, bh, gx, gy;

	bw = box->border[LEFT].width + box->padding[LEFT] + box->width +
			box->padding[RIGHT] + box->border[RIGHT].width;
	bh = box->border[TOP].width + box->padding[TOP] + box->height +
			box->padding[BOTTOM] + box->border[BOTTOM].width;

	/* `transform-origin` is a <position> against the border box, and it is
	 * the whole story for these two: `left` and `top` are what pin the
	 * underline's left cap and the wash's top edge in place while the
	 * other end travels. */
	css_computed_transform_origin(box->style, &ox, &ou, &oy, &ov);

	gx = box->x - box->border[LEFT].width +
		nscss_len2px_pct(box->style, unit_len_ctx, ox, ou, bw);
	gy = box->y - box->border[TOP].width +
		nscss_len2px_pct(box->style, unit_len_ctx, oy, ov, bh);

	layout_scale_descendants(box, sx, sy);
	layout_scale_metrics(box, sx, sy);

	box->x = gx + layout_scale_round((box->x - gx) * sx);
	box->y = gy + layout_scale_round((box->y - gy) * sy);
}


/**
 * Should this box's scale be baked into its geometry rather than left to
 * redraw?
 *
 * Only the transforms redraw drops: non-uniform, and positive and finite so
 * that there is a size to bake at all (a zero scale is already read as
 * `visibility: hidden`, and a negative one is a mirror redraw performs). The
 * ceiling is a sanity guard -- a stretched box's edges land in int arithmetic
 * that the rest of layout has to keep believing.
 */
static bool layout_scale_bakeable(struct box *box, float *sx, float *sy)
{
	float d;
	int budget = 64;

	if (!layout_box_owns_style(box))
		return false;
	if (!layout_get_scale(box->style, sx, sy))
		return false;

	d = *sx - *sy;
	if (d < 0.0f)
		d = -d;
	if (d < 0.001f)
		return false;	/* uniform: redraw maps it at paint time */

	if (!(*sx > 0.0f) || !(*sy > 0.0f))
		return false;
	if (*sx > 1024.0f || *sy > 1024.0f)
		return false;

	return layout_scale_geometry_only(box, &budget);
}


static void layout_apply_transforms(const css_unit_ctx *unit_len_ctx,
		struct box *box)
{
	struct box *child;
	int tx, ty;

	if (layout_box_owns_style(box) &&
			layout_get_translate(unit_len_ctx, box, &tx, &ty)) {
		box->x += tx;
		box->y += ty;
	}

	if (box->parent != NULL && (box->parent->flags & SCALED_HIT) != 0) {
		box->flags |= SCALED_HIT;
	} else if (layout_box_owns_style(box) && layout_box_scales(box)) {
		box->flags |= SCALED_HIT;
	} else {
		box->flags &= ~SCALED_HIT;
	}

	/* Same gate for `position: fixed`: layout leaves the box at the
	 * document origin and paint puts it back on the viewport, so a walk
	 * that works in document coordinates has to take the viewport scroll
	 * off the point before testing anything in here. */
	if (box->parent != NULL && (box->parent->flags & FIXED_HIT) != 0) {
		box->flags |= FIXED_HIT;
	} else if (layout_box_owns_style(box) &&
			css_computed_position(box->style) ==
					CSS_POSITION_FIXED) {
		box->flags |= FIXED_HIT;
	} else {
		box->flags &= ~FIXED_HIT;
	}

	/* Floats sit in both lists; walk them once, via float_children. */
	for (child = box->children; child != NULL; child = child->next) {
		if (child->type == BOX_FLOAT_LEFT ||
				child->type == BOX_FLOAT_RIGHT)
			continue;

		layout_apply_transforms(unit_len_ctx, child);
	}

	for (child = box->float_children; child != NULL;
			child = child->next_float)
		layout_apply_transforms(unit_len_ctx, child);

	if (box->list_marker != NULL)
		layout_apply_transforms(unit_len_ctx, box->list_marker);

	/* Last, once the subtree is where it belongs: a scale composes with
	 * everything under it, so the descendants' own translates have to be
	 * in place before this multiplies them out. */
	{
		float sx, sy;

		if (layout_scale_bakeable(box, &sx, &sy))
			layout_bake_scale(unit_len_ctx, box, sx, sy);
	}
}


/**
 * Fetch a declared `aspect-ratio`.
 *
 * \param  box  Box to inspect
 * \param  num  Updated with the width part of the ratio
 * \param  den  Updated with the height part of the ratio
 * \return true if the box carries a usable ratio
 */
static bool layout_get_declared_ratio(struct box *box, int *num, int *den)
{
	return lh__box_declared_ratio(box, num, den);
}


/**
 * Turn a percentage width/height that collapsed to 0 back into AUTO.
 *
 * A percentage on a replaced element resolves against the containing block.
 * When that block's own size is still indefinite we hand back 0 rather than
 * "not yet known", and a 0-sized box is never painted (html_redraw_box skips
 * width == 0 || height == 0). CNN's article cards are exactly this shape:
 *
 *     .image__picture { height:100%; display:contents }
 *     .image__picture > .image__dam-img { width:100%; height:100% }
 *
 * so every photo laid out at 965x0 and the page showed nothing but the grey
 * .image__dam-img--loading placeholders. A percentage against an indefinite
 * block is "auto" per CSS 2.1 10.5, so recover that here and let the
 * intrinsic-ratio code size the image from the other axis instead. Only a
 * *declared* non-zero percentage is rescued -- an explicit height:0 stays 0.
 *
 * \param  box     Box with object
 * \param  width   Width value in px, AUTO, or 0
 * \param  height  Height value in px, AUTO, or 0
 */
static void
layout_rescue_collapsed_pct(struct box *box, int *width, int *height)
{
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;

	if (box->style == NULL || box->object == NULL)
		return;

	if (*height == 0 && *width != 0 &&
	    css_computed_height(box->style, &value, &unit) == CSS_HEIGHT_SET &&
	    nscss_len_is_relative_to_box(unit) && value > 0 &&
	    content_get_height(box->object) > 0) {
		*height = AUTO;
	}

	value = 0;
	unit = CSS_UNIT_PX;
	if (*width == 0 && *height != 0 &&
	    css_computed_width(box->style, &value, &unit) == CSS_WIDTH_SET &&
	    nscss_len_is_relative_to_box(unit) && value > 0 &&
	    content_get_width(box->object) > 0) {
		*width = AUTO;
	}
}


/**
 * Clamp given (non-AUTO) replaced-box dimensions to min/max constraints.
 * CSS 2.1 10.4: min/max-width/height apply even when width and height are
 * both specified; no axis rescaling happens in that case.
 */
static void
layout_clamp_given_dimensions(int *width, int *height,
		int min_width, int max_width,
		int min_height, int max_height)
{
	if (*width != AUTO) {
		if (min_width > 0 && min_width > *width)
			*width = min_width;
		if (max_width >= 0 && max_width < *width)
			*width = max_width;
	}
	if (*height != AUTO) {
		if (min_height > 0 && min_height > *height)
			*height = min_height;
		if (max_height >= 0 && max_height < *height)
			*height = max_height;
	}
}

/**
 * Is this replaced box a <canvas>?
 *
 * Canvas is the one REPLACE_DIM box whose dimensions are NOT known up-front
 * from computed style: its width/height attributes are the bitmap's
 * intrinsic size (they are not presentational hints -- see hints.c), so an
 * auto axis has to be resolved here like any other replaced element's.
 */
static bool layout_box_is_canvas(const struct box *box)
{
	dom_html_element_type tag_type;

	if (box->node == NULL || box->object != NULL)
		return false;
	if (dom_html_element_get_tag_type(box->node, &tag_type) != DOM_NO_ERR)
		return false;

	return tag_type == DOM_HTML_ELEMENT_TYPE_CANVAS;
}


/**
 * Fetch a canvas' intrinsic bitmap size from its width/height attributes.
 * Missing or unparseable attributes take the spec defaults (300x150).
 */
static void layout_canvas_intrinsic(const struct box *box, int *iw, int *ih)
{
	dom_string *attr = NULL;
	int v;

	*iw = 300;
	*ih = 150;

	if (dom_element_get_attribute(box->node, corestring_dom_width,
			&attr) == DOM_NO_ERR && attr != NULL) {
		v = atoi((const char *) dom_string_data(attr));
		if (v > 0)
			*iw = v;
		dom_string_unref(attr);
	}

	attr = NULL;
	if (dom_element_get_attribute(box->node, corestring_dom_height,
			&attr) == DOM_NO_ERR && attr != NULL) {
		v = atoi((const char *) dom_string_data(attr));
		if (v > 0)
			*ih = v;
		dom_string_unref(attr);
	}
}


/**
 * Resolve a canvas box's used dimensions from CSS + the intrinsic bitmap
 * size, CSS 2.1 10.3.2/10.6.2: an auto axis with the other axis definite
 * comes from the ratio; both auto is the intrinsic size. The definite axis
 * is clamped to min/max first so the derived axis scales with the clamp
 * (`width:100%; max-width:640px` on a 320x240 bitmap is 640x480).
 */
static void
layout_canvas_dimensions(struct box *box, int *width, int *height,
		int min_width, int max_width,
		int min_height, int max_height)
{
	int iw, ih;
	int ar_num = 0, ar_den = 0;

	layout_canvas_intrinsic(box, &iw, &ih);

	/* A declared aspect-ratio replaces the intrinsic one. */
	if (lh__box_declared_ratio(box, &ar_num, &ar_den) == false ||
			ar_num <= 0 || ar_den <= 0) {
		ar_num = iw;
		ar_den = ih;
	}

	if (*width == AUTO && *height == AUTO) {
		*width = iw;
		*height = ih;
	}

	layout_clamp_given_dimensions(width, height,
			min_width, max_width, min_height, max_height);

	if (*height == AUTO) {
		*height = (int) (((int64_t) *width * ar_den) / ar_num);
		if (min_height > 0 && *height < min_height)
			*height = min_height;
		if (max_height >= 0 && *height > max_height)
			*height = max_height;
	} else if (*width == AUTO) {
		*width = (int) (((int64_t) *height * ar_num) / ar_den);
		if (min_width > 0 && *width < min_width)
			*width = min_width;
		if (max_width >= 0 && *width > max_width)
			*width = max_width;
	}
}


/**
 * Is this replaced element's `width` computed value `auto`?
 *
 * CSS 2.1 10.4's ratio-preserving constraint table -- the one that pulls the
 * used width back down when a DERIVED height runs into `max-height` -- is
 * introduced as the rule for "replaced elements with an intrinsic ratio and
 * both 'width' and 'height' computed as 'auto'". With a width the author
 * actually asked for, 10.7 only re-runs the height rules: the height clamps
 * and the width stays where the cascade put it, distorting the image, which
 * is what browsers do.
 *
 * brave.com's home page is the case. Its "Private search" card lays a wave
 * graphic across the bottom with
 * `<img class="absolute bottom-0 left-0 w-full max-h-[140px]">`; the SVG's
 * ratio made the 741px width 259px tall, `max-height:140px` cut that to 140
 * and the width followed it down to 400px, so the waves stopped less than
 * halfway across the card.
 */
static bool layout_replaced_width_is_auto(const struct box *box)
{
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;

	/* No style of its own: the caller resolved the width from the
	 * content, which is the `auto` case. */
	if (box->style == NULL)
		return true;

	return css_computed_width(box->style, &value, &unit) == CSS_WIDTH_AUTO;
}


/* CSS default object size (css-images-3 4.3): what a replaced element with
 * neither an intrinsic size nor an intrinsic ratio is laid out at. */
#define DEFAULT_OBJECT_WIDTH  300
#define DEFAULT_OBJECT_HEIGHT 150

/**
 * Compute the size of replaced boxes with auto dimensions, according to
 * content.
 *
 * \param  box     Box with object
 * \param  width   Width value in px or AUTO.  If AUTO, updated to value in px.
 * \param  height  Height value in px or AUTO. If AUTO, updated to value in px.
 * \param  min_width  Box's min width, as given by layout_find_dimensions.
 * \param  max_width  Box's max width, as given by layout_find_dimensions.
 * \param  min_height  Box's min height, as given by layout_find_dimensions.
 * \param  max_height  Box's max height, as given by layout_find_dimensions.
 * \param  available_width  Containing block width, or AUTO when the caller
 *                          has none to give (the min/max pass). Used only for
 *                          a content that has a ratio but no intrinsic size.
 *
 * See CSS 2.1 sections 10.3 and 10.6.
 */
static void
layout_get_object_dimensions(struct box *box,
			     int *width, int *height,
			     int min_width, int max_width,
			     int min_height, int max_height,
			     int available_width)
{
	int ar_num = 0, ar_den = 0;

	assert(box->object != NULL);
	assert(width != NULL && height != NULL);

	/* A `content: url()` pseudo element is an inline box holding a
	 * replaced image, and `width`/`height` do not apply to a non-replaced
	 * inline: the image is drawn at its intrinsic size whatever the two
	 * say. We give the pseudo an inline-block box so the image has
	 * somewhere to be drawn, which is what would otherwise honour them --
	 * see INTRINSIC_DIM. */
	if (box->flags & INTRINSIC_DIM) {
		*width = AUTO;
		*height = AUTO;
	}

	layout_rescue_collapsed_pct(box, width, height);

	/* A declared aspect-ratio replaces the intrinsic one. */
	if (layout_get_declared_ratio(box, &ar_num, &ar_den)) {
		if (*width != AUTO && *height == AUTO) {
			*height = (int) (((int64_t) *width * ar_den) / ar_num);
			if (min_height > 0 && *height < min_height)
				*height = min_height;
			if (max_height >= 0 && *height > max_height)
				*height = max_height;
			return;
		}

		if (*height != AUTO && *width == AUTO) {
			*width = (int) (((int64_t) *height * ar_num) / ar_den);
			if (min_width > 0 && *width < min_width)
				*width = min_width;
			if (max_width >= 0 && *width > max_width)
				*width = max_width;
			return;
		}

		if (*width == AUTO && *height == AUTO) {
			/* Size from the intrinsic width, then take the height
			 * from the declared ratio rather than the image's. */
			*width = content_get_width(box->object);
			if (min_width > 0 && *width < min_width)
				*width = min_width;
			if (max_width >= 0 && *width > max_width)
				*width = max_width;

			*height = (int) (((int64_t) *width * ar_den) / ar_num);
			if (min_height > 0 && *height < min_height)
				*height = min_height;
			if (max_height >= 0 && *height > max_height)
				*height = max_height;
			return;
		}
		/* both given: nothing to derive */
	}

	if (*width == AUTO && *height == AUTO) {
		/* No given dimensions */

		bool scaled = false;
		int intrinsic_width = content_get_width(box->object);
		int intrinsic_height = content_get_height(box->object);

		/* use intrinsic dimensions */
		*width = intrinsic_width;
		*height = intrinsic_height;

		/* ...unless the content has no ratio either. An <svg> with
		 * neither width/height attributes nor a viewBox answers with
		 * the VIEWPORT it was last parsed into -- which svg_reformat()
		 * refreshes from this very box -- so those numbers are not a
		 * size, a ratio, or anything else about the image. CSS sizes
		 * it from the default object size instead. */
		if (content_get_no_intrinsic_ratio(box->object)) {
			*width = DEFAULT_OBJECT_WIDTH;
			*height = DEFAULT_OBJECT_HEIGHT;
		}

		/* ...unless there are none. A content with
		 * no_intrinsic_dims -- an <svg> carrying a viewBox and no
		 * width/height -- reports a RATIO in those two numbers, not a
		 * size, and taking them as pixels is how a 300-unit viewBox
		 * became a 300px box.
		 *
		 * CSS 2.1 10.3.2 sends exactly this case ("'width' is auto,
		 * intrinsic ratio but no intrinsic width, and 'height' is
		 * auto too") to the rules for a block-level non-replaced
		 * element, i.e. the containing block's width; the height then
		 * follows the ratio. Browsers do that, and archive.org's home
		 * page depends on it: its nine media-type icons are
		 * `<img src="data:image/svg+xml,...viewBox='0 0 300 300'">`
		 * with no width, no height and no rule sizing them, inside a
		 * `.media-icon` that CSS makes 29px wide. Sized from the
		 * viewBox they came out 300x300 each, centred in the 29px
		 * slot at x=-135, and the nine of them overlapped into one
		 * black rectangle across the hero block.
		 *
		 * The min/max pass has no containing block to offer and
		 * passes AUTO; there the old reading stands, so a box's
		 * min/max width contribution is unchanged. */
		if (available_width != AUTO && available_width > 0 &&
		    intrinsic_width > 0 && intrinsic_height > 0 &&
		    content_get_no_intrinsic_dims(box->object) &&
		    content_get_no_intrinsic_ratio(box->object) == false) {
			*width = available_width;
			*height = (int) (((int64_t) available_width *
					intrinsic_height) / intrinsic_width);
		}

		/* Deal with min/max-width first */
		if (min_width >  0 && min_width > *width) {
			*width = min_width;
			scaled = true;
		}
		if (max_width >= 0 && max_width < *width) {
			*width = max_width;
			scaled = true;
		}

		if (scaled && (intrinsic_width != 0) &&
		    content_get_no_intrinsic_ratio(box->object) == false) {
			/* Update height */
			*height = (*width * intrinsic_height) /
					intrinsic_width;
		}

		scaled = false;
		/* Deal with min/max-height */
		if (min_height >  0 && min_height > *height) {
			*height = min_height;
			scaled = true;
		}
		if (max_height >= 0 && max_height < *height) {
			*height = max_height;
			scaled = true;
		}

		if (scaled && (intrinsic_height != 0) &&
		    content_get_no_intrinsic_ratio(box->object) == false) {
			/* Update width */
			*width = (*height * intrinsic_width) /
					intrinsic_height;
		}

	} else if (*width == AUTO) {
		/* Have given height; width is calculated from the given height
		 * and ratio of intrinsic dimensions */
		int intrinsic_width = content_get_width(box->object);
		int intrinsic_height = content_get_height(box->object);

		/* No ratio to follow the height down: css-images-3 5.3 falls
		 * back to the object's own width, and for a content that has
		 * none either (an <svg> with no width/height and no viewBox)
		 * that is the default object size, 300px -- which is what the
		 * content reports. Deriving a width from the height instead
		 * used numbers that are only the viewport the SVG was parsed
		 * into, and since svg_reformat() writes the box size straight
		 * back into them, the icon converged on zero and disappeared:
		 * cbsnews.com's "THE FREE PRESS" logos. */
		if (content_get_no_intrinsic_ratio(box->object))
			*width = DEFAULT_OBJECT_WIDTH;
		else if (intrinsic_height != 0)
			*width = (*height * intrinsic_width) /
					intrinsic_height;
		else
			*width = intrinsic_width;

		if (min_width >  0 && min_width > *width)
			*width = min_width;
		if (max_width >= 0 && max_width < *width)
			*width = max_width;

	} else if (*height == AUTO) {
		/* Have given width; height is calculated from the given width
		 * and ratio of intrinsic dimensions */
		int intrinsic_width = content_get_width(box->object);
		int intrinsic_height = content_get_height(box->object);

		if (min_width >  0 && min_width > *width)
			*width = min_width;
		if (max_width >= 0 && max_width < *width)
			*width = max_width;

		if (content_get_no_intrinsic_ratio(box->object))
			*height = DEFAULT_OBJECT_HEIGHT;
		else if (intrinsic_width != 0)
			*height = (*width * intrinsic_height) /
					intrinsic_width;
		else
			*height = intrinsic_height;

		/* min/max-height constrain that derived height too, and
		 * because the height was DERIVED rather than declared, the
		 * width follows it back down the ratio -- CSS 2.1 10.4's
		 * "max-height violated" row, which resolves the width to
		 * w * max-height / h. Dropping the constraint here is what let
		 * hotline.ua's product images keep their intrinsic 265px in a
		 * 210px slot with `max-height: 100%`, painting over the
		 * caption below and the next row of cards.
		 *
		 * This is the branch a replaced flex item takes: its used
		 * width is already resolved by the time layout_block_context()
		 * sizes it, so the both-auto branch above never runs.
		 *
		 * Only when the width came from the CONTENT, though -- that
		 * row of the table is for a replaced element whose width is
		 * `auto` too. A width the author declared survives its own
		 * height being clamped; see layout_replaced_width_is_auto(). */
		{
			int constrained = *height;

			if (min_height > 0 && constrained < min_height)
				constrained = min_height;
			if (max_height >= 0 && constrained > max_height)
				constrained = max_height;

			if (constrained != *height && *height > 0 &&
					layout_replaced_width_is_auto(box)) {
				*width = (int) (((int64_t) *width *
						constrained) / *height);

				if (min_width > 0 && min_width > *width)
					*width = min_width;
				if (max_width >= 0 && max_width < *width)
					*width = max_width;
			}
			*height = constrained;
		}
	} else {
		/* Both dimensions given (e.g. <img width=300 height=47> with
		 * CSS max-width): min/max still constrain the used size (CSS
		 * 2.1 10.4). Without this compressor.io's logo ignored its
		 * `max-width:200px` and blew its table cell open. Real
		 * browsers do NOT rescale the other axis here, so neither do
		 * we. */
		layout_clamp_given_dimensions(width, height,
				min_width, max_width, min_height, max_height);
	}
}


/**
 * Calculate the text-indent length.
 *
 * \param  style  style of block
 * \param  width  width of containing block
 * \return  length of indent
 */
static int layout_text_indent(
		const css_unit_ctx *unit_len_ctx,
		const css_computed_style *style, int width)
{
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;

	css_computed_text_indent(style, &value, &unit);

	return nscss_len2px_pct(style, unit_len_ctx, value, unit, width);
}


/**
 * Can a table column still be widened by the content of its cells?
 *
 * Under `table-layout: fixed` (CSS 2.1 17.5.2.1) the column widths come from
 * the `<col>`/first-row specified widths alone; cell content never enters the
 * calculation, it simply overflows. Under the default auto layout a column
 * with a specified width is still a floor rather than a ceiling, so content
 * may push it wider.
 */
static inline bool
table_column_is_content_sized(const struct column *col, bool fixed_layout)
{
	if (fixed_layout && (col->type == COLUMN_WIDTH_FIXED ||
			col->type == COLUMN_WIDTH_PERCENT))
		return false;
	return true;
}


/**
 * In the collapsing border model a cell is as wide as its USED borders,
 * which come from the whole table (cell, row, row group, column, column
 * group, table -- table_used_border_for_cell()), not the cell's own
 * computed ones that layout_minmax_block() measured. An empty cell under a
 * `border-left: 3px` column group measured 0 wide, the next cell sat on top
 * of it and only a 1px sliver of the border was left in view (WPT
 * border-left-applies-to-005).
 */
static void layout_minmax_cell_collapsed(html_content *content,
		struct box *table, struct box *cell)
{
	int computed = 0, used;
	float frac = 0;

	if (css_computed_border_collapse(table->style) !=
			CSS_BORDER_COLLAPSE_COLLAPSE)
		return;

	calculate_mbp_width(&content->unit_len_ctx, cell->style, LEFT,
			false, true, false, &computed, &frac);
	calculate_mbp_width(&content->unit_len_ctx, cell->style, RIGHT,
			false, true, false, &computed, &frac);

	table_used_border_for_cell(&content->unit_len_ctx, cell);
	used = cell->border[LEFT].width + cell->border[RIGHT].width;

	if (used > computed) {
		cell->min_width += used - computed;
		cell->max_width += used - computed;
	}
}

/**
 * Calculate minimum and maximum width of a table.
 *
 * \param table box of type TABLE
 * \param font_func Font functions
 * \param content  The HTML content we are laying out.
 * \post  table->min_width and table->max_width filled in,
 *        0 <= table->min_width <= table->max_width
 */
static void layout_minmax_table(struct box *table,
		const struct gui_layout_table *font_func,
		const html_content *content)
{
	unsigned int i, j;
	int border_spacing_h = 0;
	int table_min = 0, table_max = 0;
	int extra_fixed = 0;
	float extra_frac = 0;
	struct column *col;
	struct box *row_group, *row, *cell;
	enum css_width_e wtype;
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;
	bool fixed_layout;
	bool fresh;

	/* check if the widths have already been calculated */
	if (table->max_width != UNKNOWN_MAX_WIDTH)
		return;

	fixed_layout = css_computed_table_layout(table->style) ==
			CSS_TABLE_LAYOUT_FIXED;

	if (table_calculate_column_types(&content->unit_len_ctx, table) == false) {
		NSLOG(netsurf, ERROR,
				"Could not establish table column types.");
		return;
	}
	col = table->col;

	/* start with 0 except for fixed-width columns */
	for (i = 0; i != table->columns; i++) {
		if (col[i].type == COLUMN_WIDTH_FIXED)
			col[i].min = col[i].max = col[i].width;
		else
			col[i].min = col[i].max = 0;
	}

	/* border-spacing is used in the separated borders model */
	if (css_computed_border_collapse(table->style) ==
			CSS_BORDER_COLLAPSE_SEPARATE) {
		css_fixed h = 0, v = 0;
		css_unit hu = CSS_UNIT_PX, vu = CSS_UNIT_PX;

		css_computed_border_spacing(table->style, &h, &hu, &v, &vu);

		border_spacing_h = nscss_px_trunc(css_unit_len2device_px(
				table->style,
				&content->unit_len_ctx,
				h, hu));
	}

	/* 1st pass: consider cells with colspan 1 only */
	for (row_group = table->children; row_group; row_group =row_group->next)
	for (row = row_group->children; row; row = row->next)
	for (cell = row->children; cell; cell = cell->next) {
		assert(cell->type == BOX_TABLE_CELL);
		assert(cell->style);
		/** TODO: Handle colspan="0" correctly.
		 *        It's currently converted to 1 in box normaisation */
		assert(cell->columns != 0);

		if (cell->columns != 1)
			continue;

		/* The top-up adds to the cached min/max: only when just
		 * measured, or each reformat grows the cell again. */
		fresh = cell->max_width == UNKNOWN_MAX_WIDTH;
		layout_minmax_block(cell, font_func, content);
		if (fresh)
			layout_minmax_cell_collapsed(content, table, cell);

		/* A cell's declared `min-width` is a floor for its column.
		 *
		 * layout_minmax_block() deliberately skips every declared
		 * width constraint for a BOX_TABLE_CELL, because a cell's
		 * `width` belongs to the column-type machinery above
		 * (COLUMN_WIDTH_FIXED) rather than to its own intrinsic size.
		 * `min-width` has no such second home, so it was simply lost:
		 * CSS 2.1 calls its effect on cells undefined, and every
		 * engine nonetheless honours it, which is what pages are
		 * written against.
		 *
		 * The Game of Life grid is the shape that shows it:
		 * `<td style="font-size:1px; height:5px; min-width:5px">` in a
		 * 100x100 table. With the floor missing, each column shrank to
		 * the 1px of the single space the cell holds, so the 5px-tall
		 * cells came out 1px wide -- tall slivers instead of squares.
		 *
		 * The declared value is a content-box size unless box-sizing
		 * says otherwise, while cell->min_width is an outer size with
		 * the cell's own padding and border already folded in, so the
		 * two have to be brought to the same basis before comparing. */
		{
			css_fixed mval = 0;
			css_unit munit = CSS_UNIT_PX;

			if (css_computed_min_width(cell->style, &mval,
					&munit) == CSS_MIN_WIDTH_SET &&
			    nscss_len_is_relative_to_box(munit) == false) {
				int floor = nscss_px_trunc(css_unit_len2device_px(
						cell->style,
						&content->unit_len_ctx,
						mval, munit));
				int mbp_fixed = 0;
				float mbp_frac = 0;

				calculate_mbp_width(&content->unit_len_ctx,
						cell->style, LEFT,
						true, true, true,
						&mbp_fixed, &mbp_frac);
				calculate_mbp_width(&content->unit_len_ctx,
						cell->style, RIGHT,
						true, true, true,
						&mbp_fixed, &mbp_frac);

				if (css_computed_box_sizing(cell->style) ==
						CSS_BOX_SIZING_BORDER_BOX) {
					if (floor < mbp_fixed) {
						floor = mbp_fixed;
					}
				} else {
					floor += mbp_fixed;
				}

				if (floor < 0) {
					floor = 0;
				}
				if (cell->min_width < floor) {
					cell->min_width = floor;
				}
				if (cell->max_width < cell->min_width) {
					cell->max_width = cell->min_width;
				}
			}
		}

		i = cell->start_column;

		if (col[i].positioned)
			continue;

		/* A `table-layout: fixed` column whose width is specified is
		 * exactly that wide: content overflows it rather than widening
		 * it. docs.google.com's htmlview puts a `softmerge` cell in
		 * column B carrying the sheet's footnote as one nowrap line
		 * ~1028px long, meant to spill across the empty cells to its
		 * right; taken as a floor it stretched the 123px column to
		 * 1028px and pushed every later column off the window. */
		if (table_column_is_content_sized(&col[i], fixed_layout) ==
				false) {
			/* ...but a declared `min-width` still floors it. Gitea's
			 * diff table is fixed layout with `.lines-num{width:1%;
			 * min-width:50px}`: without the floor the line-number
			 * column shrank to 1% and the digits ran into the code. */
			css_fixed mval = 0;
			css_unit munit = CSS_UNIT_PX;

			if (col[i].type == COLUMN_WIDTH_PERCENT &&
			    css_computed_min_width(cell->style, &mval,
					&munit) == CSS_MIN_WIDTH_SET &&
			    nscss_len_is_relative_to_box(munit) == false &&
			    col[i].min < cell->min_width) {
				col[i].min = cell->min_width;
				if (col[i].max < col[i].min)
					col[i].max = col[i].min;
			}
			continue;
		}

		/* update column min, max widths using cell widths */
		if (col[i].min < cell->min_width)
			col[i].min = cell->min_width;
		if (col[i].max < cell->max_width)
			col[i].max = cell->max_width;
	}

	/* 2nd pass: cells which span multiple columns */
	for (row_group = table->children; row_group; row_group =row_group->next)
	for (row = row_group->children; row; row = row->next)
	for (cell = row->children; cell; cell = cell->next) {
		unsigned int flexible_columns = 0;
		int min = 0, max = 0, fixed_width = 0, extra;

		if (cell->columns == 1)
			continue;

		fresh = cell->max_width == UNKNOWN_MAX_WIDTH;
		layout_minmax_block(cell, font_func, content);
		if (fresh)
			layout_minmax_cell_collapsed(content, table, cell);
		i = cell->start_column;

		/* find min width so far of spanned columns, and count
		 * number of non-fixed spanned columns and total fixed width */
		for (j = 0; j != cell->columns; j++) {
			min += col[i + j].min;
			if (table_column_is_content_sized(&col[i + j],
					fixed_layout))
				flexible_columns++;
			else if (col[i + j].type == COLUMN_WIDTH_FIXED)
				fixed_width += col[i + j].width;
		}
		min += (cell->columns - 1) * border_spacing_h;

		/* distribute extra min to spanned columns */
		if (min < cell->min_width) {
			if (flexible_columns == 0) {
				/* Nothing may grow: under fixed layout the
				 * spanned columns are all specified, so the
				 * cell overflows instead. */
				extra = fixed_layout ? 0 :
						1 + (cell->min_width - min) /
						cell->columns;
				for (j = 0; extra && j != cell->columns; j++) {
					col[i + j].min += extra;
					if (col[i + j].max < col[i + j].min)
						col[i + j].max = col[i + j].min;
				}
			} else {
				extra = 1 + (cell->min_width - min) /
						flexible_columns;
				for (j = 0; j != cell->columns; j++) {
					if (table_column_is_content_sized(
							&col[i + j],
							fixed_layout)) {
						col[i + j].min += extra;
						if (col[i + j].max <
								col[i + j].min)
							col[i + j].max =
								col[i + j].min;
					}
				}
			}
		}

		/* find max width so far of spanned columns */
		for (j = 0; j != cell->columns; j++)
			max += col[i + j].max;
		max += (cell->columns - 1) * border_spacing_h;

		/* distribute extra max to spanned columns */
		if (max < cell->max_width && flexible_columns) {
			extra = 1 + (cell->max_width - max) / flexible_columns;
			for (j = 0; j != cell->columns; j++)
				if (table_column_is_content_sized(&col[i + j],
						fixed_layout))
					col[i + j].max += extra;
		}
	}

	for (i = 0; i != table->columns; i++) {
		if (col[i].max < col[i].min) {
			box_dump(&content->unit_len_ctx, stderr, table, 0, true);
			assert(0);
		}
		table_min += col[i].min;
		table_max += col[i].max;
	}

	/* fixed width takes priority, unless it is too narrow */
	wtype = css_computed_width(table->style, &value, &unit);
	if (wtype == CSS_WIDTH_SET && nscss_len_is_relative_to_box(unit) == false) {
		int width = nscss_px_trunc(css_unit_len2device_px(
					table->style,
					&content->unit_len_ctx,
					value, unit));
		if (table_min < width)
			table_min = width;
		if (table_max < width)
			table_max = width;
	}

	/* add margins, border, padding to min, max widths */
	calculate_mbp_width(&content->unit_len_ctx,
			table->style, LEFT, true, true, true,
			&extra_fixed, &extra_frac);
	calculate_mbp_width(&content->unit_len_ctx,
			table->style, RIGHT, true, true, true,
			&extra_fixed, &extra_frac);
	/* Percentage margins/padding resolve against zero for intrinsic
	 * contributions and the fixed part counts with its sign -- see the
	 * long note at the end of layout_minmax_block(), which had the same
	 * (min + fixed) / (1 - frac) form and the same clamp on the fixed part
	 * alone. */
	table->min_width = max(table_min + extra_fixed, 0);
	table->max_width = max(table_max + extra_fixed, 0);
	table->min_width += (table->columns + 1) * border_spacing_h;
	table->max_width += (table->columns + 1) * border_spacing_h;

	assert(0 <= table->min_width && table->min_width <= table->max_width);
}

/**
 * Helper to check if a box has percentage max width.
 *
 * \param[in]  b  Box to check.
 * \return true iff box has percnetage max width.
 */
static inline bool box_has_percentage_max_width(struct box *b)
{
	css_unit unit = CSS_UNIT_PX;
	enum css_max_width_e type;
	css_fixed value = 0;

	assert(b != NULL);

	type = css_computed_max_width(b->style, &value, &unit);
	return ((type == CSS_MAX_WIDTH_SET) && (nscss_len_is_relative_to_box(unit)));
}


/**
 * Resolve a box's own min-width/max-width for the intrinsic sizing pass.
 *
 * The intrinsic pass has no containing block, so percentage constraints stay
 * unresolved and are reported as unconstrained. Absolute ones do apply: a
 * replaced element under `max-width: 150px` contributes 150px, not its natural
 * width, and reporting the natural width instead lets a big image starve its
 * flex siblings (gitlab's Ericsson logo is 572px natural under max-width:150px,
 * which squeezed the whole author block to min-content).
 *
 * \param[in]   unit_len_ctx  Length conversion context.
 * \param[in]   b             Box to measure.
 * \param[out]  min_width     Receives the min-width, or INT_MIN if none.
 * \param[out]  max_width     Receives the max-width, or INT_MAX if none.
 */
static void layout_minmax_box_width_constraints(
		const css_unit_ctx *unit_len_ctx, struct box *b,
		int *min_width, int *max_width)
{
	css_unit unit = CSS_UNIT_PX;
	css_fixed value = 0;

	*min_width = INT_MIN;
	*max_width = INT_MAX;

	if (css_computed_min_width(b->style, &value, &unit) ==
			CSS_MIN_WIDTH_SET &&
			!nscss_len_is_relative_to_box(unit)) {
		*min_width = nscss_px_trunc(css_unit_len2device_px(
				b->style, unit_len_ctx, value, unit));
	}

	if (css_computed_max_width(b->style, &value, &unit) ==
			CSS_MAX_WIDTH_SET &&
			!nscss_len_is_relative_to_box(unit)) {
		*max_width = nscss_px_trunc(css_unit_len2device_px(
				b->style, unit_len_ctx, value, unit));
	}
}

/**
 * May a line break fall between any two characters of this box?
 *
 * `word-break: break-all` and `line-break: anywhere` both say yes. They are
 * not the same as `overflow-wrap: break-word`, which is a last resort: it
 * only breaks a word that would not fit on a line of its own, so a long
 * token still gets pushed to the next line first and only splits if it
 * overflows there too. These two break as soon as the line is full, which is
 * what a narrow column wants -- and the difference is visible whenever the
 * token is shorter than the line but longer than the space left on it.
 *
 * The remaining keywords of both properties are stored but mean `normal`
 * here; see select/properties/word_break.c for why.
 *
 * \param  b  box on the line
 * \return true if a break may fall inside a word
 */
static inline bool lh__box_break_anywhere(const struct box *b)
{
	if (b->style == NULL)
		return false;

	return css_computed_word_break(b->style) == CSS_WORD_BREAK_BREAK_ALL ||
			css_computed_line_break(b->style) ==
					CSS_LINE_BREAK_ANYWHERE;
}


/**
 * Width of the collapsed white space that follows an inline box, if any.
 *
 * box_construct records "a space follows this box" as box->space, initially
 * UNKNOWN_WIDTH, for EVERY inline-level box -- not just text. The layout used
 * to honour it for text and BOX_INLINE_END only and zero it everywhere else,
 * so markup like kos.maniasoft.ru's `.avatar-mini` (`<img> <a>`, and the
 * `<div class=txt-avatar> <a>` variant next to it) lost the space and the user
 * name sat flush against the avatar. Measure it wherever it is set.
 *
 * \param  b	      box on the line
 * \param  fstyle     plot style for B, used to measure the space
 * \param  font_func  font functions
 * \return width of the trailing space, or 0 if there is none
 */
static int lh__space_after(struct box *b, const plot_font_style_t *fstyle,
		const struct gui_layout_table *font_func)
{
	if (b->space == 0)
		return 0;
	if (b->space == UNKNOWN_WIDTH) {
		/** \todo handle errors */
		font_func->width(fstyle, " ", 1, &b->space);
	}
	return b->space;
}

/**
 * Calculate minimum and maximum width of a line.
 *
 * \param first       a box in an inline container
 * \param line_min    updated to minimum width of line starting at first
 * \param line_max    updated to maximum width of line starting at first
 * \param first_line  true iff this is the first line in the inline container
 * \param line_has_height  updated to true or false, depending on line
 * \param font_func Font functions.
 * \return  first box in next line, or 0 if no more lines
 * \post  0 <= *line_min <= *line_max
 */
static struct box *
layout_minmax_line(struct box *first,
		   int *line_min,
		   int *line_max,
		   bool first_line,
		   bool *line_has_height,
		   const struct gui_layout_table *font_func,
		   const html_content *content)
{
	int min = 0, max = 0, width, height, fixed;
	float frac;
	size_t i, j;
	struct box *b;
	struct box *block;
	plot_font_style_t fstyle;
	bool no_wrap;

	assert(first->parent);
	assert(first->parent->parent);
	assert(first->parent->parent->style);

	block = first->parent->parent;
	no_wrap = (css_computed_white_space(block->style) ==
			CSS_WHITE_SPACE_NOWRAP ||
			css_computed_white_space(block->style) ==
			CSS_WHITE_SPACE_PRE);

	*line_has_height = false;

	/* corresponds to the pass 1 loop in layout_line() */
	for (b = first; b; b = b->next) {
		enum css_width_e wtype;
		enum css_height_e htype;
		enum css_box_sizing_e bs;
		css_fixed value = 0;
		css_unit unit = CSS_UNIT_PX;

		assert(lh__box_is_inline_content(b));

		NSLOG(layout, DEBUG, "%p: min %i, max %i", b, min, max);

		if (b->type == BOX_BR) {
			b = b->next;
			break;
		}

		if (lh__box_is_float_box(b)) {
			struct box *d = b->children;

			assert(d);
			if (d->type == BOX_TABLE) {
				layout_minmax_table(d, font_func, content);
			} else if (layout_float_caption_wrap(d)) {
				/* box_construct's caption wrapper around a
				 * floated table: a caption is as wide as its
				 * table, never the reverse, so the float's
				 * width comes from the table alone -- a long
				 * figcaption otherwise widens it to the line.
				 * The captions still need their own min/max
				 * for the layout that follows. */
				struct box *first = d->children, *cap;

				for (cap = first; cap != d->last;
						cap = cap->next) {
					if (cap->type == BOX_BLOCK)
						layout_minmax_block(cap,
							font_func, content);
				}
				d->children = d->last;
				layout_minmax_block(d, font_func, content);
				d->children = first;
			} else {
				layout_minmax_block(d, font_func, content);
			}
			b->min_width = b->children->min_width;
			b->max_width = b->children->max_width;
			if (min < b->min_width)
				min = b->min_width;
			max += b->max_width;
			continue;
		}

		if (b->type == BOX_INLINE_BLOCK || b->type == BOX_INLINE_FLEX ||
				b->type == BOX_INLINE_GRID) {
			/* Out of flow: contributes nothing to the line, and
			 * layout_line()'s pass 1 skips it for exactly that
			 * reason. Counting it here inflated the containing
			 * block's shrink-to-fit width by the whole box --
			 * brave.com's accordion wraps its two absolutely
			 * positioned 40px icons in a `ms-auto` span, whose
			 * width came out 80 instead of 0, so the auto margin
			 * parked the icons 80px short of the right edge.
			 * (position:absolute on an inline makes a
			 * BOX_INLINE_BLOCK; see box_construct.)
			 *
			 * The measurement itself still has to happen: the box
			 * is laid out later by layout_absolute(), which sizes
			 * a width:auto box from exactly these min/max widths.
			 * Only the contribution to the line is dropped. */
			layout_minmax_block(b, font_func, content);

			if (lh__box_is_absolute(b))
				continue;

			if (min < b->min_width)
				min = b->min_width;
			max += b->max_width;

			if (b->space != 0 && b->next != NULL &&
					b->style != NULL) {
				font_plot_style_from_css(
						&content->unit_len_ctx,
						b->style, &fstyle);
				max += lh__space_after(b, &fstyle, font_func);
			}

			/* `white-space: nowrap` suppresses the break
			 * opportunity between two atomic inlines just as it
			 * does between two words, so the line's minimum
			 * content width is its maximum -- the same rule the
			 * text branch below applies. Taking only the widest
			 * single box made the min width of gitea's per-commit
			 * button group one button: the actions column of
			 * git.kolibrios.org's commit table was floored at 45px
			 * for the 98px of buttons it holds, and the three
			 * icons hung 33px past the window, giving the whole
			 * page a horizontal scrollbar. */
			if (no_wrap && b->style != NULL &&
					(css_computed_white_space(b->style) ==
						CSS_WHITE_SPACE_NOWRAP ||
					 css_computed_white_space(b->style) ==
						CSS_WHITE_SPACE_PRE)) {
				min = max;
			}

			if (b->flags & HAS_HEIGHT)
				*line_has_height = true;
			continue;
		}

		assert(b->style);
		font_plot_style_from_css(&content->unit_len_ctx, b->style, &fstyle);

		if (b->type == BOX_INLINE && !b->object &&
				!(b->flags & REPLACE_DIM) &&
				!(b->flags & IFRAME)) {
			fixed = frac = 0;
			calculate_mbp_width(&content->unit_len_ctx,
					b->style, LEFT, true, true, true,
					&fixed, &frac);
			if (!b->inline_end)
				calculate_mbp_width(&content->unit_len_ctx,
						b->style, RIGHT,
						true, true, true,
						&fixed, &frac);
			if (0 < fixed)
				max += fixed;

			/* An empty inline still carries the whitespace that
			 * followed it, and layout_line()'s pass 2 places the
			 * next box past that space -- so the max-content
			 * width has to include it or the line is given one
			 * space less than it needs and wraps.
			 *
			 * Not when it opens the line: leading collapsible
			 * whitespace is dropped, which is the `x == 0` case
			 * pass 2 excludes (see the habr.com byline note
			 * there). `max == 0` is that same test here.
			 *
			 * xe.com writes its rate as
			 * `0.00<span class=..></span> EUR`, and the six
			 * pixels this lost made the converter's headline
			 * "1.00 USD = 0.00" / "EUR" over two lines. */
			if (max > 0 && b->space != 0 && b->next != NULL)
				max += lh__space_after(b, &fstyle, font_func);

			*line_has_height = true;
			/* \todo  update min width, consider fractional extra */
		} else if (b->type == BOX_INLINE_END) {
			fixed = frac = 0;
			calculate_mbp_width(&content->unit_len_ctx,
					b->inline_end->style, RIGHT,
					true, true, true,
					&fixed, &frac);
			if (0 < fixed)
				max += fixed;

			if (b->next)
				max += lh__space_after(b, &fstyle, font_func);

			*line_has_height = true;
			continue;
		}

		if (lh__box_is_replace(b) == false) {
			/* inline non-replaced, 10.3.1 and 10.6.1 */
			bool no_wrap_box;
			if (!b->text)
				continue;

			no_wrap_box = (css_computed_white_space(b->style) ==
					CSS_WHITE_SPACE_NOWRAP ||
					css_computed_white_space(b->style) ==
					CSS_WHITE_SPACE_PRE);

			if (b->width == UNKNOWN_WIDTH) {
				/** \todo handle errors */

				/* If it's a select element, we must use the
				 * width of the widest option text */
				if (b->parent->parent->gadget &&
						b->parent->parent->gadget->type
						== GADGET_SELECT) {
					int opt_maxwidth = 0;
					struct form_option *o;

					for (o = b->parent->parent->gadget->
							data.select.items; o;
							o = o->next) {
						int opt_width;
						font_func->width(&fstyle,
								o->text,
								strlen(o->text),
								&opt_width);

						if (opt_maxwidth < opt_width)
							opt_maxwidth =opt_width;
					}

					b->width = opt_maxwidth;
					if (nsoption_bool(core_select_menu) &&
							form_control_is_listbox(
							b->parent->parent->gadget)
							== false)
						b->width += SCROLLBAR_WIDTH;

				} else {
					font_func->width(&fstyle, b->text,
						b->length, &b->width);
					b->flags |= MEASURED;
				}
			}
			max += b->width;
			if (b->next)
				max += lh__space_after(b, &fstyle, font_func);

			if (no_wrap && no_wrap_box) {
				/* Don't wrap due to block style,
				 * so min is the same as max.
				 *
				 * The box's own style has to agree:
				 * white-space is inherited, so a nowrap
				 * block may still hold an inline that puts
				 * it back to `normal` and wraps perfectly
				 * well. layout_line() has always honoured
				 * the box (lh__box_no_wrap()); taking only
				 * the block's word here made the min width
				 * of ebay.com's deal cards their whole
				 * one-line title -- 323px inside a 163px
				 * card, so the grid track floored there and
				 * every picture spilled over its neighbour. */
				min = max;

			} else if (no_wrap_box) {
				/* This inline box can't be wrapped,
				 * for min, consider box's width */
				if (min < b->width)
					min = b->width;

			} else if (b->parent->flags & NEED_MIN) {
				/* If we care what the minimum width is,
				 * calculate it.  (It's only needed if we're
				 * shrinking-to-fit.) */
				if (css_computed_overflow_wrap(b->style) ==
						CSS_OVERFLOW_WRAP_ANYWHERE ||
				    lh__box_break_anywhere(b)) {
					/* overflow-wrap:anywhere, word-break:
					 * break-all and line-break:anywhere may
					 * all break between any two characters,
					 * so the minimum content width is just
					 * the widest single character.
					 *
					 * Getting this wrong the other way is
					 * what floors a shrink-to-fit track at
					 * the width of the longest word and
					 * makes the column the author asked to
					 * be narrow refuse to be. */
					size_t k = 0;
					while (k < b->length) {
						size_t nxt = utf8_next(b->text,
								b->length, k);
						font_func->width(&fstyle,
								b->text + k,
								nxt - k, &width);
						if (min < width)
							min = width;
						k = nxt;
					}
				} else {
					/* min = widest piece between two break
					 * opportunities.
					 *
					 * A space is not the only one: a hyphen
					 * or a slash ends a piece as well (see
					 * utils/linebreak.h), and split() in the
					 * font layer cuts lines by the same
					 * rules -- they have to agree or the
					 * minimum content width is a width no
					 * line can actually be broken to. Taking
					 * only spaces made the min width of a
					 * bare URL the whole URL, which floors
					 * the flex track it sits in and pushes
					 * the page wider than the window. */
					uint32_t prev = 0;

					i = 0;
					j = 0;
					while (j != b->length) {
						unsigned char c0 = (unsigned char)
								b->text[j];
						uint32_t c;
						size_t nxt;

						if (c0 < 0x80) {
							c = c0;
							nxt = j + 1;
						} else {
							c = utf8_to_ucs4(
								b->text + j,
								b->length - j);
							nxt = utf8_next(b->text,
								b->length, j);
						}

						if (c == ' ') {
							font_func->width(&fstyle,
								b->text + i,
								j - i, &width);
							if (min < width)
								min = width;
							i = nxt;
						} else if (nsu_break_between(
								prev, c)) {
							font_func->width(&fstyle,
								b->text + i,
								j - i, &width);
							if (min < width)
								min = width;
							i = j;
						}

						prev = c;
						j = nxt;
					}
					font_func->width(&fstyle, b->text + i,
							b->length - i, &width);
					if (min < width)
						min = width;
				}
			}

			*line_has_height = true;

			continue;
		}

		/* inline replaced, 10.3.2 and 10.6.2 */
		assert(b->style);

		/* calculate box width */
		bool pct_width;
		wtype = css_computed_width(b->style, &value, &unit);
		bs = css_computed_box_sizing(block->style);
		/* Note: `unit` is reused for the height below, so latch the
		 * percentage-width flag now. */
		pct_width = (wtype == CSS_WIDTH_SET && nscss_len_is_relative_to_box(unit));
		if (wtype == CSS_WIDTH_SET) {
			if (nscss_len_is_relative_to_box(unit)) {
				width = AUTO;
			} else {
				width = nscss_px_trunc(css_unit_len2device_px(
						b->style,
						&content->unit_len_ctx,
						value, unit));

				if (bs == CSS_BOX_SIZING_BORDER_BOX) {
					fixed = frac = 0;
					calculate_mbp_width(&content->unit_len_ctx,
							block->style, LEFT,
							false, true, true,
							&fixed, &frac);
					calculate_mbp_width(&content->unit_len_ctx,
							block->style, RIGHT,
							false, true, true,
							&fixed, &frac);
					if (width < fixed) {
						width = fixed;
					}
				}
				if (width < 0)
					width = 0;
			}
		} else {
			width = AUTO;
		}

		/* height */
		htype = css_computed_height(b->style, &value, &unit);
		if (htype != CSS_HEIGHT_SET) {
			height = AUTO;
		} else if (nscss_len_is_relative_to_box(unit)) {
			/* A box-relative height still transfers a WIDTH through
			 * the intrinsic ratio, so it has to be resolved here the
			 * way layout_find_dimensions() resolves it, against the
			 * same containing block. Handing the raw percentage to
			 * css_unit_len2device_px() yields 0 (its `default:` arm),
			 * layout_rescue_collapsed_pct() then reads that zero as
			 * "no height given", and the box contributes its full
			 * INTRINSIC width to the line instead of the width it is
			 * drawn at.
			 *
			 * cnn.com's footer sizes both app-store badges with
			 * `a { height: 24px }` and
			 * `a svg { width: auto; height: 100% }`. Each <a> measured
			 * 119 and 201 wide -- the badges' intrinsic widths -- for
			 * the 71 and 81 they are drawn at, which put 168px of air
			 * into .footer__right's min-content width. It could then no
			 * longer shrink into the 893px left of the footer row, so
			 * the whole flex container overflowed and the divider after
			 * "Live TV" was pushed past the container's right edge, up
			 * against the window border.
			 *
			 * cqw/cqi measure against the query container's INLINE
			 * size, which nothing here knows: treat as auto. */
			int basis;

			if (nscss_len_basis_is_inline(unit) == false &&
					lh__box_relative_height_basis(
						&content->unit_len_ctx,
						b, -1, &basis)) {
				height = nscss_len2px_pct(b->style,
						&content->unit_len_ctx,
						value, unit, basis);
			} else {
				height = AUTO;
			}
		} else {
			height = nscss_px_trunc(css_unit_len2device_px(
					b->style,
					&content->unit_len_ctx,
					value, unit));
		}

		if (b->object || (b->flags & REPLACE_DIM)) {
			int cons_min, cons_max;

			layout_minmax_box_width_constraints(
					&content->unit_len_ctx, b,
					&cons_min, &cons_max);

			if (b->object) {
				int temp_height = height;
				layout_get_object_dimensions(b,
						&width, &temp_height,
						cons_min, cons_max,
						INT_MIN, INT_MAX,
						AUTO);
			} else if (layout_box_is_canvas(b)) {
				int temp_height = height;
				layout_canvas_dimensions(b,
						&width, &temp_height,
						cons_min, cons_max,
						INT_MIN, INT_MAX);
			} else {
				int temp_height = height;
				layout_clamp_given_dimensions(&width,
						&temp_height,
						cons_min, cons_max,
						INT_MIN, INT_MAX);
			}

			fixed = frac = 0;
			if (bs == CSS_BOX_SIZING_BORDER_BOX) {
				calculate_mbp_width(&content->unit_len_ctx,
						b->style, LEFT,
						true, false, false,
						&fixed, &frac);
				calculate_mbp_width(&content->unit_len_ctx,
						b->style, RIGHT,
						true, false, false,
						&fixed, &frac);
			} else {
				calculate_mbp_width(&content->unit_len_ctx,
						b->style, LEFT,
						true, true, true,
						&fixed, &frac);
				calculate_mbp_width(&content->unit_len_ctx,
						b->style, RIGHT,
						true, true, true,
						&fixed, &frac);
			}
			if (0 < width + fixed)
				width += fixed;
		} else if (b->flags & IFRAME) {
			/* TODO: handle percentage widths properly */
			if (width == AUTO)
				width = 400;

			fixed = frac = 0;
			if (bs == CSS_BOX_SIZING_BORDER_BOX) {
				calculate_mbp_width(&content->unit_len_ctx,
						b->style, LEFT,
						true, false, false,
						&fixed, &frac);
				calculate_mbp_width(&content->unit_len_ctx,
						b->style, RIGHT,
						true, false, false,
						&fixed, &frac);
			} else {
				calculate_mbp_width(&content->unit_len_ctx,
						b->style, LEFT,
						true, true, true,
						&fixed, &frac);
				calculate_mbp_width(&content->unit_len_ctx,
						b->style, RIGHT,
						true, true, true,
						&fixed, &frac);
			}

			if (0 < width + fixed)
				width += fixed;

		} else {
			/* form control with no object */
			if (width == AUTO)
				width = nscss_px_trunc(css_unit_len2device_px(
						b->style,
						&content->unit_len_ctx,
						INTTOFIX(1), CSS_UNIT_EM));
		}

		/* A replaced element with a percentage width scales down to its
		 * container, so its intrinsic width must not contribute to the
		 * minimum content width (its min-content contribution is 0, as
		 * in other engines). Without this an <img sizes/srcset> whose
		 * natural size is e.g. 1728px forces a >viewport min-content on
		 * every table/grid ancestor (BBC video promo cards). The
		 * intrinsic width still counts towards max.
		 *
		 * An IFRAME counts here too: the branch above hands a
		 * percentage width the 400px default meant for `width:auto`
		 * (its own TODO), and letting that become a minimum floors
		 * every ancestor at 400. neocities.org sizes its hCaptcha
		 * frame `width:90%` inside the 45%-wide signup column, and
		 * the 400 forced the whole form 44px wider than the column
		 * it sits in. */
		if (min < width && !box_has_percentage_max_width(b) &&
				!(pct_width &&
				  (b->object || (b->flags & REPLACE_DIM) ||
				   (b->flags & IFRAME))))
			min = width;
		if (width > 0)
			max += width;

		/* the space that separates it from the next inline counts
		 * towards the maximum width, as it does for text */
		if (b->next != NULL)
			max += lh__space_after(b, &fstyle, font_func);

		*line_has_height = true;
	}

	if (first_line) {
		/* todo: handle percentage values properly */
		/* todo: handle text-indent interaction with floats */
		int text_indent = layout_text_indent(&content->unit_len_ctx,
				first->parent->parent->style, 100);
		min = (min + text_indent < 0) ? 0 : min + text_indent;
		max = (max + text_indent < 0) ? 0 : max + text_indent;
	}

	*line_min = min;
	*line_max = max;

	NSLOG(layout, DEBUG,  "line_min %i, line_max %i", min, max);

	assert(b != first);
	assert(0 <= *line_min);
	assert(*line_min <= *line_max);
	return b;
}


/**
 * Calculate minimum and maximum width of an inline container.
 *
 * \param inline_container  box of type INLINE_CONTAINER
 * \param[out] has_height set to true if container has height
 * \param font_func Font functions.
 * \post  inline_container->min_width and inline_container->max_width filled in,
 *        0 <= inline_container->min_width <= inline_container->max_width
 */
static void
layout_minmax_inline_container(struct box *inline_container,
			       bool *has_height,
			       const struct gui_layout_table *font_func,
			       const html_content *content)
{
	struct box *child;
	int line_min = 0, line_max = 0;
	int min = 0, max = 0;
	bool first_line = true;
	bool line_has_height;

	assert(inline_container->type == BOX_INLINE_CONTAINER);

	/* check if the widths have already been calculated */
	if (inline_container->max_width != UNKNOWN_MAX_WIDTH)
		return;

	*has_height = false;

	for (child = inline_container->children; child; ) {
		child = layout_minmax_line(child, &line_min, &line_max,
				first_line, &line_has_height, font_func,
				content);
		if (min < line_min)
			min = line_min;
		if (max < line_max)
			max = line_max;
		first_line = false;
		*has_height |= line_has_height;
	}

	inline_container->min_width = min;
	inline_container->max_width = max;

	assert(0 <= inline_container->min_width &&
			inline_container->min_width <=
			inline_container->max_width);
}

/**
 * Restate an intrinsic width in the content-box basis.
 *
 * layout_minmax_block() keeps `min` and `max` in whichever box-sizing basis
 * the value it last took came from, and only converts them both at the end.
 * In between, the two can be in DIFFERENT bases, so comparing them raw is
 * wrong by exactly the border and padding.
 *
 * \param  value        width in either basis
 * \param  border_box   true iff \a value includes border and padding
 * \param  extra_fixed  the box's fixed border + padding
 * \return \a value as a content width
 */
static inline int layout_minmax_content_basis(int value, bool border_box,
		int extra_fixed)
{
	return border_box ? max(value - extra_fixed, 0) : value;
}

/**
 * Whether a box sits inside an absolutely or fixed positioned ancestor.
 *
 * Such a box's min-content width never reaches the page: the minmax pass
 * skips out-of-flow children ("positioned out of normal flow, so it will
 * have no affect on width"), so nothing above the positioned ancestor ever
 * sees it. What still reads it is the positioned ancestor's own
 * shrink-to-fit.
 *
 * \param b  the box
 * \return true when some ancestor is position: absolute or fixed
 */
static bool layout__in_positioned_subtree(const struct box *b)
{
	for (b = b->parent; b != NULL; b = b->parent) {
		if (b->style == NULL)
			continue;
		switch (css_computed_position(b->style)) {
		case CSS_POSITION_ABSOLUTE:
		case CSS_POSITION_FIXED:
			return true;
		default:
			break;
		}
	}

	return false;
}

/**
 * A flex item's min-content contribution to its container's main size.
 *
 * A SCROLL CONTAINER still contributes its FULL min-content width.  Its
 * automatic minimum main size is zero (css-flexbox-1 s4.5) -- so during
 * layout it can be flexed down to nothing, and layout_flex.c applies exactly
 * that to the item (layout_flex__min_main_is_scroll()) -- but that is a
 * floor on the item, not a change to what it asks of its container: the
 * container's min-content size is the sum of its items' min-content
 * CONTRIBUTIONS (css-flexbox-1 s9.9.1), and those are clamped by min/max
 * sizes, never reduced by them.  Chrome measures exactly that: a
 * `width: min-content` flex container around an `overflow: hidden` nowrap
 * item -- `flex: 1 1 0`, `min-width: 0`, `overflow: auto`, all the same --
 * is the width of the text; only `width: 0` on the item gets 0.
 *
 * This used to cap a scroll container at zero, for gitea's repo home: the
 * "Latest commit" bar is a `display: flex` grid item spanning the file
 * table's three tracks, and its commit-summary child clips
 * (`overflow: hidden; white-space: nowrap`, flex-shrink: 1), so the bar's
 * min_width carried the child's full 832px of text into the fr tracks and
 * the table ran under the sidebar.  That was the GRID's bug, not the flex
 * container's -- a grid item crossing a flexible track has an automatic
 * minimum of zero (css-grid-1 s6.6), whatever its content -- and it is
 * fixed there now (grid_item::fr_min_width).  The cap here meanwhile broke
 * consent.google.com's language menu: an absolutely positioned
 * `min-width: 112px` surface whose items are `display: flex` rows around a
 * clipping nowrap label.  Every row's contribution collapsed to its padding,
 * the menu's min-content came out below its min-width, and shrink-to-fit in
 * an 89px containing block gave it 112px -- Chrome gives it 197px, the
 * widest row -- so every language name was cut off after five letters.
 *
 * A DECLARED `min-width` is a FLOOR on the contribution and
 * never a cap: it replaces the item's automatic minimum for the item's own
 * layout, but the container still has to report a min-content size big enough
 * for the content (css-sizing-3 s5.2.1, "clamped by its min and max sizes").
 * Capping here is what broke cnn.com's "More from CNN" cards -- the thumbnail
 * link is `flex: 1 1 0` around a wrapper with `min-width: 100px`, and reading
 * that 100px as a cap made the link 100px wide while the picture inside
 * stayed 130px, so the headline was drawn over the picture.  The measured
 * behaviour is in tests/flexminw.html.
 *
 * An item that cannot shrink (flex-shrink: 0) contributes its full
 * min-content width, and so does one whose minimum is the automatic one.
 *
 * \param unit_len_ctx  CSS length conversion context
 * \param child         in-flow child of a horizontal-main-axis flex box
 * \return the child's outer min-content contribution in px
 */
static int layout_minmax_flex_contribution(const css_unit_ctx *unit_len_ctx,
		const struct box *child)
{
	css_fixed shrink = 0;
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;
	int mbp_fixed = 0;
	float mbp_frac = 0;

	if (child->style == NULL)
		return child->min_width;

	css_computed_flex_shrink(child->style, &shrink);
	if (shrink == 0)
		return child->min_width;

	if (css_computed_min_width(child->style, &value, &unit) ==
			CSS_MIN_WIDTH_SET) {
		/* A declared minimum only ever raises the contribution, and
		 * child->min_width is already at least the content's, so a
		 * percentage (unresolvable here) changes nothing either. */
		int floor;

		if (nscss_len_is_relative_to_box(unit))
			return child->min_width;

		floor = nscss_px_trunc(css_unit_len2device_px(child->style,
				unit_len_ctx, value, unit));

		calculate_mbp_width(unit_len_ctx, child->style, LEFT,
				true,
				false,
				false,
				&mbp_fixed, &mbp_frac);
		calculate_mbp_width(unit_len_ctx, child->style, RIGHT,
				true,
				false,
				false,
				&mbp_fixed, &mbp_frac);
		if (css_computed_box_sizing(child->style) !=
				CSS_BOX_SIZING_BORDER_BOX) {
			calculate_mbp_width(unit_len_ctx, child->style, LEFT,
					false, true, true,
					&mbp_fixed, &mbp_frac);
			calculate_mbp_width(unit_len_ctx, child->style, RIGHT,
					false, true, true,
					&mbp_fixed, &mbp_frac);
		}

		return max(child->min_width, max(floor + mbp_fixed, 0));
	}

	return child->min_width;
}

/**
 * Calculate minimum and maximum width of a block.
 *
 * \param block  box of type BLOCK, INLINE_BLOCK, or TABLE_CELL
 * \param font_func font functions
 * \param content The HTML content being layed out.
 * \post  block->min_width and block->max_width filled in,
 *        0 <= block->min_width <= block->max_width
 */
/**
 * Is this box one we lay out sideways?
 *
 * `writing-mode: vertical-rl` / `vertical-lr` turns the inline axis through a
 * right angle. A real implementation gives layout a second set of axes; this
 * port has one, so the line is laid out along the horizontal exactly as it
 * always was and then TURNED -- which is exact, being a quarter turn, and is
 * what the property is actually used for: one line of text standing up the
 * side of something. mspaintmeme.com's start menu is the case, a 26px rail
 * carrying `.start-menu-rail span{writing-mode:vertical-rl;
 * transform:rotate(180deg)}` -- laid out horizontally the label was 70px
 * wide, wrapped onto two lines and hung 22px outside the rail, and the
 * page's own half turn then painted that upside down.
 *
 * Both spellings turn the same way. They differ only in which direction
 * successive LINES stack, and a box with more than one line is not something
 * this can render anyway.
 *
 * The approximation shows where a real vertical mode would differ in more
 * than orientation: `text-orientation` is ignored (glyphs always lie on their
 * side, which is `sideways`, not the `mixed` default), several lines stack
 * the wrong way, and a box whose children are not all inline is left alone
 * rather than laid out sideways.
 */
static bool layout_box_is_vertical(const struct box *box)
{
	struct box *c;

	if (box->style == NULL || box->object != NULL ||
	    (box->parent != NULL && box->style == box->parent->style))
		return false;

	if (box->type != BOX_BLOCK && box->type != BOX_INLINE_BLOCK)
		return false;

	switch (css_computed_writing_mode(box->style)) {
	case CSS_WRITING_MODE_VERTICAL_RL:
	case CSS_WRITING_MODE_VERTICAL_LR:
		break;
	default:
		return false;
	}

	if (box->children == NULL)
		return false;

	for (c = box->children; c != NULL; c = c->next) {
		if (c->type != BOX_INLINE_CONTAINER)
			return false;
	}

	return true;
}


/**
 * Resolve a percentage `height` while measuring min/max widths.
 *
 * A percentage height is a fraction of the containing block's height, which
 * layout has not worked out yet -- but a DECLARED height on an ancestor is
 * knowable from computed style alone, and that is the shape this exists for:
 * the icon idiom `<span style="height:16px"><svg height="100%"></span>`.
 * Walk up through ancestors that are themselves percentage-height, folding
 * the fractions together, and stop at the first one with a definite height.
 *
 * \param  block    Box whose height is the percentage
 * \param  content  Content the box belongs to
 * \param  value    Computed height value (a percentage)
 * \param  unit     Its unit
 * \param  out      Updated with the resolved height in device pixels
 * \return true if a definite ancestor height was found
 */
static bool layout_minmax_pct_height(const struct box *block,
		const html_content *content,
		css_fixed value, css_unit unit, int *out)
{
	const struct box *cb = block->parent;
	css_fixed frac = value;
	unsigned i;

	if (unit != CSS_UNIT_PCT) {
		/* calc()/cqw: the basis is not a plain ancestor height. */
		return false;
	}

	for (i = 0; i < 8; i++) {
		enum css_height_e htype;
		css_fixed h = 0;
		css_unit hunit = CSS_UNIT_PX;

		/* Anonymous boxes -- an inline container, the block a flex
		 * container synthesises -- are not containing blocks. */
		while (cb != NULL && cb->style == NULL)
			cb = cb->parent;

		if (cb == NULL)
			return false;

		htype = css_computed_height(cb->style, &h, &hunit);
		if (htype != CSS_HEIGHT_SET) {
			/* auto: the percentage is indefinite. */
			return false;
		}

		if (nscss_len_is_relative_to_box(hunit) == false) {
			css_fixed px = css_unit_len2device_px(cb->style,
					&content->unit_len_ctx, h, hunit);

			*out = nscss_px_trunc(FDIV(FMUL(frac, px), F_100));
			return *out > 0;
		}

		if (hunit != CSS_UNIT_PCT)
			return false;

		frac = FDIV(FMUL(frac, h), F_100);
		cb = cb->parent;
	}

	return false;
}

static void layout_minmax_block_inner(
		struct box *block,
		const struct gui_layout_table *font_func,
		const html_content *content)
{
	struct box *child;
	int min = 0, max = 0;
	/* The measured content minimum, kept aside when a declared width
	 * replaces `min` below; INT_MIN while nothing has done that. */
	int flex_auto_min = INT_MIN;
	int extra_fixed = 0;
	float extra_frac = 0;
	enum css_width_e wtype = CSS_WIDTH_AUTO;
	css_fixed width = 0;
	css_unit wunit = CSS_UNIT_PX;
	enum css_height_e htype = CSS_HEIGHT_AUTO;
	css_fixed height = 0;
	css_unit hunit = CSS_UNIT_PX;
	enum css_box_sizing_e bs = CSS_BOX_SIZING_CONTENT_BOX;
	bool using_min_border_box = false;
	bool using_max_border_box = false;
	bool child_has_height = false;

	assert(block->type == BOX_BLOCK ||
			block->type == BOX_FLEX ||
			block->type == BOX_INLINE_FLEX ||
			block->type == BOX_GRID ||
			block->type == BOX_INLINE_GRID ||
			block->type == BOX_INLINE_BLOCK ||
			block->type == BOX_TABLE_CELL);

	/* check if the widths have already been calculated */
	if (block->max_width != UNKNOWN_MAX_WIDTH)
		return;

	if (block->style != NULL) {
		wtype = css_computed_width(block->style, &width, &wunit);
		htype = css_computed_height(block->style, &height, &hunit);
		bs = css_computed_box_sizing(block->style);
	}

	/* set whether the minimum width is of any interest for this box */
	if (((block->parent && lh__box_is_float_box(block->parent)) ||
			block->type == BOX_INLINE_BLOCK ||
			block->type == BOX_INLINE_FLEX ||
			block->type == BOX_INLINE_GRID) &&
			wtype != CSS_WIDTH_SET) {
		/* box shrinks to fit; need minimum width */
		block->flags |= NEED_MIN;
	} else if (block->type == BOX_TABLE_CELL) {
		/* box shrinks to fit; need minimum width */
		block->flags |= NEED_MIN;
	} else if (block->parent && (block->parent->flags & NEED_MIN) &&
			wtype != CSS_WIDTH_SET) {
		/* box inside shrink-to-fit context; need minimum width */
		block->flags |= NEED_MIN;
	} else if (block->parent && (block->parent->type == BOX_FLEX ||
			block->parent->type == BOX_GRID)) {
		/* box is a flex or grid item */
		block->flags |= NEED_MIN;
	}

	if (block->gadget && (block->gadget->type == GADGET_TEXTBOX ||
			block->gadget->type == GADGET_PASSWORD ||
			block->gadget->type == GADGET_FILE ||
			block->gadget->type == GADGET_TEXTAREA) &&
			block->style && wtype == CSS_WIDTH_AUTO) {
		css_fixed size = INTTOFIX(10);
		css_unit unit = CSS_UNIT_EM;

		min = max = nscss_px_trunc(css_unit_len2device_px(block->style,
				&content->unit_len_ctx, size, unit));

		block->flags |= HAS_HEIGHT;
	}

	if (block->gadget && (block->gadget->type == GADGET_RADIO ||
			block->gadget->type == GADGET_CHECKBOX) &&
			block->style && wtype == CSS_WIDTH_AUTO) {
		css_fixed size = INTTOFIX(1);
		css_unit unit = CSS_UNIT_EM;

		/* form checkbox or radio button
		 * if width is AUTO, set it to 1em */
		min = max = nscss_px_trunc(css_unit_len2device_px(block->style,
				&content->unit_len_ctx, size, unit));

		block->flags |= HAS_HEIGHT;
	}

	if (block->object) {
		if (content_get_type(block->object) == CONTENT_HTML) {
			layout_minmax_block(html_get_box_tree(block->object),
					font_func, content);
			min = html_get_box_tree(block->object)->min_width;
			max = html_get_box_tree(block->object)->max_width;
		} else {
			int iw = content_get_width(block->object);
			int ih = content_get_height(block->object);

			min = max = iw;

			/* A content with no intrinsic ratio reports the
			 * viewport it was parsed into, not a width: its
			 * max-content contribution is the default object
			 * size (see layout_get_object_dimensions()). */
			if (content_get_no_intrinsic_ratio(block->object))
				min = max = DEFAULT_OBJECT_WIDTH;

			/* A replaced box with a definite height and auto width
			 * is as wide as its intrinsic RATIO makes it, not as
			 * wide as its intrinsic width (CSS 2.1 10.3.2). This
			 * matters for a replaced FLEX ITEM: layout_flex.c has
			 * no object handling of its own, so the base size it
			 * uses is exactly this max_width -- and taking the
			 * intrinsic width neat stretched the box horizontally
			 * while the height obeyed the CSS. BBC Sport's
			 * masthead (an inline-flex wrapper around
			 * `<svg viewBox="0 0 762 170">` with height:1.625rem)
			 * came out 300x26 instead of 118x26, i.e. the wordmark
			 * was squashed 2.5:1 and looked shredded. */
			/* A PERCENTAGE height counts as definite here when an
			 * ancestor pins it down, because that is how an icon
			 * is written: `<span style="height:16px">` around
			 * `<svg height="100%">`. booking.com's icons are
			 * `<svg width="50px" viewBox="0 0 24 24">` in exactly
			 * that wrapper, so every one of them reported 50px as
			 * its min AND max content width while laying out 16px
			 * wide -- and the inline-block wrapper, which shrinks
			 * to max-content, was 50px. Each icon sat in 34px of
			 * blank space: the wishlist hearts became wide white
			 * plates, the review stars spread across the card, and
			 * the search bar's bed icon pushed its label sideways. */
			if (htype == CSS_HEIGHT_SET &&
					wtype != CSS_WIDTH_SET && ih > 0 &&
					content_get_no_intrinsic_ratio(
						block->object) == false) {
				int ch = -1;

				if (nscss_len_is_relative_to_box(hunit) ==
						false) {
					ch = nscss_px_trunc(
						css_unit_len2device_px(
							block->style,
							&content->unit_len_ctx,
							height, hunit));
				} else if (layout_minmax_pct_height(block,
						content, height, hunit,
						&ch) == false) {
					ch = -1;
				}

				if (ch > 0)
					min = max = (int) (((int64_t) ch * iw) /
							ih);
			}
		}

		block->flags |= HAS_HEIGHT;
	} else if (layout_box_is_canvas(block)) {
		/* A canvas has no `object`, and since its width/height
		 * attributes stopped being presentational hints (see hints.c)
		 * it has no computed width either -- so it fell through to the
		 * child loop below and measured 0. Its min-content and
		 * max-content widths are both the used width of the bitmap,
		 * exactly as for any other replaced box.
		 *
		 * The gameLive field is the case: two `position:absolute`
		 * canvases sized only from JS (`canvas.width = 500`). An
		 * absolutely positioned box with `left:0` and auto width
		 * shrinks to fit, i.e. straight to these min/max, so both
		 * canvases were laid out 0x0 and the grid never appeared. */
		int cw = AUTO, ch = AUTO;

		if (wtype == CSS_WIDTH_SET &&
				nscss_len_is_relative_to_box(wunit) == false) {
			cw = nscss_px_trunc(css_unit_len2device_px(block->style,
					&content->unit_len_ctx, width, wunit));
		}
		if (htype == CSS_HEIGHT_SET &&
				nscss_len_is_relative_to_box(hunit) == false) {
			ch = nscss_px_trunc(css_unit_len2device_px(block->style,
					&content->unit_len_ctx, height, hunit));
		}

		layout_canvas_dimensions(block, &cw, &ch,
				0, -1, 0, -1);
		min = max = cw;

		block->flags |= HAS_HEIGHT;
	} else if (block->flags & IFRAME) {
		/** \todo do we need to know the min/max width of the iframe's
		 * content? */
		block->flags |= HAS_HEIGHT;
	} else {
		/* recurse through children */
		for (child = block->children; child; child = child->next) {
			switch (child->type) {
			case BOX_FLEX:
			case BOX_GRID:
			case BOX_BLOCK:
				layout_minmax_block(child, font_func,
						content);
				if (child->flags & HAS_HEIGHT)
					child_has_height = true;
				break;
			case BOX_INLINE_CONTAINER:
				if (block->flags & NEED_MIN)
					child->flags |= NEED_MIN;

				layout_minmax_inline_container(child,
						&child_has_height, font_func,
						content);
				if (child_has_height &&
						child ==
						child->parent->children) {
					block->flags |= MAKE_HEIGHT;
				}
				break;
			case BOX_TABLE:
				layout_minmax_table(child, font_func,
						content);
				/* todo: fix for zero height tables */
				child_has_height = true;
				child->flags |= MAKE_HEIGHT;
				break;
			default:
				assert(0);
			}
			assert(child->max_width != UNKNOWN_MAX_WIDTH);

			if (child->style &&
					(css_computed_position(child->style) ==
							CSS_POSITION_ABSOLUTE ||
					css_computed_position(child->style) ==
							CSS_POSITION_FIXED)) {
				/* This child is positioned out of normal flow,
				 * so it will have no affect on width */
				continue;
			}

			if (lh__box_is_flex_container(block) &&
			    lh__flex_main_is_horizontal(block)) {
				int contrib = layout_minmax_flex_contribution(
						&content->unit_len_ctx, child);

				if (block->style != NULL &&
				    css_computed_flex_wrap(block->style) ==
						CSS_FLEX_WRAP_NOWRAP) {
					min += contrib;
				} else {
					if (min < contrib)
						min = contrib;
				}
				max += child->max_width;

			} else {
				if (min < child->min_width)
					min = child->min_width;
				if (max < child->max_width)
					max = child->max_width;
			}

			if (child_has_height)
				block->flags |= HAS_HEIGHT;
		}

		/* A horizontal flex container's main size includes the
		 * column-gap between each pair of in-flow items. Without this
		 * the shrink-to-fit width is computed too narrow, and the
		 * default flex-shrink then eats exactly the gaps we insert at
		 * layout time -- so gapped flex rows rendered with no spacing. */
		if (lh__box_is_flex_container(block) &&
		    lh__flex_main_is_horizontal(block) &&
		    block->style != NULL) {
			{
				int gap = lh__gap_px(block, false,
						&content->unit_len_ctx);
				int n = 0;

				for (child = block->children; child;
						child = child->next) {
					if (child->style != NULL &&
					    (css_computed_position(child->style)
						== CSS_POSITION_ABSOLUTE ||
					     css_computed_position(child->style)
						== CSS_POSITION_FIXED))
						continue;
					n++;
				}

				if (gap > 0 && n > 1) {
					int total = gap * (n - 1);
					max += total;
					/* nowrap keeps all items on one line, so
					 * the gaps are part of the min width too. */
					if (css_computed_flex_wrap(block->style)
						== CSS_FLEX_WRAP_NOWRAP)
						min += total;
				}
			}
		}

		/* A grid container's columns sit SIDE BY SIDE, so the loop
		 * above -- which takes the widest child -- measures one
		 * column, not the row. Where the result is actually used
		 * (a grid that shrinks to fit, or is a flex/grid item) the
		 * container then came out one column wide and the remaining
		 * columns overflowed it, with any centring done against the
		 * wrong width: apple.com's hero `.tile-ctas` is a two-button
		 * grid that measured 138px instead of 275px, so "Learn more"
		 * and "Shop iPhone" sat left of centre with the second one
		 * hanging outside. */
		if (block->type == BOX_GRID ||
				block->type == BOX_INLINE_GRID) {
			layout_minmax_grid(block, &min, &max, content);
		}
	}

	if (max < min) {
		box_dump(&content->unit_len_ctx, stderr, block, 0, true);
		assert(0);
	}

	/* Border and padding, needed below to compare a border-box declared
	 * size against a content-box measured one. Percentage margins/padding
	 * are wrong here (the available width is not known yet); the margins
	 * are added to the same accumulator further down, so this must stay
	 * ahead of that call to keep the running total in the right order. */
	calculate_mbp_width(&content->unit_len_ctx, block->style, LEFT,
			false, true, true, &extra_fixed, &extra_frac);
	calculate_mbp_width(&content->unit_len_ctx, block->style, RIGHT,
			false, true, true, &extra_fixed, &extra_frac);

	/* fixed width takes priority */
	/* Flex items are normally excluded here so the flex algorithm can size
	 * them (and flex-shrink can take a non-replaced item below its declared
	 * width). But a *replaced* flex item (e.g. <img width="20">) reports its
	 * intrinsic width as min/max (see block->object handling above); if a
	 * definite width is not applied, the flex sizing floors the item at that
	 * intrinsic width and blows it up (a 20px avatar of a 464px image renders
	 * 464px wide). A definite width on a replaced element IS its size, so let
	 * it take priority for replaced flex items too. */
	/* REPLACE_DIM counts like a present object: the dimensions are known
	 * from the width/height attributes BEFORE the fetch finishes, and
	 * html_object_done() does not invalidate cached ancestor min/max for
	 * REPLACE_DIM boxes -- so a min computed here while the object was
	 * still in flight is never recomputed. A replaced flex item measured
	 * in that window got min=0 and flex-shrink crushed it to nothing
	 * (compressor.io's navbar logo vanished: `flex:1 1` sibling to a
	 * width:100% nav). */
	if (block->type != BOX_TABLE_CELL &&
			(!lh__box_is_flex_item(block) ||
			 block->object != NULL ||
			 (block->flags & REPLACE_DIM))) {
		bool border_box = bs == CSS_BOX_SIZING_BORDER_BOX;
		enum css_max_width_e max_type;
		enum css_min_width_e min_type;
		css_unit unit = CSS_UNIT_PX;
		css_fixed value = 0;
		int declared_min = INT_MIN;
		int content_min = min;

		if (wtype == CSS_WIDTH_SET && nscss_len_is_relative_to_box(wunit) == false) {
			min = max = FIXTOINT(
					css_unit_len2device_px(block->style,
					&content->unit_len_ctx, width, wunit));
			using_max_border_box = border_box;
			using_min_border_box = border_box;
		}

		min_type = css_computed_min_width(block->style, &value, &unit);
		if (min_type == CSS_MIN_WIDTH_SET && nscss_len_is_relative_to_box(unit) == false) {
			int val = nscss_px_trunc(css_unit_len2device_px(block->style,
					&content->unit_len_ctx, value, unit));

			declared_min = val;

			if (min < val) {
				min = val;
				using_min_border_box = border_box;
			}
		}

		max_type = css_computed_max_width(block->style, &value, &unit);
		if (max_type == CSS_MAX_WIDTH_SET && nscss_len_is_relative_to_box(unit) == false) {
			int val = nscss_px_trunc(css_unit_len2device_px(block->style,
					&content->unit_len_ctx, value, unit));

			if (val >= 0 && max > val) {
				max = val;
				using_max_border_box = border_box;
			}

			/* A replaced box cannot be laid out wider than its own
			 * max-width, so that cap bounds the min-content
			 * contribution as well -- for a replaced box the two
			 * are the same measurement (min = max = intrinsic
			 * width, above). Clamping only `max` left the floor at
			 * the natural size, and the raise-max-to-meet-min step
			 * at the end of this branch then pulled `max` back up
			 * to it, undoing the cap outright. */
			if (val >= 0 && min > val &&
					(block->object != NULL ||
					 (block->flags & REPLACE_DIM))) {
				min = val;
				using_min_border_box = border_box;
			}
		}

		/* A PERCENTAGE max-width says the box shrinks with its
		 * containing block, so a fixed `width` beside it is NOT a
		 * min-content floor -- the same reasoning as the replaced-box
		 * rule below, which this generalises to ordinary blocks. The
		 * preferred (max-content) width stays at the declared width;
		 * only the floor drops back to what the content itself needs,
		 * or to an explicit `min-width` if the author gave one.
		 *
		 * olx.ua's listing page is the case: the "safe deal" strip is
		 * `width:1280px; max-width:100%`, so it reported a min-content
		 * width of 1280 in a 997px viewport. That floor propagated up
		 * through the column flex box into the 12-column grid around
		 * it, whose track then could not shrink -- the right-hand
		 * column was laid out 1312px wide at x=536 and its return-
		 * policy sentence, 725px of text in a 1248px paragraph, never
		 * had a reason to wrap. */
		if (block->object == NULL &&
				wtype == CSS_WIDTH_SET &&
				nscss_len_is_relative_to_box(wunit) == false &&
				max_type == CSS_MAX_WIDTH_SET &&
				nscss_len_is_relative_to_box(unit)) {
			if (declared_min != INT_MIN && declared_min > content_min) {
				if (min > declared_min) {
					min = declared_min;
					using_min_border_box = border_box;
				}
			} else if (min > content_min) {
				min = content_min;
				using_min_border_box = false;
			}
		}

		/* `min-width` beats both the content and `max-width`: the used
		 * width is max(min-width, min(max-width, w)) (CSS 2.1 10.4),
		 * so a declared minimum is a floor on the MAX-content
		 * contribution as well, not only on the min-content one.
		 * Without raising max here the `max < min` reconciliation at
		 * the end of this function pulled min back DOWN to the
		 * measured content width and the declared size was lost
		 * outright. discord.com's hero art is exactly that shape --
		 * `width:100%; min-width:600px; max-width:600px` over
		 * absolutely-positioned children, so it measures nothing of
		 * its own -- and it reported zero: its `margin-left:auto`
		 * flex-item ancestor then collapsed to zero width, was pushed
		 * to the right edge of the row by that auto margin, and the
		 * whole illustration rendered off the side of the page. */
		if (declared_min != INT_MIN &&
				layout_minmax_content_basis(max,
					using_max_border_box, extra_fixed) <
				layout_minmax_content_basis(declared_min,
					border_box, extra_fixed)) {
			max = declared_min;
			using_max_border_box = border_box;
		}

		/* A replaced box reports its intrinsic width as min AND max
		 * (see the block->object handling above), which makes that
		 * width a hard floor for every ancestor's min-content width.
		 * A PERCENTAGE width or max-width says the box shrinks with
		 * its containing block, so the intrinsic width is not a
		 * minimum at all -- leave max (the preferred width) alone and
		 * drop the floor. brave.com's compare cards sit in containers
		 * whose auto_width is below min_width and so are widened to
		 * min_width: a bare `<img class="w-full">` on a 3456px asset
		 * pinned those cards to 3456px in a 997px viewport and the
		 * page reformatted to 4276px wide. */
		if (block->object != NULL &&
				((wtype == CSS_WIDTH_SET &&
				  nscss_len_is_relative_to_box(wunit)) ||
				 (max_type == CSS_MAX_WIDTH_SET &&
				  nscss_len_is_relative_to_box(unit)))) {
			min = 0;
			using_min_border_box = border_box;
		}
	} else if (lh__box_is_flex_item(block) && block->object == NULL &&
			block->style != NULL) {
		/* Flexbox automatic minimum size (css-flexbox-1 §4.5): a flex
		 * item's min-width:auto is the CONTENT-size suggestion capped by
		 * the SPECIFIED-size suggestion. Without the cap, a masonry
		 * column `width:251px` whose tiles hold a natural-480px <img>
		 * kept min_width=480 and inflated the flex row (giphy.com's gif
		 * grid spread over ~1.7 viewports with ragged gaps). An explicit
		 * non-auto min-width replaces the automatic minimum entirely --
		 * but only as the FLEX FLOOR, which layout_flex.c takes from
		 * min_main (layout_find_dimensions), not from here. What is
		 * stored in block->min_width is also the box's min-content
		 * CONTRIBUTION to its ancestors, and there an explicit
		 * min-width CLAMPS the content minimum, it does not replace it
		 * (css-sizing-3 §5.2.1). Overwriting hid fixed-width content
		 * from the enclosing flex line: cnn.com's "More from CNN"
		 * headline rows wrap a `width:130px` thumbnail in a
		 * `min-width:100px` media column, so the row's first item was
		 * floored at 100px while the thumbnail still painted 130px and
		 * ran 30px under the headline text beside it.
		 *
		 * This relies on css_computed_min_width() reporting `auto` as
		 * CSS_MIN_WIDTH_AUTO. libcss used to rewrite it to SET 0 for any
		 * box whose own display was not flex, which made an unspecified
		 * min-width look like an author's `min-width:0` and zeroed the
		 * automatic minimum for every plain <div> flex item -- see the
		 * note in libcss/src/select/computed.c.
		 *
		 * The scroll-container half of §4.5 ("the automatic minimum size
		 * is zero") is NOT applied here, for the same reason: it is a
		 * floor on the ITEM, while this value doubles as the min-content
		 * contribution to ancestors, which stays content-derived.
		 * Zeroing it here made seznam.cz's trending-topic pills collapse
		 * from ~209px to their 15px of padding -- their label clips with
		 * `overflow:hidden; white-space:nowrap`, so the whole rail lost
		 * its width and shrank to slivers. layout_flex.c applies the
		 * rule against the item instead
		 * (layout_flex__min_main_is_scroll()). */
		/* `flex-basis: content` says "size me by my content" and beats
		 * the declared width outright (CSS Flexbox 7.2.3) -- for the
		 * minimum as much as for the max-content contribution. With no
		 * definite preferred main size there is no specified size
		 * suggestion, so 4.5's content-based minimum is the content
		 * one. Taking the width as `min` re-raised `max` back to it
		 * further down ("raise max to meet min"), and an item whose
		 * content is NARROWER than its width came back out at the
		 * width -- exactly what `flex-basis: content` asks not to
		 * happen. */
		bool basis_is_content;
		bool border_box = bs == CSS_BOX_SIZING_BORDER_BOX;
		enum css_max_width_e max_type;
		enum css_min_width_e min_type;
		css_unit unit = CSS_UNIT_PX;
		css_fixed value = 0;

		{
			css_fixed blen = 0;
			css_unit bunit = CSS_UNIT_PX;

			basis_is_content = css_computed_flex_basis(
					block->style, &blen, &bunit) ==
					CSS_FLEX_BASIS_CONTENT;
		}

		min_type = css_computed_min_width(block->style, &value, &unit);
		if (min_type == CSS_MIN_WIDTH_SET && nscss_len_is_relative_to_box(unit) == false) {
			int val = nscss_px_trunc(css_unit_len2device_px(block->style,
					&content->unit_len_ctx, value, unit));

			if (min < val) {
				min = val;
				using_min_border_box = border_box;
			}
		} else if (basis_is_content == false &&
				wtype == CSS_WIDTH_SET &&
				nscss_len_is_relative_to_box(wunit) == false) {
			int spec = nscss_px_trunc(css_unit_len2device_px(block->style,
					&content->unit_len_ctx, width, wunit));

			/* The specified size suggestion is the whole story for an
			 * item sized purely by `width`: it caps a larger content
			 * minimum (the masonry case above) and it IS the minimum
			 * when the content has none of its own. A box holding only
			 * a replaced child measures min-content 0 -- the image can
			 * scale to nothing -- so seznam.cz's `w-6` avatar wrapper
			 * contributed 0 to the pill around it, the pill came out
			 * one avatar too narrow, and its label was laid straight
			 * over the picture instead of beside it.
			 *
			 * The value carries the box's own box-sizing basis,
			 * like every other declared width taken here. Leaving
			 * the flag alone let a border-box `width` be deducted
			 * from `max` and not from `min`, so the pair came out
			 * padding+border apart and the raise-max-to-meet-min
			 * step below settled on the CONTENT-basis one --
			 * padding counted twice. vimeo.com's footer button is
			 * the case: an `overflow:hidden; width:3rem; padding:
			 * 0 14px` arrow chip (`*{box-sizing:border-box}`)
			 * reported 76px instead of 48, so the button's
			 * shrink-to-fit width had 28px of free space in it
			 * that `justify-content: space-between` opened up
			 * between the label and the chip -- and the chip was
			 * pushed out past the button's own background pill. */
			if (spec >= 0) {
				/* Keep what the CONTENT asked for: this is
				 * the item's automatic minimum size, and
				 * flex-shrink is allowed to take the item
				 * down to it. See box->content_min_width. */
				flex_auto_min = min;
				min = spec;
				using_min_border_box = border_box;
			}
		}

		/* A definite width is the item's flex base size, so it is also what
		 * the item contributes to an ancestor's max-content width -- the
		 * exclusion above is about the item's own USED size (flex-shrink may
		 * still push it below the declared width), not about what it makes
		 * its parent ask for. Only `max` is raised here for that reason;
		 * raising `min` too would re-freeze the item against shrinking.
		 *
		 * Without this a box sized purely by `width`, with no content of its
		 * own to measure, reports max_width 0 and every flex ancestor comes
		 * out exactly that much too narrow. git.kolibrios.org's language
		 * legend is the case: each entry is a flex row holding a
		 * `.color-icon{width:14px}` swatch, an empty <i>, so every entry was
		 * laid out 14px short, its text spilled past its own box onto the
		 * next entry, and the legend rendered as one crowded run of
		 * overlapping labels instead of separated items.
		 *
		 * It REPLACES the measured value rather than only raising it:
		 * a definite width is the box's max-content contribution
		 * (css-sizing-3 5.2.2), so content wider than the box does not
		 * enlarge what the box asks of its parent -- it overflows, and
		 * clips or not according to the box's own overflow. The
		 * non-flex branch above has always written `min = max = spec`
		 * for the same reason.
		 *
		 * vimeo.com's hero "Play" button is the case: a `w-6`
		 * (24px) `overflow:hidden` icon slot holds two stacked 24px
		 * arrows, one slid out of view by a negative margin, so it
		 * measured 48px of max-content. The button was built 24px
		 * wider than its own contents and its label sat off-centre
		 * with a gap of empty background after the arrow. */
		{
			/* ...unless the item asked to be sized by its content.
			 * `flex-basis: content` beats the declared width
			 * outright (CSS Flexbox 7.2.3) -- the width is not even
			 * a fallback -- and the flex algorithm reads this very
			 * max_width as the item's content size. Replacing it
			 * with the declared width here is what made
			 * `flex-basis: content` behave exactly like
			 * `flex-basis: auto`. */
			if (basis_is_content == false &&
					wtype == CSS_WIDTH_SET &&
					nscss_len_is_relative_to_box(wunit) ==
						false) {
				int spec = nscss_px_trunc(css_unit_len2device_px(
						block->style,
						&content->unit_len_ctx,
						width, wunit));

				if (spec >= 0) {
					max = spec;
					using_max_border_box = border_box;
				}
			}
		}

		/* ...and a `max-width` caps that contribution (css-sizing-3
		 * 5.2.2: an intrinsic contribution is clamped by the box's own
		 * max size). The first branch above does this for every other
		 * kind of box; a flex item was excluded along with everything
		 * else and so reported its full unclamped max-content, which
		 * is what an ancestor's fit-content width is built from.
		 *
		 * vimeo.com's "Built for how you work" is the case: an
		 * `align-items:center` column holds a sub-column of a
		 * `max-width:56.25rem` heading and a `max-width:45rem`
		 * paragraph. The paragraph measures 1264px of max-content, so
		 * the sub-column claimed all 918px available instead of
		 * fit-content 720 -- and its two `text-align:center` children,
		 * each clamped to their own max-width and sat at cross-start,
		 * centred their text 99px left of the section.
		 *
		 * `max` only: the floor stays content-derived, exactly as in
		 * the min-width case above. */
		max_type = css_computed_max_width(block->style, &value, &unit);
		if (max_type == CSS_MAX_WIDTH_SET &&
				nscss_len_is_relative_to_box(unit) == false) {
			int val = nscss_px_trunc(css_unit_len2device_px(block->style,
					&content->unit_len_ctx, value, unit));

			if (val >= 0 && layout_minmax_content_basis(max,
					using_max_border_box, extra_fixed) >
					layout_minmax_content_basis(val,
						border_box, extra_fixed)) {
				max = val;
				using_max_border_box = border_box;
			}
		}

		/* Raising max to meet min carries min's box-sizing basis with
		 * it. Without that the border-box deduction below is applied to
		 * one and not the other, and the pair comes out
		 * padding+border apart: git.kolibrios.org's "go to file" field
		 * has a `min-width:18px` <kbd> shortcut badge with
		 * `box-sizing:border-box`, and the badge reported min 18 /
		 * max 28 and was laid out 28px wide -- ten pixels of its own
		 * padding counted twice.
		 *
		 * The two are only comparable in a common basis, for the same
		 * reason. A `box-sizing:border-box; min-width:232px` item
		 * measuring 215px of CONTENT looks narrower than its minimum,
		 * so max was overwritten with 232 -- 48px of padding short of
		 * the 263 it asked for -- and the flex base size came back at
		 * the bare minimum. That is discord.com's "Download for
		 * Windows" button: sized to its min-width instead of its
		 * text, the label wrapped onto two lines. */
		if (layout_minmax_content_basis(max, using_max_border_box,
					extra_fixed) <
				layout_minmax_content_basis(min,
					using_min_border_box, extra_fixed)) {
			max = min;
			using_max_border_box = using_min_border_box;
		}
	} else if (block->type == BOX_TABLE_CELL && block->style != NULL) {
		/* Auto table layout: a cell's explicit `width` is the column
		 * algorithm's business (table.c column types), but CSS
		 * min-/max-width must still clamp the cell's intrinsic
		 * contribution. Without the max-width clamp a wide nowrap strip
		 * inside a max-width'd sidebar cell (e.g. notebookcheck's deals
		 * column: max-width:336px, max-content 16000px+) blows its
		 * column up and crushes the main column to min-content. CSS 2.1
		 * leaves this undefined; CSS Tables 3 and other engines apply
		 * it. */
		bool border_box = bs == CSS_BOX_SIZING_BORDER_BOX;
		enum css_max_width_e max_type;
		enum css_min_width_e min_type;
		css_unit unit = CSS_UNIT_PX;
		css_fixed value = 0;


		min_type = css_computed_min_width(block->style, &value, &unit);
		if (min_type == CSS_MIN_WIDTH_SET && nscss_len_is_relative_to_box(unit) == false) {
			int val = nscss_px_trunc(css_unit_len2device_px(block->style,
					&content->unit_len_ctx, value, unit));

			if (min < val) {
				min = val;
				using_min_border_box = border_box;
			}
		}

		max_type = css_computed_max_width(block->style, &value, &unit);
		if (max_type == CSS_MAX_WIDTH_SET && nscss_len_is_relative_to_box(unit) == false) {
			int val = nscss_px_trunc(css_unit_len2device_px(block->style,
					&content->unit_len_ctx, value, unit));

			if (val >= 0 && max > val) {
				max = val;
				using_max_border_box = border_box;
			}
		}
	}

	if (htype == CSS_HEIGHT_SET && nscss_len_is_relative_to_box(hunit) == false &&
			height > INTTOFIX(0)) {
		block->flags |= MAKE_HEIGHT;
		block->flags |= HAS_HEIGHT;
	}

	/* A positive min-height is content enough for the margin above to
	 * land on this box (and its ancestors) -- HAS_HEIGHT -- but it is not
	 * MAKE_HEIGHT: the last child's bottom margin still collapses through
	 * the box's bottom (WPT min-height-006, margin-collapse-min-height-003).
	 * See lh__box_min_height_positive(). */
	if (lh__box_min_height_positive(block))
		block->flags |= HAS_HEIGHT;

	if (using_max_border_box) {
		max -= extra_fixed;
		max = max(max, 0);
	}

	if (using_min_border_box) {
		min -= extra_fixed;
		min = max(min, 0);
	}

	if (max < min) {
		min = max;
	}

	/* A SCROLLING box's content does not force its minimum size: the
	 * overflow scrolls, so nothing about the content is a floor. Without
	 * this a horizontal card carousel (display:flex, nowrap,
	 * overflow-x:auto) propagates a wider-than-viewport min-content through
	 * every ancestor -- this port widens a block to its min_width -- and
	 * reformats the whole page that wide. An explicit width is kept as the
	 * minimum (wtype gate).
	 *
	 * SCROLL and AUTO only, deliberately NOT hidden/clip. A clipping box is
	 * not a scroll container for this purpose and its content still sizes
	 * it: seznam.cz's trending-topic pills clip their label with
	 * `overflow:hidden; white-space:nowrap`, and zeroing there collapsed
	 * each pill's min-content from ~209px to the 15px of its own padding,
	 * shrinking the whole rail to slivers. Chrome agrees --
	 * `width:min-content` around an overflow:hidden nowrap line is the
	 * width of that line.
	 *
	 * The flexbox half of the rule (css-flexbox-1 §4.5, "if the item is a
	 * scroll container the automatic minimum size is zero") is separate and
	 * lives in layout_flex.c, applied against the ITEM. */
	if (block->style != NULL &&
	    (wtype != CSS_WIDTH_SET || nscss_len_is_relative_to_box(wunit))) {
		/* A PERCENTAGE width is no floor either -- it shrinks with the
		 * containing block -- and `width:100%` is exactly how a scroll
		 * viewport is written: seznam.cz's
		 * `.mol-slideable-content__content` is one, so the 3831px of
		 * trending-topic rail behind it still reformatted the page to
		 * 1253px until the gate stopped looking at it as a fixed width.
		 *
		 * used, not computed overflow: a box with only overflow-y set
		 * scrolls on x too (CSS Overflow 3), and that is exactly the
		 * shape a carousel row has.
		 *
		 * NOT inside an absolutely positioned subtree, though. There
		 * the minimum never propagates to the page (the positioned
		 * ancestor is skipped by its parent's minmax pass), so zeroing
		 * it protects nothing and only starves the ancestor's
		 * shrink-to-fit -- which is what Chrome feeds with the real
		 * min-content. consent.google.com's language menu is an
		 * absolutely positioned `min-width: 112px` surface whose list
		 * wrapper is `overflow-y: auto; max-height: 521px`: the
		 * wrapper reported 0 under a 168px list, the menu's min fell
		 * to its 112px min-width, and shrink-to-fit in an 89px
		 * containing block left it 112px wide -- every language name
		 * cut off after five letters. Chrome: 197px, the widest row
		 * plus its scrollbar. */
		enum css_overflow_e ox = box_used_overflow_x(block);
		if ((ox == CSS_OVERFLOW_SCROLL || ox == CSS_OVERFLOW_AUTO) &&
				!layout__in_positioned_subtree(block)) {
			min = 0;
		}
	}

	calculate_mbp_width(&content->unit_len_ctx, block->style, LEFT,
			true, false, false, &extra_fixed, &extra_frac);
	calculate_mbp_width(&content->unit_len_ctx, block->style, RIGHT,
			true, false, false, &extra_fixed, &extra_frac);

	/* css-sizing-3: a percentage margin or padding is a CYCLIC percentage
	 * -- what it is worth depends on the size being computed -- and for
	 * intrinsic size contributions it resolves against ZERO. The real
	 * percentage is applied later, during layout, once the containing
	 * block is known. extra_frac has therefore already done its job by
	 * being collected and is deliberately not consulted here.
	 *
	 * This used to solve W = min + fixed + frac * W instead, i.e.
	 * (min + fixed) / (1 - frac) -- a pre-spec shrink-to-fit heuristic no
	 * engine implements. It divides by nearly zero exactly where the spec
	 * says to substitute zero, and it forced the fixed part to be clamped
	 * non-negative to keep the quotient sane.
	 *
	 * That combination broke the full-bleed idiom
	 * `width:100vw; margin-inline: calc(50% - 50vw)`. css-values-4 makes a
	 * math function a single expression: the percentage is substituted
	 * with zero INSIDE it and the whole thing is then evaluated, so each
	 * side contributes calc(0 - 50vw) = -498px against a 997px viewport
	 * and the box constrains its container by 997 - 498 - 498 = 0, which
	 * is the entire point of the idiom. Splitting the pair apart and
	 * clamping the halves independently kept +50% +50% (capped at 0.9) but
	 * threw the -996px away, so pcworld.com's sticky ad banner reported a
	 * min-content width of 997 / 0.1 = 9969px. That floor propagated up
	 * through <main> to the twelve `1fr` columns of `.grid`, which could
	 * then not shrink to the 949px available; the `2fr 1fr` hero split
	 * inside it put the secondary column at x=6615 in a 997px viewport and
	 * the top two teasers were simply off-screen.
	 *
	 * Only the SUM is clamped: a negative margin legitimately reduces an
	 * intrinsic contribution, it is just that the result is a size and
	 * sizes are not negative. Clamping extra_fixed on its own is what
	 * discarded the negative half. Floats took the undivided form already,
	 * so the two cases now agree and the float test is gone. */
	block->min_width = max(min + extra_fixed, 0);
	block->max_width = max(max + extra_fixed, 0);
	/* Never above min_width: every clamp applied to `min` after the
	 * declared width took its place (the border-box deduction, max<min,
	 * the scroll-container zeroing) applies to the content minimum too. */
	block->content_min_width = (flex_auto_min == INT_MIN) ?
			block->min_width :
			min(max(flex_auto_min + extra_fixed, 0),
			    block->min_width);

	/* A sideways box contributes its BLOCK size to the parent's inline
	 * axis: what the parent sees as a width is the height of the line
	 * standing up in it. That height is not known until the line is laid
	 * out, so the parent is given the style's own line-height -- exact
	 * for the one-line-of-text case this serves, and corrected against
	 * the measured height in layout_block_context() either way. The
	 * inline extent measured here is what that layout runs at. */
	if (layout_box_is_vertical(block)) {
		int lh = lh__line_height_px(&content->unit_len_ctx,
				block->style);

		block->wm_extent = max;
		block->flags |= VERTICAL_WM;
		block->min_width = block->max_width =
				max(lh + extra_fixed, 0);
		block->content_min_width = block->min_width;
	}

	assert(0 <= block->min_width);
	assert(block->min_width <= block->max_width);
}


/**
 * Find next block that current margin collapses to.
 *
 * \param  unit_len_ctx  Length conversion context
 * \param  box    box to start tree-order search from (top margin is included)
 * \param  block  box responsible for current block fromatting context
 * \param  viewport_height  height of viewport in px
 * \param  max_pos_margin  updated to to maximum positive margin encountered
 * \param  max_neg_margin  updated to to maximum negative margin encountered
 * \return  next box that current margin collapses to, or NULL if none.
 */
/**
 * A positive min-height makes a box not self-collapsing (CSS 2.1 8.3.1), so
 * a margin cannot run through it -- WPT min-height-006: the paragraph's
 * margin went straight through an empty `min-height: 96px` block and was
 * lost. It does NOT stop the last child's bottom margin collapsing with the
 * box's own, which is why this is not MAKE_HEIGHT
 * (margin-collapse-min-height-003).
 */
static bool lh__box_min_height_positive(const struct box *box)
{
	css_fixed mh = 0;
	css_unit mhu = CSS_UNIT_PX;

	return box->style != NULL &&
			css_computed_min_height(box->style, &mh, &mhu) ==
				CSS_MIN_HEIGHT_SET &&
			nscss_len_is_relative_to_box(mhu) == false &&
			mh > INTTOFIX(0);
}

/** Set by layout_next_margin_block() when it stops at a box with clearance;
 * that box's own top margin was left out of the run. */
static struct box *lh__clear_stop;
/** ...and whether the float it clears was placed inside that same run. */
static bool lh__clear_in_run;

/**
 * Absolute/fixed boxes take no part in margin collapsing. Their margin[] is
 * also stale here (filled by the last abs layout), so amazon's cards got
 * the header's 22px margin-bottom only on some reflows and jumped.
 */
static inline bool lh__margin_out_of_flow(const struct box *box)
{
	return box->style != NULL && lh__box_is_absolute(box);
}

static struct box*
layout_next_margin_block(const css_unit_ctx *unit_len_ctx,
			 struct box *box,
			 struct box *block,
			 int viewport_height,
			 int *max_pos_margin,
			 int *max_neg_margin)
{
	/* The box the walk stepped INTO for its first child's sake, so the
	 * ascent below knows it may not step back out of it. */
	struct box *entered = NULL;
	struct box *start = box;
	/* A float has been passed (or the context already holds some): a
	 * later `clear` box then gets clearance, and a box with clearance
	 * does not let its top margin join the run (CSS 2.1 8.3.1, 9.5.2).
	 * WPT adjoining-float-before-clearance: a 400px margin-top behind
	 * `clear: left` collapsed through the empty float wrapper into the
	 * parent and moved the whole parent 400px down. */
	bool seen_float;
	bool float_in_run = false;

	assert(block != NULL);

	seen_float = (block->float_children != NULL);
	lh__clear_stop = NULL;
	lh__clear_in_run = false;

	while (box != NULL) {
		bool descends;	/* has a block child to collapse into */
		bool sealed;	/* not self-collapsing: height, bottom edge */
		bool stops_here;

		if (box != start && seen_float && box->style != NULL &&
				box->type != BOX_INLINE_CONTAINER &&
				css_computed_clear(box->style) != CSS_CLEAR_NONE) {
			lh__clear_stop = box;
			lh__clear_in_run = float_in_run;
			return box;
		}

		if (box->type == BOX_INLINE_CONTAINER) {
			const struct box *c;

			for (c = box->children; c != NULL; c = c->next) {
				if (c->type == BOX_FLOAT_LEFT ||
						c->type == BOX_FLOAT_RIGHT) {
					seen_float = true;
					float_in_run = true;
					break;
				}
			}
		}

		if (box->type == BOX_INLINE_CONTAINER || (box->style &&
				(css_computed_position(box->style) !=
					CSS_POSITION_ABSOLUTE &&
				 css_computed_position(box->style) !=
					CSS_POSITION_FIXED))) {
			/* Not positioned */

			/* Get margins */
			if (box->style) {
				layout_find_dimensions(unit_len_ctx,
						box->parent->width,
						viewport_height, box,
						box->style,
						NULL, NULL, NULL, NULL,
						NULL, NULL, box->margin,
						box->padding, box->border);

				/* Apply top margin */
				if (*max_pos_margin < box->margin[TOP])
					*max_pos_margin = box->margin[TOP];
				else if (*max_neg_margin < -box->margin[TOP])
					*max_neg_margin = -box->margin[TOP];
			}

			/* Check whether box is the box current margin collapses
			 * to.  A flex container establishes an independent
			 * formatting context, so margins never collapse
			 * through it -- without this the walk fell through an
			 * empty-flagged BOX_FLEX to its next sibling and
			 * lifted that sibling's margin-top above the flex box
			 * (welcome.html: p.intro's 15px opened a gap between
			 * .header and the .newlinks flex row, and p.intro
			 * itself sat flush). */
			/* A height of its own, a bottom border or bottom
			 * padding all stop a margin travelling THROUGH a box,
			 * but CSS 2.1 8.3.1 does not let any of them stop the
			 * box's own top margin from collapsing with its first
			 * in-flow child's: only a top border, top padding or
			 * a formatting context of its own does that. So where
			 * there IS a block child to walk on into, those three
			 * do not end the run -- they only mean the run may
			 * not come back OUT of the box again, which the
			 * ascent below enforces.
			 *
			 * cnn.com/search: `.search__controls{height:140px;
			 * border-bottom:1px solid #bebebe}` holds the search
			 * field, whose `margin: 4rem auto 0` belongs ABOVE
			 * the whole white panel. Stopping here left the 4rem
			 * inside the panel instead, pushing its content out
			 * of the bottom, so the grey rule the panel draws --
			 * the one the tab row sits on -- came out ABOVE
			 * `Everything Stories Videos Photos` rather than
			 * under it. */
			descends = (box->type == BOX_BLOCK &&
					box->object == NULL &&
					box->children != NULL &&
					box->children->type !=
						BOX_INLINE_CONTAINER &&
					box->style != NULL &&
					box_used_overflow_y(box) ==
						CSS_OVERFLOW_VISIBLE &&
					lh__box_establishes_bfc(box) == false);

			/* Not self-collapsing: a margin that gets in stays
			 * in. MAKE_HEIGHT is also set for a box whose first
			 * child is an inline container with height, and for a
			 * table -- neither has a block child to collapse
			 * with, and `descends` is false for both. A
			 * `content:''` rule drawn as `border-bottom` on an
			 * EMPTY block is the other shape here: the walk used
			 * to pass straight through it, swallowing the box's
			 * own bottom margin into the run, so the rule ended
			 * up drawn ON the heading below instead of a margin
			 * above it (nytimes' section headings, "Opinion"
			 * among them). It has no children, so it still
			 * stops. */
			sealed = (box->flags & MAKE_HEIGHT ||
					box->border[BOTTOM].width ||
					box->padding[BOTTOM] ||
					lh__box_min_height_positive(box)) != 0;
			stops_here = sealed && !descends;

			if (sealed && descends)
				entered = box;

			if (stops_here ||
					box->type == BOX_FLEX ||
					box->type == BOX_GRID ||
					box->border[TOP].width ||
					box->padding[TOP] ||
					(box->style &&
					(box_used_overflow_y(box) !=
					CSS_OVERFLOW_VISIBLE ||
					lh__box_establishes_bfc(box))) ||
					(box->type == BOX_INLINE_CONTAINER &&
					!box_is_first_child(box))) {
				/* Collapse to this box; return it */
				return box;
			}
		}


		/* Find next box.
		 *
		 * Never descend into an out-of-flow subtree. Its boxes are in
		 * a separate formatting context, their margins cannot collapse
		 * with the in-flow siblings out here, and -- worse --
		 * layout_block_context() skips such a subtree wholesale, so a
		 * box returned from inside one is never reached by its loop.
		 * `margin_collapse` then never matches, `in_margin` is never
		 * set again, and every remaining margin in the block is
		 * silently dropped.
		 *
		 * webkit.org: `<header>` is position:fixed, so the walk fell
		 * into its `div.page-width` and stuck there; `.hero`'s
		 * `margin-bottom: -30rem` was accumulated and then never
		 * applied, leaving ~270px of blank page below the hero.
		 *
		 * A block establishing its own formatting context is the same
		 * door: layout_block_context() lays such a box out with a
		 * nested call and jumps straight to its next sibling, so
		 * nothing inside it is ever visited out here either. Testing
		 * overflow_y alone missed the ones that establish a context
		 * some other way -- `overflow-x: clip` with `overflow-y:
		 * visible`, or `display: flow-root`. nike.com's four
		 * `.ncss-container` sections are exactly that, and from the
		 * first of them onwards every block margin on the page was
		 * dropped: the page's 16/48/84px section gaps, the footer's
		 * 60px rule margin and its 72px spacer above the copyright
		 * row all collapsed to nothing. */
		if (box->type == BOX_BLOCK && !box->object && box->children &&
				box->style &&
				css_computed_position(box->style) !=
					CSS_POSITION_ABSOLUTE &&
				css_computed_position(box->style) !=
					CSS_POSITION_FIXED &&
				lh__box_establishes_bfc(box) == false &&
				box_used_overflow_y(box) ==
				CSS_OVERFLOW_VISIBLE) {
			/* Down into children. */
			box = box->children;
		} else {
			if (!box->next) {
				/* No more siblings:
				 * Go up to first ancestor with a sibling. */
				do {
					/* Apply bottom margin */
					if (lh__margin_out_of_flow(box))
						;
					else if (*max_pos_margin <
							box->margin[BOTTOM])
						*max_pos_margin =
							box->margin[BOTTOM];
					else if (*max_neg_margin <
							-box->margin[BOTTOM])
						*max_neg_margin =
							-box->margin[BOTTOM];

					box = box->parent;

					/* A box the walk stepped INTO for
					 * its first child's sake is not one
					 * the margin may leave again: it has
					 * a height of its own, so it is not
					 * self-collapsing and the run ends at
					 * its top edge. */
					if (box == entered)
						return box;

					/* Nor may the run climb out through a
					 * bottom border or bottom padding (CSS
					 * 2.1 8.3.1): the margins gathered so
					 * far end INSIDE this box, and
					 * layout_block_context() spends them
					 * there when its climb reaches it. Going
					 * on collected the NEXT sibling's top
					 * margin into the same run, and that
					 * got spent inside too. acid3's
					 * `.buckets` (padding-bottom: 150px)
					 * took #result's -219px and came out
					 * 162 - 219 -> 0 tall; the paragraph
					 * below slid up over the buckets. */
					if (box != block &&
							(box->border[BOTTOM].width ||
							 box->padding[BOTTOM]))
						return box;
				} while (box != block && !box->next);

				if (box == block) {
					/* Margins don't collapse with stuff
					 * outside the block formatting context
					 */
					return block;
				}
			}

			/* Apply bottom margin */
			if (lh__margin_out_of_flow(box))
				;
			else if (*max_pos_margin < box->margin[BOTTOM])
				*max_pos_margin = box->margin[BOTTOM];
			else if (*max_neg_margin < -box->margin[BOTTOM])
				*max_neg_margin = -box->margin[BOTTOM];

			/* To next sibling. */
			box = box->next;

			/* Get margins */
			if (box->style) {
				layout_find_dimensions(unit_len_ctx,
						box->parent->width,
						viewport_height, box,
						box->style,
						NULL, NULL, NULL, NULL,
						NULL, NULL, box->margin,
						box->padding, box->border);
			}
		}
	}

	return NULL;
}


/**
 * Find y coordinate which clears all floats on left and/or right.
 *
 * \param  fl	  first float in float list
 * \param  clear  type of clear
 * \return  y coordinate relative to ancestor box for floats
 */
static int layout_clear(struct box *fl, enum css_clear_e clear)
{
	int y = 0;
	for (; fl; fl = fl->next_float) {
		if ((clear == CSS_CLEAR_LEFT || clear == CSS_CLEAR_BOTH) &&
				fl->type == BOX_FLOAT_LEFT)
			if (y < fl->y + fl->height)
				y = fl->y + fl->height;
		if ((clear == CSS_CLEAR_RIGHT || clear == CSS_CLEAR_BOTH) &&
				fl->type == BOX_FLOAT_RIGHT)
			if (y < fl->y + fl->height)
				y = fl->y + fl->height;
	}
	return y;
}


/**
 * Find left and right edges in a vertical range.
 *
 * \param  fl	  first float in float list
 * \param  y0	  start of y range to search
 * \param  y1	  end of y range to search
 * \param  x0	  start left edge, updated to available left edge
 * \param  x1	  start right edge, updated to available right edge
 * \param  left	  returns float on left if present
 * \param  right  returns float on right if present
 */
static void
find_sides(struct box *fl,
	   int y0, int y1,
	   int *x0, int *x1,
	   struct box **left,
	   struct box **right)
{
	int fy0, fy1, fx0, fx1;

	NSLOG(layout, DEBUG, "y0 %i, y1 %i, x0 %i, x1 %i", y0, y1, *x0, *x1);

	*left = *right = 0;
	for (; fl; fl = fl->next_float) {
		fy1 = fl->y + fl->height;
		if (fy1 < y0) {
			/* Floats are sorted in order of decreasing bottom pos.
			 * Past here, all floats will be too high to concern us.
			 */
			return;
		}
		fy0 = fl->y;
		if (y0 < fy1 && fy0 <= y1) {
			if (fl->type == BOX_FLOAT_LEFT) {
				fx1 = fl->x + fl->width;
				if (*x0 < fx1) {
					*x0 = fx1;
					*left = fl;
				}
			} else {
				fx0 = fl->x;
				if (fx0 < *x1) {
					*x1 = fx0;
					*right = fl;
				}
			}
		}
	}

	NSLOG(layout, DEBUG,  "x0 %i, x1 %i, left %p, right %p", *x0, *x1,
	      *left, *right);
}




/**
 * Find a vertical position at which a box that may not overlap floats fits.
 *
 * CSS 2.1 9.5: the border box of a box that establishes a new block formatting
 * context (and of a table) must not overlap a float. Where the space left
 * beside the floats is too narrow for it, the box moves down until there is
 * room, rather than being squeezed or indented past its container.
 *
 * Only narrowing the box (the lm/rm indent alone) is what NetSurf used to do,
 * and beside a full-width float that means an indent as wide as the container:
 * investing.com floats its "World Indices" heading `float-left w-full`, so the
 * tables under it were laid out 953px to the right, entirely outside the page.
 *
 * \param  floats  first float in the containing block's float list
 * \param  needed  width the box requires, including its margins/borders/padding
 * \param  cx	   x of the containing block's content edge
 * \param  avail   width of the containing block's content box
 * \param  top	   in: candidate top; out: top with room for the box
 * \param  lm	   updated with min left margin required to avoid floats
 * \param  rm	   updated with min right margin required to avoid floats
 */
static void
layout_avoid_floats(struct box *floats,
		    int needed,
		    int cx,
		    int avail,
		    int *top,
		    int *lm,
		    int *rm)
{
	while (true) {
		struct box *left, *right;
		int x0 = cx, x1 = cx + avail;
		int next;

		find_sides(floats, *top, *top, &x0, &x1, &left, &right);
		*lm = x0 - cx;
		*rm = cx + avail - x1;

		if ((left == NULL && right == NULL) ||
				needed <= avail - *lm - *rm) {
			return;
		}

		/* Too narrow here: try again below whichever of the two
		 * constraining floats ends first, which is the next position
		 * where the available width can change. */
		next = INT_MAX;
		if (left != NULL) {
			next = left->y + left->height;
		}
		if (right != NULL && right->y + right->height < next) {
			next = right->y + right->height;
		}
		if (next <= *top || next == INT_MAX) {
			return;
		}
		*top = next;
	}
}


/**
 * Solve the width constraint as given in CSS 2.1 section 10.3.3.
 *
 * \param  box              Box to solve constraint for
 * \param  available_width  Max width available in pixels
 * \param  width	    Current box width
 * \param  lm		    Min left margin required to avoid floats in px.
 *				zero if not applicable
 * \param  rm		    Min right margin required to avoid floats in px.
 *				zero if not applicable
 * \param  max_width	    Box max-width ( -ve means no max-width to apply)
 * \param  min_width	    Box min-width ( <=0 means no min-width to apply)
 * \return		    New box width
 *
 * \post \a box's left/right margins will be updated.
 */
static int
layout_solve_width(struct box *box,
		   int available_width,
		   int width,
		   int lm,
		   int rm,
		   int max_width,
		   int min_width)
{
	bool auto_width = false;

	/* Increase specified left/right margins */
	if (box->margin[LEFT] != AUTO && box->margin[LEFT] < lm &&
			box->margin[LEFT] >= 0)
		box->margin[LEFT] = lm;
	if (box->margin[RIGHT] != AUTO && box->margin[RIGHT] < rm &&
			box->margin[RIGHT] >= 0)
		box->margin[RIGHT] = rm;

	/* Find width */
	if (width == AUTO) {
		int margin_left = box->margin[LEFT];
		int margin_right = box->margin[RIGHT];

		if (margin_left == AUTO) {
			margin_left = lm;
		}
		if (margin_right == AUTO) {
			margin_right = rm;
		}

		width = available_width -
				(margin_left + box->border[LEFT].width +
				box->padding[LEFT] + box->padding[RIGHT] +
				box->border[RIGHT].width + margin_right);
		width = width < 0 ? 0 : width;
		auto_width = true;
	}

	if (max_width >= 0 && width > max_width) {
		/* max-width is admissable and width exceeds max-width */
		width = max_width;
		auto_width = false;
	}

	if (min_width > 0 && width < min_width) {
		/* min-width is admissable and width is less than max-width */
		width = min_width;
		auto_width = false;
	}

	/* Width was auto, and unconstrained by min/max width, so we're done */
	if (auto_width) {
		/* any other 'auto' become 0 or the minimum required values */
		if (box->margin[LEFT] == AUTO) {
			box->margin[LEFT] = lm;
		}
		if (box->margin[RIGHT] == AUTO) {
			box->margin[RIGHT] = rm;
		}
		return width;
	}

	/* Width was not auto, or was constrained by min/max width
	 * Need to compute left/right margins */

	/* HTML alignment (only applies to over-constrained boxes) */
	if (box->margin[LEFT] != AUTO && box->margin[RIGHT] != AUTO &&
			box->parent != NULL && box->parent->style != NULL) {
		switch (css_computed_text_align(box->parent->style)) {
		case CSS_TEXT_ALIGN_LIBCSS_RIGHT:
			box->margin[LEFT] = AUTO;
			box->margin[RIGHT] = 0;
			break;
		case CSS_TEXT_ALIGN_LIBCSS_CENTER:
			box->margin[LEFT] = box->margin[RIGHT] = AUTO;
			break;
		case CSS_TEXT_ALIGN_LIBCSS_LEFT:
			box->margin[LEFT] = 0;
			box->margin[RIGHT] = AUTO;
			break;
		default:
			/* Leave it alone; no HTML alignment */
			break;
		}
	}

	if (box->margin[LEFT] == AUTO && box->margin[RIGHT] == AUTO) {
		/* make the margins equal, centering the element */
		box->margin[LEFT] = box->margin[RIGHT] =
				(available_width - lm - rm -
				(box->border[LEFT].width + box->padding[LEFT] +
				width + box->padding[RIGHT] +
				box->border[RIGHT].width)) / 2;

		if (box->margin[LEFT] < 0) {
			box->margin[RIGHT] += box->margin[LEFT];
			box->margin[LEFT] = 0;
		}

		box->margin[LEFT] += lm;

	} else if (box->margin[LEFT] == AUTO) {
		box->margin[LEFT] = available_width - lm -
				(box->border[LEFT].width + box->padding[LEFT] +
				width + box->padding[RIGHT] +
				box->border[RIGHT].width + box->margin[RIGHT]);
		box->margin[LEFT] = box->margin[LEFT] < lm
				? lm : box->margin[LEFT];
	} else {
		/* margin-right auto or "over-constrained" */
		box->margin[RIGHT] = available_width - rm -
				(box->margin[LEFT] + box->border[LEFT].width +
				 box->padding[LEFT] + width +
				 box->padding[RIGHT] +
				 box->border[RIGHT].width);
	}

	return width;
}


/**
 * Compute dimensions of box, margins, paddings, and borders for a block-level
 * element.
 *
 * \param  unit_len_ctx          Length conversion context
 * \param  available_width  Max width available in pixels
 * \param  viewport_height  Height of viewport in pixels or -ve if unknown
 * \param  lm		    min left margin required to avoid floats in px.
 *				zero if not applicable
 * \param  rm		    min right margin required to avoid floats in px.
 *				zero if not applicable
 * \param  box		    box to find dimensions of. updated with new width,
 *			    height, margins, borders and paddings
 *
 * See CSS 2.1 10.3.3, 10.3.4, 10.6.2, and 10.6.3.
 */
static void
layout_block_find_dimensions(const css_unit_ctx *unit_len_ctx,
			     int available_width,
			     int viewport_height,
			     int lm,
			     int rm,
			     struct box *box)
{
	int width, max_width, min_width;
	int height, max_height, min_height;
	int *margin = box->margin;
	int *padding = box->padding;
	struct box_border *border = box->border;
	const css_computed_style *style = box->style;

	layout_find_dimensions(unit_len_ctx, available_width, viewport_height, box,
			style, &width, &height, &max_width, &min_width,
			&max_height, &min_height, margin, padding, border);

	/* padding[] has just come back from CSS, so any scrollbar reservation
	 * taken on a previous pass is gone with it: the flag that says one is
	 * held has to go too, or the second pass believes it already has the
	 * room it no longer has. (The flex path clears it in
	 * layout_flex__collect_items() for the same reason.) */
	box->flags &= ~VSCROLL_RESERVED;

	if (box->object && !(box->flags & REPLACE_DIM) &&
			content_get_type(box->object) != CONTENT_HTML) {
		/* block-level replaced element, see 10.3.4 and 10.6.2 */
		layout_get_object_dimensions(box, &width, &height,
				min_width, max_width, min_height, max_height,
				available_width);
	} else if (box->flags & REPLACE_DIM) {
		if (layout_box_is_canvas(box)) {
			layout_canvas_dimensions(box, &width, &height,
					min_width, max_width,
					min_height, max_height);
		} else {
			/* dims known up-front, but min/max still apply */
			layout_clamp_given_dimensions(&width, &height,
					min_width, max_width,
					min_height, max_height);
		}
	}

	/* A form control with `width: auto` shrinks to fit its contents even
	 * when it is block-level: HTML's rendering rules give button, select
	 * and friends an automatic *fit-content* inline size, so
	 * `<button style="display:block">Hi</button>` is 29px wide next to a
	 * 200px `<div style="display:block">Hi</div>`.  Without this such a
	 * button just takes the containing block's width.
	 *
	 * ebay.com's "Shop by category" is the visible casualty: the wrapper
	 * `.gh-categories` really is 2px wide (`width:1%`, and Chrome agrees),
	 * and the whole label is meant to overflow out of it to the right from
	 * the `display:flex` <button> inside, which fit-content sizes to 68px.
	 * Stretched to its parent's 2px instead, the button's own flex layout
	 * right-aligned (`justify-content:flex-end`) the label back out to the
	 * LEFT -- underneath the eBay logo, where it read as "covered by
	 * something". */
	/* The OTHER direction of `aspect-ratio`: a definite height and an auto
	 * width. The width then comes from the ratio -- but only where the box
	 * is not stretched to its container anyway, i.e. a shrink-to-fit
	 * context (CSS Sizing 4 4.1: an aspect ratio only fills in a size the
	 * box would otherwise take from its content). A block in normal flow
	 * still fills its containing block.
	 *
	 * The icon idiom needs this and nothing else: a `<span>` with a
	 * background colour, a mask-image and `height: 30px; aspect-ratio: 1`,
	 * which is how nytimes' video carousel draws the play triangle. With no
	 * width the span measured 0, so the round `border-radius: 50%` button
	 * around it (padding 16px) came out 32x62 -- a dark rectangle with no
	 * triangle in it, instead of a 62px circle. */
	if (width == AUTO && height != AUTO && height > 0 &&
			lh__box_is_object(box) == false &&
			(box->type == BOX_INLINE_BLOCK ||
			 box->type == BOX_FLOAT_LEFT ||
			 box->type == BOX_FLOAT_RIGHT ||
			 (box->parent != NULL &&
			  (box->parent->type == BOX_FLEX ||
			   box->parent->type == BOX_INLINE_FLEX)))) {
		int ar_num = 0, ar_den = 0;

		if (layout_get_declared_ratio(box, &ar_num, &ar_den)) {
			width = (int) (((int64_t) height * ar_num) / ar_den);
		}
	}

	/* A fieldset's rendered legend is block-level but shrink-to-fit: it
	 * has to be, because the fieldset's block-start border is drawn with
	 * a gap exactly the width of its margin box (html_redraw_legend()).
	 * Filling the line like any other block would open that gap across
	 * the whole top of the frame. */
	if (width == AUTO && ((box->flags & IS_LEGEND) != 0 ||
			(box->gadget != NULL &&
			 (box->gadget->type == GADGET_SUBMIT ||
			  box->gadget->type == GADGET_RESET ||
			  box->gadget->type == GADGET_BUTTON ||
			  box->gadget->type == GADGET_SELECT)))) {
		int fixed = 0;
		float frac = 0;

		/* CSS 2.1 10.3.5's shrink-to-fit, the same computation
		 * layout_float_find_dimensions() uses. box->min_width and
		 * box->max_width include the margins, borders and padding, so
		 * take those back off. */
		width = min(max(box->min_width, available_width),
				box->max_width);

		calculate_mbp_width(unit_len_ctx, box->style, LEFT,
				true, true, true, &fixed, &frac);
		calculate_mbp_width(unit_len_ctx, box->style, RIGHT,
				true, true, true, &fixed, &frac);
		/* Signed: the same sum is already folded into max_width, so
		 * clamping here would charge a negative margin twice. */
		width -= fixed;
		if (width < 0)
			width = 0;
	}

	box->width = layout_solve_width(box, available_width, width, lm, rm,
			max_width, min_width);
	box->height = height;

	/* A declared height is clamped here rather than waiting for
	 * layout_apply_minmax_height(), which only runs once the children have
	 * been laid out.  The used height is what a `height: <pct>` descendant
	 * resolves against (CSS 2.1 10.5), so handing the children the
	 * unclamped value scales them off the box entirely: bing.com's search
	 * box is a chain of `height: 100%; max-height: 52px` wrappers over the
	 * 637px viewport, and its icons were laid out 637px tall. */
	if (box->height != AUTO) {
		if (max_height >= 0 && box->height > max_height)
			box->height = max_height;
		if (min_height > 0 && box->height < min_height)
			box->height = min_height;
	}

	/* A declared `aspect-ratio` sizes the box from its other axis. For a
	 * replaced box layout_get_object_dimensions() has already done that;
	 * for everything else this is the only place it happens, and without
	 * it the property is simply ignored on a plain div.
	 *
	 * ebay.com's item cards are the case in point: the picture sits in
	 * `<div class="image-treatment" style="--aspect-ratio: 1">` under
	 * `.su-image [style*=--aspect-ratio]{aspect-ratio:var(--aspect-ratio)}`,
	 * which makes every media box a square with the photo centred in it.
	 * Ignored, each box collapsed to its photo's own proportions, so the
	 * cards in a row had media of five different heights. */

	if (box->height == AUTO && box->width != AUTO &&
			lh__box_is_object(box) == false) {
		int ar_num = 0, ar_den = 0;

		if (layout_get_declared_ratio(box, &ar_num, &ar_den)) {
			box->height = (int) (((int64_t) box->width * ar_den) /
					ar_num);
			if (min_height > 0 && box->height < min_height)
				box->height = min_height;
			if (max_height >= 0 && box->height > max_height)
				box->height = max_height;
		}
	}

	if (margin[TOP] == AUTO)
		margin[TOP] = 0;
	if (margin[BOTTOM] == AUTO)
		margin[BOTTOM] = 0;
}


/**
 * Centre a select's label vertically in its box.
 *
 * A <select> renders as a button showing the selected option, and the option
 * text sits in the MIDDLE of the control however tall the control is -- that
 * is the whole reason a browser's default `<select>` looks right at any
 * height.  Here the label is just an inline container laid out from the top
 * of the content box, so ebay.com's "All Categories" (a 37px-tall
 * `.gh-search-categories` holding a 15px line) sat hard against the top edge
 * of the search bar with 22px of blank below it.
 *
 * Only ever shifts down: a label taller than the control keeps overflowing
 * from the top, which is what every engine does.
 *
 * Measured from the content's own top edge rather than from zero, so running
 * twice over the same box is a no-op: a select that is a FLEX ITEM is centred
 * once here and again after the line's cross-axis stretch has given it its
 * final height, and the second pass must not halve the first one's shift.
 *
 * \param box  box to adjust; ignored unless it is a select gadget
 */
void layout_select_centre_content(struct box *box)
{
	struct box *c;
	int top = INT_MAX;
	int bottom = INT_MIN;
	int shift;

	if (box->gadget == NULL || box->gadget->type != GADGET_SELECT ||
			box->height == AUTO || box->children == NULL) {
		return;
	}

	/* A list box is a column of options, not a one-line label: its first
	 * row starts at the top of the box and the rest scroll past it. */
	if (form_control_is_listbox(box->gadget)) {
		return;
	}

	for (c = box->children; c != NULL; c = c->next) {
		if (c->y < top) {
			top = c->y;
		}
		if (c->y + c->height > bottom) {
			bottom = c->y + c->height;
		}
	}

	shift = (box->height - (bottom - top)) / 2 - top;
	if (shift <= 0) {
		return;
	}

	for (c = box->children; c != NULL; c = c->next) {
		c->y += shift;
	}
}


/**
 * Rightmost edge of a box's laid-out content, in the box's own coordinate
 * space (the same space box_hscrollbar_present() measures descendant_x1 in).
 *
 * This exists because descendant_x1 is only filled in by
 * layout_calculate_descendant_bboxes(), which runs *after* the whole
 * layout_block_context() pass -- so during layout box_hscrollbar_present() is
 * still comparing against a zeroed descendant_x1 and always says "no
 * scrollbar".  For overflow-x:auto that meant no room was ever reserved, yet
 * at redraw time (where descendant_x1 *is* valid) the bar does appear and is
 * painted over the bottom SCROLLBAR_WIDTH pixels of the content -- e.g. the
 * bbc.com "Best audio of the week" carousel, whose scrollbar covered the card
 * captions.  Walking the children here gives layout the same answer early.
 *
 * Only boxes that don't clip are descended into: a child that scrolls or hides
 * its own overflow never shows content past its border edge.  Depth is bounded
 * so a deep tree can't make this quadratic.
 *
 * \param  box	  Box whose content extent is wanted.
 * \param  depth  Remaining recursion budget.
 * \return rightmost content edge relative to box's left padding edge.
 */
static int layout_content_right_edge_cb(struct box *box, int depth,
		bool cb_inside)
{
	struct box *child;
	int max = 0;

	for (child = box->children; child != NULL; child = child->next) {
		enum css_position_e pos = CSS_POSITION_STATIC;
		bool child_cb_inside = cb_inside;
		int right;

		if (child->style != NULL)
			pos = css_computed_position(child->style);

		/* Anchored to the viewport, or to a containing block this box
		 * does not contain: not this box's overflow to scroll.
		 * nbcnews' masthead nav is `overflow-y: hidden` (so its
		 * overflow-x computes to `auto`) and each of its items holds a
		 * collapsed `position: absolute` dropdown 251px wide, anchored
		 * to a positioned ancestor OUTSIDE the list. Counted, they made
		 * a list whose own items fit in 569px measure 646px, and the
		 * nav grew a horizontal scrollbar Chrome does not draw. */
		if (pos == CSS_POSITION_FIXED ||
				(pos == CSS_POSITION_ABSOLUTE && !cb_inside))
			continue;

		if (pos != CSS_POSITION_STATIC)
			child_cb_inside = true;

		/* A box that has not been laid out yet has no extent to
		 * contribute, and its placeholder width is not a number:
		 * UNKNOWN_WIDTH is INT_MAX and AUTO is INT_MIN, so adding
		 * either to an offset overflows and the caller reads a
		 * nonsense edge.
		 *
		 * This is reachable in the ordinary course of a layout, not
		 * just on odd pages: absolutely positioned children are placed
		 * by layout_absolute() AFTER their containing block, so while
		 * the block itself is being laid out they are still unmeasured
		 * -- and a positioned scroller counts its absolute descendants
		 * (cb_inside above). The vetka game grid is a `position:
		 * relative; overflow: scroll` table holding two absolutely
		 * positioned <tbody> overlays: every re-box measured the edge
		 * as INT_MAX, reserved 16px for a horizontal scrollbar it did
		 * not need, and the next reformat -- which found the overlays
		 * already measured -- took it away again. The table's flex
		 * parent is centred, so those 16px moved the whole field 8px
		 * down and back on every click. */
		if (child->width == UNKNOWN_WIDTH || child->width == AUTO) {
			continue;
		}

		right = child->x + child->padding[LEFT] + child->width +
				child->padding[RIGHT] +
				child->border[RIGHT].width;

		if (right > max)
			max = right;

		/* Anonymous boxes carry no style; their overflow is visible. */
		if (depth > 0 && (child->style == NULL ||
				box_used_overflow_x(child) ==
						CSS_OVERFLOW_VISIBLE)) {
			int deep = child->x +
				layout_content_right_edge_cb(child, depth - 1,
					child_cb_inside);

			if (deep > max)
				max = deep;
		}
	}

	return max;
}

/* Exported function documented in html/layout_internal.h */
int layout_content_right_edge(struct box *box, int depth)
{
	bool positioned = box->style != NULL &&
			css_computed_position(box->style) != CSS_POSITION_STATIC;

	/* A scroller that is itself positioned IS the containing block for an
	 * absolutely positioned descendant, so those do belong to it. */
	return layout_content_right_edge_cb(box, depth, positioned);
}


/**
 * The same walk down the other axis: lowest edge of a box's laid-out
 * content, in the box's own coordinate space.
 *
 * Read layout_content_right_edge_cb() for why each test is there -- this is
 * its mirror, and the reasons carry over unchanged.
 *
 * \param  box	  Box whose content extent is wanted.
 * \param  depth  Remaining recursion budget.
 * \return lowest content edge relative to box's top padding edge.
 */
static int layout_content_bottom_edge_cb(struct box *box, int depth,
		bool cb_inside)
{
	struct box *child;
	int max = 0;

	for (child = box->children; child != NULL; child = child->next) {
		enum css_position_e pos = CSS_POSITION_STATIC;
		bool child_cb_inside = cb_inside;
		int bottom;

		if (child->style != NULL)
			pos = css_computed_position(child->style);

		if (pos == CSS_POSITION_FIXED ||
				(pos == CSS_POSITION_ABSOLUTE && !cb_inside))
			continue;

		if (pos != CSS_POSITION_STATIC)
			child_cb_inside = true;

		/* Not laid out yet: AUTO is INT_MIN, so adding it to an
		 * offset underflows and the caller reads a nonsense edge. */
		if (child->height == AUTO)
			continue;

		bottom = child->y + child->padding[TOP] + child->height +
				child->padding[BOTTOM] +
				child->border[BOTTOM].width;

		if (bottom > max)
			max = bottom;

		/* Anonymous boxes carry no style; their overflow is visible. */
		if (depth > 0 && (child->style == NULL ||
				box_used_overflow_y(child) ==
						CSS_OVERFLOW_VISIBLE)) {
			int deep = child->y +
				layout_content_bottom_edge_cb(child, depth - 1,
					child_cb_inside);

			if (deep > max)
				max = deep;
		}
	}

	return max;
}


/* Exported function documented in html/layout_internal.h */
int layout_content_bottom_edge(struct box *box, int depth)
{
	bool positioned = box->style != NULL &&
			css_computed_position(box->style) != CSS_POSITION_STATIC;

	return layout_content_bottom_edge_cb(box, depth, positioned);
}


/* Exported function documented in html/layout_internal.h */
void layout_block_add_scrollbar(struct box *box, int which)
{
	enum css_overflow_e overflow_x, overflow_y;

	assert((box->type == BOX_BLOCK || box->type == BOX_FLEX ||
			box->type == BOX_GRID ||
			box->type == BOX_INLINE_FLEX ||
			box->type == BOX_INLINE_GRID) &&
			(which == RIGHT || which == BOTTOM));

	if (box->style == NULL)
		return;

	/* `scrollbar-width: none`: the box scrolls, the bar does not exist.
	 * Reserving its strip anyway leaves a permanent dead band --
	 * microsoft.com's hero carousel is `overflow: scroll` with the bar
	 * hidden through `::part(layout__base){scrollbar-width:none}`. */
	if (box_scrollbars_hidden(box))
		return;

	overflow_x = box_used_overflow_x(box);
	overflow_y = box_used_overflow_y(box);

	if (which == BOTTOM &&
			(overflow_x == CSS_OVERFLOW_SCROLL ||
			 overflow_x == CSS_OVERFLOW_AUTO ||
			(box->object &&
			 content_get_type(box->object) == CONTENT_HTML))) {
		/* Make space only if the axis really overflows -- `scroll` is
		 * treated like `auto` here, matching the same decision in
		 * html_redraw_box() (see the comment there); reserving for a
		 * bar redraw won't paint would leave a dead strip.
		 *
		 * ...except where the author wrote `overflow-x: scroll` and
		 * meant it, box_idle_scrollbar_shows(): the room a `scroll`
		 * bar takes is part of the box whether the bar can move or
		 * not, and a page that measures a scrollbar and compensates
		 * for it -- XenForo's horizontal nav does, and so does every
		 * body-scroll lock -- gets the compensation wrong by 16px
		 * either way if the two answers disagree. linux.org has both
		 * strips: the menu one overflows, the "Latest activity" one
		 * does not, and both take their 30px of padding back with the
		 * same measured number. */
		int nsk_edge = layout_content_right_edge(box, 8);
		int nsk_own = box->padding[LEFT] + box->width +
				box->padding[RIGHT] + box->border[RIGHT].width;
		bool nsk_had = box_hscrollbar_present(box);
		bool nsk_take = box->height != AUTO && (nsk_had ||
				nsk_edge > nsk_own ||
				box_idle_scrollbar_shows(box, false));

		/* TEMPORARY (vetka: the field jumps 8px on every click). The
		 * reserved strip is 16px and appears/disappears between two
		 * consecutive layouts; these are the only two inputs to that
		 * decision, so one of them is flipping. */
		{ static int budget = 80;
		  if (budget > 0) { budget--; char b[160];
			dom_string *id = NULL;
			if (box->node != NULL) {
				dom_element_get_attribute(
					(dom_element *) box->node,
					corestring_dom_id, &id);
			}
			snprintf(b, sizeof b,
				"HSCRL id=%.20s h=%d had=%d edge=%d own=%d "
				"take=%d\n",
				id != NULL ? dom_string_data(id) : "-",
				box->height, (int) nsk_had, nsk_edge, nsk_own,
				(int) nsk_take);
			if (id != NULL) dom_string_unref(id);
			nsk_log(b); } }

		if (nsk_take) {
			box->padding[BOTTOM] += SCROLLBAR_WIDTH;
		}

	} else if (which == RIGHT &&
			(overflow_y == CSS_OVERFLOW_SCROLL ||
			 overflow_y == CSS_OVERFLOW_AUTO ||
			(box->object &&
			 content_get_type(box->object) == CONTENT_HTML))) {
		/* Make space for the bar, on the same two conditions the
		 * BOTTOM branch above uses: the box has a definite size on
		 * that axis, and the axis really overflows.
		 *
		 * The test used to be `css_computed_height() == SET`, i.e.
		 * "the CSS says a height" -- which is only one of the ways a
		 * box comes to have one. A FLEX ITEM gets its height from the
		 * flex algorithm with `height: auto` still in the style, so
		 * the reservation never happened and the bar was painted over
		 * the last 16px of content. YouTube's cookie dialog is that
		 * exact shape (a column flex dialog whose scrolling body is
		 * `overflow-y: auto; height: auto`), and every line of it ran
		 * under the scrollbar: "...and enhance t|he".
		 *
		 * The used height is the honest question, and it is AUTO
		 * until something -- CSS, a percentage, or a container --
		 * answers it.
		 *
		 * ...and the overflow is measured, not read off scroll_y1.
		 * layout_calculate_descendant_bboxes() only fills that in at
		 * the END of a layout, so during this one it is the PREVIOUS
		 * layout's answer -- and it was seeded with the box's OWN
		 * border-box bottom, so any box that has since become shorter
		 * reads as overflowing itself. The flex algorithm makes that
		 * routine: an item is laid out at its content size first and
		 * only then at the resolved main size, so on a column flex
		 * every stretched scroller compared 47px of this pass against
		 * 490px of last pass and reserved a bar for nothing.
		 * notepad.taldarin.dev's note list is that shape, and each
		 * re-box took 16px off the sidebar's width, leaving the note
		 * tab ending short of the edge with a dead strip beside it.
		 *
		 * The children's positions are the honest half of that same
		 * record: stale in the same pass-old way, but they describe
		 * the CONTENT rather than the box that holds it.
		 */
		if (box->width != AUTO && box->height != AUTO &&
				(box_idle_scrollbar_shows(box, true) ||
				 (box_vscrollbar_present(box) &&
				  layout_content_bottom_edge(box, 8) >
					box->padding[TOP] + box->height +
					box->padding[BOTTOM] +
					box->border[BOTTOM].width))) {
			box->width -= SCROLLBAR_WIDTH;
			box->padding[RIGHT] += SCROLLBAR_WIDTH;
			box->flags |= VSCROLL_RESERVED;
		}
	}
}


/**
 * Reserve the vertical scrollbar of a scroller whose height comes from
 * `max-height` rather than from `height`.
 *
 * layout_block_add_scrollbar(RIGHT) above refuses a box whose height is still
 * AUTO, and it has to: it runs before the children are laid out, so an
 * ordinary auto-height block cannot yet know that it overflows -- it will
 * simply grow. A `max-height` scroller is the case where it CAN know. The cap
 * is a fixed length, so the used height is known here, and the content extent
 * is the same previous-pass measurement the height test above already leans
 * on (`layout_content_bottom_edge`, stale by one pass and honest about it).
 *
 * Reserving here rather than after the clamp is the whole point: box->width is
 * read by every child that follows, and nothing re-flows them afterwards.
 *
 * css3test.com (2026-09-08) is the shape: its "Specs tested" sidebar is
 * `aside ul { max-height: calc(100vh - 18em); overflow: auto }`, and the score
 * emoticon of each row is an `li::after` at `position:absolute; right:0`. With
 * no room taken for the bar, right:0 is the ul's full width and all 150 of
 * them were drawn underneath the scrollbar -- a column of `:D`/`:(` that
 * simply was not there.
 *
 * \param unit_len_ctx  Length conversion context
 * \param box           Block whose dimensions have just been found
 */
static void layout_block_reserve_capped_vscrollbar(
		const css_unit_ctx *unit_len_ctx, struct box *box)
{
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;
	int cap;

	if (box->style == NULL || box->width == AUTO || box->height != AUTO)
		return;

	if (box_scrollbars_hidden(box))
		return;

	if (box_used_overflow_y(box) != CSS_OVERFLOW_SCROLL &&
			box_used_overflow_y(box) != CSS_OVERFLOW_AUTO)
		return;

	if (css_computed_max_height(box->style, &value, &unit) !=
			CSS_MAX_HEIGHT_SET)
		return;

	/* A percentage cap resolves against a containing block whose own
	 * height may not be settled yet; leave those to the clamp. */
	if (nscss_len_is_relative_to_box(unit))
		return;

	cap = nscss_len2px_pct(box->style, unit_len_ctx, value, unit, 0);
	if (css_computed_box_sizing(box->style) == CSS_BOX_SIZING_BORDER_BOX) {
		cap -= box->padding[TOP] + box->padding[BOTTOM] +
				box->border[TOP].width +
				box->border[BOTTOM].width;
	}
	if (cap < 0)
		cap = 0;

	if (layout_content_bottom_edge(box, 8) <= box->padding[TOP] + cap +
			box->padding[BOTTOM] + box->border[BOTTOM].width)
		return;

	box->width -= SCROLLBAR_WIDTH;
	box->padding[RIGHT] += SCROLLBAR_WIDTH;
	box->flags |= VSCROLL_RESERVED;
}


/**
 * Moves the children of a box by a specified amount
 *
 * \param  box  top of tree of boxes
 * \param  x	the amount to move children by horizontally
 * \param  y	the amount to move children by vertically
 */
static void layout_move_children(struct box *box, int x, int y)
{
	assert(box);

	for (box = box->children; box; box = box->next) {
		box->x += x;
		box->y += y;
	}
}


/* Documented in layout_internal.h */
static bool layout_table_inner(
		struct box *table,
		int available_width,
		html_content *content);

bool layout_table(
		struct box *table,
		int available_width,
		html_content *content)
{
	uint64_t nsk_t0 = nsk_prof_begin_once(NSK_PROF_LAY_TABLE);
	bool nsk_r = layout_table_inner(table, available_width, content);
	nsk_prof_end_once(NSK_PROF_LAY_TABLE, nsk_t0);
	return nsk_r;
}

static bool layout_table_inner(
		struct box *table,
		int available_width,
		html_content *content)
{
	unsigned int columns = table->columns;  /* total columns */
	unsigned int i;
	unsigned int *row_span;
	int *excess_y;
	int table_width, min_width = 0, max_width = 0;
	int required_width = 0;
	int pct_target;
	int x, remainder = 0, count = 0;
	int table_height = 0;
	int min_height = 0;
	int *xs;  /* array of column x positions */
	int auto_width;
	int spare_width;
	int relative_sum = 0;
	bool has_pct_column = false;
	int border_spacing_h = 0, border_spacing_v = 0;
	int grid_edge_h = 0, grid_edge_v = 0;
	unsigned int spaced_columns = 0;
	int spare_height;
	int positioned_columns = 0;
	int ar_num = 0, ar_den = 0;
	struct box *containing_block = NULL;
	struct box *c;
	struct box *row;
	struct box *row_group;
	struct box **row_span_cell;
	struct column *col;
	const css_computed_style *style = table->style;
	enum css_width_e wtype;
	enum css_height_e htype;
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;

	assert(table->type == BOX_TABLE);
	assert(style);
	assert(table->children && table->children->children);
	assert(columns);

	/* allocate working buffers */
	col = malloc(columns * sizeof col[0]);
	excess_y = malloc(columns * sizeof excess_y[0]);
	row_span = malloc(columns * sizeof row_span[0]);
	row_span_cell = malloc(columns * sizeof row_span_cell[0]);
	xs = malloc((columns + 1) * sizeof xs[0]);
	if (!col || !xs || !row_span || !excess_y || !row_span_cell) {
		free(col);
		free(excess_y);
		free(row_span);
		free(row_span_cell);
		free(xs);
		return false;
	}

	memcpy(col, table->col, sizeof(col[0]) * columns);

	/* find margins, paddings, and borders for table and cells */
	layout_find_dimensions(&content->unit_len_ctx, available_width, -1, table,
			style, 0, 0, 0, 0, 0, 0, table->margin, table->padding,
			table->border);

	for (row_group = table->children; row_group;
			row_group = row_group->next) {
		for (row = row_group->children; row; row = row->next) {
			for (c = row->children; c; c = c->next) {
				enum css_overflow_e overflow_x;
				enum css_overflow_e overflow_y;

				assert(c->style);
				table_used_border_for_cell(
						&content->unit_len_ctx, c);
				layout_find_dimensions(&content->unit_len_ctx,
						available_width, -1, c,
						c->style, 0, 0, 0, 0, 0, 0,
						0, c->padding, c->border);

				overflow_x = css_computed_overflow_x(c->style);
				overflow_y = css_computed_overflow_y(c->style);

				if (overflow_x == CSS_OVERFLOW_SCROLL ||
						overflow_x ==
						CSS_OVERFLOW_AUTO) {
					c->padding[BOTTOM] += SCROLLBAR_WIDTH;
				}
				if (overflow_y == CSS_OVERFLOW_SCROLL ||
						overflow_y ==
						CSS_OVERFLOW_AUTO) {
					c->padding[RIGHT] += SCROLLBAR_WIDTH;
				}
			}
		}
	}

	/* border-spacing is used in the separated borders model */
	if (css_computed_border_collapse(style) ==
			CSS_BORDER_COLLAPSE_SEPARATE) {
		css_fixed h = 0, v = 0;
		css_unit hu = CSS_UNIT_PX, vu = CSS_UNIT_PX;

		css_computed_border_spacing(style, &h, &hu, &v, &vu);

		border_spacing_h = nscss_px_trunc(css_unit_len2device_px(
				style, &content->unit_len_ctx, h, hu));
		border_spacing_v = nscss_px_trunc(css_unit_len2device_px(
				style, &content->unit_len_ctx, v, vu));
	}

	grid_edge_h = border_spacing_h;
	grid_edge_v = border_spacing_v;
	spaced_columns = columns;

	/* find specified table width, or available width if auto-width */
	wtype = css_computed_width(style, &value, &unit);
	if (wtype == CSS_WIDTH_SET) {
		table_width = nscss_len2px_pct(style,
				&content->unit_len_ctx, value, unit,
				available_width);

		/* specified width includes border */
		table_width -= table->border[LEFT].width +
				table->border[RIGHT].width;
		table_width = table_width < 0 ? 0 : table_width;

		auto_width = table_width;
	} else {
		table_width = AUTO;
		auto_width = available_width -
				((table->margin[LEFT] == AUTO ? 0 :
						table->margin[LEFT]) +
				 table->border[LEFT].width +
				 table->padding[LEFT] +
				 table->padding[RIGHT] +
				 table->border[RIGHT].width +
				 (table->margin[RIGHT] == AUTO ? 0 :
						table->margin[RIGHT]));
	}

	/* Find any table height specified within CSS/HTML */
	htype = css_computed_height(style, &value, &unit);
	if (htype == CSS_HEIGHT_SET) {
		if (nscss_len_is_relative_to_box(unit)) {
			/* This is the minimum height for the table
			 * (see 17.5.3) */
			if (css_computed_position(table->style) ==
					CSS_POSITION_ABSOLUTE) {
				/* Table is absolutely positioned */
				assert(table->float_container);
				containing_block = table->float_container;
			} else if (table->float_container &&
					css_computed_position(table->style) !=
						CSS_POSITION_ABSOLUTE &&
					(css_computed_float(table->style) ==
						CSS_FLOAT_LEFT ||
					css_computed_float(table->style) ==
						CSS_FLOAT_RIGHT)) {
				/* Table is a float */
				assert(table->parent && table->parent->parent &&
						table->parent->parent->parent);
				containing_block =
						table->parent->parent->parent;
			} else if (table->parent && table->parent->type !=
					BOX_INLINE_CONTAINER) {
				/* Table is a block level element */
				containing_block = table->parent;
			} else if (table->parent && table->parent->type ==
					BOX_INLINE_CONTAINER) {
				/* Table is an inline block */
				assert(table->parent->parent);
				containing_block = table->parent->parent;
			}

			if (containing_block) {
				css_fixed ignored = 0;
				css_unit ignored_unit = CSS_UNIT_PX;

				/* Both outputs go to scratch variables: this
				 * only asks WHETHER the containing block has a
				 * specified height. Passing `&unit` here
				 * overwrote the table's own height unit with
				 * the containing block's, and the percentage
				 * below was then resolved as whatever that
				 * was. samsung.com's footer has
				 * `.footer-sns { display:table; float:right;
				 * height:100% }` inside a wrapper sized in vw,
				 * so `100%` became `100vw` = 997px: a 16px row
				 * of social icons turned into a 997px float
				 * that stretched the document ~950px past the
				 * footer. */
				htype = css_computed_height(
						containing_block->style,
						&ignored, &ignored_unit);
			}

			if (containing_block &&
					containing_block->height != AUTO &&
					(css_computed_position(table->style) ==
							CSS_POSITION_ABSOLUTE ||
					htype == CSS_HEIGHT_SET ||
					lh__box_declared_ratio(containing_block,
							&ar_num, &ar_den) ||
					lh__box_is_flex_item(
							containing_block) ||
					lh__box_is_grid_item(
							containing_block))) {
				/* Table is absolutely positioned or its
				 * containing block has a valid specified
				 * height (CSS 2.1 Section 10.5) -- or the
				 * containing block is a flex item whose used
				 * height is definite (stretched to the line,
				 * CSS Flexbox 9.8): mirrors the same case in
				 * layout_find_dimensions. BBC's hero panel is
				 * a display:grid (-> table) with height:100%
				 * inside a stretched flex item; without this
				 * its black background stopped at content
				 * height. */
				min_height = nscss_len2px_pct(table->style,
						&content->unit_len_ctx,
						value, unit,
						containing_block->height);
			}

		} else {
			/* This is the minimum height for the table
			 * (see 17.5.3). Nearest pixel, like every other
			 * min-height: flooring a lower bound can only
			 * violate it. */
			min_height = nscss_px_round(css_unit_len2device_px(
					style, &content->unit_len_ctx,
					value, unit));
		}
	}

	/* calculate width required by cells */
	for (i = 0; i != columns; i++) {

		NSLOG(layout, DEBUG,
		      "table %p, column %u: type %s, width %i, min %i, max %i",
		      table,
		      i,
		      ((const char *[]){
			      "UNKNOWN",
				      "FIXED",
				      "AUTO",
				      "PERCENT",
				      "RELATIVE",
				      })[col[i].type],
		      col[i].width,
		      col[i].min,
		      col[i].max);


		if (col[i].positioned) {
			positioned_columns++;
			continue;
		} else if (col[i].type == COLUMN_WIDTH_FIXED) {
			if (col[i].width < col[i].min)
				col[i].width = col[i].max = col[i].min;
			else
				col[i].min = col[i].max = col[i].width;
			required_width += col[i].width;
		} else if (col[i].type == COLUMN_WIDTH_PERCENT) {
			int width = col[i].width * auto_width / 100;
			required_width += col[i].min < width ? width :
					col[i].min;
		} else
			required_width += col[i].min;

		NSLOG(layout, DEBUG,  "required_width %i", required_width);
	}
	required_width += (spaced_columns + 1 - positioned_columns) *
			border_spacing_h;

	NSLOG(layout, DEBUG,
	      "width %i, min %i, max %i, auto %i, required %i", table_width,
	      table->min_width, table->max_width, auto_width, required_width);

	/* An auto-width table with percentage columns is as wide as those
	 * percentages demand, the way browsers size it: a column at P% with
	 * max M wants a table of M*100/P, the rest want theirs/(100-sum P),
	 * capped at the available width. Percentages then resolve against
	 * that width rather than the whole available width. Gitea's unified
	 * diff has `width:1%; min-width:50px` line-number cells, which ask
	 * for ~5000px and so fill the diff box; shrunk to content, the row
	 * backgrounds stopped short and left a white band. Done here, not in
	 * layout_minmax_table(), so it sizes the table itself without
	 * inflating a shrink-to-fit parent (Gecko's pct-expand does the
	 * same). A sum of 100% or more keeps the old path, which already
	 * fills. */
	pct_target = auto_width;
	for (i = 0; i != columns; i++) {
		if (col[i].type == COLUMN_WIDTH_PERCENT && !col[i].positioned)
			has_pct_column = true;
	}
	if (table_width == AUTO) {
		long pct_sum = 0, other = 0, want = 0;

		for (i = 0; i != columns; i++) {
			if (col[i].positioned)
				continue;
			if (col[i].type == COLUMN_WIDTH_PERCENT) {
				if (col[i].width > 0 && want <
						(long)col[i].max * 100 /
						col[i].width)
					want = (long)col[i].max * 100 /
							col[i].width;
				pct_sum += col[i].width;
			} else if (col[i].type == COLUMN_WIDTH_FIXED) {
				other += col[i].width;
			} else {
				other += col[i].max;
			}
		}
		if (pct_sum > 0 && pct_sum < 100) {
			long spacing = (spaced_columns + 1 -
					positioned_columns) * border_spacing_h;
			long w = other * 100 / (100 - pct_sum);

			if (want < w)
				want = w;
			want += spacing;
			if (want < auto_width)
				pct_target = want;
		}
	}

	if (auto_width < required_width) {
		/* table narrower than required width for columns:
		 * treat percentage widths as maximums */
		for (i = 0; i != columns; i++) {
			if (col[i].type == COLUMN_WIDTH_RELATIVE)
				continue;
			if (col[i].type == COLUMN_WIDTH_PERCENT) {
				col[i].max = auto_width * col[i].width / 100;
				if (col[i].max < col[i].min)
					col[i].max = col[i].min;
			}
			min_width += col[i].min;
			max_width += col[i].max;
		}
	} else {
		/* take percentages exactly */
		for (i = 0; i != columns; i++) {
			if (col[i].type == COLUMN_WIDTH_RELATIVE)
				continue;
			if (col[i].type == COLUMN_WIDTH_PERCENT) {
				int width = pct_target * col[i].width / 100;
				if (width < col[i].min)
					width = col[i].min;
				col[i].min = col[i].width = col[i].max = width;
				col[i].type = COLUMN_WIDTH_FIXED;
			}
			min_width += col[i].min;
			max_width += col[i].max;
		}
	}

	/* allocate relative widths */
	spare_width = auto_width;
	for (i = 0; i != columns; i++) {
		if (col[i].type == COLUMN_WIDTH_RELATIVE)
			relative_sum += col[i].width;
		else if (col[i].type == COLUMN_WIDTH_FIXED)
			spare_width -= col[i].width;
		else
			spare_width -= col[i].min;
	}
	spare_width -= (spaced_columns + 1) * border_spacing_h;
	if (relative_sum != 0) {
		if (spare_width < 0)
			spare_width = 0;
		for (i = 0; i != columns; i++) {
			if (col[i].type == COLUMN_WIDTH_RELATIVE) {
				col[i].min = ceil(col[i].max =
						(float) spare_width
						* (float) col[i].width
						/ relative_sum);
				min_width += col[i].min;
				max_width += col[i].max;
			}
		}
	}
	min_width += (spaced_columns + 1) * border_spacing_h;
	max_width += (spaced_columns + 1) * border_spacing_h;

	if (auto_width <= min_width) {
		/* not enough space: minimise column widths */
		for (i = 0; i < columns; i++) {
			col[i].width = col[i].min;
		}
		table_width = min_width;
	} else if (max_width <= auto_width) {
		/* more space than maximum width */
		/* ...and only when there IS a percentage column. pct_target
		 * starts out as the whole available width, so without the
		 * check every auto-width table filled its container: a
		 * `td { width: 200px }` holding a `width: 100%` child came out
		 * as wide as the window (WPT background-090-ref, margin-001-ref
		 * and every other reference drawn with a small table). */
		if (table_width == AUTO && has_pct_column &&
				pct_target > max_width) {
			/* Percentage columns asked for a wider table; fill
			 * up to that instead of shrinking to column maxima. */
			table_width = pct_target;
		}
		if (table_width == AUTO) {
			/* for auto-width tables, make columns max width */
			for (i = 0; i < columns; i++) {
				col[i].width = col[i].max;
			}
			table_width = max_width;
		} else {
			/* for fixed-width tables, distribute the extra space
			 * too */
			unsigned int flexible_columns = 0;
			for (i = 0; i != columns; i++)
				if (col[i].type != COLUMN_WIDTH_FIXED)
					flexible_columns++;
			if (flexible_columns == 0) {
				int extra = (table_width - max_width) / columns;
				remainder = (table_width - max_width) -
						(extra * columns);
				for (i = 0; i != columns; i++) {
					col[i].width = col[i].max + extra;
					count -= remainder;
					if (count < 0) {
						col[i].width++;
						count += columns;
					}
				}

			} else {
				int extra = (table_width - max_width) /
						flexible_columns;
				remainder = (table_width - max_width) -
						(extra * flexible_columns);
				for (i = 0; i != columns; i++)
					if (col[i].type != COLUMN_WIDTH_FIXED) {
						col[i].width = col[i].max +
								extra;
						count -= remainder;
						if (count < 0) {
							col[i].width++;
							count += flexible_columns;
						}
					}
			}
		}
	} else {
		/* space between min and max: fill it exactly */
		float scale = (float) (auto_width - min_width) /
				(float) (max_width - min_width);
		/* fprintf(stderr, "filling, scale %f\n", scale); */
		for (i = 0; i < columns; i++) {
			col[i].width = col[i].min + (int) (0.5 +
					(col[i].max - col[i].min) * scale);
		}
		table_width = auto_width;
	}

	xs[0] = x = grid_edge_h;
	for (i = 0; i != columns; i++) {
		if (!col[i].positioned)
			x += col[i].width + border_spacing_h;
		xs[i + 1] = x;
		row_span[i] = 0;
		excess_y[i] = 0;
		row_span_cell[i] = 0;
	}

	/* position cells */
	table_height = grid_edge_v;
	for (row_group = table->children; row_group;
			row_group = row_group->next) {
		int row_group_height = 0;
		for (row = row_group->children; row; row = row->next) {
			int row_height = 0;

			htype = css_computed_height(row->style, &value, &unit);
			if (htype == CSS_HEIGHT_SET && nscss_len_is_relative_to_box(unit) == false) {
				row_height = nscss_px_trunc(css_unit_len2device_px(
						row->style,
						&content->unit_len_ctx,
						value, unit));
			}
			for (c = row->children; c; c = c->next) {
				assert(c->style);
				c->width = xs[c->start_column + c->columns] -
						xs[c->start_column] -
						border_spacing_h -
						c->border[LEFT].width -
						c->padding[LEFT] -
						c->padding[RIGHT] -
						c->border[RIGHT].width;
				c->float_children = 0;
				c->cached_place_below_level = 0;

				c->height = AUTO;
				if (!layout_block_context(c, -1, content)) {
					free(col);
					free(excess_y);
					free(row_span);
					free(row_span_cell);
					free(xs);
					return false;
				}
				/* warning: c->descendant_y0 and
				 * c->descendant_y1 used as temporary storage
				 * until after vertical alignment is complete */
				c->descendant_y0 = c->height;
				c->descendant_y1 = c->padding[BOTTOM];

				htype = css_computed_height(c->style,
						&value, &unit);

				if (htype == CSS_HEIGHT_SET &&
						nscss_len_is_relative_to_box(unit) == false) {
					/* some sites use height="1" or similar
					 * to attempt to make cells as small as
					 * possible, so treat it as a minimum */
					int h = nscss_px_trunc(css_unit_len2device_px(
							c->style,
							&content->unit_len_ctx,
							value, unit));
					if (c->height < h)
						c->height = h;
				}
				/* specified row height is treated as a minimum
				 */
				if (c->height < row_height)
					c->height = row_height;
				c->x = xs[c->start_column] +
						c->border[LEFT].width;
				c->y = c->border[TOP].width;
				for (i = 0; i != c->columns; i++) {
					row_span[c->start_column + i] = c->rows;
					excess_y[c->start_column + i] =
							c->border[TOP].width +
							c->padding[TOP] +
							c->height +
							c->padding[BOTTOM] +
							c->border[BOTTOM].width;
					row_span_cell[c->start_column + i] = 0;
				}
				row_span_cell[c->start_column] = c;
				c->padding[BOTTOM] = -border_spacing_v -
						c->border[TOP].width -
						c->padding[TOP] -
						c->height -
						c->border[BOTTOM].width;
			}
			for (i = 0; i != columns; i++)
				if (row_span[i] != 0)
					row_span[i]--;
				else
					row_span_cell[i] = 0;
			if (row->next || row_group->next) {
				/* row height is greatest excess of a cell
				 * which ends in this row */
				for (i = 0; i != columns; i++)
					if (row_span[i] == 0 && row_height <
							excess_y[i])
						row_height = excess_y[i];
			} else {
				/* except in the last row */
				for (i = 0; i != columns; i++)
					if (row_height < excess_y[i])
						row_height = excess_y[i];
			}
			for (i = 0; i != columns; i++) {
				if (row_height < excess_y[i])
					excess_y[i] -= row_height;
				else
					excess_y[i] = 0;
				if (row_span_cell[i] != 0)
					row_span_cell[i]->padding[BOTTOM] +=
							row_height +
							border_spacing_v;
			}

			row->x = 0;
			row->y = row_group_height;
			row->width = table_width;
			row->height = row_height;
			row_group_height += row_height + border_spacing_v;
		}
		/* Children of a block are positioned from the parent's padding
		 * edge (see layout_solve_width); table code placed row groups
		 * at 0/0, silently dropping the table's own padding. Rarely
		 * visible on classic <table>s, but a CSS grid container is
		 * mapped to a table by this port, so e.g. BBC's hero panel
		 * (display:grid; padding:0 16px) lost its text inset. */
		row_group->x = table->padding[LEFT];
		row_group->y = table->padding[TOP] + table_height;
		row_group->width = table_width;
		row_group->height = row_group_height;
		table_height += row_group_height;
	}
	/* Table height is either the height of the contents, or specified
	 * height if greater */
	if (min_height > table_height) {
		/* Distribute the spare height over the rows, in proportion to
		 * the height each already has (CSS 2.1 17.5.3 leaves this
		 * undefined; every browser grows the rows).
		 *
		 * Without it a table with a specified height taller than its
		 * content kept content-height rows inside a full-height table
		 * box, so `vertical-align: middle` in a cell had only the
		 * content height to centre within and the row sat at the top.
		 * samsung.com/ua's footer is a row of `display:table;
		 * height:4.444vw` blocks (.footer-terms, .footer-sns) whose
		 * `table-cell; vertical-align:middle` lists stayed pinned to
		 * the top of the 44px row, while the flex .footer-language
		 * beside them centred correctly.
		 *
		 * The extra goes on each cell's bottom padding rather than its
		 * height, matching how the row-spanning code above extends a
		 * cell -- and it is exactly what the vertical-align pass below
		 * reads back as spare_height. */
		int spare = min_height - table_height;
		int rows_total = 0;
		int row_count = 0;
		int given = 0;
		int cum = 0;
		int n = 0;

		for (row_group = table->children; row_group;
				row_group = row_group->next) {
			for (row = row_group->children; row; row = row->next) {
				rows_total += row->height;
				row_count++;
			}
		}

		for (row_group = table->children; row_group;
				row_group = row_group->next) {
			int group_start = cum;

			for (row = row_group->children; row; row = row->next) {
				int extra;

				n++;
				if (n == row_count) {
					/* Last row absorbs the rounding. */
					extra = spare - given;
				} else if (rows_total > 0) {
					extra = (int) ((int64_t) spare *
							row->height /
							rows_total);
				} else {
					extra = spare / row_count;
				}
				given += extra;

				row->y += cum - group_start;
				row->height += extra;

				for (c = row->children; c; c = c->next) {
					c->padding[BOTTOM] += extra;
				}

				cum += extra;
			}

			row_group->y += group_start;
			row_group->height += cum - group_start;
		}

		table_height = min_height;
	}

	/* perform vertical alignment */
	for (row_group = table->children; row_group;
			row_group = row_group->next) {
		for (row = row_group->children; row; row = row->next) {
			for (c = row->children; c; c = c->next) {
				enum css_vertical_align_e vertical_align;

				/* unextended bottom padding is in
				 * c->descendant_y1, and unextended
				 * cell height is in c->descendant_y0 */
				spare_height = (c->padding[BOTTOM] -
						c->descendant_y1) +
						(c->height - c->descendant_y0);

				vertical_align = css_computed_vertical_align(
						c->style, &value, &unit);

				switch (vertical_align) {
				case CSS_VERTICAL_ALIGN_SUB:
				case CSS_VERTICAL_ALIGN_SUPER:
				case CSS_VERTICAL_ALIGN_TEXT_TOP:
				case CSS_VERTICAL_ALIGN_TEXT_BOTTOM:
				case CSS_VERTICAL_ALIGN_SET:
				case CSS_VERTICAL_ALIGN_BASELINE:
					/* todo: baseline alignment, for now
					 * just use ALIGN_TOP */
				case CSS_VERTICAL_ALIGN_TOP:
					break;
				case CSS_VERTICAL_ALIGN_MIDDLE:
					c->padding[TOP] += spare_height / 2;
					c->padding[BOTTOM] -= spare_height / 2;
					layout_move_children(c, 0,
							spare_height / 2);
					break;
				case CSS_VERTICAL_ALIGN_BOTTOM:
					c->padding[TOP] += spare_height;
					c->padding[BOTTOM] -= spare_height;
					layout_move_children(c, 0,
							spare_height);
					break;
				case CSS_VERTICAL_ALIGN_INHERIT:
					assert(0);
					break;
				}
			}
		}
	}

	/* Top and bottom margins of 'auto' are set to 0.  CSS2.1 10.6.3 */
	if (table->margin[TOP] == AUTO)
		table->margin[TOP] = 0;
	if (table->margin[BOTTOM] == AUTO)
		table->margin[BOTTOM] = 0;

	free(col);
	free(excess_y);
	free(row_span);
	free(row_span_cell);
	free(xs);

	table->width = table_width;
	table->height = table_height;

	return true;
}


/**
 * Manimpulate box height according to CSS min-height and max-height properties
 *
 * \param  unit_len_ctx      CSS length conversion context for document.
 * \param  box		block to modify with any min-height or max-height
 * \param  container	containing block for absolutely positioned elements, or
 *			NULL for non absolutely positioned elements.
 * \return		whether the height has been changed
 */
static bool layout_apply_minmax_height(
		const css_unit_ctx *unit_len_ctx,
		struct box *box,
		struct box *container)
{
	int h;
	struct box *containing_block = NULL;
	bool cb_positioned = false;
	bool updated = false;

	/* Find containing block for percentage heights */
	if (box->style != NULL && css_computed_position(box->style) ==
			CSS_POSITION_ABSOLUTE) {
		/* Box is absolutely positioned */
		assert(container);
		containing_block = container;
		cb_positioned = true;
	} else if (box->style != NULL && css_computed_position(box->style) ==
			CSS_POSITION_FIXED && container != NULL) {
		/* Box is fixed: same containing block as an absolute one --
		 * the viewport, which layout_absolute() passes down as
		 * `container`. Mirrors lh__box_relative_height_basis(), so
		 * `height`, `max-height` and `min-height` agree about what a
		 * percentage on a fixed overlay resolves against. */
		containing_block = container;
		cb_positioned = true;
	} else if (box->float_container && box->style != NULL &&
			(css_computed_float(box->style) == CSS_FLOAT_LEFT ||
			 css_computed_float(box->style) == CSS_FLOAT_RIGHT)) {
		/* Box is a float */
		assert(box->parent && box->parent->parent &&
				box->parent->parent->parent);
		containing_block = box->parent->parent->parent;
	} else if (box->parent && box->parent->type != BOX_INLINE_CONTAINER) {
		/* Box is a block level element */
		containing_block = box->parent;
	} else if (box->parent && box->parent->type == BOX_INLINE_CONTAINER) {
		/* Box is an inline block */
		assert(box->parent->parent);
		containing_block = box->parent->parent;
	}

	if (box->style) {
		enum css_height_e htype = CSS_HEIGHT_AUTO;
		css_fixed value = 0;
		css_unit unit = CSS_UNIT_PX;
		int bs_extra = 0;

		if (containing_block) {
			htype = css_computed_height(containing_block->style,
					&value, &unit);
		}

		/* Under box-sizing:border-box the specified min/max-height is
		 * a border-box size, but box->height is the content height, so
		 * the limits have to come down by the vertical padding and
		 * borders before they are compared.
		 *
		 * layout_find_dimensions() already does this for the boxes it
		 * sizes (that is the flex path), but blocks and inline-blocks
		 * are clamped here, and here it was missing: a Gitea toolbar
		 * button with min-height:30px, 6px paddings and 1px borders
		 * got 30px of CONTENT and rendered 44px tall. Nearly every
		 * modern site sets `*{box-sizing:border-box}`, so this hit any
		 * min-height'd control. */
		if (css_computed_box_sizing(box->style) ==
				CSS_BOX_SIZING_BORDER_BOX) {
			bs_extra = box->padding[TOP] + box->padding[BOTTOM] +
					box->border[TOP].width +
					box->border[BOTTOM].width;
		}

		/* max-height */
		if (css_computed_max_height(box->style, &value, &unit) ==
				CSS_MAX_HEIGHT_SET) {
			if (nscss_len_is_relative_to_box(unit)) {
				if (containing_block &&
					containing_block->height != AUTO &&
					(cb_positioned ||
						htype == CSS_HEIGHT_SET ||
						lh__box_height_is_offset_fixed(
							containing_block))) {
					/* Box is absolutely positioned or its
					 * containing block has a valid
					 * specified height. (CSS 2.1
					 * Section 10.5) */
					h = nscss_len2px_pct(box->style,
						unit_len_ctx, value, unit,
						containing_block->height);
					h -= bs_extra;
					if (h < 0)
						h = 0;
					if (h < box->height) {
						box->height = h;
						updated = true;
					}
				}
			} else {
				h = nscss_px_trunc(css_unit_len2device_px(
						box->style, unit_len_ctx,
						value, unit));
				h -= bs_extra;
				if (h < 0)
					h = 0;
				if (h < box->height) {
					box->height = h;
					updated = true;
				}
			}
		}

		/* min-height */
		if (ns_computed_min_height(box->style, &value, &unit) ==
				CSS_MIN_HEIGHT_SET) {
			if (nscss_len_is_relative_to_box(unit)) {
				if (containing_block &&
					containing_block->height != AUTO &&
					(cb_positioned ||
						htype == CSS_HEIGHT_SET ||
						lh__box_height_is_offset_fixed(
							containing_block))) {
					/* Box is absolutely positioned or its
					 * containing block has a valid
					 * specified height. (CSS 2.1
					 * Section 10.5) */
					h = nscss_len2px_pct(box->style,
						unit_len_ctx, value, unit,
						containing_block->height);
					h -= bs_extra;
					if (h < 0)
						h = 0;
					if (h > box->height) {
						box->height = h;
						updated = true;
					}
				}
			} else {
				/* Nearest pixel, matching the same
				 * declaration in layout_find_dimensions():
				 * flooring a lower bound can only violate
				 * it. */
				h = nscss_px_round(css_unit_len2device_px(
						box->style, unit_len_ctx,
						value, unit));
				h -= bs_extra;
				if (h < 0)
					h = 0;
				if (h > box->height) {
					box->height = h;
					updated = true;
				}
			}
		}
	}
	return updated;
}


/**
 * Layout a block which contains an object.
 *
 * \param  block  box of type BLOCK, INLINE_BLOCK, TABLE, or TABLE_CELL
 * \return  true on success, false on memory exhaustion
 */
static bool layout_block_object(struct box *block)
{
	assert(block);
	assert(block->type == BOX_BLOCK ||
			block->type == BOX_FLEX ||
			block->type == BOX_INLINE_BLOCK ||
			block->type == BOX_INLINE_FLEX ||
			block->type == BOX_GRID ||
			block->type == BOX_INLINE_GRID ||
			block->type == BOX_TABLE ||
			block->type == BOX_TABLE_CELL);
	assert(block->object);

	NSLOG(layout, DEBUG,  "block %p, object %p, width %i", block,
	      hlcache_handle_get_url(block->object), block->width);

	if (content_can_reformat(block->object)) {
		uint64_t prof_t0 = nsk_prof_begin();
		content_reformat(block->object, false, block->width, 1);
		nsk_prof_end(NSK_PROF_RFL_OBJECT, prof_t0);
	} else {
		/* Non-HTML objects */
		/* this case handled already in
		 * layout_block_find_dimensions() */
	}

	return true;
}


/**
 * Insert a float into a container.
 *
 * \param  cont	  block formatting context block, used to contain float
 * \param  b      box to add to float
 *
 * This sorts floats in order of descending bottom edges.
 */
static void add_float_to_container(struct box *cont, struct box *b)
{
	/* Floats are placed in document order, so a monotonic stamp taken
	 * here recovers the order the list below deliberately loses -- see
	 * box->float_seq. Only the ORDER within one container matters, so a
	 * single counter for the whole document is enough, and a relayout
	 * simply restamps that container's floats with newer values. */
	static unsigned float_seq_next = 0;
	struct box *box = cont->float_children;
	int b_bottom = b->y + b->height;

	assert(b->type == BOX_FLOAT_LEFT || b->type == BOX_FLOAT_RIGHT);

	/* A line laid out a second time (the nowrap rewind in layout_line())
	 * places its floats again. Linked in twice, the list became a ring
	 * and every walk of it -- the container height pass at the end of
	 * layout_block_context() first -- spun forever: WPT float-nowrap-4
	 * and -9, a right float inside an overflowing nowrap span, hung the
	 * browser outright. Unlink the old entry, then place it afresh. */
	{
		struct box **pp;

		for (pp = &cont->float_children; *pp != NULL;
				pp = &(*pp)->next_float) {
			if (*pp == b) {
				*pp = b->next_float;
				break;
			}
		}
		box = cont->float_children;
	}

	b->float_seq = float_seq_next++;

	if (box == NULL) {
		/* No other float children */
		b->next_float = NULL;
		cont->float_children = b;
		return;
	} else if (b_bottom >= box->y + box->height) {
		/* Goes at start of list */
		b->next_float = cont->float_children;
		cont->float_children = b;
	} else {
		struct box *prev = NULL;
		while (box != NULL && b_bottom < box->y + box->height) {
			prev = box;
			box = box->next_float;
		}
		if (prev != NULL) {
			b->next_float = prev->next_float;
			prev->next_float = b;
		}
	}
}


/**
 * Split a text box.
 *
 * \param  content     memory pool for any new boxes
 * \param  fstyle      style for text in text box
 * \param  split_box   box with text to split
 * \param  new_length  new length for text in split_box, after splitting
 * \param  new_width   new width for text in split_box, after splitting
 * \return  true on success, false on memory exhaustion
 *
 * A new box is created and inserted into the box tree after split_box,
 * containing the text after new_length excluding the initial space character.
 *
 * Only text is split. The clone is a talloc_memdup() of the whole box, so a
 * box with children would hand them to the copy while their ->parent still
 * names the original -- alibaba.com 2026-09-13 laid out exactly that, a CLONE
 * of an inline-block <a> right after the <a> itself (BLKBAD fl=CLONE,
 * b==blk): the block walk climbed out of the copy through the original and
 * page-faulted. The caller was lh__split_in_glued_run() leaving a stale
 * split point behind; refused and logged with the caller all the same.
 */
static void layout_box_node_desc(const struct box *b, char *out,
		size_t outsz);

static bool __attribute__((noinline))
layout_text_box_split(html_content *content,
		      plot_font_style_t *fstyle,
		      struct box *split_box,
		      size_t new_length,
		      int new_width)
{
	int space_width = split_box->space;
	struct box *c2;
	const struct gui_layout_table *font_func = content->font_func;
	bool space;
	int used_length;

	if ((split_box->type != BOX_TEXT && split_box->type != BOX_INLINE) ||
	    split_box->text == NULL || split_box->children != NULL ||
	    new_length > split_box->length) {
		static int budget = 20;

		if (budget > 0) {
			char b[200], d[64];

			budget--;
			layout_box_node_desc(split_box, d, sizeof(d));
			snprintf(b, sizeof(b),
				 "SPLITBAD b=%p t=%d fl=%x <%s> text=%d "
				 "kids=%d len=%u new=%u caller=%p\n",
				 (void *) split_box, (int) split_box->type,
				 (unsigned) split_box->flags, d,
				 split_box->text != NULL,
				 split_box->children != NULL,
				 (unsigned) split_box->length,
				 (unsigned) new_length,
				 __builtin_return_address(0));
			nsk_log(b);
		}
		return true;
	}

	space = (split_box->text[new_length] == ' ');
	used_length = new_length + (space ? 1 : 0);

	if ((space && space_width == 0) || space_width == UNKNOWN_WIDTH) {
		/* We're need to add a space, and we don't know how big
		 * it's to be, OR we have a space of unknown width anyway;
		 * Calculate space width */
		font_func->width(fstyle, " ", 1, &space_width);
	}

	if (split_box->space == UNKNOWN_WIDTH)
		split_box->space = space_width;
	if (!space)
		space_width = 0;

	/* Create clone of split_box, c2 */
	c2 = talloc_memdup(content->bctx, split_box, sizeof *c2);
	if (!c2)
		return false;
	c2->flags |= CLONE;
	/* The mask composite is owned by the box that built it; a clone must
	 * not free (or use) the original's bitmap. */
	c2->mask_fill = NULL;
	c2->mask_fill_width = 0;
	c2->mask_fill_height = 0;
	c2->mask_fill_turns = 0;
	c2->blend_bg = NULL;
	c2->blend_bg_width = 0;
	c2->blend_bg_height = 0;

	/* Set remaining text in c2 */
	c2->text += used_length;

	/* Set c2 according to the remaining text */
	c2->width -= new_width + space_width;
	c2->flags &= ~MEASURED; /* width has been estimated */
	c2->length = split_box->length - used_length;

	/* Update split_box for its reduced text */
	split_box->width = new_width;
	split_box->flags |= MEASURED;
	split_box->length = new_length;
	split_box->space = space_width;

	/* Insert c2 into box list */
	c2->next = split_box->next;
	split_box->next = c2;
	c2->prev = split_box;
	if (c2->next)
		c2->next->prev = c2;
	else
		c2->parent->last = c2;

	NSLOG(layout, DEBUG,
	      "split_box %p len: %" PRIsizet " \"%.*s\"",
	      split_box,
	      split_box->length,
	      (int)split_box->length,
	      split_box->text);
	NSLOG(layout, DEBUG,
	      "  new_box %p len: %" PRIsizet " \"%.*s\"",
	      c2,
	      c2->length,
	      (int)c2->length,
	      c2->text);

	return true;
}


/**
 * Compute dimensions of box, margins, paddings, and borders for a floating
 * element using shrink-to-fit. Also used for inline-blocks.
 *
 * \param  unit_len_ctx          CSS length conversion context for document.
 * \param  available_width  Max width available in pixels
 * \param  style	    Box's style
 * \param  box		    Box for which to find dimensions
 *				Box margins, borders, paddings, width and
 *				height are updated.
 */
static void
layout_float_find_dimensions(
		const css_unit_ctx *unit_len_ctx,
		int available_width,
		const css_computed_style *style,
		struct box *box)
{
	int width, height, max_width, min_width, max_height, min_height;
	int *margin = box->margin;
	int *padding = box->padding;
	struct box_border *border = box->border;
	enum css_overflow_e overflow_x = css_computed_overflow_x(style);
	enum css_overflow_e overflow_y = css_computed_overflow_y(style);
	int scrollbar_width_x =
			(overflow_x == CSS_OVERFLOW_SCROLL ||
			 overflow_x == CSS_OVERFLOW_AUTO) ?
			SCROLLBAR_WIDTH : 0;
	int scrollbar_width_y =
			(overflow_y == CSS_OVERFLOW_SCROLL ||
			 overflow_y == CSS_OVERFLOW_AUTO) ?
			SCROLLBAR_WIDTH : 0;

	layout_find_dimensions(unit_len_ctx, available_width, -1, box, style,
			&width, &height, &max_width, &min_width,
			&max_height, &min_height, margin, padding, border);

	if (margin[LEFT] == AUTO)
		margin[LEFT] = 0;
	if (margin[RIGHT] == AUTO)
		margin[RIGHT] = 0;

	/* Gadgets are excluded because they scroll themselves: a textarea's
	 * widget draws its own bars inside the box. A list box is the one that
	 * does not -- it is laid out as ordinary lines and scrolled by the
	 * box's own scrollbar, so it needs the room reserving like any other
	 * scrolling block. */
	if (box->gadget == NULL || form_control_is_listbox(box->gadget)) {
		padding[RIGHT] += scrollbar_width_y;
		padding[BOTTOM] += scrollbar_width_x;
	}

	if (box->object && !(box->flags & REPLACE_DIM) &&
			content_get_type(box->object) != CONTENT_HTML) {
		/* Floating replaced element, with intrinsic width or height.
		 * See 10.3.6 and 10.6.2 */
		layout_get_object_dimensions(box, &width, &height,
				min_width, max_width, min_height, max_height,
				available_width);
	} else if ((box->flags & REPLACE_DIM) && box->gadget == NULL) {
		if (layout_box_is_canvas(box)) {
			layout_canvas_dimensions(box, &width, &height,
					min_width, max_width,
					min_height, max_height);
		} else {
			/* dims known up-front, but min/max still apply */
			layout_clamp_given_dimensions(&width, &height,
					min_width, max_width,
					min_height, max_height);
		}
	} else if (box->gadget && (box->gadget->type == GADGET_TEXTBOX ||
			box->gadget->type == GADGET_PASSWORD ||
			box->gadget->type == GADGET_FILE ||
			box->gadget->type == GADGET_TEXTAREA)) {
		css_fixed size = 0;
		css_unit unit = CSS_UNIT_EM;

		/* Give sensible dimensions to gadgets, with auto width/height,
		 * that don't shrink to fit contained text. */
		assert(box->style);

		if (box->gadget->type == GADGET_TEXTBOX ||
				box->gadget->type == GADGET_PASSWORD ||
				box->gadget->type == GADGET_FILE) {
			if (width == AUTO) {
				size = INTTOFIX(10);
				width = nscss_px_trunc(css_unit_len2device_px(
						box->style, unit_len_ctx,
						size, unit));
			}
			if (box->gadget->type == GADGET_FILE &&
					height == AUTO) {
				size = FLTTOFIX(1.5);
				height = nscss_px_trunc(css_unit_len2device_px(
						box->style, unit_len_ctx,
						size, unit));
			}
		}
		if (box->gadget->type == GADGET_TEXTAREA) {
			if (width == AUTO) {
				size = INTTOFIX(10);
				width = nscss_px_trunc(css_unit_len2device_px(
						box->style, unit_len_ctx,
						size, unit));
			}
			if (height == AUTO) {
				size = INTTOFIX(4);
				height = nscss_px_trunc(css_unit_len2device_px(
						box->style, unit_len_ctx,
						size, unit));
			}
		}
	} else if (width == AUTO) {
		/* CSS 2.1 section 10.3.5 */
		width = min(max(box->min_width, available_width),
				box->max_width);

		/* width includes margin, borders and padding */
		if (width == available_width) {
			width -= box->margin[LEFT] + box->border[LEFT].width +
					box->padding[LEFT] +
					box->padding[RIGHT] +
					box->border[RIGHT].width +
					box->margin[RIGHT];
		} else {
			/* width was obtained from a min_width or max_width
			 * value, so need to use the same method for calculating
			 * mbp as was used in layout_minmax_block() */
			int fixed = 0;
			float frac = 0;
			calculate_mbp_width(unit_len_ctx, box->style, LEFT,
					true, true, true, &fixed, &frac);
			calculate_mbp_width(unit_len_ctx, box->style, RIGHT,
					true, true, true, &fixed, &frac);

			/* fixed is signed on purpose. layout_minmax_block()
			 * folds the SAME signed sum into min_width/max_width
			 * (clamping only the total against 0), so taking it
			 * back off has to be signed too or a negative margin
			 * is charged twice. slashdot.org's nav closes the
			 * inline-block gaps with `li { margin-right: -4px }`:
			 * each <li> reported max_width 64 - 4 = 60, the clamp
			 * dropped the -4, and every menu link ended up 4px
			 * narrower than its own text -- "Stories" wrapped to
			 * three 40px lines and the whole menu fell out of the
			 * teal bar. */
			width -= fixed;
			if (width < 0)
				width = 0;
		}

		if (max_width >= 0 && width > max_width) width = max_width;
		if (min_width >  0 && width < min_width) width = min_width;

	} else {
		if (max_width >= 0 && width > max_width) width = max_width;
		if (min_width >  0 && width < min_width) width = min_width;
		width -= scrollbar_width_y;
	}

	box->width = width;
	box->height = height;

	/* A declared `aspect-ratio` sizes the box from its other axis, same
	 * as layout_block_find_dimensions() does for in-flow blocks. Floats
	 * take this separate path, and seznam.cz's article thumbnails are
	 * exactly this: a `width:32.9%` float whose ::before aspect spacer
	 * (rewritten to aspect-ratio by nscss_rewrite_aspect_spacers()) is
	 * all that gives it a height. */
	if (box->height == AUTO && box->width != AUTO &&
			lh__box_is_object(box) == false) {
		int ar_num = 0, ar_den = 0;

		if (lh__box_declared_ratio(box, &ar_num, &ar_den)) {
			box->height = (int) (((int64_t) box->width * ar_den) /
					ar_num);
			if (min_height > 0 && box->height < min_height)
				box->height = min_height;
			if (max_height >= 0 && box->height > max_height)
				box->height = max_height;
		}
	}

	if (margin[TOP] == AUTO)
		margin[TOP] = 0;
	if (margin[BOTTOM] == AUTO)
		margin[BOTTOM] = 0;
}


/**
 * Layout the contents of a float or inline block.
 *
 * \param  b	  float or inline block box
 * \param  width  available width
 * \param  content  memory pool for any new boxes
 * \return  true on success, false on memory exhaustion
 */
static bool layout_float(struct box *b, int width, html_content *content)
{
	assert(b->type == BOX_TABLE ||
	       b->type == BOX_BLOCK ||
	       b->type == BOX_INLINE_BLOCK ||
	       b->type == BOX_FLEX ||
	       b->type == BOX_INLINE_FLEX ||
	       b->type == BOX_GRID ||
	       b->type == BOX_INLINE_GRID);
	layout_float_find_dimensions(&content->unit_len_ctx, width, b->style, b);
	/* layout_float_find_dimensions() has already reserved room for this
	 * box's scrollbars, but layout_flex() and layout_grid() re-read the
	 * container's own box model from CSS and overwrite padding[] with the
	 * computed values, dropping that reservation -- so the bar ends up
	 * painted over the last SCROLLBAR_WIDTH pixels of content.  bbc.com's
	 * "Recommended today" rail is an inline-flex carousel whose horizontal
	 * bar sat on top of the row of card buttons.  Reserve again below,
	 * once the container is laid out.
	 *
	 * Only the horizontal bar: these containers resolve their height from
	 * their content, so the vertical axis does not overflow and
	 * box_ensure_scrollbars() would not paint a bar there -- re-adding the
	 * right-hand reservation would just leave a dead 15px strip.
	 *
	 * BOX_FLEX/BOX_GRID belong here too, not in the block-context branch:
	 * `float: left` blockifies `display: inline-flex` to `flex`, so a
	 * floated flex container arrives as BOX_FLEX, and layout_block_context()
	 * only dispatches flex/grid for its CHILDREN -- the box it is called on
	 * is laid out as a plain block container, so the float's own children
	 * were flowed as blocks with no main- or cross-axis alignment at all.
	 * samsung.com/ua's `.footer-language` is `float:left; display:flex;
	 * align-items:center; height:4.444vw`: its 16px anchor sat at the top
	 * of the 44px row instead of centred. */
	if (b->type == BOX_TABLE || b->type == BOX_INLINE_FLEX ||
			b->type == BOX_INLINE_GRID ||
			b->type == BOX_FLEX || b->type == BOX_GRID) {
		if (b->type == BOX_TABLE) {
			if (!layout_table(b, width, content))
				return false;
		} else if (b->type == BOX_INLINE_GRID || b->type == BOX_GRID) {
			if (!layout_grid(b, width, content))
				return false;
			layout_block_add_scrollbar(b, BOTTOM);
		} else {
			if (!layout_flex(b, width, content))
				return false;
			layout_block_add_scrollbar(b, BOTTOM);
		}
		if (b->margin[LEFT] == AUTO)
			b->margin[LEFT] = 0;
		if (b->margin[RIGHT] == AUTO)
			b->margin[RIGHT] = 0;
		if (b->margin[TOP] == AUTO)
			b->margin[TOP] = 0;
		if (b->margin[BOTTOM] == AUTO)
			b->margin[BOTTOM] = 0;
	} else {
		if (!layout_block_context(b, -1, content))
			return false;
		/* An inline-block select never reaches the block-context pop
		 * loop that centres block-level ones: it IS the block there. */
		layout_select_centre_content(b);
		return true;
	}
	return true;
}


/**
 * Position a float in the first available space.
 *
 * \param  c	  float box to position
 * \param  width  available width
 * \param  cx	  x coordinate relative to cont to place float right of
 * \param  y	  y coordinate relative to cont to place float below
 * \param  cont	  ancestor box which defines horizontal space, for floats
 */
static void
place_float_below(struct box *c, int width, int cx, int y, struct box *cont)
{
	int x0, x1, yy;
	struct box *left;
	struct box *right;

	yy = y > cont->cached_place_below_level ?
			y : cont->cached_place_below_level;

	NSLOG(layout, DEBUG,
	      "c %p, width %i, cx %i, y %i, cont %p", c,
	      width, cx, y, cont);

	do {
		y = yy;
		x0 = cx;
		x1 = cx + width;
		find_sides(cont->float_children, y, y + c->height, &x0, &x1,
				&left, &right);
		if (left != 0 && right != 0) {
			yy = (left->y + left->height <
					right->y + right->height ?
					left->y + left->height :
					right->y + right->height);
		} else if (left == 0 && right != 0) {
			yy = right->y + right->height;
		} else if (left != 0 && right == 0) {
			yy = left->y + left->height;
		}
	} while ((left != 0 || right != 0) && (c->width > x1 - x0));

	if (c->type == BOX_FLOAT_LEFT) {
		c->x = x0;
	} else {
		c->x = x1 - c->width;
	}
	c->y = y;
	cont->cached_place_below_level = y;
}


/**
 * Calculate line height from a style.
 */
static int line_height(
		const css_unit_ctx *unit_len_ctx,
		const css_computed_style *style)
{
	assert(style);

	/* Shared with the textarea rows-hint rescale. */
	return lh__line_height_px(unit_len_ctx, style);
}


/**
 * Room a text box needs for its text-emphasis marks: half an em (the mark's
 * font size, section 3.1.4 of CSS Text Decoration 3), or 0 without marks.
 */
static int lh__emphasis_mark_height(const css_unit_ctx *unit_len_ctx,
		const css_computed_style *style)
{
	uint8_t fill, shape;
	lwc_string *str;

	if (css_computed_text_emphasis_style(style, &fill, &shape, &str) ==
			CSS_TEXT_EMPHASIS_STYLE_NONE)
		return 0;
	return FIXTOINT(css_unit_len2device_px(style, unit_len_ctx,
			INTTOFIX(1), CSS_UNIT_EM)) / 2;
}

/**
 * Distance from the top of a text box down to its baseline.
 */
static int text_baseline(
		const css_unit_ctx *unit_len_ctx,
		const struct box *box,
		const css_computed_style *style,
		int box_height)
{
	plot_font_style_t fstyle;

	if (style == NULL)
		return box_height * 3 / 4;

	/* A freed style here faulted in the font lookup (telegram); name
	 * the box instead and keep going. */
	if (box_style_sound(box, style, "baseline") == false)
		return box_height * 3 / 4;

	font_plot_style_from_css(unit_len_ctx, style, &fstyle);

	return font_baseline(&fstyle, box_height);
}


/**
 * Does an inline's own presence bring a line box into existence?
 *
 * CSS 2.1 9.4.2: a line box holding no text, no preserved white space and no
 * inline element with non-zero margins, padding or borders is treated as a
 * zero-height line box -- so it offers no baseline at all, and an inline-block
 * built only out of such lines falls back to its bottom margin edge (10.8.1).
 *
 * google.com's app-grid holder is exactly that: an `inline-block` 48px tall
 * whose only in-flow content is an empty `<image>` wrapper around a float. Its
 * two empty halves sit 13px ABOVE the container's origin, so the old code read
 * a baseline of -1 out of them and gave the whole box an ascent of 3 instead
 * of 48. The line grew to 57px, the grid icon dropped 9px, and the "Sign in"
 * button beside it -- a sibling that is not inside a line box -- stayed put,
 * so the two header items came out visibly out of line.
 *
 * \param  d  either half of a non-replaced inline
 * \return true if this inline makes the line box real
 */
static bool lh__inline_makes_line(const struct box *d)
{
	const struct box *s = (d->type == BOX_INLINE_END) ? d->inline_end : d;
	const struct box *e;
	int steps = 0;

	if (s == NULL || s->inline_end == NULL)
		return true;

	if (s->margin[TOP] != 0 || s->margin[BOTTOM] != 0 ||
			s->margin[LEFT] != 0 || s->margin[RIGHT] != 0 ||
			s->padding[TOP] != 0 || s->padding[BOTTOM] != 0 ||
			s->padding[LEFT] != 0 || s->padding[RIGHT] != 0 ||
			s->border[TOP].width != 0 ||
			s->border[BOTTOM].width != 0 ||
			s->border[LEFT].width != 0 ||
			s->border[RIGHT].width != 0)
		return true;

	/* Capped like lh__inline_has_text(), but erring the other way: too far
	 * to walk means "assume it has content", which is the behaviour this
	 * function replaces. */
	for (e = s->next; e != NULL && e != s->inline_end; e = e->next) {
		if (steps++ >= 32)
			return true;
		if (e->type == BOX_TEXT && e->length > 0)
			return true;
	}

	return false;
}


/**
 * Baseline of the last in-flow line box inside an already laid out box.
 *
 * CSS 2.1 10.8.1 aligns an inline-block on the baseline of its last line box,
 * so finding it means walking back down the subtree looking for text.  Text is
 * drawn at 0.75 of its line box height throughout this port (see
 * html_redraw_text), so that ratio is what defines a baseline here.
 *
 * \param  b         box to inspect
 * \param  baseline  updated with the distance from b's origin (its padding
 *                   edge) down to that baseline
 * \return true if an in-flow line box was found
 */
static bool layout_last_line_baseline(const css_unit_ctx *unit_len_ctx,
		const struct box *b, int *baseline)
{
	const struct box *c;
	bool found = false;
	int best = 0;

	if (b->type == BOX_INLINE_CONTAINER) {
		int line = 0;
		bool line_found = false;
		int clip_y = INT_MAX;

		/* `line-clamp: N` lays every line out and then reports only
		 * the first N as the container's height (see
		 * layout_line_container()) -- the rest are still here, just
		 * clipped away by the holder's `overflow: hidden`. The
		 * baseline has to come from the last VISIBLE line: taking it
		 * from a clipped one puts the baseline below the box's own
		 * bottom edge, and the line box outside then stretches to
		 * cover an ascent that is not drawn.
		 *
		 * abcnews.com's Top Stories is exactly this: headlines
		 * clamped to one line inside an inline-block, so items whose
		 * headline happened to wrap to three lines got 18px more gap
		 * than the ones that wrapped to two, and the list came out
		 * visibly uneven. */
		if (b->parent != NULL && b->parent->style != NULL) {
			int32_t n = 0;

			if (css_computed_line_clamp(b->parent->style, &n) ==
					CSS_LINE_CLAMP_SET && n > 0)
				clip_y = b->height;
		}

		for (c = b->children; c != NULL; c = c->next) {
			int cb;
			bool got = false;

			if ((c->flags & NEW_LINE) && line_found) {
				/* a later line always wins */
				best = line;
				found = true;
				line_found = false;
			}

			if (c->y >= clip_y)
				continue;

			if (c->style != NULL &&
					(css_computed_position(c->style) ==
						CSS_POSITION_ABSOLUTE ||
					 css_computed_position(c->style) ==
						CSS_POSITION_FIXED))
				continue;

			switch (c->type) {
			case BOX_TEXT:
			case BOX_INLINE:
			case BOX_INLINE_END:
				if (lh__box_is_replace(c)) {
					/* A replaced inline sits on the line
					 * with its bottom margin edge on the
					 * baseline (CSS 2.1 10.8.1), so the
					 * line it is on has one even with no
					 * text: declining here made the
					 * enclosing inline-block fall back to
					 * bottom-edge alignment, which lifts it
					 * off the text it sits beside.
					 *
					 * kolibrios.org's nav is
					 * `<button><img flag></button>`: the
					 * flag came out 3px above the baseline
					 * of "ColibriOS Download Forum ...". */
					cb = c->y + c->height +
							c->padding[BOTTOM] +
							c->border[BOTTOM].width +
							c->margin[BOTTOM];
					got = true;
					break;
				}
				/* An empty inline makes no line box, hence no
				 * baseline (CSS 2.1 9.4.2). */
				if ((c->type == BOX_INLINE ||
				     c->type == BOX_INLINE_END) &&
						lh__inline_makes_line(c) == false)
					break;
				cb = c->y + text_baseline(unit_len_ctx, c,
						c->style, c->height);
				got = true;
				break;
			case BOX_INLINE_BLOCK:
			case BOX_INLINE_FLEX:
			case BOX_INLINE_GRID:
				if (layout_last_line_baseline(unit_len_ctx,
						c, &cb)) {
					cb += c->y;
					got = true;
				}
				break;
			default:
				break;
			}

			if (got && (line_found == false || line < cb)) {
				line = cb;
				line_found = true;
			}
		}

		if (line_found) {
			best = line;
			found = true;
		}

		if (found)
			*baseline = best;

		return found;
	}

	/* A block: the last of its in-flow children to offer a baseline. */
	for (c = b->children; c != NULL; c = c->next) {
		int cb;

		if (c->type == BOX_FLOAT_LEFT || c->type == BOX_FLOAT_RIGHT)
			continue;
		if (c->style != NULL &&
				(css_computed_position(c->style) ==
						CSS_POSITION_ABSOLUTE ||
				 css_computed_position(c->style) ==
						CSS_POSITION_FIXED))
			continue;

		/* A table hands no baseline up to the inline-block that
		 * contains it: 10.8.1 speaks of the last LINE BOX, and a table
		 * row is not one. Descending into it anyway read the row's
		 * text baseline, which is a completely different quantity --
		 * and the whole point of `display: table` as a wrapper is that
		 * its rows are centred inside a height the author fixed, so
		 * that baseline moves with the content while the box does not.
		 *
		 * google.com's "I'm not a robot" is two `inline-block`s of
		 * `height: 100%` side by side, each holding a
		 * `display: table` + `table-cell; vertical-align: middle`.
		 * The checkbox half has no text at all, so it already fell
		 * back to its bottom margin edge (74px); the label half
		 * reported its text baseline (41px), and aligning the two put
		 * the label 33px below the checkbox -- at the bottom of the
		 * widget, under it rather than beside it.
		 *
		 * Skipping (not stopping): Chrome's LayoutTable declines the
		 * inline-block baseline and the search carries on to the
		 * table's earlier siblings. Measured there,
		 * `<span style="display:inline-block">Hi<div
		 * style="display:table">XX</div></span>` aligns on "Hi", while
		 * the same markup with a plain `<div>` aligns on "XX". */
		if (c->type == BOX_TABLE)
			continue;

		if (layout_last_line_baseline(unit_len_ctx, c, &cb)) {
			best = c->y + cb;
			found = true;
		}
	}

	if (found)
		*baseline = best;

	return found;
}


/* Documented in layout_internal.h. The mirror of
 * layout_last_line_baseline(): where that one lets a later line win, this one
 * stops at the first line that offers a baseline, which is what a flex item
 * aligns on (CSS Flexbox 8.5). */
bool layout_first_line_baseline(const css_unit_ctx *unit_len_ctx,
		const struct box *b, int *baseline)
{
	const struct box *c;

	if (b == NULL) {
		return false;
	}

	if (b->type == BOX_INLINE_CONTAINER) {
		int line = 0;
		bool line_found = false;

		for (c = b->children; c != NULL; c = c->next) {
			int cb;
			bool got = false;

			/* The first line is complete as soon as a second one
			 * starts. */
			if ((c->flags & NEW_LINE) && line_found) {
				break;
			}

			if (c->style != NULL &&
					(css_computed_position(c->style) ==
						CSS_POSITION_ABSOLUTE ||
					 css_computed_position(c->style) ==
						CSS_POSITION_FIXED))
				continue;

			switch (c->type) {
			case BOX_TEXT:
			case BOX_INLINE:
			case BOX_INLINE_END:
				if (lh__box_is_replace(c)) {
					cb = c->y + c->height +
							c->padding[BOTTOM] +
							c->border[BOTTOM].width +
							c->margin[BOTTOM];
					got = true;
					break;
				}
				/* An empty inline makes no line box, hence no
				 * baseline (CSS 2.1 9.4.2). */
				if ((c->type == BOX_INLINE ||
				     c->type == BOX_INLINE_END) &&
						lh__inline_makes_line(c) == false)
					break;
				cb = c->y + text_baseline(unit_len_ctx, c,
						c->style, c->height);
				got = true;
				break;
			case BOX_INLINE_BLOCK:
			case BOX_INLINE_FLEX:
			case BOX_INLINE_GRID:
				if (layout_first_line_baseline(unit_len_ctx,
						c, &cb)) {
					cb += c->y;
					got = true;
				}
				break;
			default:
				break;
			}

			/* Within one line the lowest baseline wins, exactly as
			 * inline layout aligns the line's own boxes. */
			if (got && (line_found == false || line < cb)) {
				line = cb;
				line_found = true;
			}
		}

		if (line_found)
			*baseline = line;

		return line_found;
	}

	/* A block: the first of its in-flow children to offer a baseline. */
	for (c = b->children; c != NULL; c = c->next) {
		int cb;

		if (c->type == BOX_FLOAT_LEFT || c->type == BOX_FLOAT_RIGHT)
			continue;
		if (c->style != NULL &&
				(css_computed_position(c->style) ==
						CSS_POSITION_ABSOLUTE ||
				 css_computed_position(c->style) ==
						CSS_POSITION_FIXED))
			continue;

		if (layout_first_line_baseline(unit_len_ctx, c, &cb)) {
			*baseline = c->y + cb;
			return true;
		}
	}

	return false;
}


/**
 * Distance from an inline-level box's top margin edge to the baseline it sits
 * on.
 *
 * \param  b            box to inspect
 * \param  outer_height b's margin box height
 * \return the ascent
 */
static int layout_inline_ascent(const css_unit_ctx *unit_len_ctx,
		const struct box *b, int outer_height)
{
	int baseline;
	bool widget_on_own_baseline;

	/* Replaced content and anything that establishes its own scrolling box
	 * align on the bottom margin edge (CSS 2.1 10.8.1).
	 *
	 * Form widgets used to be in that list unconditionally (`b->gadget !=
	 * NULL`), but 10.8.1 only falls back to the bottom edge when the
	 * inline-block has no in-flow line box -- and a button, text input or
	 * select has one: its label. Bottom-aligning them hoisted the widget
	 * above the text baseline and stretched the line (a submit button next
	 * to text made a 22px line 29px tall, and the button's label sat
	 * visibly higher than the surrounding words).
	 *
	 * Measured in Chrome with a marker sitting on the baseline: submit and
	 * text inputs hang 7px below it, a select 5px -- i.e. they align on
	 * their inner text -- while a textarea and a checkbox sit exactly on
	 * it. Checkboxes and radios have no text child, so
	 * layout_last_line_baseline() already declines them; a textarea has
	 * one, hence the explicit exception below.
	 *
	 * The overflow test has to skip widgets for the same reason: this port's
	 * default.css gives `input, button` and `select` `overflow: hidden` so a
	 * long value is clipped to the control, and 10.8.1 bottom-aligns any
	 * inline-block whose overflow is not visible -- which silently undid the
	 * whole thing. Browsers clip form controls too and still align them on
	 * their text, so the clipping must not decide the baseline here.
	 *
	 * Note the test below is lh__box_is_object(), NOT lh__box_is_replace():
	 * the latter is `b->gadget || lh__box_is_object(b)`, i.e. it smuggles
	 * the very gadget test this function is trying not to make, and left in
	 * place it short-circuits everything above into the bottom edge again.
	 *
	 * TO REVERT: change lh__box_is_object() back to lh__box_is_replace(),
	 * drop the GADGET_TEXTAREA test and make the overflow test
	 * unconditional -- every widget goes back to bottom-edge alignment. */
	widget_on_own_baseline = b->gadget != NULL &&
			b->gadget->type != GADGET_TEXTAREA;

	/* A checkbox or radio stands on the baseline with the bottom edge of
	 * its BORDER box, not its margin box: measured in Chrome, a bottom
	 * margin pads the line underneath the control instead of lifting the
	 * control off the baseline. Taking the margin box (the bottom-edge
	 * answer below) put thepiratebay's `#home input{margin:.75em .25em}`
	 * boxes 8px above their own labels -- the same misalignment as before,
	 * mirrored. The line still gets the full outer height from the caller,
	 * so the margin keeps its space. */
	if (b->gadget != NULL && (b->gadget->type == GADGET_CHECKBOX ||
			b->gadget->type == GADGET_RADIO))
		return outer_height - b->margin[BOTTOM];

	if (lh__box_is_object(b) ||
			(b->gadget != NULL &&
			 b->gadget->type == GADGET_TEXTAREA) ||
			b->style == NULL ||
			(widget_on_own_baseline == false &&
			 box_used_overflow_y(b) != CSS_OVERFLOW_VISIBLE) ||
			layout_last_line_baseline(unit_len_ctx, b, &baseline) ==
					false)
		return outer_height;

	return b->margin[TOP] + b->border[TOP].width + baseline;
}


/**
 * Does a non-replaced inline hold any text between its two halves?
 *
 * CSS 2.1 10.8 has every inline box contribute its leaded height to the line
 * box, but this port has long declined to let a non-replaced inline grow the
 * line (see the note on *grows below): an EMPTY one -- apple.com's
 * `<picture>` wrapper with only `<source>`s in it -- then stretched every
 * anonymous container it appeared in. An inline that actually has words in it
 * is the case the spec is really about, and skipping it means a
 * `line-height` set on the inline alone does nothing at all.
 *
 * The walk is capped: it only has to reach the first text run, which sits a
 * couple of boxes in, and layout_line() asks this twice per box per line.
 *
 * \param  d  opening half of a non-replaced inline (d->inline_end != NULL)
 * \return true if a text run with content lies inside it
 */
static bool lh__inline_has_text(const struct box *d)
{
	const struct box *e;
	int steps = 0;

	for (e = d->next; e != NULL && e != d->inline_end && steps < 32;
			e = e->next, steps++) {
		if (e->type == BOX_TEXT && e->length > 0)
			return true;
	}

	return false;
}


/**
 * Measure an inline-level box for vertical alignment within its line box.
 *
 * \param  d             box on the line
 * \param  unit_len_ctx  length conversion context
 * \param  height        updated with d's margin box height
 * \param  ascent        updated with the distance from that box's top edge to
 *                       the line's baseline once aligned
 * \param  align         updated with d's used vertical-align
 * \param  grows         updated with whether d may grow the line box
 * \return false if d takes no part in vertical alignment
 */
static bool layout_line_item_metrics(const struct box *d,
		const css_unit_ctx *unit_len_ctx,
		int *height, int *ascent,
		enum css_vertical_align_e *align,
		bool *grows)
{
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;
	enum css_vertical_align_e va;
	bool outer;
	int h, a;

	switch (d->type) {
	case BOX_INLINE:
		/* A non-replaced inline only has a line box of its own when it
		 * is the start of one (inline_end) or carries content.
		 *
		 * A checkbox or radio is a BOX_INLINE with a gadget and nothing
		 * else -- no object, no REPLACE_DIM -- so it fell out here and
		 * never took part in alignment. thepiratebay's
		 * `#home input{margin:.75em .25em}` then left the label text at
		 * the top of a 27px line while the box sat 8px down, its bottom
		 * 7px under the text baseline. A gadget is replaced: its bottom
		 * margin edge goes on the baseline (layout_inline_ascent). */
		if (d->inline_end == NULL && d->object == NULL &&
				d->gadget == NULL &&
				(d->flags & REPLACE_DIM) == 0)
			return false;
		break;
	case BOX_INLINE_BLOCK:
	case BOX_INLINE_FLEX:
	case BOX_INLINE_GRID:
	case BOX_BR:
	case BOX_TEXT:
	case BOX_INLINE_END:
		break;
	default:
		return false;
	}

	/* Replaced inlines, inline-blocks and inline-flex contribute their
	 * outer height to the line, so measure like with like or they get
	 * shifted down by their own margins, borders and padding. */
	outer = (d->type == BOX_INLINE_BLOCK || d->type == BOX_INLINE_FLEX ||
			d->type == BOX_INLINE_GRID ||
			(d->type == BOX_INLINE && lh__box_is_replace(d)));

	if (outer) {
		h = d->margin[TOP] + d->border[TOP].width + d->padding[TOP] +
				d->height + d->padding[BOTTOM] +
				d->border[BOTTOM].width + d->margin[BOTTOM];
		a = layout_inline_ascent(unit_len_ctx, d, h);
	} else {
		h = d->height;
		a = text_baseline(unit_len_ctx, d, d->style, h);
	}

	va = (d->style == NULL) ? CSS_VERTICAL_ALIGN_BASELINE :
			css_computed_vertical_align(d->style, &value, &unit);

	/* Text with no inline element of its own shares the enclosing block's
	 * computed style, and vertical-align is not inherited: whatever the
	 * block has must not leak into the text run. A table cell carries
	 * `vertical-align: middle` from its valign default, so on
	 * menuetos.net's nav ("Home Page | Documents | ...") the bare "|"
	 * separators aligned on the middle while the anchor text either side
	 * of them aligned on the baseline, dropping every bar 3px. */
	if ((d->type == BOX_TEXT || d->type == BOX_BR) && d->style != NULL &&
			d->parent != NULL && d->parent->parent != NULL &&
			d->style == d->parent->parent->style) {
		va = CSS_VERTICAL_ALIGN_BASELINE;
	}

	if (va == CSS_VERTICAL_ALIGN_MIDDLE) {
		/* The box's midpoint sits half the parent's x-height above the
		 * baseline (CSS 2.1 10.8.1).
		 *
		 * The x-height is `1ex`, so ask for half of one and let the
		 * unit machinery answer: font_measure_css_unit() is where this
		 * port decides what an `ex` is, and reading it here keeps
		 * `vertical-align: middle` and an author's own `0.5ex` in
		 * agreement. A quarter of the font size -- CSS 2.1's guess for
		 * a font with no x-height at all -- is a good deal smaller
		 * than any real one, and it is the difference between an icon
		 * centred on its label and an icon sitting on the baseline
		 * beside it: kolibrios.org's download flags, 11px tall in a
		 * 17px line, came out 2px low, their bottom edge in the link's
		 * underline.
		 *
		 * CSS 2.1 10.8.1 means the parent *element*, so step over the
		 * anonymous inline containers in between. Falling back to the
		 * box's own style is wrong for the common sprite idiom -- an
		 * empty inline-block with a background image and font-size:0 to
		 * hide its fallback text, as board.kolibrios.org's navbar icons
		 * do -- because a quarter of nothing put the icon half its own
		 * height off the label it sits next to. */
		const css_computed_style *ps = NULL;
		const struct box *p;
		int half_x = 0;

		for (p = d->parent; p != NULL; p = p->parent) {
			if (p->style != NULL &&
					p->type != BOX_INLINE_CONTAINER) {
				ps = p->style;
				break;
			}
		}

		if (ps == NULL)
			ps = d->style;

		if (ps != NULL) {
			css_fixed px = css_unit_len2device_px(ps,
					unit_len_ctx, FLTTOFIX(0.5),
					CSS_UNIT_EX);

			half_x = FIXTOINT(px + (F_1 >> 1));

			if (half_x <= 0) {
				css_fixed size = 0;
				css_unit size_unit = CSS_UNIT_PT;

				css_computed_font_size(ps, &size, &size_unit);
				half_x = nscss_px_trunc(css_unit_len2device_px(ps,
						unit_len_ctx, size,
						size_unit) / 4);
			}
		}

		/* An odd height leaves half a pixel to place, and it belongs to
		 * the ascent: the browsers compute the top edge in fractions
		 * and floor it, which puts the box the higher of the two. */
		a = (h + 1) / 2 + half_x;
	}

	if (va == CSS_VERTICAL_ALIGN_SET) {
		/* A length raises the box's baseline that far above its
		 * parent's (CSS 2.1 10.8.1); a percentage is of the box's own
		 * line-height. Expressed as extra ascent, which is all the
		 * line box needs to know -- it takes the tallest ascent and
		 * the deepest descent, so a raised box both grows the line
		 * above the baseline and gets placed there by the second pass.
		 *
		 * Nothing implemented this: the value was computed, then
		 * treated as `baseline`. Acid3's six coloured blocks are
		 * inline-blocks with `vertical-align: 2em`, and the page's own
		 * CSS works out that their line must come to 162px -- ours was
		 * 82px, so the blocks sat too low and `#result`, whose -2.19em
		 * top margin is measured against that line, printed its score
		 * straight over them. The same idiom sets an icon a little
		 * above the text it labels. */
		int shift;

		if (unit == CSS_UNIT_PCT) {
			shift = FIXTOINT(FDIV(FMUL(value,
					INTTOFIX(line_height(unit_len_ctx,
							d->style))), F_100));
		} else {
			shift = nscss_px_trunc(css_unit_len2device_px(d->style,
					unit_len_ctx, value, unit));
		}

		a += shift;
	}

	*height = h;
	*ascent = a;
	*align = va;

	/* An empty non-replaced inline is positioned by the line but must not
	 * stretch it: its height is only the line-height it would use if it
	 * held text. Apple's home page hangs a fixed-height <h2> on a
	 * background image and puts an empty <picture> with its <source>s in
	 * the markup; counting those inlines gave the anonymous containers
	 * around them a 38px line each, which pushed the headline image out of
	 * its 55px block and straight through the subheading below it. The
	 * containing block's strut already covers the height that real text on
	 * the line needs.
	 *
	 * An inline that DOES hold text is a different animal: its own
	 * line-height is the only thing that says how tall the line must be,
	 * and the strut -- taken from the containing block -- knows nothing
	 * about it. theguardian.com's footer centres its "Back to top" link
	 * with `a{line-height:42px}` around a 20px span; ignoring the anchor
	 * left a 20px line, so the label sat at the very top of the 42px
	 * button instead of beside the arrow. */
	*grows = (d->type == BOX_TEXT || outer ||
			(d->type == BOX_INLINE && d->inline_end != NULL &&
			 lh__inline_has_text(d)));

	return true;
}


/**
 * Is there no break opportunity around this box?
 *
 * CSS 2.1 16.6: `white-space: nowrap` and `pre` suppress line breaking, not
 * just inside a text run but at every break opportunity the box's own
 * white-space processing governs -- including the spaces between sibling
 * inline boxes.  Boxes with no style of their own (floats, whose style lives
 * on the child block) follow the containing block.
 *
 * \param  b		box on the line
 * \param  block_no_wrap  containing block has white-space nowrap/pre
 * \return true if the line must not be broken at this box
 */
static inline bool lh__box_no_wrap(const struct box *b, bool block_no_wrap)
{
	if (b->style == NULL)
		return block_no_wrap;

	return css_computed_white_space(b->style) == CSS_WHITE_SPACE_NOWRAP ||
			css_computed_white_space(b->style) ==
					CSS_WHITE_SPACE_PRE;
}


/**
 * Is this box an ATOMIC inline-level box?
 *
 * A replaced element, an inline-block/flex/grid and a form control are all
 * atomic inlines: line breaking sees each of them as one object replacement
 * character (U+FFFC), not as part of the word around it.  UAX #14 gives that
 * character class CB, which permits a break on either side of it -- so the
 * boundary between two adjacent atomic inlines IS a break opportunity even
 * with no whitespace between them, while the boundary between an atomic
 * inline and neighbouring text is not (LB rules glue those together, and
 * every engine agrees: `hello<img>` never wraps, `<img><img>` does).
 *
 * \param  b  box on the line
 * \return true if \a b is an atomic inline-level box
 */
static inline bool lh__box_is_atomic_inline(const struct box *b)
{
	if (b->type == BOX_INLINE_BLOCK ||
			b->type == BOX_INLINE_FLEX ||
			b->type == BOX_INLINE_GRID)
		return true;

	return b->type == BOX_INLINE &&
			(b->object != NULL ||
			 (b->flags & REPLACE_DIM) != 0 ||
			 (b->flags & IFRAME) != 0 ||
			 b->gadget != NULL);
}


/**
 * May a line break between two adjacent content boxes with no space between?
 *
 * The boundary between two inline boxes is not a break opportunity on its own
 * -- `</span>` followed straight by text is one word. A HYPHEN is: the same
 * rule utils/linebreak.h gives the splitter inside a box applies across a box
 * boundary, and it has to, because that boundary is often one the splitter
 * itself made on an earlier pass.
 *
 * sport.rbc.ua's news rail is where it showed. "Дербі на старті та
 * топ-суперниці: шокуючий жереб для українок..." splits after the hyphen, so
 * the 208px column holds `Дербі на старті та топ-` and a second box starting
 * `суперниці:`. With no space between them layout_line() read the pair as one
 * word, rewound to the first box, found it already started the line, and took
 * that as "no legal break anywhere" -- forcing the whole 208px second box onto
 * the same line. The headline ran 354px across a 208px column and over the
 * article beside it.
 *
 * \param a  box before the boundary, or NULL
 * \param b  box after it
 * \return true if the line may begin at \a b
 */
static bool lh__break_between_boxes(const struct box *a, const struct box *b)
{
	size_t off;

	if (a == NULL || b == NULL)
		return false;
	if (a->text == NULL || a->length == 0)
		return false;
	if (b->text == NULL || b->length == 0)
		return false;

	off = utf8_prev(a->text, a->length);

	return nsu_break_between(utf8_to_ucs4(a->text + off, a->length - off),
			utf8_to_ucs4(b->text, b->length));
}


/**
 * The last character boundary in \a text whose x still fits in \a avail.
 *
 * The font layer's position() answers a different question: the boundary
 * NEAREST to x, which is the right edge of a glyph that crosses x by less
 * than half its width. That is the right answer for a caret and the wrong one
 * for a line break -- cut there and up to half a glyph hangs past the edge.
 * So take position()'s answer and step back while it overshoots.
 *
 * \param  font_func  the content's font table
 * \param  fstyle     plot style of the text
 * \param  text       the text
 * \param  length     bytes of \a text to consider
 * \param  avail      width the piece must fit in
 * \param  co         updated with the byte offset, 0 if not even one fits
 * \param  ax         updated with the width up to \a co
 */
static void lh__fit_chars(const struct gui_layout_table *font_func,
		const plot_font_style_t *fstyle, const char *text,
		size_t length, int avail, size_t *co, int *ax)
{
	*co = 0;
	*ax = 0;
	font_func->position(fstyle, text, length, avail, co, ax);

	while (*co > 0 && *ax > avail) {
		*co = utf8_prev(text, *co);
		font_func->width(fstyle, text, *co, ax);
	}
}


/**
 * Find where a text box that overflowed the line should be cut.
 *
 * The default answer is the font layer's: the last space that still fits.
 * Under `word-break: break-all` (or `line-break: anywhere`) the answer is
 * instead the last CHARACTER that fits, which is further along whenever the
 * overflowing word started before the line ran out.
 *
 * \param  content    the content, for its font table and unit context
 * \param  fstyle     plot style for the box, already filled in
 * \param  split_box  the box that went over the end
 * \param  avail      width left on the line
 * \param  split      updated with the byte offset to cut at, 0 for "cannot"
 * \param  w          updated with the width up to \a split
 */
static void lh__find_split(const html_content *content,
		const plot_font_style_t *fstyle, struct box *split_box,
		int avail, size_t *split, int *w)
{
	const struct gui_layout_table *font_func = content->font_func;

	font_func->split(fstyle, split_box->text, split_box->length,
			avail, split, w);

	if (avail > 0 && lh__box_break_anywhere(split_box)) {
		size_t co = 0;
		int ax = 0;

		lh__fit_chars(font_func, fstyle, split_box->text,
				split_box->length, avail, &co, &ax);

		/* co == 0 is "not even one character fits", which is not a
		 * break opportunity -- leave split()'s answer so the caller's
		 * force-it-in path still runs and the line makes progress.
		 *
		 * split() encodes "no break point at all" as split == LENGTH
		 * with the full width in w, not as 0 -- an unbreakable token
		 * comes back whole. (Assuming 0 here cost a device round: the
		 * guard read `co > split`, 10 > 30 failed, and the character
		 * split was thrown away exactly in the single-token case it
		 * existed for.) So the character position wins whenever
		 * split() found no usable break -- 0 or the whole box -- and
		 * otherwise only moves the cut forward: a space later than
		 * the character boundary is the better break and is already
		 * split()'s answer.
		 *
		 * "Usable" includes "fits". When no space fits, split() hands
		 * back the FIRST space in the box, with the width up to it --
		 * wider than the line. `supercalifragilisticexpialidocious
		 * word2` in a 120px box came back as split 34, w 200, and the
		 * 20-character cut lost to it on `co > *split`: the word was
		 * forced in whole and ran out of the box, break-all or not. */
		if (co > 0 && co < split_box->length &&
				(*split == 0 ||
				 *split == split_box->length ||
				 *w > avail ||
				 co > *split)) {
			*split = co;
			*w = ax;
		}
	}
}


/**
 * Find a break inside the unbreakable run a line overflowed in.
 *
 * layout_line() records a break opportunity only at box BOUNDARIES. When the
 * run from `last_break_box` to the overflowing box is glued together -- no
 * whitespace between the boxes -- it rewinds to `last_break_box` and, if that
 * box starts the line, gives up and forces everything in. But the boxes of
 * the run can hold ordinary spaces of their own: the only thing that cannot
 * break is the join between them.
 *
 * habr.com puts `&nbsp;` on both sides of its inline links: "— &nbsp;<a>Self-
 * Join Elimination</a> в PostgreSQL. Фича шла ... один раз&nbsp;<a>
 * откатывалась</a>&nbsp;уже". The whole first line of the paragraph was one
 * run, the rewind landed on the line's first box, and "откатывалась" was
 * forced in 46px past the 736px column. The break belongs before "раз",
 * inside the text box between the two links.
 *
 * Walks back from the box before \a overflow to \a last_break, and returns
 * the nearest text box with a break whose head still fits the line. The
 * width is capped one pixel short of the box, so the split lands before the
 * box's end, which is glued to what follows.
 *
 * \param  content     the content, for its font table and unit context
 * \param  overflow    the box that overflowed the line
 * \param  last_break  first box of the unbreakable run
 * \param  line_width  width of the line, x1 - x0
 * \param  block_no_wrap  the block's own white-space forbids wrapping
 * \param  fstyle      filled with the returned box's plot style
 * \param  split       updated with the byte offset to cut at
 * \param  w           updated with the width up to \a split
 * \return  the box to cut, or NULL when the run holds no break
 */
static struct box *lh__split_in_glued_run(const html_content *content,
		struct box *overflow, struct box *last_break, int line_width,
		bool block_no_wrap, plot_font_style_t *fstyle,
		size_t *split, int *w)
{
	struct box *c;

	/* The probe works on locals and writes \a split, \a w and \a fstyle
	 * only for the box it returns. The caller calls this from inside an
	 * else-if condition, so on a NULL return it goes on to the branches
	 * below with the SAME split/w -- and this used to leave there the
	 * split point of whichever text box it tried last. The final branch
	 * then "fitted as many words as possible" of split_box at that
	 * offset: an inline <svg>, or an inline-block <a> that
	 * layout_text_box_split() memdup'd children and all, which is the
	 * block walk that climbed out of its subtree on alibaba.com
	 * 2026-09-13 (SPLITBAD caller=layout_line_inner, svg.tnh-icon
	 * text=0 new=4..12). */
	for (c = overflow->prev; c != NULL; c = c->prev) {
		if (c->type == BOX_TEXT && c->text != NULL &&
				c->length > 1 && c->object == NULL &&
				c->style != NULL &&
				!lh__box_no_wrap(c, block_no_wrap)) {
			int avail = line_width - c->x;

			if (avail > c->width - 1)
				avail = c->width - 1;
			if (avail > 0) {
				plot_font_style_t fs;
				size_t s = 0;
				int sw = 0;

				font_plot_style_from_css(
						&content->unit_len_ctx,
						c->style, &fs);
				lh__find_split(content, &fs, c, avail, &s, &sw);
				/* split() returns the first word even when it
				 * does not fit; that is no fitting break. */
				if (s > 0 && s < c->length &&
						c->x + sw <= line_width) {
					*fstyle = fs;
					*split = s;
					*w = sw;
					return c;
				}
			}
		}
		if (c == last_break)
			break;
	}

	return NULL;
}


/**
 * Is there a break opportunity immediately before \a c, and where would the
 * line end if it broke there?
 *
 * The boxes between the previous CONTENT box and \a c are zero-width inline
 * edges (<span>, </span>); collapsible whitespace between the two content
 * boxes is recorded as `space` on whichever box of that stretch it followed.
 * Whitespace is a break unless the content on BOTH sides is nowrap -- the
 * space before `<span style=nowrap>2021-10-19</span>` belongs to the text
 * around the span and breaks as that text does. Without whitespace, only
 * the UAX #14 pair rules (lh__break_between_boxes()) or two adjacent atomic
 * inlines break.
 *
 * \param  c              candidate box, placed on the line
 * \param  first          first box of the line; nothing breaks before it
 * \param  block_no_wrap  the block's own white-space forbids wrapping
 * \param  end_x          updated with the line width if broken before \a c
 *                        (the hanging space is not counted)
 * \return  true if the line may break before \a c
 */
static bool lh__break_before(const struct box *c, const struct box *first,
		bool block_no_wrap, int *end_x)
{
	const struct box *p, *pc = NULL;
	int space = 0;
	bool ws = false, brk;
	int start;

	if (c == first || c->prev == NULL)
		return false;

	for (p = c->prev; p != NULL; p = p->prev) {
		if (p->space != 0) {
			ws = true;
			if (p->space != UNKNOWN_WIDTH && p->space > space)
				space = p->space;
		}
		if (!(p->type == BOX_INLINE_END ||
		      (p->type == BOX_INLINE && p->text == NULL &&
		       !lh__box_is_atomic_inline(p)))) {
			pc = p;
			break;
		}
		if (p == first)
			break;
	}

	if (ws) {
		brk = pc == NULL ||
			!(lh__box_no_wrap(pc, block_no_wrap) &&
			  lh__box_no_wrap(c, block_no_wrap));
	} else if (pc != NULL && lh__box_is_atomic_inline(pc) &&
			lh__box_is_atomic_inline(c)) {
		brk = true;
	} else {
		brk = pc != NULL && !lh__box_no_wrap(pc, block_no_wrap) &&
			!lh__box_no_wrap(c, block_no_wrap) &&
			lh__break_between_boxes(pc, c);
	}
	if (!brk)
		return false;

	start = c->x;
	if (c->type == BOX_INLINE || c->type == BOX_INLINE_BLOCK ||
			c->type == BOX_INLINE_FLEX ||
			c->type == BOX_INLINE_GRID)
		start -= c->margin[LEFT] + c->border[LEFT].width;
	*end_x = start - (ws ? space : 0);
	if (*end_x < 0)
		*end_x = 0;
	return true;
}


/**
 * Find the last break opportunity on an overflowing line whose head fits.
 *
 * CSS Text 3 (5.1) breaks a line at the LAST opportunity that keeps the
 * content within the line; layout_line() only remembers the most recent
 * box-boundary opportunity before non-nowrap boxes, so a line that overflows
 * inside or after a nowrap run rewound to the wrong place. en.wikipedia's
 * citations end `Google Inc. Retrieved <span class=nowrap>2021-10-19</span>.`:
 * the rewind landed on "Inc" -- which fitted whole -- and the line broke
 * after the date, between it and its full stop, which is no break at all.
 *
 * Walks back from \a last to \a first. At each box, a break INSIDE it (a
 * breakable text box, cut short of its end) is later on the line than the
 * break before it, so it is tried first.
 *
 * \param  content     the content, for its font table and unit context
 * \param  first       first box of the line
 * \param  last        last box placed on the line
 * \param  line_width  width of the line, x1 - x0
 * \param  block_no_wrap  the block's own white-space forbids wrapping
 * \param  fstyle      filled with the plot style of a box to cut
 * \param  split       updated with the byte offset to cut at, 0 = break
 *                     before the returned box
 * \param  w           updated with the width up to \a split
 * \param  end_x       updated with the line width when breaking before
 * \return  the box to cut or to start the next line with, NULL if none
 */
static struct box *lh__last_fitting_break(const html_content *content,
		struct box *first, struct box *last, int line_width,
		bool block_no_wrap, plot_font_style_t *fstyle,
		size_t *split, int *w, int *end_x)
{
	struct box *c;

	/* Same rule as lh__split_in_glued_run(): the outputs are written
	 * for the box returned and for nothing else. */
	for (c = last; c != NULL; c = c->prev) {
		if (c->type == BOX_TEXT && c->text != NULL &&
				c->length > 1 && c->object == NULL &&
				c->style != NULL &&
				!lh__box_no_wrap(c, block_no_wrap) &&
				c->x < line_width) {
			int avail = line_width - c->x;

			if (avail > c->width - 1)
				avail = c->width - 1;
			if (avail > 0) {
				plot_font_style_t fs;
				size_t s = 0;
				int sw = 0;

				font_plot_style_from_css(
						&content->unit_len_ctx,
						c->style, &fs);
				lh__find_split(content, &fs, c, avail, &s, &sw);
				/* split() returns the first word even when it
				 * does not fit; that is no fitting break. */
				if (s > 0 && s < c->length &&
						c->x + sw <= line_width) {
					*fstyle = fs;
					*split = s;
					*w = sw;
					return c;
				}
			}
		}
		if (lh__break_before(c, first, block_no_wrap, end_x) &&
				*end_x <= line_width) {
			*split = 0;
			return c;
		}
		if (c == first)
			break;
	}

	return NULL;
}


/**
 * Position a line of boxes in inline formatting context.
 *
 * \param  first   box at start of line
 * \param  width   available width on input, updated with actual width on output
 *                 (may be incorrect if the line gets split?)
 * \param  y	   coordinate of top of line, updated on exit to bottom
 * \param  cx	   coordinate of left of line relative to cont
 * \param  cy	   coordinate of top of line relative to cont
 * \param  cont	   ancestor box which defines horizontal space, for floats
 * \param  indent  apply any first-line indent
 * \param  has_text_children  at least one TEXT in the inline_container
 * \param  next_box  updated to first box for next line, or 0 at end
 * \param  content  memory pool for any new boxes
 * \return  true on success, false on memory exhaustion
 */
static bool
layout_line_inner(struct box *first,
	    int *width,
	    int *y,
	    int cx,
	    int cy,
	    struct box *cont,
	    bool indent,
	    bool has_text_children,
	    html_content *content,
	    struct box **next_box);

static bool
layout_line(struct box *first,
	    int *width,
	    int *y,
	    int cx,
	    int cy,
	    struct box *cont,
	    bool indent,
	    bool has_text_children,
	    html_content *content,
	    struct box **next_box)
{
	uint64_t nsk_t0 = nsk_prof_begin_once(NSK_PROF_LAY_LINE);
	bool nsk_r = layout_line_inner(first, width, y, cx, cy, cont, indent, has_text_children, content, next_box);
	nsk_prof_end_once(NSK_PROF_LAY_LINE, nsk_t0);
	return nsk_r;
}

/**
 * Does a non-replaced inline box have any margin, border or padding?
 *
 * CSS 2.1 9.4.2 makes this the difference between an inline that is content
 * for the purposes of the line box and one that is not, so it is asked before
 * pass 1 has computed the used values -- hence reading the style directly.
 */
static bool layout_inline_has_mbp(const css_computed_style *style)
{
	unsigned int i;

	if (style == NULL)
		return false;

	for (i = 0; i != 4; i++) {
		css_fixed value = 0;
		css_unit unit = CSS_UNIT_PX;

		padding_funcs[i](style, &value, &unit);
		if (value != 0)
			return true;

		if (margin_funcs[i](style, &value, &unit) == CSS_MARGIN_SET &&
				value != 0)
			return true;

		if (lh__have_border((enum box_side) i, style)) {
			border_width_funcs[i](style, &value, &unit);
			if (value != 0)
				return true;
		}
	}

	return false;
}


/**
 * Does this line need the containing block's strut?
 *
 * The strut is the minimum line height a line of text in the block would
 * have, and a line that holds no text does not need it: an image on a line
 * of its own is drawn exactly as tall as the image by every other engine.
 * menuetos.net's nav is two 1px rules (`<img src=line.png><br>`) with the
 * links between them, and giving each of those rules a 17px line box put
 * 32px of empty space around the menu.
 *
 * A line whose only content is the `<br>` that ends it is the exception:
 * an empty line between two `<br>`s is a line of text with nothing on it,
 * and it keeps its full height.
 *
 * The exemption covers *replaced* content only.  A non-replaced inline-block
 * sits on the baseline exactly as a word does, and CSS 2.1 10.8 gives its line
 * the block's strut whether or not any text shares the line.  brave.com's
 * mobile menu button is one 2px-tall inline-block bar alone inside a padded
 * div (`min-height: 36px`, `padding: 14px 16px`): with the strut the line is
 * 18px and the div 46px tall, so the icon lands on the centre of the blue
 * background; without it the line was 2px, the div collapsed onto its
 * min-height and the icon rode 6px above centre.
 *
 * \param first  first box on the line
 * \param has_text_children  the inline container holds text somewhere
 * \param empty  set true if the line holds no in-flow content at all, in the
 *               CSS 2.1 9.4.2 sense: no text, no `<br>`, no atomic or replaced
 *               box, and no inline with a margin, border or padding. Such a
 *               line is a ZERO-height line box, whatever the line-height of
 *               the empty inlines on it.
 * \return true if the line takes the block's minimum line height
 */
/**
 * Is this line the whole visible content of a form control?
 *
 * An `<input>` with an empty value has one anonymous container holding one
 * zero-length text box, and it must still be a full line tall or the control
 * collapses -- that is what the gadget test here is for.
 *
 * It is NOT for a `<button>`, whose gadget wraps real markup: eBay's search
 * button is `<button class=gh-search-button><span class=gh-search-button__label>
 * Search</span></button>` with a `::after` overlay, so the button box holds the
 * label block AND a second container carrying only that out-of-flow pseudo.
 * Giving that second container the gadget strut made the button 17px of label
 * plus 17px of nothing; the button centres its content, so `Search` rode 8px
 * above the middle of the blue box.  Only a container that IS the control's
 * entire content stands in for the value.
 *
 * \param first  first box on the line
 * \return true if the line is a form control's value line
 */
static bool layout_line_is_gadget_value(const struct box *first)
{
	const struct box *container = first->parent;

	if (container->parent->gadget == NULL)
		return false;

	return container->prev == NULL && container->next == NULL;
}


static bool layout_line_needs_strut(const struct box *first,
		bool has_text_children, bool *empty)
{
	const struct box *d;
	bool replaced = false;
	bool inline_level = false;
	bool content = false;

	*empty = false;

	for (d = first; d != NULL; d = d->next) {
		if (d->type == BOX_TEXT) {
			*empty = false;
			return true;
		}

		if (d->type == BOX_BR) {
			/* Ends the line, and contributes nothing to it -- but
			 * a line between two `<br>`s is a line of text with
			 * nothing on it, so it is not an empty line box. */
			content = true;
			break;
		}

		/* An out-of-flow box is not on this line at all -- it is laid
		 * out by layout_absolute() against its own containing block --
		 * so it cannot be what makes the line need a strut. CSS 2.1
		 * 9.4.2: a line box with no text, no preserved white space and
		 * no in-flow content is a ZERO-height line box.
		 * tomshardware.com opens with
		 * `<noscript>...</noscript><a class=skip-to-main-content
		 * style="position:absolute">`, both inside one anonymous
		 * container: the absolute skip link counted as inline-level
		 * content and gave the page a 15px blank strip above the
		 * masthead. */
		if (d->style != NULL && lh__box_is_absolute(d))
			continue;

		switch (d->type) {
		case BOX_INLINE_BLOCK:
		case BOX_INLINE_FLEX:
		case BOX_INLINE_GRID:
		case BOX_INLINE:
			if (lh__box_is_replace(d)) {
				replaced = true;
				content = true;
			} else if (d->type != BOX_INLINE) {
				inline_level = true;
				content = true;
			} else if (layout_inline_has_mbp(d->style)) {
				/* An inline with an edge of its own is content:
				 * `<span style="margin:20px"></span>` alone in a
				 * div gives the div a full line box in every
				 * engine, an unstyled empty <span> gives none. */
				inline_level = true;
				content = true;
			}
			break;

		case BOX_INLINE_END:
			/* An inline's closing edge: the right padding, border
			 * and margin of a span whose content ended on an
			 * earlier line. Real edges are content; a bare closing
			 * edge is not. */
			if (layout_inline_has_mbp(d->style)) {
				inline_level = true;
				content = true;
			}
			break;

		default:
			break;
		}
	}

	*empty = (content == false);

	if (replaced)
		return false;

	if (inline_level)
		return true;

	return has_text_children;
}


static bool
layout_line_inner(struct box *first,
	    int *width,
	    int *y,
	    int cx,
	    int cy,
	    struct box *cont,
	    bool indent,
	    bool has_text_children,
	    html_content *content,
	    struct box **next_box)
{
	int height, used_height;
	int above, below, outer_height, ih, ia, strut_height;
	bool has_strut;
	enum css_vertical_align_e va;
	bool grows;
	int x0 = 0, line_x0;
	int x1 = *width;
	int indent_left = 0; /* negative `text-indent`, folded into *width */
	int x, h, x_previous;
	int fy = cy;
	struct box *left;
	struct box *right;
	struct box *b;
	struct box *split_box = 0;
	struct box *d;
	struct box *br_box = 0;
	bool move_y = false;
	bool place_below = false;
	bool line_empty = false;
	int space_before = 0, space_after = 0;
	unsigned int inline_count = 0;
	unsigned int i;
	/** First box of the run of no-wrap boxes the line currently ends in,
	 * and the x it started at; NULL once a breakable box is placed. */
	struct box *nowrap_start = NULL;
	int nowrap_start_x = 0;
	/** Last box placed that does offer a break opportunity, with the x and
	 * pending space that preceded it. */
	struct box *last_break_box = NULL;
	/* A nowrap overflow already broke the line at its last fitting
	 * opportunity (lh__last_fitting_break()); skip the split chain. */
	bool glued_run_split = false;
	int last_break_x = 0;
	int last_break_space_before = 0;
	unsigned int last_break_inline_count = 0;
	/** The last box pass 2 placed that carried content was an ATOMIC
	 * inline; the boundary to another atomic inline is then a break
	 * opportunity even with no whitespace between them. */
	bool prev_atomic = false;
	/** Was there a break opportunity immediately before `split_box`?
	 * Whitespace is one; so is a hyphen ending the box before it
	 * (lh__break_between_boxes()). */
	bool split_box_breakable = true;
	const struct gui_layout_table *font_func = content->font_func;
	plot_font_style_t fstyle;
	bool block_no_wrap;

	block_no_wrap = first->parent->parent->style != NULL &&
			(css_computed_white_space(
					first->parent->parent->style) ==
					CSS_WHITE_SPACE_NOWRAP ||
			 css_computed_white_space(
					first->parent->parent->style) ==
					CSS_WHITE_SPACE_PRE);

	NSLOG(layout, DEBUG,
	      "first %p, first->text '%.*s', width %i, y %i, cx %i, cy %i",
	      first,
	      (int)first->length,
	      first->text,
	      *width,
	      *y,
	      cx,
	      cy);

	/* find sides at top of line */
	x0 += cx;
	x1 += cx;
	find_sides(cont->float_children, cy, cy, &x0, &x1, &left, &right);
	x0 -= cx;
	x1 -= cx;

	if (indent)
		x0 += layout_text_indent(&content->unit_len_ctx,
				first->parent->parent->style, *width);

	if (x1 < x0)
		x1 = x0;

	/* get minimum line height from containing block.
	 * this is the line-height if there are text children and also in the
	 * case of an initially empty text input */
	has_strut = layout_line_needs_strut(first, has_text_children,
			&line_empty) || layout_line_is_gadget_value(first);
	if (has_strut)
		used_height = height = line_height(&content->unit_len_ctx,
				first->parent->parent->style);
	else
		/* inline containers with no text are usually for layout and
		 * look better with no minimum line-height */
		used_height = height = 0;

	/* Keep the strut for the baseline pass below: `height` is a scratch
	 * variable from here on -- pass 1 reuses it for whichever box it is
	 * looking at -- so by then it no longer holds the line-height. */
	strut_height = height;

	/* pass 1: find height of line assuming sides at top of line: loop
	 * body executed at least once
	 * keep in sync with the loop in layout_minmax_line() */

	NSLOG(layout, DEBUG,  "x0 %i, x1 %i, x1 - x0 %i", x0, x1, x1 - x0);


	for (x = 0, b = first;
			b != 0 && (x <= x1 - x0 ||
					lh__box_no_wrap(b, block_no_wrap));
			b = b->next) {
		int min_width, max_width, min_height, max_height;

		assert(lh__box_is_inline_content(b));

		NSLOG(layout, DEBUG,  "pass 1: b %p, x %i", b, x);

		if (b->type == BOX_BR)
			break;

		if (lh__box_is_float_box(b))
			continue;
		if ((b->type == BOX_INLINE_BLOCK ||
		     b->type == BOX_INLINE_FLEX ||
		     b->type == BOX_INLINE_GRID) &&
				(css_computed_position(b->style) ==
						CSS_POSITION_ABSOLUTE ||
				 css_computed_position(b->style) ==
						CSS_POSITION_FIXED))
			continue;

		assert(b->style != NULL);
		font_plot_style_from_css(&content->unit_len_ctx, b->style, &fstyle);

		x += space_after;

		if (b->type == BOX_INLINE_BLOCK ||
		    b->type == BOX_INLINE_FLEX ||
		    b->type == BOX_INLINE_GRID) {
			if (b->max_width != UNKNOWN_WIDTH)
				if (!layout_float(b, *width, content))
					return false;
			h = b->border[TOP].width + b->padding[TOP] + b->height +
					b->padding[BOTTOM] +
					b->border[BOTTOM].width;
			if (height < h)
				height = h;
			x += b->margin[LEFT] + b->border[LEFT].width +
					b->padding[LEFT] + b->width +
					b->padding[RIGHT] +
					b->border[RIGHT].width +
					b->margin[RIGHT];
			space_after = lh__space_after(b, &fstyle, font_func);
			continue;
		}

		if (b->type == BOX_INLINE) {
			/* calculate borders, margins, and padding */
			layout_find_dimensions(&content->unit_len_ctx,
					*width, -1, b, b->style, 0, 0, 0, 0,
					0, 0, b->margin, b->padding, b->border);
			for (i = 0; i != 4; i++)
				if (b->margin[i] == AUTO)
					b->margin[i] = 0;
			x += b->margin[LEFT] + b->border[LEFT].width +
					b->padding[LEFT];
			if (b->inline_end) {
				b->inline_end->margin[RIGHT] = b->margin[RIGHT];
				b->inline_end->padding[RIGHT] =
						b->padding[RIGHT];
				b->inline_end->border[RIGHT] =
						b->border[RIGHT];
			} else {
				x += b->padding[RIGHT] +
						b->border[RIGHT].width +
						b->margin[RIGHT];
			}
		} else if (b->type == BOX_INLINE_END) {
			b->width = 0;
			/* Nothing on the line yet: the space is leading
			 * whitespace and collapses away (see pass 2). */
			space_after = (x == 0) ? 0 :
					lh__space_after(b, &fstyle, font_func);

			x += b->padding[RIGHT] + b->border[RIGHT].width +
					b->margin[RIGHT];
			continue;
		}

		if (lh__box_is_replace(b) == false) {
			/* inline non-replaced, 10.3.1 and 10.6.1 */
			b->height = line_height(&content->unit_len_ctx,
					b->style ? b->style :
					b->parent->parent->style);

			/* text-emphasis marks (CSS Text Decoration 3 section
			 * 3.1.4) affect the line height as ruby text does:
			 * the marks are drawn at half the font size, so a
			 * text box carrying them is half an em taller. */
			if (b->type == BOX_TEXT && b->style != NULL)
				b->height += lh__emphasis_mark_height(
						&content->unit_len_ctx, b->style);

			/* ...unless it is a replaced ELEMENT whose resource
			 * has simply not arrived. `height` applies to those
			 * (CSS 2.1 10.6.2) and not to a real inline box, and
			 * "is this replaced" is a property of the element, not
			 * of whether its bytes are here yet -- lh__box_is_-
			 * object() answers the latter, which is what every
			 * other caller wants. An <img> styled `height: 10px`
			 * therefore reported the line's height until the
			 * picture landed, and for good if it never did:
			 * Acid3's test 72 reads exactly that back, and a page
			 * that reserves space for a slow image with CSS alone
			 * had its layout jump when the image arrived. */
			if ((b->flags & IS_REPLACED) && b->style != NULL) {
				css_fixed value = 0;
				css_unit unit = CSS_UNIT_PX;

				if (css_computed_height(b->style, &value,
						&unit) == CSS_HEIGHT_SET &&
						unit != CSS_UNIT_PCT) {
					b->height = FIXTOINT(
						css_unit_len2device_px(
							b->style,
							&content->unit_len_ctx,
							value, unit));
				}
			}

			if (height < b->height)
				height = b->height;

			if (!b->text) {
				b->width = 0;
				/* Same whitespace pass 2 honours below, and
				 * layout_minmax_line() counts: an empty
				 * inline hands the space that followed it to
				 * the next box. Dropping it here made this
				 * pass believe one more box fitted than
				 * pass 2 would place. */
				if (b->space != 0 && b->type == BOX_INLINE &&
						x != 0) {
					space_after = lh__space_after(b,
							&fstyle, font_func);
				} else {
					space_after = 0;
				}
				continue;
			}

			if (b->width == UNKNOWN_WIDTH) {
				/** \todo handle errors */

				/* If it's a select element, we must use the
				 * width of the widest option text */
				if (b->parent->parent->gadget &&
						b->parent->parent->gadget->type
						== GADGET_SELECT) {
					int opt_maxwidth = 0;
					struct form_option *o;

					for (o = b->parent->parent->gadget->
							data.select.items; o;
							o = o->next) {
						int opt_width;
						font_func->width(&fstyle,
								o->text,
								strlen(o->text),
								&opt_width);

						if (opt_maxwidth < opt_width)
							opt_maxwidth =opt_width;
					}
					b->width = opt_maxwidth;
					if (nsoption_bool(core_select_menu) &&
							form_control_is_listbox(
							b->parent->parent->gadget)
							== false)
						b->width += SCROLLBAR_WIDTH;
				} else {
					font_func->width(&fstyle, b->text,
							b->length, &b->width);
					b->flags |= MEASURED;
				}
			}

			/* If the current text has not been measured (i.e. its
			 * width was estimated after splitting), and it fits on
			 * the line, measure it properly, so next box is placed
			 * correctly. */
			if (b->text && (x + b->width < x1 - x0) &&
					!(b->flags & MEASURED) &&
					b->next) {
				font_func->width(&fstyle, b->text,
						 b->length, &b->width);
				b->flags |= MEASURED;
			}

			x += b->width;
			space_after = lh__space_after(b, &fstyle, font_func);
			continue;
		}

		space_after = lh__space_after(b, &fstyle, font_func);

		/* inline replaced, 10.3.2 and 10.6.2 */
		assert(b->style);

		layout_find_dimensions(&content->unit_len_ctx,
				*width, -1, b, b->style,
				&b->width, &b->height,
				&max_width, &min_width,
				&max_height, &min_height,
				NULL, NULL, NULL);

		if (b->object && !(b->flags & REPLACE_DIM)) {
			layout_get_object_dimensions(b, &b->width, &b->height,
					min_width, max_width,
					min_height, max_height,
					*width);
		} else if (b->flags & REPLACE_DIM) {
			if (layout_box_is_canvas(b)) {
				layout_canvas_dimensions(b,
						&b->width, &b->height,
						min_width, max_width,
						min_height, max_height);
			} else {
				/* dims known up-front, but min/max apply */
				layout_clamp_given_dimensions(
						&b->width, &b->height,
						min_width, max_width,
						min_height, max_height);
			}
		} else if (b->flags & IFRAME) {
			/* TODO: should we look at the content dimensions? */
			if (b->width == AUTO)
				b->width = 400;
			if (b->height == AUTO)
				b->height = 300;

			/* We reformat the iframe browser window to new
			 * dimensions in pass 2 */
		} else {
			/* form control with no object */
			if (b->width == AUTO)
				b->width = nscss_px_trunc(css_unit_len2device_px(
						b->style,
						&content->unit_len_ctx, INTTOFIX(1),
						CSS_UNIT_EM));
			if (b->height == AUTO)
				b->height = nscss_px_trunc(css_unit_len2device_px(
						b->style,
						&content->unit_len_ctx, INTTOFIX(1),
						CSS_UNIT_EM));
		}

		/* Reformat object to new box size */
		if (b->object && content_can_reformat(b->object) &&
				b->width !=
				content_get_available_width(b->object)) {
			css_fixed value = 0;
			css_unit unit = CSS_UNIT_PX;
			enum css_height_e htype = css_computed_height(b->style,
					&value, &unit);
			uint64_t prof_t0 = nsk_prof_begin();

			content_reformat(b->object, false, b->width, b->height);
			nsk_prof_end(NSK_PROF_RFL_OBJECT, prof_t0);

			/* A content with no intrinsic dimensions reports a
			 * RATIO, not a size: an <svg> carrying only a viewBox
			 * always answers with the normalised viewBox numbers
			 * whatever box it was reformatted into. Taking that as
			 * the used height throws away the height
			 * layout_get_object_dimensions() just derived from the
			 * resolved width. washingtonpost.com's lazy-load
			 * placeholders are `<svg viewBox="0 0 496 331">`: the
			 * card art came out 496x200 instead of 496x331,
			 * flattening every image well on the front page. */
			/* ...and what it reports is the INTRINSIC height, not
			 * the used one. Assigning it verbatim throws the
			 * ratio away just as surely whenever the author gave a
			 * width: photopea.com's sidebar icons are
			 * `<img width:22px; height:auto>` over a 490x490 SVG,
			 * so the box laid out 22 wide and 490 TALL and the ten
			 * icons below it were pushed off the panel. Follow the
			 * resolved width down the content's ratio instead --
			 * which is the same number for a content whose
			 * reformat really did resize it (iw == b->width).
			 *
			 * This is not a first-layout wrinkle that settles: the
			 * guard above only reformats when the box width
			 * differs from the object's available width, and that
			 * is permanently true for an SVG shared by two boxes
			 * of different sizes -- the same icon sits in the
			 * page's "Open From Computer" button at 20px, so each
			 * one re-reformatted the shared content away from the
			 * other's width on every single layout. */
			if (htype == CSS_HEIGHT_AUTO &&
					!content_get_no_intrinsic_dims(
						b->object)) {
				int iw = content_get_width(b->object);
				int ih = content_get_height(b->object);

				if (iw > 0) {
					b->height = (int) (((int64_t)
							b->width * ih) / iw);
				} else {
					b->height = ih;
				}
			}
		}

		if (height < b->height)
			height = b->height;

		x += b->width;
	}

	/* find new sides using this height */
	x0 = cx;
	x1 = cx + *width;
	find_sides(cont->float_children, cy, cy + height, &x0, &x1,
			&left, &right);
	x0 -= cx;
	x1 -= cx;

	if (indent)
		x0 += layout_text_indent(&content->unit_len_ctx,
				first->parent->parent->style, *width);

	/* Every box on the line is finally shifted by x0, so a negative
	 * `text-indent` -- the `-9999px` idiom that hides a link's text behind
	 * a background icon -- moves the content off to the left. The width we
	 * report below is measured from 0, so without folding that shift back
	 * in the anonymous container claims the text's width at the line's
	 * origin, and the phantom box propagates up as scrollable overflow.
	 * Only a negative x0 counts: a positive one is a float inset, which
	 * really does sit inside the container. */
	indent_left = (x0 < 0) ? x0 : 0;

	if (x1 < x0)
		x1 = x0;

	space_after = space_before = 0;

	/* pass 2: place boxes in line: loop body executed at least once */

	NSLOG(layout, DEBUG,  "x0 %i, x1 %i, x1 - x0 %i", x0, x1, x1 - x0);

	/* The nowrap tail must stop wherever pass 1 stopped: the two loops
	 * accumulate x slightly differently, and a box pass 1 never measured
	 * still carries UNKNOWN_WIDTH, which the assert below would trip on.
	 * Out-of-flow inline-blocks never get measured (pass 1 skips them)
	 * but their branch below doesn't need a width either. */
	for (x = x_previous = 0, b = first;
			b && (x <= x1 - x0 ||
				(lh__box_no_wrap(b, block_no_wrap) &&
				 (lh__box_is_inline_flow(b) == false ||
				  b->width != UNKNOWN_WIDTH ||
				  ((b->type == BOX_INLINE_BLOCK ||
				    b->type == BOX_INLINE_FLEX ||
				    b->type == BOX_INLINE_GRID) &&
				   (css_computed_position(b->style) ==
						CSS_POSITION_ABSOLUTE ||
				    css_computed_position(b->style) ==
						CSS_POSITION_FIXED)))));
			b = b->next) {

		NSLOG(layout, DEBUG,  "pass 2: b %p, x %i", b, x);

		if ((b->type == BOX_INLINE_BLOCK ||
		     b->type == BOX_INLINE_FLEX ||
		     b->type == BOX_INLINE_GRID) &&
				(css_computed_position(b->style) ==
						CSS_POSITION_ABSOLUTE ||
				 css_computed_position(b->style) ==
						CSS_POSITION_FIXED)) {
			struct box *f;

			/* Whitespace that ends a line collapses away, and an
			 * out-of-flow box does not keep it alive: its static
			 * position sits at the end of the content proper, not
			 * a space further on. Only count the pending space if
			 * in-flow content still follows.
			 *
			 * apple.com's footer marks its legal links off with
			 * `li::after{position:absolute;width:1px}` and no
			 * offsets, so the pipe is placed purely by static
			 * position. The newline between `</a>` and `</li>`
			 * pushed it 3px past the link's padding edge, making
			 * the gap left of each pipe visibly wider than the
			 * gap right of it. */
			for (f = b->next; f != NULL; f = f->next) {
				if (f->type == BOX_BR)
					break;
				if (f->type == BOX_INLINE_END)
					continue;
				if (f->style != NULL &&
				    (css_computed_position(f->style) ==
						CSS_POSITION_ABSOLUTE ||
				     css_computed_position(f->style) ==
						CSS_POSITION_FIXED))
					continue;
				break;
			}

			b->x = x;
			if (f != NULL && f->type != BOX_BR)
				b->x += space_after;

		} else if (lh__box_is_inline_flow(b)) {
			/* Name the box before the assert kills the process:
			 * an UNKNOWN width here means the minmax pass never
			 * visited this box, and WHICH box is the entire
			 * question (Sheets died here after a body reconvert,
			 * ~10 minutes into a load, with nothing else to go
			 * on). */
			if (b->width == UNKNOWN_WIDTH) {
				char lb[220];

				snprintf(lb, sizeof(lb),
					 "LINEUNK b=%p type=%d flags=%x "
					 "par=%p/t%d parmin=%d gpar=%p/t%d "
					 "gparmin=%d cls=%.60s\n",
					 (void *) b, (int) b->type,
					 (unsigned) b->flags,
					 (void *) b->parent,
					 b->parent ? (int) b->parent->type : -1,
					 b->parent ? b->parent->min_width : -2,
					 (void *) (b->parent ?
						   b->parent->parent : NULL),
					 (b->parent && b->parent->parent) ?
						(int) b->parent->parent->type :
						-1,
					 (b->parent && b->parent->parent) ?
						b->parent->parent->min_width :
						-2,
					 (b->style != NULL &&
					  b->node != NULL) ? "boxed-node" :
						"no-node");
				nsk_log(lb);
				/* Degrade instead of dying: a mis-sized box
				 * until the next reformat beats taking the
				 * whole browser down ten minutes into a
				 * session. The LINEUNK line above keeps the
				 * canary loud in the log. */
				b->width = 0;
			}

			x_previous = x;
			x += space_after;
			b->x = x;

			if ((b->type == BOX_INLINE && !b->inline_end) ||
					b->type == BOX_INLINE_BLOCK ||
					b->type == BOX_INLINE_FLEX ||
					b->type == BOX_INLINE_GRID) {
				b->x += b->margin[LEFT] + b->border[LEFT].width;
				x = b->x + b->padding[LEFT] + b->width +
						b->padding[RIGHT] +
						b->border[RIGHT].width +
						b->margin[RIGHT];
			} else if (b->type == BOX_INLINE) {
				b->x += b->margin[LEFT] + b->border[LEFT].width;
				x = b->x + b->padding[LEFT] + b->width;
			} else if (b->type == BOX_INLINE_END) {
				b->height = b->inline_end->height;
				x += b->padding[RIGHT] +
						b->border[RIGHT].width +
						b->margin[RIGHT];
			} else {
				x += b->width;
			}

			space_before = space_after;
			/* An empty inline start box at the start of a line
			 * carries leading collapsible whitespace, which CSS
			 * drops.  Pass 1 and layout_minmax_line() ignore it
			 * already, so honouring it here made the line need one
			 * space more than the shrink-to-fit width it had been
			 * given -- habr.com's
			 * `<a><time> Aug 2 at 16:10</time></a>` byline got a
			 * 3px indent and wrapped after "at". */
			/* ...and the same for the END of an empty inline:
			 * `<li> <span> </span> text` hands the space before
			 * "text" to the span's end box, which also sits at x 0
			 * (WPT css1/c16-descendant-001: the li's text one space
			 * to the right of the paragraph's). */
			if (b->space != 0 && b->style != NULL &&
					!(x == 0 && b->width == 0 &&
					  (b->type == BOX_INLINE ||
					   b->type == BOX_INLINE_END) &&
					  b->text == NULL)) {
				font_plot_style_from_css(
						&content->unit_len_ctx,
						b->style, &fstyle);
				space_after = lh__space_after(b, &fstyle,
						font_func);
			} else {
				space_after = 0;
			}
			/* Remember where the trailing run of unbreakable boxes
			 * began: if the line overflows inside it, that is the
			 * point to break at, since the run itself offers no
			 * break opportunity. */
			if (lh__box_no_wrap(b, block_no_wrap)) {
				if (nowrap_start == NULL) {
					nowrap_start = b;
					nowrap_start_x = x_previous;
				}
			} else {
				nowrap_start = NULL;
				/* A line may only begin at b if something
				 * offers a break there: collapsible whitespace
				 * before it, or the start of the line itself.
				 * The boundary between two inline boxes is not
				 * a break opportunity on its own -- </span>
				 * followed immediately by text is one word.
				 *
				 * Two adjacent ATOMIC inlines are the
				 * exception (lh__box_is_atomic_inline()): each
				 * is its own object, so the boundary between
				 * them breaks whether or not markup put
				 * whitespace there.  discord.com builds its
				 * "always have something to do together"
				 * character out of `<img class=characters-bot
				 * ><img class=characters-top>` with no space
				 * between the tags, inside a `max-width:50%`
				 * box exactly one image wide: the two halves
				 * stack, torso over legs.  Kept on one line
				 * they sat side by side, the woman dropped to
				 * the baseline of the taller half, and her
				 * legs were painted over the two men beside
				 * her. */
				if (space_before != 0 || inline_count == 0 ||
						(prev_atomic &&
						 lh__box_is_atomic_inline(b)) ||
						lh__break_between_boxes(
							split_box, b)) {
					last_break_box = b;
					last_break_x = x_previous;
					last_break_space_before = space_before;
					last_break_inline_count =
							inline_count + 1;
				}
			}

			/* An inline's own start/end marker carries no content,
			 * so it does not separate the atomic inlines around
			 * it: `<a><img></a><a><img></a>` still breaks between
			 * the two images. */
			if (lh__box_is_atomic_inline(b))
				prev_atomic = true;
			else if (b->type != BOX_INLINE_END &&
					!(b->type == BOX_INLINE &&
					  b->text == NULL))
				prev_atomic = false;

			/* `split_box` is still the PREVIOUS content box here,
			 * which is exactly what the boundary test needs. */
			split_box_breakable = (space_before != 0) ||
					lh__break_between_boxes(split_box, b);

			split_box = b;
			move_y = true;
			inline_count++;
		} else if (b->type == BOX_BR) {
			b->x = x;
			b->width = 0;
			br_box = b;
			b = b->next;
			split_box = 0;
			move_y = true;
			break;

		} else {
			/* float */
			NSLOG(layout, DEBUG,  "float %p", b);

			d = b->children;
			d->float_children = 0;
			d->cached_place_below_level = 0;
			b->float_container = d->float_container = cont;

			/* A caption wrapper shrink-wraps to the table as laid
			 * out, not to its max-content: en.wikipedia's infobox
			 * is `width:22em`, but its max-content (the RFC list
			 * on one line) left the float twice as wide, the
			 * table at its left and dead space to the right. Lay
			 * the table out once here to learn its real width. */
			if (layout_float_caption_wrap(d)) {
				struct box *t = d->last;
				int tw;

				if (!layout_float(t, *width, content))
					return false;
				tw = t->margin[LEFT] + t->border[LEFT].width +
						t->padding[LEFT] + t->width +
						t->padding[RIGHT] +
						t->border[RIGHT].width +
						t->margin[RIGHT];
				if (tw > 0)
					d->min_width = d->max_width = tw;
			}

			if (!layout_float(d, *width, content))
				return false;

			NSLOG(layout, DEBUG,
			      "%p : %d %d",
			      d,
			      d->margin[TOP],
			      d->border[TOP].width);

			d->x = d->margin[LEFT] + d->border[LEFT].width;
			d->y = d->margin[TOP] + d->border[TOP].width;
			b->width = d->margin[LEFT] + d->border[LEFT].width +
					d->padding[LEFT] + d->width +
					d->padding[RIGHT] +
					d->border[RIGHT].width +
					d->margin[RIGHT];
			b->height = d->margin[TOP] + d->border[TOP].width +
					d->padding[TOP] + d->height +
					d->padding[BOTTOM] +
					d->border[BOTTOM].width +
					d->margin[BOTTOM];

			if (b->width > (x1 - x0) - x)
				place_below = true;
			if (d->style && (css_computed_clear(d->style) ==
						CSS_CLEAR_NONE ||
					(css_computed_clear(d->style) ==
						CSS_CLEAR_LEFT && left == 0) ||
					(css_computed_clear(d->style) ==
						CSS_CLEAR_RIGHT &&
						right == 0) ||
					(css_computed_clear(d->style) ==
						CSS_CLEAR_BOTH &&
						left == 0 && right == 0)) &&
					(!place_below ||
					(left == 0 && right == 0 && x == 0)) &&
					cy >= cont->clear_level &&
					cy >= cont->cached_place_below_level) {
				/* + not cleared or,
				 *   cleared and there are no floats to clear
				 * + fits without needing to be placed below or,
				 *   this line is empty with no floats
				 * + current y, cy, is below the clear level
				 *
				 * Float affects current line */
				if (b->type == BOX_FLOAT_LEFT) {
					b->x = cx + x0;
					if (b->width > 0)
						x0 += b->width;
					left = b;
				} else {
					b->x = cx + x1 - b->width;
					if (b->width > 0)
						x1 -= b->width;
					right = b;
				}
				b->y = cy;
			} else {
				/* cleared or doesn't fit on line */
				/* place below into next available space */
				int fcy = (cy > cont->clear_level) ? cy :
						cont->clear_level;
				fcy = (fcy > cont->cached_place_below_level) ?
						fcy :
						cont->cached_place_below_level;
				fy = (fy > fcy) ? fy : fcy;
				fy = (fy == cy) ? fy + height : fy;

				place_float_below(b, *width, cx, fy, cont);
				fy = b->y;
				if (d->style && (
						(css_computed_clear(d->style) ==
						CSS_CLEAR_LEFT && left != 0) ||
						(css_computed_clear(d->style) ==
						CSS_CLEAR_RIGHT &&
						right != 0) ||
						(css_computed_clear(d->style) ==
						CSS_CLEAR_BOTH &&
						(left != 0 || right != 0)))) {
					/* to be cleared below existing
					 * floats */
					if (b->type == BOX_FLOAT_LEFT)
						b->x = cx;
					else
						b->x = cx + *width - b->width;

					fcy = layout_clear(cont->float_children,
						css_computed_clear(d->style));
					if (fcy > cont->clear_level)
						cont->clear_level = fcy;
					if (b->y < fcy)
						b->y = fcy;
				}
				if (b->type == BOX_FLOAT_LEFT)
					left = b;
				else
					right = b;
			}
			add_float_to_container(cont, b);

			split_box = 0;
		}
	}

	/* A line that overflowed on a nowrap box: break at the last real
	 * opportunity that fits (lh__last_fitting_break()), inside a text box
	 * or at a box boundary with a break before it. Only when the line has
	 * none do the single-rewind heuristics below, and the float handling
	 * of the split chain, get a say. */
	if (x1 - x0 < x && split_box &&
			lh__box_no_wrap(split_box, block_no_wrap)) {
		size_t gsplit = 0;
		int gw = 0, gend = 0;
		struct box *g = lh__last_fitting_break(content, first,
				split_box, x1 - x0, block_no_wrap, &fstyle,
				&gsplit, &gw, &gend);

		if (g != NULL && gsplit > 0) {
			if (!layout_text_box_split(content, &fstyle, g,
					gsplit, gw))
				return false;
			b = g->next;
			x = g->x + gw;
			move_y = true;
			glued_run_split = true;
			NSLOG(layout, DEBUG, "nowrap overflow: split in %p", g);
		} else if (g != NULL) {
			b = g;
			x = gend;
			move_y = true;
			glued_run_split = true;
			NSLOG(layout, DEBUG, "nowrap overflow: break before %p", g);
		}
	}

	/* The line may only have run past its width because pass 2 keeps
	 * placing boxes while they are unbreakable: the overflow can have
	 * started in the breakable content BEFORE the run, whose split point
	 * was then never considered.  Rewind to that box and let the normal
	 * splitting below deal with it -- this is the card paragraph on
	 * lahuel.neocities.org, where a 992px text run in a 448px card was
	 * left whole because the `^` chip after it happened to be nowrap. */
	if (!glued_run_split && x1 - x0 < x && split_box &&
			lh__box_no_wrap(split_box, block_no_wrap) &&
			(nowrap_start == NULL || nowrap_start_x > x1 - x0) &&
			last_break_box != NULL) {
		split_box = last_break_box;
		x_previous = last_break_x;
		space_before = last_break_space_before;
		/* The boxes after it are no longer part of this line, and the
		 * count decides whether an unsplittable first word is forced
		 * in or left for the next line -- leaving it stale would send
		 * a line that begins with such a word round for ever. */
		inline_count = last_break_inline_count;
	}

	if (!glued_run_split && x1 - x0 < x && split_box &&
			lh__box_no_wrap(split_box, block_no_wrap) &&
			nowrap_start != NULL && nowrap_start_x > 0) {
		/* The line overflowed inside an unbreakable run -- a
		 * `white-space: nowrap` inline such as the <kbd>/<code> chip
		 * every docs page puts mid-sentence.  Nothing inside the run
		 * may be broken, but the content BEFORE it was breakable, so
		 * the whole run moves to the next line.
		 *
		 * Previously the overflow was simply left alone, because the
		 * test above rejected a no-wrap split_box outright: one such
		 * chip made the entire line it sat on ignore the container's
		 * width, and lahuel.neocities.org's paragraphs ran a couple of
		 * hundred pixels past their card.
		 *
		 * nowrap_start_x > 0 means real content precedes the run. A
		 * run that starts the line has nowhere to move to and still
		 * has to be forced in, which is what the branches below do. */
		x = nowrap_start_x;
		b = nowrap_start;
		move_y = true;

		NSLOG(layout, DEBUG, "breaking before nowrap run %p", b);

	} else if (!glued_run_split && x1 - x0 < x && split_box &&
			!lh__box_no_wrap(split_box, block_no_wrap)) {
		/* the last box went over the end */
		size_t split = 0;
		int w;
		bool at_line_start;
		struct box *glued = NULL;

		x = x_previous;

		/* Nothing before the overflowing box takes up any width: it is
		 * the first thing on the line, or only zero-width inline edges
		 * precede it -- an <a>'s own start marker, a </span>.  Beside a
		 * float that leaves no room, such a line has to move below the
		 * float; there is no earlier break to rewind to, and forcing
		 * the word in makes it spill out of the container.
		 *
		 * osnews.com floats its `article header` full width, so the
		 * paragraph under it overlaps the float. Its first box is the
		 * <a> that opens "Speaking of NetBSD", which counts as content
		 * without occupying a pixel, so `inline_count` reached 2 and
		 * the rewind path below forced each line in at the float's
		 * right edge: the intro ran off the article, one word per
		 * line, level with the headline. */
		at_line_start = (inline_count == 1) || (x + space_before == 0);

		if ((split_box->type == BOX_INLINE ||
		     split_box->type == BOX_TEXT) &&
		    !split_box->object &&
		    !(split_box->flags & REPLACE_DIM) &&
		    !(split_box->flags & IFRAME) &&
		    !split_box->gadget && split_box->text) {

			font_plot_style_from_css(&content->unit_len_ctx,
					split_box->style, &fstyle);
			/** \todo handle errors */
			lh__find_split(content, &fstyle, split_box,
					x1 - x0 - x - space_before,
					&split, &w);
		}

		/* split == 0 implies that text can't be split */

		if (split == 0)
			w = split_box->width;

		/* The branches below all ask the same question: does the piece
		 * the split point cuts off still fit in what is left of the
		 * line? That is `w <= x1 - x0 - x - space_before`, i.e. the
		 * comparisons read `x1 - x0 < x + space_before + w`. They used
		 * to read `<=`, which calls a piece that fills the line EXACTLY
		 * a piece that does not fit -- and the fallout is not a one-off
		 * pixel, because "does not fit" sends the line down the
		 * force-it-in / rewind-to-the-last-break paths instead of the
		 * ordinary split at the end.
		 *
		 * redhat.com's third front-page card is the case in point. Its
		 * <h3> is 213px wide and "Meet Red Hat Ansible" measures 213 to
		 * the space before "Automation". The rewind branch then took
		 * over, found the last break opportunity was the <a> that opens
		 * the line, and -- a rewind target that already starts the line
		 * being no break at all -- forced the whole 451px text box in
		 * unsplit. The heading ran off the right of the card in one
		 * line while its two neighbours, whose splits happened to land
		 * a few pixels short, wrapped correctly. */

		NSLOG(layout, DEBUG,
		      "splitting: split_box %p \"%.*s\", spilt %"PRIsizet
		      ", w %i, left %p, right %p, inline_count %u",
		      split_box,
		      (int)split_box->length,
		      split_box->text,
		      split,
		      w,
		      left,
		      right,
		      inline_count);

		if ((split == 0 || x1 - x0 < x + space_before + w) &&
				!left && !right && inline_count == 1) {
			/* first word of box doesn't fit, but no floats and
			 * first box on line so force in */
			if (split == 0 || split == split_box->length) {
				/* only one word in this box, or not text
				 * or white-space:nowrap */
				size_t co = 0;
				int ax = 0;
				int avail = x1 - x0 - x - space_before;

				/* overflow-wrap: an unbreakable word wider than
				 * the whole line would stretch the block /
				 * overflow. Break inside it at the character
				 * level so the line stays within bounds. */
				if ((split == 0 || split == split_box->length) &&
					    avail > 0 &&
				    (split_box->type == BOX_INLINE ||
				     split_box->type == BOX_TEXT) &&
				    split_box->text && !split_box->object &&
				    !(split_box->flags & REPLACE_DIM) &&
				    !(split_box->flags & IFRAME) &&
				    !split_box->gadget &&
				    (css_computed_overflow_wrap(
						split_box->style)
						!= CSS_OVERFLOW_WRAP_NORMAL ||
				     lh__box_break_anywhere(split_box))) {
					lh__fit_chars(font_func, &fstyle,
							split_box->text,
							split_box->length,
							avail, &co, &ax);
				}

				if (co > 0 && co < split_box->length) {
					if (!layout_text_box_split(content,
							&fstyle, split_box,
							co, ax))
						return false;
					w = ax;
				}
				b = split_box->next;
			} else {
				/* cut off first word for this line -- unless the
				 * word alone is wider than the line and
				 * overflow-wrap lets it break. That is the one
				 * case overflow-wrap exists for: at the start of
				 * a line nothing earlier can take the break, so
				 * the word is cut at the last character that
				 * fits. The branch above handles a word that is
				 * alone in its box; this is the same word with
				 * more text after it (`supercalifragilistic...
				 * word2 word3`), which used to go in whole. */
				size_t cut = split;
				int cw = w;
				int avail = x1 - x0 - x - space_before;

				if (w > avail && avail > 0 &&
				    split_box->style != NULL &&
				    css_computed_overflow_wrap(
						split_box->style) !=
						CSS_OVERFLOW_WRAP_NORMAL) {
					size_t co = 0;
					int ax = 0;

					lh__fit_chars(font_func, &fstyle,
							split_box->text, split,
							avail, &co, &ax);
					if (co > 0 && co < split) {
						cut = co;
						cw = ax;
					}
				}

				if (!layout_text_box_split(content, &fstyle,
						split_box, cut, cw))
					return false;
				w = cw;
				b = split_box->next;
			}
			x += space_before + w;

			NSLOG(layout, DEBUG,  "forcing");

		} else if ((split == 0 || x1 - x0 < x + space_before + w) &&
				at_line_start && (left || right)) {
			/* first word of first box doesn't fit, but a float is
			 * taking some of the width so move below it */
			used_height = 0;
			if (left) {

				NSLOG(layout, DEBUG,
				      "cy %i, left->y %i, left->height %i",
				      cy,
				      left->y,
				      left->height);

				used_height = left->y + left->height - cy + 1;

				NSLOG(layout, DEBUG,  "used_height %i",
				      used_height);

			}
			if (right && used_height <
					right->y + right->height - cy + 1)
				used_height = right->y + right->height - cy + 1;

			if (used_height < 0)
				used_height = 0;

			b = split_box;

			NSLOG(layout, DEBUG,  "moving below float");

		} else if ((split == 0 || x1 - x0 < x + space_before + w) &&
				split_box->type == BOX_INLINE_END) {
			/* An inline's closing edge (its right padding/border/
			 * margin) has no break opportunity before it: it must
			 * stay glued to the content it closes.  Left for the
			 * next line it opens a bogus second line -- a 14px
			 * FontAwesome glyph plus `.icon:before`'s 2px
			 * padding-right inside `.fa-fw{width:18px}` doubled
			 * the board.kolibrios.org search bar's height.  Keep
			 * it on this line and let the padding overflow. */
			b = split_box->next;
			x += space_before + split_box->padding[RIGHT] +
					split_box->border[RIGHT].width +
					split_box->margin[RIGHT];

			NSLOG(layout, DEBUG,  "forcing inline end");

		} else if ((split == 0 || x1 - x0 < x + space_before + w) &&
				!split_box_breakable && inline_count > 1 &&
				last_break_box != NULL &&
				last_break_box != split_box &&
				(glued = lh__split_in_glued_run(content,
						split_box, last_break_box,
						x1 - x0, block_no_wrap, &fstyle,
						&split, &w)) != NULL) {
			/* The run has no break between its boxes but one inside
			 * a box: cut there, and the rest of the run -- the
			 * overflowing box with it -- starts the next line.  See
			 * lh__split_in_glued_run(). */
			if (!layout_text_box_split(content, &fstyle, glued,
					split, w))
				return false;
			b = glued->next;
			x = glued->x + w;

			NSLOG(layout, DEBUG,  "split inside glued run");

		} else if ((split == 0 || x1 - x0 < x + space_before + w) &&
				!split_box_breakable && inline_count > 1 &&
				last_break_box != NULL &&
				last_break_box != split_box) {
			struct box *overflow_box = split_box;
			int overflow_x = x;
			int overflow_space = space_before;
			unsigned int overflow_count = inline_count;

			/* Nothing offers a break immediately before split_box
			 * -- no whitespace precedes it, so it and what comes
			 * before it are one word -- and its first word does
			 * not fit.  Leaving it for the next line invents a
			 * break where CSS has none: facebook.com's
			 * "Explore the things you love." puts the full stop
			 * after a </span>, and it was dropped onto a line of
			 * its own.  Rewind to the last real opportunity and
			 * break there instead. */
			split_box = last_break_box;
			x = last_break_x;
			space_before = last_break_space_before;
			inline_count = last_break_inline_count;

			split = 0;
			w = split_box->width;
			if ((split_box->type == BOX_INLINE ||
			     split_box->type == BOX_TEXT) &&
			    !split_box->object &&
			    !(split_box->flags & REPLACE_DIM) &&
			    !(split_box->flags & IFRAME) &&
			    !split_box->gadget && split_box->text) {
				font_plot_style_from_css(
						&content->unit_len_ctx,
						split_box->style, &fstyle);
				lh__find_split(content, &fstyle, split_box,
						x1 - x0 - x - space_before,
						&split, &w);
			}

			/* split == length is lh__find_split()'s "no break point
			 * in here at all" (see its note), and fitting such a
			 * box whole would end the line immediately AFTER it --
			 * which is the very boundary we rewound past, because
			 * everything from last_break_box to the overflowing
			 * box is one word.  So that counts as "cannot split"
			 * too, and the box goes to the next line entire.
			 *
			 * airbnb's price dialog animates its heading by
			 * rendering one copy per letter with that letter in a
			 * <span>.  In the copy that highlights the `r` of
			 * "trip", the word is three boxes -- `t`, <span>`r`,
			 * `ip,` -- and `t` alone still fitted at the end of
			 * the line: the rewind put it there and started the
			 * next line at `r`.  Stacked with the 57 copies that
			 * wrap "trip," whole, that drew as `tr ip`. */
			if (split == 0 || split == split_box->length ||
					x1 - x0 < x + space_before + w) {
				/* The rewound box has to start the next line
				 * -- unless it already starts this one, in
				 * which case the line would consume nothing
				 * and layout would never advance.  Then there
				 * is no legal break anywhere: force the
				 * overflowing box in and let it spill. */
				w = split_box->width;
				if (split_box == first) {
					split_box = overflow_box;
					x = overflow_x;
					space_before = overflow_space;
					inline_count = overflow_count;
					b = split_box->next;
					x += space_before + split_box->width;
				} else {
					b = split_box;
				}
			} else {
				if (split != split_box->length &&
						!layout_text_box_split(content,
							&fstyle, split_box,
							split, w))
					return false;
				b = split_box->next;
				x += space_before + w;
			}

			NSLOG(layout, DEBUG,  "rewound to last break box");

		} else if (split == 0 || x1 - x0 < x + space_before + w) {
			/* first word of box doesn't fit so leave box for next
			 * line */
			b = split_box;

			NSLOG(layout, DEBUG,  "leaving for next line");

		} else {
			/* fit as many words as possible */
			assert(split != 0);

			NSLOG(layout, DEBUG,
			      "'%.*s' %i %"PRIsizet" %i",
			      (int)split_box->length, split_box->text,
			      x1 - x0, split, w);

			if (split != split_box->length) {
				if (!layout_text_box_split(content, &fstyle,
						split_box, split, w))
					return false;
				b = split_box->next;
			}
			x += space_before + w;

			NSLOG(layout, DEBUG,  "fitting words");

		}
		move_y = true;
	}

	/* set positions */
	line_x0 = x0;
	switch (css_computed_text_align(first->parent->parent->style)) {
	case CSS_TEXT_ALIGN_RIGHT:
	case CSS_TEXT_ALIGN_LIBCSS_RIGHT:
		x0 = x1 - x;
		break;
	case CSS_TEXT_ALIGN_CENTER:
	case CSS_TEXT_ALIGN_LIBCSS_CENTER:
		x0 = (x0 + (x1 - x)) / 2;
		break;
	case CSS_TEXT_ALIGN_LEFT:
	case CSS_TEXT_ALIGN_LIBCSS_LEFT:
	case CSS_TEXT_ALIGN_JUSTIFY:
		/* leave on left */
		break;
	case CSS_TEXT_ALIGN_DEFAULT:
		/* None; consider text direction */
		switch (css_computed_direction(first->parent->parent->style)) {
		case CSS_DIRECTION_LTR:
			/* leave on left */
			break;
		case CSS_DIRECTION_RTL:
			x0 = x1 - x;
			break;
		}
		break;
	case CSS_TEXT_ALIGN_END:
		/* `start`'s mirror: the far edge for this direction. */
		switch (css_computed_direction(first->parent->parent->style)) {
		case CSS_DIRECTION_RTL:
			/* leave on left */
			break;
		default:
			x0 = x1 - x;
			break;
		}
		break;
	}

	/* A line wider than its box is start-aligned whatever text-align
	 * says (CSS Text 3 7.1; Blink: "wide lines spill out of the block
	 * based off direction"). Centring it instead pushes the overflow
	 * out of BOTH edges: reCAPTCHA's 3x3 tiles are a 300%-wide <img>
	 * in a 126px `text-align:center` wrapper, and every tile slid left
	 * by 126px -- eight of nine showed nothing. */
	if (x > x1 - line_x0) {
		if (css_computed_direction(first->parent->parent->style) ==
				CSS_DIRECTION_RTL)
			x0 = x1 - x;
		else
			x0 = line_x0;
	}

	for (d = first; d != b; d = d->next) {
		d->flags &= ~NEW_LINE;

		if ((d->type == BOX_INLINE_BLOCK ||
				d->type == BOX_INLINE_FLEX ||
				d->type == BOX_INLINE_GRID) &&
				(css_computed_position(d->style) ==
						CSS_POSITION_ABSOLUTE ||
				 css_computed_position(d->style) ==
						CSS_POSITION_FIXED)) {
			/* positioned inline-blocks:
			 * set static position (x,y) only, rest of positioning
			 * is handled later */
			d->x += x0;
			d->y = *y;
			continue;
		} else if ((d->type == BOX_INLINE &&
				lh__box_is_replace(d) == false) ||
				d->type == BOX_BR ||
				d->type == BOX_TEXT ||
				d->type == BOX_INLINE_END) {
			/* regular (non-replaced) inlines */
			d->x += x0;
			d->y = *y - d->padding[TOP];

			if (d->type == BOX_TEXT && d->height > used_height) {
				/* text */
				used_height = d->height;
			}
		} else if ((d->type == BOX_INLINE) ||
				d->type == BOX_INLINE_BLOCK ||
				d->type == BOX_INLINE_FLEX ||
				d->type == BOX_INLINE_GRID) {
			/* replaced inlines, inline-blocks and inline-flex.
			 *
			 * BOX_INLINE_FLEX used to fall through every branch
			 * here: passes 1 and 2 sized and x-positioned it, but
			 * it never got a y and never contributed to the line's
			 * used height, so a line holding one collapsed to 0
			 * and the box overlapped whatever followed. Gitea's
			 * repository toolbar is a stack of these
			 * (`display:inline-flex` on .ui.input and the branch
			 * dropdown), and the whole row sat on top of the
			 * commit table. */
			d->x += x0;
			d->y = *y + d->border[TOP].width + d->margin[TOP];
			h = d->margin[TOP] + d->border[TOP].width +
					d->padding[TOP] + d->height +
					d->padding[BOTTOM] +
					d->border[BOTTOM].width +
					d->margin[BOTTOM];
			if (used_height < h)
				used_height = h;
		}
	}

	first->flags |= NEW_LINE;

	assert(b != first || (move_y && 0 < used_height && (left || right)));

	/* Handle vertical-align by adjusting box y values.
	 *
	 * Boxes arrive here stacked at the top of the line.  Work out where
	 * the line's baseline sits -- the deepest ascent of everything aligned
	 * to it -- then hang each box off that (CSS 2.1 10.8).  The old code
	 * had no baseline at all: it top-aligned every box and approximated
	 * `baseline` as a 0.75 * (line - box) shift, which silently made an
	 * inline-block align on its own top-ish rather than on its text.  On
	 * korrespondent.net's header that put the currency figure, its arrow
	 * and the "USD" dropdown on three different heights, and the search /
	 * profile sprites off-centre against their labels.
	 */
	/* Seed the baseline with the containing block's strut, which is what
	 * the minimum line height above stands for. */
	/* A strut of zero height is still a strut: with `line-height: 0` it
	 * sits wholly above the baseline (its half-leading is negative), and
	 * its negative `below` is what lets the text on the line close up to
	 * a zero-height line box. Treating it as "no strut" floored `below`
	 * at 0 and every such line came out ascent-minus-half-the-font tall
	 * (WPT line-height-002: 6px lines of 20px Ahem, the squares apart). */
	if (has_strut) {
		above = text_baseline(&content->unit_len_ctx,
				first->parent->parent,
				first->parent->parent->style, strut_height);
		below = strut_height - above;
	} else {
		/* No strut at all: a text-free inline container, which this
		 * code deliberately gives no minimum line height. */
		above = below = 0;
	}
	outer_height = used_height;

	for (d = first; d != b; d = d->next) {
		if (d->style != NULL &&
				(css_computed_position(d->style) ==
						CSS_POSITION_ABSOLUTE ||
				 css_computed_position(d->style) ==
						CSS_POSITION_FIXED))
			continue;

		if (layout_line_item_metrics(d, &content->unit_len_ctx,
				&ih, &ia, &va, &grows) == false)
			continue;

		if (grows == false)
			continue;

		switch (va) {
		case CSS_VERTICAL_ALIGN_TOP:
		case CSS_VERTICAL_ALIGN_BOTTOM:
			/* These are aligned on the line box rather than the
			 * baseline, so they only set a floor for its height. */
			if (outer_height < ih)
				outer_height = ih;
			break;
		default:
			if (above < ia)
				above = ia;
			if (below < ih - ia)
				below = ih - ia;
			break;
		}
	}

	/* CSS 2.1 9.4.2: a line box holding no text, no preserved white space,
	 * no in-flow content and no inline with an edge of its own is treated
	 * as a ZERO-height line box -- the line-height of the empty inlines on
	 * it does not count. An empty `<span>`, or the `<noscript>` every
	 * analytics tag opens a page with, must take up no room; the same span
	 * next to a word does contribute, which is why this is a property of
	 * the line and not of the box.
	 *
	 * `move_y` means the line was pushed below a float and used_height is
	 * that push, not content; and a gadget's container is an empty text
	 * field, which keeps its line. */
	if (line_empty && move_y == false &&
			first->parent->parent->gadget == NULL) {
		used_height = 0;
		outer_height = 0;
		above = below = 0;
	}

	if (used_height < above + below)
		used_height = above + below;
	if (used_height < 0)
		used_height = 0;
	if (used_height < outer_height)
		used_height = outer_height;

	for (d = first; d != b; d = d->next) {
		/* Out-of-flow boxes are not aligned in the line: the loop above
		 * already recorded their static position and skipped them, and
		 * vertical-align does not apply to them. Their height is still
		 * 0 here (layout_absolute() sizes them later), so the baseline
		 * shift below would displace them by 0.75 * the whole line
		 * height -- an absolutely positioned <img> overlay landed 135px
		 * down a 180px line, then grew to 180px and pushed its
		 * container's scrollable overflow to 315px, giving a card a
		 * bogus vertical scrollbar (bbc.com audio carousel). */
		if (d->style != NULL &&
				(css_computed_position(d->style) ==
						CSS_POSITION_ABSOLUTE ||
				 css_computed_position(d->style) ==
						CSS_POSITION_FIXED))
			continue;

		if (layout_line_item_metrics(d, &content->unit_len_ctx,
				&ih, &ia, &va, &grows) == false)
			continue;

		switch (va) {
		case CSS_VERTICAL_ALIGN_TOP:
			/* already at the top of the line box */
			break;
		case CSS_VERTICAL_ALIGN_BOTTOM:
			d->y += used_height - ih;
			break;
		default:
			/* A length or percentage is already folded into the
			 * ascent by layout_line_item_metrics(), so it lands
			 * correctly here. sub, super, text-top and text-bottom
			 * still have no shift of their own and sit on the
			 * baseline like `baseline` itself. */
			d->y += above - ia;
			break;
		}
	}

	/* handle clearance for br */
	if (br_box && css_computed_clear(br_box->style) != CSS_CLEAR_NONE) {
		int clear_y = layout_clear(cont->float_children,
				css_computed_clear(br_box->style));
		if (used_height < clear_y - cy)
			used_height = clear_y - cy;
	}

	if (move_y)
		*y += used_height;
	*next_box = b;
	*width = x + indent_left; /* return actual width */
	if (*width < 0)
		*width = 0;
	return true;
}


/**
 * Layout lines of text or inline boxes with floats.
 *
 * \param box inline container box
 * \param width horizontal space available
 * \param cont ancestor box which defines horizontal space, for floats
 * \param cx box position relative to cont
 * \param cy box position relative to cont
 * \param content  memory pool for any new boxes
 * \return true on success, false on memory exhaustion
 */
static bool layout_inline_container(struct box *inline_container, int width,
		struct box *cont, int cx, int cy, html_content *content)
{
	bool first_line = true;
	bool has_text_children;
	struct box *c, *next;
	int y = 0;
	int curwidth,maxwidth = width;

	assert(inline_container->type == BOX_INLINE_CONTAINER);

	NSLOG(layout, DEBUG,
	      "inline_container %p, width %i, cont %p, cx %i, cy %i",
	      inline_container,
	      width,
	      cont,
	      cx,
	      cy);


	has_text_children = false;
	for (c = inline_container->children; c; c = c->next) {
		bool is_pre = false;

		if (c->style) {
			enum css_white_space_e whitespace;

			whitespace = css_computed_white_space(c->style);

			is_pre = (whitespace == CSS_WHITE_SPACE_PRE ||
				whitespace == CSS_WHITE_SPACE_PRE_LINE ||
				whitespace == CSS_WHITE_SPACE_PRE_WRAP ||
				whitespace == CSS_WHITE_SPACE_BREAK_SPACES);
		}

		if ((lh__box_is_object(c) == false &&
				c->text && (c->length || is_pre)) ||
				c->type == BOX_BR)
			has_text_children = true;
	}

	/* `line-clamp: N` on the containing block truncates this container to
	 * N lines. The block's own `overflow:hidden` (part of the idiom) is
	 * what hides the rest; we stop laying lines out so the container's
	 * height is the clamped one and the following content packs against
	 * it. The clamp lives on the block, not on this anonymous container.
	 *
	 * We cannot ellipsise -- the last visible line keeps its full text. */
	int clamp_lines = 0, lines_laid = 0, clamped_y = -1;
	{
		const struct box *holder = inline_container->parent;

		if (holder != NULL && holder->style != NULL) {
			int32_t n = 0;

			if (css_computed_line_clamp(holder->style, &n) ==
					CSS_LINE_CLAMP_SET)
				clamp_lines = (int) n;
		}
	}

	/** \todo fix wrapping so that a box with horizontal scrollbar will
	 * shrink back to 'width' if no word is wider than 'width' (Or just set
	 * curwidth = width and have the multiword lines wrap to the min width)
	 */
	unsigned int stuck = 0, lines_total = 0, nkids = 0;
	for (c = inline_container->children; c; c = c->next)
		nkids++;

	for (c = inline_container->children; c; ) {

		NSLOG(layout, DEBUG, "c %p", c);

		curwidth = inline_container->width;
		if (!layout_line(c, &curwidth, &y, cx, cy + y, cont, first_line,
				has_text_children, content, &next))
			return false;
		maxwidth = max(maxwidth,curwidth);

		/* A line that makes no progress is laid out again forever:
		 * WPT float-nowrap-4 / -9 (a right float inside a nowrap span
		 * that overflows) hung the browser for good. Move on after the
		 * second try, and give up on the container altogether if the
		 * line count runs past anything its children could need. */
		lines_total++;
		if (next == c) {
			if (++stuck >= 2) {
				NSLOG(layout, WARNING, "LINESTUCK box %p", c);
				next = c->next;
				stuck = 0;
			}
		} else {
			stuck = 0;
		}
		if (lines_total > nkids * 4 + 1000) {
			NSLOG(layout, WARNING, "LINERUNAWAY container %p",
					inline_container);
			break;
		}

		c = next;
		first_line = false;

		if (clamp_lines > 0) {
			lines_laid++;
			if (lines_laid == clamp_lines)
				clamped_y = y;
		}
	}

	inline_container->width = maxwidth;
	/* Every line is laid out even past the clamp -- stopping early would
	 * leave the remaining boxes at stale coordinates, and a box at (0,0)
	 * lands inside the clip and paints over the first line. Only the
	 * reported height is cut, which is what the parent's overflow clips
	 * against. */
	inline_container->height = (clamped_y >= 0) ? clamped_y : y;

	return true;
}


/* "tag.class" of a box's element, or "#text" / "-" when there is none. */
static void layout_box_node_desc(const struct box *b, char *out, size_t outsz)
{
	dom_node_type type;
	dom_string *name = NULL;
	dom_string *cls = NULL;

	if (b->node == NULL) {
		snprintf(out, outsz, "-");
		return;
	}
	if (dom_node_get_node_type(b->node, &type) != DOM_NO_ERR ||
	    type != DOM_ELEMENT_NODE) {
		snprintf(out, outsz, "#text");
		return;
	}
	if (dom_node_get_node_name(b->node, &name) != DOM_NO_ERR)
		name = NULL;
	if (dom_element_get_attribute(b->node, corestring_dom_class,
			&cls) != DOM_NO_ERR)
		cls = NULL;
	snprintf(out, outsz, "%.16s%s%.40s",
		 name != NULL ? dom_string_data(name) : "?",
		 cls != NULL ? "." : "",
		 cls != NULL ? dom_string_data(cls) : "");
	if (name != NULL)
		dom_string_unref(name);
	if (cls != NULL)
		dom_string_unref(cls);
}

/**
 * Is \a box a child the block walk below can lay out?
 *
 * Upstream asserts on anything else. On alibaba.com 2026-09-13 it fired for
 * a walk that had climbed OUT of its block: layout_line_inner() had split an
 * inline-block <a> as if it were text (a clobbered split point, see
 * lh__split_in_glued_run()), the copy shared the original's children, and
 * the climb from them went through the original to the copy -- the block
 * itself, type 9 (`BLKBAD b==blk`). A type past BOX_INLINE_GRID is garbage,
 * and then nothing else about the box is safe to read.
 *
 * The box is skipped rather than laid out: the same exit an absolutely
 * positioned child takes.
 */
static bool layout_block_context_child_ok(const struct box *block,
		const struct box *box)
{
	static int budget = 20;
	char b[320], nd[64], pd[64], bd[64];
	const struct box *p;

	if (box->type == BOX_BLOCK || box->type == BOX_FLEX ||
	    box->type == BOX_GRID || box->type == BOX_TABLE ||
	    box->type == BOX_INLINE_CONTAINER)
		return true;

	if (budget <= 0)
		return false;
	budget--;

	layout_box_node_desc(block, bd, sizeof(bd));

	if ((unsigned) box->type > (unsigned) BOX_INLINE_GRID) {
		snprintf(b, sizeof(b),
			 "BLKBAD garbage b=%p t=%u blk=%p/t%d <%s> "
			 "blkpar=t%d\n",
			 (void *) box, (unsigned) box->type,
			 (void *) block, (int) block->type, bd,
			 block->parent != NULL ?
				(int) block->parent->type : -1);
		nsk_log(b);
		return false;
	}

	p = box->parent;
	layout_box_node_desc(box, nd, sizeof(nd));
	if (p != NULL)
		layout_box_node_desc(p, pd, sizeof(pd));
	else
		snprintf(pd, sizeof(pd), "-");

	snprintf(b, sizeof(b),
		 "BLKBAD b=%p t=%d fl=%x obj=%d <%s> par=%p/t%d fl=%x <%s> "
		 "prev=%p/t%d fl=%x shared=%d next=t%d blk=%p/t%d <%s> "
		 "blkpar=t%d\n",
		 (void *) box, (int) box->type, (unsigned) box->flags,
		 box->object != NULL, nd,
		 (void *) p, p != NULL ? (int) p->type : -1,
		 p != NULL ? (unsigned) p->flags : 0u, pd,
		 (void *) box->prev,
		 box->prev != NULL ? (int) box->prev->type : -1,
		 box->prev != NULL ? (unsigned) box->prev->flags : 0u,
		 box->prev != NULL && box->children != NULL &&
			box->children == box->prev->children,
		 box->next != NULL ? (int) box->next->type : -1,
		 (void *) block, (int) block->type, bd,
		 block->parent != NULL ? (int) block->parent->type : -1);
	nsk_log(b);
	return false;
}

/** True when \a anc is \a box or one of its ancestors. */
static bool layout_box_is_ancestor_of(const struct box *anc,
		const struct box *box)
{
	for (; box != NULL; box = box->parent) {
		if (box == anc)
			return true;
	}
	return false;
}

/**
 * True when \a box has nothing in flow: an empty block with no height of
 * its own, or an inline container holding only floats, out-of-flow boxes
 * and collapsible white space. Only such a box lets a margin run through
 * it -- an inline container with a line of content does not, even though
 * layout_next_margin_block() walks through a first-child one.
 */
static bool layout_box_is_empty_in_flow(const struct box *box)
{
	const struct box *c;

	if (box->type == BOX_BLOCK)
		return (box->flags & HAS_HEIGHT) == 0 && box->object == NULL &&
				lh__box_min_height_positive(box) == false;
	if (box->type != BOX_INLINE_CONTAINER)
		return false;
	for (c = box->children; c != NULL; c = c->next) {
		size_t i;

		if (c->type == BOX_FLOAT_LEFT || c->type == BOX_FLOAT_RIGHT)
			continue;
		if (c->style != NULL &&
		    (css_computed_position(c->style) == CSS_POSITION_ABSOLUTE ||
		     css_computed_position(c->style) == CSS_POSITION_FIXED))
			continue;
		if (c->type != BOX_TEXT)
			return false;
		for (i = 0; i < c->length; i++) {
			char ch = c->text[i];

			if (ch != ' ' && ch != '\t' && ch != '\n' && ch != '\r')
				return false;
		}
	}
	return true;
}

/**
 * The block walk's climb has left \a block's subtree.
 *
 * A child whose ->parent is not the box the walk came down through sends
 * the climb somewhere else: to a sibling of an ancestor, whose `next` is then
 * laid out as if it were inside \a block (and may be \a block itself, which
 * re-enters its own children for ever), or up past the root to NULL. The
 * walk stops instead; \a at is where the climb had got to.
 */
static void layout_block_context_escaped(const struct box *block,
		const struct box *at, int depth)
{
	static int budget = 20;
	char b[200], bd[64];

	if (budget <= 0)
		return;
	budget--;

	layout_box_node_desc(block, bd, sizeof(bd));
	snprintf(b, sizeof(b),
		 "BLKESC blk=%p/t%d <%s> at=%p/t%d depth=%d\n",
		 (void *) block, (int) block->type, bd,
		 (void *) at, at != NULL ? (int) at->type : -1, depth);
	nsk_log(b);
}

/* Documented in layout_intertnal.h */
bool layout_block_context(
		struct box *block,
		int viewport_height,
		html_content *content)
{
	struct box *box;
	int cx, cy;  /**< current coordinates */
	int max_pos_margin = 0;
	int max_neg_margin = 0;
	int y = 0;
	int lm, rm;
	struct box *margin_collapse = NULL;
	bool in_margin = false;
	css_fixed gadget_size;
	css_unit gadget_unit; /* Checkbox / radio buttons */
	/* How far below `block` the walk stands: 1 on its children. The climb
	 * is only sound while the ->parent chain matches the way down, and
	 * this is what notices when it does not (see
	 * layout_block_context_escaped()). */
	int depth = 1;
	/* A self-collapsing box -- one the pending margin runs straight
	 * THROUGH, because the box that ends the run lies after it -- is
	 * placed below that margin (CSS 2.1 8.3.1: its top edge is where it
	 * would be with a bottom border), so its floats and the static
	 * position of its positioned children land there too. The margin
	 * itself still goes above the box that ends the run; the shift is
	 * only lent to the self-collapsing box's subtree and taken back when
	 * the walk leaves it. `shift_depth` is the depth that holds it, 0
	 * when none does. */
	int shift_px = 0;
	int shift_depth = 0;
	/* The part of the pending margin that came from boxes BEFORE the
	 * current run: layout_next_margin_block() goes on to add the margins
	 * at and after its start box -- down to the trailing margins of the
	 * enclosing blocks when the run reaches the end -- and none of those
	 * lie above a box the run passes through. */
	int run_pre = 0;
	struct box *clear_stop = NULL;
	bool clear_in_run = false;

	/* Byte-only socket drain through a long reflow, as in
	 * nscss_get_style(): the reformat after a full re-box runs seconds
	 * with no select in it, and the interpreter tick that normally
	 * drains is asleep for the whole of it. Self-limited to 30 ms. */
	{
		static unsigned int nsk_layout_drain_n;

		if ((++nsk_layout_drain_n & 63u) == 0)
			nsk_net_drain_maybe();
	}

	assert(block->type == BOX_BLOCK ||
			block->type == BOX_INLINE_BLOCK ||
			block->type == BOX_TABLE_CELL ||
			block->type == BOX_FLEX ||
			block->type == BOX_INLINE_FLEX ||
			block->type == BOX_GRID ||
			block->type == BOX_INLINE_GRID);
	/* An unlaid block reaching layout used to abort the process.
	 *
	 * Width is assigned by the caller that descends into a block, so
	 * UNKNOWN here means this box was never descended into -- an
	 * incremental re-box can leave such a box in the tree, and the
	 * repairs in layout_line() (LINEUNK) and the bbox pass (BBOXUNK)
	 * exist for the same reason. Lay it out at zero and say so: a box
	 * the size of nothing for one frame beats killing the browser.
	 */
	if (block->width == UNKNOWN_WIDTH || block->width == AUTO) {
		static int budget = 20;

		if (budget > 0) {
			char b[160];

			budget--;
			snprintf(b, sizeof(b),
				 "BLKUNK b=%p type=%d flags=%x w=%d par=%p/t%d\n",
				 (void *) block, (int) block->type,
				 (unsigned) block->flags, block->width,
				 (void *) block->parent,
				 block->parent ? (int) block->parent->type : -1);
			nsk_log(b);
		}
		block->width = 0;
	}

	block->float_children = NULL;
	block->cached_place_below_level = 0;
	block->clear_level = 0;

	/* A sideways box: its content was measured along the horizontal, so
	 * lay it out at THAT extent rather than at the width the parent gave
	 * us -- which is the line's height, and would wrap it into a column
	 * one character wide. The two axes are exchanged again at the end. */
	if (block->flags & VERTICAL_WM) {
		block->width = block->wm_extent;
	}

	/* special case if the block contains an object */
	if (block->object) {
		int temp_width = block->width;
		int max_width, min_width, max_height, min_height;

		if (!layout_block_object(block))
			return false;

		/* min/max still constrain a replaced box reached this way, and
		 * for a replaced FLEX ITEM this is the ONLY place its used
		 * size is decided -- layout_flex() hands the item straight to
		 * layout_block_context(). Passing INT_MIN/INT_MAX here meant
		 * hotline.ua's product images ignored their `max-height: 100%`
		 * and painted their intrinsic 265px over the caption below and
		 * over the next row of cards. */
		layout_find_dimensions(&content->unit_len_ctx,
				block->parent != NULL ?
					block->parent->width : block->width,
				viewport_height, block, block->style,
				NULL, NULL, &max_width, &min_width,
				&max_height, &min_height, NULL, NULL, NULL);

		layout_get_object_dimensions(block, &temp_width,
				&block->height, min_width, max_width,
				min_height, max_height,
				block->parent != NULL ?
					block->parent->width : block->width);
		return true;
	} else if (block->flags & REPLACE_DIM) {
		/* A canvas is REPLACE_DIM but carries no `object`, so nothing
		 * above sized it -- and since its width/height attributes
		 * stopped being presentational hints its computed height is
		 * `auto` unless a stylesheet says otherwise. Every other route
		 * into a replaced box resolves that from the bitmap
		 * (layout_block_find_dimensions(), layout_float_find_
		 * dimensions(), layout_absolute()); this one does not -- and
		 * this is the route a FLEX or GRID ITEM takes, because
		 * layout_flex_item_inner() hands a BOX_BLOCK straight to
		 * layout_block_context() and the item's own
		 * layout_find_dimensions() call only ever sees CSS.
		 *
		 * So the box kept height AUTO all the way to the bbox pass,
		 * which reported BBOXUNK and flattened it to 0.
		 * tests/canvas/rubik.html is the case: a bare <canvas> sized
		 * only from JS (`canvas.width = innerWidth / 1.5`) inside
		 * `display:flex; align-items:center`. Under the default
		 * `align-items: stretch` the item is grown to the line and the
		 * zero never shows; centred, it stayed 664x0 and the page was
		 * blank.
		 *
		 * The width here is the used main size the flex algorithm
		 * already assigned, so the ratio branch of
		 * layout_canvas_dimensions() derives the height from it --
		 * which is what CSS 2.1 10.6.2 asks for on a replaced box with
		 * a definite width and an auto height.
		 */
		if (layout_box_is_canvas(block) && block->height == AUTO) {
			int width = block->width;
			int height = block->height;
			int max_width, min_width, max_height, min_height;

			layout_find_dimensions(&content->unit_len_ctx,
					block->parent != NULL ?
						block->parent->width :
						block->width,
					viewport_height, block, block->style,
					NULL, NULL, &max_width, &min_width,
					&max_height, &min_height,
					NULL, NULL, NULL);

			layout_canvas_dimensions(block, &width, &height,
					min_width, max_width,
					min_height, max_height);

			block->height = height;
		}
		return true;
	}

	/* special case if the block contains an radio button or checkbox */
	if (block->gadget && (block->gadget->type == GADGET_RADIO ||
			block->gadget->type == GADGET_CHECKBOX)) {
		/* form checkbox or radio button
		 * if width or height is AUTO, set it to 1em */
		gadget_unit = CSS_UNIT_EM;
		gadget_size = INTTOFIX(1);
		if (block->height == AUTO)
			block->height = nscss_px_trunc(css_unit_len2device_px(
					block->style,
					&content->unit_len_ctx,
					gadget_size, gadget_unit));
	}

	box = block->children;
	/* set current coordinates to top-left of the block */
	cx = 0;
	y = cy = block->padding[TOP];
	if (box)
		box->y = block->padding[TOP];


	/* Step through the descendants of the block in depth-first order, but
	 * not into the children of boxes which aren't blocks. For example, if
	 * the tree passed to this function looks like this (box->type shown):
	 *
	 *  block -> BOX_BLOCK
	 *             BOX_BLOCK * (1)
	 *               BOX_INLINE_CONTAINER * (2)
	 *                 BOX_INLINE
	 *                 BOX_TEXT
	 *                 ...
	 *             BOX_BLOCK * (3)
	 *               BOX_TABLE * (4)
	 *                 BOX_TABLE_ROW
	 *                   BOX_TABLE_CELL
	 *                     ...
	 *                   BOX_TABLE_CELL
	 *                     ...
	 *               BOX_BLOCK * (5)
	 *                 BOX_INLINE_CONTAINER * (6)
	 *                   BOX_TEXT
	 *                   ...
	 * then the while loop will visit each box marked with *, setting box
	 * to each in the order shown. */
	while (box) {
		enum css_overflow_e overflow_x = CSS_OVERFLOW_VISIBLE;
		enum css_overflow_e overflow_y = CSS_OVERFLOW_VISIBLE;

		/* Upstream asserts here; see layout_block_context_child_ok().
		 * Meeting `block` itself means the walk has climbed OUT of its
		 * subtree through a child whose ->parent is not in it; going on
		 * walks the rest of the document as if it were inside, and ends
		 * on a NULL parent. Stop. */
		if (!layout_block_context_child_ok(block, box)) {
			if (box == block)
				break;
			goto advance_to_next_box;
		}

		/* Tables are laid out before being positioned, because the
		 * position depends on the width which is calculated in
		 * table layout. Blocks and inline containers are positioned
		 * before being laid out, because width is not dependent on
		 * content, and the position is required during layout for
		 * correct handling of floats.
		 */

		if (box->style &&
				(css_computed_position(box->style) ==
					CSS_POSITION_ABSOLUTE ||
				 css_computed_position(box->style) ==
					CSS_POSITION_FIXED)) {
			box->x = box->parent->padding[LEFT];
			/* Its static position is where the box would have
			 * gone in flow, and that is below any margin still
			 * pending from the boxes before it: the paragraph's
			 * bottom margin collapses through the out-of-flow box
			 * rather than stopping above it. Without this the
			 * static top sat flush against the previous sibling
			 * (WPT block-formatting-context-height-001: 16px too
			 * high). */
			if (shift_depth == 0)
				box->y += (margin_collapse == NULL) ?
						max_pos_margin - max_neg_margin :
						(in_margin ? run_pre : 0);
			/* absolute positioned; this element will establish
			 * its own block context when it gets laid out later,
			 * so no need to look at its children now. */
			goto advance_to_next_box;
		}

		/* If we don't know which box the current margin collapses
		 * through to, find out.  Update the pos/neg margin values. */
		if (margin_collapse == NULL) {
			run_pre = max_pos_margin - max_neg_margin;
			margin_collapse = layout_next_margin_block(
					&content->unit_len_ctx, box, block,
					viewport_height,
					&max_pos_margin, &max_neg_margin);
			/* read at once: laying out a float further on runs
			 * the walk again for its own context */
			clear_stop = lh__clear_stop;
			clear_in_run = lh__clear_in_run;
			/* We have a margin that has not yet been applied. */
			in_margin = true;
		}


		/* Clearance. */
		y = 0;
		if (box->style && css_computed_clear(box->style) !=
				CSS_CLEAR_NONE)
			y = layout_clear(block->float_children,
					css_computed_clear(box->style));

		/* Find box's overflow properties */
		if (box->style) {
			overflow_x = box_used_overflow_x(box);
			overflow_y = box_used_overflow_y(box);
		}

		/* Blocks establishing a block formatting context get minimum
		 * left and right margins to avoid any floats. */
		lm = rm = 0;

		if (box->type == BOX_FLEX ||
		    box->type == BOX_GRID ||
		    box->type == BOX_BLOCK ||
		    box->flags & IFRAME) {
			/* Flex and grid containers keep clear of floats
			 * whatever their overflow (t.me's channel title is a
			 * display:flex row beside a float:left avatar). */
			if (lh__box_is_object(box) == false &&
					(lh__box_establishes_bfc(box) ||
					 box->type == BOX_FLEX ||
					 box->type == BOX_GRID)) {
				/* box establishes new block formatting context
				 * so available width may be diminished due to
				 * floats -- and where what is left is too narrow
				 * for it, the box drops below them instead. */
				int avail, needed, top, top0;
				enum css_width_e wtype = CSS_WIDTH_AUTO;
				css_fixed cwidth = 0;
				css_unit cunit = CSS_UNIT_PX;

				avail = box->parent->width -
						box->parent->padding[LEFT] -
						box->parent->padding[RIGHT];
				top = cy + max_pos_margin - max_neg_margin;
				top = (top > y) ? top : y;
				top0 = top;

				if (box->style != NULL) {
					wtype = css_computed_width(box->style,
							&cwidth, &cunit);
				}

				if (wtype == CSS_WIDTH_AUTO) {
					/* An auto width shrinks to whatever
					 * room is left beside the floats, so
					 * only its minimum has to fit. */
					needed = (box->max_width !=
							UNKNOWN_MAX_WIDTH) ?
							box->min_width : 0;
				} else {
					/* A declared width does not shrink:
					 * resolve it with the floats ignored
					 * and then require all of it. */
					layout_block_find_dimensions(
							&content->unit_len_ctx,
							box->parent->width,
							viewport_height, 0, 0, box);
					needed = box->border[LEFT].width +
							box->padding[LEFT] +
							box->width +
							box->padding[RIGHT] +
							box->border[RIGHT].width;
				}

				layout_avoid_floats(block->float_children,
						needed, cx, avail, &top, &lm, &rm);

				if (top > top0 && top > y) {
					/* Moved down; the clearance code below
					 * is what actually applies it. */
					y = top;
				}
			}
			layout_block_find_dimensions(&content->unit_len_ctx,
					box->parent->width,
					viewport_height, lm, rm, box);
			if (box->type == BOX_BLOCK && !(box->flags & IFRAME)) {
				layout_block_add_scrollbar(box, RIGHT);
				layout_block_reserve_capped_vscrollbar(
						&content->unit_len_ctx, box);
				layout_block_add_scrollbar(box, BOTTOM);
			}
		} else if (box->type == BOX_TABLE) {
			if (box->style != NULL) {
				enum css_width_e wtype;
				css_fixed width = 0;
				css_unit unit = CSS_UNIT_PX;

				wtype = css_computed_width(box->style, &width,
						&unit);

				if (wtype == CSS_WIDTH_AUTO) {
					/* max available width may be
					 * diminished due to floats, and a
					 * table that does not fit beside them
					 * goes below them (CSS 2.1 9.5). */
					int avail, needed, top, top0;

					avail = box->parent->width -
						box->parent->padding[LEFT] -
						box->parent->padding[RIGHT];
					top = cy + max_pos_margin -
							max_neg_margin;
					top = (top > y) ? top : y;
					top0 = top;
					needed = (box->max_width !=
							UNKNOWN_MAX_WIDTH) ?
							box->min_width : 0;

					layout_avoid_floats(
						block->float_children,
						needed, cx, avail,
						&top, &lm, &rm);

					if (top > top0 && top > y) {
						y = top;
					}
				}
			}
			if (!layout_table(box, box->parent->width - lm - rm,
					content))
				return false;
			layout_solve_width(box, box->parent->width, box->width,
					lm, rm, -1, -1);
		}

		/* Position box: horizontal. */
		box->x = box->parent->padding[LEFT] + box->margin[LEFT] +
				box->border[LEFT].width;
		cx += box->x;

		/* Position box: vertical. */
		if (box->border[TOP].width) {
			box->y += box->border[TOP].width;
			cy += box->border[TOP].width;
		}

		/* Vertical margin */
		if (((box->type == BOX_BLOCK && (box->flags & HAS_HEIGHT)) ||
		     box->type == BOX_FLEX ||
		     box->type == BOX_GRID ||
		     box->type == BOX_TABLE ||
		     (box->type == BOX_INLINE_CONTAINER &&
		      !box_is_first_child(box)) ||
		     margin_collapse == box) &&
		    in_margin == true) {
			/* Margin goes above this box. */
			cy += max_pos_margin - max_neg_margin;
			box->y += max_pos_margin - max_neg_margin;


			/* Current margin has been applied. */
			in_margin = false;
			max_pos_margin = max_neg_margin = 0;
			run_pre = 0;

			/* A box with clearance kept its own top margin -- and
			 * whatever of its children's collapses through it --
			 * out of the run above. Collect that run now and use
			 * it up here, so the children do not apply it again.
			 *
			 * When the float it clears sat inside the run it would
			 * have joined, that margin would have carried the float
			 * down with it: the box ends up exactly under the float
			 * whatever it says, and the margin is dropped (WPT
			 * adjoining-float-before-clearance: 400px, and
			 * clear-on-parent-with-margins: a child's -1000px).
			 * Otherwise the margin goes on the box and clearance
			 * below lifts it only as far as the floats reach. */
			if (box == clear_stop) {
				int cpos = 0, cneg = 0, delta;
				struct box *mc;

				mc = layout_next_margin_block(
						&content->unit_len_ctx, box,
						block, viewport_height,
						&cpos, &cneg);
				/* ...but only when that margin could have
				 * travelled up through the parent's top edge
				 * and moved the float: a parent with a top
				 * border or padding keeps it inside, and then
				 * it is an ordinary margin that clearance may
				 * or may not need to top up
				 * (clear-on-parent-with-margins-no-clearance). */
				delta = (clear_in_run && box->parent != NULL &&
						box->parent->border[TOP].width == 0 &&
						box->parent->padding[TOP] == 0) ?
						0 : cpos - cneg;
				cy += delta;
				box->y += delta;
				if (mc != box)
					margin_collapse = mc;
				if (delta == 0) {
					/* Nothing was used up here, so the run
					 * this walk passed through is still
					 * owed to whatever comes BELOW the box
					 * -- clearance stops margins collapsing
					 * through it, it does not delete them.
					 * Start that run empty; the ascent
					 * below collects the bottom margins
					 * into it again and applies them at
					 * `mc` (WPT margin-collapse-018: the
					 * wrapper's own `margin-bottom: 1em`
					 * went with the cleared child's and the
					 * green block below it moved 20px up). */
					in_margin = true;
					max_pos_margin = max_neg_margin = 0;
				}
				/* The walk may have stopped at ANOTHER box
				 * with clearance further down the run -- the
				 * empty cleared block in WPT
				 * clear-with-top-margin-after-cleared-empty-
				 * block is followed by one whose 100px top
				 * margin is a fresh run of its own. Dropping
				 * the chain here left that margin unapplied. */
				clear_stop = lh__clear_stop;
				clear_in_run = lh__clear_in_run;
			}
		} else if (in_margin && shift_depth == 0 &&
				layout_box_is_empty_in_flow(box) &&
				run_pre != 0 &&
				!layout_box_is_ancestor_of(box, margin_collapse)) {
			shift_px = run_pre;
			shift_depth = depth;
			cy += shift_px;
			box->y += shift_px;
		}

		/* Handle clearance */
		if (box->type != BOX_INLINE_CONTAINER &&
				(y > 0) && (cy < y)) {
			/* box clears something*/
			box->y += y - cy;
			cy = y;
		}

		/* Unless the box has an overflow style of visible, the box
		 * establishes a new block context. */
		if (box->type == BOX_FLEX ||
				box->type == BOX_GRID ||
				(box->type == BOX_BLOCK &&
				 lh__box_establishes_bfc(box))) {

			/* The containing block's width, not the box's own: both
			 * layout_flex() and layout_grid() begin by re-reading
			 * this box's box model from CSS, where a percentage
			 * margin or padding is a percentage of the containing
			 * block. It is the same width layout_block_find_
			 * dimensions() was given a few lines up, so the two
			 * agree on what the padding is; passing box->width made
			 * the second pass shrink every relative padding to a
			 * percentage of the content box the first pass had
			 * already subtracted it from. */
			if (box->type == BOX_FLEX) {
				if (!layout_flex(box, box->parent->width,
						content)) {
					return false;
				}
			} else if (box->type == BOX_GRID) {
				if (!layout_grid(box, box->parent->width,
						content)) {
					return false;
				}
			} else {
				layout_block_context(box,
						viewport_height, content);
			}

			cy += box->padding[TOP];

			if (box->height == AUTO) {
				box->height = 0;
				layout_block_add_scrollbar(box, BOTTOM);
			} else if (box->type == BOX_FLEX ||
					box->type == BOX_GRID) {
				/* A flex container never reaches the AUTO branch
				 * above: layout_flex() has already resolved its
				 * height.  The earlier reservation site only runs
				 * for BOX_BLOCK, so without this a scrolling flex
				 * row got no room for its horizontal scrollbar and
				 * the bar was painted over the content -- e.g.
				 * bbc.com's audio carousel, a
				 * "display:flex; overflow:scroll" rail whose bar
				 * covered the card captions. */
				layout_block_add_scrollbar(box, BOTTOM);
			}

			cx -= box->x;
			cy += box->height + box->padding[BOTTOM] +
					box->border[BOTTOM].width;
			y = box->y + box->padding[TOP] + box->height +
					box->padding[BOTTOM] +
					box->border[BOTTOM].width;

			/* Skip children, because they are done in the new
			 * block context */
			goto advance_to_next_box;
		}

		NSLOG(layout, DEBUG,  "box %p, cx %i, cy %i, width %i",
				box, cx, cy, box->width);

		/* Layout (except tables). */
		if (box->object) {
			if (!layout_block_object(box))
				return false;

		} else if (box->type == BOX_INLINE_CONTAINER) {
			box->width = box->parent->width;
			if (!layout_inline_container(box, box->width, block,
					cx, cy, content))
				return false;

		} else if (box->type == BOX_TABLE) {
			/* Move down to avoid floats if necessary. */
			int x0, x1;
			struct box *left, *right;
			y = cy;
			while (1) {
				enum css_width_e wtype;
				css_fixed width = 0;
				css_unit unit = CSS_UNIT_PX;

				wtype = css_computed_width(box->style,
						&width, &unit);

				x0 = cx;
				x1 = cx + box->parent->width;
				find_sides(block->float_children, y,
						y + box->height,
						&x0, &x1, &left, &right);
				if (wtype == CSS_WIDTH_AUTO)
					break;
				if (box->width <= x1 - x0)
					break;
				if (!left && !right)
					break;
				else if (!left)
					y = right->y + right->height + 1;
				else if (!right)
					y = left->y + left->height + 1;
				else if (left->y + left->height <
						right->y + right->height)
					y = left->y + left->height + 1;
				else
					y = right->y + right->height + 1;
			}
			box->x += x0 - cx;
			cx = x0;
			box->y += y - cy;
			cy = y;
		}

		/* Advance to next box. */
		if (box->type == BOX_BLOCK && !box->object && !(box->iframe) &&
				box->children) {
			/* Down into children. */

			if (box == margin_collapse) {
				/* Current margin collapsed though to this box.
				 * Unset margin_collapse. */
				margin_collapse = NULL;
			}

			y = box->padding[TOP];
			box = box->children;
			depth++;
			box->y = y;
			cy += y;
			continue;
		} else if (box->type == BOX_BLOCK || box->object ||
				box->flags & IFRAME ||
				box->type == BOX_TABLE)
			/* A table is laid out whole by layout_table(), so the
			 * loop never descends into it and this is the only
			 * place its top padding can reach cy. `y` below counts
			 * that padding unconditionally, so leaving BOX_TABLE
			 * out let the two counters drift apart by exactly it.
			 *
			 * box->y stays right, and cy is what floats are placed
			 * against, so every float after such a table rendered
			 * that far above the block it belongs to while its
			 * non-floated siblings were correct. This port maps CSS
			 * grid onto a table and turns the row gap into top
			 * padding, so korrespondent.net's empty grid banner
			 * gave its whole page a 10px drift: the header floats
			 * -- currency, search, profile -- sat above the red
			 * strip while the logo beside them did not. */
			cy += box->padding[TOP];

		if (box->type == BOX_BLOCK && box->height == AUTO) {
			box->height = 0;
			layout_block_add_scrollbar(box, BOTTOM);
		}

		/* The same min-height/max-height pass the ancestor walk below
		 * applies -- but that walk only reaches a box the loop
		 * DESCENDED into, and a childless block is never descended
		 * into. An absolute limit still lands, via
		 * layout_block_find_dimensions(); a percentage one is left to
		 * this pass, so on an empty block it was simply dropped and
		 * `max-height: 25%` did nothing while the same declaration on a
		 * div with one child worked. */
		if (box->type == BOX_BLOCK && box->children == NULL &&
				!box->object && !(box->flags & IFRAME) &&
				box->style != NULL &&
				css_computed_position(box->style) !=
					CSS_POSITION_ABSOLUTE) {
			layout_apply_minmax_height(&content->unit_len_ctx,
					box, NULL);
		}

		cy += box->height + box->padding[BOTTOM] +
				box->border[BOTTOM].width;
		cx -= box->x;
		y = box->y + box->padding[TOP] + box->height +
				box->padding[BOTTOM] +
				box->border[BOTTOM].width;

	advance_to_next_box:
		if (shift_depth == depth) {
			/* Leaving the self-collapsing box: the margin it was
			 * placed below has still to be applied further on. */
			cy -= shift_px;
			y -= shift_px;
			shift_depth = 0;
			shift_px = 0;
		}
		if (!box->next) {
			/* No more siblings:
			 * up to first ancestor with a sibling. */

			do {
				if (box == margin_collapse) {
					/* Current margin collapsed though to
					 * this box.  Unset margin_collapse. */
					margin_collapse = NULL;
				}

				/* Apply bottom margin */
				if (lh__margin_out_of_flow(box))
					;
				else if (max_pos_margin < box->margin[BOTTOM])
					max_pos_margin = box->margin[BOTTOM];
				else if (max_neg_margin < -box->margin[BOTTOM])
					max_neg_margin = -box->margin[BOTTOM];

				box = box->parent;
				depth--;
				if (box == block)
					break;
				if (box == NULL || depth <= 0) {
					/* Climbed as far as we came down and
					 * this is not `block`: some ->parent
					 * leads out of its subtree. */
					layout_block_context_escaped(block,
							box, depth);
					box = NULL;
					break;
				}

				/* Margin is invalidated if this is a box
				 * margins can't collapse through. */
				if (box->type == BOX_BLOCK &&
						box->flags & MAKE_HEIGHT) {
					margin_collapse = NULL;
					in_margin = false;
					max_pos_margin = max_neg_margin = 0;
				}

				/* A bottom border or bottom padding is an edge
				 * the last child's bottom margin cannot
				 * collapse through (CSS 2.1 8.3.1): the margin
				 * stays INSIDE and the box is that much
				 * taller, instead of travelling on to the next
				 * box. WPT margin-shorthand-001: a 200x200 div
				 * with a 5px border came out 190 tall, because
				 * its child's 20px bottom margin went past the
				 * border and left a strip of the background
				 * image showing where the test wants none. */
				if ((box->border[BOTTOM].width != 0 ||
						box->padding[BOTTOM] != 0) &&
						(max_pos_margin != 0 ||
						 max_neg_margin != 0)) {
					int spend = max_pos_margin -
							max_neg_margin;

					cy += spend;
					y += spend;
					max_pos_margin = 0;
					max_neg_margin = 0;
					in_margin = false;
					margin_collapse = NULL;
				}

				if (box->height == AUTO) {
					box->height = y - box->padding[TOP];

					if (box->type == BOX_BLOCK)
						layout_block_add_scrollbar(box,
								BOTTOM);
				} else
					cy += box->height -
							(y - box->padding[TOP]);

				/* Apply any min-height and max-height to
				 * boxes in normal flow */
				if (box->style &&
					css_computed_position(box->style) !=
						CSS_POSITION_ABSOLUTE &&
						layout_apply_minmax_height(
							&content->unit_len_ctx,
							box, NULL)) {
					/* Height altered */
					/* Set current cy */
					cy += box->height -
							(y - box->padding[TOP]);

					/* A `min-height` that RAISED the box
					 * above its content height stops the
					 * last child's bottom margin
					 * collapsing out of it: the box now
					 * has a bottom edge of its own below
					 * the child, and the margin is spent
					 * inside it (WPT
					 * margin-collapse-min-height-001: a
					 * child's 550px margin-bottom pushed
					 * the footer down the page instead of
					 * disappearing into the 100px parent).
					 *
					 * It is the RAISE that matters, not
					 * the declaration: a min-height
					 * smaller than the content leaves the
					 * box exactly as tall as its child and
					 * the margin collapses through as
					 * usual (-003), which is why this
					 * cannot be decided before layout the
					 * way MAKE_HEIGHT is. */
					if (box->height > y - box->padding[TOP]) {
						margin_collapse = NULL;
						in_margin = false;
						max_pos_margin = 0;
						max_neg_margin = 0;
					}
				}

				layout_select_centre_content(box);

				cy += box->padding[BOTTOM] +
						box->border[BOTTOM].width;
				cx -= box->x;
				y = box->y + box->padding[TOP] + box->height +
						box->padding[BOTTOM] +
						box->border[BOTTOM].width;

				if (shift_depth == depth) {
					cy -= shift_px;
					y -= shift_px;
					shift_depth = 0;
					shift_px = 0;
				}

			} while (box->next == NULL);
			if (box == block || box == NULL)
				break;
		}

		/* To next sibling. */

		if (box == margin_collapse) {
			/* Current margin collapsed though to this box.
			 * Unset margin_collapse. */
			margin_collapse = NULL;
		}

		if (lh__margin_out_of_flow(box))
			;
		else if (max_pos_margin < box->margin[BOTTOM])
			max_pos_margin = box->margin[BOTTOM];
		else if (max_neg_margin < -box->margin[BOTTOM])
			max_neg_margin = -box->margin[BOTTOM];


		box = box->next;
		box->y = y;
	}

	/* Account for bottom margin of last contained block */
	cy += max_pos_margin - max_neg_margin;

	/* Increase height to contain any floats inside (CSS 2.1 10.6.7). */
	for (box = block->float_children; box; box = box->next_float) {
		y = box->y + box->height + box->padding[BOTTOM] +
				box->border[BOTTOM].width + box->margin[BOTTOM];
		if (cy < y)
			cy = y;
	}

	if (block->height == AUTO) {
		block->height = cy - block->padding[TOP];
		if (block->type == BOX_BLOCK)
			layout_block_add_scrollbar(block, BOTTOM);
	}

	if (block->style && css_computed_position(block->style) !=
			CSS_POSITION_ABSOLUTE) {
		/* Block is in normal flow */
		layout_apply_minmax_height(&content->unit_len_ctx, block, NULL);
	}

	/* Every mainstream browser vertically centres a <button>'s content
	 * within the button as UA behaviour, independent of line-height;
	 * sites rely on it (rozetka sizes .button with height:40px but
	 * resets button.button{line-height:normal}, so the label would
	 * otherwise sit at the top of the box). */
	if (block->gadget &&
			(block->gadget->type == GADGET_SUBMIT ||
			 block->gadget->type == GADGET_RESET ||
			 block->gadget->type == GADGET_BUTTON)) {
		int gap = block->height - (cy - block->padding[TOP]);
		if (gap > 0) {
			for (box = block->children; box; box = box->next)
				box->y += gap / 2;
		}
	}

	/* Stand the line up: the inline extent becomes the box's height and
	 * the height the line actually came out is its width. Taking the
	 * MEASURED height rather than the estimate minmax gave the parent
	 * keeps the paint right even where the two disagree -- an inline
	 * replaced element on the line, say, is taller than the style's
	 * line-height. */
	if (block->flags & VERTICAL_WM) {
		int extent = block->width;

		block->width = (block->height == AUTO || block->height < 0) ?
				0 : block->height;
		block->height = extent;
	}

	if (block->gadget &&
			(block->gadget->type == GADGET_TEXTAREA ||
			block->gadget->type == GADGET_PASSWORD ||
			block->gadget->type == GADGET_TEXTBOX)) {
		plot_font_style_t fstyle;
		int ta_width = block->padding[LEFT] + block->width +
				block->padding[RIGHT];
		int ta_height = block->padding[TOP] + block->height +
				block->padding[BOTTOM];
		font_plot_style_from_css(&content->unit_len_ctx,
				block->style, &fstyle);
		fstyle.background = NS_TRANSPARENT;
		textarea_set_layout(block->gadget->data.text.ta,
				&fstyle, ta_width, ta_height,
				block->padding[TOP], block->padding[RIGHT],
				block->padding[BOTTOM], block->padding[LEFT]);
	}

	return true;
}


/**
 * Get a dom node's element tag type.
 *
 * \param[in]  node  Node to get tag type of.
 * \param[in]  type  Returns element tag type on success.
 * \return true if on success, false otherwise.
 */
static bool
layout__get_element_tag(
		const dom_node *node,
		dom_html_element_type *type)
{
	dom_html_element_type element_type;
	dom_node_type node_type;
	dom_exception exc;

	exc = dom_node_get_node_type(node, &node_type);
	if (exc != DOM_NO_ERR ||
	    node_type != DOM_ELEMENT_NODE) {
		return false;
	}

	exc = dom_html_element_get_tag_type(node, &element_type);
	if (exc != DOM_NO_ERR) {
		return false;
	}

	*type = element_type;
	return true;
}


/**
 * Check a node's tag type.
 *
 * \param[in]  node  Node to check tag type of.
 * \param[in]  type  Tag type to test for.
 * \return true if if node has given type, false otherwise.
 */
static inline bool
layout__check_element_type(
		const dom_node *node,
		dom_html_element_type type)
{
	dom_html_element_type element_type;

	if (!layout__get_element_tag(node, &element_type)) {
		return false;
	}

	return element_type == type;
}


/**
 * Helper to get attribute value from a LI node.
 *
 * \param[in]  li_node    DOM node for the LI element;
 * \param[out] value_out  Returns the value on success.
 * \return true if node has value, otherwise false.
 */
static bool
layout__get_li_value(dom_node *li_node, dom_long *value_out)
{
	dom_exception exc;
	dom_long value;
	bool has_value;

	/** \todo
	 * dom_html_li_element_get_value() is rubbish and we can't tell
	 * a lack of value attribute or invalid value from a perfectly
	 * valid '-1'.
	 *
	 * This helps for the common case of no value.  However we should
	 * fix libdom to have some kind of sane interface to get numerical
	 * attributes.
	 */
	exc = dom_element_has_attribute(li_node,
			corestring_dom_value,
			&has_value);
	if (exc != DOM_NO_ERR || has_value == false) {
		return false;
	}

	exc = dom_html_li_element_get_value(
			(dom_html_li_element *)li_node,
			&value);
	if (exc != DOM_NO_ERR) {
		return false;
	}

	*value_out = value;
	return true;
}


/**
 * Helper to get start attribute value from a OL node.
 *
 * \param[in]  ol_node    DOM node for the OL element;
 * \param[out] start_out  Returns the value on success.
 * \return true if node has value, otherwise false.
 */
static bool
layout__get_ol_start(dom_node *ol_node, dom_long *start_out)
{
	dom_exception exc;
	dom_long start;
	bool has_start;

	/** \todo
	 * see layout__get_li_value().
	 */
	exc = dom_element_has_attribute(ol_node,
			corestring_dom_start,
			&has_start);
	if (exc != DOM_NO_ERR || has_start == false) {
		return false;
	}

	exc = dom_html_olist_element_get_start(
			(dom_html_olist_element *)ol_node,
			&start);
	if (exc != DOM_NO_ERR) {
		return false;
	}

	*start_out = start;
	return true;
}


/**
 * Helper to get reversed attribute value from a OL node.
 *
 * \param[in]  ol_node    DOM node for the OL element;
 * \return true if node has reversed, otherwise false.
 */
static bool
layout__get_ol_reversed(dom_node *ol_node)
{
	dom_exception exc;
	bool has_reversed;

	exc = dom_element_has_attribute(ol_node,
			corestring_dom_reversed,
			&has_reversed);
	if (exc != DOM_NO_ERR) {
		return false;
	}

	return has_reversed;
}


/**
 * Get the number of list items for a list owner.
 *
 * \param[in]  list_owner  DOM node to count list items for.
 * \param[in]  count_out   Returns list item count on success.
 * \return true on success, otherwise false.
 */
static bool
layout__get_list_item_count(
		dom_node *list_owner, dom_long *count_out)
{
	dom_html_element_type tag_type;
	dom_exception exc;
	dom_node *child;
	int count;

	if (list_owner == NULL) {
		return false;
	}

	if (!layout__get_element_tag(list_owner, &tag_type)) {
		return false;
	}

	if (tag_type != DOM_HTML_ELEMENT_TYPE_OL &&
	    tag_type != DOM_HTML_ELEMENT_TYPE_UL) {
		return false;
	}

	exc = dom_node_get_first_child(list_owner, &child);
	if (exc != DOM_NO_ERR) {
		return false;
	}

	count = 0;
	while (child != NULL) {
		dom_node *temp_node;

		if (layout__check_element_type(child,
				DOM_HTML_ELEMENT_TYPE_LI)) {
			struct box *child_box;
			if (dom_node_get_user_data(child,
					corestring_dom___ns_key_box_node_data,
					&child_box) != DOM_NO_ERR) {
				dom_node_unref(child);
				return false;
			}

			if (child_box != NULL &&
			    child_box->list_marker != NULL) {
				count++;
			}
		}

		exc = dom_node_get_next_sibling(child, &temp_node);
		dom_node_unref(child);
		if (exc != DOM_NO_ERR) {
			return false;
		}

		child = temp_node;
	}

	*count_out = count;
	return true;
}


/**
 * Handle list item counting, if this is a list owner box.
 *
 * \param[in]  box  Box to do list item counting for.
 */
static void
layout__ordered_list_count(
		struct box *box)
{
	dom_html_element_type tag_type;
	dom_exception exc;
	dom_node *child;
	int step = 1;
	dom_long next;

	if (box->node == NULL) {
		return;
	}

	if (!layout__get_element_tag(box->node, &tag_type)) {
		return;
	}

	if (tag_type != DOM_HTML_ELEMENT_TYPE_OL &&
	    tag_type != DOM_HTML_ELEMENT_TYPE_UL) {
		return;
	}

	next = 1;
	if (tag_type == DOM_HTML_ELEMENT_TYPE_OL) {
		bool have_start = layout__get_ol_start(box->node, &next);
		bool have_reversed = layout__get_ol_reversed(box->node);

		if (have_reversed) {
			step = -1;
		}

		if (!have_start && have_reversed) {
			layout__get_list_item_count(box->node, &next);
		}
	}

	exc = dom_node_get_first_child(box->node, &child);
	if (exc != DOM_NO_ERR) {
		return;
	}

	while (child != NULL) {
		dom_node *temp_node;

		if (layout__check_element_type(child,
				DOM_HTML_ELEMENT_TYPE_LI)) {
			struct box *child_box;

			if (dom_node_get_user_data(child,
					corestring_dom___ns_key_box_node_data,
					&child_box) != DOM_NO_ERR) {
				dom_node_unref(child);
				return;
			}

			if (child_box != NULL &&
			    child_box->list_marker != NULL) {
				dom_long value;
				struct box *marker = child_box->list_marker;
				if (layout__get_li_value(child, &value)) {
					marker->list_value = value;
					next = marker->list_value;
				} else {
					marker->list_value = next;
				}
				next += step;
			}
		}

		exc = dom_node_get_next_sibling(child, &temp_node);
		dom_node_unref(child);
		if (exc != DOM_NO_ERR) {
			return;
		}

		child = temp_node;
	}
}

/**
 * Set up the marker text for a numerical list item.
 *
 * \param[in]  content  The HTML content.
 * \param[in]  box      The list item's main box.
 */
static void
layout__set_numerical_marker_text(
		const html_content *content,
		struct box *box)
{
	struct box *marker = box->list_marker;
	size_t counter_len;
	css_error css_res;
	enum {
		/**
		 * initial length of a list marker buffer
		 *
		 * enough for 9,999,999,999,999,999,999 in decimal
		 * or five characters for 4-byte UTF-8.
		 */
		LIST_MARKER_SIZE = 20,
	};

	marker->text = talloc_array(content->bctx, char, LIST_MARKER_SIZE);
	if (marker->text == NULL) {
		return;
	}

	css_res = css_computed_format_list_style(box->style, marker->list_value,
			marker->text, LIST_MARKER_SIZE, &counter_len);
	if (css_res == CSS_OK) {
		if (counter_len > LIST_MARKER_SIZE) {
			/* Use computed size as marker did not fit in
			 * default allocation. */
			marker->text = talloc_realloc(content->bctx,
					marker->text,
					char,
					counter_len);
			if (marker->text == NULL) {
				return;
			}
			css_computed_format_list_style(box->style,
					marker->list_value, marker->text,
					counter_len, &counter_len);
		}
		marker->length = counter_len;
	}
}

/**
 * Find out if box's style represents a numerical list style type.
 *
 * \param[in]  b  Box with style to test.
 * \return true if box has numerical list style type, false otherwise.
 */
static bool
layout__list_item_is_numerical(
		const struct box *b)
{
	enum css_list_style_type_e t = css_computed_list_style_type(b->style);

	switch (t) {
	case CSS_LIST_STYLE_TYPE_DISC:   /* Fall through. */
	case CSS_LIST_STYLE_TYPE_CIRCLE: /* Fall through. */
	case CSS_LIST_STYLE_TYPE_SQUARE: /* Fall through. */
	case CSS_LIST_STYLE_TYPE_NONE:
		return false;

	default:
		return true;
	}
}

/**
 * Where, relative to the list item, does its first line box start?
 *
 * An outside marker sits against the first LINE of the item's content, not
 * against the item's border edge (CSS 2.1 12.5.1 leaves the exact position
 * undefined but every browser does this). The two differ whenever anything
 * above the first line adds height: abcnews.com's Top Stories puts each
 * headline in an <a> with `margin-top: 16px`, and gluing the bullet to the
 * top of the <li> painted it on a line of its own, 16px above its text.
 *
 * Runs after layout, so the geometry is final: walk the in-flow subtree in
 * document order to the first box that puts something on a line -- text or a
 * replaced object -- and take its y. Floats and absolutes are skipped (they
 * are not lines of this item's flow), and so are line boxes as such: a line
 * whose only occupant is an inline-block atom says nothing about where the
 * TEXT is, and abcnews wraps each headline in exactly such an atom, with the
 * 16px margin inside it. Descending into the atom is what finds the y the
 * bullet should sit against (and what Chrome effectively does: the atom's
 * own baseline is propagated out of it).
 *
 * \param  box  box to search below (initially the list item)
 * \param  y    y of \a box relative to the list item
 * \param  out  updated to the first line of content's y, relative to the item
 * \return true if content was found
 */
static bool
layout_lists_first_line_y(const struct box *box, int y, int *out)
{
	const struct box *child;

	for (child = box->children; child != NULL; child = child->next) {
		if (child->type == BOX_FLOAT_LEFT ||
		    child->type == BOX_FLOAT_RIGHT)
			continue;
		if (child->style != NULL) {
			switch (css_computed_position(child->style)) {
			case CSS_POSITION_ABSOLUTE:
			case CSS_POSITION_FIXED:
				continue;
			default:
				break;
			}
		}

		if (child->object != NULL ||
		    (child->text != NULL && child->length > 0)) {
			*out = y + child->y;
			return true;
		}

		if (layout_lists_first_line_y(child, y + child->y, out))
			return true;
	}

	return false;
}

/**
 * Layout list markers.
 */
static void
layout_lists(const html_content *content, struct box *box)
{
	struct box *child;

	layout__ordered_list_count(box);

	for (child = box->children; child; child = child->next) {
		if (child->list_marker) {
			struct box *marker = child->list_marker;
			int line_y = 0;

			layout_lists_first_line_y(child, 0, &line_y);

			if (layout__list_item_is_numerical(child)) {
				if (marker->text == NULL) {
					layout__set_numerical_marker_text(
							content, child);
				}
			}
			if (marker->object) {
				marker->width =
					content_get_width(marker->object);
				marker->x = -marker->width;
				marker->height =
					content_get_height(marker->object);
				marker->y = line_y + (line_height(
						&content->unit_len_ctx,
						marker->style) -
						marker->height) / 2;
			} else if (marker->text) {
				if (marker->width == UNKNOWN_WIDTH) {
					plot_font_style_t fstyle;
					font_plot_style_from_css(
							&content->unit_len_ctx,
							marker->style,
							&fstyle);
					content->font_func->width(&fstyle,
							marker->text,
							marker->length,
							&marker->width);
					marker->flags |= MEASURED;
				}
				marker->x = -marker->width;
				marker->y = line_y;
				marker->height = line_height(
						&content->unit_len_ctx,
						marker->style);
			} else {
				marker->x = 0;
				marker->y = 0;
				marker->width = 0;
				marker->height = 0;
			}
			/* Gap between marker and content */
			marker->x -= 4;
		}
		layout_lists(content, child);
	}
}


/**
 * Compute box offsets for a relatively or absolutely positioned box with
 * respect to a box.
 *
 * \param  unit_len_ctx           Length conversion context
 * \param  box               box to compute offsets for
 * \param  containing_block  box to compute percentages with respect to
 * \param  top               updated to top offset, or AUTO
 * \param  right             updated to right offset, or AUTO
 * \param  bottom            updated to bottom offset, or AUTO
 * \param  left              updated to left offset, or AUTO
 *
 * See CSS 2.1 9.3.2. containing_block must have width and height.
 */
static void
layout_compute_offsets(const css_unit_ctx *unit_len_ctx,
		       struct box *box,
		       struct box *containing_block,
		       int *top,
		       int *right,
		       int *bottom,
		       int *left)
{
	uint32_t type;
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;

	/* The containing block of an absolutely positioned box may itself
	 * be unlaid -- the same gap the repairs above cover, reached from
	 * the other side. Percentages resolve against nothing then, which
	 * is what a zero-sized containing block gives, and the offsets come
	 * out at the static position. Aborting instead took the browser
	 * down mid-hydration on tv.apple.com. */
	if (containing_block->width == UNKNOWN_WIDTH ||
	    containing_block->width == AUTO ||
	    containing_block->height == AUTO) {
		static int budget = 20;

		if (budget > 0) {
			char b[160];

			budget--;
			snprintf(b, sizeof(b),
				 "CBUNK cb=%p type=%d w=%d h=%d box=%p/t%d\n",
				 (void *) containing_block,
				 (int) containing_block->type,
				 containing_block->width, containing_block->height,
				 (void *) box, box ? (int) box->type : -1);
			nsk_log(b);
		}
		*top = *right = *bottom = *left = AUTO;
		return;
	}

	/* All four resolve with nscss_len2px_pct -- the SAME conversion the
	 * margins on the same box get (layout_find_dimensions()).  Which of
	 * the two roundings is used matters far less than using one of them
	 * for both: the full-bleed idiom
	 * `width:100vw; left:50%; margin-left:-50vw` only lands flush because
	 * the offset and the margin are equal and opposite half-pixels that
	 * cancel, and they cancel only if the same function resolves them.
	 *
	 * nscss_px_trunc() truncates towards zero, so f(-x) == -f(x) and the
	 * cancellation is exact.  These offsets used to round to nearest,
	 * from back when margins still FLOORED and the two halves therefore
	 * needed opposite treatment; once margins moved to truncation the
	 * pairing was broken in the other direction and the band came out a
	 * pixel to the RIGHT of the page instead of a pixel to the left.  On
	 * tests/vidhold.html at a 997px viewport: -50vw is -498.5 and 50% of
	 * the 933px container is 466.5, so the band sat at x=1 with its right
	 * edge at 998 and the page grew a horizontal scrollbar for one pixel
	 * of nothing.  Truncating both gives -498 + 466 = -32, exactly the
	 * 32px of `.pad` padding they have to undo, and the band starts at 0.
	 *
	 * cnn.com's "More from CNN" band is the original of this fixture. */

	/* left */
	type = css_computed_left(box->style, &value, &unit);
	if (type == CSS_LEFT_SET) {
		*left = nscss_len2px_pct(box->style, unit_len_ctx,
				value, unit, containing_block->width);
	} else {
		*left = AUTO;
	}

	/* right */
	type = css_computed_right(box->style, &value, &unit);
	if (type == CSS_RIGHT_SET) {
		*right = nscss_len2px_pct(box->style, unit_len_ctx,
				value, unit, containing_block->width);
	} else {
		*right = AUTO;
	}

	/* top */
	type = css_computed_top(box->style, &value, &unit);
	if (type == CSS_TOP_SET) {
		*top = nscss_len2px_pct(box->style, unit_len_ctx,
				value, unit, containing_block->height);
	} else {
		*top = AUTO;
	}

	/* bottom */
	type = css_computed_bottom(box->style, &value, &unit);
	if (type == CSS_BOTTOM_SET) {
		*bottom = nscss_len2px_pct(box->style, unit_len_ctx,
				value, unit, containing_block->height);
	} else {
		*bottom = AUTO;
	}
}


/**
 * Layout and position an absolutely positioned box.
 *
 * \param  box               absolute box to layout and position
 * \param  containing_block  containing block
 * \param  cx                position of box relative to containing_block
 * \param  cy                position of box relative to containing_block
 * \param  content           memory pool for any new boxes
 * \return  true on success, false on memory exhaustion
 */
/* CSS 2.1 s10.1: the containing block of an absolutely positioned box is the
 * PADDING box of its nearest positioned ancestor, so top/right/bottom/left and
 * percentage sizes resolve against content + padding. layout_absolute() gets
 * that by temporarily widening the container; the box types listed here must
 * therefore cover every kind of box that can BE a containing block.
 *
 * A flex container was missing, so `bottom:0` inside one landed at the bottom
 * of the CONTENT box: apple.com's hero photo
 * (`.tile-image-wrapper{position:absolute;bottom:0;height:570px}` inside
 * `.tile-wrapper{display:flex;padding:54px 0 61px}`) was hoisted 115px -- the
 * container's own padding -- above where it belongs, straight over the
 * headline and the Shop button.
 *
 * BOX_TABLE was missing for the same reason and costs more than a position,
 * because the aspect-ratio idiom puts the WHOLE height in the padding:
 *
 *     .fixedRatioDiv { display: table; position: relative;
 *                      padding-top: 56.25% }   <- the 16:9 box
 *     .wrapper       { position: absolute; top: 0; right: 0;
 *                      bottom: 0; left: 0 }    <- the image goes here
 *
 * With the containing block left at its content height -- zero, always --
 * `top:0;bottom:0` solved to a zero-high wrapper. dailymotion.com's home feed
 * (2026-09-07) picks its thumbnail resolution from that element's measured
 * height, so every one of the forty cards asked for `/x60`, the smallest
 * size the CDN has, and the page drew 106x60 JPEGs blown up to 319 wide. */
static bool layout_abs_cb_is_padding_box(const struct box *cb)
{
	return cb->type == BOX_BLOCK ||
	       cb->type == BOX_INLINE_BLOCK ||
	       cb->type == BOX_TABLE ||
	       cb->type == BOX_TABLE_CELL ||
	       cb->type == BOX_FLEX ||
	       cb->type == BOX_INLINE_FLEX ||
	       cb->type == BOX_GRID ||
	       cb->type == BOX_INLINE_GRID;
}

/**
 * Block-axis offset of an absolute box's static position in a flex/grid parent.
 *
 * CSS Flexbox 4.1: an absolutely-positioned child of a flex container is not
 * a flex item, but its static position is the one it would have as the
 * container's SOLE item, so the container's alignment properties place it.
 * layout_flex.c can only seed the container's content-box corner -- the
 * child's own size is not known until its content has been laid out, in
 * layout_absolute() -- so the offset is added there, from both of the
 * branches that fall back to the static top.
 *
 * Which property owns the vertical axis depends on the direction. In a ROW
 * container the cross axis is vertical, so align-items/align-self place the
 * box; in a COLUMN container the cross axis is horizontal and the vertical
 * axis is the MAIN one, so justify-content places it instead. Reading
 * align-items either way put imgur.com's tag cover 170px down its own hero:
 * `.Cover` is `flex-direction:column; align-items:center`, and its
 * `.TagsCover-bg` -- `position:absolute` with no offsets and a 451px
 * min-height -- was centred in the 792px column, so the cover photo started
 * halfway through the tag's title instead of behind it. In grid containers
 * align-* really is the block axis, so those keep reading align-self.
 *
 * The alignment is against the PARENT, which is where the static position
 * comes from -- not against the containing block. For `position:fixed` the
 * two differ: the containing block is the viewport, but the box still sits
 * where its parent flex line put it. discord.com's header logo and "Log in"
 * button are both fixed inside an `align-items:flex-end` bar, and testing the
 * containing block skipped exactly them.
 *
 * \param  box               the absolutely positioned box, already sized
 * \param  containing_block  its containing block, height inflated to the
 *                           padding box by layout_absolute()
 * \param  height            the box's used content height
 * \param  padding           the box's padding
 * \param  border            the box's borders
 * \return offset to add to the static top, 0 if the parent is not a flex or
 *         grid container or the box is aligned to the cross start
 */
static int layout_abs_flex_block_offset(const struct box *box,
		const struct box *containing_block, int height,
		const int *padding, const struct box_border *border)
{
	const struct box *parent = box->parent;
	int space;

	if (parent == NULL || parent->style == NULL ||
			(parent->type != BOX_FLEX &&
			 parent->type != BOX_INLINE_FLEX &&
			 parent->type != BOX_GRID &&
			 parent->type != BOX_INLINE_GRID)) {
		return 0;
	}

	space = parent->height - height -
			padding[TOP] - padding[BOTTOM] -
			border[TOP].width - border[BOTTOM].width;

	if (parent == containing_block) {
		/* The caller inflated it to the padding box, while the static
		 * top is the content-box origin: take the container's padding
		 * back off to get the space the item is aligned within. */
		space -= parent->padding[TOP] + parent->padding[BOTTOM];
	}

	if (space <= 0) {
		return 0;
	}

	if ((parent->type == BOX_FLEX ||
			parent->type == BOX_INLINE_FLEX) &&
			lh__flex_main_is_horizontal(parent) == false) {
		/* Column container: the vertical axis is the main one, so
		 * the sole item's position along it comes from
		 * justify-content. The distributive values collapse to a
		 * lead for a single item: space-between leaves it at the
		 * start, space-around and space-evenly centre it. */
		switch (lh__justify_content_main(
				css_computed_justify_content(parent->style),
				lh__flex_direction_reversed(parent))) {
		case CSS_JUSTIFY_CONTENT_FLEX_END:
			return lh__flex_direction_reversed(parent) ? 0 : space;

		case CSS_JUSTIFY_CONTENT_CENTER:
		case CSS_JUSTIFY_CONTENT_SPACE_AROUND:
		case CSS_JUSTIFY_CONTENT_SPACE_EVENLY:
			return space / 2;

		default: /* flex-start, normal, space-between */
			return lh__flex_direction_reversed(parent) ? space : 0;
		}
	}

	switch (lh__box_align_self(parent, box)) {
	case CSS_ALIGN_SELF_CENTER:
		return space / 2;

	case CSS_ALIGN_SELF_FLEX_END:
		return space;

	default:
		return 0;
	}
}

/**
 * Inline-axis offset of an absolute box's static position in a flex/grid parent.
 *
 * The horizontal mirror of layout_abs_flex_block_offset(), and reachable for
 * the same reason: layout_flex.c seeds an absolutely-positioned child at the
 * container's content-box corner because its size is not known until
 * layout_absolute() has laid its content out, so the sole-item alignment of
 * css-flexbox-1 4.1 has to be applied here, once there is a width to align.
 *
 * Which property owns the horizontal axis is again the direction's business.
 * In a ROW container it is the MAIN axis, so justify-content places the box;
 * in a COLUMN container it is the cross axis and align-self does. A grid
 * container aligns on the inline axis with justify-self, falling back to the
 * container's justify-items.
 *
 * cbsnews.com's masthead is the case in point: the search magnifier is a
 * `position:absolute` <ul> alone inside a `justify-content:flex-end` <nav>
 * filling the right third of the header grid. Seeded at the nav's left edge
 * and never moved, it sat immediately right of the CBS NEWS logo instead of
 * at the right end of the bar.
 *
 * \param  box               the absolutely positioned box, already sized
 * \param  containing_block  its containing block, width inflated to the
 *                           padding box by layout_absolute()
 * \param  width             the box's used content width
 * \param  padding           the box's padding
 * \param  border            the box's borders
 * 
eturn offset to add to the static left, 0 if the parent is not a flex or
 *         grid container or the box is aligned to the inline start
 */
static int layout_abs_flex_inline_offset(const struct box *box,
		const struct box *containing_block, int width,
		const int *padding, const struct box_border *border)
{
	const struct box *parent = box->parent;
	bool grid;
	int space;

	if (parent == NULL || parent->style == NULL ||
			(parent->type != BOX_FLEX &&
			 parent->type != BOX_INLINE_FLEX &&
			 parent->type != BOX_GRID &&
			 parent->type != BOX_INLINE_GRID)) {
		return 0;
	}

	grid = (parent->type == BOX_GRID || parent->type == BOX_INLINE_GRID);

	space = parent->width - width -
			padding[LEFT] - padding[RIGHT] -
			border[LEFT].width - border[RIGHT].width;

	if (parent == containing_block) {
		/* The caller inflated it to the padding box, while the static
		 * left is the content-box origin: take the container's padding
		 * back off to get the space the item is aligned within. */
		space -= parent->padding[LEFT] + parent->padding[RIGHT];
	}

	if (space <= 0) {
		return 0;
	}

	if (grid) {
		/* The item's own `justify-self` wins; `auto` -- its initial
		 * value -- defers to the container's `justify-items`. The two
		 * properties have separate enumerations in libcss, so each is
		 * read against its own constants. In a left-to-right box
		 * `self-end` and `right` are `end`, and a baseline alignment
		 * takes the start edge. */
		if (box->style != NULL) {
			switch (css_computed_justify_self(box->style) &
					CSS_ALIGN_POSITION_MASK) {
			case CSS_JUSTIFY_SELF_CENTER:
				return space / 2;
			case CSS_JUSTIFY_SELF_END:
			case CSS_JUSTIFY_SELF_SELF_END:
			case CSS_JUSTIFY_SELF_RIGHT:
			case CSS_JUSTIFY_SELF_FLEX_END:
				return space;
			case CSS_JUSTIFY_SELF_AUTO:
			case CSS_JUSTIFY_SELF_NORMAL:
			case CSS_JUSTIFY_SELF_INHERIT:
				break;
			default:
				return 0;
			}
		}

		switch (css_computed_justify_items(parent->style) &
				CSS_ALIGN_POSITION_MASK) {
		case CSS_JUSTIFY_ITEMS_CENTER:
		case CSS_JUSTIFY_ITEMS_LEGACY_CENTER:
			return space / 2;
		case CSS_JUSTIFY_ITEMS_END:
		case CSS_JUSTIFY_ITEMS_SELF_END:
		case CSS_JUSTIFY_ITEMS_RIGHT:
		case CSS_JUSTIFY_ITEMS_LEGACY_RIGHT:
		case CSS_JUSTIFY_ITEMS_FLEX_END:
			return space;
		default:
			return 0;
		}
	}

	if (lh__flex_main_is_horizontal(parent) == false) {
		/* Column container: the horizontal axis is the cross one. */
		switch (lh__box_align_self(parent, box)) {
		case CSS_ALIGN_SELF_CENTER:
			return space / 2;

		case CSS_ALIGN_SELF_FLEX_END:
			return space;

		default:
			return 0;
		}
	}

	/* Row container: the sole item's position along the main axis comes
	 * from justify-content. The distributive values collapse to a lead for
	 * a single item: space-between leaves it at the start, space-around
	 * and space-evenly centre it. */
	switch (lh__justify_content_main(
			css_computed_justify_content(parent->style),
			lh__flex_direction_reversed(parent))) {
	case CSS_JUSTIFY_CONTENT_FLEX_END:
		return lh__flex_direction_reversed(parent) ? 0 : space;

	case CSS_JUSTIFY_CONTENT_CENTER:
	case CSS_JUSTIFY_CONTENT_SPACE_AROUND:
	case CSS_JUSTIFY_CONTENT_SPACE_EVENLY:
		return space / 2;

	default: /* flex-start, normal, space-between */
		return lh__flex_direction_reversed(parent) ? space : 0;
	}
}

static bool
layout_absolute(struct box *box,
		struct box *containing_block,
		int cx, int cy,
		html_content *content)
{
	int static_left, static_top;  /* static position */
	int top, right, bottom, left;
	int width, height, max_width, min_width;
	int max_height, min_height;
	int *margin = box->margin;
	int *padding = box->padding;
	struct box_border *border = box->border;
	int available_width;
	int space;

	assert(box->type == BOX_BLOCK || box->type == BOX_TABLE ||
			box->type == BOX_INLINE_BLOCK ||
			box->type == BOX_FLEX ||
			box->type == BOX_INLINE_FLEX ||
			box->type == BOX_GRID ||
			box->type == BOX_INLINE_GRID);

	/* The static position is where the box would be if it was not
	 * absolutely positioned. The x and y are filled in by
	 * layout_block_context(). */
	static_left = cx + box->x;
	static_top = cy + box->y;

	if (layout_abs_cb_is_padding_box(containing_block)) {
		/* Block level container => temporarily increase containing
		 * block dimensions to include padding (we restore this
		 * again at the end) */
		containing_block->width += containing_block->padding[LEFT] +
				containing_block->padding[RIGHT];
		containing_block->height += containing_block->padding[TOP] +
				containing_block->padding[BOTTOM];
	}

	/* AFTER the inflation above: the containing block of an absolutely
	 * positioned box is the padding box (CSS 2.1 10.1), so a percentage
	 * WIDTH resolves against it too -- not just the offsets. Read from
	 * the un-inflated width, `width:100%` came out short by the
	 * container's horizontal padding, while the 10.3.7 equations below
	 * (which use containing_block->width directly) were already working
	 * in the padding box. vimeo.com's footer button paints its grey pill
	 * with a `::before{position:absolute; left:0; width:100%}` inside a
	 * `padding: 0 20px` button, so the pill stopped 40px short of the
	 * button's right edge and the arrow chip sat outside it on white. */
	available_width = containing_block->width;

	layout_compute_offsets(&content->unit_len_ctx, box, containing_block,
			&top, &right, &bottom, &left);

	/* Pass containing block into layout_find_dimensions via the float
	 * containing block box member. This is unused for absolutely positioned
	 * boxes because a box can't be floated and absolutely positioned. */
	box->float_container = containing_block;
	layout_find_dimensions(&content->unit_len_ctx, available_width, -1,
			box, box->style, &width, &height,
			&max_width, &min_width, &max_height, &min_height,
			margin, padding, border);
	box->float_container = NULL;

	/* A canvas is the one replaced box layout_block_context() cannot size
	 * (it returns early on REPLACE_DIM), so an auto axis has to be
	 * resolved from the bitmap here -- otherwise the shrink-to-fit and
	 * `height = box->height` branches below read a box that was never
	 * measured. */
	if (layout_box_is_canvas(box)) {
		layout_canvas_dimensions(box, &width, &height,
				min_width, max_width, min_height, max_height);
		box->width = width;
		box->height = height;
	}

	/* TEMPORARY (gameLive: the canvases lay out 500x0). */
	if (box->node != NULL) {
		static int budget = 20;
		dom_html_element_type tt = 0;
		dom_html_element_get_tag_type(box->node, &tt);
		if (tt == DOM_HTML_ELEMENT_TYPE_CANVAS && budget > 0) {
			char b[200];
			budget--;
			snprintf(b, sizeof b,
				"ABSCV is=%d obj=%d w=%d h=%d bh=%d "
				"t=%d r=%d bo=%d l=%d minh=%d maxh=%d\n",
				(int) layout_box_is_canvas(box),
				(int) (box->object != NULL),
				width, height, box->height,
				top, right, bottom, left,
				min_height, max_height);
			nsk_log(b);
		}
	}

	/* An absolutely positioned replaced element keeps its used size in the
	 * local `width`/`height`, which is written back to the box at the very
	 * end of this function -- so a percentage that collapsed to 0 against
	 * an indefinite containing block would stomp the intrinsic size that
	 * layout_block_context() derives below. Recover AUTO here too, so the
	 * auto-height branches of 10.6.4 pick up box->height. */
	if (box->object != NULL)
		layout_rescue_collapsed_pct(box, &width, &height);

	/* CSS 2.1 10.3.8: an absolutely positioned REPLACED element does not
	 * use the 10.3.7 equations to find its width -- rule 1 sends it to
	 * 10.3.2, "as for inline replaced elements", so an auto width with a
	 * definite height comes from the intrinsic RATIO. The equations below
	 * shrink-to-fit instead, and box->min_width/max_width for a replaced
	 * box are both its intrinsic width, so the image came out at its full
	 * natural size however short it had been made.
	 *
	 * compressor.io's before/after slider is the case: the "after" half is
	 * `position:absolute; width:auto; height:100%` over a `width:100%`
	 * "before" half. The before image scaled to 940x528, the after one
	 * kept its intrinsic 1280 and the two iguanas no longer lined up
	 * across the divider. layout_get_object_dimensions() already
	 * implements every branch of 10.3.2; it just was not being asked
	 * here. Canvas is excluded because it was sized above. */
	if (box->object != NULL && !layout_box_is_canvas(box)) {
		layout_get_object_dimensions(box, &width, &height,
				min_width, max_width, min_height, max_height,
				available_width);
	}

	/* Every shrink-to-fit branch below reads box->min_width/max_width, and
	 * an UNMEASURED box carries UNKNOWN_MAX_WIDTH (INT_MAX) -- which makes
	 *     min(max(min_width, available_width), max_width)
	 * collapse to the full available width instead of the content width.
	 *
	 * Those two fields are filled in by the layout_minmax_block() pass over
	 * the tree, which an INCREMENTAL re-box does not run across a subtree a
	 * script has just inserted. gitea's clone dropdown was laid out 965px
	 * wide (its max-width) for exactly one frame that way; popper measured
	 * it in that frame, found it overflowed the viewport, clamped it to the
	 * right edge and wrote `right:0; transform: translate(-27px, ...)`.
	 * The popup then settled to its real 267px but stayed pinned to that
	 * right edge, landing 285px right of the Code button (2026-08-15).
	 *
	 * Measuring here is cheap and self-limiting: layout_minmax_block()
	 * memoises on max_width, so this runs only for a box nothing has
	 * measured yet and is a no-op on every later pass. */
	if (box->max_width == UNKNOWN_MAX_WIDTH && content != NULL) {
		layout_minmax_block(box, content->font_func, content);

		{ char b[120];
		  static int budget = 40;

		  if (budget > 0) {
			budget--;
			snprintf(b, sizeof b,
				 "ABSMEASURE late min=%d max=%d avail=%d\n",
				 box->min_width, box->max_width,
				 available_width);
			nsk_log(b);
		  } }
	}

	/* 10.3.7 */
	NSLOG(layout, DEBUG,
	      "%i + %i + %i + %i + %i + %i + %i + %i + %i = %i",
	      left, margin[LEFT], border[LEFT].width, padding[LEFT], width,
	      padding[RIGHT], border[RIGHT].width, margin[RIGHT], right,
	      containing_block->width);


	if (left == AUTO && width == AUTO && right == AUTO) {
		if (margin[LEFT] == AUTO)
			margin[LEFT] = 0;
		if (margin[RIGHT] == AUTO)
			margin[RIGHT] = 0;
		left = static_left;

		width = min(max(box->min_width, available_width),
			box->max_width);
		width -= box->margin[LEFT] + box->border[LEFT].width +
			box->padding[LEFT] + box->padding[RIGHT] +
			box->border[RIGHT].width + box->margin[RIGHT];

		/* Adjust for {min|max}-width */
		if (max_width >= 0 && width > max_width) width = max_width;
		if (width < min_width) width = min_width;

		/* The static position of an absolute child of a FLEX or GRID
		 * container is where it would sit as that container's sole
		 * item (css-flexbox-1 4.1), so the container's inline-axis
		 * alignment applies to it. */
		left += layout_abs_flex_inline_offset(box, containing_block,
				width, padding, border);

		right = containing_block->width -
			left -
			margin[LEFT] - border[LEFT].width - padding[LEFT] -
			width -
			padding[RIGHT] - border[RIGHT].width - margin[RIGHT];
	} else if (left != AUTO && width != AUTO && right != AUTO) {

		/* Adjust for {min|max}-width */
		if (max_width >= 0 && width > max_width) width = max_width;
		if (min_width >  0 && width < min_width) width = min_width;

		if (margin[LEFT] == AUTO && margin[RIGHT] == AUTO) {
			space = containing_block->width -
					left - border[LEFT].width -
					padding[LEFT] - width - padding[RIGHT] -
					border[RIGHT].width - right;
			if (space < 0) {
				margin[LEFT] = 0;
				margin[RIGHT] = space;
			} else {
				margin[LEFT] = margin[RIGHT] = space / 2;
			}
		} else if (margin[LEFT] == AUTO) {
			margin[LEFT] = containing_block->width -
					left - border[LEFT].width -
					padding[LEFT] - width - padding[RIGHT] -
					border[RIGHT].width - margin[RIGHT] -
					right;
		} else if (margin[RIGHT] == AUTO) {
			margin[RIGHT] = containing_block->width -
					left - margin[LEFT] -
					border[LEFT].width -
					padding[LEFT] - width - padding[RIGHT] -
					border[RIGHT].width - right;
		} else {
			right = containing_block->width -
					left - margin[LEFT] -
					border[LEFT].width -
					padding[LEFT] - width - padding[RIGHT] -
					border[RIGHT].width - margin[RIGHT];
		}
	} else {
		if (margin[LEFT] == AUTO)
			margin[LEFT] = 0;
		if (margin[RIGHT] == AUTO)
			margin[RIGHT] = 0;

		if (left == AUTO && width == AUTO && right != AUTO) {
			available_width -= right;

			width = min(max(box->min_width, available_width),
				box->max_width);
			width -= box->margin[LEFT] + box->border[LEFT].width +
				box->padding[LEFT] + box->padding[RIGHT] +
				box->border[RIGHT].width + box->margin[RIGHT];

			/* Adjust for {min|max}-width */
			if (max_width >= 0 && width > max_width)
				width = max_width;
			if (width < min_width)
				width = min_width;

			left = containing_block->width -
					margin[LEFT] - border[LEFT].width -
					padding[LEFT] - width - padding[RIGHT] -
					border[RIGHT].width - margin[RIGHT] -
					right;
		} else if (left == AUTO && width != AUTO && right == AUTO) {

			/* Adjust for {min|max}-width */
			if (max_width >= 0 && width > max_width)
				width = max_width;
			if (min_width >  0 && width < min_width)
				width = min_width;

			left = static_left;

			/* Same sole-item static position as the branch above
			 * (css-flexbox-1 4.1). */
			left += layout_abs_flex_inline_offset(box,
					containing_block, width,
					padding, border);

			right = containing_block->width -
					left - margin[LEFT] -
					border[LEFT].width -
					padding[LEFT] - width - padding[RIGHT] -
					border[RIGHT].width - margin[RIGHT];
		} else if (left != AUTO && width == AUTO && right == AUTO) {
			available_width -= left;

			width = min(max(box->min_width, available_width),
				box->max_width);
			width -= box->margin[LEFT] + box->border[LEFT].width +
				box->padding[LEFT] + box->padding[RIGHT] +
				box->border[RIGHT].width + box->margin[RIGHT];

			/* Adjust for {min|max}-width */
			if (max_width >= 0 && width > max_width)
				width = max_width;
			if (width < min_width)
				width = min_width;

			right = containing_block->width -
					left - margin[LEFT] -
					border[LEFT].width -
					padding[LEFT] - width - padding[RIGHT] -
					border[RIGHT].width - margin[RIGHT];
		} else if (left == AUTO && width != AUTO && right != AUTO) {

			/* Adjust for {min|max}-width */
			if (max_width >= 0 && width > max_width)
				width = max_width;
			if (width < min_width)
				width = min_width;

			left = containing_block->width -
					margin[LEFT] - border[LEFT].width -
					padding[LEFT] - width - padding[RIGHT] -
					border[RIGHT].width - margin[RIGHT] -
					right;
		} else if (left != AUTO && width == AUTO && right != AUTO) {
			width = containing_block->width -
					left - margin[LEFT] -
					border[LEFT].width -
					padding[LEFT] - padding[RIGHT] -
					border[RIGHT].width - margin[RIGHT] -
					right;

			/* Adjust for {min|max}-width */
			if (max_width >= 0 && width > max_width)
				width = max_width;
			if (width < min_width)
				width = min_width;

		} else if (left != AUTO && width != AUTO && right == AUTO) {

			/* Adjust for {min|max}-width */
			if (max_width >= 0 && width > max_width)
				width = max_width;
			if (width < min_width)
				width = min_width;

			right = containing_block->width -
					left - margin[LEFT] -
					border[LEFT].width -
					padding[LEFT] - width - padding[RIGHT] -
					border[RIGHT].width - margin[RIGHT];
		}
	}

	NSLOG(layout, DEBUG,
	      "%i + %i + %i + %i + %i + %i + %i + %i + %i = %i",
	      left, margin[LEFT], border[LEFT].width, padding[LEFT], width,
	      padding[RIGHT], border[RIGHT].width, margin[RIGHT], right,
	      containing_block->width);

	box->x = left + margin[LEFT] + border[LEFT].width - cx;
	if (layout_abs_cb_is_padding_box(containing_block)) {
		/* Block-level ancestor => reset container's width */
		containing_block->width -= containing_block->padding[LEFT] +
				containing_block->padding[RIGHT];
	} else {
		/** \todo inline ancestors */
	}
	box->width = width;

	/* 10.6.4: with `top` and `bottom` both given and height auto, the
	 * height is solved from the containing block and the auto margins are
	 * zero. That is done in the 10.6.4 block below -- but only AFTER the
	 * content has been laid out, which is too late for a box whose own
	 * layout depends on its cross size. A flex container laid out against
	 * an AUTO height sizes its line to the content, so align-items sees no
	 * free space and every item stays at the top. netflix.com's language
	 * picker draws its chevron in a `top:0;bottom:0;align-items:center`
	 * overlay: 25px tall once the insets were applied, but aligned as if it
	 * were the chevron's own 14px, leaving the arrow above centre. Solve
	 * the height here so the content sees the real one. The block below
	 * then takes its over-constrained branch and recomputes `bottom`,
	 * which is the value CSS says to ignore. */
	if (height == AUTO && top != AUTO && bottom != AUTO &&
			containing_block->height != AUTO &&
			box->object == NULL) {
		/* A replaced element with an auto height uses its intrinsic
		 * one instead (10.6.5), so it is left alone. */
		if (margin[TOP] == AUTO)
			margin[TOP] = 0;
		if (margin[BOTTOM] == AUTO)
			margin[BOTTOM] = 0;

		height = containing_block->height -
				top - margin[TOP] - border[TOP].width -
				padding[TOP] - padding[BOTTOM] -
				border[BOTTOM].width - margin[BOTTOM] -
				bottom;
		if (height < 0)
			height = 0;
	}

	/* A declared `aspect-ratio` on an ABSOLUTELY positioned box, whose
	 * inline size is now known and whose block size is still auto. The
	 * in-flow path does this in layout_block_find_dimensions() and floats
	 * in layout_float_find_dimensions(); an out-of-flow box reached
	 * neither, so the property was silently ignored on it.
	 *
	 * A decorative pseudo-element pinned to a corner is the common shape:
	 * www.firefox.com hangs its fox off the hero with
	 * `.fl-home-intro:before{position:absolute; inline-size:940px;
	 * aspect-ratio:4/3; inset-block-end:-414px; background:url(kit-tail)}`
	 * -- nothing else gives it a height, so the box came out 940x0 and the
	 * fox never appeared.
	 *
	 * Only when the block size is not already over-constrained: with both
	 * `top` and `bottom` given the block above has solved it from the
	 * containing block, and CSS Sizing 4 says the insets win over the
	 * ratio. A replaced box takes its ratio from the object instead
	 * (layout_get_object_dimensions(), called earlier). */
	if (height == AUTO && width != AUTO &&
			lh__box_is_object(box) == false) {
		int ar_num = 0, ar_den = 0;

		if (layout_get_declared_ratio(box, &ar_num, &ar_den) &&
				ar_num > 0) {
			height = (int) (((int64_t) width * ar_den) / ar_num);
			if (min_height > 0 && height < min_height)
				height = min_height;
			if (max_height >= 0 && height > max_height)
				height = max_height;
		}
	}

	box->height = height;

	if (box->type == BOX_BLOCK || box->type == BOX_INLINE_BLOCK ||
			box->object || box->flags & IFRAME) {
		if (!layout_block_context(box, -1, content))
			return false;
	} else if (box->type == BOX_TABLE) {
		/* layout_table also expects the containing block to be
		 * stored in the float_container field */
		box->float_container = containing_block;
		/* \todo  layout_table considers margins etc. again */
		if (!layout_table(box, width, content))
			return false;
		box->float_container = NULL;
		layout_solve_width(box, box->parent->width, box->width, 0, 0,
				-1, -1);
	} else if (box->type == BOX_FLEX || box->type == BOX_INLINE_FLEX) {
		/* layout_table also expects the containing block to be
		 * stored in the float_container field */
		box->float_container = containing_block;
		if (!layout_flex(box, width, content))
			return false;
		box->float_container = NULL;
	} else if (box->type == BOX_GRID || box->type == BOX_INLINE_GRID) {
		box->float_container = containing_block;
		if (!layout_grid(box, width, content))
			return false;
		box->float_container = NULL;
	}

	/* Clamp the content height NOW, not only at the end of this function.
	 * Everything below that solves an offset from `bottom` reads
	 * box->height back, so an unclamped one puts the box at the wrong
	 * place and the later clamp cannot undo it -- the box ends up the
	 * right size, positioned as if it were the size it is not.
	 *
	 * brave.com's `bottom-0 left-0 w-full max-h-[140px]` wave graphic is
	 * the case: its SVG scales to 277px at the card's width, so `top` came
	 * out 137px too small and the waves were drawn hanging out of the top
	 * of the card instead of sitting along its bottom edge.
	 *
	 * The containing block is still inflated to its padding box here,
	 * which is what a percentage max-height on an absolute box resolves
	 * against (CSS 2.1 10.5). */
	if (height == AUTO) {
		layout_apply_minmax_height(&content->unit_len_ctx, box,
				containing_block);
	}

	/* 10.6.4 */
	NSLOG(layout, DEBUG,
	      "%i + %i + %i + %i + %i + %i + %i + %i + %i = %i",
	      top, margin[TOP], border[TOP].width, padding[TOP], height,
	      padding[BOTTOM], border[BOTTOM].width, margin[BOTTOM], bottom,
	      containing_block->height);

	/* 10.6.5: a REPLACED element's `height:auto` is its intrinsic height,
	 * so with both `top` and `bottom` given the box is over-constrained
	 * rather than stretched -- 10.6.4 then applies to it like any box with
	 * a definite height, which is what gives an auto margin the leftover
	 * space to absorb. Resolving it here rather than in the auto-height
	 * arm below is the difference: that arm has already forced auto
	 * margins to zero.
	 *
	 * discord.com's hero pins a 114x152 character inside the 401px
	 * artwork with `top:0; bottom:0; margin-top:auto`. Solving for the
	 * height drew her 401px tall, stretched over two and a half times her
	 * own height; ignoring `bottom` alone drew her at the right size but
	 * at the TOP of the artwork, where the page has no character at all --
	 * the 249px auto margin is what belongs her at the bottom. */
	if (height == AUTO && top != AUTO && bottom != AUTO &&
			(box->object != NULL || (box->flags & REPLACE_DIM))) {
		height = box->height;
	}

	if (top == AUTO && height == AUTO && bottom == AUTO) {
		top = static_top;
		height = box->height;
		if (margin[TOP] == AUTO)
			margin[TOP] = 0;
		if (margin[BOTTOM] == AUTO)
			margin[BOTTOM] = 0;

		/* Same sole-item static position as the auto-top branch
		 * below, which a box with no height of its own never reaches.
		 * discord.com's header is `display:flex; align-items:flex-end`
		 * and its "Log in" button is a `position:fixed` box with
		 * neither offset nor height: bottom-aligned onto the same 70px
		 * line as the nav everywhere else, it was pinned to the top of
		 * the bar here. */
		top += layout_abs_flex_block_offset(box, containing_block,
				height, padding, border);

		bottom = containing_block->height -
				top - margin[TOP] - border[TOP].width -
				padding[TOP] - height - padding[BOTTOM] -
				border[BOTTOM].width - margin[BOTTOM];
	} else if (top != AUTO && height != AUTO && bottom != AUTO) {
		if (margin[TOP] == AUTO && margin[BOTTOM] == AUTO) {
			space = containing_block->height -
					top - border[TOP].width - padding[TOP] -
					height - padding[BOTTOM] -
					border[BOTTOM].width - bottom;
			margin[TOP] = margin[BOTTOM] = space / 2;
		} else if (margin[TOP] == AUTO) {
			margin[TOP] = containing_block->height -
					top - border[TOP].width - padding[TOP] -
					height - padding[BOTTOM] -
					border[BOTTOM].width - margin[BOTTOM] -
					bottom;
		} else if (margin[BOTTOM] == AUTO) {
			margin[BOTTOM] = containing_block->height -
					top - margin[TOP] - border[TOP].width -
					padding[TOP] - height -
					padding[BOTTOM] - border[BOTTOM].width -
					bottom;
		} else {
			bottom = containing_block->height -
					top - margin[TOP] - border[TOP].width -
					padding[TOP] - height -
					padding[BOTTOM] - border[BOTTOM].width -
					margin[BOTTOM];
		}
	} else {
		if (margin[TOP] == AUTO)
			margin[TOP] = 0;
		if (margin[BOTTOM] == AUTO)
			margin[BOTTOM] = 0;
		if (top == AUTO && height == AUTO && bottom != AUTO) {
			height = box->height;
			top = containing_block->height -
					margin[TOP] - border[TOP].width -
					padding[TOP] - height -
					padding[BOTTOM] - border[BOTTOM].width -
					margin[BOTTOM] - bottom;
		} else if (top == AUTO && height != AUTO && bottom == AUTO) {
			top = static_top;
			/* A replaced element (e.g. <img>) laid out as an inline
			 * block picks up a baseline-relative static position:
			 * its box top ends up ~ascent above the line, i.e. a
			 * large negative offset. For an absolutely-positioned
			 * replaced box with auto top+bottom that is wrong -- the
			 * static top should be the top of the containing block's
			 * content, not above it. This is exactly the padding-box
			 * aspect-ratio image idiom (`position:absolute;
			 * height:100%` in a `padding-bottom:NN%` box), which
			 * would otherwise render the image floating above its
			 * frame. Clamp the static top to the container top. */
			if (box->object != NULL && top < 0)
				top = 0;

			/* The static position of an absolute child of a FLEX
			 * or GRID container is where it would sit as that
			 * container's sole item (css-flexbox 1 s4.1), so the
			 * container's align-items applies to it. netflix.com's
			 * language picker puts its globe in a
			 * `position:absolute; left:0.75rem` box with no `top`,
			 * inside an `align-items:center` inline-flex: it sat at
			 * the top of the 28px field instead of centred beside
			 * the label. */
			top += layout_abs_flex_block_offset(box,
					containing_block, height,
					padding, border);

			bottom = containing_block->height -
					top - margin[TOP] - border[TOP].width -
					padding[TOP] - height -
					padding[BOTTOM] - border[BOTTOM].width -
					margin[BOTTOM];
		} else if (top != AUTO && height == AUTO && bottom == AUTO) {
			height = box->height;
			bottom = containing_block->height -
					top - margin[TOP] - border[TOP].width -
					padding[TOP] - height -
					padding[BOTTOM] - border[BOTTOM].width -
					margin[BOTTOM];
		} else if (top == AUTO && height != AUTO && bottom != AUTO) {
			top = containing_block->height -
					margin[TOP] - border[TOP].width -
					padding[TOP] - height -
					padding[BOTTOM] - border[BOTTOM].width -
					margin[BOTTOM] - bottom;
		} else if (top != AUTO && height == AUTO && bottom != AUTO) {
			height = containing_block->height -
					top - margin[TOP] - border[TOP].width -
					padding[TOP] - padding[BOTTOM] -
					border[BOTTOM].width - margin[BOTTOM] -
					bottom;
		} else if (top != AUTO && height != AUTO && bottom == AUTO) {
			bottom = containing_block->height -
					top - margin[TOP] - border[TOP].width -
					padding[TOP] - height -
					padding[BOTTOM] - border[BOTTOM].width -
					margin[BOTTOM];
		}
	}

	NSLOG(layout, DEBUG,
	      "%i + %i + %i + %i + %i + %i + %i + %i + %i = %i",
	      top, margin[TOP], border[TOP].width, padding[TOP], height,
	      padding[BOTTOM], border[BOTTOM].width, margin[BOTTOM], bottom,
	      containing_block->height);

	box->y = top + margin[TOP] + border[TOP].width - cy;
	if (layout_abs_cb_is_padding_box(containing_block)) {
		/* Block-level ancestor => reset container's height */
		containing_block->height -= containing_block->padding[TOP] +
				containing_block->padding[BOTTOM];
	} else {
		/** \todo Inline ancestors */
	}
	box->height = height;
	layout_apply_minmax_height(&content->unit_len_ctx, box, containing_block);

	/* TEMPORARY (gameLive). */
	if (box->node != NULL) {
		static int budget = 20;
		dom_html_element_type tt = 0;
		dom_html_element_get_tag_type(box->node, &tt);
		if (tt == DOM_HTML_ELEMENT_TYPE_CANVAS && budget > 0) {
			char b[120];
			budget--;
			snprintf(b, sizeof b, "ABSCVEND w=%d h=%d y=%d\n",
				box->width, box->height, box->y);
			nsk_log(b);
		}
	}

	return true;
}


/**
 * Recursively layout and position absolutely positioned boxes.
 *
 * \param  box               tree of boxes to layout
 * \param  containing_block  current containing block
 * \param  cx                position of box relative to containing_block
 * \param  cy                position of box relative to containing_block
 * \param  fixed_block       containing block for `position: fixed` descendants
 * \param  fcx               position of box relative to fixed_block
 * \param  fcy               position of box relative to fixed_block
 * \param  content           memory pool for any new boxes
 * \return  true on success, false on memory exhaustion
 */
static bool
layout_position_absolute_inner(struct box *box,
			 struct box *containing_block,
			 int cx, int cy,
			 struct box *fixed_block,
			 int fcx, int fcy,
			 html_content *content);

/**
 * The `position: relative` INLINE that is an absolute box's containing block.
 *
 * Box construction flattens an inline element's children into the inline
 * container it sits in, bracketed by its BOX_INLINE and BOX_INLINE_END, so an
 * absolutely positioned descendant of a relative inline is no longer its
 * child by the time layout runs -- there is nothing in the box tree left to
 * say where it came from. The DOM still knows, so ask it: walk the abs box's
 * ancestors and take the first one that both has a box and is positioned.
 *
 * Anything other than an INLINE ends the walk with no answer, because the
 * ordinary containing-block recursion already handles those correctly.
 *
 * \param abs     the absolutely positioned box
 * \param parent  the box whose children are being walked, i.e. the block the
 *                abs box was appended to; the offset is measured to this
 * \param ox      updated with the inline's x offset within \a parent
 * \param oy      updated with the inline's y offset within \a parent
 * \return the containing block to use, or NULL for the usual rules
 */
static struct box *
layout_abs_rel_inline(struct box *abs, struct box *parent, int *ox, int *oy)
{
	dom_node *n;
	struct box *rel = NULL;
	struct box *b;
	int x = 0, y = 0;

	if (abs->node == NULL) {
		return NULL;
	}

	for (n = dom_node_ref(abs->node); n != NULL; ) {
		dom_node *p = NULL;
		dom_node_type type;

		if (dom_node_get_parent_node(n, &p) != DOM_NO_ERR) {
			p = NULL;
		}
		dom_node_unref(n);
		n = p;

		if (n == NULL ||
		    dom_node_get_node_type(n, &type) != DOM_NO_ERR ||
		    type != DOM_ELEMENT_NODE) {
			break;
		}

		b = box_for_node(n);
		if (b == NULL) {
			continue;	/* display:contents and the like */
		}
		if (b->type != BOX_INLINE) {
			break;		/* a block: the usual rules apply */
		}
		if (b->style != NULL && css_computed_position(b->style) !=
				CSS_POSITION_STATIC) {
			rel = b;
			break;
		}
	}
	if (n != NULL) {
		dom_node_unref(n);
	}

	if (rel == NULL) {
		return NULL;
	}

	/* Sum the offsets between the inline and the block it is laid out in.
	 * If the walk does not arrive at `parent` the two are not in the same
	 * coordinate space, and there is nothing sensible to subtract. */
	for (b = rel->parent; b != NULL && b != parent; b = b->parent) {
		x += b->x;
		y += b->y;
	}
	if (b != parent) {
		return NULL;
	}

	*ox = x + rel->x;
	*oy = y + rel->y;

	return rel;
}

/**
 * The width of an INLINE acting as an absolute box's containing block.
 *
 * CSS 2.1 10.1.4.1: it is the bounding box of the inline's own fragments --
 * from the leading edge of the first to the trailing edge of the last -- not
 * the zero `width` an opening BOX_INLINE carries (an inline's width lives in
 * the boxes between it and its BOX_INLINE_END, which is where the layout puts
 * the text and the images).
 *
 * Reading the zero made every percentage offset resolve to nothing, so a
 * dropdown centred on its trigger with the usual
 * `left: 50%; transform: translateX(-50%)` was placed half its own width to
 * the LEFT of it: kolibrios.org's language menu hung 12px off the flag it
 * belongs to, and it is 12px because that is half the flag's 24px span.
 *
 * \param rel the positioned inline
 * \return its fragment width, or -1 to leave the box's own alone
 */
static int layout_inline_cb_width(struct box *rel)
{
	struct box *end = rel->inline_end;
	int w;

	if (end == NULL)
		return -1;

	/* One line only: a wrapped inline has fragments on several, and the
	 * spec's bounding box is not something this can reconstruct from the
	 * box tree. The single-fragment case is what a positioned inline
	 * almost always is -- a trigger for the box it contains. */
	if (end->y != rel->y)
		return -1;

	w = (end->x + end->width) - rel->x;

	return (w > 0) ? w : -1;
}

static bool
layout_position_absolute(struct box *box,
			 struct box *containing_block,
			 int cx, int cy,
			 struct box *fixed_block,
			 int fcx, int fcy,
			 html_content *content)
{
	uint64_t nsk_t0 = nsk_prof_begin_once(NSK_PROF_LAY_ABS);
	bool nsk_r = layout_position_absolute_inner(box, containing_block, cx, cy,
			fixed_block, fcx, fcy, content);
	nsk_prof_end_once(NSK_PROF_LAY_ABS, nsk_t0);
	return nsk_r;
}

static bool layout_has_block_inset(const struct box *box);

static bool
layout_position_absolute_inner(struct box *box,
			 struct box *containing_block,
			 int cx, int cy,
			 struct box *fixed_block,
			 int fcx, int fcy,
			 html_content *content)
{
	struct box *c;

	for (c = box->children; c; c = c->next) {

		if ((c->type == BOX_BLOCK || c->type == BOX_TABLE ||
				c->type == BOX_INLINE_BLOCK ||
				c->type == BOX_FLEX ||
				c->type == BOX_INLINE_FLEX ||
				c->type == BOX_GRID ||
				c->type == BOX_INLINE_GRID) &&
				(css_computed_position(c->style) ==
						CSS_POSITION_ABSOLUTE ||
				 css_computed_position(c->style) ==
						CSS_POSITION_FIXED)) {
			struct box *cb = containing_block;
			int acx = cx, acy = cy;
			int rel_w = -1;
			int32_t nsk_z;
			bool fixed = css_computed_position(c->style) ==
					CSS_POSITION_FIXED;

			/* Census for the paint side (html_content::nsk_nfixed
			 * and ::nsk_nnegz): redraw.c gates page-sized walks --
			 * the fixed hunts, the neg-below-bg collections, the
			 * per-child fixed tests -- on these usually-zero
			 * counts. Unlike has_fixed_boxes below, zero-area
			 * boxes count here: a collapsed portal wrapper still
			 * paints its overflowing subtree. */
			if (fixed) {
				content->nsk_nfixed++;
			}
			if (css_computed_z_index(c->style, &nsk_z) ==
					CSS_Z_INDEX_SET && nsk_z < 0) {
				content->nsk_nnegz++;
			}

			/* A `position: fixed` box takes the VIEWPORT as its
			 * containing block; unlike an absolute one it is not
			 * captured by a merely `position: relative` ancestor
			 * (CSS 2.1 10.1 -- only a transform/filter/perspective
			 * ancestor does that, and none of those are laid out
			 * here). bing.com puts its search box and page dimmer,
			 * both `position: fixed; left: 0; right: 0`, inside
			 * `.hp_cont { position: relative; width: 80% }`: sized
			 * against that 797px box instead of the 997px window,
			 * the box came out narrow and 100px off centre. */
			if (fixed) {
				cb = fixed_block;
				acx = fcx;
				acy = fcy;
			}

			if (!fixed) {
				/* A positioned INLINE ancestor is the
				 * containing block, and box construction has
				 * flattened it out of reach -- see
				 * layout_abs_rel_inline(). brave.com's
				 * accordion +/- icons and Bootstrap 5's
				 * dropdown menus are both this shape, and
				 * without it they pile up at the document
				 * origin, sized against the whole page.
				 *
				 * layout_absolute() takes the offset of the
				 * box's PARENT from the containing block and
				 * subtracts it again to leave box->x/y
				 * parent-relative, so pass the negated offset
				 * of the inline within that parent. */
				int rox = 0, roy = 0;
				struct box *rel = layout_abs_rel_inline(c, box,
						&rox, &roy);

				if (rel != NULL) {
					cb = rel;
					acx = -rox;
					acy = -roy;
					rel_w = layout_inline_cb_width(rel);
				}
			}

			if (fixed) {
				/* The containing block of a fixed box is the
				 * VIEWPORT, and `fixed_block` is the root box
				 * -- whose height is the whole document once
				 * layout has run. Resolving against that made
				 * every `height:100%` / `top:0;bottom:0`
				 * overlay as tall as the page and dropped
				 * `bottom:N` boxes at the page's bottom edge:
				 * samsung.com's popups and drawer came out
				 * 20076px tall, the "go to top" button landed
				 * ~950px below the footer, and each grew the
				 * document that the next one measured itself
				 * against. Lend the root its viewport height
				 * for the duration of the call.
				 *
				 * Both ways: a root SHORTER than the window is
				 * just as wrong, and it is the common shape on
				 * an app whose every panel is out of flow --
				 * youtube.com's <html> box is 0 tall, so
				 * `ytd-mini-guide-renderer{position:fixed;
				 * top:56px;bottom:0}` solved 10.6.4 as
				 * 0 - 56 - 0 and the icon rail was laid out
				 * zero high. The viewport is the containing
				 * block; its height is the window's, taller
				 * document or shorter. */
				int doc_h = cb->height;
				int vp_h = content->layout_viewport_height;
				bool clamp = (vp_h > 0 && cb == fixed_block &&
						doc_h != vp_h);

				if (clamp) {
					cb->height = vp_h;
				}
				if (!layout_absolute(c, cb, acx, acy,
						content)) {
					if (clamp) {
						cb->height = doc_h;
					}
					return false;
				}
				if (clamp) {
					cb->height = doc_h;
				}
			} else if (rel_w >= 0) {
				/* Lend the inline its fragment width for the
				 * duration of the call; the box's own width is
				 * zero by construction and everything else
				 * reads it that way. */
				int was = cb->width;
				bool ok;

				cb->width = rel_w;
				ok = layout_absolute(c, cb, acx, acy, content);
				cb->width = was;
				if (!ok)
					return false;
			} else if (cb == box &&
					(c->grid_abs_w >= 0 ||
					 c->grid_abs_h >= 0)) {
				/* CSS Grid 1 s9: this child's containing block
				 * is its grid AREA, not the container's
				 * padding box.  layout_grid.c has already put
				 * the area's origin in c->x/c->y (which is
				 * where an `auto` inset reads the static
				 * position from); lend the container the
				 * area's size so percentages and insets
				 * resolve against it too.
				 *
				 * The size lent is a CONTENT width, because
				 * layout_absolute() inflates it by the
				 * container's padding to reach the padding box
				 * it works in. */
				int was_w = cb->width, was_h = cb->height;
				bool ok;

				if (c->grid_abs_w >= 0) {
					cb->width = c->grid_abs_w -
						cb->padding[LEFT] -
						cb->padding[RIGHT];
				}
				if (c->grid_abs_h >= 0) {
					cb->height = c->grid_abs_h -
						cb->padding[TOP] -
						cb->padding[BOTTOM];
				}
				ok = layout_absolute(c, cb, acx, acy, content);
				cb->width = was_w;
				cb->height = was_h;
				if (!ok)
					return false;
			} else if (!layout_absolute(c, cb, acx, acy, content))
				return false;

			/* A page with a fixed box on it cannot be scrolled by
			 * blitting the pixels already on screen: everything the
			 * blit moves is exactly what a fixed box must not do.
			 * Only boxes with an area count -- a collapsed modal
			 * root is on most pages and would cost every one of them
			 * a full repaint per scroll step. */
			if (fixed && c->width > 0 && c->height > 0) {
				content->has_fixed_boxes = true;
			}

			if (!layout_position_absolute(c, c, 0, 0,
					fixed_block, fcx + c->x, fcy + c->y,
					content))
				return false;
		} else if (c->style &&
				(css_computed_position(c->style) ==
					CSS_POSITION_RELATIVE ||
				 css_computed_position(c->style) ==
					CSS_POSITION_STICKY)) {
			/* `sticky` is a positioned value: it is the containing
			 * block of its absolute descendants exactly as
			 * `relative` is, and the painter already agrees
			 * (html_box_is_abs_container()). Letting it fall to
			 * the in-flow leg below handed those descendants an
			 * ancestor further up -- usually the root.
			 *
			 * airbnb.com's header wrapper is
			 * `{position:sticky;top:0}` and holds the search
			 * `<form>`, which is `{position:absolute;top:0;
			 * height:100%}`. Resolved against the root the form
			 * came out 997x4711 -- the whole document -- and,
			 * painting nothing, sat invisibly over the page: every
			 * click below the header landed on the form instead of
			 * on the listing card or footer link underneath. */
			if (!layout_position_absolute(c, c, 0, 0,
					fixed_block, fcx + c->x, fcy + c->y,
					content))
				return false;

			/* A sticky box with an inset moves under the scroll,
			 * exactly like a fixed one -- so the window may not
			 * scroll it by blitting the pixels already on screen
			 * either, or a stuck header smears up the page.
			 * Only one that can actually stick counts: `sticky`
			 * with no inset at all is just a positioned box and
			 * every page that uses it for that alone would pay a
			 * full repaint per scroll step for nothing. */
			if (css_computed_position(c->style) ==
					CSS_POSITION_STICKY &&
			    c->width > 0 && c->height > 0 &&
			    layout_has_block_inset(c)) {
				content->has_fixed_boxes = true;
			}
		} else {
			int px, py;
			if (c->style && (css_computed_float(c->style) ==
						CSS_FLOAT_LEFT ||
					css_computed_float(c->style) ==
						CSS_FLOAT_RIGHT)) {
				/* Float x/y coords are relative to nearest
				 * ansestor with float_children, rather than
				 * relative to parent. Need to get x/y relative
				 * to parent */
				struct box *p;
				px = c->x;
				py = c->y;
				for (p = box->parent; p && !p->float_children;
						p = p->parent) {
					px -= p->x;
					py -= p->y;
				}
			} else {
				/* Not a float, so box x/y coords are relative
				 * to parent */
				px = c->x;
				py = c->y;
			}
			if (!layout_position_absolute(c, containing_block,
					cx + px, cy + py,
					fixed_block, fcx + px, fcy + py,
					content))
				return false;
		}
	}

	return true;
}


/**
 * Is this box's height definite, for percentage resolution?
 *
 * A percentage that resolves against a height only means anything when that
 * height is known without looking at the content. `height: auto` is not, and
 * a percentage height is definite only if the height it refers to is -- so
 * the answer is found by walking up the ancestors. An absolutely positioned
 * box with both `top` and `bottom` set has its height fixed by those, which
 * is how bing.com's `.bottom_row` (`position:absolute; top:...; bottom:0`)
 * gets a definite one.
 *
 * The root has the viewport behind it, so a chain that reaches it is
 * definite; an anonymous box (no style) inherits the question, and answering
 * "definite" there keeps the old behaviour for those.
 */
static bool layout_height_is_definite(struct box *box)
{
	unsigned depth = 0;

	while (box != NULL && box->style != NULL && depth++ < 64) {
		css_fixed value = 0;
		css_unit unit = CSS_UNIT_PX;
		enum css_height_e type;
		enum css_position_e pos;

		type = css_computed_height(box->style, &value, &unit);
		if (type == CSS_HEIGHT_SET) {
			if (unit != CSS_UNIT_PCT && unit != CSS_UNIT_CALC) {
				return true;
			}
			/* A percentage height is only as definite as the
			 * height it is a percentage OF. */
			box = box->parent;
			continue;
		}

		/* height: auto */
		pos = css_computed_position(box->style);
		if (pos == CSS_POSITION_ABSOLUTE || pos == CSS_POSITION_FIXED) {
			css_fixed t = 0, b = 0;
			css_unit tu = CSS_UNIT_PX, bu = CSS_UNIT_PX;

			if (css_computed_top(box->style, &t, &tu) ==
					CSS_TOP_SET &&
			    css_computed_bottom(box->style, &b, &bu) ==
					CSS_BOTTOM_SET) {
				return true;
			}
		}

		return false;
	}

	return true;
}


/**
 * Does this box's `top` (or `bottom`) depend on the containing block height?
 *
 * Asked by resolving the value against two different basis heights and
 * seeing whether the answer moves. That catches a plain percentage and a
 * `calc()` with a percentage term alike, without teaching this code how to
 * look inside a calc expression -- and leaves `calc(100vh - 410px)`, which
 * is also stored unresolved but does not use the basis, correctly alone.
 */
static bool layout_offset_uses_pct(const css_unit_ctx *unit_len_ctx,
		struct box *box, int basis, bool want_top)
{
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;

	if (want_top) {
		if (css_computed_top(box->style, &value, &unit) != CSS_TOP_SET)
			return false;
	} else {
		if (css_computed_bottom(box->style, &value, &unit) !=
				CSS_BOTTOM_SET)
			return false;
	}

	if (basis == 0) {
		basis = 1000;	/* any non-zero basis makes the test bite */
	}

	return nscss_len2px_pct(box->style, unit_len_ctx, value, unit, 0) !=
	       nscss_len2px_pct(box->style, unit_len_ctx, value, unit, basis);
}


/**
 * Does this box declare `top` or `bottom`?
 *
 * For a `position: sticky` box that is the difference between one that can
 * move under the scroll and one that is only being used as a containing
 * block for something absolute inside it.
 */
static bool layout_has_block_inset(const struct box *box)
{
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;

	if (box->style == NULL)
		return false;

	return css_computed_top(box->style, &value, &unit) != CSS_TOP_AUTO ||
	       css_computed_bottom(box->style, &value, &unit) !=
			CSS_BOTTOM_AUTO;
}

/**
 * Compute a box's relative offset as per CSS 2.1 9.4.3
 *
 * \param  unit_len_ctx  Length conversion context
 * \param  box	Box to compute relative offsets for.
 * \param  x	Receives relative offset in x.
 * \param  y	Receives relative offset in y.
 */
static void layout_compute_relative_offset(
		const css_unit_ctx *unit_len_ctx,
		struct box *box,
		int *x,
		int *y)
{
	int left, right, top, bottom;
	struct box *containing_block;

	assert(box && box->parent && box->style &&
			css_computed_position(box->style) ==
			CSS_POSITION_RELATIVE);

	if (box->float_container &&
			(css_computed_float(box->style) == CSS_FLOAT_LEFT ||
			css_computed_float(box->style) == CSS_FLOAT_RIGHT)) {
		containing_block = box->float_container;
	} else {
		containing_block = box->parent;
		/* An inline's parent is its INLINE_CONTAINER, which is not a
		 * containing block: it is as wide as the widest line and as
		 * tall as the lines, not the block. reCAPTCHA's image tiles
		 * are `<img style="position:relative; left:-100%">` 300% wide
		 * in a 126px wrapper -- -100% came out as -378 instead of
		 * -126, and top:-100% as auto. */
		while (containing_block->parent &&
				(containing_block->type == BOX_INLINE_CONTAINER ||
				 containing_block->type == BOX_INLINE))
			containing_block = containing_block->parent;
	}

	layout_compute_offsets(unit_len_ctx, box, containing_block,
			&top, &right, &bottom, &left);

	/* A percentage top/bottom against a containing block whose height is
	 * NOT definite computes to auto -- the box does not move. Resolving it
	 * against the used height instead (which layout knows, because the
	 * content has been laid out by now) offsets the box by a distance
	 * derived from its own height, which is never what the author asked
	 * for.
	 *
	 * bing.com is the case that forced this: its homepage module panel is
	 * `.vs_cont { position:relative; top: calc(100% - 2.9375rem) }` inside
	 * an auto-height `.scroll_cont`, so the panel was pushed down by very
	 * nearly its own height -- ~960px of empty page between the hero image
	 * and the modules, painted in the hero's grey. Chrome leaves it where
	 * it stands. Only the vertical axis is affected: percentage left/right
	 * resolve against the containing block WIDTH, which is always known.
	 */
	if (layout_height_is_definite(containing_block) == false) {
		if (top != AUTO &&
		    layout_offset_uses_pct(unit_len_ctx, box,
					   containing_block->height, true)) {
			top = AUTO;
		}
		if (bottom != AUTO &&
		    layout_offset_uses_pct(unit_len_ctx, box,
					   containing_block->height, false)) {
			bottom = AUTO;
		}
	}

	if (left == AUTO && right == AUTO)
		left = right = 0;
	else if (left == AUTO)
		/* left is auto => computed = -right */
		left = -right;
	else if (right == AUTO)
		/* right is auto => computed = -left */
		right = -left;
	else {
		/* over constrained => examine direction property
		 * of containing block */
		if (containing_block->style &&
				css_computed_direction(
				containing_block->style) ==
				CSS_DIRECTION_RTL) {
			/* right wins */
			left = -right;
		} else {
			/* assume LTR in all other cases */
			right = -left;
		}
	}

	assert(left == -right);

	if (top == AUTO && bottom == AUTO) {
		top = bottom = 0;
	} else if (top == AUTO) {
		top = -bottom;
	} else {
		/* bottom is AUTO, or neither are AUTO */
		bottom = -top;
	}

	NSLOG(layout, DEBUG,  "left %i, right %i, top %i, bottom %i", left,
	      right, top, bottom);

	*x = left;
	*y = top;
}


/**
 * Adjust positions of relatively positioned boxes.
 *
 * \param  unit_len_ctx  Length conversion context
 * \param  root  box to adjust the position of
 * \param  fp    box which forms the block formatting context for children of
 *		 "root" which are floats
 * \param  fx    x offset due to intervening relatively positioned boxes
 *               between current box, "root", and the block formatting context
 *               box, "fp", for float children of "root"
 * \param  fy    y offset due to intervening relatively positioned boxes
 *               between current box, "root", and the block formatting context
 *               box, "fp", for float children of "root"
 */
static void
layout_position_relative(
		const css_unit_ctx *unit_len_ctx,
		struct box *root,
		struct box *fp,
		int fx,
		int fy)
{
	struct box *box; /* for children of "root" */
	struct box *fn;  /* for block formatting context box for children of
			  * "box" */
	struct box *fc;  /* for float children of the block formatting context,
			  * "fp" */
	int x, y;	 /* for the offsets resulting from any relative
			  * positioning on the current block */
	int fnx, fny;    /* for affsets which apply to flat children of "box" */

	/**\todo ensure containing box is large enough after moving boxes */

	assert(root);

	/* Normal children */
	for (box = root->children; box; box = box->next) {

		if (box->type == BOX_TEXT)
			continue;

		/* If relatively positioned, get offsets */
		if (box->style && css_computed_position(box->style) ==
				CSS_POSITION_RELATIVE) {
			layout_compute_relative_offset(
					unit_len_ctx, box, &x, &y);
			{
			  static int rellog;
			  if ((x != 0 || y != 0) && rellog < 30) {
				char b[100];
				sprintf(b, "REL type=%d off=%d,%d wh=%dx%d\n",
					(int) box->type, x, y,
					box->width, box->height);
				nsk_log(b);
				rellog++;
			  } }
		} else
			x = y = 0;

		/* Adjust float coordinates.
		 * (note float x and y are relative to their block formatting
		 * context box and not their parent) */
		if (box->style && (css_computed_float(box->style) ==
					CSS_FLOAT_LEFT ||
				css_computed_float(box->style) ==
					CSS_FLOAT_RIGHT) &&
				(fx != 0 || fy != 0)) {
			/* box is a float and there is a float offset to
			 * apply */
			for (fc = fp->float_children; fc; fc = fc->next_float) {
				if (box == fc->children) {
					/* Box is floated in the block
					 * formatting context block, fp.
					 * Apply float offsets. */
					box->x += fx;
					box->y += fy;
					fx = fy = 0;
				}
			}
		}

		if (box->float_children) {
			fn = box;
			fnx = fny = 0;
		} else {
			fn = fp;
			fnx = fx + x;
			fny = fy + y;
		}

		/* recurse first */
		layout_position_relative(unit_len_ctx, box, fn, fnx, fny);

		/* Ignore things we're not interested in. */
		if (!box->style || (box->style &&
				css_computed_position(box->style) !=
				CSS_POSITION_RELATIVE))
			continue;

		box->x += x;
		box->y += y;

		/* Handle INLINEs - their "children" are in fact
		 * the sibling boxes between the INLINE and
		 * INLINE_END boxes */
		if (box->type == BOX_INLINE && box->inline_end &&
				!box_inline_run_is_split(box)) {
			struct box *b;
			for (b = box->next; b && b != box->inline_end;
					b = b->next) {
				b->x += x;
				b->y += y;
			}
		} else if (box->type == BOX_INLINE && box->inline_end) {
			/* A block inside the inline split its run: the rest,
			 * inline-end included, is in a later inline container,
			 * with the block (and anything else) in between. All
			 * of it moves -- CSS 2.1 9.2.1.1 has the block-level
			 * piece of a relatively positioned inline take the
			 * offset too, which is what Chrome draws. Everything
			 * here sits after `box`'s container among the
			 * containing block's children, so the outer loop has
			 * not reached it and its own offsets still add up. */
			struct box *end_ic = box->inline_end->parent;
			struct box *b;

			for (b = box->next; b; b = b->next) {
				b->x += x;
				b->y += y;
			}
			for (b = box->parent->next; b && b != end_ic;
					b = b->next) {
				b->x += x;
				b->y += y;
			}
			for (b = end_ic->children; b && b != box->inline_end;
					b = b->next) {
				b->x += x;
				b->y += y;
			}
		}
	}
}


/**
 * How far outside its border box a box's `outline` reaches, in px.
 *
 * The outline is painted outside the border box and is not clipped by the
 * box's own overflow -- but every ANCESTOR's clip is cut from the descendant
 * hull, and that hull stopped at the border edge. A card framed with
 * `outline` (Carbon's tile, Tailwind's ring) then lost the edges that touch
 * its container: ibm.com's product cards sit flush against their grid's
 * content box, so the left and top of every frame fell outside the group's
 * hull and only the inner two edges of each card were drawn.
 *
 * It creates no scrollable overflow, so callers add this AFTER taking
 * scroll_x1/scroll_y1 from the un-inflated box.
 *
 * \return the slack in px, 0 when there is no visible outline
 */
static int layout_outline_slack(const css_unit_ctx *unit_len_ctx,
		const struct box *box)
{
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;
	int out;

	if (box->style == NULL || css_computed_outline_style(box->style) ==
			CSS_OUTLINE_STYLE_NONE)
		return 0;

	css_computed_outline_width(box->style, &value, &unit);
	out = FIXTOINT(css_unit_len2device_px(box->style, unit_len_ctx,
			value, unit));
	if (out <= 0)
		return 0;

	value = 0;
	unit = CSS_UNIT_PX;
	if (css_computed_outline_offset(box->style, &value, &unit) ==
			CSS_OUTLINE_OFFSET_SET) {
		out += FIXTOINT(css_unit_len2device_px(box->style, unit_len_ctx,
				value, unit));
	}

	return out > 0 ? out : 0;
}


/**
 * Find a box's bounding box relative to itself, i.e. the box's border edge box
 *
 * \param  unit_len_ctx  Length conversion context
 * \param  box      box find bounding box of
 * \param  desc_x0  updated to left of box's bbox
 * \param  desc_y0  updated to top of box's bbox
 * \param  desc_x1  updated to right of box's bbox
 * \param  desc_y1  updated to bottom of box's bbox
 */
static void
layout_get_box_bbox(
		const css_unit_ctx *unit_len_ctx,
		struct box *box,
		int *desc_x0, int *desc_y0,
		int *desc_x1, int *desc_y1)
{
	*desc_x0 = -box->border[LEFT].width;
	*desc_y0 = -box->border[TOP].width;
	*desc_x1 = box->padding[LEFT] + box->width + box->padding[RIGHT] +
			box->border[RIGHT].width;
	*desc_y1 = box->padding[TOP] + box->height + box->padding[BOTTOM] +
			box->border[BOTTOM].width;

	/* Glyphs hang out of a line box that is shorter than they are, and the
	 * box geometry says nothing about by how much -- so ask the font, and
	 * give the text box the bbox its ink actually needs. Every ancestor
	 * inherits it from here, which is what stops one of them clipping the
	 * glyph away: with `overflow: visible` this rect is only a redraw
	 * optimisation (CSS says such a box never clips its content), so it has
	 * to be an honest upper bound.
	 *
	 * paypal.com's footnote markers are `<sup>` inline-blocks carrying
	 * `line-height: 0`. The text box came out 0 high and the inline-block
	 * around it 4, so the clip sliced the "1" and the "2" down to a 3px
	 * tick floating above the line. */
	if (box->type == BOX_TEXT && box->style != NULL) {
		int ink_top, ink_bottom;

		if (font_text_ink_extent(unit_len_ctx, box->style, box->height,
				&ink_top, &ink_bottom)) {
			if (*desc_y0 > ink_top)
				*desc_y0 = ink_top;
			if (*desc_y1 < ink_bottom)
				*desc_y1 = ink_bottom;
		}
	}

	/* To stop the top of text getting clipped when css line-height is
	 * reduced, we increase the top of the descendant bbox. */
	if (box->type == BOX_BLOCK && box->style != NULL &&
			box_used_overflow_y(box) ==
					CSS_OVERFLOW_VISIBLE &&
			box->object == NULL) {
		css_fixed font_size = 0;
		css_unit font_unit = CSS_UNIT_PT;
		int text_height;

		css_computed_font_size(box->style, &font_size, &font_unit);
		text_height = css_unit_len2device_px(box->style, unit_len_ctx,
				font_size, font_unit);
		text_height = FIXTOINT(text_height * 3 / 4);
		*desc_y0 = (*desc_y0 < -text_height) ? *desc_y0 : -text_height;
	}
}


/**
 * Apply changes to box descendant_[xy][01] values due to given child.
 *
 * \param  unit_len_ctx  Length conversion context
 * \param  box      box to update
 * \param  child    a box, which may affect box's descendant bbox
 * \param  off_x    offset to apply to child->x coord to treat as child of box
 * \param  off_y    offset to apply to child->y coord to treat as child of box
 */
static void
layout_update_descendant_bbox(
		const css_unit_ctx *unit_len_ctx,
		struct box *box,
		struct box *child,
		int off_x,
		int off_y)
{
	int child_desc_x0, child_desc_y0, child_desc_x1, child_desc_y1;
	int child_scroll_x1, child_scroll_y1;
	int child_abs_x1, child_abs_y1;
	bool child_fixed, child_abs, box_positioned;
	int child_x, child_y;

	/* A child layout never placed has no position at all -- and AUTO is
	 * INT_MIN, so treating the sentinel as a coordinate both overflows the
	 * arithmetic below and poisons every ancestor's bbox right up to the
	 * root. meta.com's fixed-position banner holds an empty `w0 h0` div
	 * that comes out with x set and y still AUTO; the INT_MIN it produced
	 * reached <HTML>'s descendant_y0, and from there any clipped redraw
	 * was intersecting against a bbox whose top had wrapped. It cost the
	 * page every partial repaint: scrolling left white behind it while a
	 * full redraw, whose clip covers everything, still worked. */
	if (child->x == AUTO || child->y == AUTO)
		return;

	/* A child collapsed by `transform: scale(0)` covers no pixels, so
	 * neither it nor its subtree extends anything. */
	if (layout_box_scale_is_zero(child))
		return;

	/* get coordinates of child relative to box */
	child_x = child->x - off_x;
	child_y = child->y - off_y;

	bool html_object = (child->object &&
			content_get_type(child->object) == CONTENT_HTML);

	enum css_overflow_e overflow_x = box_used_overflow_x(child);
	enum css_overflow_e overflow_y = box_used_overflow_y(child);

	/* Get child's border edge */
	layout_get_box_bbox(unit_len_ctx, child,
			&child_desc_x0, &child_desc_y0,
			&child_desc_x1, &child_desc_y1);

	child_scroll_x1 = child_desc_x1;
	child_scroll_y1 = child_desc_y1;
	/* Empty border box: no scroll extent (see
	 * layout_calculate_descendant_bboxes()). */
	if (child_desc_x1 <= child_desc_x0 || child_desc_y1 <= child_desc_y0) {
		child_scroll_x1 = 0;
		child_scroll_y1 = 0;
	}

	/* Room for the child's own outline. Only where the BORDER box is used:
	 * the descendant hull taken below already carries it. */
	{
		int os = layout_outline_slack(unit_len_ctx, child);

		if (os > 0) {
			child_desc_x0 -= os;
			child_desc_y0 -= os;
			child_desc_x1 += os;
			child_desc_y1 += os;
		}
	}

	if (overflow_x == CSS_OVERFLOW_VISIBLE &&
			html_object == false) {
		/* get child's descendant bbox relative to box */
		child_desc_x0 = child->descendant_x0;
		child_desc_x1 = child->descendant_x1;
		child_scroll_x1 = child->scroll_x1;
	}
	if (overflow_y == CSS_OVERFLOW_VISIBLE &&
			html_object == false) {
		/* get child's descendant bbox relative to box */
		child_desc_y0 = child->descendant_y0;
		child_desc_y1 = child->descendant_y1;
		child_scroll_y1 = child->scroll_y1;
	}

	child_desc_x0 += child_x;
	child_desc_y0 += child_y;
	child_desc_x1 += child_x;
	child_desc_y1 += child_y;
	child_scroll_x1 += child_x;
	child_scroll_y1 += child_y;

	/* A fixed-position box is anchored to the viewport and creates no
	 * scrollable overflow of its own (nor does anything inside it), so it
	 * is kept out of the scroll extent entirely. */
	child_fixed = (child->style != NULL &&
			css_computed_position(child->style) ==
					CSS_POSITION_FIXED);

	/* An absolute child scrolls with its CONTAINING BLOCK -- the nearest
	 * positioned ancestor (layout_position_absolute_inner() picks it the
	 * same way) -- so its extent belongs to that box's scrollable
	 * overflow, not to the static boxes in between. Carry it up in
	 * abs_scroll_* until a positioned box folds it in; a static box's
	 * own carried extent keeps travelling too. The descendant bbox
	 * proper still takes it either way: redraw culls against that. */
	child_abs = (child->style != NULL &&
			css_computed_position(child->style) ==
					CSS_POSITION_ABSOLUTE);
	box_positioned = (box->style != NULL &&
			css_computed_position(box->style) !=
					CSS_POSITION_STATIC);
	/* 0 is "nothing carried", not an extent at the child's origin:
	 * offsetting it made every box carry the top of its last child as
	 * absolute overflow, straight through `overflow: auto`. css3test's
	 * aside list (412px tall, 3697px of content) grew the page by the
	 * hidden 3000px once the sticky aside folded that in. */
	child_abs_x1 = child->abs_scroll_x1 != 0 ?
			child->abs_scroll_x1 + child_x : 0;
	child_abs_y1 = child->abs_scroll_y1 != 0 ?
			child->abs_scroll_y1 + child_y : 0;
	if (child_abs) {
		/* The whole subtree rides with the child */
		if (child_abs_x1 < child_scroll_x1)
			child_abs_x1 = child_scroll_x1;
		if (child_abs_y1 < child_scroll_y1)
			child_abs_y1 = child_scroll_y1;
		child_scroll_x1 = 0;
		child_scroll_y1 = 0;
	}
	if (box_positioned) {
		if (child_scroll_x1 < child_abs_x1)
			child_scroll_x1 = child_abs_x1;
		if (child_scroll_y1 < child_abs_y1)
			child_scroll_y1 = child_abs_y1;
		child_abs_x1 = 0;
		child_abs_y1 = 0;
	}

	/* Increase box's descendant bbox to contain descendants -- but PER AXIS
	 * honour overflow:hidden on BOX itself: a scroll-suppressed axis must not
	 * be inflated by overflowing children (they're clipped to box's border
	 * edge, already set as the initial descendant bbox). The caller only skips
	 * a child when BOTH axes are hidden; a container with overflow-x:hidden +
	 * overflow-y:visible (a horizontal carousel viewport, e.g. abcnews' card
	 * rail: a 708px box clipping a 7268px nowrap flex track) would otherwise
	 * leak the wide axis all the way to the root and blow the canvas up. */
	{
		enum css_overflow_e box_ox = box_used_overflow_x(box);
		enum css_overflow_e box_oy = box_used_overflow_y(box);

		if (box_ox != CSS_OVERFLOW_HIDDEN &&
				box_ox != CSS_OVERFLOW_CLIP) {
			if (child_desc_x0 < box->descendant_x0)
				box->descendant_x0 = child_desc_x0;
			if (box->descendant_x1 < child_desc_x1)
				box->descendant_x1 = child_desc_x1;
			if (!child_fixed && box->scroll_x1 < child_scroll_x1)
				box->scroll_x1 = child_scroll_x1;
			if (!child_fixed && box->abs_scroll_x1 < child_abs_x1)
				box->abs_scroll_x1 = child_abs_x1;
		}
		if (box_oy != CSS_OVERFLOW_HIDDEN &&
				box_oy != CSS_OVERFLOW_CLIP) {
			if (child_desc_y0 < box->descendant_y0)
				box->descendant_y0 = child_desc_y0;
			if (box->descendant_y1 < child_desc_y1)
				box->descendant_y1 = child_desc_y1;
			if (!child_fixed && box->scroll_y1 < child_scroll_y1)
				box->scroll_y1 = child_scroll_y1;
			if (!child_fixed && box->abs_scroll_y1 < child_abs_y1)
				box->abs_scroll_y1 = child_abs_y1;
		}
	}
}


/**
 * Recursively calculate the descendant_[xy][01] values for a laid-out box tree
 * and inform iframe browser windows of their size and position.
 *
 * \param  unit_len_ctx  Length conversion context
 * \param  box      tree of boxes to update
 */
static void layout_calculate_descendant_bboxes(
		const css_unit_ctx *unit_len_ctx,
		struct box *box)
{
	struct box *child;

	/* An unlaid box here used to take the whole browser down.
	 *
	 * The bbox pass runs over the tree AFTER layout, so a box that still
	 * carries UNKNOWN_WIDTH is one layout never reached -- which an
	 * INCREMENTAL re-box can leave behind, the same gap the late minmax
	 * in layout_absolute() and the LINEUNK repair in layout_line() already
	 * patch over. tv.apple.com hit it the moment its lazily-loaded episode
	 * cards started mounting: a shelf's worth of fresh subtree arrives
	 * between the layout and this walk.
	 *
	 * Degrade rather than die, exactly as layout_line() does: a box with a
	 * zero bbox for one frame is wrong until the next reformat; an abort
	 * is wrong for ever. BBOXUNK names it so the real gap can be found.
	 */
	if (box->width == UNKNOWN_WIDTH || box->height == AUTO) {
		static int budget = 20;
		char b[200];

		if (budget > 0) {
			budget--;
			dom_string *nm = NULL, *cls = NULL;

			/* Which ELEMENT, not just which box: the box type alone
			 * does not say who built it or why layout skipped it. */
			if (box->node != NULL) {
				(void) dom_node_get_node_name(box->node, &nm);
				(void) dom_element_get_attribute(
					(dom_element *) box->node,
					corestring_dom_class, &cls);
			}
			snprintf(b, sizeof(b),
				 "BBOXUNK b=%p type=%d flags=%x w=%d h=%d "
				 "par=%p/t%d parw=%d obj=%d <%.12s.%.40s>\n",
				 (void *) box, (int) box->type,
				 (unsigned) box->flags,
				 box->width, box->height,
				 (void *) box->parent,
				 box->parent ? (int) box->parent->type : -1,
				 box->parent ? box->parent->width : -1,
				 box->object != NULL,
				 nm != NULL ? dom_string_data(nm) : "-",
				 cls != NULL ? dom_string_data(cls) : "-");
			nsk_log(b);
			if (nm != NULL)
				dom_string_unref(nm);
			if (cls != NULL)
				dom_string_unref(cls);
		}

		if (box->width == UNKNOWN_WIDTH) {
			box->width = 0;
		}
		if (box->height == AUTO) {
			box->height = 0;
		}
	}
	/* assert((box->width >= 0) && (box->height >= 0)); */

	/* A fieldset's rendered legend straddles the fieldset's block-start
	 * border rather than sitting inside its content box: HTML's rendering
	 * section puts the legend's border box at the fieldset's, and the
	 * fieldset's border is then drawn through the legend's middle with a
	 * gap behind it (html_redraw_legend()). Layout has just placed it
	 * where any first child goes -- one padding-top down, inside the
	 * frame -- so lift it onto the border edge here.
	 *
	 * After layout rather than inside it because the same lift has to
	 * happen whether the fieldset laid its children out as blocks, as
	 * flex items or as grid items, and this walk is the one place all
	 * three have finished by. It is idempotent, which matters: the walk
	 * runs again on every reformat. The bbox below is taken from the
	 * moved position, so the half of the legend now standing above the
	 * fieldset still paints and still hit-tests.
	 *
	 * The space it vacates is not reclaimed, and should not be: Chrome
	 * starts the fieldset's content a legend's height plus a padding-top
	 * below the border-box edge, which is exactly where the following
	 * children already are. */
	if (box->children != NULL &&
			(box->children->flags & IS_LEGEND) != 0) {
		struct box *legend = box->children;

		legend->y = legend->border[TOP].width - box->border[TOP].width;
	}

	/* Initialise box's descendant box to border edge box */
	layout_get_box_bbox(unit_len_ctx, box,
			&box->descendant_x0, &box->descendant_y0,
			&box->descendant_x1, &box->descendant_y1);

	/* Extend it to contain HTML contents if box is replaced */
	if (box->object && content_get_type(box->object) == CONTENT_HTML) {
		if (box->descendant_x1 < content_get_width(box->object))
			box->descendant_x1 = content_get_width(box->object);
		if (box->descendant_y1 < content_get_height(box->object))
			box->descendant_y1 = content_get_height(box->object);
	}

	box->scroll_x1 = box->descendant_x1;
	box->scroll_y1 = box->descendant_y1;
	box->abs_scroll_x1 = 0;
	box->abs_scroll_y1 = 0;

	/* An empty border box makes no scrollable overflow; Blink skips
	 * zero-area rects when it unites them. bandcamp's follow tooltip is a
	 * 400x0 absolute wrapper at right:-78px, and its edge alone made the
	 * page 99px wider than the window, black past the content. What is
	 * inside it still counts, through the child walk below. */
	if (box->descendant_x1 <= -box->border[LEFT].width ||
			box->descendant_y1 <= -box->border[TOP].width) {
		box->scroll_x1 = 0;
		box->scroll_y1 = 0;
	}

	/* Room for this box's own outline, after the scroll extent has been
	 * taken: an outline never makes a page scrollable. */
	{
		int os = layout_outline_slack(unit_len_ctx, box);

		if (os > 0) {
			box->descendant_x0 -= os;
			box->descendant_y0 -= os;
			box->descendant_x1 += os;
			box->descendant_y1 += os;
		}
	}

	if (box->iframe != NULL) {
		int x, y;
		int ow = 0, oh = 0;
		struct hlcache_handle *fc;

		box_coords(box, &x, &y);
		browser_window_get_dimensions(box->iframe, &ow, &oh);
		browser_window_set_position(box->iframe, x, y);
		browser_window_set_dimensions(box->iframe,
				box->width, box->height);

		/* The reformat below used to be unconditional -- and this runs
		 * at the end of EVERY layout of the parent, so the frame's
		 * whole document was re-laid-out each time at a size that had
		 * not moved. Measured on a bbc.com article (2026-08-23, IFRRFL
		 * instrumentation in browser_window_reformat): the Sourcepoint
		 * consent frame reformatted 16 times at an unchanged 997x637,
		 * ~36ms each, 675ms of the load. A parent layout has exactly
		 * one thing to tell a frame that it does not already know, and
		 * that is a new size; anything happening INSIDE the frame is
		 * driven by the frame's own content, as it is for the
		 * top-level document.
		 *
		 * HTML is excluded because browser_window_set_dimensions()
		 * above has already reformatted it on the change; the other
		 * content types are left to us, because that function
		 * deliberately does not touch them (see the comment there).
		 *
		 * Acid3 could not confirm or deny this on the dev host: it
		 * scored 87 four times and 93 once across builds with
		 * IDENTICAL behaviour, tracking host load rather than code.
		 * Re-check it on an idle machine before trusting any single
		 * number. */
		fc = browser_window_get_content(box->iframe);
		if ((ow != box->width || oh != box->height) &&
		    fc != NULL && content_get_type(fc) != CONTENT_HTML) {
			browser_window_reformat(box->iframe, true,
					box->width, box->height);
		}
	}

	if (box->type == BOX_INLINE || box->type == BOX_TEXT)
		return;

	if (box->type == BOX_INLINE_END) {
		/* A split run's tail is in a later inline container, in
		 * that container's coordinates: dx/dy carry the step back
		 * to the one `box` sits in (box_inline_run_next). */
		bool split;
		int dx = 0, dy = 0;

		box = box->inline_end;
		split = box_inline_run_is_split(box);
		for (child = split ? box_inline_run_next(box, &dx, &dy) :
					box->next;
				child;
				child = split ?
					box_inline_run_next(child, &dx, &dy) :
					child->next) {
			if (child->type == BOX_FLOAT_LEFT ||
					child->type == BOX_FLOAT_RIGHT)
				continue;

			layout_update_descendant_bbox(unit_len_ctx, box, child,
					box->x - dx, box->y - dy);

			if (child == box->inline_end)
				break;
		}
		return;
	}

	if (box->flags & REPLACE_DIM)
		/* Box's children aren't displayed if the box is replaced */
		return;

	for (child = box->children; child; child = child->next) {
		if (child->type == BOX_FLOAT_LEFT ||
				child->type == BOX_FLOAT_RIGHT)
			continue;

		layout_calculate_descendant_bboxes(unit_len_ctx, child);

		if (box->style &&
				(box_used_overflow_x(box) ==
					CSS_OVERFLOW_HIDDEN ||
				 box_used_overflow_x(box) ==
					CSS_OVERFLOW_CLIP) &&
				(box_used_overflow_y(box) ==
					CSS_OVERFLOW_HIDDEN ||
				 box_used_overflow_y(box) ==
					CSS_OVERFLOW_CLIP))
			continue;

		layout_update_descendant_bbox(unit_len_ctx, box, child, 0, 0);
	}

	for (child = box->float_children; child; child = child->next_float) {
		assert(child->type == BOX_FLOAT_LEFT ||
				child->type == BOX_FLOAT_RIGHT);

		layout_calculate_descendant_bboxes(unit_len_ctx, child);

		layout_update_descendant_bbox(unit_len_ctx, box, child, 0, 0);
	}

	if (box->list_marker) {
		child = box->list_marker;
		layout_calculate_descendant_bboxes(unit_len_ctx, child);

		layout_update_descendant_bbox(unit_len_ctx, box, child, 0, 0);
	}

	/* The root is the initial containing block: whatever absolute
	 * extent reached it unclaimed scrolls the document. */
	if (box->parent == NULL) {
		if (box->scroll_x1 < box->abs_scroll_x1)
			box->scroll_x1 = box->abs_scroll_x1;
		if (box->scroll_y1 < box->abs_scroll_y1)
			box->scroll_y1 = box->abs_scroll_y1;
		box->abs_scroll_x1 = box->abs_scroll_y1 = 0;
	}
}


/* exported function documented in html/layout.h */
/**
 * Rejoin text boxes that a previous layout's forced character-level break
 * (overflow-wrap in layout_text_box_split, no space at the split point)
 * left in the tree. The fragments persist between layouts, and a later
 * min/max recalculation (e.g. an image load invalidates the ancestor chain)
 * then measures each fragment as a separate "word": Gitea's "C++" language
 * label measured as wide as "C" and rendered one character per line. A
 * space-split box is left alone -- its clone's text starts past the space,
 * so the contiguity check below fails for it.
 */
static int layout_rejoin_text_splits(html_content *content, struct box *box)
{
	struct box *child;
	int n = 0;

	for (child = box->children; child != NULL; child = child->next) {
		/* A CLONE is a line-wrap continuation of TEXT (or a text-
		 * carrying INLINE). Anything else wearing the flag is a copy
		 * of a real element box: see layout_text_box_split(). When it
		 * shares its children with the box before it, those children
		 * belong to that box (their ->parent says so), and leaving the
		 * copy in lets the block walk climb out of it. Take it out. */
		if ((child->flags & CLONE) && child->type != BOX_TEXT &&
		    child->type != BOX_INLINE) {
			static int budget = 20;
			bool shared = child->prev != NULL &&
					child->children != NULL &&
					child->children == child->prev->children;

			if (budget > 0) {
				char b[220], d[64];

				budget--;
				layout_box_node_desc(child, d, sizeof(d));
				snprintf(b, sizeof(b),
					 "CLONEBAD b=%p t=%d fl=%x <%s> "
					 "par=%p/t%d prev=%p/t%d shared=%d%s\n",
					 (void *) child, (int) child->type,
					 (unsigned) child->flags, d,
					 (void *) child->parent,
					 child->parent != NULL ?
						(int) child->parent->type : -1,
					 (void *) child->prev,
					 child->prev != NULL ?
						(int) child->prev->type : -1,
					 (int) shared,
					 shared ? " unlinked" : "");
				nsk_log(b);
			}

			if (shared) {
				struct box *prev = child->prev;

				prev->next = child->next;
				if (child->next != NULL)
					child->next->prev = prev;
				else if (child->parent != NULL)
					child->parent->last = prev;
				for (prev = child; prev->parent != NULL;
						prev = prev->parent)
					prev->parent->max_width =
						UNKNOWN_MAX_WIDTH;
				/* The loop steps on from the box before it,
				 * which has already been visited. */
				child = child->prev;
				n++;
				continue;
			}
		}

		if (child->type == BOX_TEXT && child->text != NULL) {
			bool merged = false;

			/* Also covers DOM-level fragmentation: the parser
			 * yields a separate text node per character entity
			 * ("C&#43;&#43;" -> "C","+","+"), and every fragment
			 * boundary is then treated as a word break, ruining
			 * min-content widths just like a stale forced split. */
			while (child->space == 0 &&
					child->next != NULL &&
					child->next->type == BOX_TEXT &&
					child->next->text != NULL &&
					child->next->style == child->style) {
				struct box *c2 = child->next;

				if (c2->text == child->text + child->length) {
					/* layout-time forced split: the text
					 * is already contiguous */
					child->length += c2->length;
				} else {
					char *nt = talloc_array(content->bctx,
							char, child->length +
							c2->length + 1);
					if (nt == NULL)
						break;
					memcpy(nt, child->text, child->length);
					memcpy(nt + child->length, c2->text,
							c2->length);
					nt[child->length + c2->length] = '\0';
					child->text = nt;
					child->length += c2->length;
				}
				child->space = c2->space;
				child->next = c2->next;
				if (c2->next != NULL)
					c2->next->prev = child;
				else
					c2->parent->last = child;
				merged = true;
				n++;
			}

			if (merged) {
				struct box *a;

				/* UNKNOWN_WIDTH, not 0: the minmax re-measure
				 * gate is `width == UNKNOWN_WIDTH`, so a zero
				 * would be summed as a stale max while min
				 * measures the merged text -> min > max
				 * assert. */
				child->width = UNKNOWN_WIDTH;
				child->flags &= ~MEASURED;
				/* force min/max recalculation up the chain */
				for (a = child; a != NULL; a = a->parent)
					a->max_width = UNKNOWN_MAX_WIDTH;
			}
		}
		n += layout_rejoin_text_splits(content, child);
	}

	return n;
}

bool layout_document(html_content *content, int width, int height)
{
	bool ret;
	struct box *doc = content->layout;
	const struct gui_layout_table *font_func = content->font_func;

	NSLOG(layout, DEBUG, "Doing layout to %ix%i of %s",
			width, height, nsurl_access(content_get_url(
					&content->base)));

	/* Styles or the box tree may have changed since the last pass, so no
	 * flex layout memo recorded before this point may be trusted again.
	 * This also fires for an embedded content's own layout mid-pass
	 * (an iframe reformat), which invalidates the parent's memos too --
	 * conservative, but in the safe direction: a stale generation can
	 * only cause a miss. */
	layout_flex_new_pass();

	content->layout_viewport_height = height;

	layout_rejoin_text_splits(content, doc);

	layout_minmax_block(doc, font_func, content);

	layout_block_find_dimensions(&content->unit_len_ctx,
			width, height, 0, 0, doc);
	doc->x = doc->margin[LEFT] + doc->border[LEFT].width;
	doc->y = doc->margin[TOP] + doc->border[TOP].width;
	width -= doc->margin[LEFT] + doc->border[LEFT].width +
			doc->padding[LEFT] + doc->padding[RIGHT] +
			doc->border[RIGHT].width + doc->margin[RIGHT];
	if (width < 0) {
		width = 0;
	}
	doc->width = width;

	ret = layout_block_context(doc, height, content);

	/* Make <html> and <body> fill the available height.
	 *
	 * This is a stand-in for CSS 2.1 14.2's background propagation: with a
	 * bare <html>, body's background IS the canvas background and has to
	 * reach the bottom of the viewport, and stretching both boxes gets it
	 * there. Once the root paints a background of its own, propagation
	 * does not happen: body is an ordinary block whose height is its
	 * content, and the root's colour fills the canvas by itself (see
	 * html_redraw()). Stretching then only misplaces things -- body's
	 * colour covered the whole window, and the root's own border was drawn
	 * around the viewport rather than around the page. Acid3 shows both:
	 * `:root` is silver, `body` is white, and the white must stop under
	 * the last paragraph with the root's border hugging it. */
	if (doc->y + doc->padding[TOP] + doc->height + doc->padding[BOTTOM] +
			doc->border[BOTTOM].width + doc->margin[BOTTOM] <
			height) {
		bool root_paints = false;

		if (doc->style != NULL) {
			css_color bgcol = 0;
			lwc_string *bgimg = NULL;

			css_computed_background_color(doc->style, &bgcol);
			root_paints = (nscss_color_is_transparent(bgcol) ==
					false);

			if (css_computed_background_image(doc->style,
					&bgimg) == CSS_BACKGROUND_IMAGE_IMAGE &&
					bgimg != NULL) {
				root_paints = true;
			}
		}

		if (root_paints == false) {
			doc->height = height - (doc->y + doc->padding[TOP] +
					doc->padding[BOTTOM] +
					doc->border[BOTTOM].width +
					doc->margin[BOTTOM]);
			if (doc->children)
				doc->children->height = doc->height -
					(doc->children->margin[TOP] +
					 doc->children->border[TOP].width +
					 doc->children->padding[TOP] +
					 doc->children->padding[BOTTOM] +
					 doc->children->border[BOTTOM].width +
					 doc->children->margin[BOTTOM]);
		}
	}

	layout_lists(content, doc);
	/* Recounted by layout_position_absolute() below. */
	content->has_fixed_boxes = false;
	{
		html_redraw_pins_reset(content);
	}
	content->nsk_nfixed = 0;
	content->nsk_nnegz = 0;
	/* Styles or tree changed enough to need layout: every cached stacking
	 * verdict in redraw.c is suspect now (see nsk_stack_cache()). */
	{
		nsk_stack_cache_gen++;
	}
	/* The root box stands in for the initial containing block here, but
	 * the two do not share an origin: CSS 2.1 10.1 anchors the ICB at the
	 * CANVAS corner, while the root box's own border box sits at
	 * (doc->x, doc->y) -- its margin and border, set above. cx/cy are
	 * subtracted from the resolved offset, so seeding them with that
	 * displacement is what puts `left: N` N pixels from the canvas rather
	 * than N pixels from the root element's padding edge.
	 *
	 * Zero on nearly every page: it is `margin` or a border on <html>
	 * itself that separates the two, and almost nothing sets one.
	 * Acid3 does -- `html { border: 2cm solid gray; margin: 1em }` -- and
	 * every absolutely positioned box on the page came out 20px right and
	 * 20px down. That is visible in the score's own frame: the body's
	 * background image paints a red 20x20 square at the top right, and
	 * `map::after` is a white Ahem block placed to cover it exactly. Off
	 * by 20px it covered nothing, and the red square -- which no correct
	 * rendering shows at all -- sat over the border.
	 *
	 * The ICB's SIZE is still the root box's rather than the viewport's,
	 * so a root-level `right`/`bottom`/`width: %` resolves against a
	 * constrained <html> instead of the viewport. Same rule, separate
	 * change: it moves boxes on pages this one does not touch. */
	layout_position_absolute(doc, doc, doc->x, doc->y,
			doc, doc->x, doc->y, content);
	layout_position_relative(&content->unit_len_ctx, doc, doc, 0, 0);

	layout_apply_transforms(&content->unit_len_ctx, doc);

	layout_calculate_descendant_bboxes(&content->unit_len_ctx, doc);

	return ret;
}


/* exported function documented in html/layout.h */
bool layout_box_translate_for(const css_unit_ctx *unit_len_ctx,
		struct box *box, const css_computed_style *style,
		int *tx, int *ty)
{
	*tx = 0;
	*ty = 0;

	if (box == NULL || layout_box_owns_style(box) == false) {
		return false;
	}

	return layout_get_translate_style(unit_len_ctx, box, style, tx, ty);
}


/* exported function documented in html/layout.h */
void layout_box_refresh_scaled_hit(struct box *box)
{
	if (box == NULL) {
		return;
	}

	if (box->parent != NULL && (box->parent->flags & SCALED_HIT) != 0) {
		box->flags |= SCALED_HIT;
	} else if (layout_box_owns_style(box) && layout_box_scales(box)) {
		box->flags |= SCALED_HIT;
	} else {
		box->flags &= ~SCALED_HIT;
	}

	if (box->parent != NULL && (box->parent->flags & FIXED_HIT) != 0) {
		box->flags |= FIXED_HIT;
	} else if (layout_box_owns_style(box) &&
			css_computed_position(box->style) ==
					CSS_POSITION_FIXED) {
		box->flags |= FIXED_HIT;
	} else {
		box->flags &= ~FIXED_HIT;
	}
}

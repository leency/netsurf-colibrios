/*
 * Copyright 2007-2008 James Bursa <bursa@users.sourceforge.net>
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
 * implementation of content for image/svg using libsvgtiny.
 */

#include <assert.h>
#include <limits.h>
#include <string.h>
#include <stdlib.h>

#include <svgtiny.h>

#include "utils/log.h"
#include "utils/messages.h"
#include "utils/utils.h"
#include "utils/nsoption.h"
#include "utils/nsurl.h"
#include "netsurf/plotters.h"
#include "netsurf/layout.h"
#include "netsurf/content.h"
#include "content/content_protected.h"
#include "content/content_factory.h"

#include "image/image.h"
#include "image/svg.h"
#include "image/svg_raster.h"
#include "image/svg_sprite.h"
#include "desktop/gui_internal.h"
#include "netsurf/bitmap.h"
#include "kolibrios/offscreen.h"

typedef struct svg_content {
	struct content base;

	struct svgtiny_diagram *diagram;

	int current_width;
	int current_height;

	/* Rasterised copy of the diagram at cache_width x cache_height.
	 * Flattening the vector paths costs an allocation per shape per
	 * redraw (see framebuffer_plot_path), which a scrolling page pays
	 * over and over for an icon that never changes. */
	struct bitmap *cache;
	int cache_width;
	int cache_height;

	/* One symbol cut out of a sprite (see svg_extract_fragment). Built on
	 * first use and kept, so a reformat does not redo the search over a
	 * hundred-kilobyte sprite. */
	char *fragment;
	size_t fragment_len;
	bool fragment_tried;

	/* enable_svg is off: nothing is parsed or rasterised and redraw
	 * paints a labelled plate instead. */
	bool disabled;
} svg_content;

/* Instrumentation for the `plot path` hunt: a fill is one full re-raster of
 * the diagram, and the two discard counters say which cache miss caused it --
 * a re-parse at a new size (shared content bounced between two box sizes) or
 * the raster slot simply holding the wrong size. */
unsigned int nsk_svg_stat_fill;
unsigned int nsk_svg_stat_discard_reparse;
unsigned int nsk_svg_stat_discard_size;
unsigned int nsk_svg_stat_direct;

static void svg_discard_cache(svg_content *svg)
{
	if (svg->cache != NULL) {
		/* Deferred: a discard on a size change happens mid-redraw,
		 * when the knockout plotter may still hold this pointer. */
		nsk_bitmap_retire(svg->cache);
		svg->cache = NULL;
	}
	svg->cache_width = 0;
	svg->cache_height = 0;
}



/* ---- sprite fragments --------------------------------------------------
 *
 * An SVG sprite is one file holding a hundred-odd <symbol id="...">, pulled
 * into pages as <svg><use xlink:href="sprite.svg#icon"/></svg> (habr ships
 * 138 icons that way). libsvgtiny has no <use> and no cross-document
 * references, so the whole sprite would either draw at once or -- as it did
 * -- draw nothing.
 *
 * The URL fragment names the wanted symbol, so cut that symbol out of the
 * source (svg_sprite.c) and hand svgtiny a one-icon document. html/svg_inline.c
 * appends `;fill=%23rrggbb` to the fragment as well, because `currentColor`
 * (which sprite symbols use throughout) means the CSS colour of the element
 * that referenced it -- information that exists only in the referring page.
 */

/* Copy the fragment of `url` into `id` / `fill` / `viewbox`. False if there
 * is none. */
static bool svg_fragment_parts(struct content *c, char *id, size_t idsz,
		char *fill, size_t fillsz, char *vb, size_t vbsz,
		char *rf, size_t rfsz)
{
	/* Not content_get_url(): that is the low-level cache's URL, which has
	 * been defragmented so one sprite file is fetched once however many
	 * symbols point into it. The requested fragment is kept separately. */
	lwc_string *frag = content__get_fragment(c);
	const char *s;
	size_t n, i;

	if (frag == NULL)
		return false;

	s = lwc_string_data(frag);
	n = lwc_string_length(frag);

	fill[0] = '\0';
	vb[0] = '\0';
	rf[0] = '\0';
	for (i = 0; i < n && s[i] != ';'; i++)
		;
	if (i >= idsz)
		return false;
	memcpy(id, s, i);
	id[i] = '\0';

	/* `;fill=%23rrggbb` -- '#' has to travel percent-encoded, since it
	 * would otherwise end the fragment -- optionally followed by
	 * `;vb=<viewBox>`, with '_' where the viewBox had spaces or commas. */
	while (i < n) {
		size_t j, k = 0;

		if (strncmp(s + i, ";fill=%23", 9) == 0) {
			j = i + 9;
			if (k + 1 < fillsz)
				fill[k++] = '#';
			while (j < n && s[j] != ';' && k + 1 < fillsz)
				fill[k++] = s[j++];
			fill[k] = '\0';
		} else if (strncmp(s + i, ";rf=", 4) == 0) {
			j = i + 4;
			while (j < n && s[j] != ';' && k + 1 < rfsz) {
				if (n - j >= 3 && strncmp(s + j, "%23", 3) == 0) {
					rf[k++] = '#';
					j += 3;
				} else {
					rf[k++] = s[j++];
				}
			}
			rf[k] = '\0';
		} else if (strncmp(s + i, ";vb=", 4) == 0) {
			j = i + 4;
			while (j < n && s[j] != ';' && k + 1 < vbsz) {
				vb[k++] = (s[j] == '_') ? ' ' : s[j];
				j++;
			}
			vb[k] = '\0';
		} else {
			/* Not ours: step over it. */
			for (j = i + 1; j < n && s[j] != ';'; j++)
				;
		}
		i = j;
	}

	return id[0] != '\0';
}



/**
 * The document to hand svgtiny: the extracted sprite symbol if this content's
 * URL names one, otherwise the source as fetched.
 */
static const char *svg_parse_source(svg_content *svg, size_t *len)
{
	struct content *c = &svg->base;
	const uint8_t *source_data;
	size_t source_size;

	source_data = content__get_source_data(c, &source_size);
	if (source_data == NULL)
		return NULL;

	if (!svg->fragment_tried) {
		char id[128], fill[16], vb[64], rf[32];

		svg->fragment_tried = true;
		if (svg_fragment_parts(c, id, sizeof(id), fill, sizeof(fill),
				vb, sizeof(vb), rf, sizeof(rf)))
			svg->fragment = svg_sprite_extract(
					(const char *) source_data, source_size,
					id, fill, vb, rf, &svg->fragment_len);
	}

	if (svg->fragment != NULL) {
		*len = svg->fragment_len;
		return svg->fragment;
	}

	*len = source_size;
	return (const char *) source_data;
}


static nserror svg_create_svg_data(svg_content *c)
{
	c->diagram = svgtiny_create();
	if (c->diagram == NULL)
		goto no_memory;

	c->current_width = INT_MAX;
	c->current_height = INT_MAX;

	return NSERROR_OK;

no_memory:
	content_broadcast_error(&c->base, NSERROR_NOMEM, NULL);
	return NSERROR_NOMEM;
}


/**
 * Create a CONTENT_SVG.
 */

static nserror svg_create(const content_handler *handler,
		lwc_string *imime_type, const struct http_parameter *params,
		struct llcache_handle *llcache, const char *fallback_charset,
		bool quirks, struct content **c)
{
	svg_content *svg;
	nserror error;

	svg = calloc(1, sizeof(svg_content));
	if (svg == NULL)
		return NSERROR_NOMEM;

	error = content__init(&svg->base, handler, imime_type, params,
			llcache, fallback_charset, quirks);
	if (error != NSERROR_OK) {
		free(svg);
		return error;
	}

	error = svg_create_svg_data(svg);
	if (error != NSERROR_OK) {
		free(svg);
		return error;
	}

	*c = (struct content *) svg;

	return NSERROR_OK;
}



/**
 * Convert a CONTENT_SVG for display.
 */

/**
 * Intrinsic size of an SVG document without parsing it.
 *
 * With the decoder switched off the box must still be laid out at the size
 * the image would have had, or a page of icons turns into a page of 300x150
 * plates. Everything needed is in the root element's attributes, so scan the
 * first tag for width/height and fall back to the viewBox's extent -- the
 * same order of preference svgtiny applies.
 *
 * \param data  document source
 * \param size  length of \a data
 * \param w     updated with the width
 * \param h     updated with the height
 */
static void svg_scan_dimensions(const char *data, size_t size, int *w, int *h,
		bool *no_ratio)
{
	size_t i, end;
	double vb[4];

	*w = 300;
	*h = 150;
	/* Nothing said otherwise yet: no attributes, no viewBox, hence no
	 * ratio -- just the default object size. */
	if (no_ratio != NULL)
		*no_ratio = true;

	if (data == NULL)
		return;

	/* Find `<svg` and the end of its tag. Only the root element is of
	 * interest and it is within the first few hundred bytes of any real
	 * document; a cap keeps a hostile file from costing a full scan. */
	if (size > 4096)
		size = 4096;

	for (i = 0; i + 4 < size; i++) {
		if (data[i] == '<' && data[i + 1] == 's' &&
		    data[i + 2] == 'v' && data[i + 3] == 'g' &&
		    (data[i + 4] == ' ' || data[i + 4] == '\t' ||
		     data[i + 4] == '\n' || data[i + 4] == '\r'))
			break;
	}
	if (i + 4 >= size)
		return;

	for (end = i; end < size && data[end] != '>'; end++)
		continue;

	/* An attribute value, as a number. Percentages are relative to the
	 * viewport, which is not a number we have here, so they are ignored
	 * and the viewBox (or the default) decides. */
	{
		struct { const char *name; size_t len; int *out; } attr[2] = {
			{ "width", 5, w },
			{ "height", 6, h }
		};
		bool got[2] = { false, false };
		unsigned a;

		for (a = 0; a < 2; a++) {
			size_t p;

			for (p = i; p + attr[a].len + 1 < end; p++) {
				const char *v;
				char *e;
				double n;

				if (data[p] != ' ' && data[p] != '\t' &&
				    data[p] != '\n' && data[p] != '\r')
					continue;
				if (strncmp(data + p + 1, attr[a].name,
						attr[a].len) != 0)
					continue;

				v = data + p + 1 + attr[a].len;
				while (v < data + end &&
				       (*v == ' ' || *v == '='))
					v++;
				if (v >= data + end ||
				    (*v != '"' && *v != '\''))
					continue;
				v++;

				n = strtod(v, &e);
				if (e != v && *e != '%' && n > 0 &&
				    n < (double)INT_MAX) {
					*attr[a].out = (int)n;
					got[a] = true;
				}
				break;
			}
		}

		/* Both lengths given: that IS an intrinsic size, ratio and
		 * all, whatever the viewBox below says. */
		if (no_ratio != NULL && got[0] && got[1])
			*no_ratio = false;
	}

	/* viewBox fills in whichever of the two the attributes did not. */
	{
		size_t p;

		for (p = i; p + 8 < end; p++) {
			const char *v;
			char *e;
			unsigned n;

			if (strncmp(data + p, "viewBox", 7) != 0)
				continue;

			v = data + p + 7;
			while (v < data + end && (*v == ' ' || *v == '='))
				v++;
			if (v >= data + end || (*v != '"' && *v != '\''))
				break;
			v++;

			for (n = 0; n < 4; n++) {
				vb[n] = strtod(v, &e);
				if (e == v)
					break;
				v = e;
				while (v < data + end &&
				       (*v == ',' || *v == ' '))
					v++;
			}

			if (n == 4 && vb[2] > 0 && vb[3] > 0 &&
			    vb[2] < (double)INT_MAX &&
			    vb[3] < (double)INT_MAX) {
				if (no_ratio != NULL)
					*no_ratio = false;

				/* Either dimension the attributes gave keeps
				 * the ratio; only the missing one is taken. */
				if (*w == 300 && *h == 150) {
					*w = (int)vb[2];
					*h = (int)vb[3];
				} else if (*w == 300) {
					*w = (int)(vb[2] * *h / vb[3]);
				} else if (*h == 150) {
					*h = (int)(vb[3] * *w / vb[2]);
				}
			}
			break;
		}
	}

	if (*w < 1)
		*w = 1;
	if (*h < 1)
		*h = 1;
}


static bool svg_convert(struct content *c)
{
	/* Switched off in settings.cfg: skip the parse entirely -- vector
	 * rasterising is the most expensive image path here and a
	 * sprite-heavy page pays it per icon -- and let svg_redraw paint the
	 * "SVG" plate over a box of the right size. */
	if (nsoption_fast_off(enable_svg) == false) {
		svg_content *svg = (svg_content *) c;
		const char *source_data;
		size_t source_size;
		int w, h;

		svg->disabled = true;

		source_data = svg_parse_source(svg, &source_size);
		svg_scan_dimensions(source_data, source_size, &w, &h,
				&c->no_intrinsic_ratio);

		c->width = w;
		c->height = h;

		content_set_ready(c);
		content_set_done(c);
		content_set_status(c, "");

		return true;
	}


	/* Establish the INTRINSIC size right away by parsing once with a
	 * nominal viewport. Width/height attributes (and, since the viewBox
	 * patch in svgtiny, a bare viewBox) win over the viewport, so a
	 * CSS-sized icon like BBC's SPORT masthead (`<svg viewBox="0 0 762
	 * 170">` with `height:1.75rem`) gets its real 762x170 ratio at the
	 * FIRST layout. Previously c->width stayed 0 until the first reformat,
	 * so the initial layout sized the box without a ratio (full width). */
	{
		svg_content *svg = (svg_content *) c;
		const char *source_data;
		size_t source_size;

		svgtiny_code code = svgtiny_SVG_ERROR;

		source_data = svg_parse_source(svg, &source_size);
		if (source_data != NULL) {
			code = svgtiny_parse(svg->diagram,
					source_data, source_size,
					nsurl_access(content_get_url(c)),
					800, 600);
		}
		if (code == svgtiny_OK) {
			svg->current_width = 800;
			svg->current_height = 600;
			c->width = svg->diagram->width;
			c->height = svg->diagram->height;
			c->no_intrinsic_dims =
					svg->diagram->no_intrinsic_dims;
			c->no_intrinsic_ratio =
					svg->diagram->no_intrinsic_ratio;
			c->no_intrinsic_w = svg->diagram->no_intrinsic_w;
			c->no_intrinsic_h = svg->diagram->no_intrinsic_h;
		}

		/* TEMPORARY: what svgtiny made of this file. A parse that fails
		 * leaves width/height at 0, which silently turns into "nothing
		 * drawn" at every use site, with no other trace. */
		{ extern void nsk_log(const char *);
		  char b[300];
		  char fills[80];
		  unsigned i, n = svg->diagram->shape_count;

		  /* Fill colours of the first few shapes: a diagram that
		   * parses, sizes and plots correctly still shows nothing if
		   * every fill came back transparent (0x1000000), which is
		   * what an unresolved `url(#gradient)` degrades to. */
		  fills[0] = '\0';
		  for (i = 0; i < n && i < 6; i++) {
			char one[14];
			snprintf(one, sizeof(one), "%x,",
				(unsigned) svg->diagram->shape[i].fill);
			strncat(fills, one,
				sizeof(fills) - strlen(fills) - 1);
		  }
		  snprintf(b, sizeof(b),
			"SVGPARSE code=%d %dx%d nointr=%d shapes=%u src=%u "
			"fills=%s '%.60s'\n",
			(int) code, c->width, c->height,
			(int) c->no_intrinsic_dims,
			n, (unsigned) source_size, fills,
			nsurl_access(content_get_url(c)));
		  nsk_log(b); }
	}

	content_set_ready(c);
	content_set_done(c);
	/* Done: update status bar */
	content_set_status(c, "");

	return true;
}

/**
 * Reformat a CONTENT_SVG.
 */

static void svg_reformat(struct content *c, int width, int height)
{
	svg_content *svg = (svg_content *) c;
	const char *source_data;
	size_t source_size;

	if (svg->disabled) {
		/* Nothing was parsed, so there is nothing to re-parse and the
		 * intrinsic size svg_convert() scanned out still stands. */
		return;
	}

	assert(svg->diagram);

	/* Avoid reformats to same width/height as we already reformatted to */
	if (width != svg->current_width || height != svg->current_height) {
		source_data = svg_parse_source(svg, &source_size);
		if (source_data == NULL)
			return;

		svgtiny_parse(svg->diagram,
			      source_data,
			      source_size,
			      nsurl_access(content_get_url(c)),
			      width,
			      height);

		svg->current_width = width;
		svg->current_height = height;

		/* The diagram was re-parsed: any raster of it is stale. */
		if (svg->cache != NULL)
			nsk_svg_stat_discard_reparse++;
		svg_discard_cache(svg);
	}

	/* What a RATIO-LESS diagram reports is just the viewport it was last
	 * parsed into -- which is this box. svg_plot_shapes() scales the
	 * shapes by width/c->width, and needs exactly these numbers to draw
	 * them 1:1; the layout side is told through no_intrinsic_ratio to
	 * size the box from the default object size instead of from them. */
	c->width = svg->diagram->width;
	c->height = svg->diagram->height;
	c->no_intrinsic_dims = svg->diagram->no_intrinsic_dims;
	c->no_intrinsic_ratio = svg->diagram->no_intrinsic_ratio;
	c->no_intrinsic_w = svg->diagram->no_intrinsic_w;
	c->no_intrinsic_h = svg->diagram->no_intrinsic_h;
}


/* svgtiny colours are 0xRRGGBB; a NetSurf colour is 0xBBGGRR. */
#define BGR(c) ((c) == svgtiny_TRANSPARENT ? NS_TRANSPARENT :		\
		((svgtiny_RED((c))) |					\
		 (svgtiny_GREEN((c)) << 8) |				\
		 (svgtiny_BLUE((c)) << 16)))


/**
 * Fill in a plotter gradient from the diagram's pool.
 *
 * \param idx      the shape's gradient index, or negative for none
 * \param opacity  the shape's own alpha, folded into every stop so the
 *                 plotter has one alpha to reason about rather than two
 * \param out      storage for the gradient
 * \param stops    storage for its stops, SVGTINY_MAX_STOPS long
 * \return `out`, or NULL when the shape has no gradient
 */
static const plot_gradient_t *svg_build_gradient(
		const struct svgtiny_diagram *diagram, int idx,
		unsigned char opacity, plot_gradient_t *out,
		plot_gradient_stop_t *stops)
{
	const struct svgtiny_gradient *g;
	unsigned int i;

	if (idx < 0 || (unsigned int) idx >= diagram->gradient_count)
		return NULL;
	g = &diagram->gradient[idx];
	if (g->stop_count < 2)
		return NULL;

	for (i = 0; i < g->stop_count; i++) {
		stops[i].offset = g->stop[i].offset;
		stops[i].color = BGR(g->stop[i].color);
		stops[i].alpha = (unsigned char)
				(g->stop[i].alpha * opacity / 255);
	}

	out->type = g->type == SVGTINY_GRADIENT_RADIAL ?
			PLOT_GRADIENT_RADIAL : PLOT_GRADIENT_LINEAR;
	out->spread = (plot_gradient_spread_t) g->spread;
	out->x0 = g->x0;
	out->y0 = g->y0;
	out->x1 = g->x1;
	out->y1 = g->y1;
	out->r = g->r;
	for (i = 0; i < 6; i++)
		out->transform[i] = g->transform[i];
	out->stops = stops;
	out->stop_count = g->stop_count;
	return out;
}


/**
 * Redraw a CONTENT_SVG.
 */

static bool
svg_plot_shapes(struct content *c,
		    int x,
		    int y,
		    int width,
		    int height,
		    const struct rect *clip,
		    const struct redraw_context *ctx,
		    float scale,
		    colour background_colour)
{
	svg_content *svg = (svg_content *) c;
	float transform[6];
	struct svgtiny_diagram *diagram = svg->diagram;
	int px, py;
	unsigned int i, j;
	plot_clip_path_t clips[SVGTINY_MAX_CLIPS];
	/* Scratch for the shape being plotted: the plotter only reads these
	 * during the call, so one set is reused down the loop. */
	plot_gradient_t fill_grad, stroke_grad;
	plot_gradient_stop_t fill_stops[SVGTINY_MAX_STOPS];
	plot_gradient_stop_t stroke_stops[SVGTINY_MAX_STOPS];
	plot_font_style_t fstyle = *plot_style_font;
	plot_style_t pstyle;
	nserror res;
	bool cropped = false;
	bool ok = true;

	/* Everything here is sized off `transform`, which is built from the
	 * target box -- and the box dimensions already carry the page zoom. */
	(void) scale;

	assert(diagram);

	/* preserveAspectRatio, as parsed off the root <svg>. The default,
	 * "xMidYMid meet", scales uniformly to FIT the box and centres --
	 * without it Apple's footer icons (viewBox-only SVGs drawn via
	 * `background-size:100% 56px`) smeared across the whole box. `slice`
	 * scales to COVER instead and lets the overflow be cropped, which is
	 * how redhat.com shows only the hat of its 613x145 logo in a 32x24
	 * box; fitted, the whole wordmark shrank into an illegible smudge. */
	if (c->width > 0 && c->height > 0 &&
			diagram->par_fit != svgtiny_PAR_NONE) {
		float sx = (float) width / (float) c->width;
		float sy = (float) height / (float) c->height;
		float s = (diagram->par_fit == svgtiny_PAR_SLICE) ?
				((sx > sy) ? sx : sy) :
				((sx < sy) ? sx : sy);

		transform[0] = s;
		transform[3] = s;
		transform[4] = x + svgtiny_par_offset(diagram->par_align_x,
				width - c->width * s);
		transform[5] = y + svgtiny_par_offset(diagram->par_align_y,
				height - c->height * s);
	} else if (c->width > 0 && c->height > 0) {
		transform[0] = (float) width / (float) c->width;
		transform[3] = (float) height / (float) c->height;
		transform[4] = x;
		transform[5] = y;
	} else {
		transform[0] = (float) width / (float) c->width;
		transform[3] = (float) height / (float) c->height;
		transform[4] = x;
		transform[5] = y;
	}
	transform[1] = 0;
	transform[2] = 0;

	/* `slice` deliberately overflows the box, so it has to be cropped to
	 * it. The offscreen raster path gets that for free (it draws into a
	 * width x height buffer); this is the direct-plot fallback. */
	if (diagram->par_fit == svgtiny_PAR_SLICE) {
		struct rect r = { x, y, x + width, y + height };

		if (r.x0 < clip->x0) r.x0 = clip->x0;
		if (r.y0 < clip->y0) r.y0 = clip->y0;
		if (r.x1 > clip->x1) r.x1 = clip->x1;
		if (r.y1 > clip->y1) r.y1 = clip->y1;
		if (r.x0 >= r.x1 || r.y0 >= r.y1)
			return true;
		if (ctx->plot->clip(ctx, &r) != NSERROR_OK)
			return false;
		cropped = true;
	}

	for (i = 0; i != diagram->shape_count; i++) {
		/* A raster fill: the shape's own paint is transparent, so the
		 * image IS the shape. It goes through the path plot as a
		 * texture rather than through plot->bitmap, so that the
		 * element's clip-path applies to it: speedtest.net's gauge
		 * is one gradient-ring PNG behind a <clipPath> whose wedge
		 * grows with the measured speed, and a bitmap plot painted
		 * the whole ring (or, before the raster was fetched at all,
		 * nothing -- the grey arc the page keeps underneath). The
		 * stroke on the same element still draws over its picture,
		 * the plotter filling before it strokes. */
		struct bitmap *fill_bm = NULL;

		if (diagram->shape[i].fill_image >= 0 &&
				(unsigned) diagram->shape[i].fill_image <
					diagram->image_count) {
			fill_bm = svg_raster_get(diagram->image[
					diagram->shape[i].fill_image].href);
		}

		if (diagram->shape[i].path) {
			pstyle.fill_bitmap = fill_bm;
			if (fill_bm != NULL) {
				/* Pixel space -> the path's own space: image_*
				 * are in path units, so the plotter's matrix
				 * carries both alike. */
				int bw = guit->bitmap->get_width(fill_bm);
				int bh = guit->bitmap->get_height(fill_bm);

				pstyle.fill_bitmap_transform[0] = bw > 0 ?
					diagram->shape[i].image_width / bw :
					1.0f;
				pstyle.fill_bitmap_transform[1] = 0.0f;
				pstyle.fill_bitmap_transform[2] = 0.0f;
				pstyle.fill_bitmap_transform[3] = bh > 0 ?
					diagram->shape[i].image_height / bh :
					1.0f;
				pstyle.fill_bitmap_transform[4] =
					diagram->shape[i].image_x;
				pstyle.fill_bitmap_transform[5] =
					diagram->shape[i].image_y;
			}
			pstyle.stroke_width = plot_style_int_to_fixed(
					diagram->shape[i].stroke_width);
			pstyle.stroke_colour = BGR(diagram->shape[i].stroke);
			pstyle.fill_colour = BGR(diagram->shape[i].fill);
			/* Carry the shape's fill alpha in the NetSurf colour's
			 * inverse-alpha top byte, so translucent gradient
			 * stops / fill-opacity composite (via the alpha-aware
			 * fill plotter) instead of rendering solid. */
			if (pstyle.fill_colour != NS_TRANSPARENT &&
					diagram->shape[i].fill_opacity < 255) {
				pstyle.fill_colour = (pstyle.fill_colour &
						0x00ffffff) |
					((colour)(255 -
					 diagram->shape[i].fill_opacity) << 24);
			}
			if (pstyle.stroke_colour != NS_TRANSPARENT &&
					diagram->shape[i].stroke_opacity < 255) {
				pstyle.stroke_colour = (pstyle.stroke_colour &
						0x00ffffff) |
					((colour)(255 -
					 diagram->shape[i].stroke_opacity) << 24);
			}
			pstyle.fill_even_odd =
					diagram->shape[i].fill_even_odd != 0;
			/* The SVGTINY_LINECAP_ and SVGTINY_LINEJOIN_
			 * constants are declared in the same order as the
			 * PLOT_LINE_ ones, deliberately, so a plain cast
			 * carries them across. */
			pstyle.stroke_line_cap = (plot_line_cap_t)
					diagram->shape[i].stroke_linecap;
			pstyle.stroke_line_join = (plot_line_join_t)
					diagram->shape[i].stroke_linejoin;
			/* The dash pattern lives in the shape for as long as
			 * the diagram does, so pointing at it is enough. */
			pstyle.stroke_dash_count =
					diagram->shape[i].stroke_dash_count;
			pstyle.stroke_dashes = pstyle.stroke_dash_count ?
					diagram->shape[i].stroke_dash : NULL;
			pstyle.stroke_dash_offset =
					diagram->shape[i].stroke_dash_offset;
			/* clip-path / mask: repack the shape's indices into
			 * the pool as the plotter's flat array. */
			pstyle.clip_path_count = 0;
			pstyle.clip_paths = clips;
			for (j = 0; j < diagram->shape[i].clip_count; j++) {
				unsigned int k =
					diagram->shape[i].clip_idx[j];

				if (k >= diagram->clip_count)
					continue;
				clips[pstyle.clip_path_count].path =
						diagram->clip[k].path;
				clips[pstyle.clip_path_count].path_length =
						diagram->clip[k].path_length;
				clips[pstyle.clip_path_count].even_odd =
						diagram->clip[k].even_odd != 0;
				clips[pstyle.clip_path_count].subtract =
						diagram->clip[k].subtract != 0;
				pstyle.clip_path_count++;
			}
			/* Gradient paints, if the shape carries any. */
			pstyle.fill_gradient = svg_build_gradient(diagram,
					diagram->shape[i].fill_gradient,
					diagram->shape[i].fill_opacity,
					&fill_grad, fill_stops);
			pstyle.stroke_gradient = svg_build_gradient(diagram,
					diagram->shape[i].stroke_gradient,
					diagram->shape[i].stroke_opacity,
					&stroke_grad, stroke_stops);
			res = ctx->plot->path(ctx,
					&pstyle,
					diagram->shape[i].path,
					diagram->shape[i].path_length,
					transform);
			if (res != NSERROR_OK) {
				NSLOG(netsurf, WARNING,
				      "svg: abandoned after path plot failed: "
				      "res=%d shape=%u/%u plen=%u intrinsic=%dx%d "
				      "box=%dx%d url=%.60s",
				      (int) res, i, diagram->shape_count,
				      diagram->shape[i].path_length,
				      c->width, c->height, width, height,
				      nsurl_access(content_get_url(c)));
				ok = false;
				break;
			}

		} else if (diagram->shape[i].text) {
			int size;

			/* The glyph plotter has no alpha, so a translucent fill
			 * would be painted solid. Badges stack one or two dark
			 * copies of each label a pixel below the white one to
			 * fake a shadow (shields.io additionally blurs the
			 * strongest, which we cannot do either), and drawing
			 * those at full strength smears the word -- which is
			 * what made "build"/"success" look stretched. Anything
			 * not essentially opaque is decoration here: drop it
			 * and paint the rest solid. */
			if (diagram->shape[i].fill_opacity < 230)
				continue;

			px = transform[0] * diagram->shape[i].text_x +
				transform[2] * diagram->shape[i].text_y +
				transform[4];
			py = transform[1] * diagram->shape[i].text_x +
				transform[3] * diagram->shape[i].text_y +
				transform[5];

			/* Before the parser carried them, every SVG string was
			 * drawn 8px, black and left-aligned regardless of what
			 * it asked for. A shields.io badge is white 11px
			 * centred over each half, so its labels rendered as
			 * dark specks jammed against the left edge.
			 *
			 * The size scales by `transform`, NOT by `scale`. Every
			 * coordinate above goes through the matrix, which maps
			 * the diagram's intrinsic size onto the target box --
			 * and nsk_offscreen_raster() calls this back with a box
			 * NSK_OFFSCREEN_SUPERSAMPLE (3) times oversized, then
			 * box-filters the result down. Sizing the font off
			 * `scale` instead left the glyphs at 1:1 inside a 3x
			 * raster, so every SVG label came out a third of its
			 * proper size -- which is what made the shields.io
			 * badges illegible. `scale` is already folded into the
			 * box dimensions the matrix is built from, so using it
			 * as well would count the page zoom twice.
			 *
			 * plot_font_style.size is in POINTS (html/font.c goes
			 * through css_unit_font_size_len2pt), while an SVG user
			 * unit is a CSS pixel: 72/96. */
			size = (int) (diagram->shape[i].font_size * 0.75f *
					transform[0] * PLOT_STYLE_SCALE);
			if (size < 1 * PLOT_STYLE_SCALE)
				size = 1 * PLOT_STYLE_SCALE;

			fstyle.background = 0xffffff;
			fstyle.foreground = BGR(diagram->shape[i].fill);
			if (fstyle.foreground == NS_TRANSPARENT)
				fstyle.foreground = 0x000000;
			fstyle.size = size;

			/* text-anchor shifts the run against its own width. */
			if (diagram->shape[i].text_anchor !=
					SVGTINY_TEXT_ANCHOR_START) {
				int tw = 0;

				if (guit->layout->width(&fstyle,
						diagram->shape[i].text,
						strlen(diagram->shape[i].text),
						&tw) == NSERROR_OK) {
					px -= (diagram->shape[i].text_anchor ==
						SVGTINY_TEXT_ANCHOR_MIDDLE) ?
							tw / 2 : tw;
				}
			}

			res = ctx->plot->text(ctx,
					      &fstyle,
					      px, py,
					      diagram->shape[i].text,
					      strlen(diagram->shape[i].text));
			if (res != NSERROR_OK) {
				NSLOG(netsurf, WARNING,
				      "svg: abandoned after text plot failed: "
				      "res=%d shape=%u/%u url=%.60s", (int) res, i,
				      diagram->shape_count,
				      nsurl_access(content_get_url(c)));
				ok = false;
				break;
			}
		}
	}

#undef BGR

	/* Hand the caller's clip rectangle back, so a cropped icon does not
	 * silently shrink everything plotted after it. */
	if (cropped && ctx->plot->clip(ctx, clip) != NSERROR_OK)
		ok = false;

	return ok;
}


struct svg_raster_ctx {
	struct content *c;
	float scale;
	colour background_colour;
};

static void svg_raster_draw(const struct redraw_context *ctx, void *pw,
		int width, int height)
{
	struct svg_raster_ctx *r = pw;
	struct rect clip = { 0, 0, width, height };

	svg_plot_shapes(r->c, 0, 0, width, height, &clip, ctx,
			r->scale, r->background_colour);
}


/* exported interface documented in image/svg.h */
struct bitmap *svg_get_raster(struct content *c, int width, int height)
{
	svg_content *svg = (svg_content *) c;
	struct svg_raster_ctx r;

	if (c == NULL || width <= 0 || height <= 0)
		return NULL;
	if ((long) width * height > NSK_OFFSCREEN_MAX_PIXELS)
		return NULL;

	if (svg->cache != NULL &&
	    (svg->cache_width != width || svg->cache_height != height)) {
		nsk_svg_stat_discard_size++;
		svg_discard_cache(svg);
	}

	if (svg->cache != NULL)
		return svg->cache;

	/* Parse at the size asked for: svgtiny bakes the viewport into the
	 * shapes, so a diagram laid out for another size rasterises wrong. */
	svg_reformat(c, width, height);
	if (svg->diagram == NULL)
		return NULL;

	r.c = c;
	r.scale = 1.0;
	/* Transparent: a canvas composites what it is given, and a background
	 * under the shapes would put an opaque rectangle on the canvas where
	 * the SVG meant to leave it alone. */
	r.background_colour = NS_TRANSPARENT;

	nsk_svg_stat_fill++;
	svg->cache = nsk_offscreen_raster_ss(width, height, 1,
					     svg_raster_draw, &r);
	if (svg->cache != NULL) {
		svg->cache_width = width;
		svg->cache_height = height;
	}

	return svg->cache;
}



/**
 * Draw a CONTENT_SVG at one position, via the raster cache where possible.
 */

static bool
svg_redraw_internal(struct content *c,
		    int x,
		    int y,
		    int width,
		    int height,
		    const struct rect *clip,
		    const struct redraw_context *ctx,
		    float scale,
		    colour background_colour)
{
	svg_content *svg = (svg_content *) c;

	/* An SVG with no intrinsic size and no viewBox has no coordinate
	 * system of its own: its user units ARE the viewport it was parsed
	 * into, so it has to be re-parsed at the box it is being drawn in.
	 * Nothing else does that -- layout only reformats when the box WIDTH
	 * differs from the object's available width, so a box whose height
	 * changed (the usual `height:16px` icon, laid out once at 0 before the
	 * style applied) kept a diagram one pixel tall. svg_plot_shapes() then
	 * centred that 1-unit "image" in the 16px box and drew the shapes 8px
	 * down, so the bottom half of cbsnews.com's "THE FREE PRESS" logo fell
	 * outside the icon and was clipped.
	 *
	 * In CSS pixels, not the device pixels handed in: the SVG's absolute
	 * lengths must keep meaning CSS px, and svg_plot_shapes() scales the
	 * diagram from there up to the raster. Same reasoning as
	 * html_redraw_mask_draw(). */
	if (c->no_intrinsic_ratio && width > 0 && height > 0) {
		int cw = (scale > 0.0f) ? (int) (width / scale + 0.5f) : width;
		int ch = (scale > 0.0f) ? (int) (height / scale + 0.5f) : height;

		if (cw > 0 && ch > 0)
			svg_reformat(c, cw, ch);
	}

	if (width > 0 && height > 0 &&
	    (long) width * height <= NSK_OFFSCREEN_MAX_PIXELS) {
		if (svg->cache != NULL &&
		    (svg->cache_width != width ||
		     svg->cache_height != height)) {
			nsk_svg_stat_discard_size++;
			svg_discard_cache(svg);
		}

		if (svg->cache == NULL) {
			struct svg_raster_ctx r = {
				c, scale, background_colour
			};

			/* No supersampling: the path plotter antialiases in
			 * its own right now (plutovg, analytic coverage) and
			 * SVG text goes through FreeType, which does too.
			 * Oversampling on top of that is nine times the
			 * rasterising work and two intermediate buffers nine
			 * times the size, for a picture that is if anything
			 * slightly softer -- a 3x grid resolves ten coverage
			 * levels where plutovg resolves 256. On brave.com's
			 * 246x257 VPN illustration the host benchmark puts one
			 * cache fill at 1.8ms this way against 10.8ms at 3x,
			 * and the intermediates at 1.2MB against 10.7MB. */
			nsk_svg_stat_fill++;
			svg->cache = nsk_offscreen_raster_ss(width, height, 1,
					svg_raster_draw, &r);
			if (svg->cache != NULL) {
				svg->cache_width = width;
				svg->cache_height = height;
			} else {
				/* HUNTING (youtube icons as solid squares):
				 * the raster was refused -- too big, out of
				 * memory, or nsk_offscreen_raster_ss() found it
				 * a solid block. Say what the diagram looked
				 * like at that moment. */
				extern void nsk_log(const char *);
				static int budget = 30;

				if (budget > 0) {
					char b[160];
					const struct svgtiny_diagram *d =
							svg->diagram;

					budget--;
					snprintf(b, sizeof(b),
						 "SVGNOCACHE %dx%d cw=%d ch=%d "
						 "shapes=%u dw=%d dh=%d st=%d "
						 "fill0=%08x pathlen0=%u\n",
						 width, height, c->width,
						 c->height,
						 d != NULL ? d->shape_count : 0,
						 d != NULL ? d->width : -1,
						 d != NULL ? d->height : -1,
						 (int) c->status,
						 (d != NULL && d->shape_count)
							? (unsigned) d->shape[0].fill : 0,
						 (d != NULL && d->shape_count)
							? d->shape[0].path_length : 0);
					nsk_log(b);
				}
			}
		}

		if (svg->cache != NULL) {
			return ctx->plot->bitmap(ctx, svg->cache, x, y,
					width, height, background_colour,
					BITMAPF_NONE) == NSERROR_OK;
		}
	}

	/* Raster unavailable (too large, or out of memory): plot the paths
	 * straight to the target as before. */
	nsk_svg_stat_direct++;
	return svg_plot_shapes(c, x, y, width, height, clip, ctx, scale,
			background_colour);
}


/**
 * Redraw a CONTENT_SVG.
 */

static bool svg_redraw(struct content *c, struct content_redraw_data *data,
		const struct rect *clip, const struct redraw_context *ctx)
{
	int x = data->x;
	int y = data->y;

	if ((data->width <= 0) && (data->height <= 0)) {
		/* No point trying to plot SVG if it does not occupy a valid
		 * area */
		return true;
	}

	if (((svg_content *) c)->disabled) {
		return image_plot_holder("SVG", false, x, y,
					 data->width, data->height, ctx);
	}

	if ((data->repeat_x == false) && (data->repeat_y == false)) {
		/* Simple case: SVG is not tiled */
		return svg_redraw_internal(c, x, y,
				data->width, data->height,
				clip, ctx, data->scale,
				data->background_colour);
	} else {
		/* Tiled redraw required.  SVG repeats to extents of clip
		 * rectangle, in x, y or both directions */
		int x0, y0, x1, y1;

		/* Find the redraw boundaries to loop within */
		x0 = x;
		if (data->repeat_x) {
			for (; x0 > clip->x0; x0 -= data->width);
			x1 = clip->x1;
		} else {
			x1 = x + 1;
		}
		y0 = y;
		if (data->repeat_y) {
			for (; y0 > clip->y0; y0 -= data->height);
			y1 = clip->y1;
		} else {
			y1 = y + 1;
		}

		/* Repeatedly plot the SVG across the area */
		for (y = y0; y < y1; y += data->height) {
			for (x = x0; x < x1; x += data->width) {
				if (!svg_redraw_internal(c, x, y,
						data->width, data->height,
						clip, ctx, data->scale,
						data->background_colour)) {
					return false;
				}
			}
		}
	}

	return true;
}


/**
 * Destroy a CONTENT_SVG and free all resources it owns.
 */

static void svg_destroy(struct content *c)
{
	svg_content *svg = (svg_content *) c;

	svg_discard_cache(svg);

	free(svg->fragment);
	svg->fragment = NULL;

	if (svg->diagram != NULL)
		svgtiny_free(svg->diagram);
}


static nserror svg_clone(const struct content *old, struct content **newc)
{
	svg_content *svg;
	nserror error;

	svg = calloc(1, sizeof(svg_content));
	if (svg == NULL)
		return NSERROR_NOMEM;

	error = content__clone(old, &svg->base);
	if (error != NSERROR_OK) {
		content_destroy(&svg->base);
		return error;
	}

	/* Simply replay create/convert */
	error = svg_create_svg_data(svg);
	if (error != NSERROR_OK) {
		content_destroy(&svg->base);
		return error;
	}

	if (old->status == CONTENT_STATUS_READY ||
			old->status == CONTENT_STATUS_DONE) {
		if (content__clone_convert(&svg->base) == false) {
			content_destroy(&svg->base);
			return NSERROR_CLONE_FAILED;
		}
	}

	*newc = (struct content *) svg;

	return NSERROR_OK;
}

static content_type svg_content_type(void)
{
	return CONTENT_IMAGE;
}

static const content_handler svg_content_handler = {
	.create = svg_create,
	.data_complete = svg_convert,
	.reformat = svg_reformat,
	.destroy = svg_destroy,
	.redraw = svg_redraw,
	.clone = svg_clone,
	.type = svg_content_type,
	/* Upstream keeps one SVG content per user, because svg_reformat()
	 * re-parses whenever the diagram is drawn at a size it was not parsed
	 * for -- so one content shared by two boxes of different sizes would
	 * bounce between them. That trade is badly wrong for the way pages
	 * actually use SVG: investing.com draws 134 sprite symbols (29
	 * distinct) and repeats one 249KB `data:` illustration 61 times, and
	 * paid for a separate parse of every one.
	 *
	 * So share, and watch for the bounce instead of assuming it:
	 * nsk_svg_stat_discard_reparse counts a re-parse that threw away a
	 * raster, and PROF reports it as `svgraster discard(reparse)`.
	 *
	 * fragment_scoped keeps sprite symbols apart -- the low-level cache
	 * defragments, so one sprite file backs every `sprite.svg#icon;fill=`
	 * that points into it, and only the fragment says which symbol (and
	 * colour) a content actually holds. */
	.fragment_scoped = true
};

static const char *svg_types[] = {
	"image/svg",
	"image/svg+xml"
};


CONTENT_FACTORY_REGISTER_TYPES(svg, svg_types, svg_content_handler);

/*
 * This file is part of Libsvgtiny
 * Licensed under the MIT License,
 *                http://opensource.org/licenses/mit-license.php
 * Copyright 2008 James Bursa <james@semichrome.net>
 */

#ifndef SVGTINY_INTERNAL_H
#define SVGTINY_INTERNAL_H

#include <stdbool.h>

#include <dom/dom.h>

#ifndef UNUSED
#define UNUSED(x) ((void) (x))
#endif

/* A stop as PARSED: distinct from the public struct svgtiny_gradient_stop,
 * which is what a renderer finally gets, because opacity stays a float
 * through the cascade and only rounds to 0..255 on the way out. */
struct svgtiny_parse_stop {
	float offset;
	svgtiny_colour color;
	float opacity;		/* stop-opacity, 0..1 (default 1) */
};

#define svgtiny_MAX_STOPS SVGTINY_MAX_STOPS
#define svgtiny_LINEAR_GRADIENT 0x2000000

struct svgtiny_parse_state_gradient {
	unsigned int linear_gradient_stop_count;
	dom_string *gradient_x1, *gradient_y1, *gradient_x2, *gradient_y2;
	/* radialGradient: reuses gradient_x1/y1 as cx/cy, plus radius here */
	bool gradient_radial;
	dom_string *gradient_r;
	/* radialGradient focal point; NULL means "same as the centre", which
	 * is what SVG defaults fx/fy to. */
	dom_string *gradient_fx, *gradient_fy;
	unsigned char gradient_spread;	/* enum svgtiny_gradient_spread */
	struct svgtiny_parse_stop gradient_stop[svgtiny_MAX_STOPS];
	bool gradient_user_space_on_use;
	struct {
		float a, b, c, d, e, f;
	} gradient_transform;
};

/* One rule from a document <style> sheet: a single simple selector
 * (".class", "#id" or a tag name) plus the paint declarations svgtiny
 * understands.  Anything more complex is dropped at parse time. */
struct svgtiny_css_rule {
	char *selector;
	char *fill;
	char *stroke;
	char *stroke_width;
	char *color;
	char *stroke_linecap;
	char *stroke_linejoin;
	char *stroke_dasharray;
	char *stroke_dashoffset;
	struct svgtiny_css_rule *next;
};

struct svgtiny_parse_state {
	struct svgtiny_diagram *diagram;
	dom_document *document;

	/* rules collected from <style> elements; owned by the top-level
	 * svgtiny_parse() invocation, shared by the by-value state copies */
	struct svgtiny_css_rule *css_rules;

	float viewport_width;
	float viewport_height;

	/* current transformation matrix */
	struct {
		float a, b, c, d, e, f;
	} ctm;

	/*struct css_style style;*/

	/* paint attributes */
	svgtiny_colour fill;
	svgtiny_colour stroke;
	/* the `color` property, i.e. what `currentColor` resolves to; inherits
	 * through the by-value state copies like any other paint attribute */
	svgtiny_colour current_color;
	int stroke_width;

	/* Opacity, 0..1. `group` is the accumulated `opacity` property of this
	 * element and its ancestors -- SVG applies it to the whole subtree, and
	 * because child parsers work on a by-value copy of the state it simply
	 * multiplies down. sublimetext.com's decorative `icon_grey_*.svg` wrap
	 * everything in `<g opacity="0.1">`, and without this they painted as
	 * solid mid-grey wedges instead of a faint watermark. */
	float group_opacity;
	float fill_opacity;
	float stroke_opacity;

	/* `fill-rule`, inherited down the by-value state copy like the paint
	 * attributes. False = nonzero (the SVG initial value). */
	bool fill_even_odd;

	/* `stroke-linecap` / `stroke-linejoin`, same inheritance. Values are
	 * the SVGTINY_LINECAP_* / SVGTINY_LINEJOIN_* constants, whose zero is
	 * the SVG initial value (butt / miter). */
	unsigned char stroke_linecap;
	unsigned char stroke_linejoin;

	/* `stroke-dasharray` / `stroke-dashoffset` in USER units, inherited
	 * down the by-value state copy. Zero count is `none`, the initial
	 * value. The list is already even-length (see svgtiny_parse_dash). */
	float stroke_dash[SVGTINY_MAX_DASHES];
	unsigned char stroke_dash_count;
	float stroke_dash_offset;

	/* Clip regions in force: this element's `clip-path`/`mask` and its
	 * ancestors', as indices into diagram->clip. Inherits down the
	 * by-value state copy, which is what makes a clip on a <g> reach every
	 * shape in its subtree. */
	unsigned short clip_idx[SVGTINY_MAX_CLIPS];
	unsigned char clip_count;
	/* Depth of clip-geometry parsing, to stop a <clipPath> that refers to
	 * itself (directly or through a chain) from recursing forever. */
	unsigned char clip_depth;

	/* Depth of <use> resolution, for the same reason. */
	unsigned char use_depth;

	/* Text presentation, inherited down the by-value state copy the way
	 * the paint attributes are. `font_size` is in user units (SVG's
	 * initial value is medium, i.e. 16). */
	float font_size;
	enum {
		svgtiny_ANCHOR_START = 0,
		svgtiny_ANCHOR_MIDDLE,
		svgtiny_ANCHOR_END
	} text_anchor;

	/* gradients */
	struct svgtiny_parse_state_gradient fill_grad;
	struct svgtiny_parse_state_gradient stroke_grad;

	/* `fill="url(#p)"` where #p is a <pattern> holding one image: the
	 * pool index of that image, and where it sits within the shape's
	 * bounding box as fractions of it (the pattern's own content
	 * transform, which is what a design tool bakes the fit into).
	 *
	 * An index rather than a string because the state is copied BY VALUE
	 * into every child parser: an owned pointer here would be freed once
	 * per copy. -1 means no raster fill. */
	short fill_image;
	float fill_image_x, fill_image_y;
	float fill_image_w, fill_image_h;

	/* Interned strings */
#define SVGTINY_STRING_ACTION2(n,nn) dom_string *interned_##n;
#include "svgtiny_strings.h"
#undef SVGTINY_STRING_ACTION2

};

struct svgtiny_list;

/* svgtiny.c */
float svgtiny_parse_length(dom_string *s, int viewport_size,
		const struct svgtiny_parse_state state);
void svgtiny_parse_color(dom_string *s, svgtiny_colour *c,
		struct svgtiny_parse_state_gradient *grad,
		struct svgtiny_parse_state *state);
void svgtiny_parse_transform(char *s, float *ma, float *mb,
		float *mc, float *md, float *me, float *mf);
struct svgtiny_shape *svgtiny_add_shape(struct svgtiny_parse_state *state);
void svgtiny_transform_path(float *p, unsigned int n,
		struct svgtiny_parse_state *state);
#if (defined(_GNU_SOURCE) && !defined(__APPLE__) || defined(__amigaos4__) || defined(__HAIKU__) || (defined(_POSIX_C_SOURCE) && ((_POSIX_C_SOURCE - 0) >= 200809L)))
#define HAVE_STRNDUP
#else
#undef HAVE_STRNDUP
char *svgtiny_strndup(const char *s, size_t n);
#define strndup svgtiny_strndup
#endif

dom_element *svgtiny_lookup_id(const char *id, size_t idlen,
		struct svgtiny_parse_state *state);

/* svgtiny_gradient.c */
void svgtiny_find_gradient(const char *id,
		struct svgtiny_parse_state_gradient *grad,
		struct svgtiny_parse_state *state);
/**
 * Register a parsed gradient in the diagram's pool.
 *
 * \param grad   the gradient as parsed (fill_grad or stroke_grad)
 * \param p      the shape's path in USER space, for objectBoundingBox units
 * \param n      length of p
 * \param flat        the colour to paint when no paint server was registered
 * \param flat_alpha  its alpha
 * \param render      set false when SVG says the element is not painted at
 *                    all: objectBoundingBox units on a zero-area box
 * \return pool index, or -1 for every degenerate case, when the caller paints
 *         `flat` instead -- or nothing, if `render` came back false
 */
int svgtiny_gradient_register(struct svgtiny_parse_state_gradient *grad,
		const float *p, unsigned int n,
		struct svgtiny_parse_state *state,
		svgtiny_colour *flat, unsigned char *flat_alpha, bool *render);
void svgtiny_gradient_flat(const struct svgtiny_parse_state_gradient *grad,
		svgtiny_colour *colour, unsigned char *alpha);
void svgtiny_path_bbox(const float *p, unsigned int n,
		float *x0, float *y0, float *x1, float *y1);
void svgtiny_matrix_mul(float *r, const float *a, const float *b);

/* svgtiny_list.c */
struct svgtiny_list *svgtiny_list_create(size_t item_size);
unsigned int svgtiny_list_size(struct svgtiny_list *list);
svgtiny_code svgtiny_list_resize(struct svgtiny_list *list,
		unsigned int new_size);
void *svgtiny_list_get(struct svgtiny_list *list,
		unsigned int i);
void *svgtiny_list_push(struct svgtiny_list *list);
void svgtiny_list_free(struct svgtiny_list *list);

#endif

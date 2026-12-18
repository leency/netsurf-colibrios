/*
 * This file is part of Libsvgtiny
 * Licensed under the MIT License,
 *                http://opensource.org/licenses/mit-license.php
 * Copyright 2008 James Bursa <james@semichrome.net>
 */

#include <assert.h>
#include <math.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#include "svgtiny.h"
#include "svgtiny_internal.h"

#undef GRADIENT_DEBUG

static svgtiny_code svgtiny_parse_linear_gradient(dom_element *linear,
		struct svgtiny_parse_state_gradient *grad,
		struct svgtiny_parse_state *state);
static svgtiny_code svgtiny_parse_radial_gradient(dom_element *radial,
		struct svgtiny_parse_state_gradient *grad,
		struct svgtiny_parse_state *state);
static void svgtiny_parse_gradient_stops(dom_element *gradient,
		struct svgtiny_parse_state_gradient *grad,
		struct svgtiny_parse_state *state);
static float svgtiny_parse_gradient_offset(const char *s);
static void svgtiny_gradient_colour_at(
		const struct svgtiny_parse_state_gradient *grad,
		float r, svgtiny_colour *colour, float *opacity);


/**
 * Find a gradient by id and parse it.
 */

void svgtiny_find_gradient(const char *id,
		struct svgtiny_parse_state_gradient *grad,
		struct svgtiny_parse_state *state)
{
	dom_element *gradient;
	dom_string *name;
	dom_exception exc;

	#ifdef GRADIENT_DEBUG
	fprintf(stderr, "svgtiny_find_gradient: id \"%s\"\n", id);
	#endif

	grad->linear_gradient_stop_count = 0;
	if (grad->gradient_x1 != NULL)
		dom_string_unref(grad->gradient_x1);
	if (grad->gradient_y1 != NULL)
		dom_string_unref(grad->gradient_y1);
	if (grad->gradient_x2 != NULL)
		dom_string_unref(grad->gradient_x2);
	if (grad->gradient_y2 != NULL)
		dom_string_unref(grad->gradient_y2);
	grad->gradient_x1 = dom_string_ref(state->interned_zero_percent);
	grad->gradient_y1 = dom_string_ref(state->interned_zero_percent);
	grad->gradient_x2 = dom_string_ref(state->interned_hundred_percent);
	grad->gradient_y2 = dom_string_ref(state->interned_zero_percent);
	grad->gradient_radial = false;
	if (grad->gradient_r != NULL)
		dom_string_unref(grad->gradient_r);
	grad->gradient_r = dom_string_ref(state->interned_fifty_percent);
	if (grad->gradient_fx != NULL) {
		dom_string_unref(grad->gradient_fx);
		grad->gradient_fx = NULL;
	}
	if (grad->gradient_fy != NULL) {
		dom_string_unref(grad->gradient_fy);
		grad->gradient_fy = NULL;
	}
	grad->gradient_spread = SVGTINY_SPREAD_PAD;
	grad->gradient_user_space_on_use = false;
	grad->gradient_transform.a = 1;
	grad->gradient_transform.b = 0;
	grad->gradient_transform.c = 0;
	grad->gradient_transform.d = 1;
	grad->gradient_transform.e = 0;
	grad->gradient_transform.f = 0;
	
	gradient = svgtiny_lookup_id(id, strlen(id), state);
	if (gradient == NULL) {
		#ifdef GRADIENT_DEBUG
		fprintf(stderr, "gradient \"%s\" not found
", id);
		#endif
		return;
	}

	exc = dom_node_get_node_name(gradient, &name);
	if (exc != DOM_NO_ERR) {
		dom_node_unref(gradient);
		return;
	}
	
	/* Caseless, because a document parsed as HTML rather than XML -- which
	 * is every inline <svg> in a page -- reaches us with its element names
	 * folded to lower case. */
	if (dom_string_caseless_isequal(name, state->interned_linearGradient))
		svgtiny_parse_linear_gradient(gradient, grad, state);
	else if (dom_string_caseless_isequal(name,
			state->interned_radialGradient))
		svgtiny_parse_radial_gradient(gradient, grad, state);

	dom_node_unref(gradient);
	dom_string_unref(name);

	#ifdef GRADIENT_DEBUG
	fprintf(stderr, "linear_gradient_stop_count %i\n",
			grad->linear_gradient_stop_count);
	#endif
}


/**
 * Follow a gradient's `href` to the gradient it inherits stops and geometry
 * from.
 *
 * SVG 1.1 spells this `xlink:href` and SVG 2 renamed it to plain `href`;
 * files in the wild use either, and Illustrator and Figma both still emit the
 * namespaced form. Worse, an HTML parser puts the namespaced one in the xlink
 * namespace under the local name "href", so neither literal spelling finds
 * it -- hence the walk over the attribute map, taking anything called href or
 * *:href. Only a same-document `#id` is followed: a reference into another
 * file has no document to resolve against here.
 */
static void svgtiny_gradient_inherit(dom_element *el,
		struct svgtiny_parse_state_gradient *grad,
		struct svgtiny_parse_state *state)
{
	dom_namednodemap *attrs = NULL;
	dom_string *value = NULL;
	uint32_t count = 0, i;

	UNUSED(state);

	if (dom_node_get_attributes((dom_node *) el, &attrs) != DOM_NO_ERR ||
			attrs == NULL)
		return;

	dom_namednodemap_get_length(attrs, &count);
	for (i = 0; i < count && value == NULL; i++) {
		dom_node *a = NULL;
		dom_string *an = NULL;

		if (dom_namednodemap_item(attrs, i, &a) != DOM_NO_ERR ||
				a == NULL)
			continue;
		if (dom_node_get_node_name(a, &an) == DOM_NO_ERR &&
				an != NULL) {
			const char *nm = dom_string_data(an);
			size_t nl = dom_string_byte_length(an);

			if ((nl == 4 && strncasecmp(nm, "href", 4) == 0) ||
					(nl > 5 && nm[nl - 5] == ':' &&
					 strncasecmp(nm + nl - 4, "href",
						 4) == 0))
				dom_node_get_node_value(a, &value);
			dom_string_unref(an);
		}
		dom_node_unref(a);
	}
	dom_namednodemap_unref(attrs);

	if (value == NULL)
		return;
	if (dom_string_byte_length(value) > 1 &&
			dom_string_data(value)[0] == (uint8_t) '#') {
		char *t = strndup(dom_string_data(value) + 1,
				dom_string_byte_length(value) - 1);

		if (t != NULL) {
			svgtiny_find_gradient(t, grad, state);
			free(t);
		}
	}
	dom_string_unref(value);
}


/**
 * Parse `spreadMethod` off a gradient element. Unrecognised values fall back
 * to `pad`, the initial value.
 */
static void svgtiny_parse_spread(dom_element *el,
		struct svgtiny_parse_state_gradient *grad,
		struct svgtiny_parse_state *state)
{
	dom_string *attr;
	dom_exception exc;

	exc = dom_element_get_attribute(el, state->interned_spreadMethod,
			&attr);
	if (exc != DOM_NO_ERR || attr == NULL)
		return;
	if (dom_string_byte_length(attr) == 7 &&
			strncmp(dom_string_data(attr), "reflect", 7) == 0)
		grad->gradient_spread = SVGTINY_SPREAD_REFLECT;
	else if (dom_string_byte_length(attr) == 6 &&
			strncmp(dom_string_data(attr), "repeat", 6) == 0)
		grad->gradient_spread = SVGTINY_SPREAD_REPEAT;
	else
		grad->gradient_spread = SVGTINY_SPREAD_PAD;
	dom_string_unref(attr);
}


/**
 * Parse a <linearGradient> element node.
 *
 * http://www.w3.org/TR/SVG11/pservers#LinearGradients
 */

svgtiny_code svgtiny_parse_linear_gradient(dom_element *linear,
		struct svgtiny_parse_state_gradient *grad,
		struct svgtiny_parse_state *state)
{
	dom_string *attr;
	dom_exception exc;

	grad->gradient_radial = false;

	svgtiny_gradient_inherit(linear, grad, state);

	exc = dom_element_get_attribute(linear, state->interned_x1, &attr);
	if (exc == DOM_NO_ERR && attr != NULL) {
		dom_string_unref(grad->gradient_x1);
		grad->gradient_x1 = attr;
		attr = NULL;
	}

	exc = dom_element_get_attribute(linear, state->interned_y1, &attr);
	if (exc == DOM_NO_ERR && attr != NULL) {
		dom_string_unref(grad->gradient_y1);
		grad->gradient_y1 = attr;
		attr = NULL;
	}

	exc = dom_element_get_attribute(linear, state->interned_x2, &attr);
	if (exc == DOM_NO_ERR && attr != NULL) {
		dom_string_unref(grad->gradient_x2);
		grad->gradient_x2 = attr;
		attr = NULL;
	}

	exc = dom_element_get_attribute(linear, state->interned_y2, &attr);
	if (exc == DOM_NO_ERR && attr != NULL) {
		dom_string_unref(grad->gradient_y2);
		grad->gradient_y2 = attr;
		attr = NULL;
	}
	
	exc = dom_element_get_attribute(linear, state->interned_gradientUnits,
					&attr);
	if (exc == DOM_NO_ERR && attr != NULL) {
		grad->gradient_user_space_on_use = 
			dom_string_isequal(attr,
					   state->interned_userSpaceOnUse);
		dom_string_unref(attr);
	}
	
	exc = dom_element_get_attribute(linear,
					state->interned_gradientTransform,
					&attr);
	if (exc == DOM_NO_ERR && attr != NULL) {
		float a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
		char *s = strndup(dom_string_data(attr),
				  dom_string_byte_length(attr));
		if (s == NULL) {
			dom_string_unref(attr);
			return svgtiny_OUT_OF_MEMORY;
		}
		svgtiny_parse_transform(s, &a, &b, &c, &d, &e, &f);
		free(s);
		#ifdef GRADIENT_DEBUG
		fprintf(stderr, "transform %g %g %g %g %g %g\n",
			a, b, c, d, e, f);
		#endif
		grad->gradient_transform.a = a;
		grad->gradient_transform.b = b;
		grad->gradient_transform.c = c;
		grad->gradient_transform.d = d;
		grad->gradient_transform.e = e;
		grad->gradient_transform.f = f;
		dom_string_unref(attr);
        }
	
	svgtiny_parse_spread(linear, grad, state);

	svgtiny_parse_gradient_stops(linear, grad, state);

	return svgtiny_OK;
}


/**
 * Parse the <stop> children shared by linear and radial gradients.
 */

void svgtiny_parse_gradient_stops(dom_element *gradient,
		struct svgtiny_parse_state_gradient *grad,
		struct svgtiny_parse_state *state)
{
	unsigned int i = 0;
	dom_string *attr;
	dom_exception exc;
	dom_nodelist *stops;

	exc = dom_element_get_elements_by_tag_name(gradient,
						   state->interned_stop,
						   &stops);
	if (exc == DOM_NO_ERR && stops != NULL) {
		uint32_t listlen, stopnr;
		exc = dom_nodelist_get_length(stops, &listlen);
		if (exc != DOM_NO_ERR) {
			dom_nodelist_unref(stops);
			goto no_more_stops;
		}

		for (stopnr = 0; stopnr < listlen; ++stopnr) {
			dom_element *stop;
			float offset = -1;
			float opacity = 1.0;
			/* `stop-color` defaults to black (SVG 1.1 13.2.4).
			 * Starting from TRANSPARENT and requiring a colour
			 * dropped every stop that only carries an opacity, and
			 * a two-stop gradient reduced to one stop is painted
			 * as a flat opaque colour: shields.io badges overlay
			 * their label with
			 * `<stop offset="1" stop-opacity=".1"/>`, so the whole
			 * badge came out solid #bbb with its colours buried
			 * underneath. */
			svgtiny_colour color = svgtiny_RGB(0, 0, 0);
			exc = dom_nodelist_item(stops, stopnr,
						(dom_node **) (void *) &stop);
			if (exc != DOM_NO_ERR)
				continue;
			exc = dom_element_get_attribute(stop,
							state->interned_offset,
							&attr);
			if (exc == DOM_NO_ERR && attr != NULL) {
				char *s = strndup(dom_string_data(attr),
						  dom_string_byte_length(attr));
				offset = svgtiny_parse_gradient_offset(s);
				free(s);
				dom_string_unref(attr);
			}
			exc = dom_element_get_attribute(stop,
							state->interned_stop_color,
							&attr);
			if (exc == DOM_NO_ERR && attr != NULL) {
				svgtiny_parse_color(attr, &color, NULL, state);
				dom_string_unref(attr);
			}
			/* stop-opacity presentation attribute */
			{
				dom_string *op_name;
				if (dom_string_create_interned(
					(const uint8_t *) "stop-opacity", 12,
					&op_name) == DOM_NO_ERR) {
					exc = dom_element_get_attribute(stop,
							op_name, &attr);
					if (exc == DOM_NO_ERR && attr != NULL) {
						char *s = strndup(
							dom_string_data(attr),
							dom_string_byte_length(attr));
						opacity = atof(s);
						free(s);
						dom_string_unref(attr);
					}
					dom_string_unref(op_name);
				}
			}
			exc = dom_element_get_attribute(stop,
							state->interned_style,
							&attr);
			if (exc == DOM_NO_ERR && attr != NULL) {
				char *content = strndup(dom_string_data(attr),
							dom_string_byte_length(attr));
				const char *s;
				dom_string *value;
				if ((s = strstr(content, "stop-color:"))) {
					s += 11;
					while (*s == ' ')
						s++;
					exc = dom_string_create_interned(
						(const uint8_t *) s,
						strcspn(s, "; "),
						&value);
					if (exc == DOM_NO_ERR &&
					    value != NULL) {
						svgtiny_parse_color(value,
								    &color,
								    NULL,
								    state);
						dom_string_unref(value);
					}
				}
				/* stop-opacity inside the style attribute (the
				 * common Illustrator form). */
				if ((s = strstr(content, "stop-opacity:"))) {
					s += 13;
					while (*s == ' ')
						s++;
					opacity = atof(s);
				}
				free(content);
				dom_string_unref(attr);
			}
			if (opacity < 0)
				opacity = 0;
			if (opacity > 1)
				opacity = 1;
			/* `stop-color:none` is not a colour the interpolation
			 * can carry -- the sentinel would be read back as an
			 * RGB triple. Take it as a fully transparent stop. */
			if (color == svgtiny_TRANSPARENT) {
				color = svgtiny_RGB(0, 0, 0);
				opacity = 0;
			}
			if (offset != -1) {
				#ifdef GRADIENT_DEBUG
				fprintf(stderr, "stop %g %x op %g\n", offset,
						color, opacity);
				#endif
				grad->gradient_stop[i].offset = offset;
				grad->gradient_stop[i].color = color;
				grad->gradient_stop[i].opacity = opacity;
				i++;
			}
			dom_node_unref(stop);
			if (i == svgtiny_MAX_STOPS)
				break;
		}

		dom_nodelist_unref(stops);
	}
no_more_stops:
	if (i > 0)
		grad->linear_gradient_stop_count = i;
}


/**
 * Parse a <radialGradient> element node.
 *
 * svgtiny approximates the radial fill by reusing gradient_x1/y1 as the centre
 * (cx, cy) and gradient_r as the radius; the mesh builder then measures each
 * vertex's distance from the centre instead of its projection on a vector.
 * http://www.w3.org/TR/SVG11/pservers#RadialGradients
 */

svgtiny_code svgtiny_parse_radial_gradient(dom_element *radial,
		struct svgtiny_parse_state_gradient *grad,
		struct svgtiny_parse_state *state)
{
	dom_string *attr;
	dom_exception exc;

	/* radial defaults: cx = cy = r = 50% */
	dom_string_unref(grad->gradient_x1);
	dom_string_unref(grad->gradient_y1);
	grad->gradient_x1 = dom_string_ref(state->interned_fifty_percent);
	grad->gradient_y1 = dom_string_ref(state->interned_fifty_percent);

	/* inherit stops / geometry from a referenced gradient (xlink:href).
	 * find_gradient clears gradient_radial, so set our flag after it. */
	svgtiny_gradient_inherit(radial, grad, state);

	exc = dom_element_get_attribute(radial, state->interned_cx, &attr);
	if (exc == DOM_NO_ERR && attr != NULL) {
		dom_string_unref(grad->gradient_x1);
		grad->gradient_x1 = attr;
		attr = NULL;
	}

	exc = dom_element_get_attribute(radial, state->interned_cy, &attr);
	if (exc == DOM_NO_ERR && attr != NULL) {
		dom_string_unref(grad->gradient_y1);
		grad->gradient_y1 = attr;
		attr = NULL;
	}

	exc = dom_element_get_attribute(radial, state->interned_r, &attr);
	if (exc == DOM_NO_ERR && attr != NULL) {
		dom_string_unref(grad->gradient_r);
		grad->gradient_r = attr;
		attr = NULL;
	}

	exc = dom_element_get_attribute(radial, state->interned_fx, &attr);
	if (exc == DOM_NO_ERR && attr != NULL) {
		if (grad->gradient_fx != NULL)
			dom_string_unref(grad->gradient_fx);
		grad->gradient_fx = attr;
		attr = NULL;
	}

	exc = dom_element_get_attribute(radial, state->interned_fy, &attr);
	if (exc == DOM_NO_ERR && attr != NULL) {
		if (grad->gradient_fy != NULL)
			dom_string_unref(grad->gradient_fy);
		grad->gradient_fy = attr;
		attr = NULL;
	}

	exc = dom_element_get_attribute(radial, state->interned_gradientUnits,
					&attr);
	if (exc == DOM_NO_ERR && attr != NULL) {
		grad->gradient_user_space_on_use =
			dom_string_isequal(attr,
					   state->interned_userSpaceOnUse);
		dom_string_unref(attr);
	}

	exc = dom_element_get_attribute(radial,
					state->interned_gradientTransform,
					&attr);
	if (exc == DOM_NO_ERR && attr != NULL) {
		float a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
		char *s = strndup(dom_string_data(attr),
				  dom_string_byte_length(attr));
		if (s == NULL) {
			dom_string_unref(attr);
			return svgtiny_OUT_OF_MEMORY;
		}
		svgtiny_parse_transform(s, &a, &b, &c, &d, &e, &f);
		free(s);
		grad->gradient_transform.a = a;
		grad->gradient_transform.b = b;
		grad->gradient_transform.c = c;
		grad->gradient_transform.d = d;
		grad->gradient_transform.e = e;
		grad->gradient_transform.f = f;
		dom_string_unref(attr);
	}

	grad->gradient_radial = true;

	svgtiny_parse_spread(radial, grad, state);

	svgtiny_parse_gradient_stops(radial, grad, state);

	return svgtiny_OK;
}


float svgtiny_parse_gradient_offset(const char *s)
{
	int num_length = strspn(s, "0123456789+-.");
	const char *unit = s + num_length;
	float n = atof((const char *) s);

	if (unit[0] == 0)
		;
	else if (unit[0] == '%')
		n /= 100.0;
	else
		return -1;

	if (n < 0)
		n = 0;
	if (1 < n)
		n = 1;
	return n;
}


/**
 * Sample a gradient's stop list at position r (0..1), for the cases where a
 * single flat colour has to stand in for the whole ramp.
 */

static void svgtiny_gradient_colour_at(
		const struct svgtiny_parse_state_gradient *grad,
		float r, svgtiny_colour *colour, float *opacity)
{
	unsigned int count = grad->linear_gradient_stop_count;
	unsigned int i;
	float span, t;

	if (!(r > 0))	/* also catches NaN */
		r = 0;
	else if (1 < r)
		r = 1;

	for (i = 0; i != count && grad->gradient_stop[i].offset < r; i++)
		;

	if (i == 0 || i == count) {
		if (i == count)
			i = count - 1;
		*colour = grad->gradient_stop[i].color;
		*opacity = grad->gradient_stop[i].opacity;
		return;
	}

	span = grad->gradient_stop[i].offset - grad->gradient_stop[i - 1].offset;
	t = span > 0 ? (r - grad->gradient_stop[i - 1].offset) / span : 0;

	*colour = svgtiny_RGB(
		(int) ((1 - t) * svgtiny_RED(grad->gradient_stop[i - 1].color) +
				t * svgtiny_RED(grad->gradient_stop[i].color)),
		(int) ((1 - t) * svgtiny_GREEN(grad->gradient_stop[i - 1].color) +
				t * svgtiny_GREEN(grad->gradient_stop[i].color)),
		(int) ((1 - t) * svgtiny_BLUE(grad->gradient_stop[i - 1].color) +
				t * svgtiny_BLUE(grad->gradient_stop[i].color)));
	*opacity = (1 - t) * grad->gradient_stop[i - 1].opacity +
			t * grad->gradient_stop[i].opacity;
}

/**
 * The single colour that best stands in for a whole gradient: the ramp
 * sampled at its midpoint.
 *
 * Every shape gets one, whether or not a paint server was registered for it.
 * It is what a renderer without gradient support paints, what a degenerate
 * gradient (one stop, a zero-length vector, a zero radius) collapses to, and
 * the reason the `svgtiny_LINEAR_GRADIENT` sentinel never reaches a caller as
 * if it were a colour.
 */
void svgtiny_gradient_flat(const struct svgtiny_parse_state_gradient *grad,
		svgtiny_colour *colour, unsigned char *alpha)
{
	float op = 1;

	if (grad->linear_gradient_stop_count == 0) {
		*colour = svgtiny_RGB(0, 0, 0);
		*alpha = 255;
		return;
	}
	svgtiny_gradient_colour_at(grad, 0.5, colour, &op);
	if (op < 0) op = 0;
	if (op > 1) op = 1;
	*alpha = (unsigned char) (op * 255.0f + 0.5f);
}


/**
 * The colour of a gradient's LAST stop.
 *
 * SVG names this specifically as what a degenerate gradient -- a zero-length
 * vector, a zero radius -- paints, rather than anything sampled from the ramp.
 */
static void svgtiny_gradient_last(
		const struct svgtiny_parse_state_gradient *grad,
		svgtiny_colour *colour, unsigned char *alpha)
{
	unsigned int last = grad->linear_gradient_stop_count;
	float op;

	if (last == 0)
		return;
	last--;
	op = grad->gradient_stop[last].opacity;
	if (op < 0) op = 0;
	if (op > 1) op = 1;
	*colour = grad->gradient_stop[last].color;
	*alpha = (unsigned char) (op * 255.0f + 0.5f);
}


/**
 * Register a gradient in the diagram's pool and hand back its index.
 *
 * SVG states a gradient's geometry either in the user space in force where it
 * is referenced (`gradientUnits="userSpaceOnUse"`) or as fractions of the
 * referencing shape's bounding box (the default). Both become one matrix from
 * gradient space to the diagram space the shape's path ends up in:
 *
 *     transform = ctm . bbox . gradientTransform
 *
 * with `bbox` dropping out in the userSpaceOnUse case. Carrying the matrix
 * rather than resolving the coordinates keeps `objectBoundingBox` honest for
 * a non-square box, where the spec's unit circle really is meant to come out
 * as an ellipse.
 */
int svgtiny_gradient_register(struct svgtiny_parse_state_gradient *grad,
		const float *p, unsigned int n,
		struct svgtiny_parse_state *state,
		svgtiny_colour *flat, unsigned char *flat_alpha, bool *render)
{
	struct svgtiny_diagram *diagram = state->diagram;
	struct svgtiny_gradient *g, *pool;
	float m[6], bbox[6], gt[6];
	unsigned int count = grad->linear_gradient_stop_count;
	unsigned int i;
	float unit_w, unit_h;

	*render = true;
	svgtiny_gradient_flat(grad, flat, flat_alpha);

	/* A gradient with no stops is not a paint; the caller falls back to a
	 * flat colour. One stop IS a flat colour, and saying so here saves the
	 * renderer a paint server for a single hue. */
	if (count < 2)
		return -1;
	if (count > SVGTINY_MAX_STOPS)
		count = SVGTINY_MAX_STOPS;

	if (grad->gradient_user_space_on_use) {
		/* Coordinates are user units, so the bbox step is identity and
		 * percentages resolve against the viewport. */
		unit_w = state->viewport_width;
		unit_h = state->viewport_height;
		bbox[0] = 1; bbox[1] = 0; bbox[2] = 0;
		bbox[3] = 1; bbox[4] = 0; bbox[5] = 0;
	} else {
		float bx0, by0, bx1, by1;

		svgtiny_path_bbox(p, n, &bx0, &by0, &bx1, &by1);
		/* Fractions of the box, so "50%" is 0.5 and the box mapping is
		 * the whole of the unit-square-to-bbox transform. A zero-area
		 * box (a straight line) has no interior to paint across. */
		unit_w = unit_h = 1;
		bbox[0] = bx1 - bx0;
		bbox[1] = 0;
		bbox[2] = 0;
		bbox[3] = by1 - by0;
		bbox[4] = bx0;
		bbox[5] = by0;
		/* SVG 1.1 13.2.2: with objectBoundingBox units and a bounding
		 * box of zero width or height, the element is NOT RENDERED --
		 * which is what a horizontal line with a gradient stroke is,
		 * and what every desktop browser does with one. */
		if (bbox[0] == 0 || bbox[3] == 0) {
			*render = false;
			return -1;
		}
	}

	gt[0] = grad->gradient_transform.a;
	gt[1] = grad->gradient_transform.b;
	gt[2] = grad->gradient_transform.c;
	gt[3] = grad->gradient_transform.d;
	gt[4] = grad->gradient_transform.e;
	gt[5] = grad->gradient_transform.f;

	/* m = ctm . bbox . gradientTransform, right to left. */
	{
		float ctm[6], t[6];

		ctm[0] = state->ctm.a; ctm[1] = state->ctm.b;
		ctm[2] = state->ctm.c; ctm[3] = state->ctm.d;
		ctm[4] = state->ctm.e; ctm[5] = state->ctm.f;
		svgtiny_matrix_mul(t, bbox, gt);
		svgtiny_matrix_mul(m, ctm, t);
	}

	pool = realloc(diagram->gradient,
			(diagram->gradient_count + 1) * sizeof(pool[0]));
	if (pool == NULL)
		return -1;
	diagram->gradient = pool;
	g = pool + diagram->gradient_count;

	g->type = grad->gradient_radial ? SVGTINY_GRADIENT_RADIAL :
			SVGTINY_GRADIENT_LINEAR;
	g->spread = grad->gradient_spread;
	g->stop_count = (unsigned char) count;
	for (i = 0; i < count; i++) {
		float op = grad->gradient_stop[i].opacity;

		g->stop[i].offset = grad->gradient_stop[i].offset;
		g->stop[i].color = grad->gradient_stop[i].color;
		if (op < 0) op = 0;
		if (op > 1) op = 1;
		g->stop[i].alpha = (unsigned char) (op * 255.0f + 0.5f);
	}
	for (i = 0; i < 6; i++)
		g->transform[i] = m[i];

	if (g->type == SVGTINY_GRADIENT_RADIAL) {
		g->x0 = svgtiny_parse_length(grad->gradient_x1, unit_w, *state);
		g->y0 = svgtiny_parse_length(grad->gradient_y1, unit_h, *state);
		/* The focal point defaults to the centre, which is the case
		 * that makes a radial gradient concentric. */
		g->x1 = grad->gradient_fx != NULL ?
			svgtiny_parse_length(grad->gradient_fx, unit_w, *state) :
			g->x0;
		g->y1 = grad->gradient_fy != NULL ?
			svgtiny_parse_length(grad->gradient_fy, unit_h, *state) :
			g->y0;
		/* A percentage radius is against the diagonal, per SVG 1.1
		 * 7.10; in bbox units that reduces to the plain fraction. */
		g->r = svgtiny_parse_length(grad->gradient_r,
				grad->gradient_user_space_on_use ?
				(unit_w + unit_h) / 2 : 1, *state);
		/* SVG 1.1 13.2.3: r=0 is painted as a single colour, that of
		 * the LAST stop -- not the midpoint of a ramp that has no
		 * extent to run along. */
		if (!(g->r > 0)) {
			svgtiny_gradient_last(grad, flat, flat_alpha);
			return -1;
		}
	} else {
		g->x0 = svgtiny_parse_length(grad->gradient_x1, unit_w, *state);
		g->y0 = svgtiny_parse_length(grad->gradient_y1, unit_h, *state);
		g->x1 = svgtiny_parse_length(grad->gradient_x2, unit_w, *state);
		g->y1 = svgtiny_parse_length(grad->gradient_y2, unit_h, *state);
		/* SVG 1.1 13.2.2: a zero-length vector is painted with the
		 * colour of the last stop. */
		if (g->x0 == g->x1 && g->y0 == g->y1) {
			svgtiny_gradient_last(grad, flat, flat_alpha);
			return -1;
		}
	}

	return (int) diagram->gradient_count++;
}



/**
 * Get the bounding box of path.
 */

void svgtiny_path_bbox(const float *p, unsigned int n,
		float *x0, float *y0, float *x1, float *y1)
{
	unsigned int j;

	*x0 = *x1 = p[1];
	*y0 = *y1 = p[2];

	for (j = 0; j != n; ) {
		unsigned int points = 0;
		unsigned int k;
		switch ((int) p[j]) {
		case svgtiny_PATH_MOVE:
		case svgtiny_PATH_LINE:
			points = 1;
			break;
		case svgtiny_PATH_CLOSE:
			points = 0;
			break;
		case svgtiny_PATH_BEZIER:
			points = 3;
			break;
		default:
			assert(0);
		}
		j++;
		for (k = 0; k != points; k++) {
			float x = p[j], y = p[j + 1];
			if (x < *x0)
				*x0 = x;
			else if (*x1 < x)
				*x1 = x;
			if (y < *y0)
				*y0 = y;
			else if (*y1 < y)
				*y1 = y;
			j += 2;
		}
	}
}


/**
 * Compose two matrices: r = a . b, i.e. b applied first.
 */
void svgtiny_matrix_mul(float *r, const float *a, const float *b)
{
	float t[6];

	t[0] = a[0] * b[0] + a[2] * b[1];
	t[1] = a[1] * b[0] + a[3] * b[1];
	t[2] = a[0] * b[2] + a[2] * b[3];
	t[3] = a[1] * b[2] + a[3] * b[3];
	t[4] = a[0] * b[4] + a[2] * b[5] + a[4];
	t[5] = a[1] * b[4] + a[3] * b[5] + a[5];

	r[0] = t[0]; r[1] = t[1]; r[2] = t[2];
	r[3] = t[3]; r[4] = t[4]; r[5] = t[5];
}

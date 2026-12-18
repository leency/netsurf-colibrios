/*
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
 * The value half of an SVG `fill`/`stroke` presentation attribute.
 *
 * SVG 1.1 6.4 gives such an attribute the weight of an author rule of
 * specificity 0, so hints.c hands it to the cascade rather than reading it
 * back off the DOM afterwards -- and svg_inline.c asks the same parser
 * whether the cascade could have seen a given value at all. Kept out of
 * hints.c so it can be exercised on the host without a DOM
 * (hosttools/build-svgpaintparse.sh).
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "utils/errors.h"
#include "utils/utils.h"

#include "css/hints.h"

/**
 * Determine if a given character is whitespace
 *
 * \param c  Character to consider
 * \return true if character is whitespace, false otherwise
 */
static bool isWhitespace(char c)
{
	return c == ' ' || c == '\t' || c == '\f' ||
			c == '\r' || c == '\n';
}

/**
 * Parse an rgb()/rgba() colour.
 *
 * Comma- or space-separated, absolute or percentage channels, with or without
 * an alpha as a fourth value or after a `/`. lottie-web writes every shape's
 * paint as `fill="rgb(0,0,0)"`, and vimeo.com's navigation icons are lottie
 * animations, so without this the hint below never fires for them.
 *
 * \param data    Start of the value (at the `r`)
 * \param len     Its length in bytes, including the closing `)`
 * \param result  Receives the colour
 * \return true on success, false on invalid input
 */
static bool parse_rgb_fn(const char *data, size_t len, css_color *result)
{
	const char *p = data + (data[3] == '(' ? 4 : 5);
	const char *end = data + len - 1;	/* the ')' */
	double v[4] = { 0.0, 0.0, 0.0, 1.0 };
	bool pct[4] = { false, false, false, false };
	unsigned int n = 0, i;
	uint8_t ch[3];
	unsigned int alpha;

	while (p < end && n < 4) {
		char *ep;
		double f;

		while (p < end && (isWhitespace(*p) || *p == ',' || *p == '/'))
			p++;
		if (p >= end)
			break;

		f = strtod(p, &ep);
		if (ep == p)
			return false;
		p = ep;
		if (p < end && *p == '%') {
			pct[n] = true;
			p++;
		}
		v[n++] = f;
	}

	if (n < 3)
		return false;

	for (i = 0; i < 3; i++) {
		double x = pct[i] ? v[i] * 255.0 / 100.0 : v[i];

		if (x < 0.0)
			x = 0.0;
		else if (x > 255.0)
			x = 255.0;
		ch[i] = (uint8_t) (x + 0.5);
	}

	/* An alpha given as a bare number is 0..1, as a percentage 0..100. */
	{
		double a = pct[3] ? v[3] / 100.0 : v[3];

		if (a < 0.0)
			a = 0.0;
		else if (a > 1.0)
			a = 1.0;
		alpha = (unsigned int) (a * 255.0 + 0.5);
	}

	*result = (alpha << 24) | (ch[0] << 16) | (ch[1] << 8) | ch[2];

	return true;
}

/* exported interface documented in content/handlers/css/hints.h */
bool nscss_parse_svg_paint(const char *data, uint8_t *type, css_color *result)
{
	char buf[64];
	size_t len;

	if (data == NULL)
		return false;

	while (isWhitespace(*data))
		data++;
	len = strlen(data);
	while (len > 0 && isWhitespace(data[len - 1]))
		len--;

	if (len == 0 || len >= sizeof(buf))
		return false;

	memcpy(buf, data, len);
	buf[len] = '\0';

	if (len == SLEN("none") && strcasecmp(buf, "none") == 0) {
		*type = CSS_FILL_NONE;
		*result = 0;
		return true;
	}

	if (len == SLEN("currentColor") &&
			strcasecmp(buf, "currentColor") == 0) {
		*type = CSS_FILL_CURRENT_COLOR;
		*result = 0;
		return true;
	}

	/* nscss_parse_colour() rejects `transparent` because HTML's colour
	 * attributes have no alpha; a paint does, and a zero one is the whole
	 * point of writing it. */
	if (len == SLEN("transparent") &&
			strcasecmp(buf, "transparent") == 0) {
		*type = CSS_FILL_COLOR;
		*result = 0;
		return true;
	}

	if (len >= SLEN("rgb(0 0 0)") && strncasecmp(buf, "rgb", 3) == 0 &&
			(buf[3] == '(' || ((buf[3] == 'a' || buf[3] == 'A') &&
					buf[4] == '(')) &&
			buf[len - 1] == ')') {
		if (parse_rgb_fn(buf, len, result) == false)
			return false;
		*type = CSS_FILL_COLOR;
		return true;
	}

	/* Everything left that the cascade could carry: a hex triple or a
	 * named colour. `url(#grad)`, `var(--x)`, `context-fill` and the rest
	 * have no computed-value spelling here, so they stay attributes and
	 * svg_inline.c leaves them alone. */
	if (nscss_parse_colour(buf, result)) {
		*type = CSS_FILL_COLOR;
		return true;
	}

	return false;
}

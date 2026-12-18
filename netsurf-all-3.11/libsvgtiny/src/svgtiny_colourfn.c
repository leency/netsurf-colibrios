/*
 * Functional CSS colour values in SVG paint attributes.
 *
 * SVG 1.1 says a `fill` is a <paint>, but real documents put CSS Color 4
 * functions there. redhat.com's header logo paints its hat with
 * `var(--rh-color-brand-red, #ee0000)` and its wordmark with
 * `light-dark(#151515, #ffffff)`; unrecognised, both fell through to the
 * named-colour lookup and the shapes kept whatever they inherited, which
 * rendered the whole logo one flat blue.
 *
 * We have no custom properties and no colour scheme here, so the answer is
 * the author's own fallback: var() yields its second argument, light-dark()
 * its first (light) one. Lives in its own file so it can be exercised
 * without dragging in a DOM.
 */

#include <stddef.h>
#include <string.h>

#include "svgtiny_colourfn.h"

const char *svgtiny_unwrap_colour_fn(const char *s, char *buf, size_t buflen)
{
	int unwraps;

	if (s == NULL || buf == NULL || buflen == 0)
		return s;

	/* Loop: a var() fallback is routinely another var(). */
	for (unwraps = 0; unwraps < 8; unwraps++) {
		const char *open, *comma, *p;
		size_t len = strlen(s);
		int depth;

		if (len < 6 || s[len - 1] != ')')
			break;

		if (strncmp(s, "var(", 4) == 0)
			open = s + 4;
		else if (strncmp(s, "light-dark(", 11) == 0)
			open = s + 11;
		else
			break;

		/* First comma at the top level of the argument list. */
		comma = NULL;
		for (p = open, depth = 0; *p != '\0'; p++) {
			if (*p == '(') {
				depth++;
			} else if (*p == ')') {
				if (depth == 0)
					break;
				depth--;
			} else if (*p == ',' && depth == 0) {
				comma = p;
				break;
			}
		}
		if (comma == NULL)
			break;	/* nothing to fall back to; leave as-is */

		if (s[0] == 'v') {		/* var(): after the comma */
			p = comma + 1;
			len = (size_t) ((s + len - 1) - p);
		} else {			/* light-dark(): before it */
			p = open;
			len = (size_t) (comma - p);
		}
		while (len > 0 && (*p == ' ' || *p == '\t' ||
				*p == '\n' || *p == '\r')) {
			p++;
			len--;
		}
		while (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\t' ||
				p[len - 1] == '\n' || p[len - 1] == '\r'))
			len--;
		if (len == 0 || len >= buflen)
			break;

		memmove(buf, p, len);	/* p may already alias buf */
		buf[len] = '\0';
		s = buf;
	}

	return s;
}

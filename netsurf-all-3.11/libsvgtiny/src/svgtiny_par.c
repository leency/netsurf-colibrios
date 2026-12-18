/*
 * The `preserveAspectRatio` attribute of the root <svg>.
 *
 * svgtiny used to ignore it and image/svg.c assumed the default
 * "xMidYMid meet", which is wrong in both directions: `none` stretches, and
 * `slice` scales to COVER the box and crops. redhat.com's header logo is a
 * 613x145 viewBox drawn into a 32x24 box with `xMinYMid slice`, so the
 * browser shows the left slice of it -- just the hat, filling the box. Fitted
 * with `meet` instead, the whole wordmark was squeezed into 32x24 and came
 * out an illegible smudge.
 *
 * Parsing only; the fitting itself belongs to whoever draws the diagram.
 * Separate file so it can be exercised without a DOM.
 */

#include <stddef.h>
#include <string.h>

#include "svgtiny_par.h"

static const char *skip_ws(const char *s)
{
	while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r' ||
			*s == '\f')
		s++;
	return s;
}

/* Length of the token starting at s. */
static size_t token_len(const char *s)
{
	const char *e = s;
	while (*e != '\0' && *e != ' ' && *e != '\t' && *e != '\n' &&
			*e != '\r' && *e != '\f')
		e++;
	return (size_t) (e - s);
}

void svgtiny_parse_par(const char *s, enum svgtiny_par_fit *fit,
		enum svgtiny_par_align *ax, enum svgtiny_par_align *ay)
{
	static const struct {
		const char *name;
		enum svgtiny_par_align x, y;
	} aligns[] = {
		{ "xMinYMin", svgtiny_PAR_MIN, svgtiny_PAR_MIN },
		{ "xMidYMin", svgtiny_PAR_MID, svgtiny_PAR_MIN },
		{ "xMaxYMin", svgtiny_PAR_MAX, svgtiny_PAR_MIN },
		{ "xMinYMid", svgtiny_PAR_MIN, svgtiny_PAR_MID },
		{ "xMidYMid", svgtiny_PAR_MID, svgtiny_PAR_MID },
		{ "xMaxYMid", svgtiny_PAR_MAX, svgtiny_PAR_MID },
		{ "xMinYMax", svgtiny_PAR_MIN, svgtiny_PAR_MAX },
		{ "xMidYMax", svgtiny_PAR_MID, svgtiny_PAR_MAX },
		{ "xMaxYMax", svgtiny_PAR_MAX, svgtiny_PAR_MAX }
	};
	size_t n, i;

	/* The initial value, kept whenever the attribute is absent or does
	 * not parse -- an unreadable value must not change the rendering. */
	*fit = svgtiny_PAR_MEET;
	*ax = svgtiny_PAR_MID;
	*ay = svgtiny_PAR_MID;

	if (s == NULL)
		return;

	s = skip_ws(s);

	/* SVG 1.1 allowed a leading "defer" on <image>; skip it. */
	if (token_len(s) == 5 && strncmp(s, "defer", 5) == 0)
		s = skip_ws(s + 5);

	n = token_len(s);
	if (n == 4 && strncmp(s, "none", 4) == 0) {
		/* `none` stretches, so alignment is meaningless and the
		 * meetOrSlice that may follow is ignored. */
		*fit = svgtiny_PAR_NONE;
		return;
	}

	for (i = 0; i < sizeof(aligns) / sizeof(aligns[0]); i++) {
		if (n == strlen(aligns[i].name) &&
				strncmp(s, aligns[i].name, n) == 0) {
			*ax = aligns[i].x;
			*ay = aligns[i].y;
			break;
		}
	}
	if (i == sizeof(aligns) / sizeof(aligns[0]))
		return;		/* unknown align: whole value is in error */

	s = skip_ws(s + n);
	n = token_len(s);
	if (n == 5 && strncmp(s, "slice", 5) == 0)
		*fit = svgtiny_PAR_SLICE;
}

float svgtiny_par_offset(enum svgtiny_par_align align, float slack)
{
	switch (align) {
	case svgtiny_PAR_MIN:	return 0;
	case svgtiny_PAR_MAX:	return slack;
	case svgtiny_PAR_MID:	break;
	}
	return slack / 2;
}

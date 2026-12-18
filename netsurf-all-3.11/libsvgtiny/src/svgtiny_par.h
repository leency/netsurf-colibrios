/*
 * The `preserveAspectRatio` attribute. See svgtiny_par.c.
 */

#ifndef SVGTINY_PAR_H
#define SVGTINY_PAR_H

#include "svgtiny.h"

/**
 * Parse a `preserveAspectRatio` value.
 *
 * On an absent or malformed value the outputs are left at the initial
 * "xMidYMid meet".
 *
 * \param s    attribute value, or NULL
 * \param fit  receives meet/slice/none
 * \param ax   receives the horizontal alignment
 * \param ay   receives the vertical alignment
 */
void svgtiny_parse_par(const char *s, enum svgtiny_par_fit *fit,
		enum svgtiny_par_align *ax, enum svgtiny_par_align *ay);

/* svgtiny_par_offset() is declared in the public svgtiny.h: the renderer
 * needs it as much as the parser does. */

#endif

/*
 * Functional CSS colour values in SVG paint attributes.
 * See svgtiny_colourfn.c.
 */

#ifndef SVGTINY_COLOURFN_H
#define SVGTINY_COLOURFN_H

#include <stddef.h>

/**
 * Reduce a `var()`/`light-dark()` paint value to the literal colour behind it.
 *
 * \param s       NUL-terminated attribute value
 * \param buf     scratch space for the result
 * \param buflen  size of \a buf
 * \return \a s unchanged if it is not a (resolvable) functional value,
 *         otherwise \a buf holding the unwrapped colour
 */
const char *svgtiny_unwrap_colour_fn(const char *s, char *buf, size_t buflen);

#endif

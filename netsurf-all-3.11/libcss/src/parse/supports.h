/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 */

#ifndef css_parse_supports_h_
#define css_parse_supports_h_

#include <parserutils/utils/vector.h>

#include "parse/language.h"

/**
 * Parse and evaluate an @supports condition
 *
 * \param c	  Parsing context
 * \param vector  Vector of tokens to process
 * \param ctx	  Pointer to vector iteration context
 * \param result  Pointer to location to receive the condition's value
 * \return CSS_OK on success, CSS_INVALID if the condition is malformed
 *
 * A condition that is well-formed but mentions things the engine knows
 * nothing about is not malformed: it evaluates to false.  CSS_INVALID means
 * the prelude did not parse, which makes the whole rule invalid.
 */
css_error css__parse_supports_condition(css_language *c,
		const parserutils_vector *vector, int32_t *ctx, bool *result);

#endif

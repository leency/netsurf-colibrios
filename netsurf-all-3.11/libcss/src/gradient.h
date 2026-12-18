/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 */

#ifndef css_gradient_h_
#define css_gradient_h_

#include <libcss/gradient.h>

#include "parse/language.h"

/**
 * Parse a <gradient> and intern it
 *
 * \param c       Parsing context
 * \param vector  Vector of tokens to process
 * \param ctx     Iteration context, positioned at the function token; left
 *                just past the closing bracket
 * \param index   Updated with the interned gradient's one-based index
 * \return CSS_OK on success,
 *         CSS_NOMEM on memory exhaustion,
 *         CSS_INVALID if this is not a gradient the engine understands
 */
css_error css__parse_gradient(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		uint32_t *index);

/**
 * Is this token the start of a gradient function?
 *
 * Lets a caller decide which branch to take without committing to the parse,
 * vendor prefixes and `repeating-` included.
 *
 * \param token      Token to inspect
 * \param repeating  Updated when the name says repeating-
 * \return true if a gradient function starts here
 */
bool css__gradient_is_function(const css_token *token, bool *repeating);

/**
 * Release every interned gradient.
 */
void css__gradient_cleanup(void);

#endif

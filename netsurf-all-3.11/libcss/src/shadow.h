/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 */

#ifndef css_shadow_h_
#define css_shadow_h_

#include <libcss/shadow.h>

#include "parse/language.h"

/**
 * Parse a comma-separated <shadow> list and intern it
 *
 * \param c       Parsing context
 * \param vector  Vector of tokens to process
 * \param ctx     Iteration context, positioned at the first token of the
 *                list; left just past the last one consumed
 * \param index   Updated with the interned list's one-based index
 * \return CSS_OK on success,
 *         CSS_NOMEM on memory exhaustion,
 *         CSS_INVALID if this is not a shadow list the engine understands
 */
css_error css__parse_shadow_list(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		uint32_t *index);

/**
 * Release every interned shadow list.
 */
void css__shadow_cleanup(void);

#endif

/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2009 John-Mark Bell <jmb@netsurf-browser.org>
 */

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/propset.h"
#include "select/propget.h"
#include "utils/utils.h"

#include "select/properties/properties.h"
#include "select/properties/helpers.h"

/**
 * Cascade background-image
 *
 * `none`, a url() or a <gradient>. The gradient rides beside the pointer as an
 * interned index rather than in it, so both have to be written on every path:
 * a later url() must clear an earlier gradient and the other way about, or the
 * loser of the cascade goes on painting.
 */
css_error css__cascade_background_image(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint16_t value = CSS_BACKGROUND_IMAGE_INHERIT;
	lwc_string *uri = NULL;
	uint32_t gradient = 0;

	if (hasFlagValue(opv) == false) {
		switch (getValue(opv)) {
		case BACKGROUND_IMAGE_NONE:
			value = CSS_BACKGROUND_IMAGE_NONE;
			break;
		case BACKGROUND_IMAGE_URI:
			value = CSS_BACKGROUND_IMAGE_IMAGE;
			css__stylesheet_string_get(style->sheet,
					*((css_code_t *) style->bytecode), &uri);
			advance_bytecode(style, sizeof(css_code_t));
			break;
		case BACKGROUND_IMAGE_GRADIENT:
			value = CSS_BACKGROUND_IMAGE_IMAGE;
			gradient = *((css_code_t *) style->bytecode);
			advance_bytecode(style, sizeof(css_code_t));
			break;
		}
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv)) == false)
		return CSS_OK;

	{
		css_error error = set_background_image(state->computed, value,
				uri);

		if (error != CSS_OK)
			return error;
	}

	return set_background_gradient(state->computed, gradient);
}

css_error css__set_background_image_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	css_error error;

	error = set_background_image(style, hint->status, hint->data.string);

	if (hint->data.string != NULL)
		lwc_string_unref(hint->data.string);

	return error;
}

css_error css__initial_background_image(css_select_state *state)
{
	return set_background_image(state->computed,
			CSS_BACKGROUND_IMAGE_NONE, NULL);
}

css_error css__copy_background_image(
		const css_computed_style *from,
		css_computed_style *to)
{
	lwc_string *url;
	uint8_t type = get_background_image(from, &url);
	css_error error;

	if (from == to) {
		return CSS_OK;
	}

	error = set_background_image(to, type, url);
	if (error != CSS_OK)
		return error;

	/* The gradient index travels with the image: a copy that took only
	 * the pointer would leave an inherited style claiming to have an image
	 * and holding neither url nor gradient. */
	return set_background_gradient(to, get_background_gradient(from));
}

css_error css__compose_background_image(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	lwc_string *url;
	uint8_t type = get_background_image(child, &url);

	return css__copy_background_image(
			type == CSS_BACKGROUND_IMAGE_INHERIT ? parent : child,
			result);
}


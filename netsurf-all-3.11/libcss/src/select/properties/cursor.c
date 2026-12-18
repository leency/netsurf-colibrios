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

css_error css__cascade_cursor(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint16_t value = CSS_CURSOR_INHERIT;
	lwc_string **uris = NULL;
	uint32_t n_uris = 0;

	if (hasFlagValue(opv) == false) {
		uint32_t v = getValue(opv);

		while (v == CURSOR_URI) {
			lwc_string *uri;
			lwc_string **temp;

			css__stylesheet_string_get(style->sheet,
					*((css_code_t *) style->bytecode),
					&uri);
			advance_bytecode(style, sizeof(css_code_t));

			temp = realloc(uris,
					(n_uris + 1) * sizeof(lwc_string *));
			if (temp == NULL) {
				if (uris != NULL) {
					free(uris);
				}
				return CSS_NOMEM;
			}

			uris = temp;

			uris[n_uris] = uri;

			n_uris++;

			v = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(v));
		}

		switch (v) {
		case CURSOR_AUTO:
			value = CSS_CURSOR_AUTO;
			break;
		case CURSOR_CROSSHAIR:
			value = CSS_CURSOR_CROSSHAIR;
			break;
		case CURSOR_DEFAULT:
			value = CSS_CURSOR_DEFAULT;
			break;
		case CURSOR_POINTER:
			value = CSS_CURSOR_POINTER;
			break;
		case CURSOR_MOVE:
			value = CSS_CURSOR_MOVE;
			break;
		case CURSOR_E_RESIZE:
			value = CSS_CURSOR_E_RESIZE;
			break;
		case CURSOR_NE_RESIZE:
			value = CSS_CURSOR_NE_RESIZE;
			break;
		case CURSOR_NW_RESIZE:
			value = CSS_CURSOR_NW_RESIZE;
			break;
		case CURSOR_N_RESIZE:
			value = CSS_CURSOR_N_RESIZE;
			break;
		case CURSOR_SE_RESIZE:
			value = CSS_CURSOR_SE_RESIZE;
			break;
		case CURSOR_SW_RESIZE:
			value = CSS_CURSOR_SW_RESIZE;
			break;
		case CURSOR_S_RESIZE:
			value = CSS_CURSOR_S_RESIZE;
			break;
		case CURSOR_W_RESIZE:
			value = CSS_CURSOR_W_RESIZE;
			break;
		case CURSOR_TEXT:
			value = CSS_CURSOR_TEXT;
			break;
		case CURSOR_WAIT:
			value = CSS_CURSOR_WAIT;
			break;
		case CURSOR_HELP:
			value = CSS_CURSOR_HELP;
			break;
		case CURSOR_PROGRESS:
			value = CSS_CURSOR_PROGRESS;
			break;
		case CURSOR_NONE:
			value = CSS_CURSOR_NONE;
			break;
		case CURSOR_CONTEXT_MENU:
			value = CSS_CURSOR_CONTEXT_MENU;
			break;
		case CURSOR_CELL:
			value = CSS_CURSOR_CELL;
			break;
		case CURSOR_VERTICAL_TEXT:
			value = CSS_CURSOR_VERTICAL_TEXT;
			break;
		case CURSOR_ALIAS:
			value = CSS_CURSOR_ALIAS;
			break;
		case CURSOR_COPY:
			value = CSS_CURSOR_COPY;
			break;
		case CURSOR_NO_DROP:
			value = CSS_CURSOR_NO_DROP;
			break;
		case CURSOR_NOT_ALLOWED:
			value = CSS_CURSOR_NOT_ALLOWED;
			break;
		case CURSOR_EW_RESIZE:
			value = CSS_CURSOR_EW_RESIZE;
			break;
		case CURSOR_NS_RESIZE:
			value = CSS_CURSOR_NS_RESIZE;
			break;
		case CURSOR_NESW_RESIZE:
			value = CSS_CURSOR_NESW_RESIZE;
			break;
		case CURSOR_NWSE_RESIZE:
			value = CSS_CURSOR_NWSE_RESIZE;
			break;
		case CURSOR_COL_RESIZE:
			value = CSS_CURSOR_COL_RESIZE;
			break;
		case CURSOR_ROW_RESIZE:
			value = CSS_CURSOR_ROW_RESIZE;
			break;
		case CURSOR_ALL_SCROLL:
			value = CSS_CURSOR_ALL_SCROLL;
			break;
		case CURSOR_GRAB:
			value = CSS_CURSOR_GRAB;
			break;
		case CURSOR_GRABBING:
			value = CSS_CURSOR_GRABBING;
			break;
		case CURSOR_ZOOM_IN:
			value = CSS_CURSOR_ZOOM_IN;
			break;
		case CURSOR_ZOOM_OUT:
			value = CSS_CURSOR_ZOOM_OUT;
			break;
		}
	}

	/* Terminate array with blank entry, if needed */
	if (n_uris > 0) {
		lwc_string **temp;

		temp = realloc(uris,
				(n_uris + 1) * sizeof(lwc_string *));
		if (temp == NULL) {
			free(uris);
			return CSS_NOMEM;
		}

		uris = temp;

		uris[n_uris] = NULL;
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		css_error error;

		error = set_cursor(state->computed, value, uris);
		if (error != CSS_OK && n_uris > 0)
			free(uris);

		return error;
	} else {
		if (n_uris > 0)
			free(uris);
	}

	return CSS_OK;
}

css_error css__set_cursor_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	lwc_string **item;
	css_error error;

	error = set_cursor(style, hint->status, hint->data.strings);

	for (item = hint->data.strings;
			item != NULL && (*item) != NULL; item++) {
		lwc_string_unref(*item);
	}

	if (error != CSS_OK && hint->data.strings != NULL)
		free(hint->data.strings);

	return error;
}

css_error css__initial_cursor(css_select_state *state)
{
	return set_cursor(state->computed, CSS_CURSOR_AUTO, NULL);
}

css_error css__copy_cursor(
		const css_computed_style *from,
		css_computed_style *to)
{
	css_error error;
	lwc_string **copy = NULL;
	lwc_string **cursor = NULL;
	uint8_t type = get_cursor(from, &cursor);

	if (from == to) {
		return CSS_OK;
	}

	error = css__copy_lwc_string_array(false, cursor, &copy);
	if (error != CSS_OK) {
		return CSS_NOMEM;
	}

	error = set_cursor(to, type, copy);
	if (error != CSS_OK) {
		free(copy);
	}

	return error;
}

css_error css__compose_cursor(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	lwc_string **cursor = NULL;
	uint8_t type = get_cursor(child, &cursor);

	return css__copy_cursor(
			type == CSS_CURSOR_INHERIT ? parent : child,
			result);
}

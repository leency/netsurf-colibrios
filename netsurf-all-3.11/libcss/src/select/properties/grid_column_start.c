/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 */

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/propset.h"
#include "select/propget.h"
#include "utils/utils.h"

#include "select/properties/properties.h"
#include "select/properties/helpers.h"

css_error css__cascade_grid_column_start(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint16_t value = CSS_GRID_COLUMN_START_INHERIT;
	lwc_string *name = NULL;
	css_fixed line = 0;

	if (hasFlagValue(opv) == false) {
		switch (getValue(opv)) {
		case GRID_COLUMN_START_AUTO:
			value = CSS_GRID_COLUMN_START_AUTO;
			break;
		case GRID_COLUMN_START_SET:
			value = CSS_GRID_COLUMN_START_SET;
			line = *((css_fixed *) style->bytecode);
			advance_bytecode(style, sizeof(line));
			break;
		case GRID_COLUMN_START_SPAN:
			value = CSS_GRID_COLUMN_START_SPAN;
			line = *((css_fixed *) style->bytecode);
			advance_bytecode(style, sizeof(line));
			break;
		case GRID_COLUMN_START_NAME_SET:
		case GRID_COLUMN_START_SPAN_NAME: {
			/* A name AND a number: `C 2` is the second line named C,
			 * `span C` the span to the next one. The name is stored
			 * beside the value, so both operands are read here and the
			 * longhand keeps the numeric part. */
			uint32_t snumber;

			value = (getValue(opv) == GRID_COLUMN_START_SPAN_NAME) ?
				CSS_GRID_COLUMN_START_SPAN : CSS_GRID_COLUMN_START_SET;

			snumber = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(css_code_t));

			css__stylesheet_string_get(style->sheet, snumber, &name);

			line = *((css_fixed *) style->bytecode);
			advance_bytecode(style, sizeof(line));
			break;
		}
		case GRID_COLUMN_START_NAME: {
			/* A named line or area: the longhand itself stays
			 * `auto` and the name is carried alongside it, to be
			 * resolved against the container's
			 * grid-template-areas at layout time. */
			uint32_t snumber;

			value = CSS_GRID_COLUMN_START_AUTO;

			snumber = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(css_code_t));

			css__stylesheet_string_get(style->sheet, snumber,
					&name);
			break;
		}
		}
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		css_error error;

		/* Set unconditionally: a later declaration that gives a
		 * number must clear the name an earlier one left behind. */
		error = set_grid_line_name(state->computed, CSS_GRID_LINE_COLUMN_START, name);
		if (error != CSS_OK)
			return error;

		return set_grid_column_start(state->computed, value, line);
	}

	return CSS_OK;
}

css_error css__set_grid_column_start_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_grid_column_start(style, hint->status, hint->data.integer);
}

css_error css__initial_grid_column_start(css_select_state *state)
{
	return set_grid_column_start(state->computed, CSS_GRID_COLUMN_START_AUTO, 0);
}

css_error css__copy_grid_column_start(
		const css_computed_style *from,
		css_computed_style *to)
{
	int32_t line = 0;
	uint8_t type = get_grid_column_start(from, &line);
	css_error error;

	if (from == to) {
		return CSS_OK;
	}

	error = set_grid_line_name(to, CSS_GRID_LINE_COLUMN_START,
			get_grid_line_name(from, CSS_GRID_LINE_COLUMN_START));
	if (error != CSS_OK)
		return error;

	return set_grid_column_start(to, type, line);
}

css_error css__compose_grid_column_start(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	int32_t line = 0;
	uint8_t type = get_grid_column_start(child, &line);

	return css__copy_grid_column_start(
			type == CSS_GRID_COLUMN_START_INHERIT ? parent : child,
			result);
}

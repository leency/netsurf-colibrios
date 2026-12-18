/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 */

#include <stdlib.h>
#include <string.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/propset.h"
#include "select/propget.h"
#include "utils/utils.h"
#include "select/helpers.h"

#include "select/properties/properties.h"
#include "select/properties/helpers.h"

/**
 * Count the items in a function list, terminator excluded.
 */
static size_t transform_list_len(const css_computed_transform_item *items)
{
	size_t n = 0;

	while (items != NULL && items[n].type != CSS_TRANSFORM_FN_END)
		n++;

	return n;
}


/**
 * Duplicate a function list, terminator included.
 *
 * The items hold no references of their own -- only numbers and unit tags --
 * so a flat copy is the whole job.
 */
static css_computed_transform_item *transform_list_dup(
		const css_computed_transform_item *items)
{
	size_t n;
	css_computed_transform_item *copy;

	if (items == NULL)
		return NULL;

	n = transform_list_len(items) + 1;

	copy = malloc(n * sizeof(*copy));
	if (copy == NULL)
		return NULL;

	memcpy(copy, items, n * sizeof(*copy));

	return copy;
}


css_error css__cascade_transform(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint16_t value = CSS_TRANSFORM_INHERIT;
	css_computed_transform_item *items = NULL;
	uint32_t n_items = 0;

	if (hasFlagValue(opv) == false) {
		if (getValue(opv) == TRANSFORM_NONE) {
			value = CSS_TRANSFORM_NONE;
		} else {
			uint32_t type;

			value = CSS_TRANSFORM_SET;

			type = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(type));

			while (type != CSS_TRANSFORM_FN_END) {
				css_computed_transform_item *temp;
				uint32_t n_args;
				uint32_t i;

				n_args = *((uint32_t *) style->bytecode);
				advance_bytecode(style, sizeof(n_args));

				temp = realloc(items, (n_items + 1) *
						sizeof(*items));
				if (temp == NULL) {
					free(items);
					return CSS_NOMEM;
				}
				items = temp;

				memset(&items[n_items], 0, sizeof(*items));
				items[n_items].type = (uint8_t) type;
				items[n_items].n_args = (uint8_t) n_args;

				for (i = 0; i < n_args &&
						i < CSS_TRANSFORM_MAX_ARGS;
						i++) {
					css_fixed val;
					uint32_t unit;

					val = *((css_fixed *) style->bytecode);
					advance_bytecode(style, sizeof(val));
					unit = *((uint32_t *) style->bytecode);
					advance_bytecode(style, sizeof(unit));

					items[n_items].args[i] = val;
					items[n_items].units[i] = (uint8_t)
						css__to_css_unit(unit);
				}

				n_items++;

				type = *((uint32_t *) style->bytecode);
				advance_bytecode(style, sizeof(type));
			}
		}
	}

	/* Terminate the array, as the accessor's callers expect. */
	if (n_items > 0) {
		css_computed_transform_item *temp;

		temp = realloc(items, (n_items + 1) * sizeof(*items));
		if (temp == NULL) {
			free(items);
			return CSS_NOMEM;
		}
		items = temp;

		memset(&items[n_items], 0, sizeof(*items));
		items[n_items].type = CSS_TRANSFORM_FN_END;
	} else if (value == CSS_TRANSFORM_SET) {
		/* `transform:` with no functions is `none`. */
		value = CSS_TRANSFORM_NONE;
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return set_transform(state->computed, value, items);
	}

	free(items);

	return CSS_OK;
}

css_error css__set_transform_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	/* Hints never carry a transform; nothing sets hint->data for it. */
	return set_transform(style, hint->status, NULL);
}

css_error css__initial_transform(css_select_state *state)
{
	return set_transform(state->computed, CSS_TRANSFORM_NONE, NULL);
}

css_error css__copy_transform(
		const css_computed_style *from,
		css_computed_style *to)
{
	const css_computed_transform_item *items = NULL;
	uint8_t type = get_transform(from, &items);
	css_computed_transform_item *copy;

	if (from == to)
		return CSS_OK;

	if (type != CSS_TRANSFORM_SET)
		return set_transform(to, type, NULL);

	copy = transform_list_dup(items);
	if (copy == NULL)
		return CSS_NOMEM;

	return set_transform(to, type, copy);
}

css_error css__compose_transform(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	const css_computed_transform_item *items = NULL;
	uint8_t type = get_transform(child, &items);

	return css__copy_transform(
			type == CSS_TRANSFORM_INHERIT ? parent : child,
			result);
}

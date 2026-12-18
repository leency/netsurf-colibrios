/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 */

/*
 * Grid track list properties: grid-template-columns, grid-template-rows,
 * grid-auto-columns, grid-auto-rows -- plus grid-auto-flow.
 *
 * The four track list properties share one wire format (see
 * enum op_grid_template) and one computed representation (an array of
 * css_computed_grid_track terminated by CSS_GRID_TRACK_END), so the
 * cascade machinery is generated per property from common workers.
 */

#include <string.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/helpers.h"
#include "select/propset.h"
#include "select/propget.h"
#include "utils/utils.h"

#include "select/properties/properties.h"
#include "select/properties/helpers.h"

/**
 * Read one breadth's operands from a style's bytecode.
 */
static void track_read_breadth(css_style *style, uint8_t type,
		css_fixed *value, css_unit *unit)
{
	uint32_t u;

	*value = 0;
	*unit = CSS_UNIT_PX;

	switch (type) {
	case CSS_GRID_TRACK_LENGTH:
		*value = *((css_fixed *) style->bytecode);
		advance_bytecode(style, sizeof(css_code_t));
		u = *((uint32_t *) style->bytecode);
		advance_bytecode(style, sizeof(css_code_t));
		*unit = css__to_css_unit(u);
		break;
	case CSS_GRID_TRACK_FR:
		*value = *((css_fixed *) style->bytecode);
		advance_bytecode(style, sizeof(css_code_t));
		*unit = CSS_UNIT_FR;
		break;
	default:
		break;
	}
}

/**
 * Common cascade worker: decode a track list, hand it to \a set.
 */
static css_error cascade_track_list(uint32_t opv, css_style *style,
		css_select_state *state,
		css_error (*set)(css_computed_style *style, uint8_t type,
				css_computed_grid_track *tracks))
{
	uint16_t value = CSS_GRID_TEMPLATE_INHERIT;
	css_computed_grid_track *tracks = NULL;
	uint32_t n_tracks = 0;

	if (hasFlagValue(opv) == false) {
		if (getValue(opv) == GRID_TEMPLATE_NONE) {
			value = CSS_GRID_TEMPLATE_NONE;
		} else {
			uint32_t head;

			value = CSS_GRID_TEMPLATE_SET;

			head = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(css_code_t));

			while (head != 0) {
				css_computed_grid_track *temp;

				temp = realloc(tracks, (n_tracks + 2) *
					sizeof(css_computed_grid_track));
				if (temp == NULL) {
					css__grid_tracks_destroy(tracks);
					return CSS_NOMEM;
				}
				tracks = temp;
				memset(&tracks[n_tracks], 0,
					2 * sizeof(css_computed_grid_track));

				tracks[n_tracks].min_type = head & 0xff;
				tracks[n_tracks].max_type = (head >> 8) & 0xff;
				tracks[n_tracks].repeat = (head >> 16) & 0xff;

				if (head & GRID_TRACK_HAS_NAME) {
					uint32_t snumber;
					lwc_string *name = NULL;

					snumber = *((uint32_t *)
							style->bytecode);
					advance_bytecode(style,
							sizeof(css_code_t));
					css__stylesheet_string_get(style->sheet,
							snumber, &name);
					tracks[n_tracks].name =
							lwc_string_ref(name);
				}

				track_read_breadth(style,
					tracks[n_tracks].min_type,
					&tracks[n_tracks].min_value,
					&tracks[n_tracks].min_unit);
				track_read_breadth(style,
					tracks[n_tracks].max_type,
					&tracks[n_tracks].max_value,
					&tracks[n_tracks].max_unit);

				n_tracks++;

				head = *((uint32_t *) style->bytecode);
				advance_bytecode(style, sizeof(css_code_t));
			}

			/* The name of the line after the last track always
			 * follows the terminator. */
			{
				uint32_t snumber = *((uint32_t *)
						style->bytecode);

				advance_bytecode(style, sizeof(css_code_t));

				if (snumber != 0 && tracks != NULL) {
					lwc_string *name = NULL;

					css__stylesheet_string_get(style->sheet,
							snumber, &name);
					tracks[n_tracks].name =
							lwc_string_ref(name);
				}
			}

			if (tracks != NULL) {
				/* terminator entry is otherwise zeroed
				 * (CSS_GRID_TRACK_END) */
			} else {
				/* empty SET list cannot be expressed by the
				 * parser; treat defensively as none */
				value = CSS_GRID_TEMPLATE_NONE;
			}
		}
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		css_error error;

		error = set(state->computed, value, tracks);
		if (error != CSS_OK && tracks != NULL)
			css__grid_tracks_destroy(tracks);

		return error;
	} else if (tracks != NULL) {
		css__grid_tracks_destroy(tracks);
	}

	return CSS_OK;
}

/**
 * Common copy worker: duplicate the source array (the destination setter
 * takes ownership).
 */
static css_error copy_track_list(const css_computed_style *from,
		css_computed_style *to,
		uint8_t (*get)(const css_computed_style *style,
				const css_computed_grid_track **tracks),
		css_error (*set)(css_computed_style *style, uint8_t type,
				css_computed_grid_track *tracks))
{
	const css_computed_grid_track *items = NULL;
	css_computed_grid_track *copy = NULL;
	uint8_t type = get(from, &items);
	css_error error;

	if (from == to) {
		return CSS_OK;
	}

	if (type == CSS_GRID_TEMPLATE_SET && items != NULL) {
		size_t n = 0, i;

		while (items[n].min_type != CSS_GRID_TRACK_END)
			n++;

		copy = malloc((n + 1) * sizeof(css_computed_grid_track));
		if (copy == NULL)
			return CSS_NOMEM;

		memcpy(copy, items,
			(n + 1) * sizeof(css_computed_grid_track));

		/* n + 1 covers the terminator, which carries the last
		 * line's name; every name is now held twice. */
		for (i = 0; i <= n; i++) {
			if (copy[i].name != NULL)
				(void) lwc_string_ref(copy[i].name);
		}
	}

	error = set(to, type, copy);
	if (error != CSS_OK && copy != NULL)
		css__grid_tracks_destroy(copy);

	return error;
}

#define TRACK_LIST_PROPERTY_FUNCS(name, NAME)				\
css_error css__cascade_##name(uint32_t opv, css_style *style,		\
		css_select_state *state)				\
{									\
	return cascade_track_list(opv, style, state, set_##name);	\
}									\
									\
css_error css__set_##name##_from_hint(const css_hint *hint,		\
		css_computed_style *style)				\
{									\
	(void) hint;							\
	(void) style;							\
	return CSS_OK;							\
}									\
									\
css_error css__initial_##name(css_select_state *state)			\
{									\
	return set_##name(state->computed,				\
			CSS_GRID_TEMPLATE_NONE, NULL);			\
}									\
									\
css_error css__copy_##name(						\
		const css_computed_style *from,				\
		css_computed_style *to)					\
{									\
	return copy_track_list(from, to, get_##name, set_##name);	\
}									\
									\
css_error css__compose_##name(const css_computed_style *parent,		\
		const css_computed_style *child,			\
		css_computed_style *result)				\
{									\
	const css_computed_grid_track *items = NULL;			\
	uint8_t type = get_##name(child, &items);			\
									\
	return css__copy_##name(					\
		type == CSS_GRID_TEMPLATE_INHERIT ? parent : child,	\
		result);						\
}

TRACK_LIST_PROPERTY_FUNCS(grid_template_columns, GRID_TEMPLATE_COLUMNS)
TRACK_LIST_PROPERTY_FUNCS(grid_template_rows, GRID_TEMPLATE_ROWS)
TRACK_LIST_PROPERTY_FUNCS(grid_auto_columns, GRID_AUTO_COLUMNS)
TRACK_LIST_PROPERTY_FUNCS(grid_auto_rows, GRID_AUTO_ROWS)

#undef TRACK_LIST_PROPERTY_FUNCS

/* grid-auto-rows/columns initial value is `auto`, not `none`: an implicit
 * track defaults to auto sizing. Expressed as NONE here -- the layout
 * engine treats a missing auto-track list as `auto` -- so no allocation is
 * needed for the overwhelmingly common default. */

css_error css__cascade_grid_auto_flow(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint16_t value = CSS_GRID_AUTO_FLOW_INHERIT;

	UNUSED(style);

	if (hasFlagValue(opv) == false) {
		switch (getValue(opv)) {
		case GRID_AUTO_FLOW_ROW:
			value = CSS_GRID_AUTO_FLOW_ROW;
			break;
		case GRID_AUTO_FLOW_COLUMN:
			value = CSS_GRID_AUTO_FLOW_COLUMN;
			break;
		case GRID_AUTO_FLOW_ROW_DENSE:
			value = CSS_GRID_AUTO_FLOW_ROW_DENSE;
			break;
		case GRID_AUTO_FLOW_COLUMN_DENSE:
			value = CSS_GRID_AUTO_FLOW_COLUMN_DENSE;
			break;
		}
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return set_grid_auto_flow(state->computed, value);
	}

	return CSS_OK;
}

css_error css__set_grid_auto_flow_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_grid_auto_flow(style, hint->status);
}

css_error css__initial_grid_auto_flow(css_select_state *state)
{
	return set_grid_auto_flow(state->computed, CSS_GRID_AUTO_FLOW_ROW);
}

css_error css__copy_grid_auto_flow(
		const css_computed_style *from,
		css_computed_style *to)
{
	if (from == to) {
		return CSS_OK;
	}

	return set_grid_auto_flow(to, get_grid_auto_flow(from));
}

css_error css__compose_grid_auto_flow(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	uint8_t type = get_grid_auto_flow(child);

	return css__copy_grid_auto_flow(
			type == CSS_GRID_AUTO_FLOW_INHERIT ? parent : child,
			result);
}

/* ------------------------------------------------------------------ */
/* grid-template-areas                                                */
/* ------------------------------------------------------------------ */

css_error css__cascade_grid_template_areas(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint16_t value = CSS_GRID_TEMPLATE_AREAS_INHERIT;
	css_computed_grid_areas *areas = NULL;

	if (hasFlagValue(opv) == false) {
		if (getValue(opv) == GRID_TEMPLATE_AREAS_NONE) {
			value = CSS_GRID_TEMPLATE_AREAS_NONE;
		} else {
			uint32_t n_rows, n_cols, i;

			value = CSS_GRID_TEMPLATE_AREAS_SET;

			n_rows = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(css_code_t));
			n_cols = *((uint32_t *) style->bytecode);
			advance_bytecode(style, sizeof(css_code_t));

			areas = calloc(1, sizeof(*areas));
			if (areas == NULL)
				return CSS_NOMEM;

			areas->n_rows = n_rows;
			areas->n_cols = n_cols;
			areas->names = calloc(n_rows * n_cols,
					sizeof(*areas->names));
			if (areas->names == NULL) {
				free(areas);
				return CSS_NOMEM;
			}

			for (i = 0; i < n_rows * n_cols; i++) {
				uint32_t snumber;
				lwc_string *name;

				snumber = *((uint32_t *) style->bytecode);
				advance_bytecode(style, sizeof(css_code_t));

				if (snumber == 0)
					continue;	/* null cell */

				css__stylesheet_string_get(style->sheet,
						snumber, &name);
				areas->names[i] = lwc_string_ref(name);
			}
		}
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		css_error error;

		error = set_grid_template_areas(state->computed, value, areas);
		if (error != CSS_OK)
			css__grid_areas_destroy(areas);

		return error;
	}

	css__grid_areas_destroy(areas);

	return CSS_OK;
}

css_error css__set_grid_template_areas_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	UNUSED(hint);
	UNUSED(style);

	return CSS_OK;
}

css_error css__initial_grid_template_areas(css_select_state *state)
{
	return set_grid_template_areas(state->computed,
			CSS_GRID_TEMPLATE_AREAS_NONE, NULL);
}

css_error css__copy_grid_template_areas(const css_computed_style *from,
		css_computed_style *to)
{
	css_computed_grid_areas *copy = NULL;
	css_error error;

	if (from == to)
		return CSS_OK;

	error = css__grid_areas_clone(from->grid_template_areas, &copy);
	if (error != CSS_OK)
		return error;

	error = set_grid_template_areas(to, copy == NULL ?
			CSS_GRID_TEMPLATE_AREAS_NONE :
			CSS_GRID_TEMPLATE_AREAS_SET, copy);
	if (error != CSS_OK)
		css__grid_areas_destroy(copy);

	return error;
}

css_error css__compose_grid_template_areas(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	UNUSED(parent);

	return css__copy_grid_template_areas(child, result);
}

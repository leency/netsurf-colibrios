/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 KolibriOS NetSurf port
 */

/*
 * CSS Animations 1: the `animation` shorthand and the longhands that decide
 * which keyframe an element comes to rest on.
 *
 * There is no animator in this engine, so what a stylesheet's animations are
 * worth here is their *resting* state: the keyframe the element would be
 * showing once the page has settled. select.c works that out (see
 * css__select_apply_animations) and it needs exactly four things -- which
 * keyframes (animation-name), whether the end state is kept
 * (animation-fill-mode), which end is the end (animation-direction with
 * animation-iteration-count), and whether the animation ever ran at all
 * (animation-play-state).
 *
 * The timing longhands -- animation-duration, animation-delay and
 * animation-timing-function -- are parsed (here for the shorthand, in
 * timing.c on their own) and computed into the same list, so that
 * getComputedStyle() and feature detection see them; nothing here consumes
 * them, since a duration with no animator changes nothing observable.
 *
 * All five longhands are comma-separated lists, and each is emitted as a
 * count word followed by its items (see bytecode/opcodes.h). The shorthand
 * always emits all five, so `animation: 2s spin` resets fill-mode and
 * direction to their initial values the way a shorthand must.
 */

#include <assert.h>
#include <stddef.h>
#include <string.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/language.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"

/** Most animations one declaration may list. Past this the declaration is
 * rejected outright: the count is stored in a uint8_t on the computed style,
 * and no real stylesheet comes close. */
#define ANIMATION_MAX_ITEMS 32

/**
 * One animation as the shorthand read it.
 *
 * `name_snumber` is a string table index; ANIMATION_NAME_ITEM_NONE in
 * `name_tag` means the author wrote `none` (or wrote no name at all, which
 * comes to the same thing).
 */
typedef struct animation_item {
	uint32_t name_tag;
	uint32_t name_snumber;
	uint32_t direction;
	uint32_t fill_mode;
	uint32_t play_state;
	css_fixed iteration_count;
	css_fixed duration_ms;
	css_fixed delay_ms;
	css_timing_function timing;
} animation_item;

/**
 * Match an IDENT against one of the parser's interned strings.
 */
static bool anim_ident_is(css_language *c, const css_token *token,
		uint16_t str)
{
	bool match = false;

	if (token == NULL || token->type != CSS_TOKEN_IDENT)
		return false;

	return lwc_string_caseless_isequal(token->idata, c->strings[str],
			&match) == lwc_error_ok && match;
}

/**
 * Read a <single-animation-direction>, if that is what is next.
 */
static bool anim_parse_direction(css_language *c, const css_token *token,
		uint32_t *value)
{
	if (anim_ident_is(c, token, NORMAL))
		*value = CSS_ANIM_DIRECTION_NORMAL;
	else if (anim_ident_is(c, token, REVERSE))
		*value = CSS_ANIM_DIRECTION_REVERSE;
	else if (anim_ident_is(c, token, ALTERNATE))
		*value = CSS_ANIM_DIRECTION_ALTERNATE;
	else if (anim_ident_is(c, token, ALTERNATE_REVERSE))
		*value = CSS_ANIM_DIRECTION_ALTERNATE_REVERSE;
	else
		return false;

	return true;
}

/**
 * Read a <single-animation-fill-mode>, if that is what is next.
 */
static bool anim_parse_fill_mode(css_language *c, const css_token *token,
		uint32_t *value)
{
	if (anim_ident_is(c, token, NONE))
		*value = CSS_ANIM_FILL_MODE_NONE;
	else if (anim_ident_is(c, token, FORWARDS))
		*value = CSS_ANIM_FILL_MODE_FORWARDS;
	else if (anim_ident_is(c, token, BACKWARDS))
		*value = CSS_ANIM_FILL_MODE_BACKWARDS;
	else if (anim_ident_is(c, token, BOTH))
		*value = CSS_ANIM_FILL_MODE_BOTH;
	else
		return false;

	return true;
}

/**
 * Read a <single-animation-play-state>, if that is what is next.
 */
static bool anim_parse_play_state(css_language *c, const css_token *token,
		uint32_t *value)
{
	if (anim_ident_is(c, token, RUNNING))
		*value = CSS_ANIM_PLAY_STATE_RUNNING;
	else if (anim_ident_is(c, token, PAUSED))
		*value = CSS_ANIM_PLAY_STATE_PAUSED;
	else
		return false;

	return true;
}

/**
 * Read a <single-animation-iteration-count>, if that is what is next.
 *
 * `infinite` is stored as -1: the after phase of an infinite animation never
 * arrives, and the resting state is its start, so the sign is the whole
 * question select.c asks of this value.
 */
static bool anim_parse_iteration_count(css_language *c, const css_token *token,
		css_fixed *value)
{
	size_t consumed = 0;
	css_fixed num;

	if (anim_ident_is(c, token, INFINITE)) {
		*value = -INTTOFIX(1);
		return true;
	}

	if (token == NULL || token->type != CSS_TOKEN_NUMBER)
		return false;

	num = css__number_from_lwc_string(token->idata, false, &consumed);
	if (consumed != lwc_string_length(token->idata) || num < 0)
		return false;

	*value = num;

	return true;
}

/**
 * Is this token a <time>?
 *
 * Nothing is stored -- see the file comment -- but the shorthand has to be
 * able to recognise and step over one, and to know that the second <time> it
 * meets is the delay rather than a second duration.
 */
static bool anim_token_is_time(const css_token *token)
{
	size_t consumed = 0;
	size_t len;
	const char *data;
	css_fixed num;

	if (token == NULL)
		return false;

	if (token->type == CSS_TOKEN_NUMBER) {
		/* Only a literal zero may go unitless. */
		num = css__number_from_lwc_string(token->idata, false,
				&consumed);
		return consumed == lwc_string_length(token->idata) && num == 0;
	}

	if (token->type != CSS_TOKEN_DIMENSION)
		return false;

	len = lwc_string_length(token->idata);
	data = lwc_string_data(token->idata);

	css__number_from_lwc_string(token->idata, false, &consumed);

	if (consumed == len - 1 && (data[len - 1] == 's' || data[len - 1] == 'S'))
		return true;

	if (consumed == len - 2 &&
			(data[len - 2] == 'm' || data[len - 2] == 'M') &&
			(data[len - 1] == 's' || data[len - 1] == 'S'))
		return true;

	return false;
}


/**
 * Read a <keyframes-name>: <custom-ident> | <string>.
 *
 * The CSS-wide keywords and `none` are excluded from <custom-ident>; `none`
 * is reported through *is_none rather than as a failure, because it is a
 * legal member of an animation-name list.
 */
static css_error anim_parse_name(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		uint32_t *snumber, bool *is_none)
{
	const css_token *token;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	if (token->type == CSS_TOKEN_IDENT) {
		if (anim_ident_is(c, token, NONE)) {
			parserutils_vector_iterate(vector, ctx);
			*is_none = true;
			return CSS_OK;
		}

		if (get_css_flag_value(c, token) != FLAG_VALUE__NONE)
			return CSS_INVALID;
	} else if (token->type != CSS_TOKEN_STRING) {
		return CSS_INVALID;
	}

	parserutils_vector_iterate(vector, ctx);

	*is_none = false;

	return css__stylesheet_string_add(c->sheet,
			lwc_string_ref(token->idata), snumber);
}

/**
 * Emit an animation-name list.
 */
static css_error anim_emit_names(css_style *result,
		const animation_item *items, uint32_t n)
{
	css_error error;
	uint32_t i;

	/* A list in which nothing is named runs nothing, and that is what the
	 * NONE value says without an item list to carry. `animation: none`,
	 * which is how a rule turns an inherited-looking animation off, is the
	 * whole reason it is worth the branch: it comes out carrying no
	 * allocation at all. */
	for (i = 0; i < n; i++) {
		if (items[i].name_tag != ANIMATION_NAME_ITEM_NONE)
			break;
	}
	if (i == n) {
		return css__stylesheet_style_appendOPV(result,
				CSS_PROP_ANIMATION_NAME, 0, ANIMATION_NAME_NONE);
	}

	error = css__stylesheet_style_appendOPV(result, CSS_PROP_ANIMATION_NAME,
			0, ANIMATION_NAME_SET);
	if (error != CSS_OK)
		return error;

	error = css__stylesheet_style_append(result, n);
	if (error != CSS_OK)
		return error;

	for (i = 0; i < n; i++) {
		error = css__stylesheet_style_append(result, items[i].name_tag);
		if (error != CSS_OK)
			return error;

		error = css__stylesheet_style_append(result,
				items[i].name_snumber);
		if (error != CSS_OK)
			return error;
	}

	return CSS_OK;
}

/**
 * Emit one of the single-word-per-item lists.
 *
 * \param stride  Offset of the field within animation_item.
 */
static css_error anim_emit_words(css_style *result, opcode_t op, uint16_t value,
		const animation_item *items, uint32_t n, size_t offset)
{
	css_error error;
	uint32_t i;

	error = css__stylesheet_style_appendOPV(result, op, 0, value);
	if (error != CSS_OK)
		return error;

	error = css__stylesheet_style_append(result, n);
	if (error != CSS_OK)
		return error;

	for (i = 0; i < n; i++) {
		const uint8_t *base = (const uint8_t *) &items[i];

		error = css__stylesheet_style_append(result,
				*(const uint32_t *) (const void *) (base + offset));
		if (error != CSS_OK)
			return error;
	}

	return CSS_OK;
}

/**
 * Emit the animation-iteration-count list.
 */
static css_error anim_emit_counts(css_style *result,
		const animation_item *items, uint32_t n)
{
	css_error error;
	uint32_t i;

	error = css__stylesheet_style_appendOPV(result,
			CSS_PROP_ANIMATION_ITERATION_COUNT, 0,
			ANIMATION_ITERATION_COUNT_SET);
	if (error != CSS_OK)
		return error;

	error = css__stylesheet_style_append(result, n);
	if (error != CSS_OK)
		return error;

	for (i = 0; i < n; i++) {
		error = css__stylesheet_style_append(result,
				items[i].iteration_count);
		if (error != CSS_OK)
			return error;
	}

	return CSS_OK;
}

/**
 * Set one animation record to the initial value of every longhand.
 */
static void anim_item_init(animation_item *item)
{
	item->name_tag = ANIMATION_NAME_ITEM_NONE;
	item->name_snumber = 0;
	item->direction = CSS_ANIM_DIRECTION_NORMAL;
	item->fill_mode = CSS_ANIM_FILL_MODE_NONE;
	item->play_state = CSS_ANIM_PLAY_STATE_RUNNING;
	item->iteration_count = INTTOFIX(1);
	item->duration_ms = 0;
	item->delay_ms = 0;
	memset(&item->timing, 0, sizeof(item->timing));
	item->timing.type = CSS_TIMING_EASE;
}

/**
 * Parse the `animation` shorthand.
 *
 * <single-animation> is a `||` group, so its components may come in any
 * order and each may appear once. The one genuine ambiguity is an IDENT: it
 * could be a keyword of one of the longhands or it could be the animation's
 * name. The spec's resolution, and what browsers do, is to try the keywords
 * first and fall back to a name -- but only for a keyword slot that is still
 * empty, so `animation: normal normal` is a name of "normal" running in the
 * normal direction, not a parse error.
 */
css_error css__parse_animation(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	animation_item items[ANIMATION_MAX_ITEMS];
	uint32_t n_items = 0;
	enum flag_value flag_value;
	const css_token *token;
	css_error error;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	flag_value = get_css_flag_value(c, token);
	if (flag_value != FLAG_VALUE__NONE) {
		parserutils_vector_iterate(vector, ctx);

		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_ANIMATION_NAME);
		if (error == CSS_OK)
			error = css_stylesheet_style_flag_value(result,
					flag_value, CSS_PROP_ANIMATION_DIRECTION);
		if (error == CSS_OK)
			error = css_stylesheet_style_flag_value(result,
					flag_value, CSS_PROP_ANIMATION_FILL_MODE);
		if (error == CSS_OK)
			error = css_stylesheet_style_flag_value(result,
					flag_value,
					CSS_PROP_ANIMATION_ITERATION_COUNT);
		if (error == CSS_OK)
			error = css_stylesheet_style_flag_value(result,
					flag_value,
					CSS_PROP_ANIMATION_PLAY_STATE);
		if (error == CSS_OK)
			error = css_stylesheet_style_flag_value(result,
					flag_value, CSS_PROP_ANIMATION_DURATION);
		if (error == CSS_OK)
			error = css_stylesheet_style_flag_value(result,
					flag_value, CSS_PROP_ANIMATION_DELAY);
		if (error == CSS_OK)
			error = css_stylesheet_style_flag_value(result,
					flag_value,
					CSS_PROP_ANIMATION_TIMING_FUNCTION);
		if (error != CSS_OK)
			*ctx = orig_ctx;

		return error;
	}

	do {
		animation_item *item;
		bool saw_direction = false, saw_fill = false;
		bool saw_play = false, saw_count = false;
		bool saw_name = false, saw_timing = false;
		uint32_t n_times = 0;
		bool progressed;

		if (n_items == ANIMATION_MAX_ITEMS) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}

		item = &items[n_items];
		anim_item_init(item);

		consumeWhitespace(vector, ctx);

		do {
			uint32_t value = 0;
			css_fixed count = 0;

			progressed = false;

			token = parserutils_vector_peek(vector, *ctx);
			if (token == NULL || tokenIsChar(token, ','))
				break;

			/* <time> twice over: duration then delay. */
			if (n_times < 2 && anim_token_is_time(token)) {
				bool negative = false;
				css_fixed ms = css__time_ms(token, &negative);

				/* A duration may not be negative; a delay may. */
				if (ms < 0 || (negative && n_times == 0)) {
					*ctx = orig_ctx;
					return CSS_INVALID;
				}
				parserutils_vector_iterate(vector, ctx);
				if (n_times == 0)
					item->duration_ms = ms;
				else
					item->delay_ms = negative ? -ms : ms;
				n_times++;
				progressed = true;
			} else if (saw_count == false &&
					anim_parse_iteration_count(c, token,
						&count)) {
				parserutils_vector_iterate(vector, ctx);
				item->iteration_count = count;
				saw_count = true;
				progressed = true;
			} else if (saw_direction == false &&
					anim_parse_direction(c, token, &value)) {
				parserutils_vector_iterate(vector, ctx);
				item->direction = value;
				saw_direction = true;
				progressed = true;
			} else if (saw_fill == false &&
					anim_parse_fill_mode(c, token, &value)) {
				/* `none` is both a fill-mode and a name. It
				 * is read as the fill-mode here, matching the
				 * `||` group's left-to-right resolution, and
				 * a name of `none` is what an author writes
				 * to run no animation anyway -- which is what
				 * the initial name already is. */
				parserutils_vector_iterate(vector, ctx);
				item->fill_mode = value;
				saw_fill = true;
				progressed = true;
			} else if (saw_play == false &&
					anim_parse_play_state(c, token,
						&value)) {
				parserutils_vector_iterate(vector, ctx);
				item->play_state = value;
				saw_play = true;
				progressed = true;
			} else if (saw_timing == false &&
					css__parse_timing_function(c, vector,
						ctx, &item->timing) == CSS_OK) {
				saw_timing = true;
				progressed = true;
			} else if (saw_name == false &&
					(token->type == CSS_TOKEN_IDENT ||
					 token->type == CSS_TOKEN_STRING)) {
				bool is_none = false;
				uint32_t snumber = 0;

				error = anim_parse_name(c, vector, ctx,
						&snumber, &is_none);
				if (error != CSS_OK) {
					*ctx = orig_ctx;
					return error;
				}

				if (is_none == false) {
					item->name_tag =
						ANIMATION_NAME_ITEM_IDENT;
					item->name_snumber = snumber;
				}
				saw_name = true;
				progressed = true;
			}

			consumeWhitespace(vector, ctx);
		} while (progressed);

		/* An empty <single-animation> is not a value. */
		if (saw_direction == false && saw_fill == false &&
				saw_play == false && saw_count == false &&
				saw_name == false && saw_timing == false &&
				n_times == 0) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}

		n_items++;

		consumeWhitespace(vector, ctx);

		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || !tokenIsChar(token, ','))
			break;

		parserutils_vector_iterate(vector, ctx);
	} while (true);

	/* A shorthand that names nothing still has to reset the other four
	 * longhands, but with no animation to run their values are moot: an
	 * empty list resets them and costs nothing to carry. */
	{
		uint32_t i;

		for (i = 0; i < n_items; i++) {
			if (items[i].name_tag != ANIMATION_NAME_ITEM_NONE)
				break;
		}
		if (i == n_items)
			n_items = 0;
	}

	error = anim_emit_names(result, items, n_items);
	if (error == CSS_OK)
		error = anim_emit_words(result, CSS_PROP_ANIMATION_DIRECTION,
				ANIMATION_DIRECTION_SET, items, n_items,
				offsetof(animation_item, direction));
	if (error == CSS_OK)
		error = anim_emit_words(result, CSS_PROP_ANIMATION_FILL_MODE,
				ANIMATION_FILL_MODE_SET, items, n_items,
				offsetof(animation_item, fill_mode));
	if (error == CSS_OK)
		error = anim_emit_words(result, CSS_PROP_ANIMATION_PLAY_STATE,
				ANIMATION_PLAY_STATE_SET, items, n_items,
				offsetof(animation_item, play_state));
	if (error == CSS_OK)
		error = anim_emit_counts(result, items, n_items);
	if (error == CSS_OK) {
		css_fixed ms[ANIMATION_MAX_ITEMS];
		css_timing_function fns[ANIMATION_MAX_ITEMS];
		uint32_t i;

		for (i = 0; i < n_items; i++)
			ms[i] = items[i].duration_ms;
		error = css__emit_time_list(result, CSS_PROP_ANIMATION_DURATION,
				ms, n_items);
		for (i = 0; i < n_items; i++)
			ms[i] = items[i].delay_ms;
		if (error == CSS_OK)
			error = css__emit_time_list(result,
					CSS_PROP_ANIMATION_DELAY, ms, n_items);
		for (i = 0; i < n_items; i++)
			fns[i] = items[i].timing;
		if (error == CSS_OK)
			error = css__emit_timing_list(result,
					CSS_PROP_ANIMATION_TIMING_FUNCTION,
					fns, n_items);
	}
	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}

/**
 * Parse animation-name: [ none | <keyframes-name> ]#
 */
css_error css__parse_animation_name(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	animation_item items[ANIMATION_MAX_ITEMS];
	uint32_t n_items = 0;
	enum flag_value flag_value;
	const css_token *token;
	css_error error;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	flag_value = get_css_flag_value(c, token);
	if (flag_value != FLAG_VALUE__NONE) {
		parserutils_vector_iterate(vector, ctx);
		return css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_ANIMATION_NAME);
	}

	do {
		bool is_none = false;
		uint32_t snumber = 0;

		if (n_items == ANIMATION_MAX_ITEMS) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}

		consumeWhitespace(vector, ctx);

		error = anim_parse_name(c, vector, ctx, &snumber, &is_none);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}

		anim_item_init(&items[n_items]);
		if (is_none == false) {
			items[n_items].name_tag = ANIMATION_NAME_ITEM_IDENT;
			items[n_items].name_snumber = snumber;
		}
		n_items++;

		consumeWhitespace(vector, ctx);

		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || !tokenIsChar(token, ','))
			break;

		parserutils_vector_iterate(vector, ctx);
	} while (true);

	error = anim_emit_names(result, items, n_items);
	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}

/**
 * Shared body of the four keyword/number longhands.
 *
 * \param parse   Reads one item; returns false if the token is not one.
 * \param offset  Where in animation_item the item lands.
 */
static css_error anim_parse_word_list(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, opcode_t op, uint16_t opv_value,
		bool (*parse)(css_language *, const css_token *, uint32_t *),
		size_t offset)
{
	int32_t orig_ctx = *ctx;
	animation_item items[ANIMATION_MAX_ITEMS];
	uint32_t n_items = 0;
	enum flag_value flag_value;
	const css_token *token;
	css_error error;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	flag_value = get_css_flag_value(c, token);
	if (flag_value != FLAG_VALUE__NONE) {
		parserutils_vector_iterate(vector, ctx);
		return css_stylesheet_style_flag_value(result, flag_value, op);
	}

	do {
		uint32_t value = 0;
		uint8_t *base;

		if (n_items == ANIMATION_MAX_ITEMS) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}

		consumeWhitespace(vector, ctx);

		token = parserutils_vector_peek(vector, *ctx);
		if (parse(c, token, &value) == false) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}
		parserutils_vector_iterate(vector, ctx);

		anim_item_init(&items[n_items]);
		base = (uint8_t *) &items[n_items];
		*(uint32_t *) (void *) (base + offset) = value;
		n_items++;

		consumeWhitespace(vector, ctx);

		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || !tokenIsChar(token, ','))
			break;

		parserutils_vector_iterate(vector, ctx);
	} while (true);

	error = anim_emit_words(result, op, opv_value, items, n_items, offset);
	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}

/**
 * Parse animation-direction: <single-animation-direction>#
 */
css_error css__parse_animation_direction(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return anim_parse_word_list(c, vector, ctx, result,
			CSS_PROP_ANIMATION_DIRECTION, ANIMATION_DIRECTION_SET,
			anim_parse_direction,
			offsetof(animation_item, direction));
}

/**
 * Parse animation-fill-mode: <single-animation-fill-mode>#
 */
css_error css__parse_animation_fill_mode(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return anim_parse_word_list(c, vector, ctx, result,
			CSS_PROP_ANIMATION_FILL_MODE, ANIMATION_FILL_MODE_SET,
			anim_parse_fill_mode,
			offsetof(animation_item, fill_mode));
}

/**
 * Parse animation-play-state: <single-animation-play-state>#
 */
css_error css__parse_animation_play_state(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return anim_parse_word_list(c, vector, ctx, result,
			CSS_PROP_ANIMATION_PLAY_STATE, ANIMATION_PLAY_STATE_SET,
			anim_parse_play_state,
			offsetof(animation_item, play_state));
}

/**
 * Parse animation-iteration-count: <single-animation-iteration-count>#
 */
css_error css__parse_animation_iteration_count(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	animation_item items[ANIMATION_MAX_ITEMS];
	uint32_t n_items = 0;
	enum flag_value flag_value;
	const css_token *token;
	css_error error;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	flag_value = get_css_flag_value(c, token);
	if (flag_value != FLAG_VALUE__NONE) {
		parserutils_vector_iterate(vector, ctx);
		return css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_ANIMATION_ITERATION_COUNT);
	}

	do {
		css_fixed count = 0;

		if (n_items == ANIMATION_MAX_ITEMS) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}

		consumeWhitespace(vector, ctx);

		token = parserutils_vector_peek(vector, *ctx);
		if (anim_parse_iteration_count(c, token, &count) == false) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}
		parserutils_vector_iterate(vector, ctx);

		anim_item_init(&items[n_items]);
		items[n_items].iteration_count = count;
		n_items++;

		consumeWhitespace(vector, ctx);

		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || !tokenIsChar(token, ','))
			break;

		parserutils_vector_iterate(vector, ctx);
	} while (true);

	error = anim_emit_counts(result, items, n_items);
	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;
}

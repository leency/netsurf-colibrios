/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 *
 * Copyright 2018 Michael Drake <tlsa@netsurf-browser.org>
 */

#ifndef css_select_mq_h_
#define css_select_mq_h_

#include "select/helpers.h"
#include "select/strings.h"
#include "select/unit.h"

/**
 * A unitless zero used where a <length> is expected.
 *
 * The grammar demands a unit, but `(min-width: 0)` is common enough in the
 * wild that every browser takes it -- bbc.com wraps its whole responsive
 * padding cascade in one, and rejecting the feature dropped the block.
 */
static inline bool mq_value_zero_length(const css_mq_value *value,
		css_fixed *v)
{
	if (value->type != CSS_MQ_VALUE_TYPE_NUM ||
			value->data.num_or_ratio != 0) {
		return false;
	}

	*v = 0;
	return true;
}

static inline bool mq_match_feature_range_length_op1(
		css_mq_feature_op op,
		const css_mq_value *value,
		const css_fixed client_len,
		const css_unit_ctx *unit_ctx)
{
	css_fixed v;

	if (mq_value_zero_length(value, &v)) {
		goto compare;
	}
	if (value->type != CSS_MQ_VALUE_TYPE_DIM) {
		return false;
	}

	if (value->data.dim.unit != UNIT_PX) {
		v = css_unit_len2px_mq(unit_ctx,
				value->data.dim.len,
				css__to_css_unit(value->data.dim.unit));
	} else {
		v = value->data.dim.len;
	}

compare:
	switch (op) {
	case CSS_MQ_FEATURE_OP_BOOL: return false;
	case CSS_MQ_FEATURE_OP_LT:   return v <  client_len;
	case CSS_MQ_FEATURE_OP_LTE:  return v <= client_len;
	case CSS_MQ_FEATURE_OP_EQ:   return v == client_len;
	case CSS_MQ_FEATURE_OP_GTE:  return v >= client_len;
	case CSS_MQ_FEATURE_OP_GT:   return v >  client_len;
	default:
		return false;
	}
}

static inline bool mq_match_feature_range_length_op2(
		css_mq_feature_op op,
		const css_mq_value *value,
		const css_fixed client_len,
		const css_unit_ctx *unit_ctx)
{
	css_fixed v;

	if (op == CSS_MQ_FEATURE_OP_UNUSED) {
		return true;
	}
	if (mq_value_zero_length(value, &v)) {
		goto compare;
	}
	if (value->type != CSS_MQ_VALUE_TYPE_DIM) {
		return false;
	}

	if (value->data.dim.unit != UNIT_PX) {
		v = css_unit_len2px_mq(unit_ctx,
				value->data.dim.len,
				css__to_css_unit(value->data.dim.unit));
	} else {
		v = value->data.dim.len;
	}

compare:
	switch (op) {
	case CSS_MQ_FEATURE_OP_LT:  return client_len <  v;
	case CSS_MQ_FEATURE_OP_LTE: return client_len <= v;
	case CSS_MQ_FEATURE_OP_EQ:  return client_len == v;
	case CSS_MQ_FEATURE_OP_GTE: return client_len >= v;
	case CSS_MQ_FEATURE_OP_GT:  return client_len >  v;
	default:
		return false;
	}
}

static inline bool mq_match_feature_range_num_op1(
		css_mq_feature_op op,
		const css_mq_value *value,
		const css_fixed client_value)
{
	css_fixed v;

	if (value->type != CSS_MQ_VALUE_TYPE_NUM) {
		return false;
	}

	v = value->data.num_or_ratio;

	switch (op) {
	case CSS_MQ_FEATURE_OP_BOOL: return false;
	case CSS_MQ_FEATURE_OP_LT:   return v <  client_value;
	case CSS_MQ_FEATURE_OP_LTE:  return v <= client_value;
	case CSS_MQ_FEATURE_OP_EQ:   return v == client_value;
	case CSS_MQ_FEATURE_OP_GTE:  return v >= client_value;
	case CSS_MQ_FEATURE_OP_GT:   return v >  client_value;
	default:
		return false;
	}
}

static inline bool mq_match_feature_range_num_op2(
		css_mq_feature_op op,
		const css_mq_value *value,
		const css_fixed client_value)
{
	css_fixed v;

	if (op == CSS_MQ_FEATURE_OP_UNUSED) {
		return true;
	}
	if (value->type != CSS_MQ_VALUE_TYPE_NUM) {
		return false;
	}

	v = value->data.num_or_ratio;

	switch (op) {
	case CSS_MQ_FEATURE_OP_LT:  return client_value <  v;
	case CSS_MQ_FEATURE_OP_LTE: return client_value <= v;
	case CSS_MQ_FEATURE_OP_EQ:  return client_value == v;
	case CSS_MQ_FEATURE_OP_GTE: return client_value >= v;
	case CSS_MQ_FEATURE_OP_GT:  return client_value >  v;
	default:
		return false;
	}
}

static inline bool mq_match_feature_eq_ident_op1(
		css_mq_feature_op op,
		const css_mq_value *value,
		const lwc_string *client_value)
{
	bool is_match;

	if (value->type != CSS_MQ_VALUE_TYPE_IDENT) {
		return false;
	}

	if (value->data.ident == NULL || client_value == NULL) {
		return false;
	}

	switch (op) {
	case CSS_MQ_FEATURE_OP_EQ:
		return (lwc_string_isequal(value->data.ident,
				client_value, &is_match) == lwc_error_ok) &&
				is_match;
	default:
		return false;
	}
}

/**
 * Match media query features.
 *
 * \param[in] feat      Condition to match.
 * \param[in] unit_ctx  Current unit conversion context.
 * \param[in] media     Current media spec, to check against feat.
 * \return true if condition matches, otherwise false.
 */
static inline bool mq_match_feature(
		const css_mq_feature *feat,
		const css_unit_ctx *unit_ctx,
		const css_media *media,
		const css_select_strings *str)
{
	bool match;

	/* TODO: Use interned string for comparison. */
	if (lwc_string_isequal(feat->name,
			str->width, &match) == lwc_error_ok &&
			match == true) {
		if (!mq_match_feature_range_length_op1(feat->op, &feat->value,
					media->width, unit_ctx)) {
			return false;
		}
		return mq_match_feature_range_length_op2(feat->op2,
				&feat->value2, media->width, unit_ctx);

	} else if (lwc_string_isequal(feat->name,
			str->height, &match) == lwc_error_ok &&
			match == true) {
		if (!mq_match_feature_range_length_op1(feat->op, &feat->value,
				media->height, unit_ctx)) {
			return false;
		}

		return mq_match_feature_range_length_op2(feat->op2,
				&feat->value2, media->height, unit_ctx);

	} else if (lwc_string_isequal(feat->name,
			str->prefers_color_scheme, &match) == lwc_error_ok &&
			match == true) {
		if (mq_match_feature_eq_ident_op1(feat->op, &feat->value,
				media->prefers_color_scheme) ||
		    feat->op == CSS_MQ_FEATURE_OP_BOOL) {
			return true;
		}

		return false;

	} else if (lwc_string_isequal(feat->name,
			str->color, &match) == lwc_error_ok &&
			match == true) {
		/* Bits per colour component.  We always render in colour;
		 * report 8, per typical truecolor output.  min-/max- prefixes
		 * arrive here already rewritten by the parser: the name is
		 * plain "color" with OP_LTE (min-) or OP_GTE (max-), value
		 * on the left of the comparison. */
		const css_fixed client_color = INTTOFIX(8);

		if (feat->op == CSS_MQ_FEATURE_OP_BOOL) {
			/* `(color)` -- true iff colour device: 8 > 0 */
			return true;
		}

		if (!mq_match_feature_range_num_op1(feat->op, &feat->value,
				client_color)) {
			return false;
		}

		return mq_match_feature_range_num_op2(feat->op2,
				&feat->value2, client_color);
	}

	if (lwc_string_isequal(feat->name,
			str->monochrome, &match) == lwc_error_ok &&
			match == true) {
		/* Bits per pixel of a monochrome frame buffer; a colour
		 * device reports 0, and `(monochrome)` (bool form) is
		 * false on one. */
		const css_fixed client_mono = INTTOFIX(0);

		if (feat->op == CSS_MQ_FEATURE_OP_BOOL) {
			return false;
		}

		if (!mq_match_feature_range_num_op1(feat->op, &feat->value,
				client_mono)) {
			return false;
		}

		return mq_match_feature_range_num_op2(feat->op2,
				&feat->value2, client_mono);
	}

	/* We are a mouse-driven UA: a fine pointer that can hover. Unknown,
	 * these never matched, and open.spotify.com gives its card Play button
	 * `pointer-events:none` until `@media (pointer:fine){... :hover
	 * {pointer-events:auto}}` -- the button showed on hover and every click
	 * went through it to the card. `coarse`/`none` stay false, so touch
	 * branches keep out (bbc.com/sport's `(pointer:coarse)` scrollbar). */
	if ((lwc_string_isequal(feat->name, str->pointer,
			&match) == lwc_error_ok && match) ||
	    (lwc_string_isequal(feat->name, str->any_pointer,
			&match) == lwc_error_ok && match)) {
		return feat->op == CSS_MQ_FEATURE_OP_BOOL ||
			(feat->op == CSS_MQ_FEATURE_OP_EQ &&
			 feat->value.type == CSS_MQ_VALUE_TYPE_IDENT &&
			 lwc_string_caseless_isequal(feat->value.data.ident,
				str->fine, &match) == lwc_error_ok && match);
	}

	if ((lwc_string_isequal(feat->name, str->hover,
			&match) == lwc_error_ok && match) ||
	    (lwc_string_isequal(feat->name, str->any_hover,
			&match) == lwc_error_ok && match)) {
		return feat->op == CSS_MQ_FEATURE_OP_BOOL ||
			(feat->op == CSS_MQ_FEATURE_OP_EQ &&
			 feat->value.type == CSS_MQ_VALUE_TYPE_IDENT &&
			 lwc_string_caseless_isequal(feat->value.data.ident,
				str->hover, &match) == lwc_error_ok && match);
	}

	return false;
}

/**
 * Match media query conditions.
 *
 * \param[in] cond      Condition to match.
 * \param[in] unit_ctx  Current unit conversion context.
 * \param[in] media     Current media spec, to check against cond.
 * \return true if condition matches, otherwise false.
 */
static inline bool mq_match_condition(
		const css_mq_cond *cond,
		const css_unit_ctx *unit_ctx,
		const css_media *media,
		const css_select_strings *str)
{
	bool matched = !cond->op;

	for (uint32_t i = 0; i < cond->nparts; i++) {
		bool part_matched;
		if (cond->parts[i]->type == CSS_MQ_FEATURE) {
			part_matched = mq_match_feature(
					cond->parts[i]->data.feat,
					unit_ctx, media, str);
		} else {
			assert(cond->parts[i]->type == CSS_MQ_COND);
			part_matched = mq_match_condition(
					cond->parts[i]->data.cond,
					unit_ctx, media, str);
		}

		if (cond->op) {
			/* OR */
			matched |= part_matched;
			if (matched) {
				break; /* Short-circuit */
			}
		} else {
			/* AND */
			matched &= part_matched;
			if (!matched) {
				break; /* Short-circuit */
			}
		}
	}

	return matched != cond->negate;
}

/**
 * Test whether media query list matches current media.
 *
 * If anything in the list matches, the list matches.  If none match
 * it doesn't match.
 *
 * \param[in] m         Media query list.
 * \param[in] unit_ctx  Current unit conversion context.
 * \param[in] media     Current media spec, to check against m.
 * \return true if media query list matches media
 */
/* Is every feature in this condition one we can evaluate? A query naming
 * an UNKNOWN feature is malformed per MQ3 and never matches, even under
 * `not` -- while a KNOWN feature that evaluates false DOES match under
 * `not` (Acid3 test 46: `not all and (bogus)` must not match, but
 * `not all and (min-monochrome: 1)` must). */
static inline bool mq_condition_known(
		const css_mq_cond *cond,
		const css_select_strings *str)
{
	uint32_t i;

	for (i = 0; i < cond->nparts; i++) {
		if (cond->parts[i]->type == CSS_MQ_FEATURE) {
			const css_mq_feature *feat = cond->parts[i]->data.feat;
			bool match = false;

			if ((lwc_string_isequal(feat->name, str->width,
					&match) == lwc_error_ok && match) ||
			    (lwc_string_isequal(feat->name, str->height,
					&match) == lwc_error_ok && match) ||
			    (lwc_string_isequal(feat->name,
					str->prefers_color_scheme,
					&match) == lwc_error_ok && match) ||
			    (lwc_string_isequal(feat->name, str->color,
					&match) == lwc_error_ok && match) ||
			    (lwc_string_isequal(feat->name, str->monochrome,
					&match) == lwc_error_ok && match) ||
			    (lwc_string_isequal(feat->name, str->pointer,
					&match) == lwc_error_ok && match) ||
			    (lwc_string_isequal(feat->name, str->any_pointer,
					&match) == lwc_error_ok && match) ||
			    (lwc_string_isequal(feat->name, str->hover,
					&match) == lwc_error_ok && match) ||
			    (lwc_string_isequal(feat->name, str->any_hover,
					&match) == lwc_error_ok && match))
				continue;
			return false;
		} else {
			if (!mq_condition_known(cond->parts[i]->data.cond,
					str))
				return false;
		}
	}

	return true;
}

static inline bool mq__list_match(
		const css_mq_query *m,
		const css_unit_ctx *unit_ctx,
		const css_media *media,
		const css_select_strings *str)
{
	/* "An empty media query list evaluates to true" (MQ4 2.1). This is
	 * not a curiosity: stitches -- the CSS-in-JS runtime behind the
	 * Washington Post design system -- emits every single component rule
	 * inside a prelude-less `@media{...}` group, so treating the empty
	 * list as "no match" silently unstyles a whole site. It is also what
	 * a bare `@import url(x.css);` means. */
	if (m == NULL)
		return true;

	for (; m != NULL; m = m->next) {
		bool result;

		/* A member with an unevaluable feature never matches. */
		if (m->cond != NULL && !mq_condition_known(m->cond, str))
			continue;

		result = !!(m->type & media->type) &&
			 (m->cond == NULL ||
			  mq_match_condition(m->cond, unit_ctx, media, str));

		/* `not` negates the whole query's result. */
		if (m->negate_type)
			result = !result;

		if (result) {
			/* We have a match, no need to look further. */
			return true;
		}
	}

	return false;
}

/**
 * Test whether the rule applies for current media.
 *
 * \param rule      Rule to test
 * \param unit_ctx  Current unit conversion context.
 * \param media     Current media spec
 * \return true iff chain's rule applies for media
 */
static inline bool mq_rule_good_for_media(
		const css_rule *rule,
		const css_unit_ctx *unit_ctx,
		const css_media *media,
		const css_select_strings *str)
{
	bool applies = true;
	const css_rule *ancestor = rule;

	while (ancestor != NULL) {
		const css_rule_media *m = (const css_rule_media *) ancestor;

		if (ancestor->type == CSS_RULE_MEDIA) {
			applies = mq__list_match(m->media,
					unit_ctx, media, str);
			if (applies == false) {
				break;
			}
		} else if (ancestor->type == CSS_RULE_SUPPORTS) {
			/* Evaluated once at parse time; a rule whose
			 * condition failed keeps no children, so this is
			 * belt and braces. */
			if (((const css_rule_supports *) ancestor)->matched ==
					false) {
				applies = false;
				break;
			}
		}

		if (ancestor->ptype != CSS_RULE_PARENT_STYLESHEET) {
			ancestor = ancestor->parent;
		} else {
			ancestor = NULL;
		}
	}

	return applies;
}

#endif

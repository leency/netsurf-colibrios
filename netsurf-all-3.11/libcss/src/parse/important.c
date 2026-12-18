/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2009 John-Mark Bell <jmb@netsurf-browser.org>
 */

#include <assert.h>

#include <libcss/computed.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "customprop.h"
#include "parse/important.h"

/**
 * Parse !important
 *
 * \param c       Parsing context
 * \param vector  Vector of tokens to process
 * \param ctx     Pointer to vector iteration context
 * \param result  Pointer to location to receive result
 * \return CSS_OK on success,
 *         CSS_INVALID if "S* ! S* important" is not at the start of the vector
 *
 * Post condition: \a *ctx is updated with the next token to process
 *                 If the input is invalid, then \a *ctx remains unchanged.
 */
css_error css__parse_important(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		uint8_t *result)
{
	int32_t orig_ctx = *ctx;
	bool match = false;
	const css_token *token;

	consumeWhitespace(vector, ctx);

	token = parserutils_vector_iterate(vector, ctx);
	if (token != NULL && tokenIsChar(token, '!')) {
		consumeWhitespace(vector, ctx);

		token = parserutils_vector_iterate(vector, ctx);
		if (token == NULL || token->type != CSS_TOKEN_IDENT) {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}

		if (lwc_string_caseless_isequal(token->idata, c->strings[IMPORTANT],
				&match) == lwc_error_ok && match) {
			*result |= FLAG_IMPORTANT;
		} else {
			*ctx = orig_ctx;
			return CSS_INVALID;
		}
	} else if (token != NULL) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	return CSS_OK;
}

/**
 * Make a style important
 *
 * \param style  The style to modify
 */
void css__make_style_important(css_style *style)
{
	css_code_t *bytecode = style->bytecode;
	uint32_t length = style->used;
	uint32_t offset = 0;

	while (offset < length) {
		opcode_t op;
		uint8_t flags;
		uint32_t value;
		css_code_t opv = bytecode[offset];

		/* Extract opv components, setting important flag */
		op = getOpcode(opv);
		flags = getFlags(opv) | FLAG_IMPORTANT;
		value = getValue(opv);

		/* Write OPV back to bytecode */
		bytecode[offset] = buildOPV(op, flags, value);

		offset++;

		/* Advance past any property-specific data */
		if (hasFlagValue(opv) == false) {
			switch ((uint32_t) op) {
			case CSS_PROP_AZIMUTH:
				if ((value & ~AZIMUTH_BEHIND) == AZIMUTH_ANGLE)
					offset += 2; /* length + units */
				break;

			case CSS_PROP_BORDER_TOP_COLOR:
			case CSS_PROP_BORDER_RIGHT_COLOR:
			case CSS_PROP_BORDER_BOTTOM_COLOR:
			case CSS_PROP_BORDER_LEFT_COLOR:
			case CSS_PROP_BORDER_BLOCK_START_COLOR:
			case CSS_PROP_BORDER_BLOCK_END_COLOR:
			case CSS_PROP_BORDER_INLINE_START_COLOR:
			case CSS_PROP_BORDER_INLINE_END_COLOR:
			case CSS_PROP_BACKGROUND_COLOR:
			case CSS_PROP_COLUMN_RULE_COLOR:
			case CSS_PROP_TEXT_DECORATION_COLOR:
			case CSS_PROP_ACCENT_COLOR:
				assert(BACKGROUND_COLOR_SET ==
				       (enum op_background_color)BORDER_COLOR_SET);
				assert(BACKGROUND_COLOR_SET ==
				       (enum op_background_color)COLUMN_RULE_COLOR_SET);
				assert(BACKGROUND_COLOR_SET ==
				       (enum op_background_color)
						TEXT_DECORATION_COLOR_SET);
				assert(BACKGROUND_COLOR_SET ==
				       (enum op_background_color)
						ACCENT_COLOR_SET);

				if (value == BACKGROUND_COLOR_SET)
					offset++; /* colour */
				break;

			case CSS_PROP_BACKGROUND_IMAGE:
			case CSS_PROP_CUE_AFTER:
			case CSS_PROP_CUE_BEFORE:
			case CSS_PROP_LIST_STYLE_IMAGE:
			case CSS_PROP_MASK_IMAGE:
				assert(BACKGROUND_IMAGE_URI ==
				       (enum op_background_image)MASK_IMAGE_URI);
				assert(BACKGROUND_IMAGE_URI ==
				       (enum op_background_image)CUE_AFTER_URI);
				assert(BACKGROUND_IMAGE_URI ==
				       (enum op_background_image)CUE_BEFORE_URI);
				assert(BACKGROUND_IMAGE_URI ==
				       (enum op_background_image)LIST_STYLE_IMAGE_URI);

				if (value == BACKGROUND_IMAGE_URI)
					offset++; /* string table entry */
				break;

			case CSS_PROP_BACKGROUND_POSITION:
			case CSS_PROP_TRANSFORM_ORIGIN:
			case CSS_PROP_OBJECT_POSITION:
				if ((value & 0xf0) == BACKGROUND_POSITION_HORZ_SET)
					offset += 2; /* length + units */

				if ((value & 0x0f) == BACKGROUND_POSITION_VERT_SET)
					offset += 2; /* length + units */
				break;

			case CSS_PROP_BACKGROUND_SIZE:
				if (value == BACKGROUND_SIZE_DIMS)
					offset += 4; /* two lengths + units */
				break;

			case CSS_PROP_BORDER_SPACING:
				if (value == BORDER_SPACING_SET)
					offset += 4; /* two length + units */
				break;

			case CSS_PROP_BOX_SHADOW:
				if (value == BOX_SHADOW_SET)
					offset += 1; /* interned index */
				break;

			case CSS_PROP_BORDER_IMAGE:
				if (value == BORDER_IMAGE_GRADIENT)
					offset += 1; /* interned index */
				break;

			case CSS_PROP_ASPECT_RATIO:
				if (value == ASPECT_RATIO_SET)
					offset += 2; /* two numbers */
				break;

			case CSS_PROP_BORDER_TOP_WIDTH:
			case CSS_PROP_BORDER_RIGHT_WIDTH:
			case CSS_PROP_BORDER_BOTTOM_WIDTH:
			case CSS_PROP_BORDER_LEFT_WIDTH:
			case CSS_PROP_BORDER_BLOCK_START_WIDTH:
			case CSS_PROP_BORDER_BLOCK_END_WIDTH:
			case CSS_PROP_BORDER_INLINE_START_WIDTH:
			case CSS_PROP_BORDER_INLINE_END_WIDTH:
			case CSS_PROP_OUTLINE_WIDTH:
			case CSS_PROP_COLUMN_RULE_WIDTH:
				assert(BORDER_WIDTH_SET ==
				       (enum op_border_width)OUTLINE_WIDTH_SET);
				assert(BORDER_WIDTH_SET ==
				       (enum op_border_width)COLUMN_RULE_WIDTH_SET);

				if (value == BORDER_WIDTH_SET)
					offset += 2; /* length + units */
				break;

			case CSS_PROP_MARGIN_TOP:
			case CSS_PROP_MARGIN_RIGHT:
			case CSS_PROP_MARGIN_BOTTOM:
			case CSS_PROP_MARGIN_LEFT:
			case CSS_PROP_BOTTOM:
			case CSS_PROP_LEFT:
			case CSS_PROP_RIGHT:
			case CSS_PROP_TOP:
			case CSS_PROP_COLUMN_WIDTH:
			case CSS_PROP_COLUMN_GAP:
			case CSS_PROP_ROW_GAP:
			/* CSS Logical 1: same bytecode as their physical twins. */
			case CSS_PROP_MARGIN_BLOCK_START:
			case CSS_PROP_MARGIN_BLOCK_END:
			case CSS_PROP_MARGIN_INLINE_START:
			case CSS_PROP_MARGIN_INLINE_END:
			case CSS_PROP_INSET_BLOCK_START:
			case CSS_PROP_INSET_BLOCK_END:
			case CSS_PROP_INSET_INLINE_START:
			case CSS_PROP_INSET_INLINE_END:
				assert(BOTTOM_SET == (enum op_bottom)LEFT_SET);
				assert(BOTTOM_SET == (enum op_bottom)RIGHT_SET);
				assert(BOTTOM_SET == (enum op_bottom)TOP_SET);
				assert(BOTTOM_SET == (enum op_bottom)HEIGHT_SET);
				assert(BOTTOM_SET == (enum op_bottom)MARGIN_SET);
				assert(BOTTOM_SET == (enum op_bottom)WIDTH_SET);
				assert(BOTTOM_SET == (enum op_bottom)COLUMN_WIDTH_SET);
				assert(BOTTOM_SET == (enum op_bottom)COLUMN_GAP_SET);
				assert(BOTTOM_SET == (enum op_bottom)ROW_GAP_SET);

				if (value == BOTTOM_SET)
					offset += 2; /* length + units */
				break;

			/* The box sizes, physical and flow-relative: SET and
			 * fit-content(<length>) both carry a length + unit. */
			case CSS_PROP_HEIGHT:
			case CSS_PROP_WIDTH:
			case CSS_PROP_MIN_HEIGHT:
			case CSS_PROP_MIN_WIDTH:
			case CSS_PROP_MAX_HEIGHT:
			case CSS_PROP_MAX_WIDTH:
			case CSS_PROP_BLOCK_SIZE:
			case CSS_PROP_INLINE_SIZE:
			case CSS_PROP_MIN_BLOCK_SIZE:
			case CSS_PROP_MIN_INLINE_SIZE:
			case CSS_PROP_MAX_BLOCK_SIZE:
			case CSS_PROP_MAX_INLINE_SIZE:
				assert(WIDTH_SET == (enum op_width)HEIGHT_SET);
				assert(WIDTH_SET == (enum op_width)MIN_WIDTH_SET);
				assert(WIDTH_SET == (enum op_width)MAX_HEIGHT_SET);
				assert(WIDTH_FIT_CONTENT_LEN ==
				       (enum op_width)HEIGHT_FIT_CONTENT_LEN);
				assert(WIDTH_FIT_CONTENT_LEN ==
				       (enum op_width)MIN_WIDTH_FIT_CONTENT_LEN);
				assert(WIDTH_FIT_CONTENT_LEN ==
				       (enum op_width)MAX_HEIGHT_FIT_CONTENT_LEN);

				if (value == WIDTH_SET ||
						value == WIDTH_FIT_CONTENT_LEN)
					offset += 2; /* length + units */
				break;

			/* Corner radii: always two lengths + units. This case was
			 * missing, so `border-radius: 4px !important` re-read its
			 * own lengths as opcodes and corrupted the rest of the
			 * block. */
			case CSS_PROP_BORDER_TOP_LEFT_RADIUS:
			case CSS_PROP_BORDER_TOP_RIGHT_RADIUS:
			case CSS_PROP_BORDER_BOTTOM_RIGHT_RADIUS:
			case CSS_PROP_BORDER_BOTTOM_LEFT_RADIUS:
			case CSS_PROP_BORDER_START_START_RADIUS:
			case CSS_PROP_BORDER_START_END_RADIUS:
			case CSS_PROP_BORDER_END_START_RADIUS:
			case CSS_PROP_BORDER_END_END_RADIUS:
				offset += 4; /* two lengths + units */
				break;

			case CSS_PROP_CLIP:
				if ((value & CLIP_SHAPE_MASK) == CLIP_SHAPE_RECT) {
					if ((value & CLIP_RECT_TOP_AUTO) == 0)
						offset += 2; /* length + units */

					if ((value & CLIP_RECT_RIGHT_AUTO) == 0)
						offset += 2; /* length + units */

					if ((value & CLIP_RECT_BOTTOM_AUTO) == 0)
						offset += 2; /* length + units */

					if ((value & CLIP_RECT_LEFT_AUTO) == 0)
						offset += 2; /* length + units */

				}
				break;

			case CSS_PROP_COLOR:
				if (value == COLOR_SET)
					offset++; /* colour */
				break;

			case CSS_PROP_COLUMN_COUNT:
				if (value == COLUMN_COUNT_SET)
					offset++; /* colour */
				break;

			case CSS_PROP_CONTENT:
				while (value != CONTENT_NORMAL &&
						value != CONTENT_NONE) {
					switch (value & 0xff) {
					case CONTENT_COUNTER:
					case CONTENT_URI:
					case CONTENT_ATTR:
					case CONTENT_STRING:
						offset++; /* string table entry */
						break;

					case CONTENT_COUNTERS:
						offset+=2; /* two string entries */
						break;

					case CONTENT_OPEN_QUOTE:
					case CONTENT_CLOSE_QUOTE:
					case CONTENT_NO_OPEN_QUOTE:
					case CONTENT_NO_CLOSE_QUOTE:
						break;
					}

					value = bytecode[offset];
				        offset++;
				}
				break;

			case CSS_PROP_GRID_ROW_START:
			case CSS_PROP_GRID_ROW_END:
			case CSS_PROP_GRID_COLUMN_START:
			case CSS_PROP_GRID_COLUMN_END:
				/* A line number, a string number for a named line,
				 * or both -- `grid-row-start: C 2`. Missing this
				 * left the operands to be read as the next
				 * declaration's opcode, so one `!important` grid
				 * placement corrupted every rule after it. */
				switch (value) {
				case GRID_ROW_START_SET:
				case GRID_ROW_START_SPAN:
				case GRID_ROW_START_NAME:
					offset++;
					break;
				case GRID_ROW_START_NAME_SET:
				case GRID_ROW_START_SPAN_NAME:
					offset += 2;
					break;
				}
				break;

			case CSS_PROP_GRID_TEMPLATE_COLUMNS:
			case CSS_PROP_GRID_TEMPLATE_ROWS:
			case CSS_PROP_GRID_AUTO_COLUMNS:
			case CSS_PROP_GRID_AUTO_ROWS:
				/* Track records: a head word encoding
				 * min/max breadth types, LENGTH breadths
				 * carry (value, unit) pairs and FR breadths
				 * one value word; zero head terminates. */
				if (value == GRID_TEMPLATE_SET) {
					uint32_t head = bytecode[offset];

					offset++;
					while (head != 0) {
						uint8_t mint = head & 0xff;
						uint8_t maxt =
							(head >> 8) & 0xff;

						if (mint ==
							CSS_GRID_TRACK_LENGTH)
							offset += 2;
						else if (mint ==
							CSS_GRID_TRACK_FR)
							offset++;
						if (maxt ==
							CSS_GRID_TRACK_LENGTH)
							offset += 2;
						else if (maxt ==
							CSS_GRID_TRACK_FR)
							offset++;

						head = bytecode[offset];
						offset++;
					}
				}
				break;

			case CSS_PROP_TRANSFORM:
				/* Function list: a type word, an argument
				 * count, then that many (value, unit) pairs,
				 * ending at a CSS_TRANSFORM_FN_END type. */
				if (value == TRANSFORM_SET) {
					uint32_t type = bytecode[offset];

					offset++;
					while (type != CSS_TRANSFORM_FN_END) {
						uint32_t n = bytecode[offset];

						offset++;
						offset += n * 2;
						type = bytecode[offset];
						offset++;
					}
				}
				break;

			case CSS_PROP_ANIMATION_NAME:
				/* Item count, then a (tag, string) pair per
				 * item. */
				if (value == ANIMATION_NAME_SET) {
					uint32_t n = bytecode[offset];

					offset++;
					offset += n * 2;
				}
				break;

			case CSS_PROP_ANIMATION_DIRECTION:
			case CSS_PROP_ANIMATION_FILL_MODE:
			case CSS_PROP_ANIMATION_PLAY_STATE:
			case CSS_PROP_ANIMATION_ITERATION_COUNT:
				/* Item count, then one word per item. The
				 * four share an OPV value, so one case does
				 * for all of them. */
				assert(ANIMATION_DIRECTION_SET ==
				       (enum op_animation_direction)
						ANIMATION_FILL_MODE_SET);
				assert(ANIMATION_DIRECTION_SET ==
				       (enum op_animation_direction)
						ANIMATION_PLAY_STATE_SET);
				assert(ANIMATION_DIRECTION_SET ==
				       (enum op_animation_direction)
						ANIMATION_ITERATION_COUNT_SET);

				if (value == ANIMATION_DIRECTION_SET) {
					offset += bytecode[offset] + 1;
				}
				break;

			case CSS_PROP_BACKGROUND_LAYERS:
				/* The declaration's field mask, the layer
				 * count, then one record per layer: a field
				 * mask followed by only the words its bits
				 * name. Mirrors enum op_background_layers and
				 * the cascade's reader. */
				if (value == BACKGROUND_LAYERS_SET) {
					uint32_t n;
					uint32_t i;

					offset++;	/* field mask */
					n = bytecode[offset];
					offset++;
					for (i = 0; i < n; i++) {
						uint32_t set = bytecode[offset];

						offset++;
						if (set & CSS_BG_LAYER_IMAGE) {
							uint32_t v =
								bytecode[offset];
							offset++;
							/* A string number, or
							 * the interned index of
							 * a var()-built
							 * gradient. Skipping
							 * only the former left
							 * the walk a word short
							 * and every later
							 * declaration in the
							 * block mis-flagged. */
							if (v == BACKGROUND_IMAGE_URI ||
							    v == BACKGROUND_IMAGE_GRADIENT)
								offset++;
						}
						if (set & CSS_BG_LAYER_POSITION) {
							uint32_t v =
								bytecode[offset];
							offset++;
							if ((v & 0xf0) ==
							    BACKGROUND_POSITION_HORZ_SET)
								offset += 2;
							if ((v & 0x0f) ==
							    BACKGROUND_POSITION_VERT_SET)
								offset += 2;
						}
						if (set & CSS_BG_LAYER_SIZE) {
							uint32_t v =
								bytecode[offset];
							offset++;
							if (v == BACKGROUND_SIZE_DIMS)
								offset += 4;
						}
						if (set & CSS_BG_LAYER_REPEAT)
							offset++;
						if (set & CSS_BG_LAYER_ATTACHMENT)
							offset++;
						if (set & CSS_BG_LAYER_CLIP)
							offset++;
					}
				}
				break;

			case CSS_PROP_COUNTER_INCREMENT:
			case CSS_PROP_COUNTER_RESET:
				assert(COUNTER_INCREMENT_NONE ==
				       (enum op_counter_increment)COUNTER_RESET_NONE);

				while (value != COUNTER_INCREMENT_NONE) {
					offset+=2; /* string + integer */

					value = bytecode[offset];
				        offset++;
				}
				break;

			case CSS_PROP_CURSOR:
				while (value == CURSOR_URI) {
					offset++; /* string table entry */

					value = bytecode[offset];
				        offset++;
				}
				break;

			case CSS_PROP_ELEVATION:
				if (value == ELEVATION_ANGLE)
					offset += 2; /* length + units */
				break;

			case CSS_PROP_FLEX_BASIS:
				if (value == FLEX_BASIS_SET ||
				    value == FLEX_BASIS_FIT_CONTENT_LEN)
					offset += 2; /* length + units */
				break;

			case CSS_PROP_FLEX_GROW:
				if (value == FLEX_GROW_SET)
					offset++; /* value */
				break;

			case CSS_PROP_FLEX_SHRINK:
				if (value == FLEX_SHRINK_SET)
					offset++; /* value */
				break;

			case CSS_PROP_FONT_FAMILY:
				while (value != FONT_FAMILY_END) {
					switch (value) {
					case FONT_FAMILY_STRING:
					case FONT_FAMILY_IDENT_LIST:
						offset++; /* string table entry */
						break;
					}

					value = bytecode[offset];
				        offset++;
				}
				break;

			case CSS_PROP_FONT_SIZE:
				if (value == FONT_SIZE_DIMENSION)
					offset += 2; /* length + units */
				break;

			case CSS_PROP_TEXT_DECORATION_THICKNESS:
				if (value == TEXT_DECORATION_THICKNESS_SET)
					offset += 2; /* length + units */
				break;

			case CSS_PROP_LETTER_SPACING:
			case CSS_PROP_WORD_SPACING:
				assert(LETTER_SPACING_SET ==
				       (enum op_letter_spacing)WORD_SPACING_SET);

				if (value == LETTER_SPACING_SET)
					offset += 2; /* length + units */
				break;

			case CSS_PROP_LINE_HEIGHT:
				switch (value) {
				case LINE_HEIGHT_NUMBER:
					offset++; /* value */
					break;

				case LINE_HEIGHT_DIMENSION:
					offset += 2; /* length + units */
					break;
				}
				break;

			case CSS_PROP_PADDING_TOP:
			case CSS_PROP_PADDING_RIGHT:
			case CSS_PROP_PADDING_BOTTOM:
			case CSS_PROP_PADDING_LEFT:
			case CSS_PROP_PADDING_BLOCK_START:
			case CSS_PROP_PADDING_BLOCK_END:
			case CSS_PROP_PADDING_INLINE_START:
			case CSS_PROP_PADDING_INLINE_END:
			case CSS_PROP_PAUSE_AFTER:
			case CSS_PROP_PAUSE_BEFORE:
			case CSS_PROP_TEXT_INDENT:
				assert(MIN_HEIGHT_SET == (enum op_min_height)PADDING_SET);
				assert(MIN_HEIGHT_SET == (enum op_min_height)PAUSE_AFTER_SET);
				assert(MIN_HEIGHT_SET == (enum op_min_height)PAUSE_BEFORE_SET);
				assert(MIN_HEIGHT_SET == (enum op_min_height)TEXT_INDENT_SET);

				if (value == MIN_HEIGHT_SET)
					offset += 2; /* length + units */
				break;

			case CSS_PROP_OPACITY:
				if (value == OPACITY_SET)
					offset++; /* value */
				break;

			case CSS_PROP_FILL_OPACITY:
				if (value == FILL_OPACITY_SET)
					offset++; /* value */
				break;

			case CSS_PROP_STROKE_OPACITY:
				if (value == STROKE_OPACITY_SET)
					offset++; /* value */
				break;

			case CSS_PROP_ORDER:
				if (value == ORDER_SET)
					offset++; /* value */
				break;

			case CSS_PROP_LINE_CLAMP:
				if (value == LINE_CLAMP_SET)
					offset++; /* value */
				break;

			case CSS_PROP_TRANSITION_DURATION:
				if (value == TRANSITION_DURATION_SET)
					offset++; /* milliseconds */
				break;


			case CSS_PROP_ORPHANS:
			case CSS_PROP_PITCH_RANGE:
			case CSS_PROP_RICHNESS:
			case CSS_PROP_STRESS:
			case CSS_PROP_WIDOWS:
				assert(ORPHANS_SET == (enum op_orphans)PITCH_RANGE_SET);
				assert(ORPHANS_SET == (enum op_orphans)RICHNESS_SET);
				assert(ORPHANS_SET == (enum op_orphans)STRESS_SET);
				assert(ORPHANS_SET == (enum op_orphans)WIDOWS_SET);

				if (value == ORPHANS_SET)
					offset++; /* value */
				break;

			case CSS_PROP_OUTLINE_COLOR:
				if (value == OUTLINE_COLOR_SET)
					offset++; /* color */
				break;

			case CSS_PROP_PITCH:
				if (value == PITCH_FREQUENCY)
					offset += 2; /* length + units */
				break;

			case CSS_PROP_PLAY_DURING:
				if (value & PLAY_DURING_URI)
					offset++; /* string table entry */
				break;

			case CSS_PROP_QUOTES:
				while (value != QUOTES_NONE) {
					offset += 2; /* two string table entries */

					value = bytecode[offset];
				        offset++;
				}
				break;

			case CSS_PROP_SPEECH_RATE:
				if (value == SPEECH_RATE_SET)
					offset++; /* rate */
				break;

			case CSS_PROP_VERTICAL_ALIGN:
				if (value == VERTICAL_ALIGN_SET)
					offset += 2; /* length + units */
				break;

			case CSS_PROP_VOICE_FAMILY:
				while (value != VOICE_FAMILY_END) {
					switch (value) {
					case VOICE_FAMILY_STRING:
					case VOICE_FAMILY_IDENT_LIST:
						offset++; /* string table entry */
						break;
					}

					value = bytecode[offset];
				        offset++;
				}
				break;

			case CSS_PROP_VOLUME:
				switch (value) {
				case VOLUME_NUMBER:
					offset++; /* value */
					break;

				case VOLUME_DIMENSION:
					offset += 2; /* value + units */
					break;
				}
				break;

			case CSS_PROP_Z_INDEX:
				if (value == Z_INDEX_SET)
					offset++; /* z index */
				break;

			case CSS_PROP_CUSTOM_DEF:
			case CSS_PROP_PENDING:
				offset++; /* retained value index */
				break;

			/* CSS Fonts 3/4 (parse/properties/fonts.c). */
			case CSS_PROP_FONT_SIZE_ADJUST:
				if ((value & FONT_SIZE_ADJUST_SET) &&
				    (value & FONT_SIZE_ADJUST_FROM_FONT) == 0)
					offset++; /* number */
				break;

			case CSS_PROP_FONT_VARIANT_LIGATURES:
			case CSS_PROP_FONT_VARIANT_NUMERIC:
			case CSS_PROP_FONT_VARIANT_EAST_ASIAN:
				break; /* all in the value */

			case CSS_PROP_FONT_VARIANT_ALTERNATES:
				if (value == FONT_VARIANT_ALTERNATES_SET) {
					uint32_t n, i;

					offset++; /* flags */
					n = bytecode[offset++];
					for (i = 0; i < n; i++) {
						uint32_t count;

						offset++; /* kind */
						count = bytecode[offset++];
						offset += count;
					}
				}
				break;

			case CSS_PROP_FONT_FEATURE_SETTINGS:
			case CSS_PROP_FONT_VARIATION_SETTINGS:
				if (value == FONT_SETTINGS_SET) {
					uint32_t n = bytecode[offset++];

					offset += 2 * n;
				}
				break;

			case CSS_PROP_FONT_LANGUAGE_OVERRIDE:
				if (value == FONT_LANGUAGE_OVERRIDE_SET)
					offset++; /* string */
				break;

			case CSS_PROP_FONT_PALETTE:
				if (value == FONT_PALETTE_SET)
					offset++; /* string */
				break;

			/* CSS Masking 1 lists: count, then the items in the
			 * background-layer field encodings (see mask.c). */
			case CSS_PROP_MASK_IMAGES:
				if (value == MASK_LIST_SET) {
					uint32_t n = bytecode[offset++], i;

					for (i = 0; i < n; i++) {
						uint32_t v = bytecode[offset++];

						if (v == BACKGROUND_IMAGE_URI ||
						    v == BACKGROUND_IMAGE_GRADIENT)
							offset++;
					}
				}
				break;

			case CSS_PROP_MASK_POSITION:
				if (value == MASK_LIST_SET) {
					uint32_t n = bytecode[offset++], i;

					for (i = 0; i < n; i++) {
						uint32_t v = bytecode[offset++];

						if ((v & 0xf0) ==
						    BACKGROUND_POSITION_HORZ_SET)
							offset += 2;
						if ((v & 0x0f) ==
						    BACKGROUND_POSITION_VERT_SET)
							offset += 2;
					}
				}
				break;

			case CSS_PROP_MASK_SIZE:
				if (value == MASK_LIST_SET) {
					uint32_t n = bytecode[offset++], i;

					for (i = 0; i < n; i++) {
						uint32_t v = bytecode[offset++];

						if (v == BACKGROUND_SIZE_DIMS)
							offset += 4;
					}
				}
				break;

			case CSS_PROP_MASK_MODE:
			case CSS_PROP_MASK_REPEAT:
			case CSS_PROP_MASK_CLIP:
			case CSS_PROP_MASK_ORIGIN:
			case CSS_PROP_MASK_COMPOSITE:
				if (value == MASK_LIST_SET) {
					uint32_t n = bytecode[offset++];

					offset += n;
				}
				break;

			/* addmisc.py */
			case CSS_PROP_OUTLINE_OFFSET:
				offset += 2; /* length + unit */
				break;
			case CSS_PROP_PERSPECTIVE:
				if (value == PERSPECTIVE_SET)
					offset += 2;
				break;
			case CSS_PROP_IMAGE_ORIENTATION:
				if (value == IMAGE_ORIENTATION_ANGLE ||
						value == IMAGE_ORIENTATION_ANGLE_FLIP)
					offset += 2;
				break;
			case CSS_PROP_FONT_STYLE:
				if (value == FONT_STYLE_OBLIQUE_ANGLE)
					offset += 2;
				break;
			case CSS_PROP_TAB_SIZE:
				offset += (value == TAB_SIZE_LENGTH) ? 2 : 1;
				break;
			case CSS_PROP_TEXT_EMPHASIS_STYLE:
				if (value == TEXT_EMPHASIS_STYLE_STRING)
					offset++;
				break;
			case CSS_PROP_TEXT_EMPHASIS_COLOR:
				if (value == TEXT_EMPHASIS_COLOR_SET)
					offset++;
				break;
			case CSS_PROP_COLOR_SCHEME:
				if (value & COLOR_SCHEME_SET) {
					uint32_t n = bytecode[offset++];

					offset += n;
				}
				break;
			case CSS_PROP_SCROLLBAR_COLOR:
				if (value == SCROLLBAR_COLOR_SET)
					offset += 4; /* two (type, colour) */
				break;
			case CSS_PROP_CARET_COLOR:
				if (value == CARET_COLOR_SET)
					offset++;
				break;
			case CSS_PROP_TEXT_OVERFLOW:
			{
				uint32_t ends[2];
				int k;

				ends[0] = value & TEXT_OVERFLOW_END_MASK;
				ends[1] = (value >> TEXT_OVERFLOW_END_SHIFT) &
						TEXT_OVERFLOW_END_MASK;
				for (k = 0; k < 2; k++) {
					if (ends[k] == TEXT_OVERFLOW_STRING)
						offset++;
					else if (ends[k] == TEXT_OVERFLOW_FADE_LENGTH)
						offset += 2;
				}
				break;
			}
			case CSS_PROP_WILL_CHANGE:
				if (value == WILL_CHANGE_SET) {
					uint32_t n = bytecode[offset++];

					offset += 2 * n;
				}
				break;
			case CSS_PROP_COUNTER_SET:
				while (value != COUNTER_SET_NONE) {
					offset += 2; /* string + integer */
					value = bytecode[offset];
					offset++;
				}
				break;
			case CSS_PROP_BORDER_IMAGE_SOURCE:
				if (value != BORDER_IMAGE_SOURCE_NONE)
					offset++;
				break;
			case CSS_PROP_BORDER_IMAGE_SLICE:
				offset += 8; /* four (value, kind) */
				break;
			case CSS_PROP_BORDER_IMAGE_WIDTH:
			case CSS_PROP_BORDER_IMAGE_OUTSET:
				offset += 12; /* four (kind, value, unit) */
				break;
			case CSS_PROP_TRANSITION_PROPERTY:
				if (value == TRANSITION_PROPERTY_SET) {
					uint32_t n = bytecode[offset++];

					offset += n;
				}
				break;
			case CSS_PROP_TRANSITION_TIMING_FUNCTION:
			case CSS_PROP_ANIMATION_TIMING_FUNCTION:
			{
				uint32_t n = bytecode[offset++];
				uint32_t k;

				for (k = 0; k < n; k++) {
					uint32_t type = bytecode[offset++];

					if (type == CSS_TIMING_CUBIC_BEZIER)
						offset += 4;
					else if (type == CSS_TIMING_STEPS)
						offset += 2;
				}
				break;
			}
			case CSS_PROP_TRANSITION_DELAY:
			case CSS_PROP_ANIMATION_DURATION:
			case CSS_PROP_ANIMATION_DELAY:
			{
				uint32_t n = bytecode[offset++];

				offset += n;
				break;
			}
			case CSS_PROP_TRANSLATE:
				if (value == TRANSLATE_SET)
					offset += 6;
				break;
			case CSS_PROP_SCALE:
				if (value == SCALE_SET)
					offset += 3;
				break;
			case CSS_PROP_ROTATE:
				if (value == ROTATE_SET)
					offset += 5;
				break;
			case CSS_PROP_PERSPECTIVE_ORIGIN:
				if ((value & 0xf0) == BACKGROUND_POSITION_HORZ_SET)
					offset += 2;
				if ((value & 0x0f) == BACKGROUND_POSITION_VERT_SET)
					offset += 2;
				break;

			case CSS_PROP_CLIP_PATH:
				switch (value) {
				case CLIP_PATH_URI:
					offset++;
					break;
				case CLIP_PATH_BOX:
					offset++;
					break;
				case CLIP_PATH_INSET:
					offset += 1 + 24;
					break;
				case CLIP_PATH_CIRCLE:
				case CLIP_PATH_ELLIPSE:
				{
					uint32_t pos;

					offset += 1 + 3 * (value == CLIP_PATH_CIRCLE ? 1 : 2);
					pos = bytecode[offset++];
					if ((pos & 0xf0) == BACKGROUND_POSITION_HORZ_SET)
						offset += 2;
					if ((pos & 0x0f) == BACKGROUND_POSITION_VERT_SET)
						offset += 2;
					break;
				}
				case CLIP_PATH_POLYGON:
				{
					uint32_t n;

					offset += 1 + 1; /* box, fill rule */
					n = bytecode[offset++];
					offset += 4 * n;
					break;
				}
				case CLIP_PATH_PATH:
					offset += 1 + 2; /* box, fill rule, string */
					break;
				default:
					break;
				}
				break;

			/* CSS Scroll Snap 1: a length always follows. */
			case CSS_PROP_SCROLL_MARGIN_TOP:
			case CSS_PROP_SCROLL_MARGIN_RIGHT:
			case CSS_PROP_SCROLL_MARGIN_BOTTOM:
			case CSS_PROP_SCROLL_MARGIN_LEFT:
			case CSS_PROP_SCROLL_MARGIN_BLOCK_START:
			case CSS_PROP_SCROLL_MARGIN_BLOCK_END:
			case CSS_PROP_SCROLL_MARGIN_INLINE_START:
			case CSS_PROP_SCROLL_MARGIN_INLINE_END:
				offset += 2; /* length + units */
				break;

			case CSS_PROP_SCROLL_PADDING_TOP:
			case CSS_PROP_SCROLL_PADDING_RIGHT:
			case CSS_PROP_SCROLL_PADDING_BOTTOM:
			case CSS_PROP_SCROLL_PADDING_LEFT:
			case CSS_PROP_SCROLL_PADDING_BLOCK_START:
			case CSS_PROP_SCROLL_PADDING_BLOCK_END:
			case CSS_PROP_SCROLL_PADDING_INLINE_START:
			case CSS_PROP_SCROLL_PADDING_INLINE_END:
				if (value == SCROLL_PADDING_SET)
					offset += 2; /* length + units */
				break;

			default:
				break;
			}
		}
	}

}


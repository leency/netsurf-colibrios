/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 The NetSurf Browser Project.
 */

/**
 * \file
 * The rare block's `misc_set` / `misc_inherit` bits and the helpers the
 * select files sharing them use (ui.c, individual.c, counter_set.c,
 * border_image.c, timing.c, font_style.c).
 */

#ifndef css_select_properties_misc_h_
#define css_select_properties_misc_h_

#include <stdbool.h>
#include <stdint.h>

#include "select/rare.h"
#include "select/select.h"

#define MISC_TEXT_OVERFLOW		(1u << 0)
#define MISC_OUTLINE_OFFSET		(1u << 1)
#define MISC_CARET_COLOR		(1u << 2)
#define MISC_WILL_CHANGE		(1u << 3)
#define MISC_CONTAIN			(1u << 4)
#define MISC_CONTENT_VISIBILITY		(1u << 5)
#define MISC_TAB_SIZE			(1u << 6)
#define MISC_IMAGE_ORIENTATION		(1u << 7)
#define MISC_FONT_STYLE_ANGLE		(1u << 8)
#define MISC_TRANSLATE			(1u << 9)
#define MISC_SCALE			(1u << 10)
#define MISC_ROTATE			(1u << 11)
#define MISC_PERSPECTIVE		(1u << 12)
#define MISC_PERSPECTIVE_ORIGIN		(1u << 13)
#define MISC_COUNTER_SET		(1u << 14)
#define MISC_BORDER_IMAGE_SOURCE	(1u << 15)
#define MISC_BORDER_IMAGE_SLICE		(1u << 16)
#define MISC_BORDER_IMAGE_WIDTH		(1u << 17)
#define MISC_BORDER_IMAGE_OUTSET	(1u << 18)
#define MISC_BORDER_IMAGE_REPEAT	(1u << 19)
#define MISC_TRANSITION_PROPERTY	(1u << 20)
#define MISC_TRANSITION_TIMING		(1u << 21)
#define MISC_TRANSITION_DELAY		(1u << 22)
/* addbatch3.py */
#define MISC_TEXT_UNDERLINE_POSITION	(1u << 23)
#define MISC_TEXT_EMPHASIS_STYLE	(1u << 24)
#define MISC_TEXT_EMPHASIS_COLOR	(1u << 25)
#define MISC_TEXT_EMPHASIS_POSITION	(1u << 26)
#define MISC_TOUCH_ACTION		(1u << 27)
#define MISC_COLOR_SCHEME		(1u << 28)
#define MISC_SCROLLBAR_COLOR		(1u << 29)

/* NULL-terminated ident lists (will-change, color-scheme): ui.c */
void css__ident_list_free(lwc_string **list);
lwc_string **css__ident_list_dup(lwc_string *const *list);
bool css__ident_list_equal(lwc_string *const *a, lwc_string *const *b);

/** Does the style hold a value of its own for the property? */
bool css__misc_is_set(const css_computed_style *s, uint32_t bit);
/** Is the property an explicit `inherit` awaiting composition? */
bool css__misc_is_inherit(const css_computed_style *s, uint32_t bit);
/**
 * Record the property's state and return the block to write its value
 * into. NULL means either no block is needed (nothing set, nothing to
 * inherit) or, when something was to be set, out of memory.
 */
css_computed_rare *css__misc_mark(css_computed_style *s, uint32_t bit,
		bool set, bool inherit);

/** font-style's oblique angle, in degrees (0 = none). */
css_error css__set_font_style_angle(css_computed_style *style,
		css_fixed degrees);

/**
 * Compose translate, rotate and scale onto the transform list of every
 * style the selection produced (CSS Transforms 2 section 6), once the
 * cascade is complete.
 */
css_error css__select_compose_transform(css_select_state *state);

#endif

/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2026 KolibriOS NetSurf port
 */

/* `appearance` -- computed for real since 2026-09-06.
 *
 * It was parsed-and-dropped for a long time, on the reasoning that a value
 * no layout consults costs every element on every page for nothing. The
 * layout consults it now: `appearance: none` is how an author says a form
 * control must stop being a native widget, and until that reached the box
 * tree such a control was drawn twice -- the frontend's own checkbox
 * underneath, the author's styling on top -- and generated no ::before or
 * ::after at all, because a native control is a replaced element and
 * replaced elements have no generated content.
 *
 * browserscore.dev's light/dark switch is the whole idiom in one element:
 *
 *     <input type=checkbox class="icon-before color-scheme-toggle">
 *     .color-scheme-toggle { appearance: none; --icon: var(--icon-light) }
 *     .icon-before::before { content:''; background: currentColor;
 *                            mask: var(--icon) no-repeat center / contain }
 *
 * -- an empty square where the sun should be, since the ::before was never
 * built.
 *
 * Storage is one byte in the packed `i` block, which the arena memcmp
 * covers for free. Every keyword the parser takes is stored so CSSOM reads
 * back what was written; only `none` is acted on. `auto` and `base` are the
 * native widget, which is what the port draws anyway, and the widget-name
 * keywords (`checkbox`, `menulist`, ...) are compatibility spellings of the
 * same thing -- none of them asks for a control the port does not have.
 */

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/propset.h"
#include "select/propget.h"
#include "utils/utils.h"

#include "select/properties/properties.h"
#include "select/properties/helpers.h"

css_error css__cascade_appearance(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint16_t value = CSS_APPEARANCE_INHERIT;

	UNUSED(style);

	if (hasFlagValue(opv) == false) {
		switch (getValue(opv)) {
		case APPEARANCE_NONE:
			value = CSS_APPEARANCE_NONE;
			break;
		case APPEARANCE_AUTO:
			value = CSS_APPEARANCE_AUTO;
			break;
		case APPEARANCE_BASE:
			value = CSS_APPEARANCE_BASE;
			break;
		case APPEARANCE_TEXTFIELD:
			value = CSS_APPEARANCE_TEXTFIELD;
			break;
		case APPEARANCE_MENULIST_BUTTON:
			value = CSS_APPEARANCE_MENULIST_BUTTON;
			break;
		case APPEARANCE_SEARCHFIELD:
			value = CSS_APPEARANCE_SEARCHFIELD;
			break;
		case APPEARANCE_TEXTAREA:
			value = CSS_APPEARANCE_TEXTAREA;
			break;
		case APPEARANCE_PUSH_BUTTON:
			value = CSS_APPEARANCE_PUSH_BUTTON;
			break;
		case APPEARANCE_SLIDER_HORIZONTAL:
			value = CSS_APPEARANCE_SLIDER_HORIZONTAL;
			break;
		case APPEARANCE_CHECKBOX:
			value = CSS_APPEARANCE_CHECKBOX;
			break;
		case APPEARANCE_RADIO:
			value = CSS_APPEARANCE_RADIO;
			break;
		case APPEARANCE_SQUARE_BUTTON:
			value = CSS_APPEARANCE_SQUARE_BUTTON;
			break;
		case APPEARANCE_MENULIST:
			value = CSS_APPEARANCE_MENULIST;
			break;
		case APPEARANCE_LISTBOX:
			value = CSS_APPEARANCE_LISTBOX;
			break;
		case APPEARANCE_METER:
			value = CSS_APPEARANCE_METER;
			break;
		case APPEARANCE_PROGRESS_BAR:
			value = CSS_APPEARANCE_PROGRESS_BAR;
			break;
		case APPEARANCE_BUTTON:
			value = CSS_APPEARANCE_BUTTON;
			break;
		}
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return set_appearance(state->computed, value);
	}

	return CSS_OK;
}

css_error css__set_appearance_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_appearance(style, hint->status);
}

css_error css__initial_appearance(css_select_state *state)
{
	return set_appearance(state->computed, CSS_APPEARANCE_AUTO);
}

css_error css__copy_appearance(
		const css_computed_style *from,
		css_computed_style *to)
{
	if (from == to) {
		return CSS_OK;
	}

	return set_appearance(to, get_appearance(from));
}

css_error css__compose_appearance(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	uint8_t type = get_appearance(child);

	return css__copy_appearance(
			type == CSS_APPEARANCE_INHERIT ? parent : child,
			result);
}

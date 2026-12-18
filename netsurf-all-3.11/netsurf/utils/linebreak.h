/*
 * Copyright 2026 NetSurf Browser Project
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * NetSurf is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; version 2 of the License.
 *
 * NetSurf is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

/**
 * \file
 * Break opportunities inside a word: a small subset of UAX #14.
 *
 * The line breaker used to know exactly one break opportunity -- U+0020 --
 * so anything without a space in it was one unbreakable token. That is not
 * how a browser breaks text: a hyphen or a slash ends a piece too, which is
 * why every other engine wraps a long URL and we drew it as a single line
 * running off the right of its box (and, through the minimum content width,
 * dragged the whole page wider than the window with it).
 *
 * Two callers have to agree on where those opportunities are, or the page
 * lays out inconsistently: the font layer's split(), which cuts a line, and
 * layout_minmax_line(), whose "widest piece" is the minimum content width
 * that shrink-to-fit and flex/grid track sizing floor at.
 *
 * The rules implemented here are the ones that matter for that:
 *   - break after a hyphen or dash (LB21 lets one end a piece),
 *   - break after a solidus,
 *   - never break *before* a character that must stay attached to what
 *     precedes it: closing punctuation, `.,:;!?`, `/` and the dashes
 *     themselves (LB13, LB21) -- this is what keeps "https://" whole,
 *   - never break between one of the above and a digit, so number ranges
 *     ("2013-2014"), fractions and phone numbers stay on one line (LB25).
 *
 * Spaces are deliberately NOT reported here. A space is a break opportunity
 * the callers already handle, and they handle it differently: the space is
 * consumed by the break, while a hyphen stays at the end of the line.
 */

#ifndef NETSURF_UTILS_LINEBREAK_H
#define NETSURF_UTILS_LINEBREAK_H

#include <stdbool.h>
#include <stdint.h>

/**
 * A character a piece may end on.
 */
static inline bool nsu_lb_break_after(uint32_t c)
{
	switch (c) {
	case '-':	/* U+002D HYPHEN-MINUS */
	case 0x2010:	/* HYPHEN */
	case 0x2012:	/* FIGURE DASH */
	case 0x2013:	/* EN DASH */
	case 0x2014:	/* EM DASH */
	case '/':	/* U+002F SOLIDUS */
		return true;
	}
	/* U+2011 NON-BREAKING HYPHEN is deliberately absent. */
	return false;
}

/**
 * A character that may not start a line (UAX #14 LB13, LB21).
 */
static inline bool nsu_lb_no_break_before(uint32_t c)
{
	switch (c) {
	case '!': case '?':			/* EX */
	case ')': case ']': case '}':		/* CL/CP */
	case ',': case '.': case ':': case ';':	/* IS */
	case '/':				/* SY */
	case '-': case 0x2010: case 0x2011:	/* HY */
	case 0x2012: case 0x2013: case 0x2014:	/* BA/B2 */
	case 0x00A0:				/* NBSP (GL) */
		return true;
	}
	return false;
}

/**
 * Is a line break allowed between \a a and \a b?
 *
 * \param a  codepoint before the candidate break, 0 at the start of the text
 * \param b  codepoint after the candidate break
 * \return true if the line may be broken there
 */
static inline bool nsu_break_between(uint32_t a, uint32_t b)
{
	if (a == 0 || b == 0)
		return false;

	if (!nsu_lb_break_after(a))
		return false;

	/* whitespace is the caller's own break opportunity, and a better one:
	 * it is consumed rather than left dangling at the end of the line. */
	if (b == 0x20 || b == 0x09 || b == 0x0a || b == 0x0d)
		return false;

	if (nsu_lb_no_break_before(b))
		return false;

	/* LB25: a digit binds to the punctuation in front of it, so ranges
	 * ("2013-2014"), fractions ("1/2") and signs ("-5") stay whole. */
	if (b >= '0' && b <= '9')
		return false;

	return true;
}

#endif

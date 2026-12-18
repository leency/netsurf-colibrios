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
 * CSS counter implementation (see box_counters.h).
 */

#include <stdlib.h>
#include <string.h>

#include "html/box_counters.h"

/**
 * One counter instance: a name, its value, and the element that created it.
 *
 * The stack holds only instances that are in scope at the current point of the
 * walk, innermost last, so a lookup is a backwards scan and leaving an element
 * is a truncation.
 */
struct box_counter {
	lwc_string *name;	/**< Counter name, owns a reference */
	int value;		/**< Current value */
	unsigned depth;		/**< Depth of the element that created it */
};

struct box_counters {
	struct box_counter *stack;	/**< In-scope instances, innermost last */
	unsigned n;			/**< Instances in use */
	unsigned alloc;			/**< Instances allocated */
};


/* exported interface documented in html/box_counters.h */
struct box_counters *box_counters_create(void)
{
	return calloc(1, sizeof(struct box_counters));
}


/* exported interface documented in html/box_counters.h */
void box_counters_destroy(struct box_counters *ctrs)
{
	unsigned i;

	if (ctrs == NULL)
		return;

	for (i = 0; i < ctrs->n; i++)
		lwc_string_unref(ctrs->stack[i].name);

	free(ctrs->stack);
	free(ctrs);
}


/**
 * Find the innermost in-scope instance of a counter.
 *
 * \param ctrs  Counter state
 * \param name  Counter name
 * \return the instance, or NULL if the counter is not in scope
 */
static struct box_counter *
box_counters_innermost(const struct box_counters *ctrs, lwc_string *name)
{
	unsigned i = ctrs->n;

	while (i > 0) {
		bool match = false;

		i--;
		if (lwc_string_isequal(ctrs->stack[i].name, name, &match) ==
				lwc_error_ok && match)
			return &ctrs->stack[i];
	}

	return NULL;
}


/**
 * Push a new instance onto the scope stack.
 *
 * \param ctrs   Counter state
 * \param name   Counter name; a reference is taken
 * \param value  Initial value
 * \param depth  Depth of the creating element
 * \return the new instance, or NULL on allocation failure
 */
static struct box_counter *
box_counters_push(struct box_counters *ctrs, lwc_string *name,
		int value, unsigned depth)
{
	struct box_counter *entry;

	if (ctrs->n == ctrs->alloc) {
		unsigned alloc = (ctrs->alloc == 0) ? 8 : ctrs->alloc * 2;
		struct box_counter *stack;

		stack = realloc(ctrs->stack, alloc * sizeof(*stack));
		if (stack == NULL)
			return NULL;

		ctrs->stack = stack;
		ctrs->alloc = alloc;
	}

	entry = &ctrs->stack[ctrs->n++];
	entry->name = lwc_string_ref(name);
	entry->value = value;
	entry->depth = depth;

	return entry;
}


/* exported interface documented in html/box_counters.h */
bool box_counters_reset(struct box_counters *ctrs, lwc_string *name,
		int value, unsigned depth)
{
	struct box_counter *entry = box_counters_innermost(ctrs, name);

	/* A second reset of the same name on the SAME element re-seeds the
	 * instance that element already created -- `counter-reset: a 1 a 5`
	 * leaves one counter at 5, not two nested ones. A reset on an inner
	 * element creates a new, shadowing instance. */
	if (entry != NULL && entry->depth == depth) {
		entry->value = value;
		return true;
	}

	return box_counters_push(ctrs, name, value, depth) != NULL;
}


/* exported interface documented in html/box_counters.h */
bool box_counters_increment(struct box_counters *ctrs, lwc_string *name,
		int value, unsigned depth)
{
	struct box_counter *entry = box_counters_innermost(ctrs, name);

	(void) depth;

	if (entry == NULL) {
		/* "If 'counter-increment' ... refers to a counter that is not
		 * in scope ... it is as if a 'counter-reset' had reset the
		 * counter to 0 on the root element" -- so the implicit
		 * instance is created at depth 0 and outlives the walk. */
		entry = box_counters_push(ctrs, name, 0, 0);
		if (entry == NULL)
			return false;
	}

	entry->value += value;

	return true;
}


/* exported interface documented in html/box_counters.h */
bool box_counters_apply(struct box_counters *ctrs,
		const css_computed_style *style, unsigned depth)
{
	const css_computed_counter *counter;

	if (style == NULL)
		return true;

	/* Reset before increment: `counter-reset: s; counter-increment: s` on
	 * one element leaves the counter at its increment, not at 0. */
	/* NAMED and NONE share a value; the NULL pointer is what says none. */
	if (css_computed_counter_reset(style, &counter) ==
			CSS_COUNTER_RESET_NAMED && counter != NULL) {
		for (; counter->name != NULL; counter++) {
			if (box_counters_reset(ctrs, counter->name,
					FIXTOINT(counter->value),
					depth) == false)
				return false;
		}
	}

	/* counter-set (CSS Lists 3 section 4.3) sets the innermost instance
	 * in scope, creating one on the root as an increment would; it sits
	 * between reset and increment in the order the spec applies them. */
	if (css_computed_counter_set(style, &counter) ==
			CSS_COUNTER_SET_NAMED && counter != NULL) {
		for (; counter->name != NULL; counter++) {
			struct box_counter *entry = box_counters_innermost(ctrs,
					counter->name);

			if (entry == NULL)
				entry = box_counters_push(ctrs, counter->name,
						0, 0);
			if (entry == NULL)
				return false;
			entry->value = FIXTOINT(counter->value);
		}
	}

	if (css_computed_counter_increment(style, &counter) ==
			CSS_COUNTER_INCREMENT_NAMED && counter != NULL) {
		for (; counter->name != NULL; counter++) {
			if (box_counters_increment(ctrs, counter->name,
					FIXTOINT(counter->value),
					depth) == false)
				return false;
		}
	}

	return true;
}


/* exported interface documented in html/box_counters.h */
void box_counters_leave(struct box_counters *ctrs, unsigned depth)
{
	if (ctrs == NULL)
		return;

	while (ctrs->n > 0 && ctrs->stack[ctrs->n - 1].depth > depth) {
		ctrs->n--;
		lwc_string_unref(ctrs->stack[ctrs->n].name);
	}
}


/**
 * Append a NUL terminated string to a growing buffer.
 *
 * \param buf     Buffer, reallocated as needed; freed on failure
 * \param len     Bytes used in \a buf, updated
 * \param alloc   Bytes allocated for \a buf, updated
 * \param add     Bytes to append
 * \param add_len Number of bytes to append
 * \return the buffer, or NULL on allocation failure
 */
static char *
box_counters_append(char *buf, size_t *len, size_t *alloc,
		const char *add, size_t add_len)
{
	if (*len + add_len + 1 > *alloc) {
		size_t want = (*alloc == 0) ? 32 : *alloc;
		char *grown;

		while (*len + add_len + 1 > want)
			want *= 2;

		grown = realloc(buf, want);
		if (grown == NULL) {
			free(buf);
			return NULL;
		}

		buf = grown;
		*alloc = want;
	}

	memcpy(buf + *len, add, add_len);
	*len += add_len;
	buf[*len] = '\0';

	return buf;
}


/**
 * Format one counter value with a list style.
 *
 * \param value  Value to format
 * \param style  css_list_style_type_e to use
 * \param out    Updated to a malloc()ed string; caller frees
 * \param outlen Updated to its length in bytes
 * \return true on success
 */
static bool
box_counters_format_value(int value, uint8_t style, char **out, size_t *outlen)
{
	/* Enough for any decimal value; the long-form styles (Korean, Japanese
	 * formal) can exceed it, and are picked up by the second pass. */
	char stack_buf[32];
	char *buf = stack_buf;
	size_t len = sizeof(stack_buf);
	size_t used = 0;

	if (css_format_counter_style(style, value, buf, len, &used) != CSS_OK)
		return false;

	if (used > len) {
		buf = malloc(used);
		if (buf == NULL)
			return false;

		if (css_format_counter_style(style, value, buf, used,
				&used) != CSS_OK) {
			free(buf);
			return false;
		}

		*out = buf;
		*outlen = used;
		return true;
	}

	*out = malloc(used + 1);
	if (*out == NULL)
		return false;

	memcpy(*out, buf, used);
	(*out)[used] = '\0';
	*outlen = used;

	return true;
}


/* exported interface documented in html/box_counters.h */
char *box_counters_format(const struct box_counters *ctrs, lwc_string *name,
		uint8_t style, const char *sep, size_t sep_len)
{
	char *out = NULL;
	size_t len = 0;
	size_t alloc = 0;
	unsigned i;
	bool first = true;

	for (i = 0; i < ctrs->n; i++) {
		bool match = false;
		char *formatted;
		size_t formatted_len;

		if (lwc_string_isequal(ctrs->stack[i].name, name, &match) !=
				lwc_error_ok || match == false)
			continue;

		/* counter() takes the innermost instance only; counters()
		 * takes them all, outermost first. */
		if (sep == NULL) {
			len = 0;
			first = true;
		} else if (first == false) {
			out = box_counters_append(out, &len, &alloc,
					sep, sep_len);
			if (out == NULL)
				return NULL;
		}

		if (box_counters_format_value(ctrs->stack[i].value, style,
				&formatted, &formatted_len) == false) {
			free(out);
			return NULL;
		}

		out = box_counters_append(out, &len, &alloc,
				formatted, formatted_len);
		free(formatted);
		if (out == NULL)
			return NULL;

		first = false;
	}

	if (first) {
		/* Not in scope: "it is as if a 'counter-reset' had reset the
		 * counter to 0 on the root element" -- so it formats as 0
		 * rather than vanishing. */
		char *formatted;
		size_t formatted_len;

		if (box_counters_format_value(0, style, &formatted,
				&formatted_len) == false) {
			free(out);
			return NULL;
		}

		out = box_counters_append(out, &len, &alloc,
				formatted, formatted_len);
		free(formatted);
	}

	return out;
}

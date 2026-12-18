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
 * CSS counters (CSS 2.1 12.4).
 *
 * A counter is not a variable but a stack of scoped instances: `counter-reset`
 * on an element creates an instance that covers that element's subtree AND its
 * following siblings, shadowing any instance of the same name from further out.
 * `counter()` reads the innermost instance in scope, `counters()` joins every
 * instance in scope from outermost to innermost.
 *
 * The state is therefore tied to a document-order walk rather than to any one
 * element, which is why it lives here and not on a box: box construction drives
 * it with box_counters_apply() on the way into an element and
 * box_counters_leave() on the way out.
 *
 * Nothing here touches the DOM or talloc, so the engine can be exercised
 * directly on the host (hosttools/cntrtest.c).
 */

#ifndef NETSURF_HTML_BOX_COUNTERS_H
#define NETSURF_HTML_BOX_COUNTERS_H

#include <stdbool.h>
#include <stddef.h>

#include <libcss/libcss.h>

/** Opaque counter state for one box construction walk. */
struct box_counters;

/**
 * Create empty counter state.
 *
 * \return new state, or NULL on allocation failure
 */
struct box_counters *box_counters_create(void);

/**
 * Destroy counter state created by box_counters_create().
 *
 * \param ctrs  State to destroy, may be NULL
 */
void box_counters_destroy(struct box_counters *ctrs);

/**
 * Create (or, on the same element, re-seed) a counter instance.
 *
 * \param ctrs   Counter state
 * \param name   Counter name, borrowed for the call
 * \param value  Value to reset to
 * \param depth  Flat-tree depth of the element carrying the counter-reset
 * \return true on success, false on allocation failure
 */
bool box_counters_reset(struct box_counters *ctrs, lwc_string *name,
		int value, unsigned depth);

/**
 * Add to the innermost instance of a counter.
 *
 * If no instance is in scope one is created with value 0 on the root, as
 * CSS 2.1 12.4.3 requires.
 *
 * \param ctrs   Counter state
 * \param name   Counter name, borrowed for the call
 * \param value  Amount to add
 * \param depth  Flat-tree depth of the element carrying the counter-increment
 * \return true on success, false on allocation failure
 */
bool box_counters_increment(struct box_counters *ctrs, lwc_string *name,
		int value, unsigned depth);

/**
 * Apply an element's counter-reset and then its counter-increment.
 *
 * \param ctrs   Counter state
 * \param style  Computed style of the element (or pseudo element)
 * \param depth  Flat-tree depth of that element
 * \return true on success, false on allocation failure
 */
bool box_counters_apply(struct box_counters *ctrs,
		const css_computed_style *style, unsigned depth);

/**
 * Leave the element at \a depth, discarding the instances it contained.
 *
 * Instances created ON that element survive: their scope reaches its following
 * siblings. Only instances created strictly inside it go away.
 *
 * \param ctrs   Counter state
 * \param depth  Flat-tree depth of the element being left
 */
void box_counters_leave(struct box_counters *ctrs, unsigned depth);

/**
 * Format the counter(s) named \a name as the content functions do.
 *
 * \param ctrs     Counter state
 * \param name     Counter name
 * \param style    css_list_style_type_e to format each value with
 * \param sep      Separator for counters(), or NULL for counter()
 * \param sep_len  Byte length of \a sep
 * \return malloc()ed NUL terminated UTF-8 string, or NULL on failure
 */
char *box_counters_format(const struct box_counters *ctrs, lwc_string *name,
		uint8_t style, const char *sep, size_t sep_len);

#endif

/*
 * Copyright 2026 NetSurf KolibriOS port
 *
 * This file is part of NetSurf.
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
 * content generator for about:srcdoc -- see srcdoc.h for why it exists.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <libwapcaplet/libwapcaplet.h>

#include "utils/errors.h"
#include "utils/nsurl.h"
#include "netsurf/types.h"

#include "private.h"
#include "srcdoc.h"

/**
 * One parked attribute value.
 *
 * The id is never reused: a frame whose srcdoc is rewritten gets a new URL,
 * which is what makes the low level cache notice the change and what makes
 * browser_window_iframe_navigate() reload the frame at all (it compares the
 * descriptor's URL against the one the window is already at).
 */
struct srcdoc_entry {
	uint32_t id;
	char *html;
	size_t len;
	struct srcdoc_entry *next;
};

static struct srcdoc_entry *srcdoc_ring = NULL;
static uint32_t srcdoc_next_id = 1;

static struct srcdoc_entry *srcdoc_find(uint32_t id)
{
	struct srcdoc_entry *cur;

	if (id == 0) {
		return NULL;
	}
	for (cur = srcdoc_ring; cur != NULL; cur = cur->next) {
		if (cur->id == id) {
			return cur;
		}
	}
	return NULL;
}

/* exported interface documented in about/srcdoc.h */
uint32_t fetch_about_srcdoc_register(const char *html, size_t len)
{
	struct srcdoc_entry *entry;

	if (html == NULL) {
		return 0;
	}

	entry = malloc(sizeof(*entry));
	if (entry == NULL) {
		return 0;
	}

	entry->html = malloc(len + 1);
	if (entry->html == NULL) {
		free(entry);
		return 0;
	}
	memcpy(entry->html, html, len);
	entry->html[len] = '\0';
	entry->len = len;

	/* 0 is "no registration"; wrapping past it must not hand it out */
	if (srcdoc_next_id == 0) {
		srcdoc_next_id = 1;
	}
	entry->id = srcdoc_next_id++;

	entry->next = srcdoc_ring;
	srcdoc_ring = entry;

	return entry->id;
}

/* exported interface documented in about/srcdoc.h */
bool fetch_about_srcdoc_matches(uint32_t id, const char *html, size_t len)
{
	struct srcdoc_entry *entry = srcdoc_find(id);

	if (entry == NULL || html == NULL) {
		return false;
	}

	return entry->len == len && memcmp(entry->html, html, len) == 0;
}

/* exported interface documented in about/srcdoc.h */
void fetch_about_srcdoc_release(uint32_t id)
{
	struct srcdoc_entry *cur;
	struct srcdoc_entry **prev;

	if (id == 0) {
		return;
	}

	prev = &srcdoc_ring;
	for (cur = srcdoc_ring; cur != NULL; cur = cur->next) {
		if (cur->id == id) {
			*prev = cur->next;
			free(cur->html);
			free(cur);
			return;
		}
		prev = &cur->next;
	}
}

/**
 * The id in `about:srcdoc?<id>`, or 0 when there is none.
 */
static uint32_t fetch_about_srcdoc_id(struct fetch_about_context *ctx)
{
	nsurl *url = fetch_about_get_url(ctx);
	lwc_string *query;
	uint32_t id;

	if (url == NULL) {
		return 0;
	}

	query = nsurl_get_component(url, NSURL_QUERY);
	if (query == NULL) {
		return 0;
	}

	id = (uint32_t) strtoul(lwc_string_data(query), NULL, 10);

	lwc_string_unref(query);

	return id;
}

/* exported interface documented in about/srcdoc.h */
bool fetch_about_srcdoc_handler(struct fetch_about_context *ctx)
{
	struct srcdoc_entry *entry;

	entry = srcdoc_find(fetch_about_srcdoc_id(ctx));

	fetch_about_set_http_code(ctx, 200);

	if (fetch_about_send_header(ctx, "Content-Type: text/html; charset=utf-8")) {
		return false;
	}

	/* An id that is gone -- the element was dropped while the fetch was
	 * queued -- is an empty document, not an error page: the frame is
	 * still a browsing context and script may be about to write into it. */
	if (entry != NULL && entry->len != 0) {
		if (fetch_about_senddata(ctx, (const uint8_t *) entry->html,
					 entry->len) != NSERROR_OK) {
			return false;
		}
	} else {
		if (fetch_about_senddata(ctx, (const uint8_t *) " ",
					 1) != NSERROR_OK) {
			return false;
		}
	}

	fetch_about_send_finished(ctx);

	return true;
}

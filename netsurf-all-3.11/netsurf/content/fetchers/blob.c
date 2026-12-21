/*
 * Copyright 2026 NetSurf KolibriOS port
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
 * "blob:" scheme fetcher, for MediaSource object URLs.
 *
 * `video.src = URL.createObjectURL(mediaSource)` has to reach the element's
 * box the way any other src does: box construction fetches the URL and the
 * content that comes back is the element's object. For a MediaSource there
 * are no bytes to fetch -- the page appends them later, through the
 * SourceBuffers -- so this answers `video/mp4` with an empty body, and the
 * video content handler finds the MediaSource by the URL
 * (image/video_mse.c) instead of reading the body.
 *
 * Blob object URLs are not served here: URL.createObjectURL(blob) in this
 * port hands back a data: URL (polyfill.js), so any other blob: URL is one
 * this browser never issued -- or one whose MediaSource is gone -- and fails.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <libwapcaplet/libwapcaplet.h>

#include "utils/errors.h"
#include "utils/nsurl.h"
#include "utils/utils.h"
#include "utils/ring.h"

#include "content/fetch.h"
#include "content/fetchers.h"
#include "content/fetchers/blob.h"
#include "image/video_mse.h"
#include "kolibrios/kolibri_debug.h"

struct fetch_blob_context {
	struct fetch *parent_fetch;
	nsurl *url;
	bool aborted;
	bool locked;
	struct fetch_blob_context *r_next, *r_prev;
};

static struct fetch_blob_context *ring = NULL;

static bool fetch_blob_initialise(lwc_string *scheme)
{
	return true;
}

static void fetch_blob_finalise(lwc_string *scheme)
{
}

static bool fetch_blob_can_fetch(const nsurl *url)
{
	return true;
}

static void fetch_blob_send_callback(const fetch_msg *msg,
		struct fetch_blob_context *c)
{
	c->locked = true;
	fetch_send_callback(msg, c->parent_fetch);
	c->locked = false;
}

static void fetch_blob_send_header(struct fetch_blob_context *c,
		const char *header)
{
	fetch_msg msg;

	msg.type = FETCH_HEADER;
	msg.data.header_or_data.len = strlen(header);
	msg.data.header_or_data.buf = (const uint8_t *) header;
	fetch_blob_send_callback(&msg, c);
}

static void *fetch_blob_setup(struct fetch *parent_fetch, nsurl *url,
		bool only_2xx, bool downgrade_tls, const char *post_urlenc,
		const struct fetch_multipart_data *post_multipart,
		const char **headers)
{
	struct fetch_blob_context *ctx = calloc(1, sizeof(*ctx));

	if (ctx == NULL) {
		return NULL;
	}
	ctx->parent_fetch = parent_fetch;
	ctx->url = nsurl_ref(url);
	RING_INSERT(ring, ctx);

	return ctx;
}

static bool fetch_blob_start(void *ctx)
{
	return true;
}

static void fetch_blob_free(void *ctx)
{
	struct fetch_blob_context *c = ctx;

	nsurl_unref(c->url);
	free(c);
}

static void fetch_blob_abort(void *ctx)
{
	struct fetch_blob_context *c = ctx;

	c->aborted = true;
}

static void fetch_blob_poll(lwc_string *scheme)
{
	fetch_msg msg;
	struct fetch_blob_context *c, *save_ring = NULL;

	while (ring != NULL) {
		c = ring;
		RING_REMOVE(ring, c);

		if (c->locked == true) {
			RING_INSERT(save_ring, c);
			continue;
		}

		if (c->aborted == false &&
		    nsvideo_mse_known_url(nsurl_access(c->url))) {
			char lb[200];

			snprintf(lb, sizeof lb, "MSE blob fetch %.160s\n",
				 nsurl_access(c->url));
			nsk_log(lb);

			fetch_set_http_code(c->parent_fetch, 200);
			fetch_blob_send_header(c, "Content-Type: video/mp4");
			if (c->aborted == false) {
				fetch_blob_send_header(c, "Content-Length: 0");
			}
			/* The same URL names live state, not a resource:
			 * nothing about it may be kept. */
			if (c->aborted == false) {
				fetch_blob_send_header(c,
					"Cache-Control: no-store");
			}
			if (c->aborted == false) {
				msg.type = FETCH_FINISHED;
				fetch_blob_send_callback(&msg, c);
			}
		} else if (c->aborted == false) {
			char lb[200];

			snprintf(lb, sizeof lb, "MSE blob fetch unknown %.160s\n",
				 nsurl_access(c->url));
			nsk_log(lb);

			msg.type = FETCH_ERROR;
			msg.data.error = "blob: URL not found";
			fetch_blob_send_callback(&msg, c);
		}

		fetch_remove_from_queues(c->parent_fetch);
		fetch_free(c->parent_fetch);
	}

	ring = save_ring;
}

nserror fetch_blob_register(void)
{
	lwc_string *scheme;
	const struct fetcher_operation_table ops = {
		.initialise = fetch_blob_initialise,
		.acceptable = fetch_blob_can_fetch,
		.setup = fetch_blob_setup,
		.start = fetch_blob_start,
		.abort = fetch_blob_abort,
		.free = fetch_blob_free,
		.poll = fetch_blob_poll,
		.finalise = fetch_blob_finalise,
	};

	if (lwc_intern_string("blob", SLEN("blob"), &scheme) !=
			lwc_error_ok) {
		return NSERROR_NOMEM;
	}

	return fetcher_add(scheme, &ops);
}

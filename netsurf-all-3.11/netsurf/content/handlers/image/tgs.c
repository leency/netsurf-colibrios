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
 * Content handler for Telegram's animated stickers (.tgs).
 *
 * A .tgs is gzipped Lottie JSON. t.me puts them in
 * `<picture><source type="application/x-tgsticker" srcset="...tgs">` and
 * plays them with rlottie compiled to wasm, four workers rendering every
 * frame at 60 fps. On wasm3 that is hundreds of milliseconds a frame in a
 * VM, so here the same rlottie runs natively from lib/lottiemod.dll
 * (kolibri_lottiemod.h) and the sticker is an animated image like a GIF;
 * tgsticker.js is told to keep its hands off (nsk_jsfix.c).
 *
 * Frames are rendered at the size the box is drawn at, when it is drawn,
 * so an emoji costs a 20x20 render, not one at the animation's own 512x512,
 * and an animation scrolled out of view costs nothing. The clock decides
 * which frame is due, so a slow machine drops frames instead of slowing the
 * animation down; the tick is capped at 25 per second.
 *
 * The CDN answers application/octet-stream with nosniff, so the type comes
 * from the gzip signature (mimesniff.c, image context only).
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <zlib.h>
#include <nsutils/time.h>

#include "utils/log.h"
#include "utils/utils.h"
#include "utils/nsoption.h"
#include "netsurf/misc.h"
#include "netsurf/bitmap.h"
#include "netsurf/content.h"
#include "content/llcache.h"
#include "content/content.h"
#include "content/content_protected.h"
#include "content/content_factory.h"
#include "desktop/gui_internal.h"
#include "desktop/bitmap.h"

#include "kolibrios/kolibri_lottiemod.h"

#include "image/image.h"
#include "image/tgs.h"

/** Telegram caps a sticker at 64 KiB gzipped; the JSON stays well inside. */
#define TGS_MAX_JSON (4 * 1024 * 1024)

/** Fastest tick, ms (25 fps). */
#define TGS_MIN_TICK 40

/** Largest side a frame is rendered at. */
#define TGS_MAX_SIDE 1024

typedef struct tgs_content {
	struct content base;

	struct nskl_anim *anim;
	uint32_t frames;
	double fps;

	uint64_t start_ms;	/**< when frame 0 was due */
	uint32_t frame;		/**< frame the clock says is current */

	struct bitmap *bitmap;	/**< last rendered frame */
	int bm_width, bm_height;
	uint32_t bm_frame;	/**< which frame bitmap holds */
	bool bm_valid;
} tgs_content;


static void tgs_animate_cb(void *p);

static int tgs_tick_ms(const tgs_content *tgs)
{
	int ms = (int) (1000.0 / tgs->fps);

	return ms < TGS_MIN_TICK ? TGS_MIN_TICK : ms;
}

static void tgs_schedule(tgs_content *tgs)
{
	if (tgs->frames > 1 && nsoption_fast_off(animate_images)) {
		guit->misc->schedule(tgs_tick_ms(tgs), tgs_animate_cb, tgs);
	}
}

static void tgs_animate_cb(void *p)
{
	tgs_content *tgs = p;
	uint64_t now;
	uint32_t f;

	nsu_getmonotonic_ms(&now);
	f = (uint32_t) ((double) (now - tgs->start_ms) * tgs->fps / 1000.0) %
			tgs->frames;

	if (f != tgs->frame) {
		union content_msg_data data;

		tgs->frame = f;

		data.redraw.x = 0;
		data.redraw.y = 0;
		data.redraw.width = tgs->base.width;
		data.redraw.height = tgs->base.height;
		content_broadcast(&tgs->base, CONTENT_MSG_REDRAW, &data);
	}

	tgs_schedule(tgs);
}

static void tgs_restart(tgs_content *tgs)
{
	guit->misc->schedule(-1, tgs_animate_cb, tgs);
	nsu_getmonotonic_ms(&tgs->start_ms);
	tgs->frame = 0;
	tgs_schedule(tgs);
}


/**
 * Gunzip the source into a NUL-terminated string.
 */
static char *tgs_inflate(const uint8_t *src, size_t len, size_t *out_len)
{
	z_stream zs;
	size_t cap = len * 8 + 1024;
	size_t got = 0;
	char *buf;
	int ret;

	if (cap > TGS_MAX_JSON) {
		cap = TGS_MAX_JSON;
	}
	buf = malloc(cap + 1);
	if (buf == NULL) {
		return NULL;
	}

	memset(&zs, 0, sizeof(zs));
	if (inflateInit2(&zs, 16 + MAX_WBITS) != Z_OK) {
		free(buf);
		return NULL;
	}
	zs.next_in = (Bytef *) src;
	zs.avail_in = len;

	do {
		if (got == cap) {
			char *nb;

			if (cap >= TGS_MAX_JSON) {
				ret = Z_MEM_ERROR;
				break;
			}
			cap *= 2;
			if (cap > TGS_MAX_JSON) {
				cap = TGS_MAX_JSON;
			}
			nb = realloc(buf, cap + 1);
			if (nb == NULL) {
				ret = Z_MEM_ERROR;
				break;
			}
			buf = nb;
		}
		zs.next_out = (Bytef *) buf + got;
		zs.avail_out = cap - got;
		ret = inflate(&zs, Z_NO_FLUSH);
		got = cap - zs.avail_out;
	} while (ret == Z_OK);

	inflateEnd(&zs);

	if (ret != Z_STREAM_END) {
		free(buf);
		return NULL;
	}

	buf[got] = '\0';
	*out_len = got;
	return buf;
}


static nserror tgs_create(const content_handler *handler,
		lwc_string *imime_type, const struct http_parameter *params,
		llcache_handle *llcache, const char *fallback_charset,
		bool quirks, struct content **c)
{
	tgs_content *tgs;
	nserror error;

	tgs = calloc(1, sizeof(tgs_content));
	if (tgs == NULL) {
		return NSERROR_NOMEM;
	}

	error = content__init(&tgs->base, handler, imime_type, params,
			llcache, fallback_charset, quirks);
	if (error != NSERROR_OK) {
		free(tgs);
		return error;
	}

	*c = (struct content *) tgs;

	return NSERROR_OK;
}

static bool tgs_convert(struct content *c)
{
	tgs_content *tgs = (tgs_content *) c;
	const struct nskl_api *lt = nsk_lottiemod();
	const uint8_t *data;
	size_t size, json_len;
	uint32_t w = 0, h = 0, frames = 0;
	double fps = 0;
	char *json;

	if (lt == NULL) {
		content_broadcast_error(c, NSERROR_UNKNOWN,
				"Lottie renderer unavailable");
		return false;
	}

	data = content__get_source_data(c, &size);
	json = tgs_inflate(data, size, &json_len);
	if (json == NULL) {
		NSLOG(netsurf, INFO, "tgs: not gzip, or too big");
		content_broadcast_error(c, NSERROR_UNKNOWN, "Bad TGS sticker");
		return false;
	}

	tgs->anim = lt->load(json, &w, &h, &frames, &fps);
	free(json);
	if (tgs->anim == NULL || w == 0 || h == 0 || frames == 0) {
		NSLOG(netsurf, INFO, "tgs: rlottie rejected the JSON");
		content_broadcast_error(c, NSERROR_UNKNOWN, "Bad TGS sticker");
		return false;
	}

	tgs->frames = frames;
	tgs->fps = fps > 0 ? fps : 30;

	c->width = w;
	c->height = h;
	c->size += json_len;

	tgs_restart(tgs);

	content_set_ready(c);
	content_set_done(c);
	content_set_status(c, "");

	return true;
}

/**
 * Make sure tgs->bitmap holds the current frame at \a w x \a h.
 */
static struct bitmap *tgs_frame(tgs_content *tgs, int w, int h)
{
	const struct nskl_api *lt = nsk_lottiemod();
	bitmap_fmt_t fmt = {
		.layout = BITMAP_LAYOUT_B8G8R8A8,
		.pma = true,
	};
	uint32_t frame;
	uint8_t *pixels;
	size_t stride;

	if (lt == NULL || tgs->anim == NULL || w <= 0 || h <= 0) {
		return NULL;
	}
	if (w > TGS_MAX_SIDE) {
		w = TGS_MAX_SIDE;
	}
	if (h > TGS_MAX_SIDE) {
		h = TGS_MAX_SIDE;
	}

	frame = nsoption_fast_off(animate_images) ? tgs->frame : 0;

	if (tgs->bitmap != NULL &&
	    (tgs->bm_width != w || tgs->bm_height != h)) {
		guit->bitmap->destroy(tgs->bitmap);
		tgs->bitmap = NULL;
	}
	if (tgs->bitmap == NULL) {
		tgs->bitmap = guit->bitmap->create(w, h, BITMAP_NONE);
		if (tgs->bitmap == NULL) {
			return NULL;
		}
		tgs->bm_width = w;
		tgs->bm_height = h;
		tgs->bm_valid = false;
	}
	if (tgs->bm_valid && tgs->bm_frame == frame) {
		return tgs->bitmap;
	}

	pixels = guit->bitmap->get_buffer(tgs->bitmap);
	if (pixels == NULL) {
		return NULL;
	}
	stride = guit->bitmap->get_rowstride(tgs->bitmap);

	memset(pixels, 0, stride * h);
	lt->render(tgs->anim, frame, pixels, w, h, stride);

	bitmap_format_to_client(tgs->bitmap, &fmt);
	guit->bitmap->modified(tgs->bitmap);

	tgs->bm_frame = frame;
	tgs->bm_valid = true;

	return tgs->bitmap;
}

static bool tgs_redraw(struct content *c, struct content_redraw_data *data,
		const struct rect *clip, const struct redraw_context *ctx)
{
	tgs_content *tgs = (tgs_content *) c;
	struct bitmap *bm;

	bm = tgs_frame(tgs, data->width, data->height);
	if (bm == NULL) {
		return false;
	}

	return image_bitmap_plot(bm, data, clip, ctx);
}

static void tgs_destroy(struct content *c)
{
	tgs_content *tgs = (tgs_content *) c;
	const struct nskl_api *lt;

	guit->misc->schedule(-1, tgs_animate_cb, c);

	if (tgs->bitmap != NULL) {
		guit->bitmap->destroy(tgs->bitmap);
		tgs->bitmap = NULL;
	}
	if (tgs->anim != NULL) {
		lt = nsk_lottiemod();
		if (lt != NULL) {
			lt->close(tgs->anim);
		}
		tgs->anim = NULL;
	}
}

static nserror tgs_clone(const struct content *old, struct content **newc)
{
	tgs_content *tgs;
	nserror error;

	tgs = calloc(1, sizeof(tgs_content));
	if (tgs == NULL) {
		return NSERROR_NOMEM;
	}

	error = content__clone(old, &tgs->base);
	if (error != NSERROR_OK) {
		content_destroy(&tgs->base);
		return error;
	}

	if (old->status == CONTENT_STATUS_READY ||
	    old->status == CONTENT_STATUS_DONE) {
		if (content__clone_convert(&tgs->base) == false) {
			content_destroy(&tgs->base);
			return NSERROR_CLONE_FAILED;
		}
	}

	*newc = (struct content *) tgs;

	return NSERROR_OK;
}

static void tgs_add_user(struct content *c)
{
	tgs_content *tgs = (tgs_content *) c;

	/* Not converted yet: tgs_convert() starts the clock. */
	if (tgs->anim == NULL) {
		return;
	}

	if (content_count_users(c) == 1) {
		tgs_restart(tgs);
	}
}

static void tgs_remove_user(struct content *c)
{
	if (content_count_users(c) == 1) {
		/* Last user is going: stop the clock. */
		guit->misc->schedule(-1, tgs_animate_cb, c);
	}
}

static void *tgs_get_internal(const struct content *c, void *context)
{
	tgs_content *tgs = (tgs_content *) c;

	return tgs_frame(tgs, c->width, c->height);
}

static content_type tgs_content_type(void)
{
	return CONTENT_IMAGE;
}

static bool tgs_is_opaque(struct content *c)
{
	return false;
}

static const content_handler tgs_content_handler = {
	.create = tgs_create,
	.data_complete = tgs_convert,
	.destroy = tgs_destroy,
	.redraw = tgs_redraw,
	.clone = tgs_clone,
	.add_user = tgs_add_user,
	.remove_user = tgs_remove_user,
	.get_internal = tgs_get_internal,
	.type = tgs_content_type,
	.is_opaque = tgs_is_opaque,
	.no_share = false,
};

static const char *tgs_types[] = {
	"application/x-tgsticker",
};

CONTENT_FACTORY_REGISTER_TYPES(nstgs, tgs_types, tgs_content_handler);

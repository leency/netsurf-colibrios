/*
 * Copyright 2019 Vincent Sanders <vince@netsurf-browser.org>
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
 * implementation of content handling for image/webp
 *
 * This implementation uses the google webp library.
 * Image cache handling is performed by the generic NetSurf handler.
 */

#include <stdbool.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <setjmp.h>

#include <webp/decode.h>
#include <webp/demux.h>

#include "utils/utils.h"
#include "utils/log.h"

#include "kolibrios/kolibri_prof.h"
#include "utils/messages.h"
#include "utils/nsoption.h"
#include "netsurf/bitmap.h"
#include "netsurf/misc.h"
#include "netsurf/content.h"
#include "content/llcache.h"
#include "content/content.h"
#include "content/content_protected.h"
#include "content/content_factory.h"
#include "desktop/gui_internal.h"
#include "desktop/bitmap.h"

#include "image/image.h"
#include "image/image_cache.h"

#include "webp.h"

/**
 * webp content object.
 *
 * Static images go through the generic image cache (the \ref anim members are
 * unused).  Animated (VP8X + ANIM, e.g. giphy) images keep their own decoder
 * and canvas bitmap and are stepped by the scheduler, in the same manner as
 * the GIF handler.
 */
typedef struct webp_content {
	struct content base;

	bool disabled;            /**< enable_webp is off: placeholder only */
	bool animated;            /**< image has an ANIM chunk */
	WebPAnimDecoder *adec;    /**< animation decoder (animated only) */
	struct bitmap *bitmap;    /**< canvas for the current frame */
	int width;                /**< canvas width */
	int height;               /**< canvas height */
	uint32_t prev_ts;         /**< end timestamp of previous frame (ms) */
	uint32_t loop_count;      /**< animation loop count, 0 for infinite */
	uint32_t loops_done;      /**< completed loops */
	bool stopped;             /**< animation has run to completion */
	/** Has anything actually painted us since the last frame?
	 *
	 * An animation nobody can see costs exactly as much to decode as one
	 * on screen. seznam.cz ships fourteen animated dog sprites totalling
	 * ~4 MB and shows one at a time: 1959 frame decodes and 13.5s of CPU
	 * during a load -- time the fetchers were not being polled in. */
	bool drawn_since_frame;
} webp_content;

/**
 * Content create entry point.
 *
 * create a content object for the webp
 */
static nserror
webp_create(const content_handler *handler,
	      lwc_string *imime_type,
	      const struct http_parameter *params,
	      llcache_handle *llcache,
	      const char *fallback_charset,
	      bool quirks,
	      struct content **c)
{
	webp_content *webp_c; /* webp content object */
	nserror res;

	webp_c = calloc(1, sizeof(webp_content));
	if (webp_c == NULL) {
		return NSERROR_NOMEM;
	}

	res = content__init(&webp_c->base,
			    handler,
			    imime_type,
			    params,
			    llcache,
			    fallback_charset,
			    quirks);
	if (res != NSERROR_OK) {
		free(webp_c);
		return res;
	}

	*c = &webp_c->base;

	return NSERROR_OK;
}

/**
 * create a bitmap from webp content.
 */
static struct bitmap *webp_cache_convert_inner(struct content *c);

static struct bitmap *
webp_cache_convert(struct content *c)
{
	uint64_t nsk_t0 = nsk_prof_begin();
	struct bitmap *nsk_r = webp_cache_convert_inner(c);
	nsk_prof_end(NSK_PROF_DEC_WEBP, nsk_t0);
	return nsk_r;
}

static struct bitmap *
webp_cache_convert_inner(struct content *c)
{
	const uint8_t *source_data; /* webp source data */
	size_t source_size; /* length of webp source data */
	VP8StatusCode webpres;
	WebPBitstreamFeatures webpfeatures;
	unsigned int bmap_flags;
	uint8_t *pixels = NULL;
	uint8_t *decoded;
	size_t rowstride;
	struct bitmap *bitmap = NULL;
	bitmap_fmt_t webp_fmt = {
		.layout = bitmap_fmt.layout,
	};

	source_data = content__get_source_data(c, &source_size);

	webpres = WebPGetFeatures(source_data, source_size, &webpfeatures);

	if (webpres != VP8_STATUS_OK) {
		return NULL;
	}

	if (webpfeatures.has_alpha == 0) {
		bmap_flags = BITMAP_OPAQUE;
		/* Image has no alpha. Premultiplied alpha makes no difference.
		 * Optimisation: Avoid unnecessary conversion by copying format.
		 */
		webp_fmt.pma = bitmap_fmt.pma;
	} else {
		bmap_flags = BITMAP_NONE;
	}

	/* create bitmap */
	bitmap = guit->bitmap->create(webpfeatures.width,
				      webpfeatures.height,
				      bmap_flags);
	if (bitmap == NULL) {
		/* empty bitmap could not be created */
		return NULL;
	}

	pixels = guit->bitmap->get_buffer(bitmap);
	if (pixels == NULL) {
		/* bitmap with no buffer available */
		guit->bitmap->destroy(bitmap);
		return NULL;
	}

	rowstride = guit->bitmap->get_rowstride(bitmap);

	switch (webp_fmt.layout) {
	default:
		/* WebP has no ABGR function, fall back to default. */
		webp_fmt.layout = BITMAP_LAYOUT_R8G8B8A8;
		/* Fall through. */
	case BITMAP_LAYOUT_R8G8B8A8:
		decoded = WebPDecodeRGBAInto(source_data, source_size, pixels,
				rowstride * webpfeatures.height, rowstride);
		break;

	case BITMAP_LAYOUT_B8G8R8A8:
		decoded = WebPDecodeBGRAInto(source_data, source_size, pixels,
				rowstride * webpfeatures.height, rowstride);
		break;

	case BITMAP_LAYOUT_A8R8G8B8:
		decoded = WebPDecodeARGBInto(source_data, source_size, pixels,
				rowstride * webpfeatures.height, rowstride);
		break;
	}
	if (decoded == NULL) {
		/* decode failed */
		guit->bitmap->destroy(bitmap);
		return NULL;
	}

	bitmap_format_to_client(bitmap, &webp_fmt);
	guit->bitmap->modified(bitmap);

	return bitmap;
}

/**
 * Scheduler callback. Steps the animation on by one frame.
 */
static void webp_animate_cb(void *p);

/**
 * Decode the next animation frame into the canvas bitmap.
 *
 * \param webp    The animated webp content.
 * \param redraw  Whether to broadcast a redraw for the new frame.
 * \return true if a frame was decoded.
 */
static bool webp__animate(webp_content *webp, bool redraw)
{
	uint8_t *frame = NULL;
	uint8_t *pixels;
	size_t rowstride;
	size_t src_stride;
	uint32_t delay;
	int ts = 0;
	int y;
	bitmap_fmt_t webp_fmt = {
		.layout = BITMAP_LAYOUT_R8G8B8A8,
	};

	if (webp->adec == NULL || webp->bitmap == NULL) {
		return false;
	}

	if (!WebPAnimDecoderHasMoreFrames(webp->adec)) {
		/* End of the animation; loop if we still may. */
		webp->loops_done++;
		if (webp->loop_count != 0 &&
		    webp->loops_done >= webp->loop_count) {
			webp->stopped = true;
			return false;
		}
		WebPAnimDecoderReset(webp->adec);
		webp->prev_ts = 0;
		if (!WebPAnimDecoderHasMoreFrames(webp->adec)) {
			webp->stopped = true;
			return false;
		}
	}

	{
		uint64_t nsk_t0 = nsk_prof_begin();
		bool ok = WebPAnimDecoderGetNext(webp->adec, &frame, &ts);
		nsk_prof_end(NSK_PROF_DEC_WEBP, nsk_t0);
		if (!ok) {
			webp->stopped = true;
			return false;
		}
	}

	pixels = guit->bitmap->get_buffer(webp->bitmap);
	if (pixels == NULL) {
		return false;
	}
	rowstride = guit->bitmap->get_rowstride(webp->bitmap);
	src_stride = (size_t)webp->width * 4;

	for (y = 0; y < webp->height; y++) {
		memcpy(pixels + (size_t)y * rowstride,
		       frame + (size_t)y * src_stride,
		       src_stride);
	}

	bitmap_format_to_client(webp->bitmap, &webp_fmt);
	guit->bitmap->modified(webp->bitmap);

	/* The demuxer reports the end timestamp of the frame just returned,
	 * so the difference is how long this frame should be shown for. */
	delay = (ts > (int)webp->prev_ts) ? (uint32_t)ts - webp->prev_ts : 0;
	webp->prev_ts = (uint32_t)ts;
	if (delay < 10) {
		/* As other browsers do, treat implausibly short frame
		 * durations as the 100ms default. */
		delay = 100;
	}

	if (nsoption_fast_off(animate_images)) {
		/* Back off hard while nothing paints us: keep the timer alive
		 * (the image may scroll into view, or its box may not exist
		 * yet) but stop spending a decode per frame on it. The first
		 * redraw sets the flag and the next tick resumes full rate. */
		if (webp->drawn_since_frame == false && delay < 500) {
			delay = 500;
		}
		webp->drawn_since_frame = false;

		guit->misc->schedule(delay, webp_animate_cb, webp);
	}

	if (redraw) {
		union content_msg_data data;

		data.redraw.x = 0;
		data.redraw.y = 0;
		data.redraw.width = webp->width;
		data.redraw.height = webp->height;

		content_broadcast(&webp->base, CONTENT_MSG_REDRAW, &data);
	}

	return true;
}

static void webp_animate_cb(void *p)
{
	webp__animate((webp_content *)p, true);
}

/**
 * Set up an animated webp: decoder, canvas bitmap and first frame.
 *
 * \return true if the content is a usable animation.
 */
static bool webp_setup_animation(webp_content *webp)
{
	const uint8_t *data;
	size_t data_size;
	WebPData wd;
	WebPAnimInfo info;

	data = content__get_source_data(&webp->base, &data_size);

	wd.bytes = data;
	wd.size = data_size;

	/* Default options decode to top-down RGBA on to a full canvas. */
	webp->adec = WebPAnimDecoderNew(&wd, NULL);
	if (webp->adec == NULL) {
		return false;
	}

	if (!WebPAnimDecoderGetInfo(webp->adec, &info) ||
	    info.canvas_width == 0 || info.canvas_height == 0 ||
	    info.frame_count == 0) {
		WebPAnimDecoderDelete(webp->adec);
		webp->adec = NULL;
		return false;
	}

	webp->width = (int)info.canvas_width;
	webp->height = (int)info.canvas_height;
	webp->loop_count = info.loop_count;

	webp->bitmap = guit->bitmap->create(webp->width, webp->height,
					    BITMAP_NONE);
	if (webp->bitmap == NULL) {
		WebPAnimDecoderDelete(webp->adec);
		webp->adec = NULL;
		return false;
	}

	if (!webp__animate(webp, false)) {
		guit->bitmap->destroy(webp->bitmap);
		webp->bitmap = NULL;
		WebPAnimDecoderDelete(webp->adec);
		webp->adec = NULL;
		return false;
	}

	webp->animated = true;

	return true;
}

/**
 * Convert the webp source data content.
 *
 * For still images this ensures there is valid webp source data in the
 *  content object and then adds it to the image cache ready to be
 *  converted on demand.  Animated images are decoded by this handler.
 *
 * \param c The webp content object
 * \return true on successful processing of teh webp content else false
 */
static bool webp_convert(struct content *c)
{
	webp_content *webp = (webp_content *)c;
	int res;
	const uint8_t* data;
	size_t data_size;
	int width;
	int height;
	WebPBitstreamFeatures features;

	data = content__get_source_data(c, &data_size);

	res = WebPGetInfo(data, data_size, &width, &height);
	if (res == 0) {
		NSLOG(netsurf, INFO, "WebPGetInfo failed:%p", c);
		return false;
	}

	/* Switched off in settings.cfg: the header gave us the real intrinsic
	 * size, so the box lays out exactly as it would have, but nothing is
	 * decoded and redraw paints the "WebP" plate instead. */
	if (nsoption_bool(enable_webp) == false) {
		webp->disabled = true;
		c->width = width;
		c->height = height;
		c->size = 0;

		content_set_ready(c);
		content_set_done(c);

		return true;
	}

	if (WebPGetFeatures(data, data_size, &features) == VP8_STATUS_OK &&
	    features.has_animation != 0 &&
	    webp_setup_animation(webp)) {
		/* Animated: this handler owns the bitmap. */
		c->width = webp->width;
		c->height = webp->height;
		c->size = c->width * c->height * 4;
	} else {
		c->width = width;
		c->height = height;
		c->size = c->width * c->height * 4;

		image_cache_add(c, NULL, webp_cache_convert);
	}

	content_set_ready(c);
	content_set_done(c);

	return true;
}

static void webp_destroy(struct content *c)
{
	webp_content *webp = (webp_content *)c;

	if (webp->disabled) {
		return;
	}

	if (!webp->animated) {
		image_cache_destroy(c);
		return;
	}

	guit->misc->schedule(-1, webp_animate_cb, webp);

	if (webp->adec != NULL) {
		WebPAnimDecoderDelete(webp->adec);
		webp->adec = NULL;
	}
	if (webp->bitmap != NULL) {
		guit->bitmap->destroy(webp->bitmap);
		webp->bitmap = NULL;
	}
}

static bool
webp_redraw(struct content *c,
	    struct content_redraw_data *data,
	    const struct rect *clip,
	    const struct redraw_context *ctx)
{
	webp_content *webp = (webp_content *)c;

	if (webp->disabled) {
		return image_plot_holder("WebP", false,
					 data->x, data->y,
					 data->width, data->height, ctx);
	}

	if (!webp->animated) {
		return image_cache_redraw(c, data, clip, ctx);
	}

	if (webp->bitmap == NULL) {
		return false;
	}

	/* Something is showing this frame: keep animating at full rate. */
	webp->drawn_since_frame = true;

	return image_bitmap_plot(webp->bitmap, data, clip, ctx);
}

static void *webp_get_internal(const struct content *c, void *context)
{
	webp_content *webp = (webp_content *)c;

	if (webp->disabled) {
		return NULL;
	}

	if (!webp->animated) {
		return image_cache_get_internal(c, context);
	}

	return webp->bitmap;
}

static bool webp_is_opaque(struct content *c)
{
	webp_content *webp = (webp_content *)c;

	if (webp->disabled) {
		/* No bitmap to be opaque with. */
		return false;
	}

	if (!webp->animated) {
		return image_cache_is_opaque(c);
	}

	if (webp->bitmap == NULL) {
		return false;
	}

	return guit->bitmap->get_opaque(webp->bitmap);
}

static void webp_add_user(struct content *c)
{
	webp_content *webp = (webp_content *)c;

	if (!webp->animated || webp->adec == NULL) {
		return;
	}

	if (content_count_users(c) == 1) {
		/* First user, and content already converted, so (re)start
		 * the animation from the beginning. */
		WebPAnimDecoderReset(webp->adec);
		webp->prev_ts = 0;
		webp->loops_done = 0;
		webp->stopped = false;
		webp__animate(webp, true);
	}
}

static void webp_remove_user(struct content *c)
{
	webp_content *webp = (webp_content *)c;

	if (!webp->animated) {
		return;
	}

	if (content_count_users(c) == 1) {
		/* Last user about to go away, so stop animating. */
		guit->misc->schedule(-1, webp_animate_cb, webp);
	}
}

/**
 * Clone content.
 */
static nserror webp_clone(const struct content *old, struct content **new_c)
{
	webp_content *webp_c; /* cloned webp content */
	nserror res;

	webp_c = calloc(1, sizeof(webp_content));
	if (webp_c == NULL) {
		return NSERROR_NOMEM;
	}

	res = content__clone(old, &webp_c->base);
	if (res != NSERROR_OK) {
		content_destroy(&webp_c->base);
		return res;
	}

	/* re-convert if the content is ready */
	if ((old->status == CONTENT_STATUS_READY) ||
	    (old->status == CONTENT_STATUS_DONE)) {
		if (content__clone_convert(&webp_c->base) == false) {
			content_destroy(&webp_c->base);
			return NSERROR_CLONE_FAILED;
		}
	}

	*new_c = &webp_c->base;

	return NSERROR_OK;
}

static const content_handler webp_content_handler = {
	.create = webp_create,
	.data_complete = webp_convert,
	.destroy = webp_destroy,
	.redraw = webp_redraw,
	.clone = webp_clone,
	.add_user = webp_add_user,
	.remove_user = webp_remove_user,
	.get_internal = webp_get_internal,
	.type = image_cache_content_type,
	.is_opaque = webp_is_opaque,
	.no_share = false,
};

static const char *webp_types[] = {
	"image/webp"
};

CONTENT_FACTORY_REGISTER_TYPES(nswebp, webp_types, webp_content_handler);

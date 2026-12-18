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
 * implementation of content handling for image/avif
 *
 * This implementation uses libavif for the container and dav1d for the AV1
 * frames (see ../../../../../build-dav1d.sh and build-libavif.sh). Both live
 * in lib/avmod.dll, reached through nsk_avmod() (frontends/kolibrios/
 * kolibri_avmod.h); the decoder settings are in avmod/avmod.c. Without the
 * DLL every AVIF is a content error.
 *
 * Still images only. AVIF can carry an image sequence, but nothing on the web
 * uses it where an animation is meant -- that is what animated WebP and GIF
 * are for -- so a sequence is decoded to its first frame rather than being
 * driven off the scheduler the way webp.c does.
 *
 * Decoding goes through the generic image cache: AVIF is by far the most
 * expensive decode in the port (an AV1 intra frame, in C, on a 486-era
 * instruction budget), so the cache's ability to throw a bitmap away and ask
 * for it again is a real cost here. That is what the NSK_PROF_DEC_AVIF call
 * count in the F12 profile is for -- n well above the number of AVIFs on the
 * page means bitmaps are being evicted and re-decoded.
 */

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "utils/utils.h"
#include "utils/log.h"

#include "kolibrios/kolibri_prof.h"
#include "kolibrios/kolibri_avmod.h"
#include "utils/messages.h"
#include "utils/nsoption.h"
#include "netsurf/bitmap.h"
#include "netsurf/content.h"
#include "content/llcache.h"
#include "content/content.h"
#include "content/content_protected.h"
#include "content/content_factory.h"
#include "desktop/gui_internal.h"
#include "desktop/bitmap.h"

#include "image/image_cache.h"

#include "image/avif.h"

/**
 * Map the frontend's bitmap layout onto the matching avmod byte order.
 *
 * libavif has all four byte orders NetSurf can ask for, so unlike the WebP
 * handler there is never a fallback conversion pass here.
 */
static bool nsavif_rgb_format(enum bitmap_layout layout, enum nska_format *fmt)
{
	switch (layout) {
	case BITMAP_LAYOUT_R8G8B8A8:
		*fmt = NSKA_RGBA;
		return true;
	case BITMAP_LAYOUT_B8G8R8A8:
		*fmt = NSKA_BGRA;
		return true;
	case BITMAP_LAYOUT_A8R8G8B8:
		*fmt = NSKA_ARGB;
		return true;
	case BITMAP_LAYOUT_A8B8G8R8:
		*fmt = NSKA_ABGR;
		return true;
	default:
		return false;
	}
}

/**
 * create a bitmap from avif content.
 */
static struct bitmap *avif_cache_convert_inner(struct content *c);

static struct bitmap *avif_cache_convert(struct content *c)
{
	uint64_t nsk_t0 = nsk_prof_begin();
	struct bitmap *nsk_r = avif_cache_convert_inner(c);
	nsk_prof_end(NSK_PROF_DEC_AVIF, nsk_t0);
	return nsk_r;
}

static struct bitmap *avif_cache_convert_inner(struct content *c)
{
	const struct nska_api *av = nsk_avmod();
	const uint8_t *source_data;
	size_t source_size;
	struct nska_image *img;
	uint32_t width, height;
	bool alpha;
	enum nska_format format;
	char why[160];
	struct bitmap *bitmap = NULL;
	uint8_t *pixels;
	unsigned int bmap_flags;
	bitmap_fmt_t avif_fmt = {
		.layout = bitmap_fmt.layout,
	};

	if (av == NULL) {
		return NULL;
	}

	source_data = content__get_source_data(c, &source_size);

	img = av->decode(source_data, source_size, &width, &height, &alpha,
			 why, sizeof(why));
	if (img == NULL) {
		NSLOG(netsurf, INFO, "avif %s", why);
		return NULL;
	}

	if (!alpha) {
		bmap_flags = BITMAP_OPAQUE;
		/* No alpha, so premultiplication is a no-op and the
		 * frontend's own setting can be claimed unchanged, which
		 * spares bitmap_format_to_client() a whole pass. */
		avif_fmt.pma = bitmap_fmt.pma;
	} else {
		bmap_flags = BITMAP_NONE;
		avif_fmt.pma = bitmap_fmt.pma;
	}

	if (!nsavif_rgb_format(avif_fmt.layout, &format)) {
		/* An 8888 layout this build has no name for. Ask for RGBA and
		 * let bitmap_format_to_client() reorder it. */
		avif_fmt.layout = BITMAP_LAYOUT_R8G8B8A8;
		format = NSKA_RGBA;
	}

	bitmap = guit->bitmap->create(width, height, bmap_flags);
	if (bitmap == NULL) {
		av->close(img);
		return NULL;
	}

	pixels = guit->bitmap->get_buffer(bitmap);
	if (pixels == NULL) {
		guit->bitmap->destroy(bitmap);
		av->close(img);
		return NULL;
	}

	/* Straight into the bitmap: see nska_render() in avmod.c. */
	if (!av->render(img, pixels, guit->bitmap->get_rowstride(bitmap),
			format, avif_fmt.pma, why, sizeof(why))) {
		NSLOG(netsurf, INFO, "avif %s", why);
		guit->bitmap->destroy(bitmap);
		av->close(img);
		return NULL;
	}

	av->close(img);

	bitmap_format_to_client(bitmap, &avif_fmt);
	guit->bitmap->modified(bitmap);

	return bitmap;
}

/**
 * Content create entry point.
 */
static nserror
nsavif_create(const content_handler *handler,
	      lwc_string *imime_type, const struct http_parameter *params,
	      llcache_handle *llcache, const char *fallback_charset,
	      bool quirks, struct content **c)
{
	struct content *avif;
	nserror error;

	avif = calloc(1, sizeof(struct content));
	if (avif == NULL) {
		return NSERROR_NOMEM;
	}

	error = content__init(avif, handler, imime_type, params,
			      llcache, fallback_charset, quirks);
	if (error != NSERROR_OK) {
		free(avif);
		return error;
	}

	*c = avif;

	return NSERROR_OK;
}

static uint32_t nsavif_be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	       ((uint32_t)p[2] << 8) | p[3];
}

/**
 * Find the first box of \a type among the boxes in [p, end).
 *
 * \return true with its payload in [*bp, *bend)
 */
static bool nsavif_box(const uint8_t *p, const uint8_t *end, const char *type,
		const uint8_t **bp, const uint8_t **bend)
{
	while (end - p >= 8) {
		uint64_t len = nsavif_be32(p);
		size_t hdr = 8;

		if (len == 1) {
			if (end - p < 16) {
				return false;
			}
			len = ((uint64_t)nsavif_be32(p + 8) << 32) |
			      nsavif_be32(p + 12);
			hdr = 16;
		} else if (len == 0) {
			len = end - p;
		}
		if (len < hdr || len > (uint64_t)(end - p)) {
			return false;
		}
		if (memcmp(p + 4, type, 4) == 0) {
			*bp = p + hdr;
			*bend = p + len;
			return true;
		}
		p += len;
	}
	return false;
}

/**
 * The intrinsic size without lib/avmod.dll, for when AVIF decoding is off:
 * meta > iprp > ipco > the first ispe. That is the primary item's in every
 * encoder seen so far; a grid image may answer with its tile size instead,
 * which only matters for a picture that is not being drawn anyway.
 *
 * \return false if there is no ispe, and the box is left without a size
 */
static bool nsavif_ispe(const uint8_t *data, size_t size,
		uint32_t *width, uint32_t *height)
{
	const uint8_t *p, *e;

	if (!nsavif_box(data, data + size, "meta", &p, &e) || e - p < 4 ||
	    !nsavif_box(p + 4, e, "iprp", &p, &e) ||	/* meta is a full box */
	    !nsavif_box(p, e, "ipco", &p, &e) ||
	    !nsavif_box(p, e, "ispe", &p, &e) || e - p < 12) {
		return false;
	}

	*width = nsavif_be32(p + 4);			/* ispe is a full box */
	*height = nsavif_be32(p + 8);
	return true;
}

/**
 * Convert the avif source data content.
 *
 * Parses the container only -- enough for the intrinsic size, so the box lays
 * out at once -- and leaves the AV1 frame to the image cache. This is where
 * lib/avmod.dll gets mapped, on the first AVIF of the run.
 *
 * Switched off in settings.cfg (enable_avif:0, or fast_mode), the DLL is not
 * loaded at all: the size comes from nsavif_ispe() and no frame is decoded.
 * Same arrangement as enable_webp.
 */
static bool nsavif_convert(struct content *c)
{
	const struct nska_api *av;
	const uint8_t *data;
	size_t size;
	union content_msg_data msg_data;
	uint32_t width, height;
	char why[160];

	if (nsoption_fast_off(enable_avif) == false) {
		data = content__get_source_data(c, &size);
		if (!nsavif_ispe(data, size, &width, &height)) {
			width = 0;
			height = 0;
		}

		c->width = width;
		c->height = height;
		c->size = 0;

		content_set_ready(c);
		content_set_done(c);

		return true;
	}

	av = nsk_avmod();
	if (av == NULL) {
		msg_data.errordata.errorcode = NSERROR_UNKNOWN;
		msg_data.errordata.errormsg = "AVIF decoder unavailable";
		content_broadcast(c, CONTENT_MSG_ERROR, &msg_data);
		return false;
	}

	data = content__get_source_data(c, &size);

	if (!av->probe(data, size, &width, &height, why, sizeof(why))) {
		NSLOG(netsurf, INFO, "avif header %s", why);
		msg_data.errordata.errorcode = NSERROR_UNKNOWN;
		msg_data.errordata.errormsg = "AVIF parse failed";
		content_broadcast(c, CONTENT_MSG_ERROR, &msg_data);
		return false;
	}

	/* No bit-depth gate here any more. dav1d is built CONFIG_16BPC as well
	 * as CONFIG_8BPC (see build-dav1d.sh), and the avifRGBImage below asks
	 * for depth 8, so libavif does the 10/12 -> 8 conversion on the way to
	 * the 32bpp buffer the plotters want. This used to reject anything but
	 * 8-bit, which cost ikea.com -- Cloudflare Images serves 10-bit AVIF
	 * from an Accept-blind cache -- every photograph on the page. */

	c->width = width;
	c->height = height;
	c->size = (size_t)width * height * 4;

	image_cache_add(c, NULL, avif_cache_convert);

	content_set_ready(c);
	content_set_done(c);
	content_set_status(c, "");

	return true;
}

/**
 * Clone content.
 */
static nserror nsavif_clone(const struct content *old, struct content **newc)
{
	struct content *avif_c;
	nserror error;

	avif_c = calloc(1, sizeof(struct content));
	if (avif_c == NULL) {
		return NSERROR_NOMEM;
	}

	error = content__clone(old, avif_c);
	if (error != NSERROR_OK) {
		content_destroy(avif_c);
		return error;
	}

	/* re-convert if the content is ready */
	if ((old->status == CONTENT_STATUS_READY) ||
	    (old->status == CONTENT_STATUS_DONE)) {
		if (content__clone_convert(avif_c) == false) {
			content_destroy(avif_c);
			return NSERROR_CLONE_FAILED;
		}
	}

	*newc = avif_c;

	return NSERROR_OK;
}

static const content_handler nsavif_content_handler = {
	.create = nsavif_create,
	.data_complete = nsavif_convert,
	.destroy = image_cache_destroy,
	.redraw = image_cache_redraw,
	.clone = nsavif_clone,
	.get_internal = image_cache_get_internal,
	.type = image_cache_content_type,
	.is_opaque = image_cache_is_opaque,
	.no_share = false,
};

static const char *nsavif_types[] = {
	"image/avif",
};

CONTENT_FACTORY_REGISTER_TYPES(nsavif, nsavif_types, nsavif_content_handler);

/*
 * Copyright 2026 NetSurf KolibriOS port
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * Raster images embedded in an SVG -- see svg_raster.h.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <strings.h>

#include "utils/errors.h"
#include "utils/log.h"
#include "utils/nsurl.h"
#include "netsurf/bitmap.h"
#include "netsurf/content.h"
#include "content/hlcache.h"
#include "desktop/gui_internal.h"

#include "image/png.h"
#include "image/svg_raster.h"

/* Enough for the handful of photographs one drawing embeds; a mock-up of a
 * phone screen is one image, a "how it works" strip is three or four. */
#define SVG_RASTER_CACHE 6

struct svg_raster_ent {
	uint32_t hash;		/**< of the href; 0 = free slot */
	size_t len;		/**< href length, part of the key */
	struct bitmap *bitmap;	/**< owned unless #handle is set */
	unsigned int used;	/**< LRU stamp */
	bool failed;		/**< decode was tried and did not work */
	/* An http(s) href is fetched through the high-level cache; the
	 * bitmap then belongs to the content behind this handle and lives
	 * exactly as long as the handle is held. */
	struct hlcache_handle *handle;
	bool pending;		/**< fetch started, nothing to show yet */
};

/* gui.c: every window's whole area is queued for a repaint -- the raster
 * has no idea which page's SVG asked for it, and speedtest's gauge asks
 * from a diagram that is thrown away and re-serialised on every tick. */
void nsk_gui_invalidate_all(void);

static void svg_raster_ent_clear(struct svg_raster_ent *e)
{
	if (e->handle != NULL) {
		hlcache_handle_release(e->handle);
		e->handle = NULL;
	} else if (e->bitmap != NULL) {
		guit->bitmap->destroy(e->bitmap);
	}
	e->bitmap = NULL;
	e->hash = 0;
	e->len = 0;
	e->used = 0;
	e->failed = false;
	e->pending = false;
}

/**
 * Completion of an external raster's fetch. The entry is stable storage
 * (a slot in the static cache), and eviction releases the handle first,
 * which stops these callbacks -- so \a pw is live when this runs.
 */
static nserror svg_raster_fetch_cb(struct hlcache_handle *h,
		const hlcache_event *event, void *pw)
{
	struct svg_raster_ent *e = pw;

	switch (event->type) {
	case CONTENT_MSG_DONE:
		e->pending = false;
		if (content_get_http_code(h) < 400)
			e->bitmap = content_get_bitmap(h);
		e->failed = e->bitmap == NULL;
		NSLOG(netsurf, INFO, "svg: external raster %s",
		      e->failed ? "failed" : "ready");
		if (!e->failed)
			nsk_gui_invalidate_all();
		break;

	case CONTENT_MSG_ERROR:
		e->pending = false;
		e->failed = true;
		hlcache_handle_release(h);
		e->handle = NULL;
		break;

	default:
		break;
	}

	return NSERROR_OK;
}

/**
 * Start fetching an http(s) href into \a e. Only absolute URLs: svgtiny
 * hands the attribute over verbatim and the diagram's base is not known
 * here, and the design-tool exports that reference a CDN write it in full.
 */
static void svg_raster_fetch(struct svg_raster_ent *e, const char *href)
{
	nsurl *url = NULL;

	if (strncasecmp(href, "http://", 7) != 0 &&
			strncasecmp(href, "https://", 8) != 0) {
		e->failed = true;
		return;
	}
	if (nsurl_create(href, &url) != NSERROR_OK) {
		e->failed = true;
		return;
	}
	if (hlcache_handle_retrieve(url, 0, NULL, NULL,
			svg_raster_fetch_cb, e, NULL,
			CONTENT_IMAGE, &e->handle) != NSERROR_OK) {
		e->handle = NULL;
		e->failed = true;
	} else {
		e->pending = true;
	}
	nsurl_unref(url);
}

static struct svg_raster_ent svg_raster_cache[SVG_RASTER_CACHE];
static unsigned int svg_raster_clock;

/**
 * Key hash of an href.
 *
 * Only the head and tail are read: the string is a whole base64 bitmap, and
 * hashing all of it on every redraw would cost as much as the lookup saves.
 * Two different images differ within a few dozen bytes of the PNG header --
 * and the length is part of the key as well.
 */
static uint32_t svg_raster_hash(const char *s, size_t len)
{
	uint32_t h = 2166136261u;
	size_t i, n = len < 128 ? len : 128;

	for (i = 0; i < n; i++) {
		h ^= (unsigned char) s[i];
		h *= 16777619u;
	}
	for (i = len > 128 ? len - 128 : n; i < len; i++) {
		h ^= (unsigned char) s[i];
		h *= 16777619u;
	}
	h ^= (uint32_t) len;
	h *= 16777619u;

	/* Zero marks a free slot. */
	return h != 0 ? h : 1;
}

static int svg_raster_b64val(unsigned char c)
{
	if (c >= 'A' && c <= 'Z')
		return c - 'A';
	if (c >= 'a' && c <= 'z')
		return c - 'a' + 26;
	if (c >= '0' && c <= '9')
		return c - '0' + 52;
	if (c == '+')
		return 62;
	if (c == '/')
		return 63;
	if (c == '=')
		return -2;	/* padding */

	return -1;		/* whitespace and anything else: skip */
}

/**
 * Decode base64 into a freshly allocated buffer.
 *
 * \param s    base64 text
 * \param len  its length
 * \param out  receives the byte count
 * \return the bytes (caller frees), or NULL
 */
static uint8_t *svg_raster_b64(const char *s, size_t len, size_t *out)
{
	uint8_t *buf = malloc(len / 4 * 3 + 4);
	size_t n = 0, i;
	uint32_t acc = 0;
	int bits = 0;

	if (buf == NULL)
		return NULL;

	for (i = 0; i < len; i++) {
		int v = svg_raster_b64val((unsigned char) s[i]);

		if (v == -2)
			break;
		if (v < 0)
			continue;
		acc = (acc << 6) | (uint32_t) v;
		bits += 6;
		if (bits >= 8) {
			bits -= 8;
			buf[n++] = (uint8_t) ((acc >> bits) & 0xff);
		}
	}

	*out = n;

	return buf;
}

/**
 * Decode one href. Only `data:` URIs are handled -- an SVG that references an
 * external bitmap would need a fetch, and nothing in the wild does it.
 */
static struct bitmap *svg_raster_decode(const char *href)
{
	const char *comma;
	struct bitmap *bm = NULL;
	uint8_t *bytes;
	size_t nbytes = 0;

	if (href == NULL || strncasecmp(href, "data:", 5) != 0)
		return NULL;

	comma = strchr(href, ',');
	if (comma == NULL)
		return NULL;

	/* Only base64 payloads: a percent-encoded raster is not a thing any
	 * exporter emits, and an inline `data:image/svg+xml` would need a
	 * recursive parse rather than a decode. */
	if (comma - href < 7 ||
			strncasecmp(comma - 7, ";base64", 7) != 0)
		return NULL;

	bytes = svg_raster_b64(comma + 1, strlen(comma + 1), &nbytes);
	if (bytes == NULL)
		return NULL;

	if (nbytes > 8 && memcmp(bytes, "\x89PNG\r\n\x1a\n", 8) == 0) {
		bm = nspng_decode_buffer(bytes, nbytes);
	} else {
		/* JPEG and the rest would each need their decoder wired up
		 * the same way; every design-tool export is PNG. */
		NSLOG(netsurf, INFO,
		      "svg: embedded image is not PNG (%02x %02x), skipped",
		      nbytes > 0 ? bytes[0] : 0, nbytes > 1 ? bytes[1] : 0);
	}

	free(bytes);

	return bm;
}

/* exported interface documented in image/svg_raster.h */
struct bitmap *svg_raster_get(const char *href)
{
	uint32_t hash;
	size_t len;
	unsigned int i, victim = 0;

	if (href == NULL)
		return NULL;

	len = strlen(href);
	hash = svg_raster_hash(href, len);

	for (i = 0; i < SVG_RASTER_CACHE; i++) {
		if (svg_raster_cache[i].hash == hash &&
				svg_raster_cache[i].len == len) {
			svg_raster_cache[i].used = ++svg_raster_clock;
			return svg_raster_cache[i].bitmap;
		}
	}

	/* Least recently used slot; a free one is used first because its
	 * stamp is zero. */
	for (i = 1; i < SVG_RASTER_CACHE; i++) {
		if (svg_raster_cache[i].used < svg_raster_cache[victim].used)
			victim = i;
	}
	svg_raster_ent_clear(&svg_raster_cache[victim]);

	svg_raster_cache[victim].hash = hash;
	svg_raster_cache[victim].len = len;
	svg_raster_cache[victim].used = ++svg_raster_clock;

	if (strncasecmp(href, "data:", 5) == 0) {
		svg_raster_cache[victim].bitmap = svg_raster_decode(href);
		svg_raster_cache[victim].failed =
				svg_raster_cache[victim].bitmap == NULL;
	} else {
		/* Answered NULL now; the completion repaints, and the next
		 * lookup finds the bitmap in this slot. */
		svg_raster_fetch(&svg_raster_cache[victim], href);
	}

	return svg_raster_cache[victim].bitmap;
}

/* exported interface documented in image/svg_raster.h */
void svg_raster_flush(void)
{
	unsigned int i;

	for (i = 0; i < SVG_RASTER_CACHE; i++)
		svg_raster_ent_clear(&svg_raster_cache[i]);
}

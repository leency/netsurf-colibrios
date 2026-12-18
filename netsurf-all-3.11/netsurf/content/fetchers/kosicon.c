/*
 * ColibriOS "kosicon:" scheme fetcher.
 *
 * A "kosicon:N" URL resolves to system icon number N from the "ICONS18"
 * shared-memory strip (18x18, 32-bit BGRA, icon N at offset 18*18*4*N),
 * returned as an 18x18 32-bpp BMP. Used by the <kosicon n=X> element via the
 * normal replaced-image path, mirroring the ColibriOS WebView browser.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdarg.h>
#include <stdlib.h>
#include <stdio.h>
#include <sys/ksys.h>
#include <libwapcaplet/libwapcaplet.h>

#include "utils/errors.h"
#include "utils/nsurl.h"
#include "utils/utils.h"
#include "utils/log.h"
#include "utils/ring.h"

#include "content/fetch.h"
#include "content/fetchers.h"
#include "content/fetchers/kosicon.h"

#define KOSICON_DIM   18
#define KOSICON_PIXELS (KOSICON_DIM * KOSICON_DIM)
#define KOSICON_BYTES  (KOSICON_PIXELS * 4)   /* one icon: 18x18 BGRA */
#define BMP_HEADER_LEN 54

struct fetch_kosicon_context {
	struct fetch *parent_fetch;
	nsurl *url;

	uint8_t *data;		/* the built BMP */
	size_t datalen;

	bool aborted;
	bool locked;

	struct fetch_kosicon_context *r_next, *r_prev;
};

static struct fetch_kosicon_context *ring = NULL;

static bool fetch_kosicon_initialise(lwc_string *scheme)
{
	return true;
}

static void fetch_kosicon_finalise(lwc_string *scheme)
{
}

static bool fetch_kosicon_can_fetch(const nsurl *url)
{
	return true;
}

static void fetch_kosicon_send_callback(const fetch_msg *msg,
		struct fetch_kosicon_context *c)
{
	c->locked = true;
	fetch_send_callback(msg, c->parent_fetch);
	c->locked = false;
}

static void fetch_kosicon_send_header(struct fetch_kosicon_context *ctx,
		const char *fmt, ...)
{
	char header[64];
	fetch_msg msg;
	va_list ap;
	int len;

	va_start(ap, fmt);
	len = vsnprintf(header, sizeof(header), fmt, ap);
	va_end(ap);

	if (len >= (int)sizeof(header) || len < 0)
		return;

	msg.type = FETCH_HEADER;
	msg.data.header_or_data.len = len;
	msg.data.header_or_data.buf = (const uint8_t *)header;
	fetch_kosicon_send_callback(&msg, ctx);
}

static void *fetch_kosicon_setup(struct fetch *parent_fetch, nsurl *url,
		bool only_2xx, bool downgrade_tls, const char *post_urlenc,
		const struct fetch_multipart_data *post_multipart,
		const char **headers)
{
	struct fetch_kosicon_context *ctx = calloc(1, sizeof(*ctx));

	if (ctx == NULL)
		return NULL;

	ctx->parent_fetch = parent_fetch;
	ctx->url = nsurl_ref(url);

	RING_INSERT(ring, ctx);

	return ctx;
}

static bool fetch_kosicon_start(void *ctx)
{
	return true;
}

static void fetch_kosicon_free(void *ctx)
{
	struct fetch_kosicon_context *c = ctx;

	nsurl_unref(c->url);
	free(c->data);
	free(c);
}

static void fetch_kosicon_abort(void *ctx)
{
	struct fetch_kosicon_context *c = ctx;

	/* Just flag; the poll loop performs the cleanup. */
	c->aborted = true;
}

static void put_le16(uint8_t *p, unsigned v)
{
	p[0] = (uint8_t)(v & 0xff);
	p[1] = (uint8_t)((v >> 8) & 0xff);
}

static void put_le32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v & 0xff);
	p[1] = (uint8_t)((v >> 8) & 0xff);
	p[2] = (uint8_t)((v >> 16) & 0xff);
	p[3] = (uint8_t)((v >> 24) & 0xff);
}

/* Build an 18x18 32-bpp BMP for icon N into c->data. Returns false if the
 * ICONS18 area is missing or N is out of range. */
static bool fetch_kosicon_build(struct fetch_kosicon_context *c)
{
	const char *num;
	long n;
	char shm_name[] = "ICONS18";	/* mutable: ksys API takes char* */
	char *icons = NULL;
	int shm_size;
	unsigned maxicon;
	const uint8_t *src;
	uint8_t *bmp, *body;
	int row, col;

	/* "kosicon:N" -> N */
	num = nsurl_access(c->url);
	if (num == NULL)
		return false;
	num += SLEN("kosicon:");
	n = strtol(num, NULL, 10);
	if (n < 0)
		return false;

	/* Open the shared 18x18 icon strip (fn 68.22). Returns size in EDX. */
	shm_size = _ksys_shm_open(shm_name, KSYS_SHM_OPEN | KSYS_SHM_READ,
				  0, &icons);
	if (icons == NULL || shm_size <= 0)
		return false;

	maxicon = (unsigned)shm_size / KOSICON_BYTES;
	if ((unsigned long)n >= maxicon) {
		_ksys_shm_close(shm_name);
		return false;
	}
	src = (const uint8_t *)icons + (size_t)KOSICON_BYTES * (size_t)n;

	bmp = malloc(BMP_HEADER_LEN + KOSICON_BYTES);
	if (bmp == NULL) {
		_ksys_shm_close(shm_name);
		return false;
	}
	memset(bmp, 0, BMP_HEADER_LEN);

	/* BITMAPFILEHEADER (14 bytes) */
	bmp[0] = 'B';
	bmp[1] = 'M';
	put_le32(bmp + 2, (uint32_t)(BMP_HEADER_LEN + KOSICON_BYTES));
	put_le32(bmp + 10, BMP_HEADER_LEN);		/* pixel data offset */

	/* BITMAPINFOHEADER (40 bytes) */
	put_le32(bmp + 14, 40);				/* header size */
	put_le32(bmp + 18, KOSICON_DIM);		/* width */
	put_le32(bmp + 22, KOSICON_DIM);		/* height (positive = bottom-up) */
	put_le16(bmp + 26, 1);				/* planes */
	put_le16(bmp + 28, 32);				/* bpp */
	put_le32(bmp + 30, 0);				/* BI_RGB */
	put_le32(bmp + 34, KOSICON_BYTES);		/* image size */

	/* Pixels: the shm rows are top-down BGRA; a positive-height BMP is
	 * bottom-up, so emit row (DIM-1-row). Force opaque alpha -- the icons
	 * are effectively RGB, exactly as WebView blits them. */
	body = bmp + BMP_HEADER_LEN;
	for (row = 0; row < KOSICON_DIM; row++) {
		const uint8_t *s = src + (size_t)row * KOSICON_DIM * 4;
		uint8_t *d = body +
			(size_t)(KOSICON_DIM - 1 - row) * KOSICON_DIM * 4;
		for (col = 0; col < KOSICON_DIM; col++) {
			d[0] = s[0];		/* B */
			d[1] = s[1];		/* G */
			d[2] = s[2];		/* R */
			d[3] = 0xff;		/* A (opaque) */
			s += 4;
			d += 4;
		}
	}

	_ksys_shm_close(shm_name);

	c->data = bmp;
	c->datalen = BMP_HEADER_LEN + KOSICON_BYTES;
	return true;
}

static void fetch_kosicon_poll(lwc_string *scheme)
{
	fetch_msg msg;
	struct fetch_kosicon_context *c, *save_ring = NULL;

	while (ring != NULL) {
		c = ring;
		RING_REMOVE(ring, c);

		/* Skip locked (re-entrancy) fetches. */
		if (c->locked == true) {
			RING_INSERT(save_ring, c);
			continue;
		}

		if (c->aborted == false && fetch_kosicon_build(c) == true) {
			fetch_set_http_code(c->parent_fetch, 200);

			fetch_kosicon_send_header(c, "Content-Type: image/bmp");

			if (c->aborted == false)
				fetch_kosicon_send_header(c,
					"Content-Length: %u",
					(unsigned)c->datalen);

			if (c->aborted == false) {
				fetch_kosicon_send_header(c, "Cache-Control: "
						"max-age=31536000");
			}

			if (c->aborted == false) {
				msg.type = FETCH_DATA;
				msg.data.header_or_data.buf = c->data;
				msg.data.header_or_data.len = c->datalen;
				fetch_kosicon_send_callback(&msg, c);
			}

			if (c->aborted == false) {
				msg.type = FETCH_FINISHED;
				fetch_kosicon_send_callback(&msg, c);
			}
		} else if (c->aborted == false) {
			msg.type = FETCH_ERROR;
			msg.data.error = "kosicon: icon unavailable";
			fetch_kosicon_send_callback(&msg, c);
		}

		fetch_remove_from_queues(c->parent_fetch);
		fetch_free(c->parent_fetch);
	}

	ring = save_ring;
}

nserror fetch_kosicon_register(void)
{
	lwc_string *scheme;
	lwc_error le;
	const struct fetcher_operation_table ops = {
		.initialise = fetch_kosicon_initialise,
		.acceptable = fetch_kosicon_can_fetch,
		.setup = fetch_kosicon_setup,
		.start = fetch_kosicon_start,
		.abort = fetch_kosicon_abort,
		.free = fetch_kosicon_free,
		.poll = fetch_kosicon_poll,
		.finalise = fetch_kosicon_finalise,
	};

	le = lwc_intern_string("kosicon", SLEN("kosicon"), &scheme);
	if (le != lwc_error_ok)
		return NSERROR_NOMEM;

	return fetcher_add(scheme, &ops);
}

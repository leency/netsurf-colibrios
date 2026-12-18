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
 * lib/avmod.dll: libavif + dav1d behind the table of kolibri_avmod.h.
 *
 * Built by build-avmod.sh, not by the browser's make. The browser's image
 * handler (content/handlers/image/avif.c) calls this through nsk_avmod().
 */

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <avif/avif.h>

#include "kolibrios/kolibri_avmod.h"

/* See the same variable in ffmod.c: data cannot come through the import
 * table, so the browser passes its pointer in nska_get_api(). */
char *__ctype_ptr__;

/* libavif.a was compiled without -DSTATIC_LIBC, so newlib's <ctype.h>
 * declared that pointer dllimport there and its isdigit() reads it through
 * this slot. Defined here it resolves inside the DLL, to the copy above. */
char **nska_imp_ctype_ptr __asm__("__imp____ctype_ptr__") = &__ctype_ptr__;

/**
 * Create a decoder pinned to this port's constraints.
 *
 * maxThreads 1 is not a preference: the dav1d underneath is built against a
 * no-op pthread shim (see build-dav1d.sh), and asking for more would make
 * dav1d_open() fail outright.
 *
 * strictFlags off because the strict mode rejects files that decode perfectly
 * well -- most usefully the ones whose alpha item omits the `auxC` essential
 * property, which several CDN encoders still emit.
 */
static avifDecoder *nska_decoder(const uint8_t *data, size_t size,
		char *why, size_t why_len)
{
	avifDecoder *dec = avifDecoderCreate();

	if (dec == NULL) {
		snprintf(why, why_len, "no memory for a decoder");
		return NULL;
	}

	dec->maxThreads = 1;
	dec->strictFlags = AVIF_STRICT_DISABLED;
	dec->ignoreExif = AVIF_TRUE;
	dec->ignoreXMP = AVIF_TRUE;

	if (avifDecoderSetIOMemory(dec, data, size) != AVIF_RESULT_OK) {
		snprintf(why, why_len, "no memory for the source");
		avifDecoderDestroy(dec);
		return NULL;
	}

	return dec;
}

static void nska_why(char *why, size_t why_len, const char *what,
		avifResult res, const avifDecoder *dec)
{
	snprintf(why, why_len, "%s: %s (%s)", what, avifResultToString(res),
		 dec != NULL ? dec->diag.error : "");
}

static bool nska_probe(const uint8_t *data, size_t len,
		uint32_t *width, uint32_t *height, char *why, size_t why_len)
{
	avifDecoder *dec;
	avifResult res;

	dec = nska_decoder(data, len, why, why_len);
	if (dec == NULL) {
		return false;
	}

	/* avifDecoderParse reads the item properties (`ispe` and friends);
	 * it does not touch dav1d. */
	res = avifDecoderParse(dec);
	if (res != AVIF_RESULT_OK) {
		nska_why(why, why_len, "parse", res, dec);
		avifDecoderDestroy(dec);
		return false;
	}

	*width = dec->image->width;
	*height = dec->image->height;

	avifDecoderDestroy(dec);

	return true;
}

static struct nska_image *nska_decode(const uint8_t *data, size_t len,
		uint32_t *width, uint32_t *height, bool *alpha,
		char *why, size_t why_len)
{
	avifDecoder *dec;
	avifResult res;

	dec = nska_decoder(data, len, why, why_len);
	if (dec == NULL) {
		return NULL;
	}

	res = avifDecoderParse(dec);
	if (res != AVIF_RESULT_OK) {
		nska_why(why, why_len, "parse", res, dec);
		avifDecoderDestroy(dec);
		return NULL;
	}

	res = avifDecoderNextImage(dec);
	if (res != AVIF_RESULT_OK) {
		nska_why(why, why_len, "decode", res, dec);
		avifDecoderDestroy(dec);
		return NULL;
	}

	*width = dec->image->width;
	*height = dec->image->height;
	*alpha = dec->alphaPresent != 0;

	return (struct nska_image *) dec;
}

static bool nska_render(struct nska_image *img, uint8_t *dst, size_t stride,
		enum nska_format format, bool premultiplied,
		char *why, size_t why_len)
{
	avifDecoder *dec = (avifDecoder *) img;
	avifRGBImage rgb;
	avifResult res;
	avifRGBFormat want;

	switch (format) {
	case NSKA_BGRA:
		want = AVIF_RGB_FORMAT_BGRA;
		break;
	case NSKA_ARGB:
		want = AVIF_RGB_FORMAT_ARGB;
		break;
	case NSKA_ABGR:
		want = AVIF_RGB_FORMAT_ABGR;
		break;
	default:
		want = AVIF_RGB_FORMAT_RGBA;
		break;
	}

	/* SetDefaults fills in width/height/depth from the decoded image and
	 * would also pick a format, so it has to run before the fields we care
	 * about are set. */
	avifRGBImageSetDefaults(&rgb, dec->image);
	rgb.format = want;
	rgb.depth = 8;
	rgb.maxThreads = 1;
	rgb.alphaPremultiplied = premultiplied ? AVIF_TRUE : AVIF_FALSE;
	/* Write straight into the browser's bitmap rather than into a buffer
	 * of libavif's own: on this target the extra full-image copy is not
	 * noise. */
	rgb.pixels = dst;
	rgb.rowBytes = stride;

	res = avifImageYUVToRGB(dec->image, &rgb);
	if (res != AVIF_RESULT_OK) {
		nska_why(why, why_len, "yuv->rgb", res, NULL);
		return false;
	}

	return true;
}

static void nska_close(struct nska_image *img)
{
	if (img != NULL) {
		avifDecoderDestroy((avifDecoder *) img);
	}
}

static const struct nska_api nska_api = {
	.abi = NSKA_ABI,

	.probe = nska_probe,
	.decode = nska_decode,
	.render = nska_render,
	.close = nska_close,
};


/* The one export; see nska_get_api_fn in kolibri_avmod.h. */
__declspec(dllexport) const struct nska_api *
nska_get_api(const struct nska_host *host)
{
	if (host == NULL || host->abi != NSKA_ABI ||
			host->ctype_ptr == NULL) {
		return NULL;
	}

	__ctype_ptr__ = host->ctype_ptr;

	return &nska_api;
}


/* The PE entry point the linker wants. The browser's loader never calls it. */
int nska_entry(void)
{
	return 1;
}

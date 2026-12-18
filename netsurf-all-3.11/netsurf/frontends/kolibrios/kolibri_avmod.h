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
 * The interface between the browser and lib/avmod.dll, the AVIF decoder.
 *
 * libavif and dav1d are about 1.1 MB of the binary and only AVIF images use
 * them, so they live in a PE DLL next to res/ that the browser maps on the
 * first AVIF (kolibri_avmod.c), with the same loader and the same imported C
 * library as lib/ffmod.dll -- kolibri_ffmod.h says why, kolibri_pedll.c how.
 * build-avmod.sh generates avmod_imports.h, which kolibri_ffmod_host.c binds
 * alongside ffmod's list.
 *
 * The interface is deliberately coarse -- probe, decode, render, close -- so
 * nothing of libavif's structures crosses it. Both sides are compiled from
 * this header; NSKA_ABI has to change whenever anything in it does.
 */

#ifndef NETSURF_KOLIBRIOS_AVMOD_H
#define NETSURF_KOLIBRIOS_AVMOD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define NSKA_ABI 1

/** File name under <exe dir>/lib/. */
#define NSKA_DLL_NAME "avmod.dll"

/** The DLL's one export. */
#define NSKA_ENTRY "nska_get_api"

/** Byte order of the 32bpp pixels render() writes. */
enum nska_format {
	NSKA_RGBA,
	NSKA_BGRA,
	NSKA_ARGB,
	NSKA_ABGR,
};

/** What the browser hands the DLL. */
struct nska_host {
	unsigned abi;

	/** newlib's ctype table pointer: data, which the import table
	 * cannot carry (see ffmod.c). */
	char *ctype_ptr;
};

/** A decoded, not yet converted, frame. Opaque to the browser. */
struct nska_image;

struct nska_api {
	unsigned abi;

	/** Parse the container only: the intrinsic size, no AV1 decode. */
	bool (*probe)(const uint8_t *data, size_t len,
			uint32_t *width, uint32_t *height,
			char *why, size_t why_len);

	/** Parse and decode the first frame (a sequence is shown as its
	 * first frame, see avif.c). */
	struct nska_image *(*decode)(const uint8_t *data, size_t len,
			uint32_t *width, uint32_t *height, bool *alpha,
			char *why, size_t why_len);

	/** Convert the frame to 8-bit 32bpp pixels at \a dst. */
	bool (*render)(struct nska_image *img, uint8_t *dst, size_t stride,
			enum nska_format format, bool premultiplied,
			char *why, size_t why_len);

	void (*close)(struct nska_image *img);
};

/**
 * The DLL's entry point: check the ABI, take what the host passes, and hand
 * back the function table.
 *
 * \return The table, or NULL if \a host speaks another NSKA_ABI
 */
typedef const struct nska_api *(*nska_get_api_fn)(
		const struct nska_host *host);

/**
 * Browser side: the DLL's table, mapping it on the first call. NULL if it
 * cannot be loaded, which is said once in the log and then for good.
 */
const struct nska_api *nsk_avmod(void);

#endif

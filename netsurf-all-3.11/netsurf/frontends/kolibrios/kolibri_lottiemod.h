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
 * The interface between the browser and lib/lottiemod.dll, the Lottie
 * renderer behind Telegram's .tgs stickers (content/handlers/image/tgs.c).
 *
 * rlottie is C++ and drags libstdc++ in, so like avmod.dll it is a PE DLL
 * mapped on first use (kolibri_lottiemod.c) with the C library imported from
 * the browser (kolibri_ffmod_host.c). build-lottiemod.sh builds it.
 *
 * The browser gunzips the .tgs; the DLL takes the Lottie JSON. Both sides are
 * compiled from this header; NSKL_ABI has to change whenever anything in it
 * does.
 */

#ifndef NETSURF_KOLIBRIOS_LOTTIEMOD_H
#define NETSURF_KOLIBRIOS_LOTTIEMOD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define NSKL_ABI 1

/** File name under <exe dir>/lib/. */
#define NSKL_DLL_NAME "lottiemod.dll"

/** The DLL's one export. */
#define NSKL_ENTRY "nskl_get_api"

/** What the browser hands the DLL. */
struct nskl_host {
	unsigned abi;

	/** newlib's ctype table pointer (see avmod.c). */
	char *ctype_ptr;
};

/** A parsed animation. Opaque to the browser. */
struct nskl_anim;

struct nskl_api {
	unsigned abi;

	/** Parse Lottie JSON; \a json must be NUL-terminated. */
	struct nskl_anim *(*load)(const char *json,
			uint32_t *width, uint32_t *height,
			uint32_t *frames, double *fps);

	/** Render frame \a frame scaled to \a w x \a h into \a dst: 32bpp,
	 * premultiplied, bytes B G R A (rlottie's ARGB32 word). */
	void (*render)(struct nskl_anim *anim, uint32_t frame,
			uint8_t *dst, uint32_t w, uint32_t h, size_t stride);

	void (*close)(struct nskl_anim *anim);
};

typedef const struct nskl_api *(*nskl_get_api_fn)(
		const struct nskl_host *host);

/**
 * Browser side: the DLL's table, mapping it on the first call. NULL if it
 * cannot be loaded, which is said once in the log and then for good.
 */
const struct nskl_api *nsk_lottiemod(void);

#endif

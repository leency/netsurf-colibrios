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
 * The interface between the browser and lib/ffmod.dll, the <video> decoder.
 *
 * ffmpeg is over a quarter of the binary and most pages never touch it, so it
 * lives in a PE DLL next to res/ that the browser maps on the first
 * nsk_media_open() (kolibri_media.c) with its own loader (kolibri_pedll.c).
 * The DLL imports its C library from the browser -- kolibri_ffmod_host.c,
 * over the list build-ffmod.sh generates into ffmod_imports.h -- so both
 * share one heap, one errno and one set of allocator wrappers.
 *
 * Both sides are compiled from this header. NSKM_ABI has to change whenever
 * anything in it does: an old DLL left next to a new browser is exactly what
 * a deploy that forgot one of the two produces, and it must be refused rather
 * than called through a table of a different shape.
 */

#ifndef NETSURF_KOLIBRIOS_FFMOD_H
#define NETSURF_KOLIBRIOS_FFMOD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "kolibrios/kolibri_media.h"

#define NSKM_ABI 3

/** File name under <exe dir>/lib/. */
#define NSKM_DLL_NAME "ffmod.dll"

/** The DLL's one export. */
#define NSKM_ENTRY "nskm_get_api"

/** What the browser hands the DLL. */
struct nskm_host {
	unsigned abi;

	/** newlib's ctype table pointer. It is DATA, which the import table
	 * cannot carry the way it carries functions (see ffmod.c). */
	char *ctype_ptr;
};

/** The nsk_media_* functions of kolibri_media.h, less can_play, which the
 * browser answers itself so canPlayType() never loads the DLL. */
struct nskm_api {
	unsigned abi;

	struct nsk_media *(*open)(const uint8_t *data, size_t len);
	void (*close)(struct nsk_media *m);
	int (*width)(const struct nsk_media *m);
	int (*height)(const struct nsk_media *m);
	bool (*has_alpha)(const struct nsk_media *m);
	double (*duration)(const struct nsk_media *m);
	double (*position)(const struct nsk_media *m);
	bool (*ended)(const struct nsk_media *m);
	bool (*advance)(struct nsk_media *m, double upto);
	bool (*render)(struct nsk_media *m, uint8_t *dst, int stride,
			int dst_w, int dst_h, enum nsk_media_layout layout);
	bool (*seek)(struct nsk_media *m, double secs);

	bool (*has_audio)(const struct nsk_media *m);
	bool (*audio_start)(struct nsk_media *m, double at);
	void (*audio_stop)(struct nsk_media *m);
	void (*audio_feed)(struct nsk_media *m);
	double (*audio_clock)(struct nsk_media *m);

	/* ABI 2: a source that is still arriving (kolibri_media.h). */
	struct nsk_media *(*open_stream)(const uint8_t *data, size_t len,
			size_t total);
	void (*feed)(struct nsk_media *m, const uint8_t *data, size_t len,
			bool complete);

	/* ABI 3: Media Source Extensions (kolibri_media.h, ffmod/ffmse.c). */
	struct nsk_mse *(*mse_new)(void);
	void (*mse_free)(struct nsk_mse *mse);
	int (*mse_add_source)(struct nsk_mse *mse);
	void (*mse_remove_source)(struct nsk_mse *mse, int sb);
	int (*mse_append)(struct nsk_mse *mse, int sb, const uint8_t *data,
			size_t len, struct nsk_mse_append *io);
	void (*mse_abort)(struct nsk_mse *mse, int sb);
	void (*mse_remove)(struct nsk_mse *mse, int sb, double start,
			double end);
	int (*mse_buffered)(struct nsk_mse *mse, int sb, double *ranges,
			int max);
	void (*mse_set_duration)(struct nsk_mse *mse, double duration);
	void (*mse_set_eos)(struct nsk_mse *mse, bool eos);
	unsigned (*mse_state)(struct nsk_mse *mse, int *width, int *height);
	struct nsk_media *(*open_mse)(struct nsk_mse *mse);
	double (*buffered_until)(struct nsk_media *m, double t);
	bool (*audio_seek)(struct nsk_media *m, double secs);
};

/**
 * The DLL's entry point: check the ABI, take what the host passes, and hand
 * back the function table.
 *
 * \return The table, or NULL if \a host speaks another NSKM_ABI
 */
typedef const struct nskm_api *(*nskm_get_api_fn)(
		const struct nskm_host *host);

/**
 * Browser side: the address of a C library symbol the DLL imports, or NULL
 * if it is not one this build provides (kolibri_ffmod_host.c). Shaped as a
 * nsk_pedll_resolve_fn.
 */
void *nskm_host_symbol(const char *dll, const char *name);

#endif

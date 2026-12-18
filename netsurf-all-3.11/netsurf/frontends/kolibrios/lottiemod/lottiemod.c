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
 * lib/lottiemod.dll: rlottie behind the table in kolibri_lottiemod.h.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <rlottie_capi.h>

#include "kolibrios/kolibri_lottiemod.h"

char *__ctype_ptr__;

char **nskl_imp_ctype_ptr __asm__("__imp____ctype_ptr__") = &__ctype_ptr__;

/* dll.lds collects .ctors between these; nothing runs them for us. */
typedef void (*nskl_ctor_fn)(void);
extern nskl_ctor_fn __CTOR_LIST__[];

static void nskl_run_ctors(void)
{
	size_t n = 0;

	while (__CTOR_LIST__[n + 1] != NULL) {
		n++;
	}
	while (n > 0) {
		__CTOR_LIST__[n--]();
	}
}

static struct nskl_anim *nskl_load(const char *json,
		uint32_t *width, uint32_t *height,
		uint32_t *frames, double *fps)
{
	Lottie_Animation *a = lottie_animation_from_data(json, "", "");
	size_t w = 0, h = 0;

	if (a == NULL) {
		return NULL;
	}

	lottie_animation_get_size(a, &w, &h);
	*width = w;
	*height = h;
	*frames = lottie_animation_get_totalframe(a);
	*fps = lottie_animation_get_framerate(a);

	return (struct nskl_anim *) a;
}

static void nskl_render(struct nskl_anim *anim, uint32_t frame,
		uint8_t *dst, uint32_t w, uint32_t h, size_t stride)
{
	lottie_animation_render((Lottie_Animation *) anim, frame,
			(uint32_t *) dst, w, h, stride);
}

static void nskl_close(struct nskl_anim *anim)
{
	if (anim != NULL) {
		lottie_animation_destroy((Lottie_Animation *) anim);
	}
}

static const struct nskl_api nskl_api = {
	.abi = NSKL_ABI,

	.load = nskl_load,
	.render = nskl_render,
	.close = nskl_close,
};


/* The one export; see nskl_get_api_fn in kolibri_lottiemod.h. */
__declspec(dllexport) const struct nskl_api *
nskl_get_api(const struct nskl_host *host)
{
	static bool ctors_done;

	if (host == NULL || host->abi != NSKL_ABI ||
			host->ctype_ptr == NULL) {
		return NULL;
	}

	__ctype_ptr__ = host->ctype_ptr;

	if (!ctors_done) {
		ctors_done = true;
		nskl_run_ctors();
	}

	return &nskl_api;
}


/* The PE entry point the linker wants. The browser's loader never calls it. */
int nskl_entry(void)
{
	return 1;
}

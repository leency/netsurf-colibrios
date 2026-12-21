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
 * Loading lib/avmod.dll, the AVIF decoder (kolibri_avmod.h).
 *
 * Unlike ffmod.dll this is NOT skipped under fast_mode: with AVIF decoding
 * switched off, avif.c still parses the container for the intrinsic size, so
 * the box lays out as it would have, and that parse is in the DLL too.
 */

#include <ctype.h>
#include <stdio.h>

#include "kolibrios/kolibri_avmod.h"
#include "kolibrios/kolibri_ffmod.h"
#include "kolibrios/kolibri_pedll.h"
#include "kolibrios/kolibri_debug.h"

static const struct nska_api *nska;
static bool nska_tried;

/* exported function documented in kolibri_avmod.h */
const struct nska_api *nsk_avmod(void)
{
	char path[320];
	char why[160];
	char lb[512];
	struct nsk_pedll *dll;
	nska_get_api_fn get;
	struct nska_host host;

	if (nska != NULL || nska_tried) {
		return nska;
	}
	nska_tried = true;

	if (!nsk_pedll_libpath(NSKA_DLL_NAME, path, sizeof(path))) {
		nsk_log("AVIF " NSKA_DLL_NAME " not loaded: no resource "
			"path to find lib/ from\n");
		return NULL;
	}

	/* nskm_host_symbol answers both DLLs' imports (kolibri_ffmod_host.c) */
	dll = nsk_pedll_load(path, nskm_host_symbol, why, sizeof(why));
	if (dll == NULL) {
		snprintf(lb, sizeof(lb), "AVIF " NSKA_DLL_NAME
			 " not loaded: %s\n", why);
		nsk_log(lb);
		return NULL;
	}

	host.abi = NSKA_ABI;
	host.ctype_ptr = __ctype_ptr__;

	get = (nska_get_api_fn) nsk_pedll_sym(dll, NSKA_ENTRY);
	if (get != NULL) {
		nska = get(&host);
	}

	/* The base goes in the log even on success: a fault inside the DLL is
	 * symbolised against netsurf311-avmod.dll (deploy.sh) less this. */
	snprintf(lb, sizeof(lb), "AVIF %s base=0x%08x size=%u imports=%u%s\n",
		 path, (unsigned) nsk_pedll_base(dll),
		 (unsigned) nsk_pedll_size(dll), nsk_pedll_imports(dll),
		 get == NULL ? " -- no " NSKA_ENTRY " export, not loaded" :
		 nska == NULL ? " -- built for another NSKA_ABI, not loaded "
				"(rebuild both)" : "");
	nsk_log(lb);

	return nska;
}

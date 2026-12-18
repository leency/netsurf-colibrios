/*
 * ColibriOS "kosicon:" scheme fetcher.
 *
 * Serves an 18x18 system icon (from the "ICONS18" shared-memory strip) as a
 * BMP image, so the standard NetSurf image pipeline renders it. Drives the
 * custom <kosicon n=X> element (see content/handlers/html/box_special.c),
 * mirroring the ColibriOS WebView browser's <kosicon> tag.
 *
 * Call fetch_kosicon_register() once at startup, like the other fetchers.
 */

#ifndef NETSURF_CONTENT_FETCHERS_KOSICON_H
#define NETSURF_CONTENT_FETCHERS_KOSICON_H

#include "utils/errors.h"

nserror fetch_kosicon_register(void);

#endif

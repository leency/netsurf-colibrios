/*
 * Copyright 2014 Vincent Sanders <vince@netsurf-browser.org>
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

/** \file
 * Interfaces for fetch table.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>

#include "utils/nsurl.h"
#include "utils/log.h"
#include "utils/filepath.h"
#include "utils/file.h"
#include "netsurf/fetch.h"

#include "kolibrios/findfile.h"
#include "kolibrios/fetch.h"


/**
 * Translate resource to full url.
 *
 * Transforms a resource: path into a full URL. The returned URL
 * is used as the target for a redirect. The caller takes ownership of
 * the returned nsurl including unrefing it when finished with it.
 *
 * \param path The path of the resource to locate.
 * \return A string containing the full URL of the target object or
 *         NULL if no suitable resource can be found.
 */
static nsurl *get_resource_url(const char *path)
{
	char buf[PATH_MAX];
	nsurl *url = NULL;

	if (strcmp(path, "favicon.ico") == 0)
		path = "favicon.png";

	netsurf_path_to_nsurl(filepath_sfind(respaths, buf, path), &url);

	return url;
}

/**
 * filetype -- determine the MIME type of a local file
 */
static const char *fetch_filetype(const char *unix_path)
{
	/* Extension -> type. The default is text/html, and that default is
	 * why this table has to be kept up to date with what the browser can
	 * decode: a local file typed as HTML is refused by every fetch that
	 * asked for something else. That is how <video> failed the first time
	 * it was tried -- `HLCBAD eff=[text/html] ... clip320.mp4` -- and how
	 * local <script src> used to fail before .js was added.
	 *
	 * Only file:// goes through here; a real server sends its own
	 * Content-Type. */
	static const struct {
		const char *ext;
		const char *mime;
	} map[] = {
		{ "css",  "text/css" },
		/* ColibriOS 8.3 names: a downloaded .css becomes .f79 and a
		 * .png becomes .b60 on this filesystem. */
		{ "f79",  "text/css" },
		{ "jpg",  "image/jpeg" },
		{ "jpeg", "image/jpeg" },
		{ "gif",  "image/gif" },
		{ "png",  "image/png" },
		{ "b60",  "image/png" },
		{ "jng",  "image/jng" },
		{ "svg",  "image/svg" },
		{ "bmp",  "image/bmp" },
		{ "ico",  "image/x-icon" },
		{ "webp", "image/webp" },
		{ "avif", "image/avif" },
		/* Without these a local <script src> came back typed as HTML,
		 * which the script fetch rejects -- so file:// pages could
		 * only ever run inline script. .mjs matters for ES modules
		 * specifically: it is what toolchains emit and it must not be
		 * guessed as a document. */
		{ "js",   "text/javascript" },
		{ "mjs",  "text/javascript" },
		{ "json", "application/json" },
		{ "wasm", "application/wasm" },
		/* @font-face src pointing at a file next to the page. Same
		 * trap as .js above: typed as HTML, the font fetch (which
		 * accepts CONTENT_FONT and nothing else) rejects it and the
		 * page falls back to a bundled face with no clue why. */
		{ "ttf",   "font/ttf" },
		{ "otf",   "font/otf" },
		{ "ttc",   "font/collection" },
		{ "woff",  "font/woff" },
		{ "woff2", "font/woff2" },
		/* Media, for image/video.c. */
		{ "mp4",  "video/mp4" },
		{ "m4v",  "video/mp4" },
		{ "webm", "video/webm" },
		{ "mkv",  "video/x-matroska" },
		{ "ogv",  "video/ogg" },
		{ "mov",  "video/quicktime" },
		{ "mp3",  "audio/mpeg" },
		{ "m4a",  "audio/mp4" },
		{ "aac",  "audio/aac" },
		{ "oga",  "audio/ogg" },
		{ "ogg",  "audio/ogg" },
		{ "opus", "audio/ogg" },
		{ "spx",  "audio/ogg" },
		{ "flac", "audio/flac" },
		{ "wav",  "audio/wav" },
		{ "weba", "audio/webm" },
		{ "mka",  "audio/x-matroska" },
	};
	size_t l = strlen(unix_path);
	size_t i;

	NSLOG(netsurf, INFO, "unix path %s", unix_path);

	for (i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
		size_t el = strlen(map[i].ext);

		/* The dot is required: a file called "mp4" is not a video,
		 * and neither is "bump" a bmp. */
		if (l > el + 1 && unix_path[l - el - 1] == '.' &&
				strcasecmp(unix_path + l - el,
					   map[i].ext) == 0) {
			return map[i].mime;
		}
	}

	return "text/html";
}

/* table for fetch operations */
static struct gui_fetch_table fetch_table = {
	.filetype = fetch_filetype,

	.get_resource_url = get_resource_url,
};

struct gui_fetch_table *framebuffer_fetch_table = &fetch_table;

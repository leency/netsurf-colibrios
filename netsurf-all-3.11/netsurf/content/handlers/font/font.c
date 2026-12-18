/*
 * Copyright 2026 NetSurf/KolibriOS port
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
 * Font file content handler.
 *
 * A downloaded @font-face src is a whole font file that only the frontend's
 * font system can make sense of, so this handler does nothing with the bytes:
 * it exists so that a font URL can go through hlcache like any other
 * subresource, and so inherit the memory cache, the disc cache, the fetch
 * queue and the "already being fetched" sharing that the object and
 * stylesheet paths get for free. html/webfont.c reads the source data out of
 * the finished content and hands it to the font system.
 *
 * The set of MIME types below is deliberately narrow. `application/octet-stream`
 * is not in it even though a fair number of servers use it for fonts: claiming
 * it here would make every unknown download a font content instead of a
 * download, which is a much worse failure than one page falling back to a
 * bundled face. A src that arrives typed that way is instead recovered by
 * mimesniff (see MIME_TYPE_SNIFF in webfont.c's retrieve flags), which reads
 * the file's own signature.
 */

#include <stdbool.h>
#include <stdlib.h>

#include "utils/errors.h"
#include "utils/log.h"
#include "utils/utils.h"
#include "content/content_protected.h"
#include "content/content_factory.h"
#include "content/hlcache.h"

#include "font/font.h"

typedef struct font_content {
	struct content base;
} font_content;


static nserror font_create(const content_handler *handler,
		lwc_string *imime_type, const struct http_parameter *params,
		llcache_handle *llcache, const char *fallback_charset,
		bool quirks, struct content **c)
{
	font_content *font;
	nserror error;

	font = calloc(1, sizeof(font_content));
	if (font == NULL)
		return NSERROR_NOMEM;

	error = content__init(&font->base, handler, imime_type, params,
			llcache, fallback_charset, quirks);
	if (error != NSERROR_OK) {
		free(font);
		return error;
	}

	*c = (struct content *) font;

	return NSERROR_OK;
}


/**
 * The bytes are the whole point: there is nothing to convert, and the
 * content is ready the moment the fetch finishes.
 */
static bool font_convert(struct content *c)
{
	content_set_ready(c);
	content_set_done(c);

	return true;
}


static nserror font_clone(const struct content *old, struct content **newc)
{
	font_content *font;
	nserror error;

	font = calloc(1, sizeof(font_content));
	if (font == NULL)
		return NSERROR_NOMEM;

	error = content__clone(old, &font->base);
	if (error != NSERROR_OK) {
		content_destroy(&font->base);
		return error;
	}

	*newc = (struct content *) font;

	return NSERROR_OK;
}


static void font_destroy(struct content *c)
{
}


static content_type font_content_type(void)
{
	return CONTENT_FONT;
}


static const content_handler font_content_handler = {
	.create = font_create,
	.data_complete = font_convert,
	.destroy = font_destroy,
	.clone = font_clone,
	.type = font_content_type,
	.no_share = false,
};

static const char *font_types[] = {
	"font/woff2",			/* RFC 8081 */
	"font/woff",
	"font/ttf",
	"font/otf",
	"font/sfnt",
	"font/collection",
	"application/font-woff",	/* pre-RFC 8081, still widely served */
	"application/font-woff2",
	"application/font-sfnt",
	"application/x-font-woff",
	"application/x-font-ttf",
	"application/x-font-otf",
	"application/x-font-truetype",
	"application/x-font-opentype",
	"application/vnd.ms-opentype",
};

CONTENT_FACTORY_REGISTER_TYPES(font, font_types, font_content_handler);

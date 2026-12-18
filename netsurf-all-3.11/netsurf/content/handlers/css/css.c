/*
 * Copyright 2009 John-Mark Bell <jmb@netsurf-browser.org>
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

#include <string.h>
#include <assert.h>
#include <libwapcaplet/libwapcaplet.h>
#include <dom/dom.h>

#include "utils/errors.h"
#include "utils/ascii.h"
#include "utils/corestrings.h"
#include "utils/utils.h"
#include "utils/http.h"
#include "utils/log.h"

#include "kolibrios/kolibri_prof.h"
#include "kolibrios/kolibri_status.h"
#include "utils/messages.h"
#include "content/content_protected.h"
#include "content/content_factory.h"
#include "content/fetch.h"
#include "content/hlcache.h"
#include "desktop/system_colour.h"

#include "css/css.h"
#include "css/customprops.h"
#include "css/hints.h"
#include "utils/nsoption.h"
#include "css/internal.h"

/* Define to trace import fetches */
#undef NSCSS_IMPORT_TRACE

/** Screen DPI in fixed point units: defaults to 90, which RISC OS uses */
css_fixed nscss_screen_dpi = F_90;

struct content_css_data;
struct nscss_import_ctx;

/**
 * Type of callback called when a CSS object has finished
 *
 * \param css  CSS object that has completed
 * \param pw   Client-specific data
 */
typedef void (*nscss_done_callback)(struct content_css_data *css, void *pw);

/**
 * Type of callback called when a completed CSS object's sheet changes
 *
 * A sheet goes on changing after its content is DONE: an @import stands
 * empty until its own fetch lands. Whoever compiled the sheet into a
 * selection context has to be told, because nothing else will say so.
 *
 * \param css     CSS object whose sheet changed
 * \param import  Import that has just joined \a css, or NULL if the change
 *                came from further down the import chain (it has already
 *                been accounted for by the sheet that imports it)
 * \param pw      Client-specific data
 */
typedef void (*nscss_changed_callback)(struct content_css_data *css,
		struct hlcache_handle *import, void *pw);

/**
 * CSS content data
 */
struct content_css_data
{
	css_stylesheet *sheet;		/**< Stylesheet object */
	char *charset;			/**< Character set of stylesheet */
	bool charset_is_fallback;	/**< charset is only the referring
					 * document's encoding, so the sheet's
					 * own BOM/@charset must win */
	struct nscss_import *imports;	/**< Array of imported sheets */
	uint32_t import_count;		/**< Number of sheets imported */
	uint32_t next_to_register;	/**< Index of next import to register */
	/**
	 * Live import callback contexts, newest first.
	 *
	 * An import's context used to be freed the moment that import
	 * completed. It cannot be: an import is itself a stylesheet with
	 * imports, and when one of THOSE lands it reports the change back
	 * through this same callback -- long after the import completed.
	 * They are freed with the rest of the CSS data instead.
	 */
	struct nscss_import_ctx *import_ctxs;
	nscss_done_callback done;	/**< Completion callback */
	nscss_changed_callback changed;	/**< Post-completion change callback */
	bool announcing;		/**< Inside a \a changed call */
	void *pw;			/**< Client data */
	bool deferred;			/**< Source not handed to libcss yet */
	size_t fed;			/**< Bytes of source already appended */
	/**
	 * Feed only the @import prelude, not the body.
	 *
	 * Set for a sheet whose deferral had to end early because it has
	 * @import rules: the prelude is all libcss needs to discover the
	 * children, and selection uses the document's rebuild, never this
	 * sheet (see nscss_process_data). The cut-off itself is recomputed
	 * per feed in nscss_feed_source.
	 */
	bool truncated;
};

/**
 * CSS content data
 */
typedef struct nscss_content
{
	struct content base;		/**< Underlying content object */

	struct content_css_data data;	/**< CSS data */
} nscss_content;

/**
 * Context for import fetches
 */
typedef struct nscss_import_ctx {
	struct content_css_data *css;		/**< Object containing import */
	uint32_t index;				/**< Index into parent sheet's
						 *   imports array */
	struct nscss_import_ctx *next;		/**< Next context of \a css */
} nscss_import_ctx;

static bool nscss_convert(struct content *c);
static void nscss_destroy(struct content *c);
static nserror nscss_clone(const struct content *old, struct content **newc);
static bool nscss_matches_quirks(const struct content *c, bool quirks);
static content_type nscss_content_type(void);

static nserror nscss_create_css_data(struct content_css_data *c,
		const char *url, const char *charset,
		bool charset_is_fallback, bool quirks,
		nscss_done_callback done, nscss_changed_callback changed,
		void *pw);
static css_error nscss_process_css_data_inner(struct content_css_data *c,
		const char *data, unsigned int size);

static css_error nscss_process_css_data(struct content_css_data *c,
		const char *data, unsigned int size)
{
	uint64_t nsk_t0 = nsk_prof_begin();
	int nsk_ph = nsk_load_enter(NSK_LOAD_CSS);
	css_error nsk_r = nscss_process_css_data_inner(c, data, size);
	nsk_load_leave(nsk_ph);
	nsk_prof_end(NSK_PROF_CSS_PARSE, nsk_t0);
	nsk_activity("Reading style sheets");
	return nsk_r;
}

static css_error nscss_process_css_data_inner(struct content_css_data *c, const char *data,
		unsigned int size);
static css_error nscss_convert_css_data(struct content_css_data *c);
static css_error nscss_feed_source(struct content *c);
static void nscss_destroy_css_data(struct content_css_data *c);

static void nscss_content_done(struct content_css_data *css, void *pw);
static void nscss_content_changed(struct content_css_data *css,
		struct hlcache_handle *import, void *pw);
static css_error nscss_handle_import(void *pw, css_stylesheet *parent,
		lwc_string *url);
static nserror nscss_import(hlcache_handle *handle,
		const hlcache_event *event, void *pw);
static css_error nscss_import_complete(nscss_import_ctx *ctx);

static void nscss_announce_change(struct content_css_data *c,
		struct hlcache_handle *import);
static css_error nscss_swap_import(struct content_css_data *c, uint32_t index);
static css_error nscss_register_imports(struct content_css_data *c);
static css_error nscss_register_import(struct content_css_data *c,
		const hlcache_handle *import);
static css_error nscss_import_sheet(const hlcache_handle *import,
		css_stylesheet **out);


static css_stylesheet *blank_import;


/**
 * Initialise a CSS content
 *
 * \param handler content handler
 * \param imime_type mime-type
 * \param params Content-Type parameters
 * \param llcache handle to content
 * \param fallback_charset The character set to fallback to.
 * \param quirks allow quirks
 * \param c Content to initialise
 * \return NSERROR_OK or error cod eon faliure
 */
static nserror
nscss_create(const content_handler *handler,
	     lwc_string *imime_type,
	     const http_parameter *params,
	     llcache_handle *llcache,
	     const char *fallback_charset,
	     bool quirks,
	     struct content **c)
{
	nscss_content *result;
	const char *charset = NULL;
	const char *xnsbase = NULL;
	lwc_string *charset_value = NULL;
	nserror error;

	result = calloc(1, sizeof(nscss_content));
	if (result == NULL)
		return NSERROR_NOMEM;

	error = content__init(&result->base, handler, imime_type,
			params, llcache, fallback_charset, quirks);
	if (error != NSERROR_OK) {
		free(result);
		return error;
	}

	/* Find charset specified on HTTP layer, if any */
	error = http_parameter_list_find_item(params, corestring_lwc_charset,
			&charset_value);
	if (error != NSERROR_OK || lwc_string_length(charset_value) == 0) {
		/* No charset specified, use fallback, if any */
		/** \todo libcss will take this as gospel, which is wrong */
		charset = fallback_charset;
	} else {
		charset = lwc_string_data(charset_value);
	}

	/* Compute base URL for stylesheet */
	xnsbase = llcache_handle_get_header(llcache, "X-NS-Base");
	if (xnsbase == NULL) {
		xnsbase = nsurl_access(content_get_url(&result->base));
	}

	error = nscss_create_css_data(&result->data,
			xnsbase, charset,
			charset == fallback_charset,
			result->base.quirks,
			nscss_content_done, nscss_content_changed, result);
	if (error != NSERROR_OK) {
		content_broadcast_error(&result->base, NSERROR_NOMEM, NULL);
		if (charset_value != NULL)
			lwc_string_unref(charset_value);
		free(result);
		return error;
	}

	if (charset_value != NULL)
		lwc_string_unref(charset_value);

	*c = (struct content *) result;

	return NSERROR_OK;
}

/**
 * Create a struct content_css_data, creating a stylesheet object
 *
 * \param c        Struct to populate
 * \param url      URL of stylesheet
 * \param charset  Stylesheet charset
 * \param quirks   Stylesheet quirks mode
 * \param done     Callback to call when content has completed
 * \param changed  Callback to call when the sheet changes after completing
 * \param pw       Client data for \a done and \a changed
 * \return NSERROR_OK on success, NSERROR_NOMEM on memory exhaustion
 */
static nserror nscss_create_css_data(struct content_css_data *c,
		const char *url, const char *charset,
		bool charset_is_fallback, bool quirks,
		nscss_done_callback done, nscss_changed_callback changed,
		void *pw)
{
	css_error error;
	css_stylesheet_params params;

	c->pw = pw;
	c->done = done;
	c->changed = changed;
	c->announcing = false;
	c->next_to_register = (uint32_t) -1;
	c->import_count = 0;
	c->imports = NULL;
	c->import_ctxs = NULL;
	c->deferred = true;
	c->fed = 0;
	c->truncated = false;
	if (charset != NULL)
		c->charset = strdup(charset);
	else
		c->charset = NULL;
	c->charset_is_fallback = charset_is_fallback;

	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.charset = charset;
	params.charset_is_fallback = charset_is_fallback;
	params.url = url;
	params.title = NULL;
	params.allow_quirks = quirks;
	params.inline_style = false;
	params.resolve = nscss_resolve_url;
	params.resolve_pw = NULL;
	params.import = nscss_handle_import;
	params.import_pw = c;
	params.color = ns_system_colour;
	params.color_pw = NULL;
	params.font = NULL;
	params.font_pw = NULL;

	error = css_stylesheet_create(&params, &c->sheet);
	if (error != CSS_OK) {
		return NSERROR_NOMEM;
	}

	return NSERROR_OK;
}

/**
 * Process CSS source data
 *
 * \param c     Content structure
 * \param data  Data to process
 * \param size  Number of bytes to process
 * \return true on success, false on failure
 */
/**
 * Does this chunk of source contain an @import rule?
 *
 * Deliberately crude: a match inside a comment or a string only costs the
 * sheet its deferral, never correctness.
 *
 * \param data  Source fragment
 * \param size  Length of \a data
 * \return true if "@import" appears in the fragment
 */
static bool nscss_source_has_import(const char *data, unsigned int size)
{
	static const char kw[7] = { 'i', 'm', 'p', 'o', 'r', 't', '\0' };
	unsigned int i, k;

	if (data == NULL || size < 7)
		return false;

	for (i = 0; i + 7 <= size; i++) {
		if (data[i] != '@')
			continue;
		for (k = 0; k < 6; k++) {
			if (ascii_to_lower(data[i + 1 + k]) != kw[k])
				break;
		}
		if (k == 6)
			return true;
	}

	return false;
}

/**
 * Offset just past the last @import rule at the top of a sheet.
 *
 * @import is legal only before any style rule (only @charset and @layer may
 * precede it), so everything libcss needs in order to discover a sheet's
 * children lives in this prelude. On board.kolibrios.org the two theme
 * sheets are 8.6K and 10.7K but declare their imports within the first 300
 * bytes; feeding only the prelude keeps the other 19K out of a parse whose
 * result is thrown away (the document selects against the rewritten rebuild,
 * never against the original -- see nscss_process_data).
 *
 * Deliberately conservative: anything unexpected returns \a size, which
 * simply means the whole sheet is fed as before.
 *
 * \param data  Complete sheet source
 * \param size  Length of \a data
 * \return offset just past the final @import's ';', or \a size
 */
static size_t nscss_import_prelude_end(const char *data, size_t size)
{
	size_t i = 0;
	size_t end = 0;

	while (i < size) {
		char c = data[i];

		if (c == ' ' || c == '\t' || c == '\r' || c == '\n' ||
		    c == '\f') {
			i++;
			continue;
		}

		if (c == '/' && i + 1 < size && data[i + 1] == '*') {
			size_t j = i + 2;

			while (j + 1 < size &&
			       !(data[j] == '*' && data[j + 1] == '/'))
				j++;
			if (j + 1 >= size)
				return size;	/* unterminated comment */
			i = j + 2;
			continue;
		}

		if (c != '@')
			break;		/* first style rule: prelude is over */

		/*
		 * An at-rule. Only the statement forms (@charset, @import)
		 * can appear here and be skipped by scanning to the ';'; a
		 * block form (@layer x { ... }, @media) ends the prelude,
		 * because scanning past a block needs brace matching and any
		 * @import after one would be invalid anyway.
		 */
		{
			size_t j = i;
			bool is_import;

			is_import = (size - i >= 7) &&
				ascii_to_lower(data[i + 1]) == 'i' &&
				ascii_to_lower(data[i + 2]) == 'm' &&
				ascii_to_lower(data[i + 3]) == 'p' &&
				ascii_to_lower(data[i + 4]) == 'o' &&
				ascii_to_lower(data[i + 5]) == 'r' &&
				ascii_to_lower(data[i + 6]) == 't';

			/* Scan to the terminator, honouring strings so a ';'
			 * or '{' inside a url("...") cannot end it early. */
			while (j < size && data[j] != ';' && data[j] != '{') {
				if (data[j] == '"' || data[j] == '\'') {
					char q = data[j++];

					while (j < size && data[j] != q) {
						if (data[j] == '\\')
							j++;
						j++;
					}
				}
				j++;
			}

			if (j >= size || data[j] == '{')
				break;		/* block form, or truncated */

			i = j + 1;
			if (is_import)
				end = i;
		}
	}

	return (end != 0) ? end : size;
}

/**
 * Hand libcss a run of source, a slice at a time
 *
 * libparserutils keeps unparsed input in a single raw buffer and pops the
 * consumed head off the front. That is a pointer bump right up until the
 * consumed part outgrows the remainder, after which every refill rebases the
 * buffer with a memcpy of everything left (parserutils_buffer's try_rebase).
 * Feeding a multi-megabyte sheet in one call therefore costs O(n^2) -- on a
 * 2.5MB sheet, hundreds of megabytes of memcpy. Slices keep the raw buffer
 * small, which is what feeding by network chunk used to do by accident.
 *
 * \param c     CSS data
 * \param data  Source to feed
 * \param len   Length of \a data
 * \return CSS_OK or CSS_NEEDDATA on success, appropriate error otherwise
 */
#define NSCSS_FEED_SLICE (16 * 1024)

static css_error nscss_append_chunked(struct content_css_data *c,
		const uint8_t *data, size_t len)
{
	css_error error = CSS_OK;
	size_t off;

	for (off = 0; off < len; off += NSCSS_FEED_SLICE) {
		size_t n = len - off;

		if (n > NSCSS_FEED_SLICE)
			n = NSCSS_FEED_SLICE;

		error = nscss_process_css_data(c,
				(const char *) data + off, (unsigned int) n);
		if (error != CSS_OK && error != CSS_NEEDDATA)
			break;
	}

	return error;
}

/**
 * Hand libcss the source that has accumulated since the last call
 *
 * Ends the deferral: from here on the sheet is fed as normal.
 *
 * \param c  CSS content
 * \return CSS_OK or CSS_NEEDDATA on success, appropriate error otherwise
 */
static css_error nscss_feed_source(struct content *c)
{
	nscss_content *css = (nscss_content *) c;
	const uint8_t *src;
	size_t len = 0;
	css_error error;

	css->data.deferred = false;

	src = content__get_source_data(c, &len);
	if (src == NULL)
		return CSS_OK;

	/*
	 * Sheet cut down to its @import prelude: never feed past it.
	 *
	 * Recomputed here, on the source as it now stands, not read back
	 * from the value nscss_process_data stored: that one was measured
	 * while the sheet was still downloading, and a prelude split across
	 * chunks ("@import 'a';@import 'b.cs|s'...") would have been cut
	 * after 'a' -- 'b' never fed, its fetch never started, the sheet
	 * silently lost. The scan is over in the first few hundred bytes
	 * (it stops at the first style rule), so re-running it per chunk
	 * costs nothing worth counting.
	 */
	if (css->data.truncated) {
		size_t end = nscss_import_prelude_end((const char *) src, len);

		if (end < len)
			len = end;
	}

	if (len <= css->data.fed)
		return CSS_OK;

	error = nscss_append_chunked(&css->data, src + css->data.fed,
			len - css->data.fed);
	if (error == CSS_OK || error == CSS_NEEDDATA)
		css->data.fed = len;

	return error;
}

static bool
nscss_process_data(struct content *c, const char *data, unsigned int size)
{
	nscss_content *css = (nscss_content *) c;
	css_error error;

	/*
	 * Nothing is fed to libcss while the sheet is still downloading.
	 * The document rebuilds every author sheet from its source
	 * (html_css_rewrite_sheet) and selects against the rebuild alone, so
	 * parsing the original as it arrives is work thrown away -- on
	 * discord.com that is a 2.5MB sheet parsed twice. Whoever genuinely
	 * wants the original pays for it in nscss_get_stylesheet().
	 *
	 * @import is the one thing that cannot wait: the imported sheet's
	 * fetch has to start as early as possible, and it only reaches
	 * libcss by parsing. @import is legal only at the top of a sheet, so
	 * in practice the first chunk settles this.
	 */
	if (css->data.deferred) {
		const uint8_t *src;
		size_t len = 0;

		if (nscss_source_has_import(data, size) == false)
			return true;

		/*
		 * The deferral has to end -- but only the prelude is worth
		 * parsing. libcss discovers the children from the @import
		 * rules alone, and the body would be parsed a second time by
		 * the rebuild that selection actually uses. Cap the feed
		 * there (the exact cut-off is recomputed per feed, since the
		 * prelude may still be arriving); nscss_convert_inner then
		 * runs the ordinary data_done + import registration, so
		 * completion still waits for the children exactly as before.
		 *
		 * The truncated sheet is safe because the two are the same
		 * set: a sheet with imports is always rebuilt (see
		 * html_css_rebuild_import), so nobody selects against this
		 * one. nscss_get_stylesheet() notes the exception.
		 */
		src = content__get_source_data(c, &len);
		if (src != NULL && len > 0 &&
		    nscss_import_prelude_end((const char *) src, len) < len)
			css->data.truncated = true;
	}

	error = nscss_feed_source(c);
	if (error != CSS_OK && error != CSS_NEEDDATA) {
		content_broadcast_error(c, NSERROR_CSS, NULL);
	}

	return (error == CSS_OK || error == CSS_NEEDDATA);
}

/**
 * Process CSS data
 *
 * \param c     CSS content object
 * \param data  Data to process
 * \param size  Number of bytes to process
 * \return CSS_OK on success, appropriate error otherwise
 */
static css_error nscss_process_css_data_inner(struct content_css_data *c,
		const char *data, unsigned int size)
{
	return css_stylesheet_append_data(c->sheet,
			(const uint8_t *) data, size);
}

/**
 * Convert a CSS content ready for use
 *
 * \param c  Content to convert
 * \return true on success, false on failure
 */
static bool nscss_convert_inner(struct content *c);

bool nscss_convert(struct content *c)
{
	uint64_t nsk_t0 = nsk_prof_begin();
	uint64_t nsk_wall = nsk_prof_now();
	int nsk_ph = nsk_load_enter(NSK_LOAD_CSS);
	bool nsk_r = nscss_convert_inner(c);
	nsk_load_leave(nsk_ph);
	nsk_prof_end(NSK_PROF_CSS_CONVERT, nsk_t0);
	{ extern void nsk_log(const char *); char b[160];
	  sprintf(b, "TIMECSS convert %u us %.90s\n",
		(unsigned) ((nsk_prof_now() - nsk_wall) / 1000),
		nsurl_access(content_get_url(c)));
	  nsk_log(b); }
	nsk_activity("Applying style sheets");
	return nsk_r;
}

static bool nscss_convert_inner(struct content *c)
{
	nscss_content *css = (nscss_content *) c;
	css_error error;

	if (css->data.deferred) {
		/*
		 * Still nothing fed to libcss, so there is no @import to
		 * chase and nothing for data_done to do. Complete the
		 * content and leave the parse to the first client that asks
		 * for the sheet -- for a sheet the document rebuilds, that
		 * is never.
		 */
		size_t srclen = 0;

		css->data.done(&css->data, css->data.pw);

		/* nscss_content_done sized the content from an empty sheet;
		 * charge it the source instead, or the memory cache treats
		 * a deferred sheet as free. */
		if (content__get_source_data(c, &srclen) != NULL)
			c->size += srclen;

		return true;
	}

	/* Flush anything the last HAD_DATA callback left behind. */
	error = nscss_feed_source(c);
	if (error != CSS_OK && error != CSS_NEEDDATA) {
		content_broadcast_error(c, NSERROR_CSS, NULL);
		return false;
	}

	error = nscss_convert_css_data(&css->data);
	if (error != CSS_OK) {
		content_broadcast_error(c, NSERROR_CSS, NULL);
		return false;
	}

	return true;
}

/**
 * Convert CSS data ready for use
 *
 * \param c  CSS data to convert
 * \return CSS error
 */
static css_error nscss_convert_css_data(struct content_css_data *c)
{
	css_error error;

	error = css_stylesheet_data_done(c->sheet);

	/* Process pending imports */
	if (error == CSS_IMPORTS_PENDING) {
		/* We must not have registered any imports yet */
		assert(c->next_to_register == (uint32_t) -1);

		/* Start registering, until we find one that
		 * hasn't finished fetching */
		c->next_to_register = 0;
		error = nscss_register_imports(c);
	} else if (error == CSS_OK) {
		/* No imports, and no errors, so complete conversion */
		c->done(c, c->pw);
	} else {
		const char *url;

		if (css_stylesheet_get_url(c->sheet, &url) == CSS_OK) {
			NSLOG(netsurf, INFO, "Failed converting %p %s (%d)",
			      c, url, error);
		} else {
			NSLOG(netsurf, INFO, "Failed converting %p (%d)", c,
			      error);
		}
	}

	return error;
}

/**
 * Clean up a CSS content
 *
 * \param c  Content to clean up
 */
void nscss_destroy(struct content *c)
{
	nscss_content *css = (nscss_content *) c;

	nscss_destroy_css_data(&css->data);
}

/**
 * Clean up CSS data
 *
 * \param c  CSS data to clean up
 */
static void nscss_destroy_css_data(struct content_css_data *c)
{
	uint32_t i;

	for (i = 0; i < c->import_count; i++) {
		if (c->imports[i].c != NULL) {
			hlcache_handle_release(c->imports[i].c);
		}
		c->imports[i].c = NULL;
	}

	free(c->imports);

	while (c->import_ctxs != NULL) {
		struct nscss_import_ctx *ctx = c->import_ctxs;

		c->import_ctxs = ctx->next;
		free(ctx);
	}

	if (c->sheet != NULL) {
		{ extern void nsk_log(const char *); char b[96];
		  sprintf(b, "SHEETDESTROY ptr=%p (content)\n",
			(void *) c->sheet);
		  nsk_log(b); }
		css_stylesheet_destroy(c->sheet);
		c->sheet = NULL;
	}

	free(c->charset);
}

nserror nscss_clone(const struct content *old, struct content **newc)
{
	const nscss_content *old_css = (const nscss_content *) old;
	nscss_content *new_css;
	const uint8_t *data;
	size_t size;
	nserror error;

	new_css = calloc(1, sizeof(nscss_content));
	if (new_css == NULL)
		return NSERROR_NOMEM;

	/* Clone content */
	error = content__clone(old, &new_css->base);
	if (error != NSERROR_OK) {
		content_destroy(&new_css->base);
		return error;
	}

	/* Simply replay create/process/convert */
	error = nscss_create_css_data(&new_css->data,
			nsurl_access(content_get_url(&new_css->base)),
			old_css->data.charset,
			old_css->data.charset_is_fallback,
			new_css->base.quirks,
			nscss_content_done, nscss_content_changed, new_css);
	if (error != NSERROR_OK) {
		content_destroy(&new_css->base);
		return error;
	}

	data = content__get_source_data(&new_css->base, &size);
	if (size > 0) {
		if (nscss_process_data(&new_css->base,
				       (char *)data,
				       (unsigned int)size) == false) {
			content_destroy(&new_css->base);
			return NSERROR_CLONE_FAILED;
		}
	}

	if (old->status == CONTENT_STATUS_READY ||
			old->status == CONTENT_STATUS_DONE) {
		if (content__clone_convert(&new_css->base) == false) {
			content_destroy(&new_css->base);
			return NSERROR_CLONE_FAILED;
		}
	}

	*newc = (struct content *) new_css;

	return NSERROR_OK;
}

bool nscss_matches_quirks(const struct content *c, bool quirks)
{
	return c->quirks == quirks;
}

/* exported interface documented in netsurf/css.h */
css_stylesheet *nscss_get_stylesheet(struct hlcache_handle *h)
{
	nscss_content *c = (nscss_content *) hlcache_handle_get_content(h);

	assert(c != NULL);

	if (c->data.deferred) {
		/* First client to actually want the original sheet pays for
		 * the parse that nscss_process_data held back. No @import
		 * can be pending (that is what ends the deferral), so
		 * data_done has nothing to wait for. */
		uint64_t nsk_t0;
		int nsk_ph;

		uint64_t nsk_wall = nsk_prof_now();

		nscss_feed_source(&c->base);

		nsk_t0 = nsk_prof_begin();
		nsk_ph = nsk_load_enter(NSK_LOAD_CSS);
		css_stylesheet_data_done(c->data.sheet);
		nsk_load_leave(nsk_ph);
		nsk_prof_end(NSK_PROF_CSS_CONVERT, nsk_t0);
		{ extern void nsk_log(const char *); char b[160];
		  sprintf(b, "TIMECSS get-sheet %u us %.90s\n",
			(unsigned) ((nsk_prof_now() - nsk_wall) / 1000),
			nsurl_access(content_get_url(&c->base)));
		  nsk_log(b); }
	}

	/*
	 * A truncated sheet holds its @import rules and nothing else (see
	 * nscss_process_data). Every sheet that gets truncated is one the
	 * document rebuilds, and the rebuild is what selection uses, so this
	 * is not reached on any normal path -- the one way in is
	 * html_css_rebuild_import() failing to allocate and falling back to
	 * the original. Say so rather than returning a half sheet silently.
	 */
	if (c->data.truncated) {
		NSLOG(netsurf, WARNING,
		      "original of %s was parsed to its @import prelude only; "
		      "the rebuild must have failed",
		      nsurl_access(content_get_url(&c->base)));
	}

	return c->data.sheet;
}

/* exported interface documented in css/css.h */
bool nscss_is_truncated(struct hlcache_handle *h)
{
	nscss_content *c = (nscss_content *) hlcache_handle_get_content(h);

	if (c == NULL)
		return false;

	return c->data.truncated;
}

/* exported interface documented in css/css.h */
bool nscss_get_quirks(struct hlcache_handle *h)
{
	nscss_content *c = (nscss_content *) hlcache_handle_get_content(h);

	if (c == NULL)
		return false;

	/* What css_stylesheet_quirks_allowed() would report, without
	 * materialising a deferred sheet just to read it back. */
	return c->base.quirks;
}

/* exported interface documented in netsurf/css.h */
struct nscss_import *nscss_get_imports(hlcache_handle *h, uint32_t *n)
{
	nscss_content *c = (nscss_content *) hlcache_handle_get_content(h);

	assert(c != NULL);
	assert(n != NULL);

	*n = c->data.import_count;

	return c->data.imports;
}

/**
 * Compute the type of a content
 *
 * \return CONTENT_CSS
 */
content_type nscss_content_type(void)
{
	return CONTENT_CSS;
}

/*****************************************************************************
 * Object completion                                                         *
 *****************************************************************************/

/**
 * Handle notification that a CSS object is done
 *
 * \param css  CSS object
 * \param pw   Private data
 */
void nscss_content_done(struct content_css_data *css, void *pw)
{
	struct content *c = pw;
	uint32_t i;
	size_t size;
	css_error error;

	/* Retrieve the size of this sheet */
	error = css_stylesheet_size(css->sheet, &size);
	if (error != CSS_OK) {
		content_broadcast_error(c, NSERROR_CSS, NULL);
		content_set_error(c);
		return;
	}
	c->size += size;

	/* Add on the size of the imported sheets */
	for (i = 0; i < css->import_count; i++) {
		if (css->imports[i].c != NULL) {
			struct content *import = hlcache_handle_get_content(
					css->imports[i].c);

			if (import != NULL) {
				c->size += import->size;
			}
		}
	}

	/* Finally, catch the content's users up with reality */
	content_set_ready(c);
	content_set_done(c);
}

/**
 * Handle a completed CSS object's sheet changing under its users
 *
 * \param css     CSS object
 * \param import  Import that has just taken over its rule, or NULL
 * \param pw      Private data
 */
void nscss_content_changed(struct content_css_data *css,
		struct hlcache_handle *import, void *pw)
{
	struct content *c = pw;

	(void) css;

	/* The import was not there to be counted when the content completed
	 * (nscss_content_done); charge it now, or the memory cache carries
	 * it for free. */
	if (import != NULL) {
		struct content *ic = hlcache_handle_get_content(import);

		if (ic != NULL)
			c->size += ic->size;
	}

	content_broadcast(c, CONTENT_MSG_CSSIMPORT, NULL);
}

/*****************************************************************************
 * Import handling                                                           *
 *****************************************************************************/

/**
 * Handle notification of the need for an imported stylesheet
 *
 * \param pw      CSS object requesting the import
 * \param parent  Stylesheet requesting the import
 * \param url     URL of the imported sheet
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error nscss_handle_import(void *pw, css_stylesheet *parent,
		lwc_string *url)
{
	content_type accept = CONTENT_CSS;
	struct content_css_data *c = pw;
	nscss_import_ctx *ctx;
	hlcache_child_context child;
	struct nscss_import *imports;
	const char *referer;
	css_error error;
	nserror nerror;

	nsurl *ns_url;
	nsurl *ns_ref;

	assert(parent == c->sheet);

	error = css_stylesheet_get_url(c->sheet, &referer);
	if (error != CSS_OK) {
		return error;
	}

	ctx = malloc(sizeof(*ctx));
	if (ctx == NULL)
		return CSS_NOMEM;

	ctx->css = c;
	ctx->index = c->import_count;

	/* Increase space in table */
	imports = realloc(c->imports, (c->import_count + 1) *
			sizeof(struct nscss_import));
	if (imports == NULL) {
		free(ctx);
		return CSS_NOMEM;
	}
	c->imports = imports;

	/** \todo fallback charset */
	child.charset = NULL;
	error = css_stylesheet_quirks_allowed(c->sheet, &child.quirks);
	if (error != CSS_OK) {
		free(ctx);
		return error;
	}

	/* Create content */

	/** \todo Why aren't we getting a relative url part, to join? */
	nerror = nsurl_create(lwc_string_data(url), &ns_url);
	if (nerror != NSERROR_OK) {
		free(ctx);
		return CSS_NOMEM;
	}

	/** \todo Constructing nsurl for referer here is silly, avoid */
	nerror = nsurl_create(referer, &ns_ref);
	if (nerror != NSERROR_OK) {
		nsurl_unref(ns_url);
		free(ctx);
		return CSS_NOMEM;
	}

	c->imports[c->import_count].pending = false;

	/* Avoid importing ourself */
	if (nsurl_compare(ns_url, ns_ref, NSURL_COMPLETE)) {
		c->imports[c->import_count].c = NULL;
		/* No longer require context as we're not fetching anything */
		free(ctx);
		ctx = NULL;
	} else {
		/* Listed before the retrieve, so a fetch that completes
		 * inside it finds the context already owned by the CSS data
		 * (which is what frees it). */
		ctx->next = c->import_ctxs;
		c->import_ctxs = ctx;

		nerror = hlcache_handle_retrieve(ns_url,
				0, ns_ref, NULL, nscss_import, ctx,
				&child, accept,
				&c->imports[c->import_count].c);
		if (nerror != NSERROR_OK) {
			c->import_ctxs = ctx->next;
			free(ctx);
			nsurl_unref(ns_url);
			nsurl_unref(ns_ref);
			return CSS_NOMEM;
		}
	}

	nsurl_unref(ns_url);
	nsurl_unref(ns_ref);

#ifdef NSCSS_IMPORT_TRACE
	NSLOG(netsurf, INFO, "Import %d '%s' -> (handle: %p ctx: %p)",
	      c->import_count, lwc_string_data(url),
	      c->imports[c->import_count].c, ctx);
#endif

	c->import_count++;

	return CSS_OK;
}

/**
 * Handler for imported stylesheet events
 *
 * \param handle  Handle for stylesheet
 * \param event   Event object
 * \param pw      Callback context
 * \return NSERROR_OK on success, appropriate error otherwise
 */
nserror nscss_import(hlcache_handle *handle,
		const hlcache_event *event, void *pw)
{
	nscss_import_ctx *ctx = pw;
	css_error error = CSS_OK;

#ifdef NSCSS_IMPORT_TRACE
	NSLOG(netsurf, INFO, "Event %d for %p (%p)", event->type, handle, ctx);
#endif

	assert(ctx->css->imports[ctx->index].c == handle);

	switch (event->type) {
	case CONTENT_MSG_DONE:
		error = nscss_import_complete(ctx);
		break;

	case CONTENT_MSG_ERROR:
		hlcache_handle_release(handle);
		ctx->css->imports[ctx->index].c = NULL;

		error = nscss_import_complete(ctx);
		/* Already released handle */
		break;

	case CONTENT_MSG_CSSIMPORT:
		/* A sheet we import has had one of ITS imports arrive, so
		 * our sheet changed too. Pass it up the chain: the document
		 * at the top is the one that has to recompile.
		 *
		 * NULL, not `handle`: the bytes that arrived were charged to
		 * the sheet that imports them, and naming the child here
		 * would charge its whole size again at every level of the
		 * chain. */
		nscss_announce_change(ctx->css, NULL);
		break;

	default:
		break;
	}

	/* Preserve out-of-memory. Anything else is OK */
	return error == CSS_NOMEM ? NSERROR_NOMEM : NSERROR_OK;
}

/**
 * Handle an imported stylesheet completing
 *
 * \param ctx  Import context
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error nscss_import_complete(nscss_import_ctx *ctx)
{
	struct content_css_data *css = ctx->css;
	uint32_t index = ctx->index;
	css_error error = CSS_OK;

	/* If this import is the next to be registered, do so */
	if (css->next_to_register == index) {
		error = nscss_register_imports(css);
	} else if (index < css->import_count && css->imports[index].pending) {
		/* Registration ran past it with a blank sheet standing in.
		 * Correct that now the real one is here. */
		error = nscss_swap_import(css, index);
	}

	/* The context stays: this import may itself import something that
	 * has not arrived yet, and that arrival is reported through this
	 * same callback. nscss_destroy_css_data() frees them. */

	return error;
}

/**
 * Give an import the sheet its rule should hold
 *
 * \param c      CSS object containing the import
 * \param index  Index of the import in \a c
 * \return CSS_OK on success, appropriate error otherwise
 *
 * Called when an import whose fetch had not finished at registration time --
 * and which therefore has a blank sheet standing in for it -- completes.
 */
css_error nscss_swap_import(struct content_css_data *c, uint32_t index)
{
	css_stylesheet *sheet;
	css_error error;

	c->imports[index].pending = false;

	if (c->imports[index].c == NULL) {
		/* The fetch failed. The blank standing in for it is already
		 * the right answer, and nothing selects differently. */
		return CSS_OK;
	}

	error = nscss_import_sheet(c->imports[index].c, &sheet);
	if (error != CSS_OK) {
		return error;
	}

	/* By position, not by "first rule with no sheet": the blank we put
	 * there IS a sheet, and the rule has to keep its place or the
	 * imported rules land in the wrong part of the cascade. */
	error = css_stylesheet_replace_import(c->sheet, index, sheet);
	if (error != CSS_OK) {
		return error;
	}

	nscss_announce_change(c, c->imports[index].c);

	return CSS_OK;
}

/**
 * Tell a sheet's users that it has changed
 *
 * \param c       CSS object whose sheet changed
 * \param import  Import that changed it, or NULL for one further down the
 *                import chain
 *
 * The re-entrancy flag is a cycle guard, not an optimisation. An @import
 * cycle is legal to write -- A imports B, B imports A -- and the cache hands
 * both sides the same content, so each would forward the other's
 * announcement back to it for ever.
 */
void nscss_announce_change(struct content_css_data *c,
		struct hlcache_handle *import)
{
	if (c->changed == NULL || c->announcing) {
		return;
	}

	c->announcing = true;
	c->changed(c, import, c->pw);
	c->announcing = false;
}

/*****************************************************************************
 * Import registration                                                       *
 *****************************************************************************/

/**
 * Register imports with a stylesheet
 *
 * \param c  CSS object containing the imports
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error nscss_register_imports(struct content_css_data *c)
{
	uint32_t index;
	css_error error;

	assert(c->next_to_register != (uint32_t) -1);
	assert(c->next_to_register < c->import_count);

	/* Register imported sheets */
	for (index = c->next_to_register; index < c->import_count; index++) {
		/* An import whose fetch has not finished gets a blank sheet
		 * in its rule for now.
		 *
		 * Stopping here instead -- which is what this did -- held
		 * back the whole sheet: the content only goes DONE once
		 * every import has registered, and a sheet whose content is
		 * not DONE never reaches a selection context. So a single
		 * @import of a URL that 404s kept every rule in the
		 * importing sheet out of the cascade until the fetch came
		 * back, and a script that appended a <style> and read a
		 * computed style back saw the pre-sheet value. Chrome
		 * applies a sheet's own rules at once and lets the imported
		 * ones arrive later; so do we now.
		 *
		 * nscss_swap_import() gives the rule its real sheet when the
		 * fetch lands.
		 */
		if (c->imports[index].c != NULL &&
			content_get_status(c->imports[index].c) !=
				CONTENT_STATUS_DONE) {
			c->imports[index].pending = true;

			error = nscss_register_import(c, NULL);
			if (error != CSS_OK)
				return error;

			continue;
		}

		c->imports[index].pending = false;

		error = nscss_register_import(c, c->imports[index].c);
		if (error != CSS_OK)
			return error;
	}

	/* Record identity of the next import to register */
	c->next_to_register = (uint32_t) index;

	if (c->next_to_register == c->import_count) {
		/* No more imports: notify parent that we're DONE */
		c->done(c, c->pw);
	}

	return CSS_OK;
}


/**
 * Find the sheet an import should contribute
 *
 * \param import  Cache handle of import, or NULL for blank
 * \param out     Updated to the sheet to use
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error nscss_import_sheet(const hlcache_handle *import,
		css_stylesheet **out)
{
	css_stylesheet *sheet;
	css_error error;

	if (import != NULL) {
		nscss_content *s =
			(nscss_content *) hlcache_handle_get_content(import);
		sheet = s->data.sheet;
	} else {
		/* Create a blank sheet if needed. */
		if (blank_import == NULL) {
			css_stylesheet_params params;

			params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
			params.level = CSS_LEVEL_DEFAULT;
			params.charset = NULL;
			params.charset_is_fallback = false;
			params.url = "";
			params.title = NULL;
			params.allow_quirks = false;
			params.inline_style = false;
			params.resolve = nscss_resolve_url;
			params.resolve_pw = NULL;
			params.import = NULL;
			params.import_pw = NULL;
			params.color = ns_system_colour;
			params.color_pw = NULL;
			params.font = NULL;
			params.font_pw = NULL;

			error = css_stylesheet_create(&params, &blank_import);
			if (error != CSS_OK) {
				return error;
			}

			error = css_stylesheet_data_done(blank_import);
			if (error != CSS_OK) {
				css_stylesheet_destroy(blank_import);
				return error;
			}
		}

		sheet = blank_import;
	}

	*out = sheet;

	return CSS_OK;
}

/**
 * Register an import with a stylesheet
 *
 * \param c       CSS object that requested the import
 * \param import  Cache handle of import, or NULL for blank
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error nscss_register_import(struct content_css_data *c,
		const hlcache_handle *import)
{
	css_stylesheet *sheet;
	css_error error;

	error = nscss_import_sheet(import, &sheet);
	if (error != CSS_OK) {
		return error;
	}

	return css_stylesheet_register_import(c->sheet, sheet);
}

/**
 * Clean up after the CSS content handler
 */
static void nscss_fini(void)
{
	if (blank_import != NULL) {
		css_stylesheet_destroy(blank_import);
		blank_import = NULL;
	}
	css_hint_fini();
}

static const content_handler css_content_handler = {
	.fini = nscss_fini,
	.create = nscss_create,
	.process_data = nscss_process_data,
	.data_complete = nscss_convert,
	.destroy = nscss_destroy,
	.clone = nscss_clone,
	.matches_quirks = nscss_matches_quirks,
	.type = nscss_content_type,
	.no_share = false,
};

/* exported interface documented in netsurf/css.h */
nserror nscss_init(void)
{
	nserror error;

	error = content_factory_register_handler("text/css",
			&css_content_handler);
	if (error != NSERROR_OK)
		goto error;

	error = css_hint_init();
	if (error != NSERROR_OK)
		goto error;

	/* The CSS text passes decide `prefers-color-scheme`, light-dark() and
	 * the theme-scope rank for themselves; they need the option before the
	 * first sheet is seen, which is earlier than the per-document
	 * nscss_customprops_set_scripting() call in html/css.c. */
	nscss_customprops_set_dark_mode(nsoption_bool(prefer_dark_mode));

	return NSERROR_OK;

error:
	nscss_fini();

	return error;
}

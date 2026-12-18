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
 * Web fonts: fetching what @font-face declares and handing it to the frontend.
 *
 * The shape of it
 * ---------------
 * libcss parses @font-face into a css_font_face per rule, and the selection
 * context can hand back the lot (css_select_font_faces_all()). This file
 * turns those declarations into a small table -- family, weight range, italic,
 * and the candidate URLs from `src` -- and then does nothing until something
 * on the page actually asks for one of those families.
 *
 * That gate is html_webfont_note_style(), called for every computed style the
 * document produces. A sheet commonly declares six weights of a family and a
 * page uses two; downloading the other four would be four fetches, four
 * FreeType faces and a few hundred KB for text nobody sees. So a face is
 * fetched when a style names its family AND its weight/style is the best
 * match for that style, by the CSS font-matching rules -- the same choice the
 * renderer will make when it comes to draw.
 *
 * Subsetted families are the one place where more than one face is fetched
 * for a single (family, weight, style): Google Fonts and friends split a
 * family into latin/cyrillic/greek slices that are identical in every
 * descriptor except unicode-range, which this engine does not read. Fetching
 * all the slices with the winning weight and style, and letting the frontend
 * fall through them per character, gets Cyrillic text on the page in the
 * author's font instead of in a bundled fallback -- which is the difference
 * that matters on the sites this port is used to read.
 *
 * Nothing here blocks the document. A font is not a stylesheet: the page is
 * readable in the fallback face and gets the real one when it arrives, at
 * which point the layout is redone (fonts change every measurement on the
 * page, so it is a reflow, not a repaint). Fetches are therefore deliberately
 * NOT counted in c->base.active.
 *
 * Everything is capped -- faces, bytes, and the size of one file -- because a
 * page can declare an unbounded number of these and this machine has 256 MB.
 */

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include <libcss/libcss.h>

#include "utils/errors.h"
#include "utils/log.h"
#include "utils/nsoption.h"
#include "utils/nsurl.h"
#include "utils/utils.h"
#include "netsurf/layout.h"
#include "netsurf/misc.h"
#include "netsurf/content.h"
#include "desktop/gui_internal.h"
#include "content/content.h"
#include "content/content_protected.h"
#include "content/hlcache.h"

#include "html/box.h"
#include "html/private.h"
#include "html/webfont.h"

/** Registered faces per document. Eight weights of two families is already
 * more than any page really uses; the cap is a runaway stop, not a policy. */
#define WEBFONT_MAX_FACES 24

/** Total registered font bytes per document. A woff2 is 15-40 KB for a latin
 * subset and 200-400 KB for a full face, so this holds a generous handful. */
#define WEBFONT_MAX_BYTES (3 * 1024 * 1024)

/** Largest single file taken. Above this it is a CJK face or a mistake, and
 * either way it is not worth the RAM on this target. */
#define WEBFONT_MAX_FILE (1536 * 1024)

/** Codepoints tracked for the unicode-range test: every one of the BMP, plus
 * a single bit standing for everything above it (a face declared only for
 * astral ranges is either emoji or CJK, and 8 KB is already generous).
 *
 * One bit each rather than blocks of 128: a subset's ranges are scattered
 * (Inter's latin-ext holds U+2020 alone out of General Punctuation), and a
 * block-sized test called that a hit for any page using a curly quote --
 * a second 48 KB download per weight for one dagger nobody wrote. */
#define WEBFONT_BLOCKS (0x10000 + 1)
#define WEBFONT_BLOCK_BYTES ((WEBFONT_BLOCKS + 7) / 8)

/** Fetches allowed to be in flight at once, so a font-heavy page cannot
 * monopolise the fetch queue against the images and scripts the page needs. */
#define WEBFONT_MAX_ACTIVE 4

/** Coalescing delay before the reflow a newly arrived face forces, ms. Faces
 * land in bursts -- the four subsets of one family finish within a few
 * hundred ms of each other -- and one reflow for the burst is enough. */
#define WEBFONT_REFLOW_DELAY 80


/** One src candidate: a URL and whether we can decode what it points at. */
struct webfont_src {
	nsurl *url;
};

/** One @font-face declaration. */
struct webfont_face {
	lwc_string *family;		/**< referenced */
	uint16_t weight_min;
	uint16_t weight_max;
	bool italic;

	struct webfont_src *srcs;
	unsigned int n_srcs;
	unsigned int next_src;		/**< candidate to try next */

	/** `unicode-range`, as start/end pairs; NULL means the descriptor was
	 * absent, i.e. the face covers everything. */
	uint32_t *uranges;
	unsigned int n_uranges;

	hlcache_handle *fetch;		/**< in flight, or NULL */
	bool wanted;			/**< the page asked for this face */
	bool requested;			/**< a fetch has been started */
	bool loaded;			/**< registered with the frontend */
	bool failed;			/**< no candidate left */

	uintptr_t font_id;		/**< frontend handle, when loaded */
};

/** A (family, weight, italic) triple already decided about. */
struct webfont_ask {
	lwc_string *family;		/**< referenced */
	int weight;
	bool italic;
};

struct html_webfonts {
	struct webfont_face *faces;
	unsigned int n_faces;

	struct webfont_ask *asked;
	unsigned int n_asked;
	unsigned int asked_alloc;

	unsigned int n_loaded;
	unsigned int n_active;
	size_t bytes;

	bool reflow_scheduled;
	bool pumping;		/**< inside webfont_pump(); see it */

	/** Which codepoints the document's bytes hold. See
	 * webfont_doc_blocks(). */
	uint8_t blocks[WEBFONT_BLOCK_BYTES];
	size_t blocks_scanned;	/**< source bytes the bitmap covers */
	bool blocks_all;	/**< scanning gave up: treat everything as used */
};


/******************************************************************************
 * Declaration table                                                          *
 ******************************************************************************/

/**
 * Can the font system read what this src points at?
 *
 * FreeType takes TrueType, OpenType, their collections, and both WOFF
 * wrappers (the WOFF2 one needs the brotli decoder, which build-freetype.sh
 * turns on). It cannot read Embedded OpenType or an SVG font, and a src list
 * that offers those first -- the classic "bulletproof @font-face" preamble
 * still shipped by older sites -- must be stepped past rather than tried and
 * failed, because trying costs the download.
 *
 * With no format() hint the extension is the only evidence there is, and an
 * unrecognised one is accepted: a font served from a query-string URL is
 * common and the fetch will tell us soon enough.
 */
static bool webfont_src_usable(css_font_face_format format, nsurl *url)
{
	const char *path;
	size_t len;

	if (format != CSS_FONT_FACE_FORMAT_UNSPECIFIED &&
	    format != CSS_FONT_FACE_FORMAT_UNKNOWN) {
		return (format & (CSS_FONT_FACE_FORMAT_WOFF |
				  CSS_FONT_FACE_FORMAT_WOFF2 |
				  CSS_FONT_FACE_FORMAT_OPENTYPE)) != 0;
	}

	path = nsurl_access(url);
	if (path == NULL) {
		return true;
	}

	len = strlen(path);
	if (len > 4 && strncasecmp(path + len - 4, ".eot", 4) == 0) {
		return false;
	}
	if (len > 4 && strncasecmp(path + len - 4, ".svg", 4) == 0) {
		return false;
	}

	return true;
}


/**
 * Read the src list of one @font-face into \a face.
 *
 * local() entries are skipped: they name a font installed on the machine, and
 * this port's font system serves a fixed bundle it cannot be asked about by
 * name. Skipping is the honest answer -- treating local(Helvetica) as a hit
 * would silently drop the webfont the author listed after it.
 */
static nserror webfont_read_srcs(const css_font_face *ff,
		struct webfont_face *face)
{
	uint32_t n_srcs = 0;
	uint32_t i;

	if (css_font_face_count_srcs(ff, &n_srcs) != CSS_OK || n_srcs == 0) {
		return NSERROR_NOT_FOUND;
	}

	face->srcs = calloc(n_srcs, sizeof(struct webfont_src));
	if (face->srcs == NULL) {
		return NSERROR_NOMEM;
	}

	for (i = 0; i < n_srcs; i++) {
		const css_font_face_src *src = NULL;
		lwc_string *location = NULL;
		nsurl *url = NULL;

		if (css_font_face_get_src(ff, i, &src) != CSS_OK) {
			continue;
		}

		if (css_font_face_src_location_type(src) !=
				CSS_FONT_FACE_LOCATION_TYPE_URI) {
			continue;
		}

		if (css_font_face_src_get_location(src, &location) != CSS_OK ||
				location == NULL) {
			continue;
		}

		if (nsurl_create(lwc_string_data(location), &url) !=
				NSERROR_OK) {
			continue;
		}

		if (webfont_src_usable(css_font_face_src_format(src), url) ==
				false) {
			nsurl_unref(url);
			continue;
		}

		face->srcs[face->n_srcs++].url = url;
	}

	if (face->n_srcs == 0) {
		free(face->srcs);
		face->srcs = NULL;
		return NSERROR_NOT_FOUND;
	}

	return NSERROR_OK;
}


/**
 * Read the unicode-range descriptor into  face.
 *
 * Absent (or unreadable) leaves the list empty, which every caller reads as
 * "covers everything" -- the spec's default of U+0-10FFFF.
 */
static void webfont_read_uranges(const css_font_face *ff,
		struct webfont_face *face)
{
	uint32_t n = 0, i;

	if (css_font_face_count_unicode_ranges(ff, &n) != CSS_OK || n == 0) {
		return;
	}

	face->uranges = malloc(n * 2 * sizeof(*face->uranges));
	if (face->uranges == NULL) {
		return;
	}

	for (i = 0; i < n; i++) {
		uint32_t start, end;

		if (css_font_face_get_unicode_range(ff, i, &start, &end) !=
				CSS_OK) {
			free(face->uranges);
			face->uranges = NULL;
			face->n_uranges = 0;
			return;
		}
		face->uranges[i * 2] = start;
		face->uranges[i * 2 + 1] = end;
	}

	face->n_uranges = n;
}


/**
 * Which codepoint blocks does this document's source hold?
 *
 * The unicode-range test needs to know what the page is made of, and the
 * cheapest honest answer is the source itself: the text a font will be asked
 * to draw is in there, along with markup and script that only ever widen the
 * answer. UTF-8 only -- for any other encoding the bytes are not codepoints
 * and the whole set is reported as used, which is what this did before the
 * test existed.
 *
 * Rescanned when the source has grown, so a face asked about mid-parse is not
 * judged against the first few kilobytes forever.
 */
static void webfont_forget_asks(struct html_webfonts *wf);

static void webfont_doc_blocks(html_content *c)
{
	struct html_webfonts *wf = c->webfonts;
	const uint8_t *data;
	size_t len = 0, i;

	if (wf->blocks_all) {
		return;
	}

	if (c->encoding == NULL ||
	    strcasecmp(c->encoding, "UTF-8") != 0) {
		wf->blocks_all = true;
		return;
	}

	/* content__get_source_data(), not content_get_source_data(): the
	 * public one takes an hlcache_handle and this side of the fence has a
	 * struct content. The two are different types with a pointer as their
	 * first member, so the wrong one compiles with a warning and then
	 * walks: handle->entry became c->llcache, ->content became the
	 * llcache_object, and the source pointer came out of whatever was at
	 * the front of that. It read plausible lengths for a whole page's
	 * worth of loads -- and page-faulted the moment the chain reached a
	 * NULL, which is what opening weather.com's location picker did (its
	 * injected <style> drives a webfont rescan, which re-asks every
	 * family, which lands here).
	 *
	 * The NULL check is ours to make: content__get_source_data() guards
	 * only its content pointer, then hands c->llcache straight to
	 * llcache_handle_get_source_data(), which dereferences it. */
	if (c->base.llcache == NULL) {
		return;
	}

	data = content__get_source_data(&c->base, &len);
	if (data == NULL || len <= wf->blocks_scanned) {
		return;
	}

	/* Rescanning is a pass over the whole source, and this is reached from
	 * html_webfont_note_style() -- once per element style. So do it in
	 * 64 KB steps while the document is still arriving, and once more when
	 * it is complete; between those the bitmap is a little short, which
	 * only ever defers a fetch to the next step. */
	if (c->parse_completed == false && len < wf->blocks_scanned + 65536) {
		return;
	}

	/* From the start each time rather than from blocks_scanned: a
	 * multi-byte sequence can straddle the old end, and rescanning a few
	 * hundred kilobytes of already-decoded bytes costs less than the
	 * bookkeeping to avoid it. */
	memset(wf->blocks, 0, sizeof(wf->blocks));

	for (i = 0; i < len; ) {
		uint32_t cp = data[i];
		unsigned int extra, k, block;

		if (cp < 0x80) {
			extra = 0;
		} else if ((cp & 0xE0) == 0xC0) {
			extra = 1; cp &= 0x1F;
		} else if ((cp & 0xF0) == 0xE0) {
			extra = 2; cp &= 0x0F;
		} else if ((cp & 0xF8) == 0xF0) {
			extra = 3; cp &= 0x07;
		} else {
			i++;	/* stray continuation byte */
			continue;
		}

		if (i + extra >= len) {
			break;
		}

		for (k = 1; k <= extra; k++) {
			cp = (cp << 6) | (data[i + k] & 0x3F);
		}
		i += extra + 1;

		block = (cp > 0xFFFF) ? (WEBFONT_BLOCKS - 1) : (unsigned int) cp;
		wf->blocks[block >> 3] |= (uint8_t) (1u << (block & 7));
	}

	wf->blocks_scanned = len;

	/* The answer to "does the page use this subset?" has just changed, so
	 * every family already decided about has to be asked again -- a face
	 * turned down for want of evidence is otherwise never reconsidered,
	 * and which slice of Inter got fetched came down to whether a
	 * stylesheet happened to arrive after the text did. */
	webfont_forget_asks(wf);
}


/**
 * Is any character this face carries actually in the document?
 *
 * A font served as unicode-range subsets declares one @font-face per subset;
 * fetching all of them costs six or seven files per weight (weather.com's
 * Inter is 28 declarations, 700 KB) to draw text out of one or two. This is
 * the test that keeps the fetch to the subsets the page can use.
 */
static bool webfont_face_wanted_here(html_content *c,
		const struct webfont_face *face)
{
	struct html_webfonts *wf = c->webfonts;
	unsigned int i;

	if (face->n_uranges == 0) {
		return true;	/* no descriptor: covers everything */
	}

	webfont_doc_blocks(c);

	if (wf->blocks_all) {
		return true;
	}

	for (i = 0; i < face->n_uranges; i++) {
		uint32_t start = face->uranges[i * 2];
		uint32_t end = face->uranges[i * 2 + 1];
		unsigned int b, first, last;

		first = (start > 0xFFFF) ? (WEBFONT_BLOCKS - 1) :
				(unsigned int) start;
		last = (end > 0xFFFF) ? (WEBFONT_BLOCKS - 1) :
				(unsigned int) end;

		for (b = first; b <= last; b++) {
			if (wf->blocks[b >> 3] & (1u << (b & 7))) {
				return true;
			}
		}
	}

	return false;
}


/**
 * Is \a face the declaration \a ff describes?
 *
 * A rebuilt selection context re-reads the same sheets, so the same
 * declarations come back; matching them to what is already in the table is
 * what stops a late stylesheet re-downloading every font on the page.
 */
static bool webfont_face_matches(const struct webfont_face *face,
		lwc_string *family, uint16_t wmin, uint16_t wmax, bool italic)
{
	bool same = false;

	if (face->weight_min != wmin || face->weight_max != wmax ||
			face->italic != italic) {
		return false;
	}

	return lwc_string_caseless_isequal(face->family, family, &same) ==
			lwc_error_ok && same;
}


/**
 * Do two declarations point at the same file(s)?
 *
 * Family, weight and style do NOT identify a declaration: a font split into
 * unicode-range slices declares one @font-face per slice, all of them with
 * the same family, the same weight and the same style, differing only in
 * `src` and `unicode-range`. Next.js emits seven of them per weight for a
 * Google font, and weather.com's Inter is exactly that -- 29 declarations
 * where the table held 4, because the sameness test had nothing but the
 * triple to go on and every slice after the first looked like a re-read of
 * the first one.
 *
 * The surviving slice was Cyrillic-ext (it comes first in the sheet), so
 * every latin character on the page fell back -- and the digits, which the
 * fallback face draws nothing for at that size, simply vanished: "Feels
 * Like 79°" rendered as "Feels Like °", "10 Day" as "Day", "As of 4:55 AM"
 * as "As of : AM".
 */
/**
 * Release a face's src list (a declaration that turned out to be a duplicate,
 * or one there is no room for).
 */
static void webfont_drop_srcs(struct webfont_face *face)
{
	unsigned int i;

	for (i = 0; i < face->n_srcs; i++) {
		nsurl_unref(face->srcs[i].url);
	}
	free(face->srcs);
	face->srcs = NULL;
	face->n_srcs = 0;
	free(face->uranges);
	face->uranges = NULL;
	face->n_uranges = 0;
}


static bool webfont_same_srcs(const struct webfont_face *face,
		const struct webfont_face *other)
{
	unsigned int i;

	if (face->n_srcs != other->n_srcs) {
		return false;
	}

	for (i = 0; i < face->n_srcs; i++) {
		if (nsurl_compare(face->srcs[i].url, other->srcs[i].url,
				NSURL_COMPLETE) == false) {
			return false;
		}
	}

	return true;
}


/* exported interface documented in html/webfont.h */
void html_webfont_scan(html_content *c, css_select_ctx *select_ctx)
{
	css_select_font_faces_results *results = NULL;
	struct html_webfonts *wf;
	uint32_t i;

	if (select_ctx == NULL) {
		return;
	}

	if (nsoption_fast_off(enable_webfonts) == false) {
		return;
	}

	if (guit->layout->add_font == NULL) {
		return; /* frontend has no font system to put them in */
	}

	if (css_select_font_faces_all(select_ctx, &c->media, &c->unit_len_ctx,
			&results) != CSS_OK || results == NULL) {
		return;
	}

	if (c->webfonts == NULL) {
		c->webfonts = calloc(1, sizeof(struct html_webfonts));
		if (c->webfonts == NULL) {
			css_select_font_faces_results_destroy(results);
			return;
		}
	}
	wf = c->webfonts;

	for (i = 0; i < results->n_font_faces; i++) {
		const css_font_face *ff = results->font_faces[i];
		lwc_string *family = NULL;
		uint16_t wmin = 400, wmax = 400;
		bool italic;
		struct webfont_face *faces;
		struct webfont_face *face;
		struct webfont_face probe;
		unsigned int j;

		if (css_font_face_get_font_family(ff, &family) != CSS_OK ||
				family == NULL) {
			continue;
		}

		css_font_face_font_weight_range(ff, &wmin, &wmax);
		italic = css_font_face_font_style(ff) != CSS_FONT_STYLE_NORMAL;

		/* The src list is part of the declaration's identity (see
		 * webfont_same_srcs), so it has to be read before the
		 * already-known test rather than into the new slot after it. */
		memset(&probe, 0, sizeof(probe));
		if (webfont_read_srcs(ff, &probe) != NSERROR_OK) {
			continue; /* nothing loadable */
		}
		webfont_read_uranges(ff, &probe);

		/* Already known: a context rebuild, not a new declaration. */
		for (j = 0; j < wf->n_faces; j++) {
			if (webfont_face_matches(&wf->faces[j], family,
					wmin, wmax, italic) &&
			    webfont_same_srcs(&wf->faces[j], &probe)) {
				break;
			}
		}

		/* Declarations are cheap, but not free, and a generated sheet
		 * can hold thousands -- well past anything the load cap will
		 * let through. */
		faces = NULL;
		if (j == wf->n_faces && wf->n_faces < WEBFONT_MAX_FACES * 4) {
			faces = realloc(wf->faces,
					(wf->n_faces + 1) * sizeof(*faces));
		}

		if (faces == NULL) {
			webfont_drop_srcs(&probe);
			if (j == wf->n_faces) {
				break; /* capped or out of memory: stop */
			}
			continue; /* a re-read of one already in the table */
		}
		wf->faces = faces;

		face = &wf->faces[wf->n_faces];
		*face = probe;
		face->weight_min = wmin;
		face->weight_max = wmax;
		face->italic = italic;
		face->family = lwc_string_ref(family);
		wf->n_faces++;
	}

	css_select_font_faces_results_destroy(results);

	if (wf->n_faces > 0) {
		extern void nsk_log(const char *);
		char b[96];

		snprintf(b, sizeof(b), "WEBFONT %u face(s) declared\n",
				wf->n_faces);
		nsk_log(b);
	}

	/* A face declared by a late sheet may be for a family the page is
	 * already using, whose styles are computed and cached and will not
	 * come back through html_webfont_note_style(). Re-ask every question
	 * already asked, against the table as it now stands. */
	if (wf->n_asked > 0) {
		struct webfont_ask *old = wf->asked;
		unsigned int n = wf->n_asked;
		unsigned int k;

		wf->asked = NULL;
		wf->n_asked = 0;
		wf->asked_alloc = 0;

		for (k = 0; k < n; k++) {
			html_webfont_request(c, old[k].family,
					old[k].weight, old[k].italic);
			lwc_string_unref(old[k].family);
		}

		free(old);
	}
}


/******************************************************************************
 * Fetching                                                                   *
 ******************************************************************************/

/**
 * Throw away every measurement the layout took in the fallback face.
 *
 * The intrinsic widths are memoised: layout_minmax_block() returns at once if
 * the box still carries a max_width, layout_minmax_line() measures a text run
 * only while box->width is UNKNOWN_WIDTH, and lh__space_after() the same for
 * box->space. That cache is what makes a re-layout cheap -- and it is also
 * why re-running the layout after a face arrives did nothing: every width was
 * still the fallback face's answer.
 *
 * The visible cost was a line-break budget one glyph too small everywhere the
 * webfont is wider than the fallback. www.firefox.com sized its nav items off
 * the fallback and then painted Mozilla Text VF into them, so "Browser" came
 * out "Browse", "Features" "Feature", "Firefox Privacy Notice" "Firefox
 * Privacy Noti", and the carousel's "Select what you want to bring with you"
 * lost the "to" over the line break.
 *
 * Only the memoised INTRINSIC values are cleared. box->width is a used width
 * for everything except a text run, and layout writes it afresh from the
 * containing block on every pass, so it is reset only where it caches a
 * measurement.
 */
static void webfont_dirty_measurements(struct box *box)
{
	struct box *c;

	if (box == NULL)
		return;

	box->min_width = UNKNOWN_WIDTH;
	box->max_width = UNKNOWN_MAX_WIDTH;

	if (box->text != NULL)
		box->width = UNKNOWN_WIDTH;

	/* 0 means "no space follows"; anything else is a measured width. */
	if (box->space != 0)
		box->space = UNKNOWN_WIDTH;

	for (c = box->children; c != NULL; c = c->next)
		webfont_dirty_measurements(c);

	for (c = box->float_children; c != NULL; c = c->next_float)
		webfont_dirty_measurements(c);

}

static void webfont_reflow(void *pw)
{
	html_content *c = pw;

	c->webfonts->reflow_scheduled = false;

	if (c->base.status != CONTENT_STATUS_READY &&
			c->base.status != CONTENT_STATUS_DONE) {
		/* The first layout has not run yet; it will use the face. */
		return;
	}

	webfont_dirty_measurements(c->layout);

	content__reformat(&c->base, false, c->base.available_width,
			c->base.available_height);
}


/**
 * Every measurement on the page was taken in the fallback face, so the layout
 * has to be redone rather than repainted. Coalesced, because faces arrive in
 * bursts.
 */
static void webfont_reflow_soon(html_content *c)
{
	if (c->webfonts->reflow_scheduled) {
		return;
	}

	c->webfonts->reflow_scheduled = true;
	guit->misc->schedule(WEBFONT_REFLOW_DELAY, webfont_reflow, c);
}


static void webfont_start_fetch(html_content *c, struct webfont_face *face);


/**
 * Start fetches for faces the page has asked for, up to the in-flight limit.
 *
 * Wanting and fetching are kept apart so that a family with more slices than
 * the limit -- a five-way subsetted Google Fonts family, say -- gets the rest
 * of them as the first ones finish, instead of the tail being dropped on the
 * floor because the limit happened to be reached while it was being asked
 * for.
 */
static void webfont_pump(html_content *c)
{
	struct html_webfonts *wf = c->webfonts;
	unsigned int i;

	/* A src candidate that fails without ever leaving this call stack --
	 * a URL the fetcher rejects out of hand -- runs
	 * start -> try_next -> pump from inside the pump below. One level of
	 * that per face would be a stack frame per declaration on the page.
	 * The outermost pump will pick up whatever the inner ones left. */
	if (wf->pumping) {
		return;
	}
	wf->pumping = true;

	for (i = 0; i < wf->n_faces; i++) {
		struct webfont_face *face = &wf->faces[i];

		if (wf->n_active >= WEBFONT_MAX_ACTIVE ||
				wf->n_loaded >= WEBFONT_MAX_FACES) {
			break;
		}

		if (face->wanted && face->requested == false &&
		    face->loaded == false && face->failed == false) {
			webfont_start_fetch(c, face);
		}
	}

	wf->pumping = false;
}


/** Let go of a finished fetch. */
static void webfont_release(struct html_webfonts *wf,
		struct webfont_face *face)
{
	if (face->fetch == NULL) {
		return;
	}

	hlcache_handle_release(face->fetch);
	face->fetch = NULL;
	wf->n_active--;
}


/**
 * Move a face on to its next src candidate, or retire it.
 *
 * A src list exists precisely so that a browser can fall through it, and the
 * reasons a candidate fails here are the ordinary ones -- a 404, a CDN that
 * serves the file as application/octet-stream, a format the hint lied about.
 */
static void webfont_try_next(html_content *c, struct webfont_face *face)
{
	if (face->next_src < face->n_srcs) {
		webfont_start_fetch(c, face);
		return;
	}

	{
		/* Named, because "the page did not get its font" is otherwise
		 * only visible as an HLCBAD or a fetch error a long way from
		 * anything that says which family it belonged to. */
		extern void nsk_log(const char *);
		char b[128];

		snprintf(b, sizeof(b), "WEBFONT gave up on %.48s w=%u-%u%s\n",
			lwc_string_data(face->family),
			(unsigned) face->weight_min,
			(unsigned) face->weight_max,
			face->italic ? " italic" : "");
		nsk_log(b);
	}

	face->failed = true;
	face->requested = false;

	/* A slot in the in-flight budget has just come free. */
	webfont_pump(c);
}


static nserror webfont_callback(hlcache_handle *handle,
		const hlcache_event *event, void *pw)
{
	html_content *c = pw;
	struct html_webfonts *wf = c->webfonts;
	struct webfont_face *face = NULL;
	unsigned int i;

	for (i = 0; i < wf->n_faces; i++) {
		if (wf->faces[i].fetch == handle) {
			face = &wf->faces[i];
			break;
		}
	}

	if (face == NULL) {
		/* Already released; nothing owns this any more. */
		return NSERROR_OK;
	}

	switch (event->type) {
	case CONTENT_MSG_DONE:
	{
		const uint8_t *data;
		size_t len = 0;
		char *family;
		nserror error = NSERROR_INVALID;

		data = content_get_source_data(handle, &len);

		if (data == NULL || len == 0 || len > WEBFONT_MAX_FILE ||
				wf->bytes + len > WEBFONT_MAX_BYTES ||
				wf->n_loaded >= WEBFONT_MAX_FACES) {
			webfont_release(wf, face);
			webfont_try_next(c, face);
			break;
		}

		/* lwc strings are NUL terminated, but the font system wants a
		 * plain string of its own; it copies what it is given. */
		family = strdup(lwc_string_data(face->family));
		if (family == NULL) {
			webfont_release(wf, face);
			face->failed = true;
			break;
		}

		/* The bytes belong to the content, so the face has to be
		 * built before the handle is released -- releasing first
		 * leaves `data` pointing into a freed content. */
		error = guit->layout->add_font(family,
				face->weight_min, face->weight_max,
				face->italic, data, len, &face->font_id);
		free(family);

		webfont_release(wf, face);

		{
			extern void nsk_log(const char *);
			char b[160];

			snprintf(b, sizeof(b),
				"WEBFONT %s %.48s w=%u-%u%s %u bytes\n",
				error == NSERROR_OK ? "loaded" : "REJECTED",
				lwc_string_data(face->family),
				(unsigned) face->weight_min,
				(unsigned) face->weight_max,
				face->italic ? " italic" : "",
				(unsigned) len);
			nsk_log(b);
		}

		if (error == NSERROR_NOSPACE) {
			/* The font system is full, which the next candidate
			 * would hit just as squarely. Give up on this face
			 * rather than downloading a second copy of it to be
			 * told the same thing. */
			face->failed = true;
			break;
		}

		if (error != NSERROR_OK) {
			/* The file was not a font this system can read --
			 * a WOFF2 on a build without brotli, an EOT behind a
			 * lying hint, or a truncated download. The next
			 * candidate may well be readable. */
			webfont_try_next(c, face);
			break;
		}

		face->loaded = true;
		wf->n_loaded++;
		wf->bytes += len;

		webfont_pump(c);
		webfont_reflow_soon(c);
		break;
	}

	case CONTENT_MSG_ERROR:
		webfont_release(wf, face);
		webfont_try_next(c, face);
		break;

	default:
		break;
	}

	return NSERROR_OK;
}


static void webfont_start_fetch(html_content *c, struct webfont_face *face)
{
	struct html_webfonts *wf = c->webfonts;
	nserror error;

	if (face->next_src >= face->n_srcs) {
		face->failed = true;
		return;
	}

	face->requested = true;

	error = hlcache_handle_retrieve(face->srcs[face->next_src].url,
			HLCACHE_RETRIEVE_SNIFF_TYPE,
			content_get_url(&c->base), NULL,
			webfont_callback, c, NULL, CONTENT_FONT,
			&face->fetch);

	face->next_src++;

	if (error != NSERROR_OK) {
		face->fetch = NULL;
		webfont_try_next(c, face);
		return;
	}

	wf->n_active++;
}


/******************************************************************************
 * Matching a style to a declaration                                          *
 ******************************************************************************/

/**
 * How badly \a face misses \a weight, by the CSS font-matching rules.
 *
 * Lower is better. The rules are asymmetric on purpose: for a desired weight
 * of 400 the next thing to try is 500 and only then the lighter faces, for
 * 500 it is 400, and outside 400..500 the search runs towards the desired
 * weight's own side first. Getting this wrong is visible -- a page asking for
 * 600 and given the 300 face rather than the 700 one looks washed out.
 */
static int webfont_weight_distance(const struct webfont_face *face, int weight)
{
	int lo = face->weight_min;
	int hi = face->weight_max;
	bool heavier;

	if (weight >= lo && weight <= hi) {
		return 0;
	}

	heavier = weight < lo;

	if (weight < 400) {
		/* lighter faces first, then anything heavier */
		return heavier ? 1000 + (lo - weight) : (weight - hi);
	}

	if (weight > 500) {
		/* heavier faces first, then anything lighter */
		return heavier ? (lo - weight) : 1000 + (weight - hi);
	}

	/* 400 and 500 look at each other before anything else. */
	if (weight == 400 && lo <= 500 && hi >= 500) {
		return 1;
	}
	if (weight == 500 && lo <= 400 && hi >= 400) {
		return 1;
	}

	return heavier ? 1000 + (lo - weight) : 2000 + (weight - hi);
}


/**
 * Pick the face a style should get, and fetch it and its unicode-range
 * siblings.
 *
 * \return true if the family is one this document declares faces for, whether
 *         or not anything was fetched -- the caller stops walking the
 *         font-family list at the first such family, exactly as the cascade
 *         does when it picks the family to render in.
 */
static bool webfont_request_family(html_content *c, lwc_string *family,
		int weight, bool italic)
{
	struct html_webfonts *wf = c->webfonts;
	struct webfont_face *best = NULL;
	int best_score = 0;
	unsigned int i;
	bool any = false;

	for (i = 0; i < wf->n_faces; i++) {
		struct webfont_face *face = &wf->faces[i];
		bool same = false;
		int score;

		if (face->family == NULL ||
		    lwc_string_caseless_isequal(face->family, family,
				&same) != lwc_error_ok || same == false) {
			continue;
		}

		any = true;

		/* An italic run takes a roman face rather than nothing: the
		 * port has no synthetic italic for a webfont, and the
		 * author's typeface upright still reads closer to the design
		 * than a bundled face slanted. Ranked below a real italic. */
		score = webfont_weight_distance(face, weight) +
				(face->italic != italic ? 10000 : 0);

		if (best == NULL || score < best_score) {
			best = face;
			best_score = score;
		}
	}

	if (best == NULL) {
		return any;
	}

	/* Want the winner and every face identical to it in weight and style:
	 * those are the unicode-range slices of one font, and the frontend
	 * falls through them per character. */
	for (i = 0; i < wf->n_faces; i++) {
		struct webfont_face *face = &wf->faces[i];

		if (face->family == NULL) {
			continue;
		}

		if (webfont_face_matches(face, best->family,
				best->weight_min, best->weight_max,
				best->italic) &&
		    webfont_face_wanted_here(c, face)) {
			face->wanted = true;
		}
	}

	webfont_pump(c);

	return true;
}


/**
 * Drop every recorded (family, weight, italic) decision.
 *
 * The next html_webfont_request() for each of them therefore runs the face
 * search again. Callers that want the searches re-run right now do it through
 * the loop at the end of html_webfont_scan().
 */
static void webfont_forget_asks(struct html_webfonts *wf)
{
	unsigned int i;

	for (i = 0; i < wf->n_asked; i++) {
		lwc_string_unref(wf->asked[i].family);
	}
	free(wf->asked);
	wf->asked = NULL;
	wf->n_asked = 0;
	wf->asked_alloc = 0;
}


/**
 * Remember that this (family, weight, italic) has been decided about.
 *
 * \return true if it is new
 */
static bool webfont_ask_is_new(struct html_webfonts *wf, lwc_string *family,
		int weight, bool italic)
{
	struct webfont_ask *asked;
	unsigned int i;

	for (i = 0; i < wf->n_asked; i++) {
		/* Family names are interned, so identity is equality here --
		 * and this runs once per element style, so it wants to be a
		 * pointer compare and nothing more. Two spellings of one name
		 * are two entries, which costs a second lookup and no more. */
		if (wf->asked[i].family == family &&
		    wf->asked[i].weight == weight &&
		    wf->asked[i].italic == italic) {
			return false;
		}
	}

	if (wf->n_asked == wf->asked_alloc) {
		unsigned int want = wf->asked_alloc ? wf->asked_alloc * 2 : 8;

		if (want > 256) {
			return false; /* a page generating families: stop */
		}

		asked = realloc(wf->asked, want * sizeof(*asked));
		if (asked == NULL) {
			return false;
		}
		wf->asked = asked;
		wf->asked_alloc = want;
	}

	wf->asked[wf->n_asked].family = lwc_string_ref(family);
	wf->asked[wf->n_asked].weight = weight;
	wf->asked[wf->n_asked].italic = italic;
	wf->n_asked++;

	/* Which families the page actually asks for. Without it, a font that
	 * is declared and never fetched (udemy.com: "17 face(s) declared" and
	 * not one load) leaves no trace of what the styles wanted instead. */
	if (wf->n_asked <= 32) {
		extern void nsk_log(const char *);
		char b[128];

		snprintf(b, sizeof(b), "WEBFONT ask %.64s w=%d%s\n",
				lwc_string_data(family), weight,
				italic ? " italic" : "");
		nsk_log(b);
	}

	return true;
}


/* exported interface documented in html/webfont.h */
void html_webfont_request(html_content *c, lwc_string *family, int weight,
		bool italic)
{
	if (c->webfonts == NULL || c->webfonts->n_faces == 0) {
		return;
	}

	if (webfont_ask_is_new(c->webfonts, family, weight, italic) == false) {
		return;
	}

	webfont_request_family(c, family, weight, italic);
}


/** The numeric weight a computed style asks for. */
static int webfont_style_weight(const css_computed_style *style)
{
	switch (css_computed_font_weight(style)) {
	case CSS_FONT_WEIGHT_100: return 100;
	case CSS_FONT_WEIGHT_200: return 200;
	case CSS_FONT_WEIGHT_300: return 300;
	case CSS_FONT_WEIGHT_500: return 500;
	case CSS_FONT_WEIGHT_600: return 600;
	case CSS_FONT_WEIGHT_700:
	case CSS_FONT_WEIGHT_BOLD: return 700;
	case CSS_FONT_WEIGHT_800: return 800;
	case CSS_FONT_WEIGHT_900: return 900;
	default: return 400;
	}
}


/* exported interface documented in html/webfont.h */
void html_webfont_note_style(html_content *c, const css_computed_style *style)
{
	struct html_webfonts *wf = c->webfonts;
	lwc_string **families = NULL;
	int weight;
	bool italic;
	unsigned int i;

	if (wf == NULL || wf->n_faces == 0 || style == NULL) {
		return;
	}

	css_computed_font_family(style, &families);
	if (families == NULL) {
		return;
	}

	weight = webfont_style_weight(style);
	italic = css_computed_font_style(style) != CSS_FONT_STYLE_NORMAL;

	/* First family with a declaration wins, and the walk stops there: the
	 * families after it are the fallbacks, and fetching a font for a
	 * fallback that will never be reached is a download for nothing. */
	for (i = 0; families[i] != NULL; i++) {
		if (webfont_ask_is_new(wf, families[i], weight, italic) ==
				false) {
			/* Asked before. Whether it resolved to a webfont was
			 * settled then, and re-deciding it here would need
			 * the answer kept per ask; stopping is right for the
			 * common case (it did resolve) and costs one skipped
			 * fallback lookup in the other. */
			break;
		}

		if (webfont_request_family(c, families[i], weight, italic)) {
			break;
		}
	}
}


/* exported interface documented in html/webfont.h */
void html_webfont_fini(html_content *c)
{
	struct html_webfonts *wf = c->webfonts;
	unsigned int i;

	if (wf == NULL) {
		return;
	}

	if (wf->reflow_scheduled) {
		guit->misc->schedule(-1, webfont_reflow, c);
	}

	for (i = 0; i < wf->n_faces; i++) {
		struct webfont_face *face = &wf->faces[i];
		unsigned int j;

		if (face->fetch != NULL) {
			hlcache_handle_abort(face->fetch);
			hlcache_handle_release(face->fetch);
			face->fetch = NULL;
		}

		if (face->loaded && guit->layout->drop_font != NULL) {
			guit->layout->drop_font(face->font_id);
		}

		for (j = 0; j < face->n_srcs; j++) {
			nsurl_unref(face->srcs[j].url);
		}
		free(face->srcs);
		free(face->uranges);

		if (face->family != NULL) {
			lwc_string_unref(face->family);
		}
	}

	for (i = 0; i < wf->n_asked; i++) {
		lwc_string_unref(wf->asked[i].family);
	}

	free(wf->faces);
	free(wf->asked);
	free(wf);
	c->webfonts = NULL;
}

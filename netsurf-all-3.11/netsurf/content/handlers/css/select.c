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

#include <assert.h>
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "utils/nsoption.h"
#include "utils/corestrings.h"
#include "utils/utils.h"
#include "utils/log.h"
#include "utils/nsurl.h"
#include "netsurf/plot_style.h"
#include "netsurf/url_db.h"
#include "desktop/system_colour.h"

#include "content/hlcache.h"
#include "css/internal.h"
#include <dom/html/html_input_element.h>
#include <dom/html/html_option_element.h>
#include <dom/html/html_select_element.h>
#include <dom/html/html_text_area_element.h>

#include "content/handlers/css/customprops.h"
#include "css/hints.h"
#include "css/select.h"
#include "css/css.h"
#include "html/css.h"
#include "html/html.h"
#include "html/form_internal.h"
#include "html/shadow.h"
#include "javascript/js.h"
#include "kolibrios/kolibri_prof.h"
#include "content/fetchers/https_kolibri.h"
#include "kolibrios/kolibri_debug.h"

static css_error node_name(void *pw, void *node, css_qname *qname);
static css_error node_classes(void *pw, void *node,
		lwc_string ***classes, uint32_t *n_classes);
static css_error node_id(void *pw, void *node, lwc_string **id);
static css_error named_parent_node(void *pw, void *node,
		const css_qname *qname, void **parent);
static css_error named_sibling_node(void *pw, void *node,
		const css_qname *qname, void **sibling);
static css_error named_generic_sibling_node(void *pw, void *node,
		const css_qname *qname, void **sibling);
static css_error parent_node(void *pw, void *node, void **parent);
static css_error sibling_node(void *pw, void *node, void **sibling);
static css_error node_has_name(void *pw, void *node,
		const css_qname *qname, bool *match);
static css_error node_has_class(void *pw, void *node,
		lwc_string *name, bool *match);
static css_error node_has_id(void *pw, void *node,
		lwc_string *name, bool *match);
static css_error node_has_attribute(void *pw, void *node,
		const css_qname *qname, bool *match);
static css_error node_has_attribute_equal(void *pw, void *node,
		const css_qname *qname, lwc_string *value,
		bool *match);
static css_error node_has_attribute_dashmatch(void *pw, void *node,
		const css_qname *qname, lwc_string *value,
		bool *match);
static css_error node_has_attribute_includes(void *pw, void *node,
		const css_qname *qname, lwc_string *value,
		bool *match);
static css_error node_has_attribute_prefix(void *pw, void *node,
		const css_qname *qname, lwc_string *value,
		bool *match);
static css_error node_has_attribute_suffix(void *pw, void *node,
		const css_qname *qname, lwc_string *value,
		bool *match);
static css_error node_has_attribute_substring(void *pw, void *node,
		const css_qname *qname, lwc_string *value,
		bool *match);
static css_error node_is_root(void *pw, void *node, bool *match);
static css_error node_count_siblings(void *pw, void *node,
		bool same_name, bool after, int32_t *count);
static css_error node_is_empty(void *pw, void *node, bool *match);
static css_error node_is_link(void *pw, void *node, bool *match);
static css_error node_is_hover(void *pw, void *node, bool *match);
static css_error node_is_active(void *pw, void *node, bool *match);
static css_error node_is_focus(void *pw, void *node, bool *match);
static css_error node_is_enabled(void *pw, void *node, bool *match);
static css_error node_is_disabled(void *pw, void *node, bool *match);
static css_error node_is_checked(void *pw, void *node, bool *match);
static css_error node_is_target(void *pw, void *node, bool *match);
static css_error node_is_lang(void *pw, void *node,
		lwc_string *lang, bool *match);
static css_error ua_default_for_property(void *pw, uint32_t property,
		css_hint *hint);
static css_error set_libcss_node_data(void *pw, void *node,
		void *libcss_node_data);
static css_error get_libcss_node_data(void *pw, void *node,
		void **libcss_node_data);
static css_error parent_style(void *pw, void *node,
		const css_computed_style **style);
static css_error node_scope(void *pw, void *node, uint32_t *scope,
		uint32_t *host_scope, uint32_t *slot_scopes,
		uint32_t *n_slot_scopes);
static css_error node_first_child(void *pw, void *node, void **child);
static css_error node_next_sibling(void *pw, void *node, void **sibling);
static css_error node_shadow_host(void *pw, void *node, void **host);
static css_error node_has_part(void *pw, void *node,
		lwc_string *name, bool *match);
static css_error node_is_state(void *pw, void *node,
		uint32_t state, bool *match);
static css_error node_host_scope(void *pw, void *node, uint32_t *host_scope);

/**
 * Selection callback table for libcss
 */
/* HUNTING: css select costs ~1 ms an element here against 30 us on the host.
 *
 * The host harness (hosttools/selperf.c) drives libcss with a SYNTHETIC
 * handler over a fake three-node tree, so it measures libcss and nothing
 * else. On the device libcss calls back into the handler below for every
 * simple selector it tests, and each of those goes through libdom on a real
 * document -- 12.6k elements deep, with `style-scope ytd-video-renderer`
 * class lists. That difference is the obvious candidate for the gap and
 * nothing has ever measured it.
 *
 * Counts only, no timing: the profiler clock steps 10 ms, so a per-call
 * stamp would measure nothing and cost a syscall. Calls-per-select is the
 * number that says whether to attack libcss, this handler, or libdom.
 */
enum {
	NSK_SELCB_NAME, NSK_SELCB_CLASSES, NSK_SELCB_ID,
	NSK_SELCB_HAS_NAME, NSK_SELCB_HAS_CLASS, NSK_SELCB_HAS_ID,
	NSK_SELCB_HAS_ATTR, NSK_SELCB_HAS_ATTR_VAL,
	NSK_SELCB_ANCESTOR, NSK_SELCB_PARENT, NSK_SELCB_SIBLING,
	NSK_SELCB_COUNT_SIB, NSK_SELCB_NODE_DATA_GET, NSK_SELCB_NODE_DATA_SET,
	NSK_SELCB_PARENT_STYLE, NSK_SELCB_IS_STATE, NSK_SELCB_IS_LINK,
	NSK_SELCB_IS_ROOT, NSK_SELCB_IS_EMPTY, NSK_SELCB_PRES_HINT,
	NSK_SELCB_MAX
};

static const char * const nsk_selcb_name[NSK_SELCB_MAX] = {
	"node_name", "node_classes", "node_id",
	"has_name", "has_class", "has_id",
	"has_attr", "has_attr_value",
	"named_ancestor", "named_parent", "sibling",
	"count_siblings", "node_data_get", "node_data_set",
	"parent_style", "is_state", "is_link",
	"is_root", "is_empty", "pres_hint"
};

static unsigned int nsk_selcb[NSK_SELCB_MAX];
static unsigned int nsk_selcb_selects;

/* Every css_select_style() ever, never reset -- the F12 dump zeroes the
 * counters above, and a re-box wants a delta across its own conversion. */
unsigned int nsk_select_calls;

/* libcss's own counters (src/select/select.c), no header there: the
 * ancestor-filter blooms (a select whose parent had none gets a saturated
 * one, which rejects nothing), and which hash bucket the candidate rules
 * came out of. */
extern unsigned int css_bloom_stat_inherited, css_bloom_stat_saturated;
extern unsigned int css_bloom_stat_built, css_bloom_stat_built_walk;
extern unsigned int css_cand_src;
extern unsigned int css_cand_stat_element, css_cand_stat_class;
extern unsigned int css_cand_stat_id, css_cand_stat_universal;
extern unsigned int css_cand_stat_attr;

/* Callbacks, and the same total split by which hash bucket the rule being
 * matched came from -- see css_cand_src. */
static unsigned int nsk_selcb_src[6];

#define NSK_SELCB(i) (nsk_selcb[(i)]++, nsk_selcb_src[css_cand_src]++)

unsigned int nsk_selsrc[5];

void nsk_selcb_dump(void)
{
	unsigned long total = 0;
	char b[160];
	int i;

	if (nsk_selcb_selects == 0)
		return;

	for (i = 0; i < NSK_SELCB_MAX; i++)
		total += nsk_selcb[i];

	snprintf(b, sizeof(b),
		 "SELCB selects=%u callbacks=%lu (%lu/select)\n",
		 nsk_selcb_selects, total,
		 total / (nsk_selcb_selects ? nsk_selcb_selects : 1));
	nsk_log(b);

	for (i = 0; i < NSK_SELCB_MAX; i++) {
		if (nsk_selcb[i] == 0)
			continue;
		snprintf(b, sizeof(b), "SELCB   %-16s %8u  %5u/select\n",
			 nsk_selcb_name[i], nsk_selcb[i],
			 nsk_selcb[i] / (nsk_selcb_selects ?
					 nsk_selcb_selects : 1));
		nsk_log(b);
	}

	/* Where each select's parent bloom came from since the last dump:
	 * the parent's own, built from the ancestors (the parent's data had
	 * been dropped), or saturated (rejects nothing -- the explosion). */
	{
		static unsigned int inh0, built0, walk0, sat0;
		static unsigned int src0[5];

		snprintf(b, sizeof(b),
			 "SELBLOOM inherited=%u built=%u (walked %u) "
			 "saturated=%u\n",
			 css_bloom_stat_inherited - inh0,
			 css_bloom_stat_built - built0,
			 css_bloom_stat_built_walk - walk0,
			 css_bloom_stat_saturated - sat0);
		nsk_log(b);
		inh0 = css_bloom_stat_inherited;
		built0 = css_bloom_stat_built;
		walk0 = css_bloom_stat_built_walk;
		sat0 = css_bloom_stat_saturated;

		/* Who asked: box construction (initial and re-box alike),
		 * the style-cache recheck, table columns, an unboxed
		 * element's style for script, the stale-style answer. */
		snprintf(b, sizeof(b),
			 "SELSRC construct=%u recheck=%u table=%u "
			 "unboxed=%u stale=%u\n",
			 nsk_selsrc[0] - src0[0], nsk_selsrc[1] - src0[1],
			 nsk_selsrc[2] - src0[2], nsk_selsrc[3] - src0[3],
			 nsk_selsrc[4] - src0[4]);
		nsk_log(b);
		memcpy(src0, nsk_selsrc, sizeof(src0));
	}
}

void nsk_selcb_reset(void)
{
	memset(nsk_selcb, 0, sizeof(nsk_selcb));
	nsk_selcb_selects = 0;
}

/* The same census, but for ONE re-box.
 *
 * The per-load SELCB dump says what a page costs on average; it cannot say
 * why two re-boxes of the SAME 1229 elements differ by 5-7x, which is what
 * ibm.com does in every run measured (0.7-1.3 ms a select for eleven of
 * them, 4.6-22 ms for the two that follow the duplicate drop). Averages hide
 * that by construction, so take a baseline at REBOX start and print the
 * delta with the REBOXFULL line.
 *
 * Counters only, as above: the clock steps 10 ms and a per-call stamp would
 * measure nothing. */
static unsigned int nsk_selcb_mark_v[NSK_SELCB_MAX];
static unsigned int nsk_selcb_mark_sel;
/* libcss's counters above, sampled the same way. */
static unsigned int nsk_bloom_mark_sat;
static unsigned int nsk_bloom_mark_inh;
static unsigned int nsk_cand_mark[5];
static unsigned int nsk_selcb_src_mark[6];

static void nsk_cand_now(unsigned int v[5])
{
	v[0] = css_cand_stat_element;
	v[1] = css_cand_stat_class;
	v[2] = css_cand_stat_id;
	v[3] = css_cand_stat_universal;
	v[4] = css_cand_stat_attr;
}

void nsk_selcb_mark(void)
{
	memcpy(nsk_selcb_mark_v, nsk_selcb, sizeof(nsk_selcb_mark_v));
	nsk_selcb_mark_sel = nsk_selcb_selects;
	nsk_bloom_mark_sat = css_bloom_stat_saturated;
	nsk_bloom_mark_inh = css_bloom_stat_inherited;
	nsk_cand_now(nsk_cand_mark);
	memcpy(nsk_selcb_src_mark, nsk_selcb_src, sizeof(nsk_selcb_src_mark));
}

/* "cb=N/sel top=has_class:N,has_attr:N,named_ancestor:N" -- the three
 * heaviest callbacks since the mark, which is what names the difference. */
void nsk_selcb_since(char *buf, size_t len)
{
	unsigned int d[NSK_SELCB_MAX];
	unsigned int sel = nsk_selcb_selects - nsk_selcb_mark_sel;
	unsigned long total = 0;
	int i, k, used = 0;

	buf[0] = '\0';
	for (i = 0; i < NSK_SELCB_MAX; i++) {
		d[i] = nsk_selcb[i] - nsk_selcb_mark_v[i];
		total += d[i];
	}
	if (sel == 0)
		return;

	{
		unsigned int c[5];
		int k;

		nsk_cand_now(c);
		for (k = 0; k < 5; k++)
			c[k] = (c[k] - nsk_cand_mark[k]) / sel;

		used = snprintf(buf, len,
				"cb=%lu/sel bloom=%u/%u "
				"cand=el%u+cl%u+id%u+univ%u+attr%u "
				"cbsrc=out%u+el%u+cl%u+id%u+univ%u+attr%u "
				"top=",
				total / sel,
				css_bloom_stat_saturated - nsk_bloom_mark_sat,
				(css_bloom_stat_saturated -
					nsk_bloom_mark_sat) +
				(css_bloom_stat_inherited -
					nsk_bloom_mark_inh),
				c[0], c[1], c[2], c[3], c[4],
				(nsk_selcb_src[0] - nsk_selcb_src_mark[0]) /
					sel,
				(nsk_selcb_src[1] - nsk_selcb_src_mark[1]) /
					sel,
				(nsk_selcb_src[2] - nsk_selcb_src_mark[2]) /
					sel,
				(nsk_selcb_src[3] - nsk_selcb_src_mark[3]) /
					sel,
				(nsk_selcb_src[4] - nsk_selcb_src_mark[4]) /
					sel,
				(nsk_selcb_src[5] - nsk_selcb_src_mark[5]) /
					sel);
	}

	for (k = 0; k < 3; k++) {
		int best = -1;

		for (i = 0; i < NSK_SELCB_MAX; i++)
			if (d[i] > 0 && (best < 0 || d[i] > d[best]))
				best = i;
		if (best < 0)
			break;
		used += snprintf(buf + used, (used < (int) len) ?
					len - used : 0,
				 "%s%s:%u", k ? "," : "",
				 nsk_selcb_name[best], d[best] / sel);
		d[best] = 0;
	}
}

static css_select_handler selection_handler = {
	CSS_SELECT_HANDLER_VERSION_6,

	node_name,
	node_classes,
	node_id,
	named_ancestor_node,
	named_parent_node,
	named_sibling_node,
	named_generic_sibling_node,
	parent_node,
	sibling_node,
	node_has_name,
	node_has_class,
	node_has_id,
	node_has_attribute,
	node_has_attribute_equal,
	node_has_attribute_dashmatch,
	node_has_attribute_includes,
	node_has_attribute_prefix,
	node_has_attribute_suffix,
	node_has_attribute_substring,
	node_is_root,
	node_count_siblings,
	node_is_empty,
	node_is_link,
	node_is_visited,
	node_is_hover,
	node_is_active,
	node_is_focus,
	node_is_enabled,
	node_is_disabled,
	node_is_checked,
	node_is_target,
	node_is_lang,
	node_presentational_hint,
	ua_default_for_property,
	set_libcss_node_data,
	get_libcss_node_data,
	parent_style,
	node_scope,
	node_first_child,
	node_next_sibling,
	node_shadow_host,
	node_has_part,
	node_is_state,
	node_host_scope,
};

/**
 * Create an inline style
 *
 * \param data          Source data
 * \param len           Length of data in bytes
 * \param charset       Charset of data, or NULL if unknown
 * \param url           Base URL of document containing data
 * \param allow_quirks  True to permit CSS parsing quirks
 * \return Pointer to stylesheet, or NULL on failure.
 */
css_stylesheet *nscss_create_inline_style(const uint8_t *data, size_t len,
		const char *charset, const char *url, bool allow_quirks)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_error error;

	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.charset = charset;
	params.charset_is_fallback = false;
	params.url = url;
	params.title = NULL;
	params.allow_quirks = allow_quirks;
	params.inline_style = true;
	params.resolve = nscss_resolve_url;
	params.resolve_pw = NULL;
	params.import = NULL;
	params.import_pw = NULL;
	params.color = ns_system_colour;
	params.color_pw = NULL;
	params.font = NULL;
	params.font_pw = NULL;

	error = css_stylesheet_create(&params, &sheet);
	if (error != CSS_OK) {
		NSLOG(netsurf, INFO, "Failed creating sheet: %d", error);
		return NULL;
	}

	error = css_stylesheet_append_data(sheet, data, len);
	if (error != CSS_OK && error != CSS_NEEDDATA) {
		NSLOG(netsurf, INFO, "failed appending data: %d", error);
		css_stylesheet_destroy(sheet);
		return NULL;
	}

	error = css_stylesheet_data_done(sheet);
	if (error != CSS_OK) {
		NSLOG(netsurf, INFO, "failed completing parse: %d", error);
		css_stylesheet_destroy(sheet);
		return NULL;
	}

	return sheet;
}

/**
 * Get the shared blank stylesheet used to fill the import slot of a child
 * that never arrived (failed fetch, self-import).  Lazily created, lives for
 * the process -- the same pattern as blank_import in css/css.c.
 *
 * \return blank sheet, or NULL on allocation failure
 */
static css_stylesheet *nscss_blank_import_sheet(void)
{
	static css_stylesheet *blank;

	if (blank == NULL) {
		css_stylesheet_params params;
		css_error error;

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

		error = css_stylesheet_create(&params, &blank);
		if (error != CSS_OK) {
			blank = NULL;
			return NULL;
		}

		error = css_stylesheet_data_done(blank);
		if (error != CSS_OK) {
			css_stylesheet_destroy(blank);
			blank = NULL;
			return NULL;
		}
	}

	return blank;
}

/* Exported function documented in css/select.h */
/* @import handler for locally-rebuilt sheets (see nscss_create_sheet_from_data).
 * libcss calls this once per @import rule during css_stylesheet_data_done; we
 * just acknowledge it (returning CSS_OK creates the import slot). The actual
 * child sheets are registered AFTER data_done, in document order, matching the
 * normal (async) flow -- registering mid-parse mis-positions nested imports in
 * the cascade. */
static css_error nscss_rebuild_import(void *pw, css_stylesheet *parent,
		lwc_string *url)
{
	(void) pw;
	(void) parent;
	(void) url;
	return CSS_OK;
}

css_stylesheet *nscss_create_sheet_from_data(const uint8_t *data, size_t len,
		const char *charset, const char *url, bool allow_quirks,
		struct hlcache_handle *import_source,
		nscss_import_rebuild_fn rebuild, void *rebuild_pw)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_error error;

	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.charset = charset;
	params.charset_is_fallback = false;
	params.url = url;
	params.title = NULL;
	params.allow_quirks = allow_quirks;
	params.inline_style = false;
	params.resolve = nscss_resolve_url;
	params.resolve_pw = NULL;
	/* Accept @import rules (so data_done doesn't fail and drop the whole
	 * rebuilt sheet). Children are re-registered from the original sheet
	 * after data_done, below. NULL source == no imports expected. */
	if (import_source != NULL) {
		params.import = nscss_rebuild_import;
		params.import_pw = NULL;
	} else {
		params.import = NULL;
		params.import_pw = NULL;
	}
	params.color = ns_system_colour;
	params.color_pw = NULL;
	params.font = NULL;
	params.font_pw = NULL;

	error = css_stylesheet_create(&params, &sheet);
	if (error != CSS_OK)
		return NULL;

	/*
	 * A slice at a time, not in one call: libparserutils rebases its raw
	 * input buffer with a memcpy of the remainder once the consumed head
	 * outgrows what is left, so a single append of a multi-megabyte sheet
	 * is quadratic. See nscss_append_chunked() in css.c.
	 */
	{
		uint64_t nsk_t0 = nsk_prof_begin();
		size_t off;

		for (off = 0; off < len; off += (16 * 1024)) {
			size_t n = len - off;

			if (n > (16 * 1024))
				n = 16 * 1024;

			error = css_stylesheet_append_data(sheet,
					data + off, n);
			if (error != CSS_OK && error != CSS_NEEDDATA)
				break;
		}
		nsk_prof_end(NSK_PROF_CSS_REBUILD, nsk_t0);
	}
	if (error != CSS_OK && error != CSS_NEEDDATA) {
		css_stylesheet_destroy(sheet);
		return NULL;
	}

	{
		uint64_t nsk_t0 = nsk_prof_begin();

		error = css_stylesheet_data_done(sheet);
		nsk_prof_end(NSK_PROF_CSS_REBUILD, nsk_t0);
	}
	/* CSS_IMPORTS_PENDING just means the sheet has @import rules awaiting
	 * registration (done below); it is not a failure. */
	if (error != CSS_OK && error != CSS_IMPORTS_PENDING) {
		css_stylesheet_destroy(sheet);
		return NULL;
	}

	/* Register the imported children now, in document order, reusing the
	 * sheets already fetched+parsed for the original sheet. This mirrors
	 * the normal post-data_done registration order so nested @import
	 * cascades stay correct. */
	if (import_source != NULL) {
		uint32_t n = 0, k;
		struct nscss_import *imps = nscss_get_imports(import_source, &n);
		for (k = 0; k < n; k++) {
			css_stylesheet *child = NULL;

			/* An imported sheet needs the same rewrites as the
			 * one that imported it -- gap, var(), grid, logical
			 * properties and the rest. Without this a site that
			 * keeps its rules behind @import (phpBB themes layer
			 * three sheets deep) got none of them: on
			 * board.kolibrios.org the subforum badges lost the
			 * `gap` their flex row is spaced with. */
			/* `pending` is an import whose own fetch has not
			 * finished: the original sheet is standing a blank in
			 * for it, and so must this rebuild. Reaching into the
			 * content instead would rebuild from a half-fetched
			 * source and freeze that. It is swapped in for real
			 * when it lands -- CONTENT_MSG_CSSIMPORT, which drops
			 * this rebuild and asks for another. */
			if (imps != NULL && imps[k].c != NULL &&
					imps[k].pending == false) {
				if (rebuild != NULL) {
					child = rebuild(imps[k].c, rebuild_pw);
				}
				if (child == NULL) {
					child = nscss_get_stylesheet(
							imps[k].c);
				}
			}

			/* Registration is positional: each call fills the
			 * FIRST import rule without a sheet. A failed,
			 * unfinished or self-referential import must
			 * therefore claim its slot with a blank sheet --
			 * skipping it would shift every later child into the
			 * wrong rule, taking on that rule's media list. The
			 * normal (async) flow does the same via blank_import
			 * in css/css.c. */
			if (child == NULL) {
				child = nscss_blank_import_sheet();
			}
			if (child != NULL)
				css_stylesheet_register_import(sheet, child);
		}
	}

	return sheet;
}

/* Handler for libcss_node_data, stored as libdom node user data */
static void nscss_dom_user_data_handler(dom_node_operation operation,
		dom_string *key, void *data, struct dom_node *src,
		struct dom_node *dst)
{
	css_error error;

	if (dom_string_isequal(corestring_dom___ns_key_libcss_node_data,
			key) == false || data == NULL) {
		return;
	}

	switch (operation) {
	case DOM_NODE_CLONED:
		error = css_libcss_node_data_handler(&selection_handler,
				CSS_NODE_CLONED,
				NULL, src, dst, data);
		if (error != CSS_OK)
			NSLOG(netsurf, INFO,
			      "Failed to clone libcss_node_data.");
		break;

	case DOM_NODE_RENAMED:
		error = css_libcss_node_data_handler(&selection_handler,
				CSS_NODE_MODIFIED,
				NULL, src, NULL, data);
		if (error != CSS_OK)
			NSLOG(netsurf, INFO,
			      "Failed to update libcss_node_data.");
		break;

	case DOM_NODE_IMPORTED:
	case DOM_NODE_ADOPTED:
	case DOM_NODE_DELETED:
		error = css_libcss_node_data_handler(&selection_handler,
				CSS_NODE_DELETED,
				NULL, src, NULL, data);
		if (error != CSS_OK)
			NSLOG(netsurf, INFO,
			      "Failed to delete libcss_node_data.");
		break;

	default:
		NSLOG(netsurf, INFO, "User data operation not handled.");
		assert(0);
	}
}

/**
 * Get style selection results for an element
 *
 * \param ctx             CSS selection context
 * \param n               Element to select for
 * \param media           Permitted media types
 * \param unit_unit_len_ctx    Unit length conversion context
 * \param inline_style    Inline style associated with element, or NULL
 * \return Pointer to selection results (containing computed styles),
 *         or NULL on failure
 */
static css_select_results *nscss_get_style_inner(nscss_select_ctx *ctx,
		dom_node *n,
		const css_media *media,
		const css_unit_ctx *unit_len_ctx,
		const css_stylesheet *inline_style);

/* exported interface documented in css/select.h */
/* exported interface documented in css/select.h */
void nscss_node_taints(dom_node *n, uint32_t *structure, bool *pseudo)
{
	void *data = NULL;

	/* No data means no selection was ever cached off this node, so
	 * nothing an invalidation could spare depends on it -- but a caller
	 * deciding whether to KEEP an entry must treat the unknown as
	 * tainted, so the answer errs that way. */
	*structure = 0xffffffffu;
	*pseudo = true;

	if (dom_node_get_user_data(n,
			corestring_dom___ns_key_libcss_node_data,
			&data) != DOM_NO_ERR || data == NULL)
		return;

	if (css_libcss_node_data_get_taints(data, structure,
			pseudo) != CSS_OK) {
		*structure = 0xffffffffu;
		*pseudo = true;
	}
}

void nscss_node_data_drop(dom_node *n)
{
	void *old = NULL;

	/* Clear the mapping first and destroy what it held. Not through
	 * CSS_NODE_MODIFIED: that destroys the data and THEN asks the setter
	 * to store NULL, and set_libcss_node_data() releases whatever it
	 * displaces -- the freed block. */
	if (dom_node_set_user_data(n, corestring_dom___ns_key_libcss_node_data,
			NULL, NULL, &old) != DOM_NO_ERR || old == NULL)
		return;

	css_libcss_node_data_handler(&selection_handler, CSS_NODE_DELETED,
			NULL, n, NULL, old);
}

/* --- cqw font-size: container width per element (see select.h) --------- */

unsigned int nscss_cq_records;
static dom_string *nscss_cq_key;

static void nscss_cq_user_data_handler(dom_node_operation operation,
		dom_string *key, void *data, struct dom_node *src,
		struct dom_node *dst)
{
	(void) key;
	(void) src;
	(void) dst;

	/* A clone measures its own container. */
	if (operation == DOM_NODE_DELETED && data != NULL) {
		free(data);
		nscss_cq_records--;
	}
}

static bool nscss_cq_key_ready(void)
{
	static const char name[] = "__ns_key_cq_basis_node_data";

	if (nscss_cq_key == NULL &&
			dom_string_create_interned((const uint8_t *) name,
				sizeof(name) - 1, &nscss_cq_key) != DOM_NO_ERR)
		nscss_cq_key = NULL;

	return nscss_cq_key != NULL;
}

/* exported interface documented in css/select.h */
struct nscss_cq_basis *nscss_cq_basis_get(dom_node *n)
{
	struct nscss_cq_basis *rec = NULL;

	if (nscss_cq_records == 0 || !nscss_cq_key_ready())
		return NULL;

	if (dom_node_get_user_data(n, nscss_cq_key, (void *) &rec) !=
			DOM_NO_ERR)
		return NULL;

	return rec;
}

static struct nscss_cq_basis *nscss_cq_basis_create(dom_node *n)
{
	struct nscss_cq_basis *rec;
	void *old = NULL;

	if (!nscss_cq_key_ready())
		return NULL;

	rec = calloc(1, sizeof(*rec));
	if (rec == NULL)
		return NULL;

	if (dom_node_set_user_data(n, nscss_cq_key, rec,
			nscss_cq_user_data_handler, &old) != DOM_NO_ERR) {
		free(rec);
		return NULL;
	}
	nscss_cq_records++;

	return rec;
}

/* Selection runs from box construction, i.e. from inside the layout phase, so
 * the status bar's CSS figure only comes out right if the time is taken off
 * whatever phase is current -- which is what nsk_load_enter() does. The four
 * exits below are why this is a wrapper rather than a pair of calls. */
/* TEMPORARY (reddit 11.09): the <div slot=content> inside an undefined
 * <faceplate-hovercard> keeps display:block although
 * `faceplate-hovercard:not(:defined)>[slot=content]{display:none}` matches it
 * on the host, full sheet and rewrite pipeline included. While one such div
 * is being selected, HCTRACE names every callback libcss makes for it; none
 * at all means the rule was refused before matching (hash or bloom). */
static int nsk_hctrace;

static bool nsk_hctrace_target(dom_node *n)
{
	dom_string *nm = NULL, *slot = NULL;
	dom_node *p = NULL;
	bool hit = false;

	if (dom_node_get_node_name(n, &nm) != DOM_NO_ERR || nm == NULL)
		return false;
	if (dom_string_byte_length(nm) == 3 &&
	    strncasecmp(dom_string_data(nm), "div", 3) == 0 &&
	    dom_element_get_attribute((dom_element *) n, corestring_dom_slot,
			&slot) == DOM_NO_ERR && slot != NULL &&
	    dom_string_byte_length(slot) == 7 &&
	    memcmp(dom_string_data(slot), "content", 7) == 0 &&
	    dom_node_get_parent_node(n, &p) == DOM_NO_ERR && p != NULL) {
		dom_string *pn = NULL;

		if (dom_node_get_node_name(p, &pn) == DOM_NO_ERR &&
		    pn != NULL) {
			hit = dom_string_byte_length(pn) == 19 &&
				strncasecmp(dom_string_data(pn),
					"faceplate-hovercard", 19) == 0;
			dom_string_unref(pn);
		}
		dom_node_unref(p);
	}
	if (slot != NULL)
		dom_string_unref(slot);
	dom_string_unref(nm);
	return hit;
}

/* Append " NAME" for each child of \a parent to \a b; a shadow-root template
 * shows as TEMPLATE+ and lists its content's children in (). */
static void nsk_hctrace_children(dom_node *parent, char *b, size_t sz,
		int depth)
{
	dom_node *c = NULL;
	int count = 0;

	if (dom_node_get_first_child(parent, &c) != DOM_NO_ERR)
		c = NULL;
	while (c != NULL && count < 12) {
		dom_node *next = NULL;
		dom_string *nm = NULL;
		dom_node_type t;
		size_t at = strlen(b);

		if (dom_node_get_node_type(c, &t) == DOM_NO_ERR &&
		    t == DOM_ELEMENT_NODE &&
		    dom_node_get_node_name(c, &nm) == DOM_NO_ERR && nm != NULL) {
			bool root = html_shadow_is_root_template(c);

			snprintf(b + at, sz - at, " %.24s%s", dom_string_data(nm),
				 root ? "+" : "");
			if (root && depth == 0) {
				dom_node *frag = html_shadow_template_content(c);

				at = strlen(b);
				snprintf(b + at, sz - at, "(");
				if (frag != NULL) {
					nsk_hctrace_children(frag, b, sz, 1);
					dom_node_unref(frag);
				}
				at = strlen(b);
				snprintf(b + at, sz - at, " )");
			}
			dom_string_unref(nm);
			count++;
		}
		if (dom_node_get_next_sibling(c, &next) != DOM_NO_ERR)
			next = NULL;
		dom_node_unref(c);
		c = next;
	}
	if (c != NULL)
		dom_node_unref(c);
}

/* HCTRACE host: the hovercard's DOM children, and the first child the box
 * walk will take for it (a shadow child if a root was attached). */
static void nsk_hctrace_host(dom_node *n)
{
	dom_node *p = NULL, *fc;
	dom_string *nm = NULL;
	char b[480];

	if (dom_node_get_parent_node(n, &p) != DOM_NO_ERR || p == NULL)
		return;
	snprintf(b, sizeof(b), "HCTRACE host=%p kids:", (void *) p);
	nsk_hctrace_children(p, b, sizeof(b) - 2, 0);
	fc = html_shadow_first_child(p);
	if (fc != NULL) {
		(void) dom_node_get_node_name(fc, &nm);
		dom_node_unref(fc);
	}
	{
		size_t at = strlen(b);

		snprintf(b + at, sizeof(b) - at, " | boxwalk-first=%.24s\n",
			 nm != NULL ? dom_string_data(nm) : "(null/text)");
	}
	if (nm != NULL)
		dom_string_unref(nm);
	dom_node_unref(p);
	nsk_log(b);
}

css_select_results *nscss_get_style(nscss_select_ctx *ctx, dom_node *n,
		const css_media *media,
		const css_unit_ctx *unit_len_ctx,
		const css_stylesheet *inline_style)
{
	int nsk_ph = nsk_load_enter(NSK_LOAD_CSS);

	/* Keep the sockets moving through a long select. The byte-only
	 * drain (nsk_net_drain_maybe: reads into the fetch buffers, never
	 * delivers into the core) hangs off the QuickJS interpreter tick,
	 * and a script's DOM/geometry calls leave the interpreter for
	 * seconds at a time -- forbes.com's React commit ran 23.7 s with
	 * 2.2 s of bytecode; the rest was this select (5.5 s), re-box and
	 * layout. No tick, no drain: the kernel buffers fill, the TCP
	 * windows close, and every server restarts from slow-start when
	 * the bytecode comes back. Image throughput on the same pooled
	 * connections went from 390 KB/s before the script to 24 KB/s
	 * inside it (NETFETCH, 2026-09-15). Selection sits inside re-box
	 * and layout too, so this one site covers most of the native time.
	 * Every 64th element: the drain's own 30 ms limit does the rest,
	 * and its clock is a syscall. */
	{
		static unsigned int nsk_sel_drain_n;

		if ((++nsk_sel_drain_n & 63u) == 0)
			nsk_net_drain_maybe();
	}

	/* Hand libcss the phase-attribution hooks (sel: * zones). Assigned
	 * lazily so the pointers exist before the first select whatever the
	 * startup order. */
	if (css_prof_now == NULL) {
		css_prof_now = nsk_css_prof_now;
		css_prof_note = nsk_css_prof_note;
	}
	/* Allocations are charged here rather than in the inner function so
	 * the count covers exactly what the SELECT zone times. */
	struct nsk_alloc_counters nsk_am = nsk_alloc_mark();
	unsigned long nsk_cb0 = 0;
	{
		int i;

		for (i = 0; i < NSK_SELCB_MAX; i++)
			nsk_cb0 += nsk_selcb[i];
	}
	/* A cqw font-size resolves against the container width measured on
	 * the last layout, if there was one (see select.h). Every selection
	 * comes through here -- box construction, in-place restyle,
	 * getComputedStyle -- so all of them agree on it. */
	struct nscss_cq_basis *cq = nscss_cq_basis_get(n);
	css_fixed cq_saved = css_unit_cq_basis;
	uint32_t cq_hits = css_unit_cq_font_hits;

	css_unit_cq_basis = (cq != NULL) ? cq->basis : 0;
	css_select_results *r = nscss_get_style_inner(ctx, n, media,
						      unit_len_ctx,
						      inline_style);
	css_unit_cq_basis = cq_saved;

	if (r != NULL && css_unit_cq_font_hits != cq_hits) {
		if (cq == NULL)
			cq = nscss_cq_basis_create(n);
		if (cq != NULL)
			cq->depends = true;
	} else if (r != NULL && cq != NULL) {
		cq->depends = false;
	}
	nsk_alloc_since(NSK_PROF_SELECT, nsk_am);

	/* TEMPORARY (airbnb re-select cost): the census says a hydration
	 * re-box select costs 559 has_class where the initial pass costs 48
	 * and the host replay of the same final tree costs 120. Name the
	 * outliers: which elements, how many classes, how deep. */
	{
		static int budget = 60;
		unsigned long cb1 = 0;
		int i;

		for (i = 0; i < NSK_SELCB_MAX; i++)
			cb1 += nsk_selcb[i];

		if (cb1 - nsk_cb0 >= 2000 && budget > 0) {
			dom_string *nm = NULL;
			dom_string *cls = NULL;
			int depth = 0;
			dom_node *cur = dom_node_ref(n);
			char b[192];

			budget--;
			while (cur != NULL) {
				dom_node *p = NULL;

				if (dom_node_get_parent_node(cur, &p) !=
						DOM_NO_ERR)
					p = NULL;
				dom_node_unref(cur);
				cur = p;
				depth++;
			}
			(void) dom_node_get_node_name(n, &nm);
			(void) dom_element_get_attribute((dom_element *) n,
					corestring_dom_class, &cls);
			snprintf(b, sizeof(b),
				 "SELHOT cb=%lu depth=%d <%.12s.%.60s>\n",
				 cb1 - nsk_cb0, depth,
				 nm != NULL ? dom_string_data(nm) : "?",
				 cls != NULL ? dom_string_data(cls) : "-");
			nsk_log(b);
			if (nm != NULL)
				dom_string_unref(nm);
			if (cls != NULL)
				dom_string_unref(cls);
		}
	}
	nsk_load_leave(nsk_ph);
	return r;
}

static css_select_results *nscss_get_style_inner(nscss_select_ctx *ctx,
		dom_node *n,
		const css_media *media,
		const css_unit_ctx *unit_len_ctx,
		const css_stylesheet *inline_style)
{
	css_computed_style *composed;
	css_select_results *styles;
	int pseudo_element;
	css_error error;
	uint64_t prof_t0 = nsk_prof_begin();

	nsk_selcb_selects++;
	nsk_select_calls++;

	/* TEMPORARY: see nsk_hctrace */
	{
		static int budget = 40;

		if (budget > 0 && nsk_hctrace_target(n)) {
			nsk_hctrace_host(n);
			uint32_t nsheets = 0;
			char b[160];

			budget--;
			nsk_hctrace = 1;
			(void) css_select_ctx_count_sheets(ctx->ctx, &nsheets);
			snprintf(b, sizeof(b), "HCTRACE begin node=%p sheets=%u "
				 "scope=%d parent_style=%p\n", (void *) n,
				 (unsigned) nsheets,
				 (int) css_select_active_scope,
				 (void *) ctx->parent_style);
			nsk_log(b);
		}
	}

	/* Select style for node */
	error = css_select_style(ctx->ctx, n, unit_len_ctx, media, inline_style,
			&selection_handler, ctx, &styles);

	if (nsk_hctrace) {
		char b[120];

		nsk_hctrace = 0;
		snprintf(b, sizeof(b), "HCTRACE end err=%d display=%d (none=%d)\n",
			 (int) error,
			 (error == CSS_OK && styles != NULL) ?
			 (int) css_computed_display(
				 styles->styles[CSS_PSEUDO_ELEMENT_NONE], false) :
			 -1, (int) CSS_DISPLAY_NONE);
		nsk_log(b);
	}

	if (error != CSS_OK || styles == NULL) {
		/* Failed selecting partial style -- bail out */
		nsk_prof_end(NSK_PROF_SELECT, prof_t0);
		return NULL;
	}

	/* If there's a parent style, compose with partial to obtain
	 * complete computed style for element */
	if (ctx->parent_style != NULL) {
		/* Complete the computed style, by composing with the parent
		 * element's style. Measured on seznam.cz: 7.8% of this
		 * function, 2% of the browser's cycles -- selection's cost is
		 * in matching and the cascade, not here. */
		uint64_t nsk_c0 = nsk_prof_begin();
		error = css_computed_style_compose(ctx->parent_style,
				styles->styles[CSS_PSEUDO_ELEMENT_NONE],
				unit_len_ctx, &composed);
		nsk_prof_end(NSK_PROF_SEL_COMPOSE, nsk_c0);
		if (error != CSS_OK) {
			css_select_results_destroy(styles);
			nsk_prof_end(NSK_PROF_SELECT, prof_t0);
			return NULL;
		}

		/* Replace select_results style with composed style */
		css_computed_style_destroy(
				styles->styles[CSS_PSEUDO_ELEMENT_NONE]);
		styles->styles[CSS_PSEUDO_ELEMENT_NONE] = composed;
	}

	for (pseudo_element = CSS_PSEUDO_ELEMENT_NONE + 1;
			pseudo_element < CSS_PSEUDO_ELEMENT_COUNT;
			pseudo_element++) {

		if (pseudo_element == CSS_PSEUDO_ELEMENT_FIRST_LINE)
			/* TODO: Handle first-line pseudo element computed
			 *       style completion. ::first-letter is composed
			 *       like ::before -- box_construct_text() draws
			 *       the letter with it. */
			continue;

		if (styles->styles[pseudo_element] == NULL)
			/* There were no rules concerning this pseudo element */
			continue;

		/* Complete the pseudo element's computed style, by composing
		 * with the base element's style */
		uint64_t nsk_c0 = nsk_prof_begin();
		error = css_computed_style_compose(
				styles->styles[CSS_PSEUDO_ELEMENT_NONE],
				styles->styles[pseudo_element],
				unit_len_ctx, &composed);
		nsk_prof_end(NSK_PROF_SEL_COMPOSE, nsk_c0);
		if (error != CSS_OK) {
			/* TODO: perhaps this shouldn't be quite so
			 * catastrophic? */
			css_select_results_destroy(styles);
			nsk_prof_end(NSK_PROF_SELECT, prof_t0);
			return NULL;
		}

		/* Replace select_results style with composed style */
		css_computed_style_destroy(styles->styles[pseudo_element]);
		styles->styles[pseudo_element] = composed;
	}

	nsk_prof_end(NSK_PROF_SELECT, prof_t0);

	return styles;
}

/**
 * Get a blank style
 *
 * \param ctx           CSS selection context
 * \param unit_unit_len_ctx  Unit length conversion context
 * \param parent        Parent style to cascade inherited properties from
 * \return Pointer to blank style, or NULL on failure
 */
css_computed_style *nscss_get_blank_style(nscss_select_ctx *ctx,
		const css_unit_ctx *unit_len_ctx,
		const css_computed_style *parent)
{
	/* composed stays NULL unless libcss writes it: both of
	 * css_computed_style_compose()'s error returns leave the out
	 * parameter untouched, and destroying an uninitialised stack word
	 * turned an out-of-memory into heap corruption. */
	css_computed_style *partial, *composed = NULL;
	css_error error;

	error = css_select_default_style(ctx->ctx,
			&selection_handler, ctx, &partial);
	if (error != CSS_OK) {
		return NULL;
	}

	/* TODO: Do we really need to compose?  Initial style shouldn't
	 * have any inherited properties. */
	error = css_computed_style_compose(parent, partial,
			unit_len_ctx, &composed);
	css_computed_style_destroy(partial);
	if (error != CSS_OK) {
		css_computed_style_destroy(composed);
		return NULL;
	}

	return composed;
}

/******************************************************************************
 * Style selection callbacks                                                  *
 ******************************************************************************/

/**
 * Callback to retrieve a node's name.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param qname  Pointer to location to receive node name
 * \return CSS_OK on success,
 *         CSS_NOMEM on memory exhaustion.
 */
css_error node_name(void *pw, void *node, css_qname *qname)
{
	NSK_SELCB(NSK_SELCB_NAME);
	dom_node *n = node;
	dom_string *name;
	dom_exception err;

	err = dom_node_get_node_name(n, &name);
	if (err != DOM_NO_ERR)
		return CSS_NOMEM;

	qname->ns = NULL;

	err = dom_string_intern(name, &qname->name);
	/* dom_node_get_node_name() hands out a NEW reference and the intern
	 * takes its own: without this the element's name string is pinned
	 * once per selection, for every element, for the life of the
	 * process. */
	dom_string_unref(name);
	if (err != DOM_NO_ERR) {
		return CSS_NOMEM;
	}


	return CSS_OK;
}

/**
 * Callback to retrieve a node's classes.
 *
 * \param pw         HTML document
 * \param node       DOM node
 * \param classes    Pointer to location to receive class name array
 * \param n_classes  Pointer to location to receive length of class name array
 * \return CSS_OK on success,
 *         CSS_NOMEM on memory exhaustion.
 *
 * \note The returned array will be destroyed by libcss. Therefore, it must
 *       be allocated using the same allocator as used by libcss during style
 *       selection.
 */
css_error node_classes(void *pw, void *node,
		lwc_string ***classes, uint32_t *n_classes)
{
	NSK_SELCB(NSK_SELCB_CLASSES);
	dom_node *n = node;
	dom_exception err;

	*classes = NULL;
	*n_classes = 0;

	err = dom_element_get_classes(n, classes, n_classes);
	if (err != DOM_NO_ERR)
		return CSS_NOMEM;

	return CSS_OK;
}

/**
 * Callback to retrieve a node's ID.
 *
 * \param pw    HTML document
 * \param node  DOM node
 * \param id    Pointer to location to receive id value
 * \return CSS_OK on success,
 *         CSS_NOMEM on memory exhaustion.
 */
css_error node_id(void *pw, void *node, lwc_string **id)
{
	NSK_SELCB(NSK_SELCB_ID);
	dom_node *n = node;
	dom_string *attr;
	dom_exception err;

	*id = NULL;

	/** \todo Assumes an HTML DOM */
	err = dom_html_element_get_id(n, &attr);
	if (err != DOM_NO_ERR)
		return CSS_NOMEM;

	if (attr != NULL) {
		err = dom_string_intern(attr, id);
		if (err != DOM_NO_ERR) {
			dom_string_unref(attr);
			return CSS_NOMEM;
		}
		dom_string_unref(attr);
	}

	return CSS_OK;
}

/**
 * Callback to find a named ancestor node.
 *
 * \param pw        HTML document
 * \param node      DOM node
 * \param qname     Node name to search for
 * \param ancestor  Pointer to location to receive ancestor
 * \return CSS_OK.
 *
 * \post \a ancestor will contain the result, or NULL if there is no match
 */
/**
 * Parent of a node in the flat tree, as an element.
 *
 * Ancestor combinators have to follow the tree that is rendered, not the tree
 * the parser built. They differ wherever a shadow host is involved: the shadow
 * content's DOM parent is the template that declared the shadow root, and a
 * slotted light child's DOM parent is the host, not the slot it was rendered
 * in. Selection over the DOM parent chain therefore cannot see across a slot,
 * which is precisely what a component's own rules do -- on www.redhat.com,
 * `#container details:not([open]) #details-content{visibility:hidden}` failed
 * to match because `#details-content` is light DOM sitting beside the
 * template, and the whole mega-menu stayed on screen.
 *
 * \param n  Node to walk up from
 * \return Borrowed parent element, or NULL (matching the other callbacks in
 *         this file, which hand libcss a pointer they do not own)
 */
static dom_node *flat_parent_element(dom_node *n)
{
	dom_node *parent;
	dom_node_type type;

	/* ...with ONE exception: a slotted light child being matched by a
	 * DOCUMENT sheet. Selector matching happens in a node's own tree,
	 * and a slotted node is written under the host -- so for the page's
	 * rules its ancestors are its light ones, and the shadow internals
	 * between it and the host must not be visible. ibm.com's idl.css
	 * carries `.cds--link [class^=ibm_icon_]{align-self:center}`, and
	 * `.cds--link` is the news component's own shadow <a>: walking
	 * through the slot found it, and every headline's slotted arrow
	 * icon was centred in the row where Chrome keeps it at flex-start.
	 *
	 * Only for document sheets. The component's own sheet legitimately
	 * matches through the flat chain (`::slotted(x)` is rewritten to
	 * `slot > x:-ns-slotted`, and a shadow compound before it names
	 * shadow ancestors), so the walk depends on which sheet is asking
	 * -- which is exactly what css_select_active_scope carries. Outside
	 * matching (inheritance, style sharing, the bloom filter) it holds
	 * the NONE sentinel and the walk stays flat: the flat chain is a
	 * superset of the light one, so the bloom stays sound for both. */
	if (css_select_active_scope == 0) {
		dom_node *slot = html_shadow_assigned_slot(n);

		if (slot != NULL) {
			dom_node_unref(slot);
			if (dom_node_get_parent_node(n, &parent) !=
					DOM_NO_ERR) {
				return NULL;
			}
			goto have_parent;
		}
	} else {
		/* A `<slot>` is itself slottable, so a light child can be
		 * rendered through a CHAIN of them -- `<store-carousel>` on
		 * microsoft.com renders
		 * `<store-layout><slot></slot></store-layout>`, and its
		 * columns pass through the carousel's slot and then through
		 * store-layout's. Each tree in that chain styles the node with
		 * its own `::slotted()` rules, so the rewritten `slot > x`
		 * must find the slot belonging to the tree whose sheet is
		 * asking. Taking the first one always left the carousel
		 * columns unmatched by `.layout__base ::slotted(...)`: that
		 * slot's parent is `<store-layout>`, not `.layout__base`. */
		dom_node *cur = n;
		dom_node *slot;
		bool found = false;

		dom_node_ref(cur);
		while ((slot = html_shadow_assigned_slot(cur)) != NULL) {
			dom_node_unref(cur);
			cur = slot;

			if (html_css_tree_scope(cur) ==
					css_select_active_scope) {
				found = true;
				break;
			}
		}

		if (found) {
			parent = cur;
			goto have_parent;
		}
		dom_node_unref(cur);
	}

	parent = html_shadow_parent(n);

have_parent:
	if (parent == NULL) {
		return NULL;
	}

	if (dom_node_get_node_type(parent, &type) != DOM_NO_ERR ||
			type != DOM_ELEMENT_NODE) {
		dom_node_unref(parent);
		return NULL;
	}

	dom_node_unref(parent);

	return parent;
}


/**
 * Does an element's name match \a qname?
 */
static bool flat_name_matches(dom_node *n, const css_qname *qname)
{
	dom_string *name = NULL;
	bool match;

	if (dom_node_get_node_name(n, &name) != DOM_NO_ERR || name == NULL) {
		return false;
	}

	/* Element names are case insensitive in HTML */
	match = dom_string_caseless_lwc_isequal(name, qname->name);

	dom_string_unref(name);

	return match;
}


css_error named_ancestor_node(void *pw, void *node,
		const css_qname *qname, void **ancestor)
{
	NSK_SELCB(NSK_SELCB_ANCESTOR);
	dom_node *n = node;

	*ancestor = NULL;

	while ((n = flat_parent_element(n)) != NULL) {
		if (flat_name_matches(n, qname)) {
			*ancestor = n;
			break;
		}
	}

	return CSS_OK;
}

/**
 * Callback to find a named parent node
 *
 * \param pw      HTML document
 * \param node    DOM node
 * \param qname   Node name to search for
 * \param parent  Pointer to location to receive parent
 * \return CSS_OK.
 *
 * \post \a parent will contain the result, or NULL if there is no match
 */
css_error named_parent_node(void *pw, void *node,
		const css_qname *qname, void **parent)
{
	NSK_SELCB(NSK_SELCB_PARENT);
	dom_node *n;

	*parent = NULL;

	n = flat_parent_element(node);
	if (n != NULL && flat_name_matches(n, qname)) {
		*parent = n;
	}

	if (nsk_hctrace) {
		char b[160];

		snprintf(b, sizeof(b), "HCTRACE parent? of=%p want=%.40s "
			 "flat=%p found=%p scope=%d\n", node,
			 lwc_string_data(qname->name), (void *) n, *parent,
			 (int) css_select_active_scope);
		nsk_log(b);
	}

	return CSS_OK;
}

/**
 * Callback to find a named sibling node.
 *
 * \param pw       HTML document
 * \param node     DOM node
 * \param qname    Node name to search for
 * \param sibling  Pointer to location to receive sibling
 * \return CSS_OK.
 *
 * \post \a sibling will contain the result, or NULL if there is no match
 */
css_error named_sibling_node(void *pw, void *node,
		const css_qname *qname, void **sibling)
{
	dom_node *n = node;
	dom_node *prev;
	dom_exception err;

	*sibling = NULL;

	/* Find sibling element */
	err = dom_node_get_previous_sibling(n, &n);
	if (err != DOM_NO_ERR)
		return CSS_OK;

	while (n != NULL) {
		dom_node_type type;

		err = dom_node_get_node_type(n, &type);
		if (err != DOM_NO_ERR) {
			dom_node_unref(n);
			return CSS_OK;
		}

		if (type == DOM_ELEMENT_NODE)
			break;

		err = dom_node_get_previous_sibling(n, &prev);
		if (err != DOM_NO_ERR) {
			dom_node_unref(n);
			return CSS_OK;
		}

		dom_node_unref(n);
		n = prev;
	}

	if (n != NULL) {
		dom_string *name;

		err = dom_node_get_node_name(n, &name);
		if (err != DOM_NO_ERR) {
			dom_node_unref(n);
			return CSS_OK;
		}

		dom_node_unref(n);

		if (dom_string_caseless_lwc_isequal(name, qname->name)) {
			*sibling = n;
		}
		dom_string_unref(name);	/* a new ref per call; see node_name */
	}

	return CSS_OK;
}

/**
 * Callback to find a named generic sibling node.
 *
 * \param pw       HTML document
 * \param node     DOM node
 * \param qname    Node name to search for
 * \param sibling  Pointer to location to receive ancestor
 * \return CSS_OK.
 *
 * \post \a sibling will contain the result, or NULL if there is no match
 */
css_error named_generic_sibling_node(void *pw, void *node,
		const css_qname *qname, void **sibling)
{
	dom_node *n = node;
	dom_node *prev;
	dom_exception err;

	*sibling = NULL;

	err = dom_node_get_previous_sibling(n, &n);
	if (err != DOM_NO_ERR)
		return CSS_OK;

	while (n != NULL) {
		dom_node_type type;
		dom_string *name;

		err = dom_node_get_node_type(n, &type);
		if (err != DOM_NO_ERR) {
			dom_node_unref(n);
			return CSS_OK;
		}

		if (type == DOM_ELEMENT_NODE) {
			err = dom_node_get_node_name(n, &name);
			if (err != DOM_NO_ERR) {
				dom_node_unref(n);
				return CSS_OK;
			}

			/* The name is a new reference per sibling SCANNED,
			 * so an unmatched `E ~ F` used to leak one string
			 * for every sibling it walked past. */
			if (dom_string_caseless_lwc_isequal(name,
					qname->name)) {
				dom_string_unref(name);
				dom_node_unref(n);
				*sibling = n;
				break;
			}
			dom_string_unref(name);
		}

		err = dom_node_get_previous_sibling(n, &prev);
		if (err != DOM_NO_ERR) {
			dom_node_unref(n);
			return CSS_OK;
		}

		dom_node_unref(n);
		n = prev;
	}

	return CSS_OK;
}

/**
 * Callback to retrieve the parent of a node.
 *
 * \param pw      HTML document
 * \param node    DOM node
 * \param parent  Pointer to location to receive parent
 * \return CSS_OK.
 *
 * \post \a parent will contain the result, or NULL if there is no match
 */
css_error parent_node(void *pw, void *node, void **parent)
{
	*parent = flat_parent_element(node);

	return CSS_OK;
}

/**
 * Callback to retrieve the preceding sibling of a node.
 *
 * \param pw       HTML document
 * \param node     DOM node
 * \param sibling  Pointer to location to receive sibling
 * \return CSS_OK.
 *
 * \post \a sibling will contain the result, or NULL if there is no match
 */
css_error sibling_node(void *pw, void *node, void **sibling)
{
	NSK_SELCB(NSK_SELCB_SIBLING);
	dom_node *n = node;
	dom_node *prev;
	dom_exception err;

	*sibling = NULL;

	/* Find sibling element */
	err = dom_node_get_previous_sibling(n, &n);
	if (err != DOM_NO_ERR)
		return CSS_OK;

	while (n != NULL) {
		dom_node_type type;

		err = dom_node_get_node_type(n, &type);
		if (err != DOM_NO_ERR) {
			dom_node_unref(n);
			return CSS_OK;
		}

		if (type == DOM_ELEMENT_NODE)
			break;

		err = dom_node_get_previous_sibling(n, &prev);
		if (err != DOM_NO_ERR) {
			dom_node_unref(n);
			return CSS_OK;
		}

		dom_node_unref(n);
		n = prev;
	}

	if (n != NULL) {
		/** \todo Sort out reference counting */
		dom_node_unref(n);

		*sibling = n;
	}

	return CSS_OK;
}

/**
 * Callback to determine if a node has the given name.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param qname  Name to match
 * \param match  Pointer to location to receive result
 * \return CSS_OK.
 *
 * \post \a match will contain true if the node matches and false otherwise.
 */
css_error node_has_name(void *pw, void *node,
		const css_qname *qname, bool *match)
{
	NSK_SELCB(NSK_SELCB_HAS_NAME);
	nscss_select_ctx *ctx = pw;
	dom_node *n = node;

	if (lwc_string_isequal(qname->name, ctx->universal, match) ==
			lwc_error_ok && *match == false) {
		dom_string *name;
		dom_exception err;

		err = dom_node_get_node_name(n, &name);
		if (err != DOM_NO_ERR)
			return CSS_OK;

		/* Element names are case insensitive in HTML */
		*match = dom_string_caseless_lwc_isequal(name, qname->name);
		dom_string_unref(name);	/* a new ref per call; see node_name */
	}

	return CSS_OK;
}

/**
 * Callback to determine if a node has the given class.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param name   Name to match
 * \param match  Pointer to location to receive result
 * \return CSS_OK.
 *
 * \post \a match will contain true if the node matches and false otherwise.
 */
css_error node_has_class(void *pw, void *node,
		lwc_string *name, bool *match)
{
	NSK_SELCB(NSK_SELCB_HAS_CLASS);
	dom_node *n = node;
	dom_exception err;

	/** \todo: Ensure that libdom performs case-insensitive
	 * matching in quirks mode */
	err = dom_element_has_class(n, name, match);

	assert(err == DOM_NO_ERR);

	return CSS_OK;
}

/**
 * Callback to determine if a node has the given id.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param name   Name to match
 * \param match  Pointer to location to receive result
 * \return CSS_OK.
 *
 * \post \a match will contain true if the node matches and false otherwise.
 */
css_error node_has_id(void *pw, void *node,
		lwc_string *name, bool *match)
{
	NSK_SELCB(NSK_SELCB_HAS_ID);
	dom_node *n = node;
	dom_string *attr;
	dom_exception err;

	*match = false;

	/** \todo Assumes an HTML DOM */
	err = dom_html_element_get_id(n, &attr);
	if (err != DOM_NO_ERR)
		return CSS_OK;

	if (attr != NULL) {
		*match = dom_string_lwc_isequal(attr, name);

		dom_string_unref(attr);
	}

	return CSS_OK;
}

/**
 * Interned attribute names, keyed by the selector's lwc_string.
 *
 * Every attribute test below needs the selector's attribute name as a
 * dom_string, and the naive spelling creates one per test: an allocation for
 * each `[attr]` condition, on each element, on every selection pass. A page
 * whose stylesheets lean on attribute selectors does that hundreds of times
 * per element -- which on ColibriOS costs a 4 KiB page each, since the kernel
 * has no smaller unit (see frontends/kolibrios/kolibri_alloc.c).
 *
 * libcss hands the same interned lwc_string back every time, so the mapping is
 * cacheable by POINTER, no string comparison needed. The cache holds a
 * reference to the key as well as the value: without it a freed lwc_string
 * could be reallocated at the same address and silently alias a stale name.
 *
 * Entries live for the process. The key set is the distinct attribute names
 * appearing in loaded stylesheets -- tens, not thousands -- and a table this
 * small is cheaper to keep than to invalidate when a sheet goes away.
 */
#define NSCSS_ATTR_CACHE_SIZE 64	/* power of two */
#define NSCSS_ATTR_CACHE_PROBE 4

static struct {
	lwc_string *key;
	dom_string *name;
} nscss_attr_cache[NSCSS_ATTR_CACHE_SIZE];

/**
 * Get the dom_string for a selector's attribute name.
 *
 * \param qname  Name from the selector
 * \param name   Updated to a BORROWED reference, owned by the cache: the
 *               caller must not unref it
 * \return CSS_OK on success, CSS_NOMEM on memory exhaustion.
 */
static css_error nscss_attr_name(const css_qname *qname, dom_string **name)
{
	lwc_string *key = qname->name;
	/* Pointers are allocator-aligned, so the low bits carry nothing; the
	 * shift is what makes consecutive interned strings land in different
	 * slots. */
	uint32_t h = (uint32_t) (((uintptr_t) key) >> 4);
	uint32_t slot = h & (NSCSS_ATTR_CACHE_SIZE - 1);
	uint32_t i;
	dom_exception err;

	for (i = 0; i < NSCSS_ATTR_CACHE_PROBE; i++) {
		uint32_t s = (slot + i) & (NSCSS_ATTR_CACHE_SIZE - 1);

		if (nscss_attr_cache[s].key == key) {
			*name = nscss_attr_cache[s].name;
			return CSS_OK;
		}
		if (nscss_attr_cache[s].key == NULL) {
			slot = s;
			break;
		}
	}

	err = dom_string_create_interned(
			(const uint8_t *) lwc_string_data(key),
			lwc_string_length(key), name);
	if (err != DOM_NO_ERR)
		return CSS_NOMEM;

	/* The probe run found no free slot, so this displaces whatever sits at
	 * the home slot. Attribute names are few enough that this is rare, and
	 * a miss costs only what the uncached code cost anyway. */
	if (nscss_attr_cache[slot].key != NULL) {
		lwc_string_unref(nscss_attr_cache[slot].key);
		dom_string_unref(nscss_attr_cache[slot].name);
	}

	nscss_attr_cache[slot].key = lwc_string_ref(key);
	nscss_attr_cache[slot].name = *name;

	return CSS_OK;
}

/**
 * Callback to determine if a node has an attribute with the given name.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param qname  Name to match
 * \param match  Pointer to location to receive result
 * \return CSS_OK on success,
 *         CSS_NOMEM on memory exhaustion.
 *
 * \post \a match will contain true if the node matches and false otherwise.
 */
css_error node_has_attribute(void *pw, void *node,
		const css_qname *qname, bool *match)
{
	NSK_SELCB(NSK_SELCB_HAS_ATTR);
	dom_node *n = node;
	dom_string *name;
	dom_exception err;
	css_error error;

	/* libcss hands us an uninitialised bool, so every path out of here
	 * must write one. The DOM-error path below used to leave it: the
	 * caller then read a stale stack byte, and a garbage `true` applies
	 * an attribute rule to an element that has no such attribute.
	 * discord.com carries `html[data-w-dynpage] [data-w-cloak]
	 * {color:#0000!important}` -- a Webflow pre-hydration cloak -- so one
	 * false positive paints a whole subtree, or the root, transparent.
	 * The valued variants (_equal, _prefix, ...) all default to false
	 * already; only the presence test did not. */
	*match = false;

	error = nscss_attr_name(qname, &name);
	if (error != CSS_OK)
		return error;

	err = dom_element_has_attribute(n, name, match);
	if (err != DOM_NO_ERR) {
		*match = false;
		return CSS_OK;
	}

	return CSS_OK;
}

/**
 * Callback to determine if a node has an attribute with given name and value.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param qname  Name to match
 * \param value  Value to match
 * \param match  Pointer to location to receive result
 * \return CSS_OK on success,
 *         CSS_NOMEM on memory exhaustion.
 *
 * \post \a match will contain true if the node matches and false otherwise.
 */
/* Whether [attr=value] matching for this attribute is ASCII
 * case-insensitive: HTML documents give a fixed legacy list of attributes
 * insensitive matching, and everything else -- class, id, title, data-* --
 * matches case-sensitively (Acid3 test 33 checks class and title). */
static bool nscss_attr_value_insensitive(const css_qname *qname)
{
	static const char *insensitive[] = {
		"accept", "accept-charset", "align", "alink", "axis",
		"bgcolor", "charset", "checked", "clear", "codetype",
		"color", "compact", "declare", "defer", "dir", "direction",
		"disabled", "enctype", "face", "frame", "hreflang",
		"http-equiv", "lang", "language", "link", "media",
		"method", "multiple", "nohref", "noresize", "noshade",
		"nowrap", "readonly", "rel", "rev", "rules", "scope",
		"scrolling", "selected", "shape", "target", "text",
		"type", "valign", "valuetype", "vlink", NULL
	};
	const char *data = lwc_string_data(qname->name);
	size_t len = lwc_string_length(qname->name);
	size_t i;

	for (i = 0; insensitive[i] != NULL; i++) {
		if (strlen(insensitive[i]) == len &&
		    strncasecmp(data, insensitive[i], len) == 0)
			return true;
	}
	return false;
}

/* Compare an attribute value with selector-appropriate case rules. */
static bool nscss_attr_value_isequal(const css_qname *qname,
		dom_string *atr_val, lwc_string *value)
{
	if (nscss_attr_value_insensitive(qname))
		return dom_string_caseless_lwc_isequal(atr_val, value);
	return dom_string_lwc_isequal(atr_val, value);
}

css_error node_has_attribute_equal(void *pw, void *node,
		const css_qname *qname, lwc_string *value,
		bool *match)
{
	NSK_SELCB(NSK_SELCB_HAS_ATTR_VAL);
	dom_node *n = node;
	dom_string *name;
	dom_string *atr_val;
	dom_exception err;
	css_error error;

	size_t vlen = lwc_string_length(value);

	if (vlen == 0) {
		*match = false;
		return CSS_OK;
	}

	error = nscss_attr_name(qname, &name);
	if (error != CSS_OK)
		return error;

	err = dom_element_get_attribute(n, name, &atr_val);
	if ((err != DOM_NO_ERR) || (atr_val == NULL)) {
		*match = false;
		return CSS_OK;
	}

	*match = nscss_attr_value_isequal(qname, atr_val, value);

	if (nsk_hctrace) {
		char b[160];

		snprintf(b, sizeof(b), "HCTRACE attr= of=%p [%.20s=%.30s] "
			 "has=%.30s match=%d\n", node,
			 lwc_string_data(qname->name), lwc_string_data(value),
			 dom_string_data(atr_val), (int) *match);
		nsk_log(b);
	}

	dom_string_unref(atr_val);

	return CSS_OK;
}

/**
 * Callback to determine if a node has an attribute with the given name whose
 * value dashmatches that given.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param qname  Name to match
 * \param value  Value to match
 * \param match  Pointer to location to receive result
 * \return CSS_OK on success,
 *         CSS_NOMEM on memory exhaustion.
 *
 * \post \a match will contain true if the node matches and false otherwise.
 */
css_error node_has_attribute_dashmatch(void *pw, void *node,
		const css_qname *qname, lwc_string *value,
		bool *match)
{
	dom_node *n = node;
	dom_string *name;
	dom_string *atr_val;
	dom_exception err;
	css_error error;

	size_t vlen = lwc_string_length(value);

	if (vlen == 0) {
		*match = false;
		return CSS_OK;
	}

	error = nscss_attr_name(qname, &name);
	if (error != CSS_OK)
		return error;

	err = dom_element_get_attribute(n, name, &atr_val);
	if ((err != DOM_NO_ERR) || (atr_val == NULL)) {
		*match = false;
		return CSS_OK;
	}

	/* check for exact match */
	*match = nscss_attr_value_isequal(qname, atr_val, value);

	/* check for dashmatch */
	if (*match == false) {
		const char *vdata = lwc_string_data(value);
		const char *data = (const char *) dom_string_data(atr_val);
		size_t len = dom_string_byte_length(atr_val);

		if (len > vlen && data[vlen] == '-' &&
		    strncasecmp(data, vdata, vlen) == 0) {
				*match = true;
		}
	}

	dom_string_unref(atr_val);

	return CSS_OK;
}

/**
 * Callback to determine if a node has an attribute with the given name whose
 * value includes that given.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param qname  Name to match
 * \param value  Value to match
 * \param match  Pointer to location to receive result
 * \return CSS_OK on success,
 *         CSS_NOMEM on memory exhaustion.
 *
 * \post \a match will contain true if the node matches and false otherwise.
 */
css_error node_has_attribute_includes(void *pw, void *node,
		const css_qname *qname, lwc_string *value,
		bool *match)
{
	dom_node *n = node;
	dom_string *name;
	dom_string *atr_val;
	dom_exception err;
	css_error error;
	size_t vlen = lwc_string_length(value);
	const char *p;
	const char *start;
	const char *end;

	*match = false;

	if (vlen == 0) {
		return CSS_OK;
	}

	error = nscss_attr_name(qname, &name);
	if (error != CSS_OK)
		return error;

	err = dom_element_get_attribute(n, name, &atr_val);
	if ((err != DOM_NO_ERR) || (atr_val == NULL)) {
		*match = false;
		return CSS_OK;
	}

	/* check for match */
	start = (const char *) dom_string_data(atr_val);
	end = start + dom_string_byte_length(atr_val);

	/* Once, not per token: the answer depends only on the attribute
	 * NAME, and the helper linear-scans a 46-entry table of legacy
	 * names. A `[rel~=noopener]` test against a ten-token rel used to
	 * run that scan ten times. */
	{
		bool ci = nscss_attr_value_insensitive(qname);

		for (p = start; p <= end; p++) {
			/* HTML splits an unordered set of tokens on ASCII
			 * whitespace, not on the space alone: a value broken
			 * across lines used to match nothing. */
			if (*p == ' ' || *p == '\t' || *p == '\n' ||
			    *p == '\f' || *p == '\r' || *p == '\0') {
				if ((size_t) (p - start) == vlen &&
				    (ci ? strncasecmp(start,
						lwc_string_data(value), vlen)
				        : strncmp(start,
						lwc_string_data(value),
						vlen)) == 0) {
					*match = true;
					break;
				}

				start = p + 1;
			}
		}
	}

	dom_string_unref(atr_val);

	return CSS_OK;
}

/**
 * Callback to determine if a node has an attribute with the given name whose
 * value has the prefix given.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param qname  Name to match
 * \param value  Value to match
 * \param match  Pointer to location to receive result
 * \return CSS_OK on success,
 *         CSS_NOMEM on memory exhaustion.
 *
 * \post \a match will contain true if the node matches and false otherwise.
 */
css_error node_has_attribute_prefix(void *pw, void *node,
		const css_qname *qname, lwc_string *value,
		bool *match)
{
	dom_node *n = node;
	dom_string *name;
	dom_string *atr_val;
	dom_exception err;
	css_error error;

	size_t vlen = lwc_string_length(value);

	if (vlen == 0) {
		*match = false;
		return CSS_OK;
	}

	error = nscss_attr_name(qname, &name);
	if (error != CSS_OK)
		return error;

	err = dom_element_get_attribute(n, name, &atr_val);
	if ((err != DOM_NO_ERR) || (atr_val == NULL)) {
		*match = false;
		return CSS_OK;
	}

	/* check for exact match */
	*match = nscss_attr_value_isequal(qname, atr_val, value);

	/* check for prefix match */
	if (*match == false) {
		const char *data = (const char *) dom_string_data(atr_val);
		size_t len = dom_string_byte_length(atr_val);
		/* Case-folded only for the legacy attributes; class, id,
		 * title and data-* are case SENSITIVE, which is what the
		 * exact-match path above already honours. `[id^=Nav]` was
		 * matching id="navbar". */
		bool ci = nscss_attr_value_insensitive(qname);

		if ((len >= vlen) &&
		    ((ci ? strncasecmp(data, lwc_string_data(value), vlen)
			 : strncmp(data, lwc_string_data(value), vlen)) == 0)) {
			*match = true;
		}
	}

	dom_string_unref(atr_val);

	return CSS_OK;
}

/**
 * Callback to determine if a node has an attribute with the given name whose
 * value has the suffix given.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param qname  Name to match
 * \param value  Value to match
 * \param match  Pointer to location to receive result
 * \return CSS_OK on success,
 *         CSS_NOMEM on memory exhaustion.
 *
 * \post \a match will contain true if the node matches and false otherwise.
 */
css_error node_has_attribute_suffix(void *pw, void *node,
		const css_qname *qname, lwc_string *value,
		bool *match)
{
	dom_node *n = node;
	dom_string *name;
	dom_string *atr_val;
	dom_exception err;
	css_error error;

	size_t vlen = lwc_string_length(value);

	if (vlen == 0) {
		*match = false;
		return CSS_OK;
	}

	error = nscss_attr_name(qname, &name);
	if (error != CSS_OK)
		return error;

	err = dom_element_get_attribute(n, name, &atr_val);
	if ((err != DOM_NO_ERR) || (atr_val == NULL)) {
		*match = false;
		return CSS_OK;
	}

	/* check for exact match */
	*match = nscss_attr_value_isequal(qname, atr_val, value);

	/* check for prefix match */
	if (*match == false) {
		const char *data = (const char *) dom_string_data(atr_val);
		size_t len = dom_string_byte_length(atr_val);

		const char *start = (char *) data + len - vlen;
		/* Case SENSITIVE outside the legacy attributes; see the
		 * prefix matcher. */
		bool ci = nscss_attr_value_insensitive(qname);

		if ((len >= vlen) &&
		    ((ci ? strncasecmp(start, lwc_string_data(value), vlen)
			 : strncmp(start, lwc_string_data(value), vlen))
				== 0)) {
			*match = true;
		}


	}

	dom_string_unref(atr_val);

	return CSS_OK;
}

/**
 * Callback to determine if a node has an attribute with the given name whose
 * value contains the substring given.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param qname  Name to match
 * \param value  Value to match
 * \param match  Pointer to location to receive result
 * \return CSS_OK on success,
 *         CSS_NOMEM on memory exhaustion.
 *
 * \post \a match will contain true if the node matches and false otherwise.
 */
css_error node_has_attribute_substring(void *pw, void *node,
		const css_qname *qname, lwc_string *value,
		bool *match)
{
	dom_node *n = node;
	dom_string *name;
	dom_string *atr_val;
	dom_exception err;
	css_error error;

	size_t vlen = lwc_string_length(value);

	if (vlen == 0) {
		*match = false;
		return CSS_OK;
	}

	error = nscss_attr_name(qname, &name);
	if (error != CSS_OK)
		return error;

	err = dom_element_get_attribute(n, name, &atr_val);
	if ((err != DOM_NO_ERR) || (atr_val == NULL)) {
		*match = false;
		return CSS_OK;
	}

	{
		const char *vdata = lwc_string_data(value);
		const char *start = (const char *) dom_string_data(atr_val);
		size_t len = dom_string_byte_length(atr_val);

		*match = false;

		/* An exact match needs equal lengths, so only pay for the
		 * dom_string compare when they are equal. */
		if (len == vlen)
			*match = nscss_attr_value_isequal(qname, atr_val,
					value);

		if (*match == false && len >= vlen) {
			const char *last_start = start + len - vlen;
			/* First/last byte of the needle, case folded. This is
			 * what keeps the scan off the profile: the loop used
			 * to CALL strncasecmp at every offset, so a 12-byte
			 * needle against a 120-byte URL cost 120 calls, and
			 * `[class*="ad-slot"]` against airbnb's 300-character
			 * atm_* class soup cost 300. Now a position that
			 * cannot match is rejected by two byte compares.
			 *
			 * Folding with |0x20 is sound as a filter: strncasecmp
			 * calls two bytes equal only if they are identical or
			 * an ASCII case pair (which differ in exactly that
			 * bit), and both cases survive the fold. It maps a few
			 * non-letters together ('@'/'`', '['/'{'), which can
			 * only cost a strncasecmp that then fails -- never a
			 * missed match. */
			const unsigned char c0 =
					(unsigned char) vdata[0] | 0x20;
			const unsigned char cn =
					(unsigned char) vdata[vlen - 1] | 0x20;
			/* Case SENSITIVE outside the legacy attributes: the
			 * fold above stays as a FILTER either way (it can
			 * only admit a candidate the compare then rejects),
			 * but the compare itself must be exact for class,
			 * id, title and data-*. `[class*=AD]` was matching
			 * class="ad-free". */
			const bool ci = nscss_attr_value_insensitive(qname);

			while (start <= last_start) {
				if ((((unsigned char) start[0] | 0x20) == c0) &&
				    (((unsigned char) start[vlen - 1] | 0x20)
						== cn) &&
				    (ci ? strncasecmp(start, vdata, vlen)
					: strncmp(start, vdata, vlen)) == 0) {
					*match = true;
					break;
				}

				start++;
			}
		}
	}

	dom_string_unref(atr_val);

	return CSS_OK;
}

/**
 * Callback to determine if a node is the root node of the document.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param match  Pointer to location to receive result
 * \return CSS_OK.
 *
 * \post \a match will contain true if the node matches and false otherwise.
 */
css_error node_is_root(void *pw, void *node, bool *match)
{
	NSK_SELCB(NSK_SELCB_IS_ROOT);
	dom_node *n = node;
	dom_node *parent;
	dom_node_type type;
	dom_exception err;

	err = dom_node_get_parent_node(n, &parent);
	if (err != DOM_NO_ERR) {
		return CSS_NOMEM;
	}

	if (parent != NULL) {
		err = dom_node_get_node_type(parent, &type);

		dom_node_unref(parent);

		if (err != DOM_NO_ERR)
			return CSS_NOMEM;

		if (type != DOM_DOCUMENT_NODE) {
			*match = false;
			return CSS_OK;
		}
	}

	*match = true;

	return CSS_OK;
}

static int
node_count_siblings_check(dom_node *node,
			  bool check_name,
			  dom_string *name)
{
	dom_node_type type;
	int ret = 0;
	dom_exception exc;

	if (node == NULL)
		return 0;

	exc = dom_node_get_node_type(node, &type);
	if ((exc != DOM_NO_ERR) || (type != DOM_ELEMENT_NODE)) {
		return 0;
	}

	if (check_name) {
		dom_string *node_name = NULL;
		exc = dom_node_get_node_name(node, &node_name);

		if ((exc == DOM_NO_ERR) && (node_name != NULL)) {

			if (dom_string_caseless_isequal(name,
							node_name)) {
				ret = 1;
			}
			dom_string_unref(node_name);
		}
	} else {
		ret = 1;
	}

	return ret;
}

/**
 * Callback to count a node's siblings.
 *
 * \param pw         HTML document
 * \param n          DOM node
 * \param same_name  Only count siblings with the same name, or all
 * \param after      Count anteceding instead of preceding siblings
 * \param count      Pointer to location to receive result
 * \return CSS_OK.
 *
 * \post \a count will contain the number of siblings
 */
css_error node_count_siblings(void *pw, void *n, bool same_name,
		bool after, int32_t *count)
{
	NSK_SELCB(NSK_SELCB_COUNT_SIB);
	int32_t cnt = 0;
	dom_exception exc;
	dom_string *node_name = NULL;

	if (same_name) {
		dom_node *node = n;
		exc = dom_node_get_node_name(node, &node_name);
		if ((exc != DOM_NO_ERR) || (node_name == NULL)) {
			return CSS_NOMEM;
		}
	}

	if (after) {
		dom_node *node = dom_node_ref(n);
		dom_node *next;

		do {
			exc = dom_node_get_next_sibling(node, &next);
			if ((exc != DOM_NO_ERR))
				break;

			dom_node_unref(node);
			node = next;

			cnt += node_count_siblings_check(node, same_name, node_name);
		} while (node != NULL);
	} else {
		dom_node *node = dom_node_ref(n);
		dom_node *next;

		do {
			exc = dom_node_get_previous_sibling(node, &next);
			if ((exc != DOM_NO_ERR))
				break;

			dom_node_unref(node);
			node = next;

			cnt += node_count_siblings_check(node, same_name, node_name);

		} while (node != NULL);
	}

	if (node_name != NULL) {
		dom_string_unref(node_name);
	}

	*count = cnt;
	return CSS_OK;
}

/**
 * Callback to determine if a node is empty.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param match  Pointer to location to receive result
 * \return CSS_OK.
 *
 * \post \a match will contain true if the node is empty and false otherwise.
 */
css_error node_is_empty(void *pw, void *node, bool *match)
{
	NSK_SELCB(NSK_SELCB_IS_EMPTY);
	dom_node *n = node, *next;
	dom_exception err;

	*match = true;

	err = dom_node_get_first_child(n, &n);
	if (err != DOM_NO_ERR) {
		return CSS_BADPARM;
	}

	while (n != NULL) {
		if (nscss_node_counts_for_empty(n)) {
			*match = false;
			dom_node_unref(n);
			break;
		}

		err = dom_node_get_next_sibling(n, &next);
		if (err != DOM_NO_ERR) {
			dom_node_unref(n);
			return CSS_BADPARM;
		}
		dom_node_unref(n);
		n = next;
	}

	return CSS_OK;
}

/* exported interface documented in css/select.h */
bool nscss_node_counts_for_empty(struct dom_node *node)
{
	dom_node_type type;
	dom_string *data = NULL;
	bool nonempty = false;

	if (node == NULL ||
	    dom_node_get_node_type(node, &type) != DOM_NO_ERR)
		return false;

	if (type == DOM_ELEMENT_NODE)
		return true;

	/* An EMPTY text node does not stop :empty matching (Acid3 test 38);
	 * comments and processing instructions never do. */
	if (type != DOM_TEXT_NODE && type != DOM_CDATA_SECTION_NODE)
		return false;

	if (dom_node_get_text_content(node, &data) == DOM_NO_ERR &&
	    data != NULL) {
		nonempty = dom_string_byte_length(data) > 0;
		dom_string_unref(data);
	}

	return nonempty;
}

/**
 * Callback to determine if a node is a linking element.
 *
 * \param pw     HTML document
 * \param n      DOM node
 * \param match  Pointer to location to receive result
 * \return CSS_OK.
 *
 * \post \a match will contain true if the node matches and false otherwise.
 */
css_error node_is_link(void *pw, void *n, bool *match)
{
	NSK_SELCB(NSK_SELCB_IS_LINK);
	dom_node *node = n;
	dom_exception exc;
	dom_string *node_name = NULL;

	exc = dom_node_get_node_name(node, &node_name);
	if ((exc != DOM_NO_ERR) || (node_name == NULL)) {
		return CSS_NOMEM;
	}

	if (dom_string_caseless_lwc_isequal(node_name, corestring_lwc_a)) {
		bool has_href;
		exc = dom_element_has_attribute(node, corestring_dom_href,
				&has_href);
		if ((exc == DOM_NO_ERR) && (has_href)) {
			*match = true;
		} else {
			*match = false;
		}
	} else {
		*match = false;
	}
	dom_string_unref(node_name);

	return CSS_OK;
}

/**
 * Callback to determine if a node is a linking element whose target has been
 * visited.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param match  Pointer to location to receive result
 * \return CSS_OK.
 *
 * \post \a match will contain true if the node matches and false otherwise.
 */
css_error node_is_visited(void *pw, void *node, bool *match)
{
	nscss_select_ctx *ctx = pw;
	nsurl *url;
	nserror error;
	const struct url_data *data;

	dom_exception exc;
	dom_node *n = node;
	dom_string *s = NULL;

	*match = false;

	exc = dom_node_get_node_name(n, &s);
	if ((exc != DOM_NO_ERR) || (s == NULL)) {
		return CSS_NOMEM;
	}

	if (!dom_string_caseless_lwc_isequal(s, corestring_lwc_a)) {
		/* Can't be visited; not ancher element */
		dom_string_unref(s);
		return CSS_OK;
	}

	/* Finished with node name string */
	dom_string_unref(s);
	s = NULL;

	exc = dom_element_get_attribute(n, corestring_dom_href, &s);
	if ((exc != DOM_NO_ERR) || (s == NULL)) {
		/* Can't be visited; not got a URL */
		return CSS_OK;
	}

	/* Make href absolute */
	/* TODO: this duplicates what we do for box->href
	 *       should we put the absolute URL on the dom node? */
	error = nsurl_join(ctx->base_url, dom_string_data(s), &url);

	/* Finished with href string */
	dom_string_unref(s);

	if (error != NSERROR_OK) {
		/* Couldn't make nsurl object */
		return CSS_NOMEM;
	}

	data = urldb_get_url_data(url);

	/* Visited if in the db and has
	 * non-zero visit count */
	if (data != NULL && data->visits > 0)
		*match = true;

	nsurl_unref(url);

	return CSS_OK;
}

/**
 * Callback to determine if a node is currently being hovered over.
 *
 * CSS 2.1 5.11.3: the state applies to the element under the pointer *and*
 * to its ancestors, which is what makes `nav:hover` work while the pointer
 * is really over a link three levels in. So the question is containment, not
 * identity.
 *
 * libcss asks this once per element per selection and caches the answer in
 * the node flags, so the ancestor walk is paid once and not per `:hover`
 * rule.
 *
 * \param pw     Selection context
 * \param node   DOM node
 * \param match  Pointer to location to receive result
 * \return CSS_OK.
 *
 * \post \a match will contain true if the node matches and false otherwise.
 */
css_error node_is_hover(void *pw, void *node, bool *match)
{
	nscss_select_ctx *ctx = pw;

	*match = false;

	/* node first: the blank-style path builds a context with only the
	 * fields it uses set, and passes no node. */
	if (node == NULL || ctx->hover_node == NULL) {
		return CSS_OK;
	}

	if (dom_node_contains(node, ctx->hover_node, match) != DOM_NO_ERR) {
		*match = false;
	}

	return CSS_OK;
}

/**
 * Callback to determine if a node is currently activated.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param match  Pointer to location to receive result
 * \return CSS_OK.
 *
 * \post \a match will contain true if the node matches and false otherwise.
 */
css_error node_is_active(void *pw, void *node, bool *match)
{
	/** \todo Support active nodes */

	*match = false;

	return CSS_OK;
}

/**
 * Callback to determine if a node has the input focus.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param match  Pointer to location to receive result
 * \return CSS_OK.
 *
 * \post \a match will contain true if the node matches and false otherwise.
 */
css_error node_is_focus(void *pw, void *node, bool *match)
{
	nscss_select_ctx *ctx = pw;

	*match = false;

	/* node first: the blank-style path builds a context with only the
	 * fields it uses set, and passes no node. */
	if (node == NULL || ctx->focus_node == NULL)
		return CSS_OK;

	*match = (node == ctx->focus_node);

	return CSS_OK;
}

/**
 * Callback to determine if a node is enabled.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param match  Pointer to location to receive result
 * \return CSS_OK.
 *
 * \post \a match with contain true if the node is enabled and false otherwise.
 */
/* :enabled/:disabled apply to form controls only; everything else
 * matches neither. The disabled test is the spec's "actually disabled"
 * state -- form_node_is_disabled() also walks out to an enclosing
 * `<fieldset disabled>` -- so the same answer drives selection, painting
 * and hit testing. */
static css_error node_form_control_disabled(void *node, bool *is_control,
		bool *is_disabled)
{
	dom_node *n = node;
	dom_string *node_name = NULL;
	dom_exception exc;

	*is_control = false;
	*is_disabled = false;

	exc = dom_node_get_node_name(n, &node_name);
	if ((exc != DOM_NO_ERR) || (node_name == NULL))
		return CSS_NOMEM;

	if (dom_string_caseless_lwc_isequal(node_name, corestring_lwc_button) ||
	    dom_string_caseless_lwc_isequal(node_name, corestring_lwc_input) ||
	    dom_string_caseless_lwc_isequal(node_name, corestring_lwc_select) ||
	    dom_string_caseless_lwc_isequal(node_name, corestring_lwc_textarea) ||
	    dom_string_caseless_lwc_isequal(node_name, corestring_lwc_option) ||
	    dom_string_caseless_lwc_isequal(node_name, corestring_lwc_optgroup)) {
		*is_control = true;
		*is_disabled = form_node_is_disabled(n);
	}
	dom_string_unref(node_name);

	return CSS_OK;
}

css_error node_is_enabled(void *pw, void *node, bool *match)
{
	bool is_control, is_disabled;
	css_error error;

	error = node_form_control_disabled(node, &is_control, &is_disabled);
	if (error != CSS_OK)
		return error;

	*match = is_control && !is_disabled;

	return CSS_OK;
}

/**
 * Callback to determine if a node is disabled.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param match  Pointer to location to receive result
 * \return CSS_OK.
 *
 * \post \a match with contain true if the node is disabled and false otherwise.
 */
css_error node_is_disabled(void *pw, void *node, bool *match)
{
	bool is_control, is_disabled;
	css_error error;

	error = node_form_control_disabled(node, &is_control, &is_disabled);
	if (error != CSS_OK)
		return error;

	*match = is_disabled;

	return CSS_OK;
}

/**
 * Callback to determine if a node is checked.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param match  Pointer to location to receive result
 * \return CSS_OK.
 *
 * \post \a match with contain true if the node is checked and false otherwise.
 */
css_error node_is_checked(void *pw, void *node, bool *match)
{
	dom_node *n = node;
	dom_string *node_name = NULL;
	dom_exception exc;

	*match = false;

	exc = dom_node_get_node_name(n, &node_name);
	if ((exc != DOM_NO_ERR) || (node_name == NULL))
		return CSS_NOMEM;

	if (dom_string_caseless_lwc_isequal(node_name, corestring_lwc_input)) {
		/* Live checkedness, and only for the checkable types:
		 * a text input never matches :checked even with a stray
		 * checked attribute (Acid3 test 43 flips type= at will). */
		dom_string *ts = NULL;
		bool checkable = false;
		bool checked = false;

		exc = dom_element_get_attribute(n, corestring_dom_type, &ts);
		if (exc == DOM_NO_ERR && ts != NULL) {
			checkable = dom_string_caseless_lwc_isequal(ts,
					corestring_lwc_radio) ||
				dom_string_caseless_lwc_isequal(ts,
					corestring_lwc_checkbox);
			dom_string_unref(ts);
		}
		if (checkable &&
		    dom_html_input_element_get_checked(
				(dom_html_input_element *)n,
				&checked) == DOM_NO_ERR && checked)
			*match = true;

	} else if (dom_string_caseless_lwc_isequal(node_name,
			corestring_lwc_option)) {
		/* Live selectedness, same as the input branch above: an
		 * option a script moved away from matches :checked no longer,
		 * even though its markup still carries selected=. */
		bool selected = false;

		if (dom_html_option_element_get_selected(
				(dom_html_option_element *)n,
				&selected) == DOM_NO_ERR && selected)
			*match = true;
	}
	dom_string_unref(node_name);

	return CSS_OK;
}

/**
 * Callback to determine if a node is the target of the document URL.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param match  Pointer to location to receive result
 * \return CSS_OK.
 *
 * \post \a match with contain true if the node matches and false otherwise.
 */
css_error node_is_target(void *pw, void *node, bool *match)
{
	/** \todo Support target */

	*match = false;

	return CSS_OK;
}

/**
 * Callback to determine if a node has the given language
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param lang   Language specifier to match
 * \param match  Pointer to location to receive result
 * \return CSS_OK.
 *
 * \post \a match will contain true if the node matches and false otherwise.
 */
css_error node_is_lang(void *pw, void *node,
		lwc_string *lang, bool *match)
{
	dom_node *n = node;
	const char *want = lwc_string_data(lang);
	size_t want_len = lwc_string_length(lang);

	*match = false;

	if (want_len == 0)
		return CSS_OK;

	/* :lang() matches the element's content language, which for HTML is
	 * the nearest ancestor-or-self `lang` attribute, compared by BCP47
	 * prefix: :lang(en) matches lang="en" and lang="en-GB". */
	n = dom_node_ref(n);
	while (n != NULL) {
		dom_node *up = NULL;
		dom_node_type type;
		dom_string *attr = NULL;

		if (dom_node_get_node_type(n, &type) == DOM_NO_ERR &&
		    type == DOM_ELEMENT_NODE &&
		    dom_element_get_attribute((dom_element *)n,
				corestring_dom_lang, &attr) == DOM_NO_ERR &&
		    attr != NULL) {
			const char *have = dom_string_data(attr);
			size_t have_len = dom_string_byte_length(attr);

			if (have_len >= want_len &&
			    strncasecmp(have, want, want_len) == 0 &&
			    (have_len == want_len || have[want_len] == '-')) {
				*match = true;
			}
			dom_string_unref(attr);
			/* The nearest lang attribute decides either way. */
			dom_node_unref(n);
			return CSS_OK;
		}

		if (dom_node_get_parent_node(n, &up) != DOM_NO_ERR)
			up = NULL;
		dom_node_unref(n);
		n = up;
	}

	return CSS_OK;
}

/**
 * Callback to retrieve the User-Agent defaults for a CSS property.
 *
 * \param pw        HTML document
 * \param property  Property to retrieve defaults for
 * \param hint      Pointer to hint object to populate
 * \return CSS_OK       on success,
 *         CSS_INVALID  if the property should not have a user-agent default.
 */
css_error ua_default_for_property(void *pw, uint32_t property, css_hint *hint)
{
	if (property == CSS_PROP_COLOR) {
		hint->data.color = 0xff000000;
		hint->status = CSS_COLOR_COLOR;
	} else if (property == CSS_PROP_FONT_FAMILY) {
		hint->data.strings = NULL;
		switch (nsoption_int(font_default)) {
		case PLOT_FONT_FAMILY_SANS_SERIF:
			hint->status = CSS_FONT_FAMILY_SANS_SERIF;
			break;
		case PLOT_FONT_FAMILY_SERIF:
			hint->status = CSS_FONT_FAMILY_SERIF;
			break;
		case PLOT_FONT_FAMILY_MONOSPACE:
			hint->status = CSS_FONT_FAMILY_MONOSPACE;
			break;
		case PLOT_FONT_FAMILY_CURSIVE:
			hint->status = CSS_FONT_FAMILY_CURSIVE;
			break;
		case PLOT_FONT_FAMILY_FANTASY:
			hint->status = CSS_FONT_FAMILY_FANTASY;
			break;
		}
	} else if (property == CSS_PROP_QUOTES) {
		/** \todo Not exactly useful :) */
		hint->data.strings = NULL;
		hint->status = CSS_QUOTES_NONE;
	} else if (property == CSS_PROP_VOICE_FAMILY) {
		/** \todo Fix this when we have voice-family done */
		hint->data.strings = NULL;
		hint->status = 0;
	} else {
		return CSS_INVALID;
	}

	return CSS_OK;
}

css_error set_libcss_node_data(void *pw, void *node, void *libcss_node_data)
{
	NSK_SELCB(NSK_SELCB_NODE_DATA_SET);
	dom_node *n = node;
	dom_exception err;
	void *old_node_data;

	/* Set this node's node data */
	err = dom_node_set_user_data(n,
			corestring_dom___ns_key_libcss_node_data,
			libcss_node_data, nscss_dom_user_data_handler,
			(void *) &old_node_data);
	if (err != DOM_NO_ERR) {
		return CSS_NOMEM;
	}

	/* A NULL store is libcss's CSS_NODE_MODIFIED path, which has already
	 * destroyed the block it displaces: releasing it here freed it twice.
	 * Storing the block the node already holds displaces nothing. */
	if (old_node_data != NULL && libcss_node_data != NULL &&
			old_node_data != libcss_node_data) {
		/* ColibriOS dynamic-DOM: on a post-mutation re-box the node
		 * still carries libcss data from the previous conversion.
		 * Release it instead of asserting. */
		css_libcss_node_data_handler(&selection_handler,
				CSS_NODE_DELETED,
				NULL, n, NULL, old_node_data);
	}

	return CSS_OK;
}

css_error get_libcss_node_data(void *pw, void *node, void **libcss_node_data)
{
	NSK_SELCB(NSK_SELCB_NODE_DATA_GET);
	dom_node *n = node;
	dom_exception err;

	/* Get this node's node data */
	err = dom_node_get_user_data(n,
			corestring_dom___ns_key_libcss_node_data,
			libcss_node_data);
	if (err != DOM_NO_ERR) {
		return CSS_NOMEM;
	}

	return CSS_OK;
}

/**
 * Callback to retrieve the computed style of a node's parent element.
 *
 * Selection needs it for the custom properties (var()) the node inherits.
 * Styles are computed top down, so by the time we are asked for a node the
 * parent's style is the one in the selection context.
 *
 * \param pw     Selection context
 * \param node   DOM node (unused: the context knows which parent it holds)
 * \param style  Updated to the parent's computed style, or NULL
 * \return CSS_OK on success
 */
css_error parent_style(void *pw, void *node, const css_computed_style **style)
{
	NSK_SELCB(NSK_SELCB_PARENT_STYLE);
	nscss_select_ctx *ctx = pw;

	(void) node;

	*style = ctx->parent_style;

	return CSS_OK;
}


/**
 * Callback to get the tree scope a node belongs to.
 *
 * Only ever called when the selection context holds a scoped sheet, i.e. when
 * the document has a declarative shadow root; ordinary pages never pay for
 * the ancestor walk.
 *
 * \param pw          HTML document
 * \param node        DOM node
 * \param scope       Updated to the node's tree scope, 0 for the document
 * \param host_scope  Updated to the scope the node hosts, else 0
 * \param slot_scopes    Array of CSS_MAX_SLOT_SCOPES, the scopes the node is
 *                       slotted into
 * \param n_slot_scopes  Updated to how many were written
 * \return CSS_OK on success
 */
css_error node_scope(void *pw, void *node, uint32_t *scope,
		uint32_t *host_scope, uint32_t *slot_scopes,
		uint32_t *n_slot_scopes)
{
	(void) pw;

	html_css_node_scope(node, scope, host_scope, slot_scopes,
			n_slot_scopes);

	return CSS_OK;
}


/**
 * Callback to get the tree scope a node HOSTS.
 *
 * The host_scope half of node_scope() on its own. libcss asks it of ANCESTORS
 * while matching `:host x` -- the shape most of a component's sheet has -- so
 * it must not pay for html_css_enclosing_scope(), which walks to the root.
 * The id is one attribute on the host, put there by html_css_shadow_scope().
 *
 * \param pw          HTML document
 * \param node        DOM node
 * \param host_scope  Updated to the scope the node hosts, else 0
 * 
eturn CSS_OK on success
 */
css_error node_host_scope(void *pw, void *node, uint32_t *host_scope)
{
	dom_string *val = NULL;

	(void) pw;

	*host_scope = 0;

	if (dom_element_get_attribute((dom_element *) node,
			corestring_dom_data_ns_shadow,
			&val) == DOM_NO_ERR && val != NULL) {
		*host_scope = (uint32_t) strtoul(dom_string_data(val),
				NULL, 10);
		dom_string_unref(val);
	}

	return CSS_OK;
}


/**
 * Callback to retrieve the first child element of a node.
 *
 * Forward traversal exists for `:has()` alone. It walks the real DOM, not the
 * flattened tree: an element's shadow content is not something `:has()` should
 * see, and never descending into a shadow root is what keeps it out.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param child  Pointer to location to receive child
 * \return CSS_OK.
 *
 * \post \a child will contain the result, or NULL if there is no match
 */
css_error node_first_child(void *pw, void *node, void **child)
{
	dom_node *n = node;
	dom_node *next;
	dom_exception err;

	(void) pw;

	*child = NULL;

	err = dom_node_get_first_child(n, &n);
	if (err != DOM_NO_ERR)
		return CSS_OK;

	while (n != NULL) {
		dom_node_type type;

		err = dom_node_get_node_type(n, &type);
		if (err != DOM_NO_ERR) {
			dom_node_unref(n);
			return CSS_OK;
		}

		if (type == DOM_ELEMENT_NODE)
			break;

		err = dom_node_get_next_sibling(n, &next);
		if (err != DOM_NO_ERR) {
			dom_node_unref(n);
			return CSS_OK;
		}

		dom_node_unref(n);
		n = next;
	}

	if (n != NULL) {
		/** \todo Sort out reference counting */
		dom_node_unref(n);

		*child = n;
	}

	return CSS_OK;
}


/**
 * Callback to retrieve the following sibling element of a node.
 *
 * \param pw       HTML document
 * \param node     DOM node
 * \param sibling  Pointer to location to receive sibling
 * \return CSS_OK.
 *
 * \post \a sibling will contain the result, or NULL if there is no match
 */
css_error node_next_sibling(void *pw, void *node, void **sibling)
{
	dom_node *n = node;
	dom_node *next;
	dom_exception err;

	(void) pw;

	*sibling = NULL;

	err = dom_node_get_next_sibling(n, &n);
	if (err != DOM_NO_ERR)
		return CSS_OK;

	while (n != NULL) {
		dom_node_type type;

		err = dom_node_get_node_type(n, &type);
		if (err != DOM_NO_ERR) {
			dom_node_unref(n);
			return CSS_OK;
		}

		if (type == DOM_ELEMENT_NODE)
			break;

		err = dom_node_get_next_sibling(n, &next);
		if (err != DOM_NO_ERR) {
			dom_node_unref(n);
			return CSS_OK;
		}

		dom_node_unref(n);
		n = next;
	}

	if (n != NULL) {
		/** \todo Sort out reference counting */
		dom_node_unref(n);

		*sibling = n;
	}

	return CSS_OK;
}


/**
 * Callback to retrieve the shadow host of the tree a node lives in.
 *
 * This is the step `::part()` takes: the compound to the left of it is
 * matched against the host rather than against anything in the node's own
 * tree.
 *
 * \param pw    HTML document
 * \param node  DOM node
 * \param host  Pointer to location to receive the host element
 * \return CSS_OK.
 *
 * \post \a host will contain the result, or NULL if \a node is not in a
 *       shadow tree
 */
css_error node_shadow_host(void *pw, void *node, void **host)
{
	dom_node *h = NULL;

	(void) pw;

	*host = NULL;

	if (html_css_shadow_host(node, &h) == false || h == NULL)
		return CSS_OK;

	/** \todo Sort out reference counting */
	dom_node_unref(h);

	*host = h;

	return CSS_OK;
}


/**
 * Callback to test whether a node's `part` attribute contains a name.
 *
 * `part` is a space separated token list and its names are case sensitive,
 * so this is an exact match over whitespace-delimited runs rather than the
 * caseless comparison the class list gets.
 *
 * Part forwarding (`exportparts`) is not implemented: a name is visible to
 * the tree immediately above the element that declares it, and no further.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param name   Part name to look for
 * \param match  Pointer to location to receive result
 * \return CSS_OK.
 */
css_error node_has_part(void *pw, void *node, lwc_string *name, bool *match)
{
	dom_string *value = NULL;
	dom_exception err;
	const char *want = lwc_string_data(name);
	size_t want_len = lwc_string_length(name);
	const char *p, *end;

	(void) pw;

	*match = false;

	err = dom_element_get_attribute(node, corestring_dom_part, &value);
	if (err != DOM_NO_ERR || value == NULL)
		return CSS_OK;

	p = dom_string_data(value);
	end = p + dom_string_byte_length(value);

	while (p < end) {
		const char *tok;

		while (p < end && isspace((unsigned char) *p))
			p++;

		tok = p;

		while (p < end && isspace((unsigned char) *p) == false)
			p++;

		if ((size_t) (p - tok) == want_len &&
				memcmp(tok, want, want_len) == 0) {
			*match = true;
			break;
		}
	}

	dom_string_unref(value);

	return CSS_OK;
}


/* ---- Selectors 4 form and UI states ------------------------------------
 *
 * All of these arrive through one callback (node_is_state), because they are
 * the same question asked of the same element and they were added as a group.
 * The helpers below are the individual answers.
 */

/**
 * Does \a n have this tag name?
 */
static bool node_name_is(dom_node *n, lwc_string *want)
{
	dom_string *name = NULL;
	bool eq;

	if (dom_node_get_node_name(n, &name) != DOM_NO_ERR || name == NULL)
		return false;

	eq = dom_string_caseless_lwc_isequal(name, want);
	dom_string_unref(name);

	return eq;
}

/**
 * The `type` of an `<input>`, lowercased into \a buf.
 *
 * Missing or unknown types are "text", which is what the HTML parser's own
 * fallback does and what every state below wants.
 */
static void input_type(dom_node *n, char *buf, size_t len)
{
	dom_string *ts = NULL;
	size_t i, n_bytes;
	const char *p;

	strncpy(buf, "text", len - 1);
	buf[len - 1] = '\0';

	if (dom_element_get_attribute(n, corestring_dom_type, &ts) !=
			DOM_NO_ERR || ts == NULL)
		return;

	p = dom_string_data(ts);
	n_bytes = dom_string_byte_length(ts);
	if (n_bytes > 0 && n_bytes < len) {
		for (i = 0; i < n_bytes; i++)
			buf[i] = (char) tolower((unsigned char) p[i]);
		buf[n_bytes] = '\0';
	}

	dom_string_unref(ts);
}

/**
 * Is this input type one the user types into?
 *
 * Buttons, checkboxes and the hidden type have no text to edit and no value
 * to validate, which is what separates them for `:read-write`, `:required`
 * and constraint validation alike.
 */
static bool input_type_is_text_entry(const char *type)
{
	static const char *types[] = {
		"text", "search", "url", "tel", "email", "password",
		"number", "date", "month", "week", "time",
		"datetime-local"
	};
	size_t i;

	for (i = 0; i < NOF_ELEMENTS(types); i++) {
		if (strcmp(type, types[i]) == 0)
			return true;
	}

	return false;
}

/**
 * Is this input type subject to constraint validation?
 *
 * The barred types (button, reset, hidden and the image/submit pair) have no
 * constraints, so they are neither `:valid` nor `:invalid`.
 */
static bool input_type_is_validated(const char *type)
{
	return strcmp(type, "hidden") != 0 &&
	       strcmp(type, "button") != 0 &&
	       strcmp(type, "reset") != 0 &&
	       strcmp(type, "submit") != 0 &&
	       strcmp(type, "image") != 0;
}

/**
 * A form control's current value, as a referenced dom_string, or NULL.
 *
 * The live value, not the attribute: a field the user has typed into is no
 * longer `:placeholder-shown` however its markup reads.
 */
static dom_string *node_control_value(dom_node *n)
{
	dom_string *val = NULL;

	if (node_name_is(n, corestring_lwc_input)) {
		if (dom_html_input_element_get_value(
				(dom_html_input_element *) n,
				&val) == DOM_NO_ERR)
			return val;
	} else if (node_name_is(n, corestring_lwc_textarea)) {
		if (dom_html_text_area_element_get_value(
				(dom_html_text_area_element *) n,
				&val) == DOM_NO_ERR)
			return val;
	} else if (node_name_is(n, corestring_lwc_select)) {
		if (dom_html_select_element_get_value(
				(dom_html_select_element *) n,
				&val) == DOM_NO_ERR)
			return val;
	}

	return NULL;
}

/**
 * Is \a n a form control that takes user input?
 *
 * \param n     Node to test
 * \param type  Receives the input type, or "" for a non-input control
 * \param len   Size of \a type
 */
static bool node_is_form_control(dom_node *n, char *type, size_t len)
{
	type[0] = '\0';

	if (node_name_is(n, corestring_lwc_input)) {
		input_type(n, type, len);
		return true;
	}

	return node_name_is(n, corestring_lwc_select) ||
	       node_name_is(n, corestring_lwc_textarea);
}

/**
 * Nearest enclosing `<form>`, or NULL. Caller unrefs.
 */
static dom_node *node_enclosing_form(dom_node *n)
{
	dom_node *anc = NULL;

	if (dom_node_get_parent_node(n, &anc) != DOM_NO_ERR)
		return NULL;

	while (anc != NULL) {
		dom_node *next = NULL;

		if (node_name_is(anc, corestring_lwc_form))
			return anc;

		if (dom_node_get_parent_node(anc, &next) != DOM_NO_ERR) {
			dom_node_unref(anc);
			return NULL;
		}
		dom_node_unref(anc);
		anc = next;
	}

	return NULL;
}

/**
 * Walk \a root's element subtree, calling \a fn until it returns true.
 *
 * The states that need this ask about a form's other controls -- which submit
 * button comes first, whether any radio in a group is checked -- and there is
 * no control list to consult, so the form is walked. Only those two states
 * pay for it, and only when the selector asks.
 */
static bool node_walk_elements(dom_node *root,
		bool (*fn)(dom_node *n, void *pw), void *pw)
{
	dom_node *child = NULL;

	if (dom_node_get_first_child(root, &child) != DOM_NO_ERR)
		return false;

	while (child != NULL) {
		dom_node *next = NULL;
		dom_node_type type;
		bool stop = false;

		if (dom_node_get_node_type(child, &type) == DOM_NO_ERR &&
				type == DOM_ELEMENT_NODE) {
			stop = fn(child, pw) ||
			       node_walk_elements(child, fn, pw);
		}

		if (stop) {
			dom_node_unref(child);
			return true;
		}

		if (dom_node_get_next_sibling(child, &next) != DOM_NO_ERR) {
			dom_node_unref(child);
			return false;
		}
		dom_node_unref(child);
		child = next;
	}

	return false;
}

struct default_walk {
	dom_node *first;	/* first submit control seen (borrowed) */
};

static bool default_walk_fn(dom_node *n, void *pw)
{
	struct default_walk *w = pw;
	char type[24];
	bool is_submit = false;

	if (node_name_is(n, corestring_lwc_input)) {
		input_type(n, type, sizeof(type));
		is_submit = strcmp(type, "submit") == 0 ||
			    strcmp(type, "image") == 0;
	} else if (node_name_is(n, corestring_lwc_button)) {
		bool has_type = false;

		/* A <button> submits unless it says otherwise. input_type()
		 * defaults to "text", which for a button means "absent". */
		input_type(n, type, sizeof(type));
		(void) dom_element_has_attribute(n, corestring_dom_type,
				&has_type);
		is_submit = has_type == false ||
			    strcmp(type, "submit") == 0;
	}

	if (is_submit) {
		w->first = n;
		return true;	/* the first one decides; stop the walk */
	}

	return false;
}

/**
 * `:default` -- the control a form would submit by default, or a checkbox,
 * radio or option checked by the markup rather than by the user.
 */
static bool node_state_default(dom_node *n)
{
	char type[24];
	bool has = false;

	if (node_name_is(n, corestring_lwc_option)) {
		return dom_element_has_attribute(n, corestring_dom_selected,
				&has) == DOM_NO_ERR && has;
	}

	if (node_name_is(n, corestring_lwc_input)) {
		input_type(n, type, sizeof(type));

		if (strcmp(type, "checkbox") == 0 ||
				strcmp(type, "radio") == 0) {
			return dom_element_has_attribute(n,
					corestring_dom_checked,
					&has) == DOM_NO_ERR && has;
		}
	}

	/* Otherwise: the form's first submit button. */
	{
		struct default_walk w = { NULL };
		dom_node *form = node_enclosing_form(n);
		bool is_first;

		if (form == NULL)
			return false;

		node_walk_elements(form, default_walk_fn, &w);
		is_first = (w.first == n);
		dom_node_unref(form);

		return is_first;
	}
}

struct radio_walk {
	dom_string *name;	/* group name, may be NULL */
	bool any_checked;
};

static bool radio_walk_fn(dom_node *n, void *pw)
{
	struct radio_walk *w = pw;
	dom_string *nm = NULL;
	char type[24];
	bool checked = false, same;

	if (node_name_is(n, corestring_lwc_input) == false)
		return false;

	input_type(n, type, sizeof(type));
	if (strcmp(type, "radio") != 0)
		return false;

	if (dom_element_get_attribute(n, corestring_dom_name, &nm) !=
			DOM_NO_ERR)
		return false;

	same = (w->name == NULL && nm == NULL) ||
	       (w->name != NULL && nm != NULL &&
		dom_string_isequal(w->name, nm));
	if (nm != NULL)
		dom_string_unref(nm);

	if (same == false)
		return false;

	if (dom_html_input_element_get_checked((dom_html_input_element *) n,
			&checked) == DOM_NO_ERR && checked) {
		w->any_checked = true;
		return true;
	}

	return false;
}

/**
 * `:indeterminate` -- a checkbox with the IDL flag set, a radio group with
 * nothing checked, or a `<progress>` with no value.
 */
static bool node_state_indeterminate(dom_node *n)
{
	char type[24];
	bool has = false;

	if (node_name_is(n, corestring_lwc_progress)) {
		return dom_element_has_attribute(n, corestring_dom_value,
				&has) == DOM_NO_ERR && !has;
	}

	if (node_name_is(n, corestring_lwc_input) == false)
		return false;

	input_type(n, type, sizeof(type));

	if (strcmp(type, "checkbox") == 0)
		return form_node_get_indeterminate(n);

	if (strcmp(type, "radio") != 0)
		return false;

	{
		struct radio_walk w = { NULL, false };
		dom_node *form = node_enclosing_form(n);
		dom_node *root = form;
		bool any;

		(void) dom_element_get_attribute(n, corestring_dom_name,
				&w.name);

		if (root == NULL) {
			/* A formless radio group is scoped to the document. */
			if (dom_node_get_owner_document(n, &root) !=
					DOM_NO_ERR || root == NULL) {
				if (w.name != NULL)
					dom_string_unref(w.name);
				return false;
			}
		}

		node_walk_elements(root, radio_walk_fn, &w);
		any = w.any_checked;

		if (w.name != NULL)
			dom_string_unref(w.name);
		dom_node_unref(root);

		return any == false;
	}
}

/**
 * `:placeholder-shown` -- has a placeholder, and nothing has been typed.
 */
static bool node_state_placeholder_shown(dom_node *n)
{
	dom_string *ph = NULL, *val;
	char type[24];
	bool shown;

	if (node_name_is(n, corestring_lwc_input)) {
		input_type(n, type, sizeof(type));
		if (input_type_is_text_entry(type) == false)
			return false;
	} else if (node_name_is(n, corestring_lwc_textarea) == false) {
		return false;
	}

	if (dom_element_get_attribute(n, corestring_dom_placeholder, &ph) !=
			DOM_NO_ERR || ph == NULL)
		return false;

	shown = dom_string_byte_length(ph) > 0;
	dom_string_unref(ph);

	if (shown == false)
		return false;

	val = node_control_value(n);
	if (val != NULL) {
		shown = dom_string_byte_length(val) == 0;
		dom_string_unref(val);
	}

	return shown;
}

/**
 * Is the element editable -- `:read-write` in Selectors 4 terms?
 *
 * Everything else in the document is `:read-only`, plain `<div>`s included;
 * that is not an oversight in the spec but the definition.
 */
static bool node_state_read_write(dom_node *n)
{
	dom_string *ce = NULL;
	char type[24];
	bool flag = false;

	if (node_name_is(n, corestring_lwc_input)) {
		input_type(n, type, sizeof(type));
		if (input_type_is_text_entry(type) == false)
			return false;
	} else if (node_name_is(n, corestring_lwc_textarea) == false) {
		/* Anything at all is editable with contenteditable, whose
		 * empty value means true; only an explicit "false" is not. */
		bool editable;

		if (dom_element_get_attribute(n,
				corestring_dom_contenteditable,
				&ce) != DOM_NO_ERR || ce == NULL)
			return false;

		editable = !(dom_string_byte_length(ce) == 5 &&
				strncasecmp(dom_string_data(ce), "false",
						5) == 0);
		dom_string_unref(ce);

		return editable;
	}

	if (dom_element_has_attribute(n, corestring_dom_readonly, &flag) ==
			DOM_NO_ERR && flag)
		return false;

	if (dom_element_has_attribute(n, corestring_dom_disabled, &flag) ==
			DOM_NO_ERR && flag)
		return false;

	return true;
}


/**
 * Compare a control's value against a `min`/`max` limit.
 *
 * Numeric types compare as numbers; the date and time types compare as
 * strings, which is correct because their formats are fixed-width and
 * big-endian, so lexicographic order is chronological order.
 *
 * \return -1 below min, +1 above max, 0 in range, -2 if there is no range
 */
static int node_range_compare(dom_node *n, const char *type)
{
	dom_string *lo = NULL, *hi = NULL, *val;
	bool numeric = strcmp(type, "number") == 0 ||
		       strcmp(type, "range") == 0;
	bool dated = strcmp(type, "date") == 0 ||
		     strcmp(type, "month") == 0 ||
		     strcmp(type, "week") == 0 ||
		     strcmp(type, "time") == 0 ||
		     strcmp(type, "datetime-local") == 0;
	int result = -2;

	if (numeric == false && dated == false)
		return -2;

	(void) dom_element_get_attribute(n, corestring_dom_min, &lo);
	(void) dom_element_get_attribute(n, corestring_dom_max, &hi);

	if (lo == NULL && hi == NULL)
		return -2;

	val = node_control_value(n);
	if (val != NULL && dom_string_byte_length(val) > 0) {
		const char *v = dom_string_data(val);

		result = 0;
		if (numeric) {
			double d = strtod(v, NULL);

			if (lo != NULL && d < strtod(dom_string_data(lo), NULL))
				result = -1;
			else if (hi != NULL &&
					d > strtod(dom_string_data(hi), NULL))
				result = 1;
		} else {
			if (lo != NULL && dom_string_byte_length(lo) > 0 &&
					strcmp(v, dom_string_data(lo)) < 0)
				result = -1;
			else if (hi != NULL &&
					dom_string_byte_length(hi) > 0 &&
					strcmp(v, dom_string_data(hi)) > 0)
				result = 1;
		}
	}

	if (val != NULL)
		dom_string_unref(val);
	if (lo != NULL)
		dom_string_unref(lo);
	if (hi != NULL)
		dom_string_unref(hi);

	return result;
}

/**
 * Does the value look like an e-mail address / a URL?
 *
 * Deliberately shallow. The HTML e-mail production is a regular expression
 * nobody writes out by hand, and getting it slightly wrong would paint valid
 * addresses red -- worse than letting an odd one through. Only the shapes
 * that are unambiguously wrong are rejected.
 */
static bool value_looks_like(const char *v, size_t n, const char *type)
{
	size_t i, at = 0;

	if (strcmp(type, "email") == 0) {
		for (i = 0; i < n; i++) {
			if (v[i] == '@')
				at++;
			else if (v[i] == ' ')
				return false;
		}
		if (at != 1)
			return false;
		for (i = 0; i < n && v[i] != '@'; i++)
			;
		if (i == 0 || i + 1 >= n)
			return false;
		return true;
	}

	if (strcmp(type, "url") == 0) {
		for (i = 0; i + 2 < n; i++) {
			if (v[i] == ':' && v[i + 1] == '/' && v[i + 2] == '/')
				return i > 0;
			if (v[i] == ' ')
				return false;
		}
		return false;
	}

	return true;
}

/**
 * Does the value miss the `step` grid?
 *
 * Only `number` asks: a `range` has its value snapped to the nearest step by
 * the UA, so it can never mismatch, and the date and time types would need
 * calendar arithmetic to place their step base.
 */
static bool node_step_mismatch(dom_node *n, const char *type)
{
	dom_string *sa = NULL, *lo = NULL, *val;
	double step = 1.0, base = 0.0, diff, err, q;
	bool mismatch = false;
	long long k;

	if (strcmp(type, "number") != 0)
		return false;

	if (dom_element_get_attribute(n, corestring_dom_step, &sa) ==
			DOM_NO_ERR && sa != NULL) {
		size_t len = dom_string_byte_length(sa);
		const char *p = dom_string_data(sa);

		if (len == 3 && strncasecmp(p, "any", 3) == 0) {
			dom_string_unref(sa);
			return false;
		}

		/* A step that does not parse, or is zero or negative, is
		 * ignored: the default of 1 stands. */
		if (len > 0 && strtod(p, NULL) > 0.0)
			step = strtod(p, NULL);

		dom_string_unref(sa);
	}

	/* The step base is `min` if there is one, and otherwise the `value`
	 * content attribute -- which is what makes `step=2 value=3` valid
	 * until the value moves off the grid the markup itself set. */
	if (dom_element_get_attribute(n, corestring_dom_min, &lo) !=
			DOM_NO_ERR)
		lo = NULL;

	if (lo != NULL && dom_string_byte_length(lo) == 0) {
		dom_string_unref(lo);
		lo = NULL;
	}

	if (lo == NULL &&
			dom_element_get_attribute(n, corestring_dom_value,
					&lo) != DOM_NO_ERR)
		lo = NULL;

	if (lo != NULL) {
		if (dom_string_byte_length(lo) > 0)
			base = strtod(dom_string_data(lo), NULL);
		dom_string_unref(lo);
	}

	val = node_control_value(n);
	if (val == NULL || dom_string_byte_length(val) == 0) {
		if (val != NULL)
			dom_string_unref(val);
		return false;
	}

	diff = strtod(dom_string_data(val), NULL) - base;
	dom_string_unref(val);

	q = diff / step;
	if (q < 0.0)
		q = -q;
	if (q > 1.0e15)		/* too far out for the rounding below */
		return false;

	q = diff / step;
	k = (long long) (q >= 0.0 ? q + 0.5 : q - 0.5);
	err = diff - (double) k * step;
	if (err < 0.0)
		err = -err;

	/* Binary doubles cannot land exactly on a decimal step, so the grid
	 * gets a tolerance rather than an equality test. */
	if (err > step * 1.0e-6)
		mismatch = true;

	return mismatch;
}

/**
 * Does the value break `minlength` or `maxlength`?
 *
 * Both constrain a *dirty* value only -- one the user has edited. A value that
 * came from the markup or from a script never breaks them, however long it is,
 * which is why `<input maxlength=3 value=abcdef>` is valid in every browser.
 * The dirty flag is left on the node by form_gadget_update_value(), the one
 * path a real edit takes.
 *
 * The limits count UTF-16 code units in the spec and characters here; they
 * differ only above the BMP.
 */
static bool node_length_mismatch(dom_node *n, const char *type)
{
	dom_string *val = NULL, *lim = NULL;
	bool textarea = node_name_is(n, corestring_lwc_textarea);
	bool mismatch = false;
	void *edited = NULL;
	uint32_t len;

	if (textarea == false) {
		/* Only the free-text types; the numeric and date ones are
		 * constrained by min/max/step instead. */
		if (node_name_is(n, corestring_lwc_input) == false ||
				(strcmp(type, "text") != 0 &&
				 strcmp(type, "search") != 0 &&
				 strcmp(type, "url") != 0 &&
				 strcmp(type, "tel") != 0 &&
				 strcmp(type, "email") != 0 &&
				 strcmp(type, "password") != 0))
			return false;
	}

	if (dom_node_get_user_data(n, corestring_dom___ns_key_user_edited,
			&edited) != DOM_NO_ERR || edited == NULL)
		return false;

	val = node_control_value(n);
	if (val == NULL)
		return false;

	len = dom_string_length(val);
	dom_string_unref(val);

	if (dom_element_get_attribute(n, corestring_dom_maxlength, &lim) ==
			DOM_NO_ERR && lim != NULL) {
		long max = strtol(dom_string_data(lim), NULL, 10);

		if (dom_string_byte_length(lim) > 0 && max >= 0 &&
				len > (uint32_t) max)
			mismatch = true;
		dom_string_unref(lim);
		lim = NULL;
	}

	if (mismatch == false && len > 0 &&
			dom_element_get_attribute(n, corestring_dom_minlength,
					&lim) == DOM_NO_ERR && lim != NULL) {
		long min = strtol(dom_string_data(lim), NULL, 10);

		if (dom_string_byte_length(lim) > 0 && min > 0 &&
				len < (uint32_t) min)
			mismatch = true;
		dom_string_unref(lim);
	}

	return mismatch;
}

/**
 * `:invalid` -- the control fails constraint validation.
 *
 * A required field left empty, a malformed e-mail or URL, a value outside
 * min/max or off the `step` grid, an edited value that breaks
 * `minlength`/`maxlength` -- and `pattern`, which is the one constraint that
 * needs a regular-expression engine and so goes out to the script thread (see
 * html_input_pattern_mismatch); with no script engine it does not apply.
 */
static bool node_state_invalid(dom_node *n, const char *type)
{
	dom_string *val;
	bool required = false, empty;

	{
		int cmp = node_range_compare(n, type);

		if (cmp == -1 || cmp == 1)
			return true;
	}

	if (node_step_mismatch(n, type))
		return true;

	if (node_length_mismatch(n, type))
		return true;

	if (html_input_pattern_mismatch(n))
		return true;

	val = node_control_value(n);
	empty = (val == NULL) || dom_string_byte_length(val) == 0;

	if (dom_element_has_attribute(n, corestring_dom_required, &required) ==
			DOM_NO_ERR && required && empty) {
		if (val != NULL)
			dom_string_unref(val);
		return true;
	}

	if (empty == false && (strcmp(type, "email") == 0 ||
			strcmp(type, "url") == 0)) {
		bool ok = value_looks_like(dom_string_data(val),
				dom_string_byte_length(val), type);

		dom_string_unref(val);
		return ok == false;
	}

	if (val != NULL)
		dom_string_unref(val);

	return false;
}

/**
 * Is \a n a candidate for constraint validation, and does it fail?
 *
 * \param n     Element to test
 * \param bad   Receives whether it fails, when it is a candidate
 * \return true if \a n is a candidate for constraint validation
 */
static bool node_validation_candidate(dom_node *n, bool *bad)
{
	char type[24];
	bool has = false;

	if (node_is_form_control(n, type, sizeof(type)) == false)
		return false;

	if (type[0] != '\0' && input_type_is_validated(type) == false)
		return false;

	/* A disabled or read-only control is barred from validation. */
	if (dom_element_has_attribute(n, corestring_dom_disabled, &has) ==
			DOM_NO_ERR && has)
		return false;

	if (dom_element_has_attribute(n, corestring_dom_readonly, &has) ==
			DOM_NO_ERR && has)
		return false;

	*bad = node_state_invalid(n, type[0] != '\0' ? type : "text");

	return true;
}

static bool group_invalid_walk_fn(dom_node *n, void *pw)
{
	bool bad = false;

	(void) pw;

	return node_validation_candidate(n, &bad) && bad;
}

/**
 * `:invalid` for a `<form>` or a `<fieldset>` -- does it contain a control
 * that fails validation?
 *
 * Descendants only. A control associated with a form by a `form=` attribute
 * from outside the form's subtree does not count here, and the descendants of
 * a disabled `<fieldset>`, which are barred from validation, still do.
 */
static bool node_group_is_invalid(dom_node *n)
{
	return node_walk_elements(n, group_invalid_walk_fn, NULL);
}

/**
 * `:dir()` -- the element's directionality.
 *
 * Taken from the nearest `dir` attribute on the element or an ancestor, the
 * document default being ltr. `dir=auto` would need the first strong
 * character of the text, which this does not do; it keeps the inherited
 * answer instead of guessing.
 */
static bool node_state_dir(dom_node *n, bool want_rtl)
{
	dom_node *cur = n;

	dom_node_ref(cur);

	while (cur != NULL) {
		dom_node *next = NULL;
		dom_string *val = NULL;
		dom_node_type type;

		/* Elements only: the climb passes the document -- and, for
		 * shadow content, a template's content FRAGMENT, whose vtable
		 * has no element slots at all, so an unguarded attribute read
		 * is a call through garbage (redhat.com, :dir() probed via
		 * shadow content). node_is_lang() next door guards the same
		 * way. */
		if (dom_node_get_node_type(cur, &type) == DOM_NO_ERR &&
		    type == DOM_ELEMENT_NODE &&
		    dom_element_get_attribute(cur, corestring_dom_dir, &val) ==
				DOM_NO_ERR && val != NULL) {
			size_t len = dom_string_byte_length(val);
			const char *p = dom_string_data(val);

			if (len == 3 && strncasecmp(p, "rtl", 3) == 0) {
				dom_string_unref(val);
				dom_node_unref(cur);
				return want_rtl;
			}
			if (len == 3 && strncasecmp(p, "ltr", 3) == 0) {
				dom_string_unref(val);
				dom_node_unref(cur);
				return !want_rtl;
			}
			dom_string_unref(val);
		}

		if (dom_node_get_parent_node(cur, &next) != DOM_NO_ERR)
			break;
		dom_node_unref(cur);
		cur = next;
	}

	if (cur != NULL)
		dom_node_unref(cur);

	/* Nothing said otherwise: the document default is ltr. */
	return want_rtl == false;
}


/**
 * Callback to test a Selectors 4 form or UI state.
 *
 * \param pw     Selection context
 * \param node   DOM node
 * \param state  A css_node_state
 * \param match  Pointer to location to receive result
 * \return CSS_OK.
 */
/* exported interface documented in css/select.h */
unsigned int nscss_value_state_signature(dom_node *n)
{
	unsigned int sig = 0;
	bool bad = false;

	if (n == NULL)
		return 0;

	if (node_state_placeholder_shown(n))
		sig |= 1u << 0;

	if (node_validation_candidate(n, &bad)) {
		sig |= 1u << 1;
		if (bad)
			sig |= 1u << 2;
	}

	/* :user-valid/:user-invalid stay silent until the first edit, so the
	 * arrival of the flag is itself a state change. */
	{
		void *edited = NULL;

		if (dom_node_get_user_data(n,
				corestring_dom___ns_key_user_edited,
				&edited) == DOM_NO_ERR && edited != NULL)
			sig |= 1u << 3;
	}

	return sig;
}


/**
 * Is this element a popover that is currently showing?
 *
 * The showing state is not a content attribute -- HTML deliberately
 * gives `popover` no `open` counterpart -- so it lives in node user
 * data, set by the popover machinery in html/interaction.c.
 */
static bool node_state_popover_open(dom_node *n)
{
	void *open = NULL;

	if (dom_node_get_user_data(n, corestring_dom___ns_key_popover_open,
			&open) != DOM_NO_ERR)
		return false;

	return open != NULL;
}


css_error node_is_state(void *pw, void *node, uint32_t state, bool *match)
{
	NSK_SELCB(NSK_SELCB_IS_STATE);
	nscss_select_ctx *ctx = pw;
	dom_node *n = node;
	char type[24];
	bool control, has = false;

	*match = false;

	if (n == NULL)
		return CSS_OK;

	switch (state) {
	case CSS_NODE_STATE_DEFAULT:
		*match = node_state_default(n);
		break;

	case CSS_NODE_STATE_INDETERMINATE:
		*match = node_state_indeterminate(n);
		break;

	case CSS_NODE_STATE_PLACEHOLDER_SHOWN:
		*match = node_state_placeholder_shown(n);
		break;

	case CSS_NODE_STATE_REQUIRED:
	case CSS_NODE_STATE_OPTIONAL:
		control = node_is_form_control(n, type, sizeof(type));
		if (control && (type[0] == '\0' ||
				input_type_is_validated(type))) {
			(void) dom_element_has_attribute(n,
					corestring_dom_required, &has);
			*match = (state == CSS_NODE_STATE_REQUIRED) ?
					has : !has;
		}
		break;

	case CSS_NODE_STATE_READ_WRITE:
		*match = node_state_read_write(n);
		break;

	case CSS_NODE_STATE_READ_ONLY:
		/* Every element that is not editable, per Selectors 4. */
		*match = node_state_read_write(n) == false;
		break;

	case CSS_NODE_STATE_VALID:
	case CSS_NODE_STATE_INVALID:
		{
			bool bad = false;

			/* A form or fieldset takes the state of the controls
			 * it contains; one with none of them is valid. */
			if (node_name_is(n, corestring_lwc_form) ||
					node_name_is(n, corestring_lwc_fieldset))
				bad = node_group_is_invalid(n);
			else if (node_validation_candidate(n, &bad) == false)
				break;

			*match = (state == CSS_NODE_STATE_INVALID) ?
					bad : !bad;
		}
		break;

	case CSS_NODE_STATE_USER_VALID:
	case CSS_NODE_STATE_USER_INVALID:
		/* As :valid/:invalid, but silent until the user has actually
		 * edited the control -- which is the point of them: a form
		 * does not paint every empty required field red on load. */
		{
			void *edited = NULL;
			bool bad = false;

			if (dom_node_get_user_data(n,
					corestring_dom___ns_key_user_edited,
					&edited) != DOM_NO_ERR || edited == NULL)
				break;

			if (node_validation_candidate(n, &bad) == false)
				break;

			*match = (state == CSS_NODE_STATE_USER_INVALID) ?
					bad : !bad;
		}
		break;

	case CSS_NODE_STATE_IN_RANGE:
	case CSS_NODE_STATE_OUT_OF_RANGE:
		if (node_name_is(n, corestring_lwc_input) == false)
			break;
		input_type(n, type, sizeof(type));
		{
			int cmp = node_range_compare(n, type);

			if (cmp == -2)	/* no range to be in or out of */
				break;

			*match = (state == CSS_NODE_STATE_OUT_OF_RANGE) ?
					(cmp != 0) : (cmp == 0);
		}
		break;

	case CSS_NODE_STATE_OPEN:
		if (node_name_is(n, corestring_lwc_details) ||
				node_name_is(n, corestring_lwc_dialog)) {
			(void) dom_element_has_attribute(n,
					corestring_dom_open, &has);
			*match = has;
		} else {
			/* A showing popover is `:open` too -- Selectors 4
			 * gives the three disclosure widgets one name. */
			*match = node_state_popover_open(n);
		}
		break;

	case CSS_NODE_STATE_POPOVER_OPEN:
		*match = node_state_popover_open(n);
		break;

	case CSS_NODE_STATE_FOCUS_WITHIN:
		/* Containment, not identity: an element is `:focus-within`
		 * while the focus is on it OR anywhere inside it. That is the
		 * whole of kolibrios.org's language menu -- the flag is a
		 * `tabindex` span and the dropdown beside it is
		 * `#lang-switch:focus-within #lang-dropdown`. */
		if (ctx->focus_node == NULL)
			break;
		if (dom_node_contains(n, ctx->focus_node, match) != DOM_NO_ERR)
			*match = false;
		break;

	case CSS_NODE_STATE_FOCUS_VISIBLE:
		/** \todo Needs to know whether the focus arrived from the
		 * keyboard; matching every clicked element would paint focus
		 * rings the page never meant to show. */
		break;

	case CSS_NODE_STATE_DIR_LTR:
		*match = node_state_dir(n, false);
		break;

	case CSS_NODE_STATE_DIR_RTL:
		*match = node_state_dir(n, true);
		break;

	case CSS_NODE_STATE_DEFINED:
		/* Every element is defined except an HTML-namespace element
		 * with a custom element name (one containing a dash) that no
		 * customElements.define() has claimed yet. That is what lets
		 * a design system's `x-foo:not(:defined) { opacity: 0 }`
		 * hold until its script lands and lift once it has -- ibm.com
		 * kept its whole masthead invisible behind exactly that rule.
		 * With JS off nothing is ever defined, so the no-JS fallback
		 * styling those sheets ship holds, as before. */
		{
			dom_string *nm = NULL, *ns = NULL;

			*match = true;
			if (dom_node_get_node_name(n, &nm) != DOM_NO_ERR ||
					nm == NULL)
				break;
			if (memchr(dom_string_data(nm), '-',
					dom_string_byte_length(nm)) != NULL &&
			    dom_node_get_namespace(n, &ns) == DOM_NO_ERR) {
				if (ns == NULL || dom_string_isequal(ns,
						corestring_dom_html_namespace)) {
					*match = js_custom_element_defined(
						dom_string_data(nm),
						dom_string_byte_length(nm));
				}
				if (ns != NULL)
					dom_string_unref(ns);
			}
			dom_string_unref(nm);
		}
		if (nsk_hctrace) {
			char b[96];

			snprintf(b, sizeof(b), "HCTRACE defined? of=%p -> %d\n",
				 (void *) n, (int) *match);
			nsk_log(b);
		}
		break;

	default:
		/* A state this build does not know is one the element is not
		 * in; the enum grows and an error here would fail the whole
		 * selection. */
		break;
	}

	return CSS_OK;
}

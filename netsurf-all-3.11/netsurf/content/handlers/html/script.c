/*
 * Copyright 2012 Vincent Sanders <vince@netsurf-browser.org>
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
 * implementation of content handling for text/html scripts.
 */

#include <assert.h>
#include <ctype.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>

#include "utils/config.h"
#include "utils/corestrings.h"
#include "utils/log.h"
#include "utils/messages.h"
#include "utils/utf8.h"
#include "netsurf/content.h"
#include "javascript/js.h"
#include "content/content_protected.h"
#include "content/content_factory.h"
#include "content/fetch.h"
#include "content/hlcache.h"

#include "html/html.h"
#include "html/private.h"

static int html_inline_script_line(html_content *c, const char *text,
				   size_t tlen);

typedef bool (script_handler_t)(struct jsthread *jsthread, const uint8_t *data, size_t size, const char *name);


static script_handler_t *select_script_handler(content_type ctype)
{
	if (ctype == CONTENT_JS) {
		return js_exec;
	}
	return NULL;
}


static struct html_script *
html_script_fire_load(html_content *c, unsigned int i, bool ok);


/**
 * ColibriOS: hand the JS engine valid UTF-8, whatever the wire bytes were.
 *
 * An external classic script with no BOM and no charset of its own inherits
 * the DOCUMENT's encoding (HTML spec "fetch a classic script"), and the
 * engine's compiler rejects anything that is not UTF-8 outright.  4pda.to
 * serves windows-1251 pages whose .js bundles carry cp1251 string literals:
 * every bundle died with "SyntaxError: invalid UTF-8 sequence", so ipsmenu,
 * the spoiler openers and fix_linked_img_thumb were never defined and the
 * whole forum UI sat dead.
 *
 * Returns a malloc'd recode of data in *owned (caller frees), or NULL when
 * the input is already valid UTF-8 / cannot be converted, in which case the
 * original bytes are used as before.
 */
static char *
nsk_script_recode(html_content *c, const uint8_t *data, size_t size,
		  size_t *out_len)
{
	size_t i = 0;
	char *conv;
	size_t conv_len;

	/* validate UTF-8; the common case must stay copy-free */
	while (i < size) {
		uint8_t b = data[i];
		size_t n, k;
		if (b < 0x80) { i++; continue; }
		else if ((b & 0xE0) == 0xC0 && b >= 0xC2) n = 1;
		else if ((b & 0xF0) == 0xE0) n = 2;
		else if ((b & 0xF8) == 0xF0 && b <= 0xF4) n = 3;
		else break;
		if (i + n >= size) break;
		for (k = 1; k <= n; k++)
			if ((data[i + k] & 0xC0) != 0x80) break;
		if (k <= n) break;
		i += n + 1;
	}
	if (i == size)
		return NULL;

	if (c->encoding == NULL)
		return NULL;

	if (utf8_from_enc((const char *)data, c->encoding, size,
			  &conv, &conv_len) != NSERROR_OK)
		return NULL;

	{ extern void nsk_log(const char *); char b[120];
	  snprintf(b, sizeof b, "SCRIPTRECODE %s %u->%u\n",
		   c->encoding, (unsigned)size, (unsigned)conv_len);
	  nsk_log(b); }

	*out_len = conv_len;
	return conv;
}


/**
 * Did a completed script fetch actually fail?
 *
 * The fetch reached DONE, but an HTTP error status means the body is an error
 * page, not the script. It still converts: the file: fetcher labels its 404
 * page text/html (which the script handler at least rejects, as HLCBAD), but
 * a server with a catch-all route answers a missing .js with 404 and
 * text/javascript, or with its SPA index.html, and we would then compile and
 * run the error page as the script. Per HTML spec a non-ok status fails the
 * element, so treat it exactly as CONTENT_MSG_ERROR does -- same disposal as
 * html_object_callback() already applies to images and objects.
 */
static bool script_fetch_failed(hlcache_handle *script)
{
	return content_get_http_code(script) >= 400;
}


/**
 * Dispose of a script whose fetch completed with an error status.
 *
 * Mirrors the CONTENT_MSG_ERROR arms: drop the content so nothing can run it
 * or reclaim it from the pool as if it were the resource, and tell the element
 * so a loader waiting on script.onerror stops waiting. The caller has already
 * decremented base.active for the completed fetch.
 */
static void script_fetch_discard(html_content *parent, unsigned int i,
				 struct html_script *s, hlcache_handle *script)
{
	{ extern void nsk_log(const char *); char b[240];
	  snprintf(b, sizeof b, "SCRIPTHTTPERR i=%u code=%ld url=%.180s\n",
	    i, content_get_http_code(script),
	    nsurl_access(hlcache_handle_get_url(script))); nsk_log(b); }

	NSLOG(netsurf, INFO, "script %s failed: HTTP %ld",
	      nsurl_access(hlcache_handle_get_url(script)),
	      content_get_http_code(script));

	hlcache_handle_release(script);
	s->data.handle = NULL;

	html_script_fire_load(parent, i, false);
}


/*
 * ColibriOS: trace what the deferred queue actually does.
 *
 * Four of the paths through html_script_exec() drop a script with a bare
 * continue, so a page whose whole bundle never runs looks exactly like a page
 * with no scripts -- www.bbc.com fetches 60 files, reports one error from an
 * unrelated third party, and never hydrates. Name every decision instead.
 *
 * The budget is per-run rather than per-call: the function is re-entered on
 * each script that arrives, so a per-call cap would still let a 60-script page
 * write thousands of lines.
 */
static void
nsk_script_trace(unsigned int i, const struct html_script *s, const char *what)
{
	extern void nsk_log(const char *);
	static int budget = 400;
	const char *url = "(inline)";
	size_t len;
	char b[160];

	if (budget <= 0) {
		return;
	}
	budget--;

	if (s->type != HTML_SCRIPT_INLINE && s->data.handle != NULL) {
		url = nsurl_access(hlcache_handle_get_url(s->data.handle));
	}
	/* the interesting half of a CDN url is the tail */
	len = strlen(url);
	if (len > 46) {
		url += len - 46;
	}

	snprintf(b, sizeof(b), "SCRIPT %-13s i=%u type=%d mod=%d %s\n",
		 what, i, (int) s->type, (int) s->module, url);
	nsk_log(b);
}


/* exported internal interface documented in html/private.h */
dom_node *html_script_current(html_content *c)
{
	return c->current_script;
}


/* exported internal interface documented in html/private.h */
dom_node *html_script_set_current(html_content *c, dom_node *node)
{
	dom_node *prev = c->current_script;

	c->current_script = node;

	return prev;
}


#ifdef _KOLIBRIOS
#include "kolibrios/kolibri_adblock.h"

/**
 * Stand-ins for blocked ad SDKs that pages call into without checking.
 *
 * habr.com runs `window.Ya?.adfoxCode?.reload()` on every viewport class
 * change: its own inline script makes Ya.adfoxCode an empty object, the
 * blocked context.js never adds the methods, and the throw lands in Vue's
 * error handler -- the whole feed is replaced by "Object.reload is not a
 * function". Only methods called blindly are stubbed; create/createAdaptive
 * stay absent, so the page still sees the SDK as unavailable.
 */
static const struct {
	const char *url;	/* substring of the blocked src */
	const char *js;
} nsk_adblock_stubs[] = {
	{ "yandex.ru/ads/system/context.js",
	  "(function(w){var n=function(){},Y=w.Ya||(w.Ya={}),"
	  "a=Y.adfoxCode||(Y.adfoxCode={});"
	  "['reload','destroy','clearSession'].forEach(function(k){"
	  "if(typeof a[k]!=='function')a[k]=n})})(window);" },
};

/* Called for a script whose fetch failed, blocked or not: a stub only adds
 * no-ops where methods are missing. */
static void nsk_adblock_run_stub(html_content *c, struct dom_node *node)
{
	dom_string *src = NULL;
	char url[256];
	size_t i, n;

	if (c->jsthread == NULL || node == NULL ||
	    dom_element_get_attribute(node, corestring_dom_src, &src) !=
			DOM_NO_ERR || src == NULL) {
		return;
	}
	n = dom_string_byte_length(src);
	if (n >= sizeof(url)) {
		n = sizeof(url) - 1;
	}
	memcpy(url, dom_string_data(src), n);
	url[n] = '\0';
	dom_string_unref(src);

	for (i = 0; i < sizeof(nsk_adblock_stubs) / sizeof(nsk_adblock_stubs[0]); i++) {
		if (strstr(url, nsk_adblock_stubs[i].url) != NULL) {
			js_exec(c->jsthread,
				(const uint8_t *) nsk_adblock_stubs[i].js,
				strlen(nsk_adblock_stubs[i].js),
				"adblock-stub");
			return;
		}
	}
}

/**
 * Neutralise an ad-vendor loader's inline bootstrap.
 *
 * An anti-adblock loader is one <script> whose src is the vendor's, carrying
 * its whole bootstrap in inline on-attributes -- and wired to BOTH onload and
 * onerror, so blocking the src and firing `error` (which is correct, and
 * which real loader chains depend on) still runs it. notebookcheck.com's
 * html-load loader is exactly this: on the error it decides the page is
 * blocked, removes <body>, and reports the browser as hostile.
 *
 * Domain-blocking cannot reach an inline handler, so strip it: when a
 * script's OWN src is on the block list, drop its onload/onerror CONTENT
 * attributes before any event fires. Only the content attributes go -- a
 * JS-assigned `s.onerror = ...` on some OTHER script (a loader chain skipping
 * a blocked ad, weather.com's case) is a property, untouched, so those keep
 * working. Consistent with having blocked the vendor's network requests: its
 * loader simply does not run.
 */
static void nsk_defuse_adblocked_script(html_content *c, struct dom_node *node)
{
	dom_string *src = NULL;
	nsurl *url = NULL;
	lwc_string *sh = NULL, *dh = NULL;
	bool blocked = false;

	if (!nsk_adblock_enabled() || node == NULL || c->base_url == NULL) {
		return;
	}

	if (dom_element_get_attribute(node, corestring_dom_src, &src) !=
			DOM_NO_ERR || src == NULL) {
		return;
	}
	if (nsurl_create(dom_string_data(src), &url) != NSERROR_OK) {
		dom_string_unref(src);
		return;
	}
	dom_string_unref(src);

	sh = nsurl_get_component(url, NSURL_HOST);
	dh = nsurl_get_component(c->base_url, NSURL_HOST);
	if (sh != NULL && dh != NULL) {
		blocked = nsk_adblock_check(lwc_string_data(sh),
					    lwc_string_length(sh),
					    lwc_string_data(dh),
					    lwc_string_length(dh));
	}

	/* Anti-adblock vendor? Then this page also carries the SDK's srcless
	 * obfuscated inline bootstrap, which no domain block can reach. Flag
	 * it so exec_inline_script() will neutralise that bootstrap -- scoped
	 * to this page, so obfuscated code elsewhere is never touched. */
	if (sh != NULL &&
	    nsk_adblock_is_antiadblock(lwc_string_data(sh),
				       lwc_string_length(sh))) {
		c->kos_saw_antiadblock = true;
	}

	if (sh != NULL) {
		lwc_string_unref(sh);
	}
	if (dh != NULL) {
		lwc_string_unref(dh);
	}
	nsurl_unref(url);

	if (!blocked) {
		return;
	}

	{
		extern void nsk_log(const char *);
		nsk_log("ADBLOCK defuse inline loader (onload/onerror)\n");
	}

	dom_element_remove_attribute(node, corestring_dom_onload);
	dom_element_remove_attribute(node, corestring_dom_onerror);
}

/**
 * Is this inline script the html-load SDK's obfuscated bootstrap?
 *
 * Only ever asked on a page already known to carry the SDK (a blocked
 * html-load/error-report resource set c->kos_saw_antiadblock). Within that
 * scope the signature can be loose and still safe: the vendor ships one
 * self-invoking arrow IIFE that decodes and runs its payload through
 * indirect construction. The three markers together --
 *
 *   - the whole body is an arrow IIFE:      begins with "((" and an "=>"
 *   - indirect construct/eval of the payload:  "new(0,"
 *   - an async driver:                          "(async"
 *
 * are the loader's shape and do not occur together in ordinary code. Matching
 * refuses to run the script, so the detector never sees a decision to make.
 */
static bool nsk_is_antiadblock_bootstrap(const char *s, size_t len)
{
	size_t i;
	bool arrow = false, indirect = false, async = false;

	if (s == NULL || len < 32) {
		return false;
	}

	/* Skip leading whitespace, then require the arrow-IIFE opener. */
	for (i = 0; i < len && (s[i] == ' ' || s[i] == '\t' ||
				s[i] == '\n' || s[i] == '\r'); i++) {
		;
	}
	if (i + 1 >= len || s[i] != '(' || s[i + 1] != '(') {
		return false;
	}

	for (i = 0; i + 5 < len; i++) {
		if (!arrow && s[i] == '=' && s[i + 1] == '>') {
			arrow = true;
		}
		if (!indirect && s[i] == 'n' && memcmp(s + i, "new(0,", 6) == 0) {
			indirect = true;
		}
		if (!async && s[i] == '(' && memcmp(s + i, "(async", 6) == 0) {
			async = true;
		}
		if (arrow && indirect && async) {
			return true;
		}
	}
	return false;
}
#endif

/**
 * Fire "load" or "error" at a <script> element, once.
 *
 * "Execute the script element" ends by firing load at the element (error if
 * the fetch failed or the type is unsupported), and the port fired neither:
 * only window and document ever saw a load event. Anything that waits on a
 * script it appended itself therefore waited forever, with no error to show
 * for it -- which is how www.bbc.com's hydration stalled. Next.js's route
 * loader is the textbook case:
 *
 *     script.onload = resolve
 *     script.onerror = () => reject(...)
 *     script.src = src
 *     document.body.appendChild(script)
 *
 * The script ran; the promise never settled; the page kept its server-side
 * placeholder images forever.
 *
 * Inline scripts get nothing, per spec.
 *
 * A handler can insert further scripts, which reallocates c->scripts, so the
 * caller's entry pointer is returned freshly resolved rather than reused.
 */
static struct html_script *
html_script_fire_load(html_content *c, unsigned int i, bool ok)
{
	struct html_script *s = &(c->scripts[i]);

	if (s->node == NULL ||
	    s->type == HTML_SCRIPT_INLINE ||
	    s->load_event_fired) {
		return s;
	}

	s->load_event_fired = true;

#ifdef _KOLIBRIOS
	/* If this script is the ad vendor's own loader, its inline
	 * onload/onerror bootstrap must not ride whatever event fires here.
	 * Self-guards on the block list, so it costs a check and does nothing
	 * for an ordinary script; unconditional on ok, because a blocked
	 * script's inline handler is unwanted whether the fetch was reported
	 * as load or error. JS-assigned handlers are untouched. */
	nsk_defuse_adblocked_script(c, s->node);
	if (!ok) {
		nsk_adblock_run_stub(c, s->node);
	}
#endif

	fire_generic_dom_event(ok ? corestring_dom_load : corestring_dom_error,
			       s->node, false, false);

	return &(c->scripts[i]);
}


/* exported internal interface documented in html/html_internal.h */
nserror html_script_exec(html_content *c, bool allow_defer)
{
	unsigned int i;
	struct html_script *s;
	script_handler_t *script_handler;
	bool have_run_something = false;
	/* Set once a deferred script is found still fetching: deferred scripts
	 * must run in document order, so every later one waits for it rather
	 * than jumping the queue.  Only matters when this is called with some
	 * fetches outstanding -- at the end of parsing they are all in.
	 */
	bool defer_blocked = false;

	if (c->jsthread == NULL) {
		{ extern void nsk_log(const char *); static int budget = 10;
		  if (budget > 0) { budget--;
			nsk_log("SCRIPT no-jsthread\n"); } }
		return NSERROR_BAD_PARAMETER;
	}

	for (i = 0, s = c->scripts; i != c->scripts_count; i++, s++) {
		bool is_defer;

		if (s->already_started) {
			continue;
		}

		/* Module scripts are deferred whether they say so or not, and
		 * an inline one is deferred too -- it has nothing to fetch
		 * itself, but its imports do, so it cannot run at parse time
		 * like an inline classic script. */
		is_defer = (s->type == HTML_SCRIPT_DEFER) ||
			(s->type == HTML_SCRIPT_INLINE && s->module);

		if ((s->type == HTML_SCRIPT_ASYNC) ||
		    (allow_defer && is_defer)) {
			if (is_defer && defer_blocked) {
				nsk_script_trace(i, s, "queued");
				continue; /* an earlier defer runs first */
			}

			/* A module cannot be linked until every module it
			 * reaches is in memory: the engine resolves imports
			 * synchronously and has no way to wait.  Hold the
			 * whole deferred queue, not just this script, so
			 * document order survives the wait. */
			if (s->module && !html_module_graph_complete(c)) {
				{ extern void nsk_log(const char *);
				  static int budget = 40; char b[80];
				  if (budget > 0) { budget--;
					snprintf(b, sizeof(b),
					  "SCRIPT modwait pending=%u count=%u\n",
					  c->modules_pending, c->modules_count);
					nsk_log(b); } }
				nsk_script_trace(i, s, "blocks-on-mod");
				defer_blocked = true;
				continue;
			}

			if (s->type == HTML_SCRIPT_INLINE) {
				/* inline module: source is right here.  A
				 * module runs with no current script, so
				 * nothing to set here -- but an outer script
				 * could still be on the stack, so save and
				 * clear rather than assume it is already NULL.
				 */
				dom_node *saved;

				nsk_script_trace(i, s, "exec-inline");
				s->already_started = true;
				saved = html_script_set_current(c, NULL);
				js_module_set_map(c->jsthread,
						  html_import_map_for_js);
				js_exec_module(c->jsthread,
					(const uint8_t *)dom_string_data(s->data.string),
					dom_string_byte_length(s->data.string),
					nsurl_access(c->base_url),
					html_module_source,
					html_module_request,
					html_module_cancel, c);
				html_script_set_current(c, saved);
				have_run_something = true;
				s = &(c->scripts[i]);
				continue;
			}

			/* ensure script content is present.  A script that
			 * will never arrive (no handle, failed fetch,
			 * unsupported type) is finished as far as ordering
			 * goes, so it must not block the ones after it.
			 */
			if (s->data.handle == NULL) {
				nsk_script_trace(i, s, "no-handle");
				continue;
			}

			/* Not an error despite the name: content_get_status()
			 * answers CONTENT_STATUS_ERROR for a handle whose
			 * content object does not exist yet, which is the
			 * ordinary state of a fetch that has only just been
			 * started. A real failure arrives as CONTENT_MSG_ERROR
			 * and clears the handle, so it leaves through the
			 * branch above -- and that is where the error event
			 * belongs. Firing it here instead rejected the load
			 * promise of every script injected from script, before
			 * its bytes were even requested. */
			if (content_get_status(s->data.handle) ==
					CONTENT_STATUS_ERROR) {
				nsk_script_trace(i, s, "no-content-yet");
				/* Same reason "fetching" blocks below: this
				 * script is coming, it is simply earlier in
				 * its life than a content object. Letting the
				 * queue past it puts a later deferred script
				 * first, which is precisely the ordering
				 * deferred scripts exist to guarantee. (A
				 * script that will NEVER arrive leaves through
				 * the no-handle arm above and blocks nobody.)
				 */
				if (is_defer)
					defer_blocked = true;
				continue;
			}

			/* ensure script handler for content type */
			script_handler = select_script_handler(
					content_get_type(s->data.handle));
			if (script_handler == NULL) {
				nsk_script_trace(i, s, "bad-type");
				s = html_script_fire_load(c, i, false);
				continue; /* unsupported type */
			}

			if (content_get_status(s->data.handle) !=
					CONTENT_STATUS_DONE) {
				/* still fetching */
				nsk_script_trace(i, s, "fetching");
				if (is_defer)
					defer_blocked = true;
				continue;
			}

			{
				/* external script is now available */
				const uint8_t *data;
				size_t size;
				dom_node *saved;
				char *recoded;

				nsk_script_trace(i, s, "exec");
				data = content_get_source_data(
						s->data.handle, &size );
				recoded = nsk_script_recode(c, data, size,
							    &size);
				if (recoded != NULL)
					data = (const uint8_t *)recoded;
				/* Mark it started BEFORE it runs, as the
				 * inline-module arm above already does.
				 * Running a script can re-enter this function:
				 * getComputedStyle() pumps the fetchers and
				 * the low-level cache synchronously
				 * (html_css_flush_pending_styles), and a
				 * stylesheet arriving that way drives another
				 * script pass. With the flag set afterwards
				 * the pass found this very script still
				 * unstarted and ran it a second time, nested
				 * inside itself. On gitea's login page (the
				 * 303 target of "Upload file") the 97KB
				 * bundle re-ran and died with
				 * "'relative-time' has already been defined",
				 * and the re-entrant cache pumping that came
				 * with it tripped the assertion in
				 * hlcache_llcache_callback. */
				s->already_started = true;
				/* A classic script runs with the document's
				 * current script set to its element; a module
				 * runs with none. */
				saved = html_script_set_current(c,
						s->module ? NULL : s->node);
				if (s->module) {
					js_module_set_map(c->jsthread,
						html_import_map_for_js);
					js_exec_module(c->jsthread, data, size,
						       nsurl_access(hlcache_handle_get_url(s->data.handle)),
						       html_module_source,
						       html_module_request,
						       html_module_cancel, c);
				} else {
					script_handler(c->jsthread, data, size,
						       nsurl_access(hlcache_handle_get_url(s->data.handle)));
				}
				html_script_set_current(c, saved);
				free(recoded);
				have_run_something = true;
				/* We have to re-acquire this here since the
				 * c->scripts array may have been reallocated
				 * as a result of executing this script.
				 */
				s = &(c->scripts[i]);

				/* after evaluation, not before: a handler
				 * may depend on what the script defined */
				s = html_script_fire_load(c, i, true);
			}
		}
	}

	/* One line per pass, so the last pass of a load says outright how many
	 * scripts the page ended up never running. */
	{ extern void nsk_log(const char *); static int budget = 200;
	  unsigned int pending = 0; char b[100];
	  for (i = 0; i != c->scripts_count; i++)
		if (c->scripts[i].already_started == false)
			pending++;
	  if (budget > 0) { budget--;
		snprintf(b, sizeof(b),
		  "SCRIPT pass defer=%d ran=%d left=%u/%u blocked=%d\n",
		  (int) allow_defer, (int) have_run_something,
		  pending, c->scripts_count, (int) defer_blocked);
		nsk_log(b); } }

	if (have_run_something) {
		return html_proceed_to_done(c);
	}

	return NSERROR_OK;
}

/* create new html script entry */
static struct html_script *
html_process_new_script(html_content *c,
			dom_node *node,
			dom_string *mimetype,
			enum html_script_type type)
{
	struct html_script *nscript;
	/* add space for new script entry */
	nscript = realloc(c->scripts,
			  sizeof(struct html_script) * (c->scripts_count + 1));
	if (nscript == NULL) {
		return NULL;
	}

	c->scripts = nscript;

	/* increment script entry count */
	nscript = &c->scripts[c->scripts_count];
	c->scripts_count++;

	nscript->already_started = false;
	nscript->load_event_fired = false;
	nscript->parser_inserted = false;
	nscript->force_async = true;
	nscript->ready_exec = false;
	nscript->async = false;
	nscript->defer = false;
	nscript->module = false;

	nscript->type = type;

	/* The slot comes from realloc, so it holds whatever was in the heap.
	 * html_script_free() releases data.handle for every non-inline entry,
	 * and hlcache_handle_retrieve() leaves *result UNTOUCHED when it
	 * fails -- so a failed fetch left a garbage pointer here and the page
	 * teardown called hlcache_handle_release() on it. That is a page
	 * fault in hlcache_handle_release+0x1b (`handle->entry->content`, on
	 * an entry that was never a pointer), long after the fetch that
	 * failed, when the user navigates away. */
	nscript->data.handle = NULL;

	nscript->node = node;
	if (node != NULL) {
		dom_node_ref(node);
	}

	nscript->mimetype = dom_string_ref(mimetype); /* reference mimetype */

	return nscript;
}

/**
 * Callback for asyncronous scripts
 */
static nserror
convert_script_async_cb(hlcache_handle *script,
			  const hlcache_event *event,
			  void *pw)
{
	html_content *parent = pw;
	unsigned int i;
	struct html_script *s;

	/* Find script */
	for (i = 0, s = parent->scripts; i != parent->scripts_count; i++, s++) {
		if (s->type == HTML_SCRIPT_ASYNC && s->data.handle == script)
			break;
	}

	assert(i != parent->scripts_count);

	switch (event->type) {
	case CONTENT_MSG_LOADING:
		break;

	case CONTENT_MSG_READY:
		break;

	case CONTENT_MSG_DONE:
		NSLOG(netsurf, INFO, "script %d done '%s'", i,
		      nsurl_access(hlcache_handle_get_url(script)));
		parent->base.active--;
		NSLOG(netsurf, INFO, "%d fetches active", parent->base.active);

		if (script_fetch_failed(script)) {
			script_fetch_discard(parent, i, s, script);
		}

		break;

	case CONTENT_MSG_ERROR:
		NSLOG(netsurf, INFO, "script %s failed: %s",
		      nsurl_access(hlcache_handle_get_url(script)),
		      event->data.errordata.errormsg);

		hlcache_handle_release(script);
		s->data.handle = NULL;
		parent->base.active--;
		NSLOG(netsurf, INFO, "%d fetches active", parent->base.active);

		/* The genuine failure: tell the element, so a loader waiting
		 * on script.onerror stops waiting. */
		html_script_fire_load(parent, i, false);

		break;

	default:
		break;
	}

	/* An async script executes as soon as its fetch completes: Chrome runs
	 * it between parser scripts, and page code depends on that ordering.
	 * Gating this on conversion_begun held every async script that landed
	 * during parsing (or during the wait for other fetches) until the
	 * conversion pass -- which runs c->scripts in array order, so a
	 * dynamically-inserted script, appended last, ran after every parser
	 * script no matter when it arrived.
	 *
	 * This must come BEFORE the conversion check: if this fetch was the
	 * last active one, conversion would otherwise run its document-order
	 * pass first and the parser scripts would overtake this one again.
	 *
	 * Not with the tokeniser on the stack, though: a nested llcache
	 * catch-up can deliver this DONE from inside a running inline script,
	 * and executing a top-level script under it is a re-entrancy no real
	 * browser has. The script simply stays unstarted and a later pass (at
	 * the latest, conversion) picks it up, as it always did.
	 *
	 * UNDER SUSPICION, 2026-08-13. This is back in only to decide whether
	 * it is what aborted bing's LOAD inside __free_r on dlmalloc's own
	 * corruption trap. The mechanism to suspect: this callback is
	 * delivered from inside llcache's user notification, so page JS runs
	 * here under an outer llcache iteration frame -- the documented nested
	 * catch-up crash family. It is also NOT known to buy anything: it did
	 * change the order (`SCRIPT exec i=84` before `i=83`) but bing's
	 * AutoSuggest still did not load, which was the whole point of it. If
	 * the crash reproduces, take it out again and redo it by scheduling a
	 * 0ms callback, so the scripts run from the main loop outside any
	 * llcache frame -- which is what a real task queue does anyway. */
	if ((event->type == CONTENT_MSG_DONE || parent->conversion_begun) &&
	    !parent->parse_in_progress) {
		html_script_exec(parent, false);
	}

	/* if there are no active fetches remaining begin post parse
	 * conversion
	 */
	if (html_can_begin_conversion(parent)) {
		html_begin_conversion(parent);
	}

	return NSERROR_OK;
}

/**
 * Callback for defer scripts
 */
static nserror
convert_script_defer_cb(hlcache_handle *script,
			  const hlcache_event *event,
			  void *pw)
{
	html_content *parent = pw;
	unsigned int i;
	struct html_script *s;

	/* Find script */
	for (i = 0, s = parent->scripts; i != parent->scripts_count; i++, s++) {
		if (s->type == HTML_SCRIPT_DEFER && s->data.handle == script)
			break;
	}

	assert(i != parent->scripts_count);

	switch (event->type) {

	case CONTENT_MSG_DONE:
		NSLOG(netsurf, INFO, "script %d done '%s'", i,
		      nsurl_access(hlcache_handle_get_url(script)));
		parent->base.active--;
		NSLOG(netsurf, INFO, "%d fetches active", parent->base.active);

		if (script_fetch_failed(script)) {
			/* No module graph walk either: the imports would be
			 * read off the error page. */
			script_fetch_discard(parent, i, s, script);
			break;
		}

		if (s->module) {
			/* Now the entry point is here its imports can be
			 * read off it and fetched in turn.  This has to
			 * happen before the conversion check below, so the
			 * fetches it starts are counted and the page waits
			 * for them like any other subresource. */
			const uint8_t *data;
			size_t size;

			data = content_get_source_data(script, &size);
			html_module_graph_fetch(parent,
					hlcache_handle_get_url(script),
					data, size);
		}

		break;

	case CONTENT_MSG_ERROR:
		NSLOG(netsurf, INFO, "script %s failed: %s",
		      nsurl_access(hlcache_handle_get_url(script)),
		      event->data.errordata.errormsg);

		hlcache_handle_release(script);
		s->data.handle = NULL;
		parent->base.active--;
		NSLOG(netsurf, INFO, "%d fetches active", parent->base.active);

		/* The genuine failure: tell the element, so a loader waiting
		 * on script.onerror stops waiting. */
		html_script_fire_load(parent, i, false);

		break;

	default:
		break;
	}

	/* if there are no active fetches remaining begin post parse
	 * conversion
	 */
	if (html_can_begin_conversion(parent)) {
		html_begin_conversion(parent);
	}

	/* Conversion already under way, so nothing is going to come back
	 * here and run this script for us: handle it now, the same way the
	 * async callback does.  Without this a deferred script that lands
	 * after conversion has begun -- which needs some other fetch to be
	 * outstanding, so it never gets a conversion pass of its own -- is
	 * fetched, parsed and then silently never executed.
	 */
	else if (parent->conversion_begun) {
		return html_script_exec(parent, true);
	}

	return NSERROR_OK;
}

/**
 * Callback for syncronous scripts
 */
static nserror
convert_script_sync_cb(hlcache_handle *script,
			  const hlcache_event *event,
			  void *pw)
{
	html_content *parent = pw;
	unsigned int i;
	struct html_script *s;
	script_handler_t *script_handler;
	dom_hubbub_error err;
	unsigned int active_sync_scripts = 0;

	/* Count sync scripts which have yet to complete (other than us) */
	for (i = 0, s = parent->scripts; i != parent->scripts_count; i++, s++) {
		if (s->type == HTML_SCRIPT_SYNC &&
		    s->data.handle != script && s->already_started == false) {
			active_sync_scripts++;
		}
	}

	/* Find script */
	for (i = 0, s = parent->scripts; i != parent->scripts_count; i++, s++) {
		if (s->type == HTML_SCRIPT_SYNC && s->data.handle == script)
			break;
	}

	assert(i != parent->scripts_count);

	switch (event->type) {
	case CONTENT_MSG_DONE:
		NSLOG(netsurf, INFO, "script %d done '%s'", i,
		      nsurl_access(hlcache_handle_get_url(script)));
		parent->base.active--;
		NSLOG(netsurf, INFO, "%d fetches active", parent->base.active);

		s->already_started = true;

		if (script_fetch_failed(script)) {
			script_fetch_discard(parent, i, s, script);
		} else {
			/* attempt to execute script */
			script_handler = select_script_handler(content_get_type(s->data.handle));
			if (script_handler != NULL && parent->jsthread != NULL) {
				/* script has a handler */
				const uint8_t *data;
				size_t size;
				dom_node *saved;
				char *recoded;

				data = content_get_source_data(s->data.handle, &size );
				recoded = nsk_script_recode(parent, data, size,
							    &size);
				if (recoded != NULL)
					data = (const uint8_t *)recoded;
				saved = html_script_set_current(parent, s->node);
				script_handler(parent->jsthread, data, size,
					       nsurl_access(hlcache_handle_get_url(s->data.handle)));
				html_script_set_current(parent, saved);
				free(recoded);
			}

			/* "Execute the script element" ends by firing load at
			 * the element -- error if nothing could run it. The
			 * async and defer paths reach that through
			 * html_script_exec(); this arm runs the script itself
			 * and fired nothing at all.
			 *
			 * Which mattered far beyond parser-inserted scripts: a
			 * <script src> created from JS and appended while the
			 * document is still parsing is not parser-inserted,
			 * but c->parse_completed is false, so it is not forced
			 * async either and lands here as SYNC. It ran, and
			 * settled nothing.
			 *
			 * weather.com is the case that found it. Next 16's
			 * appBootstrap() chains `self.__next_s` and hydrates
			 * only once the chain settles:
			 *
			 *   scripts.reduce((p, [src]) => p.then(() =>
			 *       new Promise((res, rej) => {
			 *           s.onload = res; s.onerror = rej;
			 *           s.src = src; head.appendChild(s) })),
			 *     Promise.resolve()).catch(console.error)
			 *                       .then(hydrate)
			 *
			 * Its first entry is appended exactly that way. The
			 * script ran -- window.DprSdk was there -- but `load`
			 * never came, so the chain never reached its second
			 * entry and React never hydrated: JS on, every chunk
			 * run, not one error, page frozen as the SSR skeleton.
			 * Note the `catch`: an error event would have been
			 * enough. Silence is the only outcome it cannot
			 * survive.
			 *
			 * Nothing may touch `s` after this -- a handler can
			 * append more scripts and reallocate c->scripts.
			 */
			if (parent->jsthread != NULL) {
				html_script_fire_load(parent, i,
						      script_handler != NULL);
			}
		}

		/* continue parse */
		if (parent->parser != NULL && active_sync_scripts == 0) {
			/* Unpausing is not a flag flip: hubbub runs the
			 * tokeniser over everything buffered behind the
			 * script, which for a page whose <head> waits on an
			 * external sync script is the whole document --
			 * cnn.com's 416 s were spent here, not in
			 * html_process_data(). Same parser hold as there, or
			 * the MutationObserver checkpoint runs per node
			 * (see js_parse_hold() in js.h). */
			js_parse_hold(1);
			err = dom_hubbub_parser_pause(parent->parser, false);
			js_parse_hold(-1);
			js_drain_jobs(parent->jsthread);
			if (err != DOM_HUBBUB_OK) {
				NSLOG(netsurf, INFO, "unpause returned 0x%x", err);
			}
		}

		break;

	case CONTENT_MSG_ERROR:
		NSLOG(netsurf, INFO, "script %s failed: %s",
		      nsurl_access(hlcache_handle_get_url(script)),
		      event->data.errordata.errormsg);

		hlcache_handle_release(script);
		s->data.handle = NULL;
		parent->base.active--;

		NSLOG(netsurf, INFO, "%d fetches active", parent->base.active);

		s->already_started = true;

		html_script_fire_load(parent, i, false);

		/* continue parse */
		if (parent->parser != NULL && active_sync_scripts == 0) {
			/* Unpausing is not a flag flip: hubbub runs the
			 * tokeniser over everything buffered behind the
			 * script, which for a page whose <head> waits on an
			 * external sync script is the whole document --
			 * cnn.com's 416 s were spent here, not in
			 * html_process_data(). Same parser hold as there, or
			 * the MutationObserver checkpoint runs per node
			 * (see js_parse_hold() in js.h). */
			js_parse_hold(1);
			err = dom_hubbub_parser_pause(parent->parser, false);
			js_parse_hold(-1);
			js_drain_jobs(parent->jsthread);
			if (err != DOM_HUBBUB_OK) {
				NSLOG(netsurf, INFO, "unpause returned 0x%x", err);
			}
		}

		break;

	default:
		break;
	}

	/* if there are no active fetches remaining begin post parse
	 * conversion
	 */
	if (html_can_begin_conversion(parent)) {
		html_begin_conversion(parent);
	}

	return NSERROR_OK;
}

/**
 * process a script with a src tag
 */
static dom_hubbub_error
exec_src_script(html_content *c,
		dom_node *node,
		dom_string *mimetype,
		dom_string *src,
		bool is_module)
{
	nserror ns_error;
	nsurl *joined;
	hlcache_child_context child;
	struct html_script *nscript;
	bool async = false;
	bool defer = false;
	/* Set when a post-parse script asked for insertion order (see the
	 * parse_completed branch below): defer is this scheduler's ordered
	 * queue, and the defer content attribute must not be consulted -- a
	 * dynamically inserted script does not carry one. */
	bool force_defer = false;
	enum html_script_type script_type;
	hlcache_handle_callback script_cb;
	dom_hubbub_error ret = DOM_HUBBUB_OK;
	dom_exception exc; /* returned by libdom functions */

	/* src url */
	ns_error = nsurl_join(c->base_url, dom_string_data(src), &joined);
	if (ns_error != NSERROR_OK) {
		content_broadcast_error(&c->base, NSERROR_NOMEM, NULL);
		return DOM_HUBBUB_NOMEM;
	}

	NSLOG(netsurf, INFO, "script %i '%s'", c->scripts_count,
	      nsurl_access(joined));

	/* there are three ways to process the script tag at this point:
	 *
	 * Syncronously  pause the parent parse and continue after
	 *                 the script has downloaded and executed. (default)
	 * Async         Start the script downloading and execute it when it
	 *                 becomes available.
	 * Defered       Start the script downloading and execute it when
	 *                 the page has completed parsing, may be set along
	 *                 with async where it is ignored.
	 */

	/* we interpret the presence of the async and defer attribute
	 * as true and ignore its value, technically only the empty
	 * value or the attribute name itself are valid. However
	 * various browsers interpret this in various ways the most
	 * compatible approach is to be liberal and accept any
	 * value. Note setting the values to "false" still makes them true!
	 */
	exc = dom_element_has_attribute(node, corestring_dom_async, &async);
	if (exc != DOM_NO_ERR) {
		return DOM_HUBBUB_OK; /* dom error */
	}

	/* Did the page ASSIGN to this element's async IDL attribute? Only a
	 * script-created element is ever configured that way -- the parser
	 * builds elements from attributes -- so the marker doubles as "this
	 * one was inserted by script". */
	{
		void *async_set = NULL;

		if (dom_node_get_user_data(node,
			corestring_dom___ns_key_script_async_set,
			&async_set) != DOM_NO_ERR) {
			async_set = NULL;
		}

		if (c->parse_completed) {
			/* After parse completed, all scripts are essentially
			 * async -- UNLESS the page said otherwise. A script
			 * element created by script starts out "force async",
			 * and assigning to its async IDL attribute clears that
			 * flag; with the flag clear and no async attribute,
			 * the element joins the list that executes in
			 * insertion order instead of whenever its bytes
			 * arrive.
			 *
			 * `s.async = false` is how every module loader worth
			 * the name asks for that order, and ignoring it is not
			 * a nicety: the bundles arrive in whatever order the
			 * network hands them over, so a bundle runs before the
			 * one defining what it calls. accounts.google.com lost
			 * its whole sign-in UI to it (see the note on the
			 * async setter in HTMLScriptElement.bnd).
			 *
			 * DEFER is the closest thing this scheduler has to
			 * that list: html_script_exec() runs deferred scripts
			 * in document order and holds each one until the
			 * previous has arrived. There is no parse left to
			 * defer past, so "after parsing" and "as soon as
			 * possible, in order" are the same moment here. */
			if (async_set == NULL || async) {
				async = true;
			} else {
				async = false;
				force_defer = true;
			}
			defer = false;
		} else if (async_set != NULL && async == false) {
			/* The same request, made while the parser is still
			 * running. It used to be honoured only after the parse
			 * had completed, and that is not where pages make it:
			 * photopea.com's bootstrap is an inline script at the
			 * end of <body> that appends ext.js, DBS.js and pp.js
			 * with `el.async = false`, so all three were still
			 * being scheduled mid-parse and still ran in whatever
			 * order the network finished them.
			 *
			 * Two of them landed 90 ms apart, the delivery came
			 * back in the other order, and pp.js ran before the
			 * bundle defining the symbol it reads on its first
			 * line: "ReferenceError: BINDB is not defined", and a
			 * page with nothing in the body at all. The previous
			 * load had the same three scripts arrive five seconds
			 * apart and worked -- which is what an ordering bug
			 * looks like until it doesn't.
			 *
			 * A script-inserted element is not parser-inserted, so
			 * it never blocks the parse; deferring it to the end
			 * of the parse in document order is the ordered list
			 * this scheduler has. */
			force_defer = true;
		}
	}

	if (is_module) {
		/* A module script is deferred by definition: it never blocks
		 * the parser, and it runs after parsing in document order.
		 * async="" would make it run as soon as its graph is ready
		 * instead; treating that as defer too only delays it, and
		 * keeps one ordering rule to reason about.  It cannot go down
		 * the async path regardless, because that one does not wait
		 * for the import graph. */
		script_type = HTML_SCRIPT_DEFER;
		script_cb = convert_script_defer_cb;

	} else if (async) {
		/* asyncronous script */
		script_type = HTML_SCRIPT_ASYNC;
		script_cb = convert_script_async_cb;

	} else {
		if (force_defer) {
			defer = true;
		} else {
			exc = dom_element_has_attribute(node,
						corestring_dom_defer, &defer);
			if (exc != DOM_NO_ERR) {
				return DOM_HUBBUB_OK; /* dom error */
			}
		}

		if (defer) {
			/* defered script */
			script_type = HTML_SCRIPT_DEFER;
			script_cb = convert_script_defer_cb;
		} else {
			/* syncronous script */
			script_type = HTML_SCRIPT_SYNC;
			script_cb = convert_script_sync_cb;
		}
	}

	/* TEMPORARY: which queue a script landed in, and the two facts that
	 * decided it. An ordering fault shows up as a ReferenceError inside
	 * the wrong bundle, several seconds and one race later, with nothing
	 * in the log tying it back to this decision. */
	{ extern void nsk_log(const char *);
	  static int budget = 16;
	  if (budget > 0) {
		void *m = NULL;
		char b[220];

		budget--;
		if (dom_node_get_user_data(node,
			corestring_dom___ns_key_script_async_set, &m) !=
				DOM_NO_ERR) {
			m = NULL;
		}
		snprintf(b, sizeof(b),
			 "SCRIPTSCHED type=%d asyncattr=%d asyncset=%d "
			 "parsed=%d defer=%d %.90s\n",
			 (int) script_type, (int) async, m != NULL ? 1 : 0,
			 (int) c->parse_completed, (int) defer,
			 nsurl_access(joined));
		nsk_log(b);
	  } }

	nscript = html_process_new_script(c, node, mimetype, script_type);
	if (nscript == NULL) {
		nsurl_unref(joined);
		content_broadcast_error(&c->base, NSERROR_NOMEM, NULL);
		return DOM_HUBBUB_NOMEM;
	}

	nscript->module = is_module;

	/* set up child fetch encoding and quirks */
	child.charset = c->encoding;
	child.quirks = c->base.quirks;

	ns_error = hlcache_handle_retrieve(joined,
					   0,
					   content_get_url(&c->base),
					   NULL,
					   script_cb,
					   c,
					   &child,
					   CONTENT_SCRIPT,
					   &nscript->data.handle);


	nsurl_unref(joined);

	if (ns_error != NSERROR_OK) {
		/* The fetch never became active. */
		unsigned int idx = (unsigned int) (nscript - c->scripts);

		/* mark duff script fetch as already started */
		nscript->already_started = true;
		/* ...and leave nothing for html_script_free() to release:
		 * the retrieve does not write *result on failure. */
		nscript->data.handle = NULL;
		NSLOG(netsurf, INFO, "Fetch failed with error %d", ns_error);

		/* A retrieve that fails HERE fires no event of its own: the
		 * CONTENT_MSG_ERROR arms below only run for a fetch that got
		 * as far as having a handle. So the element sat there with
		 * neither `load` nor `error`, and anything awaiting it waited
		 * forever -- which is what a blocked request looks like, since
		 * the adblock check in fetch_start() answers NSERROR_NOT_FOUND
		 * precisely so the caller sees "not there".
		 *
		 * weather.com is the case that found it. Next 16's
		 * appBootstrap() chains the `__next_s` scripts and hydrates
		 * only after the chain settles:
		 *
		 *   scripts.reduce((p, [src]) => p.then(() => new Promise(
		 *       (res, rej) => { s.onload = res; s.onerror = rej;
		 *                       s.src = src; head.appendChild(s) })),
		 *     Promise.resolve()).catch(console.error).then(hydrate)
		 *
		 * Its third entry is securepubads.g.doubleclick.net/gpt.js.
		 * We blocked it, nothing settled, and React never hydrated:
		 * JS on, every chunk run, no error anywhere, page unchanged.
		 * Note the `catch` -- an error event is enough, the chain
		 * carries on to hydrate. Silence is the only outcome it
		 * cannot survive.
		 *
		 * Firing may run a handler that appends more scripts, and
		 * that reallocates c->scripts, so nscript must not be touched
		 * after this point. */
		html_script_fire_load(c, idx, false);
	} else {
		/* update base content active fetch count */
		c->base.active++;
		NSLOG(netsurf, INFO, "%d fetches active", c->base.active);

		switch (script_type) {
		case HTML_SCRIPT_SYNC:
			ret =  DOM_HUBBUB_HUBBUB_ERR | HUBBUB_PAUSED;

		case HTML_SCRIPT_ASYNC:
			break;

		case HTML_SCRIPT_DEFER:
			break;

		default:
			assert(0);
		}
	}

	return ret;
}

static dom_hubbub_error
exec_inline_script(html_content *c, dom_node *node, dom_string *mimetype,
		   bool is_module)
{
	dom_string *script;
	dom_exception exc; /* returned by libdom functions */
	struct lwc_string_s *lwcmimetype;
	script_handler_t *script_handler;
	struct html_script *nscript;

	/* does not appear to be a src so script is inline content */
	exc = dom_node_get_text_content(node, &script);
	if ((exc != DOM_NO_ERR) || (script == NULL)) {
		return DOM_HUBBUB_OK; /* no contents, skip */
	}

#ifdef _KOLIBRIOS
	/* On a page carrying the html-load SDK (a blocked vendor resource set
	 * the flag), refuse to run its obfuscated inline bootstrap. It is the
	 * srcless half of the loader -- unreachable by a domain block -- that
	 * detects the block and blanks the page. Everywhere else this costs
	 * one flag test. */
	if (c->kos_saw_antiadblock &&
	    nsk_is_antiadblock_bootstrap(dom_string_data(script),
					 dom_string_byte_length(script))) {
		extern void nsk_log(const char *);
		nsk_log("ADBLOCK defuse inline anti-adblock bootstrap\n");
		dom_string_unref(script);
		return DOM_HUBBUB_OK;
	}
#endif

	
	nscript = html_process_new_script(c, node, mimetype, HTML_SCRIPT_INLINE);
	if (nscript == NULL) {
		dom_string_unref(script);

		content_broadcast_error(&c->base, NSERROR_NOMEM, NULL);
		return DOM_HUBBUB_NOMEM;

	}

	nscript->data.string = script;
	nscript->module = is_module;

	if (is_module) {
		/* Deferred, so leave it unstarted for html_script_exec to
		 * pick up once parsing is done -- but get its imports moving
		 * now, while the rest of the document is still being parsed
		 * and the fetches can overlap with it. */
		nscript->already_started = false;

		html_module_graph_fetch(c, c->base_url,
					(const uint8_t *)dom_string_data(script),
					dom_string_byte_length(script));

		/* ...except that a module appended to a document that has
		 * ALREADY finished has no such pass coming.  The two places
		 * that drive the deferred queue are the end of conversion and
		 * the module-fetch callback, and a module with no imports at
		 * all reaches neither: nothing is fetched, so modules_pending
		 * never moves and the callback never fires.  The script sat
		 * in c->scripts unstarted for the rest of the page's life.
		 *
		 * That is the whole @vue/repl preview: the sandbox is driven
		 * by postMessage, and every step is a module script appended
		 * to a long-finished srcdoc document.  Step one is
		 * `document.body.innerHTML = '<div id="app"></div>'` with no
		 * imports whatsoever, and the proxy awaits the
		 * `window.__next__()` that script's last line calls -- so one
		 * import-less module that never ran stalled the entire chain
		 * and the PREVIEW pane stayed empty.
		 *
		 * Run the queue here only when the graph is already closed;
		 * with fetches outstanding the module callback still owns
		 * the wait, and document order with it.  A classic inline
		 * script inserted this way is executed on this same stack,
		 * so a module is no new re-entrancy -- but never with the
		 * tokeniser on it. */
		if (c->conversion_begun &&
		    c->parse_in_progress == false &&
		    html_module_graph_complete(c)) {
			{ extern void nsk_log(const char *);
			  static int budget = 20;
			  if (budget > 0) { budget--;
				nsk_log("SCRIPT modnow (inserted after parse)\n"); } }
			html_script_exec(c, true);
		}

		return DOM_HUBBUB_OK;
	}

	nscript->already_started = true;

	/* ensure script handler for content type */
	exc = dom_string_intern(mimetype, &lwcmimetype);
	if (exc != DOM_NO_ERR) {
		return DOM_HUBBUB_DOM;
	}

	script_handler = select_script_handler(content_factory_type_from_mime_type(lwcmimetype));
	lwc_string_unref(lwcmimetype);

	if (script_handler != NULL) {
		dom_node *saved;
		/* quickjs/qjs_prof.c: the bytecode cache keys an inline script
		 * by its document, since it has no URL of its own. */
		extern char nsk_jsbc_inline_origin[300];
		/* ...and names it after the document, as Firefox does. */
		extern char nsk_inline_doc_url[400];

		snprintf(nsk_jsbc_inline_origin, sizeof(nsk_jsbc_inline_origin),
			 "%s", nsurl_access(c->base_url));
		snprintf(nsk_inline_doc_url, sizeof(nsk_inline_doc_url), "%s",
			 nsurl_access(content_get_url(&c->base)));

		extern int nsk_inline_line;

		nsk_inline_line = html_inline_script_line(c,
				dom_string_data(script),
				dom_string_byte_length(script));
		saved = html_script_set_current(c, nscript->node);
		script_handler(c->jsthread,
			       (const uint8_t *)dom_string_data(script),
			       dom_string_byte_length(script),
			       "?inline script?");
		html_script_set_current(c, saved);
		nsk_inline_line = 1;
	}
	return DOM_HUBBUB_OK;
}


/**
 * The document line an inline script's text starts on, for its stack
 * lines (Firefox numbers them from the top of the page).
 *
 * Found by walking the source's `<script` tags forward from where the
 * previous inline script of this document was found, and taking the first
 * whose body starts with this script's text. The tokeniser folds CR LF to
 * LF, so the comparison skips CRs in the source. A script the document
 * did not carry -- inserted by DOM calls or document.write -- is not found
 * and keeps line 1, which is also what Firefox gives those.
 */
static int html_inline_script_line(html_content *c, const char *text,
				   size_t tlen)
{
	static const html_content *last_c = NULL;
	static size_t cursor = 0;
	static int cursor_line = 1;
	const uint8_t *src;
	size_t size, pos, i, j, want;

	if (c->parse_in_progress == false)
		return 1;
	src = content__get_source_data(&c->base, &size);
	if (src == NULL || size == 0)
		return 1;
	if (last_c != c || cursor > size) {
		last_c = c;
		cursor = 0;
		cursor_line = 1;
	}
	want = tlen < 48 ? tlen : 48;
	if (want == 0)
		return 1;
	for (pos = cursor; pos + 8 < size; pos++) {
		if (src[pos] != '<' ||
		    strncasecmp((const char *)src + pos + 1, "script", 6) != 0)
			continue;
		i = pos + 7;
		if (src[i] != '>' && src[i] != ' ' && src[i] != '\t' &&
		    src[i] != '\n' && src[i] != '\r' && src[i] != '/')
			continue;
		while (i < size && src[i] != '>')
			i++;
		if (i >= size)
			break;
		i++;
		for (j = 0; j < want && i < size; i++) {
			if (src[i] == '\r')
				continue;
			if ((unsigned char) src[i] != (unsigned char) text[j])
				break;
			j++;
		}
		if (j == want) {
			/* the line of the first byte after the tag */
			size_t k, body = pos;
			int line = cursor_line;

			while (src[body] != '>')
				body++;
			body++;
			for (k = cursor; k < body; k++)
				if (src[k] == '\n')
					line++;
			cursor = body;
			cursor_line = line;
			return line;
		}
	}
	return 1;
}

/**
 * process script node parser callback
 *
 *
 */
dom_hubbub_error
html_process_script(void *ctx, dom_node *node)
{
	html_content *c = (html_content *)ctx;
	dom_exception exc; /* returned by libdom functions */
	dom_string *src, *mimetype;
	dom_hubbub_error err = DOM_HUBBUB_OK;
	bool is_module;

	/* ensure javascript context is available */
	/* We should only ever be here if scripting was enabled for this
	 * content so it's correct to make a javascript context if there
	 * isn't one already. */
	if (c->jsthread == NULL) {
		union content_msg_data msg_data;

		msg_data.jsthread = &c->jsthread;
		content_broadcast(&c->base, CONTENT_MSG_GETTHREAD, &msg_data);
		NSLOG(netsurf, INFO, "javascript context %p ", c->jsthread);
		if (c->jsthread == NULL) {
			/* no context and it could not be created, abort */
			return DOM_HUBBUB_OK;
		}
		/* Before the first script of any kind runs: a classic script
		 * may import(), and the engine needs a loader by then. */
		html_module_bind(c);
	}

	NSLOG(netsurf, INFO, "content %p parser %p node %p", c, c->parser,
	      node);

	exc = dom_element_get_attribute(node, corestring_dom_type, &mimetype);
	if (exc != DOM_NO_ERR || mimetype == NULL) {
		mimetype = dom_string_ref(corestring_dom_text_javascript);
	}

	/* type="importmap" is not a script at all: the element's text is a
	 * JSON document telling the module resolver what a bare specifier
	 * means, and nothing executes it. Take it and stop -- letting it
	 * through would hand JSON to the JS compiler. */
	if (dom_string_byte_length(mimetype) == sizeof("importmap") - 1 &&
	    strncasecmp(dom_string_data(mimetype), "importmap",
			sizeof("importmap") - 1) == 0) {
		dom_string *text = NULL;

		dom_string_unref(mimetype);
		if (dom_node_get_text_content(node, &text) == DOM_NO_ERR &&
		    text != NULL) {
			html_import_map_take(c, dom_string_data(text),
					     dom_string_byte_length(text));
			dom_string_unref(text);
		}
		return DOM_HUBBUB_OK;
	}

	/* type="module" is not a MIME type -- it is the one non-MIME value the
	 * attribute takes, and it selects the module goal rather than a
	 * content handler.  Rewrite it to the JS type so everything
	 * downstream, which does look it up as a MIME type, still works. */
	is_module = dom_string_byte_length(mimetype) == sizeof("module") - 1 &&
		strncasecmp(dom_string_data(mimetype), "module",
			    sizeof("module") - 1) == 0;
	if (is_module) {
		dom_string_unref(mimetype);
		mimetype = dom_string_ref(corestring_dom_text_javascript);
	}

	/* `nomodule` on a CLASSIC script means "this browser runs modules, so
	 * skip me": it is half of the pair a bundler emits, the other half
	 * being the `type="module"` build of the same application. This engine
	 * runs modules (js_exec_module), so running the nomodule half as well
	 * executes the whole application twice.
	 *
	 * tv.apple.com is the shape: vite ships main~*.js as a module and
	 * main-legacy~*.js plus a 95KB polyfill bundle behind `nomodule`, and
	 * both ran -- 2.6MB compiled for 4.4s and thrown away, on top of the
	 * 1.8MB module build that is what the page actually uses. The
	 * attribute has no effect on a module script (HTML s4.12.1), so it is
	 * only ever consulted here. */
	if (is_module == false) {
		bool nomodule = false;

		if (dom_element_has_attribute((dom_element *) node,
				corestring_dom_nomodule, &nomodule) ==
					DOM_NO_ERR && nomodule) {
			{ extern void nsk_log(const char *); static int budget = 20;
			  if (budget > 0) { budget--;
				nsk_log("SCRIPT nomodule-skip\n"); } }
			dom_string_unref(mimetype);
			return DOM_HUBBUB_OK;
		}
	}

	exc = dom_element_get_attribute(node, corestring_dom_src, &src);
	if (exc != DOM_NO_ERR || src == NULL) {
		err = exec_inline_script(c, node, mimetype, is_module);
	} else {
		err = exec_src_script(c, node, mimetype, src, is_module);
		dom_string_unref(src);
	}

	dom_string_unref(mimetype);

	return err;
}

/* exported internal interface documented in html/html_internal.h */
bool html_saw_insecure_scripts(html_content *htmlc)
{
	struct html_script *s;
	unsigned int i;

	for (i = 0, s = htmlc->scripts; i != htmlc->scripts_count; i++, s++) {
		if (s->type == HTML_SCRIPT_INLINE) {
			/* Inline scripts are no less secure than their
			 * containing HTML content
			 */
			continue;
		}
		if (s->data.handle == NULL) {
			/* We've not begun loading this? */
			continue;
		}
		if (content_saw_insecure_objects(s->data.handle)) {
			return true;
		}
	}

	return false;
}

/* exported internal interface documented in html/html_internal.h */
nserror html_script_free(html_content *html)
{
	unsigned int i;

	html->current_script = NULL;

	for (i = 0; i != html->scripts_count; i++) {
		if (html->scripts[i].node != NULL) {
			dom_node_unref(html->scripts[i].node);
		}
		if (html->scripts[i].mimetype != NULL) {
			dom_string_unref(html->scripts[i].mimetype);
		}

		switch (html->scripts[i].type) {
		case HTML_SCRIPT_INLINE:
			if (html->scripts[i].data.string != NULL) {
				dom_string_unref(html->scripts[i].data.string);
			}
			break;
		case HTML_SCRIPT_SYNC:
			/* fallthrough */
		case HTML_SCRIPT_ASYNC:
			/* fallthrough */
		case HTML_SCRIPT_DEFER:
			if (html->scripts[i].data.handle != NULL) {
				hlcache_handle_release(html->scripts[i].data.handle);
			}
			break;
		}
	}
	free(html->scripts);
	/* A second pass over a freed array would re-release every handle in
	 * it; leave nothing to iterate. */
	html->scripts = NULL;
	html->scripts_count = 0;

	return NSERROR_OK;
}

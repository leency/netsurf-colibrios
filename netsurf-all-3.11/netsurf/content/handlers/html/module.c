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
 * ES module graph fetching for text/html.
 *
 * QuickJS resolves imports through a *synchronous* callback: when it links a
 * module it calls the loader and expects a compiled JSModuleDef back there and
 * then.  NetSurf fetches everything asynchronously through hlcache and has a
 * single-threaded event loop, so there is nowhere for that callback to block.
 *
 * So the fetch is hoisted out of the engine entirely.  Before a module script
 * is handed to JS at all, this file walks its import graph over the network:
 * scan a source for its specifiers, resolve each against that source's own
 * URL, fetch the ones not already known, and rescan each arrival until nothing
 * new appears.  Only then does the script run, and by that point the loader is
 * a lookup in the table below that cannot fail for a reachable module.
 *
 * That is also roughly what the HTML spec describes -- "fetch the descendants
 * of a module script" happens before evaluation -- so the ordering falls out
 * right rather than being an approximation of it.
 *
 * The scanner is a lexer, not a parser.  It has to be lexically accurate about
 * comments and literals (a specifier inside a string is not an import, and a
 * `//` inside a regex is not a comment) but it does not need to understand the
 * grammar: taking a superset of the real imports only costs an unused fetch,
 * and every real static import is a token sequence this recognises.
 *
 * Dynamic import() is reported too, flagged, but NOT prefetched.  It used to
 * be, when the specifier was a literal, because the loader is synchronous and
 * that was the only way a lazy chunk could ever load.  It no longer is: a
 * specifier the loader cannot serve -- computed, as in every router that maps
 * a route to a hashed chunk (vuejs.org's /examples/ rendered "Page Not Found"
 * before this path existed), or simply not fetched yet -- goes through
 * html_module_request() below.  The engine hands the import back to us, we
 * fetch the module and walk its graph the same way, and the import is resumed
 * once nothing is outstanding.
 *
 * Prefetching literal import() was not a harmless superset.  A Vite bundle
 * lists every chunk it could ever want in one __vite__mapDeps table, and each
 * chunk names the next: tomshardware.com's Firework carousel closed to 622
 * chunks and 4.6 MB, of which 70 were ever imported -- 71% of the page's
 * requests for nothing, and a real browser fetches none of them up front.
 * Lazy costs one round of the event loop per import() depth, which is what
 * the browsers pay too.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "utils/errors.h"
#include "utils/log.h"
#include "utils/nsurl.h"
#include "netsurf/content.h"
#include "content/content_protected.h"
#include "content/hlcache.h"
#include "javascript/js.h"

#include "html/html.h"
#include "html/private.h"

/**
 * Is this a character that can appear inside a JS identifier?
 *
 * `$` and `_` count, and so does every byte with the high bit set: this is
 * only ever used to test whether a keyword match is a whole token, and
 * treating UTF-8 continuation bytes as identifier characters keeps a name
 * like `importedé` from looking like the keyword `import`.
 */
static bool module_is_ident(uint8_t c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
		(c >= '0' && c <= '9') || c == '_' || c == '$' || c >= 0x80;
}

/**
 * Could a `/` at this point start a regular expression rather than divide?
 *
 * The lexer has to know, because `/foo\/\//` is one token and not the start of
 * a comment.  JS itself resolves this with parser context; the usual
 * approximation, used here, is to look at the last significant character.
 * After a value (identifier, literal, closing bracket) a slash is division;
 * after an operator or a statement boundary it opens a regex.
 *
 * Getting it wrong is not fatal here -- worst case a stretch of source is
 * skipped or scanned that should not have been, which can only add or drop a
 * speculative fetch -- but getting it right keeps `a / b / c` from swallowing
 * the imports that follow it.
 *
 * \param src  source text
 * \param pos  index of the `/` in question
 * \param prev last non-whitespace, non-comment byte seen, or 0 at the start
 */
static bool module_regex_allowed(const uint8_t *src, size_t pos, uint8_t prev)
{
	static const char * const kw[] = {
		"return", "typeof", "case", "in", "of", "delete", "void",
		"instanceof", "new", "do", "else", "yield", "await", "throw",
		NULL
	};
	size_t end, start;
	unsigned int i;

	if (prev == 0) {
		return true;
	}

	if (module_is_ident(prev)) {
		/* An identifier or a number ends a value, so the slash
		 * divides -- except after the keywords that are operators
		 * and happen to end in a letter: `return /re/`, `typeof
		 * /re/`, `case /re/`.
		 *
		 * This used to answer "regex" for the whole class, on the
		 * grounds that a misread division ends at the next slash
		 * nearby. In minified bundles it does not: github.com's
		 * behaviors.js has `n.limit??1/0`, and reading that as a
		 * regex swallowed 2.8 KB to the next `/`, ending mid-string.
		 * From there the lexer was out of phase, a later backtick
		 * ate the rest of the file, and none of the 27 imports at
		 * the bottom -- runtime-helpers, react-core, react-lib --
		 * were ever prefetched. */
		end = pos;
		while (end > 0 && (src[end - 1] == ' ' ||
				   src[end - 1] == '\t' ||
				   src[end - 1] == '\r' ||
				   src[end - 1] == '\n')) {
			end--;
		}
		start = end;
		while (start > 0 && module_is_ident(src[start - 1])) {
			start--;
		}
		if (start == end) {
			return false;
		}
		if (src[start] >= '0' && src[start] <= '9') {
			return false; /* a number, not a keyword */
		}
		if (start > 0 && src[start - 1] == '.') {
			return false; /* `x.return` is a property */
		}
		for (i = 0; kw[i] != NULL; i++) {
			size_t l = strlen(kw[i]);

			if (l == end - start &&
			    memcmp(src + start, kw[i], l) == 0) {
				return true;
			}
		}
		return false;
	}

	return prev != ')' && prev != ']' && prev != '}';
}

/** Cursor for the source scan. */
struct module_lexer {
	const uint8_t *src;
	size_t len;
	size_t pos;
	uint8_t prev; /**< last significant byte, for the regex heuristic */
};

/**
 * Skip whitespace and comments, leaving pos on the next significant byte.
 */
static void module_skip_space(struct module_lexer *lex)
{
	while (lex->pos < lex->len) {
		uint8_t c = lex->src[lex->pos];

		if (c == ' ' || c == '\t' || c == '\r' || c == '\n' ||
		    c == '\f' || c == '\v') {
			lex->pos++;
			continue;
		}

		if (c == '/' && lex->pos + 1 < lex->len) {
			if (lex->src[lex->pos + 1] == '/') {
				lex->pos += 2;
				while (lex->pos < lex->len &&
				       lex->src[lex->pos] != '\n') {
					lex->pos++;
				}
				continue;
			}
			if (lex->src[lex->pos + 1] == '*') {
				lex->pos += 2;
				while (lex->pos + 1 < lex->len &&
				       !(lex->src[lex->pos] == '*' &&
					 lex->src[lex->pos + 1] == '/')) {
					lex->pos++;
				}
				lex->pos = (lex->pos + 2 < lex->len) ?
					lex->pos + 2 : lex->len;
				continue;
			}
		}

		break;
	}
}

/**
 * Consume a quoted string starting at pos, returning its contents.
 *
 * Only plain single- and double-quoted strings yield a specifier: a template
 * literal specifier is not a static import, and one with an escape in it is
 * not worth unescaping for the handful of module URLs that would need it, so
 * both are consumed and reported as "not a specifier".
 *
 * \param lex lexer, positioned on the opening quote
 * \param start updated to the offset of the first content byte
 * \param slen updated to the content length in bytes
 * \return true if a usable literal was consumed
 */
static bool module_take_string(struct module_lexer *lex,
			       size_t *start, size_t *slen)
{
	uint8_t quote = lex->src[lex->pos];
	bool escaped = false;
	size_t begin;

	if (quote != '"' && quote != '\'') {
		return false;
	}

	lex->pos++;
	begin = lex->pos;

	while (lex->pos < lex->len) {
		uint8_t c = lex->src[lex->pos];

		if (c == '\\') {
			escaped = true;
			lex->pos += 2;
			continue;
		}
		if (c == quote) {
			*start = begin;
			*slen = lex->pos - begin;
			lex->pos++;
			return !escaped && *slen > 0;
		}
		if (c == '\n') {
			break; /* unterminated */
		}
		lex->pos++;
	}

	return false;
}

/** Longest regex body the scan will believe in; see module_skip_literal(). */
#define MODULE_REGEX_MAX 512

/** Deepest `${}` nesting followed inside a template literal. */
#define MODULE_LITERAL_MAX_DEPTH 16

/**
 * Consume a literal of any kind at pos: string, template literal or regex.
 *
 * Used by the main loop to step over the bodies of things that must not be
 * searched for keywords.
 *
 * \param depth recursion depth, for the literals nested in a `${}`
 */
static void module_skip_literal_depth(struct module_lexer *lex, unsigned depth)
{
	uint8_t c = lex->src[lex->pos];

	if (c == '"' || c == '\'') {
		size_t s, l;
		size_t save = lex->pos;
		if (!module_take_string(lex, &s, &l) && lex->pos == save) {
			lex->pos++; /* make progress on a malformed literal */
		}
		return;
	}

	if (c == '`') {
		/* `${}` substitutions are followed rather than skipped over
		 * blindly: they hold arbitrary expressions, and one holding a
		 * nested template ends the outer literal at the wrong
		 * backtick -- after which every quote in the file is paired
		 * up the wrong way round. */
		unsigned braces = 0;

		lex->pos++;
		while (lex->pos < lex->len) {
			uint8_t t = lex->src[lex->pos];

			if (t == '\\') {
				lex->pos += 2;
				continue;
			}

			if (braces > 0) {
				if (t == '{') {
					braces++;
				} else if (t == '}') {
					braces--;
				} else if ((t == '"' || t == '\'' ||
					    t == '`') &&
					   depth < MODULE_LITERAL_MAX_DEPTH) {
					module_skip_literal_depth(lex,
								 depth + 1);
					continue;
				}
				lex->pos++;
				continue;
			}

			if (t == '$' && lex->pos + 1 < lex->len &&
			    lex->src[lex->pos + 1] == '{') {
				braces = 1;
				lex->pos += 2;
				continue;
			}

			if (t == '`') {
				lex->pos++;
				return;
			}
			lex->pos++;
		}
		return;
	}

	/* regex: a `/` the caller has already decided is not division and not
	 * a comment.  The body ends at an unescaped `/` outside a character
	 * class -- `[/]` does not close it. */
	{
		size_t open = lex->pos;
		bool in_class = false;

		lex->pos++;
		while (lex->pos < lex->len) {
			uint8_t r = lex->src[lex->pos];

			if (r == '\\') {
				lex->pos += 2;
				continue;
			}
			if (r == '\n') {
				return; /* unterminated; resync */
			}
			if (lex->pos - open > MODULE_REGEX_MAX) {
				/* No real regex is this long. Something was
				 * misread as one -- a division the heuristic
				 * got wrong -- and running on would swallow
				 * strings, templates and the imports past
				 * them. Back out and treat it as an operator.
				 */
				lex->pos = open + 1;
				return;
			}
			if (r == '[') {
				in_class = true;
			} else if (r == ']') {
				in_class = false;
			} else if (r == '/' && !in_class) {
				lex->pos++;
				return;
			}
			lex->pos++;
		}
	}
}

static void module_skip_literal(struct module_lexer *lex)
{
	module_skip_literal_depth(lex, 0);
}

/**
 * Does the keyword `word` start at pos as a whole token?
 */
static bool module_at_keyword(struct module_lexer *lex, const char *word)
{
	size_t wlen = strlen(word);

	if (lex->pos + wlen > lex->len) {
		return false;
	}
	if (memcmp(lex->src + lex->pos, word, wlen) != 0) {
		return false;
	}
	if (lex->pos + wlen < lex->len &&
	    module_is_ident(lex->src[lex->pos + wlen])) {
		return false;
	}
	/* `obj.import` is a property, and `x.export` likewise */
	if (lex->pos > 0 && (module_is_ident(lex->src[lex->pos - 1]) ||
			     lex->src[lex->pos - 1] == '.')) {
		return false;
	}

	return true;
}

/**
 * Scan forward for the specifier string of an import/export clause.
 *
 * Called with pos just past the keyword.  The specifier is the first string
 * literal of the clause, whether it follows `from` or the keyword directly:
 * neither `import defaultExport, { a as b } from` nor `export * from` can
 * contain a string before it.  The search stops at the end of the statement so
 * that a clause with no specifier (`export { a }`, `export default ...`) does
 * not reach forward into unrelated source.
 *
 * \return true if a specifier was found, with start/slen set
 */
static bool module_find_specifier(struct module_lexer *lex,
				  size_t *start, size_t *slen)
{
	while (lex->pos < lex->len) {
		uint8_t c;

		module_skip_space(lex);
		if (lex->pos >= lex->len) {
			break;
		}

		c = lex->src[lex->pos];

		if (c == '"' || c == '\'') {
			return module_take_string(lex, start, slen);
		}

		/* statement over without one, or a body we must not enter */
		if (c == ';' || c == '`' || c == '(') {
			return false;
		}

		/* An import clause is identifiers, commas, braces, `*` and
		 * `as`/`from`.  Anything else means this was not an import
		 * statement after all -- `export default function () {}`,
		 * say -- and scanning on would be guesswork. */
		if (!module_is_ident(c) && c != ',' && c != '{' && c != '}' &&
		    c != '*' && c != '\n') {
			return false;
		}

		lex->pos++;
	}

	return false;
}

/**
 * Scan a module source and report every specifier it imports.
 *
 * \param src source text (need not be NUL terminated)
 * \param len length of src in bytes
 * \param cb called once per specifier found;  dynamic is true for the
 *           literal argument of an import() call, false for a static
 *           import/export-from
 * \param pw private data for cb
 */
static void
module_scan_imports(const uint8_t *src, size_t len,
		    void (*cb)(void *pw, const char *spec, size_t spec_len,
			       bool dynamic),
		    void *pw)
{
	struct module_lexer lex;

	lex.src = src;
	lex.len = len;
	lex.pos = 0;
	lex.prev = 0;

	while (lex.pos < lex.len) {
		size_t before = lex.pos;
		uint8_t c;
		bool found = false;
		bool dynamic = false;
		size_t start = 0, slen = 0;

		module_skip_space(&lex);
		if (lex.pos >= lex.len) {
			break;
		}

		c = lex.src[lex.pos];

		if (c == '"' || c == '\'' || c == '`' ||
		    (c == '/' && module_regex_allowed(lex.src, lex.pos,
						      lex.prev))) {
			module_skip_literal(&lex);
			lex.prev = ')'; /* a literal is a value */
			if (lex.pos <= before) {
				lex.pos = before + 1;
			}
			continue;
		}

		if (c == 'i' && module_at_keyword(&lex, "import")) {
			lex.pos += 6;
			module_skip_space(&lex);

			if (lex.pos < lex.len && lex.src[lex.pos] == '.') {
				/* import.meta */
				lex.prev = '.';
				lex.pos++;
				continue;
			}

			if (lex.pos < lex.len && lex.src[lex.pos] == '(') {
				/* dynamic import: only a literal specifier
				 * can be read off the source at all */
				dynamic = true;
				lex.pos++;
				module_skip_space(&lex);
				if (lex.pos < lex.len) {
					found = module_take_string(&lex,
								   &start,
								   &slen);
				}
			} else {
				found = module_find_specifier(&lex, &start,
							      &slen);
			}
		} else if (c == 'e' && module_at_keyword(&lex, "export")) {
			lex.pos += 6;
			module_skip_space(&lex);

			/* only `export *` and `export {...}` can re-export
			 * from another module; anything else is a local
			 * declaration whose body we must not walk into */
			if (lex.pos < lex.len && (lex.src[lex.pos] == '*' ||
						  lex.src[lex.pos] == '{')) {
				found = module_find_specifier(&lex, &start,
							      &slen);
			}
		} else {
			lex.prev = c;
			lex.pos++;
			continue;
		}

		if (found && slen > 0) {
			cb(pw, (const char *)(src + start), slen, dynamic);
		}

		lex.prev = ';';
		if (lex.pos <= before) {
			lex.pos = before + 1; /* never stall */
		}
	}
}


/* --------------------------------------------------------------------- */

static nserror module_fetch_cb(hlcache_handle *handle,
			       const hlcache_event *event, void *pw);

/**
 * Find an already-known module by URL.
 */
static struct html_module *module_find(html_content *c, nsurl *url)
{
	unsigned int i;

	for (i = 0; i < c->modules_count; i++) {
		if (nsurl_compare(c->modules[i].url, url, NSURL_COMPLETE)) {
			return &c->modules[i];
		}
	}

	return NULL;
}

/**
 * Start fetching a module, unless it is already known.
 *
 * Deduplication is what terminates the walk: a cyclic import graph revisits
 * URLs, and without this the fetch would recurse forever.
 */
static nserror module_fetch(html_content *c, nsurl *url)
{
	struct html_module *entry;
	hlcache_child_context child;
	nserror error;

	if (module_find(c, url) != NULL) {
		return NSERROR_OK;
	}

	entry = realloc(c->modules,
			sizeof(struct html_module) * (c->modules_count + 1));
	if (entry == NULL) {
		return NSERROR_NOMEM;
	}
	c->modules = entry;

	entry = &c->modules[c->modules_count];
	c->modules_count++;

	entry->url = nsurl_ref(url);
	entry->handle = NULL;
	entry->scanned = false;

	child.charset = c->encoding;
	child.quirks = c->base.quirks;

	NSLOG(netsurf, INFO, "module fetch '%s'", nsurl_access(url));

	error = hlcache_handle_retrieve(url, 0, content_get_url(&c->base),
					NULL, module_fetch_cb, c, &child,
					CONTENT_SCRIPT, &entry->handle);
	if (error != NSERROR_OK) {
		/* The entry stays, marked scanned, so the graph is still
		 * considered closed and the import fails at link time with a
		 * missing module rather than hanging the page. */
		entry->handle = NULL;
		entry->scanned = true;
		NSLOG(netsurf, INFO, "module fetch failed with error %d",
		      error);
		{ extern void nsk_log(const char *); static int budget = 20;
		  if (budget > 0) { char b[200]; budget--;
			snprintf(b, sizeof(b), "MODFETCH err=%d %.140s\n",
				 (int) error, nsurl_access(url));
			nsk_log(b); } }
		return NSERROR_OK;
	}

	c->modules_pending++;
	c->base.active++;

	return NSERROR_OK;
}

/** Context for the scan callback: which module's imports are being resolved. */
struct module_scan_ctx {
	html_content *c;
	nsurl *base;
};

/* ---- import maps -------------------------------------------------------
 *
 * `<script type="importmap">` is the only thing that gives a BARE specifier
 * -- `@rhds/elements/rh-button/rh-button.js`, `react` -- a meaning. Without
 * one the scan below skips them (they would join into a sibling path that is
 * certain to 404) and the engine's loader raises "could not load module".
 * redhat.com is a page that needs exactly this: its lazy footer loader is
 * literally called lazy-load-esmodule.bare-imports.js, and its map is one
 * prefix:
 *
 *   {"imports":{"@rhds/elements/":
 *               "/modules/contrib/red_hat_shared_libs/dist/rhds-elements/4.2.1/"}}
 *
 * Only `imports` is honoured. `scopes` would need the map applied per
 * IMPORTING module rather than per document, and nothing in the wild has
 * needed it here yet -- a page that ships one gets the top-level mapping,
 * which is the same answer for every specifier its scopes do not override.
 */

/** Ceiling on map entries: a real map has single digits of them, and this is
 * parsed straight out of the document. */
#define HTML_IMPORT_MAP_MAX 256

/**
 * Read one JSON string literal, unescaping it.
 *
 * \param src   the whole text
 * \param len   its length
 * \param pos   in/out: index of the opening quote, left after the closing one
 * \return a malloc()ed NUL-terminated string, or NULL
 */
static char *import_map_string(const char *src, size_t len, size_t *pos)
{
	size_t i = *pos;
	char *out;
	size_t n = 0;

	if (i >= len || src[i] != '"') {
		return NULL;
	}
	i++;

	/* The unescaped form is never longer than the escaped one, \uXXXX
	 * included: four hex digits become at most three UTF-8 bytes. */
	out = malloc(len - i + 1);
	if (out == NULL) {
		return NULL;
	}

	while (i < len && src[i] != '"') {
		if (src[i] != '\\') {
			out[n++] = src[i++];
			continue;
		}
		if (++i >= len) {
			break;
		}
		switch (src[i]) {
		case 'n': out[n++] = '\n'; i++; break;
		case 't': out[n++] = '\t'; i++; break;
		case 'r': out[n++] = '\r'; i++; break;
		case 'b': out[n++] = '\b'; i++; break;
		case 'f': out[n++] = '\f'; i++; break;
		case 'u': {
			unsigned long cp = 0;
			int k;

			i++;
			for (k = 0; k < 4 && i < len; k++, i++) {
				char c = src[i];
				cp <<= 4;
				if (c >= '0' && c <= '9') {
					cp |= (unsigned long) (c - '0');
				} else if (c >= 'a' && c <= 'f') {
					cp |= (unsigned long) (c - 'a' + 10);
				} else if (c >= 'A' && c <= 'F') {
					cp |= (unsigned long) (c - 'A' + 10);
				} else {
					free(out);
					return NULL;
				}
			}
			if (cp < 0x80) {
				out[n++] = (char) cp;
			} else if (cp < 0x800) {
				out[n++] = (char) (0xC0 | (cp >> 6));
				out[n++] = (char) (0x80 | (cp & 0x3F));
			} else {
				out[n++] = (char) (0xE0 | (cp >> 12));
				out[n++] = (char) (0x80 | ((cp >> 6) & 0x3F));
				out[n++] = (char) (0x80 | (cp & 0x3F));
			}
			break;
		}
		default:
			/* \" \\ \/ and anything else stand for themselves. */
			out[n++] = src[i++];
			break;
		}
	}

	if (i >= len) {		/* unterminated */
		free(out);
		return NULL;
	}

	out[n] = '\0';
	*pos = i + 1;		/* past the closing quote */
	return out;
}

static void import_map_skip_space(const char *src, size_t len, size_t *pos)
{
	while (*pos < len && (src[*pos] == ' ' || src[*pos] == '\t' ||
			      src[*pos] == '\n' || src[*pos] == '\r')) {
		(*pos)++;
	}
}

/**
 * Find the `imports` object and return the index just past its '{'.
 *
 * Deliberately literal rather than a JSON parse: the only thing wanted out of
 * the document is one flat string->string object, and the shapes that could
 * fool a scan for `"imports"` followed by a colon and a brace are not import
 * maps.
 */
static bool import_map_find_imports(const char *src, size_t len, size_t *pos)
{
	static const char key[] = "\"imports\"";
	size_t i;

	for (i = 0; i + sizeof(key) - 1 <= len; i++) {
		if (memcmp(src + i, key, sizeof(key) - 1) != 0) {
			continue;
		}
		i += sizeof(key) - 1;
		import_map_skip_space(src, len, &i);
		if (i >= len || src[i] != ':') {
			continue;
		}
		i++;
		import_map_skip_space(src, len, &i);
		if (i >= len || src[i] != '{') {
			continue;
		}
		*pos = i + 1;
		return true;
	}
	return false;
}

/* exported interface documented in html/private.h */
nserror html_import_map_take(html_content *c, const char *json, size_t len)
{
	size_t pos = 0;
	struct html_import_map_entry *grown;

	if (c == NULL || json == NULL || len == 0) {
		return NSERROR_OK;
	}

	/* "The first import map is the one that counts": a second one is
	 * ignored rather than merged, and so is one that arrives after an
	 * import has already been resolved -- which here means after the
	 * first module fetch, since that is when specifiers are first
	 * rewritten. */
	if (c->import_map_seen) {
		NSLOG(netsurf, INFO, "ignoring a second import map");
		return NSERROR_OK;
	}
	c->import_map_seen = true;

	if (!import_map_find_imports(json, len, &pos)) {
		NSLOG(netsurf, INFO, "import map has no `imports`");
		return NSERROR_OK;
	}

	while (pos < len) {
		char *key, *value;

		import_map_skip_space(json, len, &pos);
		if (pos < len && json[pos] == '}') {
			break;
		}

		key = import_map_string(json, len, &pos);
		if (key == NULL) {
			break;
		}
		import_map_skip_space(json, len, &pos);
		if (pos >= len || json[pos] != ':') {
			free(key);
			break;
		}
		pos++;
		import_map_skip_space(json, len, &pos);
		value = import_map_string(json, len, &pos);
		if (value == NULL) {
			/* A non-string value is legal JSON and means "no
			 * mapping" in a map; skip the pair rather than
			 * abandoning the rest. */
			free(key);
			break;
		}

		if (c->import_map_count >= HTML_IMPORT_MAP_MAX ||
		    key[0] == '\0') {
			free(key);
			free(value);
		} else {
			grown = realloc(c->import_map,
					(c->import_map_count + 1) *
					sizeof(*grown));
			if (grown == NULL) {
				free(key);
				free(value);
				return NSERROR_NOMEM;
			}
			c->import_map = grown;
			c->import_map[c->import_map_count].key = key;
			c->import_map[c->import_map_count].value = value;
			c->import_map_count++;
		}

		import_map_skip_space(json, len, &pos);
		if (pos < len && json[pos] == ',') {
			pos++;
			continue;
		}
		break;
	}

	{
		extern void nsk_log(const char *);
		char b[96];

		snprintf(b, sizeof(b), "IMPORTMAP entries=%u\n",
			 c->import_map_count);
		nsk_log(b);
	}
	NSLOG(netsurf, INFO, "import map: %u entries", c->import_map_count);

	return NSERROR_OK;
}

/* exported interface documented in html/private.h */
char *html_import_map_for_js(void *pw, const char *specifier)
{
	/* pw is the importing document, the same private data the module
	 * source callback is given -- so this answers with the map of
	 * whichever document is resolving, not of whichever one installed the
	 * callback. That matters when a same-origin frame shares the heap. */
	return html_import_map_resolve((html_content *) pw, specifier);
}

/**
 * Make an import map address absolute, against the map's own base URL.
 *
 * An address in an import map is resolved against the base URL of the MAP --
 * the document's, for the inline `<script type=importmap>` every page uses --
 * and not against whichever module happens to be importing. Returning the raw
 * `./mods/@codemirror-view.js` let the caller join it onto the importer
 * instead, so a module that already lived in `mods/` asked for
 * `try/mods/mods/@codemirror-view.js` and the whole graph failed to load
 * (codemirror.net/try, 2026-09-04). Answering with an absolute URL makes the
 * join the callers do a no-op, which is what leaves them all correct.
 *
 * Takes ownership of \a addr and returns a string the caller frees; on any
 * failure \a addr comes straight back, which is no worse than before.
 */
static char *import_map_absolute(html_content *c, char *addr)
{
	nsurl *joined = NULL;
	char *out;

	if (addr == NULL || c->base_url == NULL) {
		return addr;
	}
	if (nsurl_join(c->base_url, addr, &joined) != NSERROR_OK) {
		return addr;
	}
	out = strdup(nsurl_access(joined));
	nsurl_unref(joined);
	if (out == NULL) {
		return addr;
	}
	free(addr);

	return out;
}

/* exported interface documented in html/private.h */
char *html_import_map_resolve(html_content *c, const char *specifier)
{
	const struct html_import_map_entry *best = NULL;
	size_t best_len = 0;
	size_t spec_len;
	unsigned int i;

	if (c == NULL || c->import_map_count == 0 || specifier == NULL) {
		return NULL;
	}
	spec_len = strlen(specifier);

	for (i = 0; i < c->import_map_count; i++) {
		const struct html_import_map_entry *e = &c->import_map[i];
		size_t klen = strlen(e->key);

		if (e->key[klen - 1] != '/') {
			/* An exact key matches the whole specifier only. */
			if (klen == spec_len &&
			    memcmp(e->key, specifier, klen) == 0) {
				return import_map_absolute(c,
						strdup(e->value));
			}
			continue;
		}
		/* A prefix key: the longest one that matches wins, which is
		 * what makes `@scope/` and `@scope/pkg/` able to coexist. */
		if (klen <= spec_len && klen > best_len &&
		    memcmp(e->key, specifier, klen) == 0) {
			best = e;
			best_len = klen;
		}
	}

	if (best == NULL) {
		return NULL;
	}

	{
		size_t vlen = strlen(best->value);
		size_t tail = spec_len - best_len;
		char *out = malloc(vlen + tail + 1);

		if (out == NULL) {
			return NULL;
		}
		memcpy(out, best->value, vlen);
		memcpy(out + vlen, specifier + best_len, tail);
		out[vlen + tail] = '\0';
		return import_map_absolute(c, out);
	}
}

static void module_scan_cb(void *pw, const char *spec, size_t spec_len,
			   bool dynamic)
{
	struct module_scan_ctx *ctx = pw;
	char *specifier;
	nsurl *joined;
	nserror error;

	/* A lazy chunk loads when the page asks for it, through
	 * html_module_request(); see the file comment for why fetching it
	 * here instead is not free. */
	if (dynamic) {
		NSLOG(netsurf, DEEPDEBUG, "deferring dynamic import '%.*s'",
		      (int)spec_len, spec);
		return;
	}

	specifier = malloc(spec_len + 1);
	if (specifier == NULL) {
		return;
	}
	memcpy(specifier, spec, spec_len);
	specifier[spec_len] = '\0';

	/* The document's import map gets first refusal: it is the only thing
	 * that can give a bare specifier a meaning, and it may rewrite a
	 * relative one too. */
	{
		char *mapped = html_import_map_resolve(ctx->c, specifier);

		if (mapped != NULL) {
			free(specifier);
			specifier = mapped;
		}
	}

	/* Bare specifiers ("react") have no meaning on the web without an
	 * import map, and nsurl_join would turn them into a sibling path that
	 * is certain to 404.  Skip them so the graph closes and the error the
	 * page sees is the real one. */
	if (specifier[0] != '.' && specifier[0] != '/' &&
	    strstr(specifier, "://") == NULL) {
		NSLOG(netsurf, INFO, "ignoring bare module specifier '%s'",
		      specifier);
		free(specifier);
		return;
	}

	error = nsurl_join(ctx->base, specifier, &joined);
	free(specifier);
	if (error != NSERROR_OK) {
		return;
	}

	module_fetch(ctx->c, joined);
	nsurl_unref(joined);
}

/**
 * Walk a source's imports and fetch the ones not already known.
 */
static void
module_walk(html_content *c, nsurl *base, const uint8_t *src, size_t len)
{
	struct module_scan_ctx ctx;

	if (src == NULL || len == 0) {
		return;
	}

	ctx.c = c;
	ctx.base = base;

	module_scan_imports(src, len, module_scan_cb, &ctx);
}

/**
 * Tell everyone waiting on a dynamic import that the graph has closed.
 *
 * The list is taken first: a waiter runs JS, and that JS can import again,
 * which would otherwise mutate the list underneath this loop.  A fetch it
 * starts simply puts a fresh waiter on the now-empty list.
 */
static void module_waiters_signal(html_content *c)
{
	struct html_module_waiter *list = c->module_waiters;

	c->module_waiters = NULL;

	while (list != NULL) {
		struct html_module_waiter *w = list;

		list = w->next;
		w->cb(w->pw);
		free(w);
	}
}

static nserror
module_fetch_cb(hlcache_handle *handle, const hlcache_event *event, void *pw)
{
	html_content *c = pw;
	struct html_module *entry = NULL;
	unsigned int i;

	for (i = 0; i < c->modules_count; i++) {
		if (c->modules[i].handle == handle) {
			entry = &c->modules[i];
			break;
		}
	}

	if (entry == NULL) {
		return NSERROR_OK;
	}

	switch (event->type) {
	case CONTENT_MSG_DONE:
	{
		const uint8_t *data;
		size_t size;

		c->base.active--;
		c->modules_pending--;

		/* Recurse into what just arrived.  This is the step that
		 * closes the graph: the fetches it starts bump the pending
		 * count again before it can reach zero below, so "nothing
		 * pending" really does mean the whole graph is in. */
		if (entry->scanned == false) {
			entry->scanned = true;
			data = content_get_source_data(handle, &size);
			module_walk(c, entry->url, data, size);
		}
		break;
	}

	case CONTENT_MSG_ERROR:
		NSLOG(netsurf, INFO, "module %s failed: %s",
		      nsurl_access(entry->url),
		      event->data.errordata.errormsg);

		hlcache_handle_release(handle);
		entry->handle = NULL;
		entry->scanned = true;
		c->base.active--;
		c->modules_pending--;
		break;

	default:
		return NSERROR_OK;
	}

	/* A dynamic import is waiting on the whole graph, not on one file:
	 * the module it asked for may have pulled in static imports of its
	 * own, and the loader has to be able to answer for all of them at
	 * once. */
	if (c->modules_pending == 0 && c->module_waiters != NULL) {
		module_waiters_signal(c);
	}

	/* The module scripts waiting on this graph are ordinary deferred
	 * scripts, so hand back to the same two places that drive those. */
	if (html_can_begin_conversion(c)) {
		html_begin_conversion(c);
	} else if (c->conversion_begun) {
		return html_script_exec(c, true);
	}

	return NSERROR_OK;
}


/* exported interface documented in html/private.h */
nserror
html_module_graph_fetch(html_content *c, nsurl *base,
			const uint8_t *src, size_t len)
{
	module_walk(c, base, src, len);

	return NSERROR_OK;
}

/* exported interface documented in html/private.h */
bool html_module_graph_complete(html_content *c)
{
	return c->modules_pending == 0;
}

/* exported interface documented in html/private.h */
bool
html_module_request(void *pw, const char *url,
		    void (*ready)(void *ready_pw), void *ready_pw)
{
	html_content *c = pw;
	struct html_module_waiter *waiter;
	nsurl *nsurl;

	if (nsurl_create(url, &nsurl) != NSERROR_OK) {
		/* Nothing fetchable: let the import fail at the loader, which
		 * names the specifier in the error. */
		return false;
	}

	module_fetch(c, nsurl);
	nsurl_unref(nsurl);

	if (c->modules_pending == 0) {
		/* Already here, or unfetchable. Either way there is nothing to
		 * wait for and the import can go ahead this turn. */
		return false;
	}

	/* One waiter per (callback, pw), not one per import.
	 *
	 * The JS side registers the SAME pair for every dynamic import it
	 * parks, and its callback walks the whole parked list in one go -- so
	 * a duplicate adds nothing and costs plenty: module_waiters_signal()
	 * calls it once per waiter, and the callback re-parks anything whose
	 * source is not in yet, charging that import a wait each time. A page
	 * that fires ten import()s at once (tomshardware's Firework carousel
	 * fires ten) burned the whole eight-wait budget on a single graph
	 * closure that way, and the ninth call resumed an import whose chunk
	 * was still in flight -- "could not load module" for source that was
	 * merely late. html_module_cancel() already treats waiters as
	 * interchangeable by pw, so collapsing them here is the same view. */
	for (waiter = c->module_waiters; waiter != NULL; waiter = waiter->next) {
		if (waiter->cb == ready && waiter->pw == ready_pw) {
			return true;
		}
	}

	waiter = malloc(sizeof(*waiter));
	if (waiter == NULL) {
		return false;
	}

	waiter->cb = ready;
	waiter->pw = ready_pw;
	waiter->next = c->module_waiters;
	c->module_waiters = waiter;

	return true;
}

/* exported interface documented in html/private.h */
void html_module_cancel(void *pw, void *ready_pw)
{
	html_content *c = pw;
	struct html_module_waiter **prev = &c->module_waiters;

	while (*prev != NULL) {
		struct html_module_waiter *w = *prev;

		if (w->pw == ready_pw) {
			*prev = w->next;
			free(w);
			continue;
		}
		prev = &w->next;
	}
}

/* exported interface documented in html/private.h */
const uint8_t *
html_module_source(void *pw, const char *url, size_t *len_out)
{
	html_content *c = pw;
	unsigned int i;

	for (i = 0; i < c->modules_count; i++) {
		struct html_module *entry = &c->modules[i];

		if (entry->handle == NULL) {
			continue;
		}
		if (strcmp(nsurl_access(entry->url), url) != 0) {
			continue;
		}
		if (content_get_status(entry->handle) != CONTENT_STATUS_DONE) {
			continue;
		}

		return content_get_source_data(entry->handle, len_out);
	}

	*len_out = 0;
	return NULL;
}

/* exported interface documented in html/private.h */
void html_module_bind(html_content *c)
{
	if (c == NULL || c->jsthread == NULL) {
		return;
	}

	js_module_set_map(c->jsthread, html_import_map_for_js);
	js_module_set_hooks(c->jsthread, html_module_source,
			    html_module_request, html_module_cancel, c,
			    (c->base_url != NULL) ?
				    nsurl_access(c->base_url) : NULL);
}

/* exported interface documented in html/private.h */
nserror html_module_free(html_content *c)
{
	unsigned int i;

	/* Dropped rather than signalled: the JS thread these belong to is
	 * destroyed before this runs (html_destroy), and it drops its own
	 * side through html_module_cancel() as it goes. */
	while (c->module_waiters != NULL) {
		struct html_module_waiter *w = c->module_waiters;

		c->module_waiters = w->next;
		free(w);
	}

	for (i = 0; i < c->modules_count; i++) {
		if (c->modules[i].handle != NULL) {
			hlcache_handle_release(c->modules[i].handle);
		}
		if (c->modules[i].url != NULL) {
			nsurl_unref(c->modules[i].url);
		}
	}

	free(c->modules);
	c->modules = NULL;
	c->modules_count = 0;
	c->modules_pending = 0;

	for (i = 0; i < c->import_map_count; i++) {
		free(c->import_map[i].key);
		free(c->import_map[i].value);
	}
	free(c->import_map);
	c->import_map = NULL;
	c->import_map_count = 0;

	return NSERROR_OK;
}

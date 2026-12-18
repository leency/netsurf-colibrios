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



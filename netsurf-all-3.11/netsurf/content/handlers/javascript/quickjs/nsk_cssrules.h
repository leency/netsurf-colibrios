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
 * Top-level rule scanner for the CSSOM bindings.
 *
 * Shared by CSSStyleSheet (insertRule/deleteRule, which need a rule's byte
 * range) and CSSRuleList (which counts them on every access, because the list
 * is specified to be live). nsgenbind emits one translation unit per
 * interface, so a helper two of them need lives in a header both prologues
 * include rather than in either .bnd.
 */

#ifndef NETSURF_QUICKJS_NSK_CSSRULES_H
#define NETSURF_QUICKJS_NSK_CSSRULES_H

#include <ctype.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include <dom/dom.h>

#include "javascript/quickjs/qjs.h"

/* The sheet's burst model, when one is live (defined in CSSStyleSheet.bnd).
 *
 * Between a CSSOM edit and the scheduled flush that folds it into the
 * <style> text, the model -- not the text -- is the sheet. Every reader
 * below asks it first, so that a read mid-burst neither sees stale text nor
 * forces the text current. The latter is what the cssRules getter used to
 * do, and emotion's speedy path reads cssRules before EVERY insert:
 * `sheet.insertRule(rule, sheet.cssRules.length)`. On nytimes.com that was
 * 776 inserts, each rewriting the whole sheet text and recompiling it --
 * `CSSSTYLESHEET.cssRules (get) calls=776 ms=120260` -- 120 s of a 141 s
 * main-bundle evaluation that the runaway watchdog then killed (2026-09-06).
 *
 * \param node   The <style> element
 * \param idx    Rule wanted, or any value >= the count for the count alone
 * \param len    Updated with the rule's byte length when one is returned
 * \param count  Updated with the model's rule count, or (unsigned)-1 when
 *               the node has no live model and the text is the sheet
 * \return the rule text (owned by the model, valid until the next edit), or
 *         NULL
 */
extern const char *nsk_cssom_model_rule(struct dom_node *node,
		unsigned int idx, size_t *len, unsigned int *count);

/**
 * Replace one rule in the live model, if there is one.
 *
 * \return true if the model took the edit (and the flush is armed); false
 *         when the node has no live model, so the caller edits the text
 */
extern bool nsk_cssom_model_rule_set(struct dom_node *node, unsigned int idx,
		const char *s, size_t len);

/* Open the burst model of the sheet on \a node (CSSStyleSheet.bnd), so that
 * a rule edit made through a rule handle -- CSSGroupingRule.insertRule --
 * lands in the model and is folded into the text once per burst, instead
 * of rewriting the whole <style> text synchronously per call. */
extern bool nsk_cssom_model_open(JSContext *ctx, struct dom_node *node);

/* Sheet-level insertRule/deleteRule at \a at moved every later rule by
 * \a delta (+1 / -1): re-aim every live rule handle on \a node
 * (CSSRule.bnd). A deleted rule's own handle is retired. */
extern void nsk_cssrule_shift(struct dom_node *node, unsigned int at,
		int delta);

/**
 * Walk the top level of a stylesheet's text and count its rules, optionally
 * reporting the byte range of the `want`th one.
 *
 * Rules are brace-balanced; a block-less at-rule (@import ..., @charset ...)
 * ends at its semicolon. Strings and comments are skipped so a brace inside
 * content:"{" or a commented-out block does not throw the depth off.
 *
 * \param s       Stylesheet text
 * \param len     Length of \a s in bytes
 * \param want    Index of the rule to report, or (unsigned)-1 to only count
 * \param rstart  Updated with the wanted rule's first byte, may be NULL
 * \param rend    Updated with the byte after the wanted rule
 * \param rec     When not NULL, every rule's [start, end) is appended to it
 * \return the number of rules
 */
struct kos_css_ranges {
	size_t *v;		/* 2 entries per rule: start, end */
	unsigned int n;
	unsigned int cap;
	bool oom;
};

static void kos_css_ranges_push(struct kos_css_ranges *r, size_t b, size_t e)
{
	if (r->n == r->cap) {
		unsigned int ncap = r->cap ? r->cap * 2 : 256;
		size_t *nv = realloc(r->v, (size_t) ncap * 2 * sizeof(size_t));

		if (nv == NULL) {
			r->oom = true;
			return;
		}
		r->v = nv;
		r->cap = ncap;
	}
	r->v[r->n * 2] = b;
	r->v[r->n * 2 + 1] = e;
	r->n++;
}

static unsigned int
kos_css_scan_rules_rec(const char *s, size_t len, unsigned int want,
		       size_t *rstart, size_t *rend, struct kos_css_ranges *rec)
{
	unsigned int n = 0;
	size_t i = 0, begin = 0;
	int depth = 0;
	bool inrule = false;
	char quote = 0;

	if (s == NULL)
		return 0;

	while (i < len) {
		char c = s[i];

		if (quote != 0) {
			if (c == '\\' && i + 1 < len)
				i++;
			else if (c == quote)
				quote = 0;
			i++;
			continue;
		}

		if (c == '"' || c == '\'') {
			quote = c;
			i++;
			continue;
		}

		if (c == '/' && i + 1 < len && s[i + 1] == '*') {
			i += 2;
			while (i + 1 < len && !(s[i] == '*' && s[i + 1] == '/'))
				i++;
			i = (i + 2 > len) ? len : i + 2;
			continue;
		}

		if (!inrule) {
			if (isspace((unsigned char)c) || c == ';') {
				i++;
				continue;
			}
			/* Rule starts here; do not advance -- c is rule
			 * content and wants examining by the tests below. */
			inrule = true;
			begin = i;
			continue;
		}

		if (c == '{') {
			depth++;
			i++;
			continue;
		}

		if (c == '}') {
			i++;
			if (--depth <= 0) {
				depth = 0;
				if (n == want && rstart != NULL) {
					*rstart = begin;
					*rend = i;
				}
				if (rec != NULL)
					kos_css_ranges_push(rec, begin, i);
				n++;
				inrule = false;
			}
			continue;
		}

		if (c == ';' && depth == 0) {
			i++;
			if (n == want && rstart != NULL) {
				*rstart = begin;
				*rend = i;
			}
			if (rec != NULL)
				kos_css_ranges_push(rec, begin, i);
			n++;
			inrule = false;
			continue;
		}

		i++;
	}

	/* An unterminated trailing rule still counts -- the parser makes what
	 * it can of it, and dropping it here would desync the indices
	 * insertRule() hands back. */
	if (inrule) {
		if (n == want && rstart != NULL) {
			*rstart = begin;
			*rend = len;
		}
		if (rec != NULL)
			kos_css_ranges_push(rec, begin, len);
		n++;
	}

	return n;
}

static unsigned int
kos_css_scan_rules(const char *s, size_t len, unsigned int want,
		   size_t *rstart, size_t *rend)
{
	return kos_css_scan_rules_rec(s, len, want, rstart, rend, NULL);
}

/* The rule ranges of the sheet on \a node, cached (CSSStyleSheet.bnd).
 *
 * Every rule accessor used to join the <style>'s text children and scan
 * the join from byte 0 up to its rule: O(sheet) per `rule.cssText`, and a
 * script that reads every rule of a sheet -- rrweb's snapshot, which is
 * how Sentry Replay serialises the CSSOM -- O(sheet^2). daily.bandcamp.com
 * read 11091 rules that way: cssText 21171 calls 30 s, selectorText 11091
 * calls 18 s, cssRules 22 calls 16 s (2026-09-11).
 *
 * The cache is keyed on the node and on the identity of every text child's
 * data string (dom_string is immutable, and a ref is held on each, so a
 * pointer that matches is the same text). Any edit -- the burst flush,
 * insertRule on the text path, a page rewriting the element -- replaces
 * those strings and misses.
 *
 * \param node    The <style> element
 * \param txt     Updated with a reference to the joined text (caller unrefs)
 * \param ranges  Updated with 2 * n offsets into it: start, end per rule
 * \param n       Updated with the rule count
 * 
eturn false when the text could not be joined or the scan ran out of
 *         memory -- the caller falls back to the direct scan
 */
extern bool nsk_cssom_ranges(struct dom_node *node, dom_string **txt,
		const size_t **ranges, unsigned int *n);

/* ---- the same scan, fed one text node at a time ------------------------
 *
 * kos_css_rule_count() used to take dom_node_get_text_content() of the
 * <style> and scan that. The scan is linear, but the text is a fresh
 * concatenation of every text child on every call -- and a CSS-in-JS
 * runtime in its non-speedy mode appends one text node per rule, so a sheet
 * of two thousand rules is two thousand children copied end to end for
 * each `sheet.cssRules.length`. coursera.org read it 315 times for 25 s of
 * a 45 s callback, nytimes.com the same shape before it (2026-09-06).
 *
 * Feeding the children in turn needs the scanner to carry its state across
 * chunk edges, which the two-character tokens (comment open and close, a
 * backslash escape) make the only subtle part: a `/` ending one chunk is held
 * until the next chunk says whether it opened a comment. Rule byte ranges
 * are not produced here -- those need the joined text and go through
 * kos_css_scan_rules() as before; this is the count alone. */
struct kos_css_count_state {
	char quote;		/* inside a string: the quote to close it */
	bool esc;		/* ...and the next char is escaped */
	bool comment;		/* inside a comment */
	bool star;		/* ...and the last char was `*` */
	bool slash;		/* a `/` outside quote/comment is pending */
	bool inrule;
	int depth;
	unsigned int n;
};

static void kos_css_count_char(struct kos_css_count_state *st, char c)
{
	/* Before the rule-start test, as in the joined scan: a string at
	 * the top level does not open a rule by itself. */
	if (c == '"' || c == '\'') {
		st->quote = c;
		return;
	}
	if (!st->inrule) {
		if (isspace((unsigned char)c) || c == ';')
			return;
		st->inrule = true;
	}
	if (c == '{') {
		st->depth++;
	} else if (c == '}') {
		if (--st->depth <= 0) {
			st->depth = 0;
			st->n++;
			st->inrule = false;
		}
	} else if (c == ';' && st->depth == 0) {
		st->n++;
		st->inrule = false;
	}
}

static void kos_css_count_feed(struct kos_css_count_state *st,
			       const char *s, size_t len)
{
	size_t i;

	for (i = 0; i < len; i++) {
		char c = s[i];

		if (st->comment) {
			if (st->star && c == '/')
				st->comment = false;
			st->star = (c == '*');
			continue;
		}
		if (st->quote != 0) {
			if (st->esc)
				st->esc = false;
			else if (c == '\\')
				st->esc = true;
			else if (c == st->quote)
				st->quote = 0;
			continue;
		}
		if (st->slash) {
			st->slash = false;
			if (c == '*') {
				st->comment = true;
				st->star = false;
				continue;
			}
			kos_css_count_char(st, '/');
		}
		if (c == '/') {
			st->slash = true;
			continue;
		}
		kos_css_count_char(st, c);
	}
}

static unsigned int kos_css_count_finish(struct kos_css_count_state *st)
{
	if (st->slash) {
		st->slash = false;
		kos_css_count_char(st, '/');
	}
	/* An unterminated trailing rule still counts: see the joined scan. */
	if (st->inrule)
		st->n++;
	return st->n;
}

/* Feed every text descendant of \a node, in document order, which is the
 * order dom_node_get_text_content() joins them in. */
static void kos_css_count_node(struct kos_css_count_state *st,
			       struct dom_node *node)
{
	dom_node *child = NULL, *next = NULL;

	if (dom_node_get_first_child(node, &child) != DOM_NO_ERR)
		return;

	while (child != NULL) {
		dom_node_type type;

		if (dom_node_get_node_type(child, &type) == DOM_NO_ERR) {
			if (type == DOM_TEXT_NODE ||
			    type == DOM_CDATA_SECTION_NODE) {
				dom_string *data = NULL;

				if (dom_characterdata_get_data(child, &data) ==
						DOM_NO_ERR && data != NULL) {
					kos_css_count_feed(st,
						dom_string_data(data),
						dom_string_byte_length(data));
					dom_string_unref(data);
				}
			} else if (type == DOM_ELEMENT_NODE) {
				kos_css_count_node(st, child);
			}
		}

		if (dom_node_get_next_sibling(child, &next) != DOM_NO_ERR)
			next = NULL;
		dom_node_unref(child);
		child = next;
		next = NULL;
	}
}

/**
 * Count the rules in the stylesheet a <style> element carries.
 *
 * \param node  The <style> element, may be NULL
 * \return the number of top-level rules in its text
 */
static unsigned int kos_css_rule_count(struct dom_node *node)
{
	dom_string *txt = NULL;
	unsigned int n = 0;
	size_t mlen;

	if (node == NULL)
		return 0;

	/* Mid-burst the model is the sheet, and it knows its count. */
	(void) nsk_cssom_model_rule(node, (unsigned int) -1, &mlen, &n);
	if (n != (unsigned int) -1)
		return n;
	/* The cached ranges know the count; a miss rebuilds them, which the
	 * cssRules read that follows would do anyway. */
	{
		dom_string *ct = NULL;
		const size_t *rg = NULL;

		if (nsk_cssom_ranges(node, &ct, &rg, &n)) {
			dom_string_unref(ct);
			return n;
		}
	}
	/* Otherwise the text, child by child: see kos_css_count_feed(). */
	{
		struct kos_css_count_state st;

		memset(&st, 0, sizeof(st));
		kos_css_count_node(&st, node);
		n = kos_css_count_finish(&st);
	}
	(void) txt;

	return n;
}

/**
 * Fetch the text of one top-level rule.
 *
 * The returned string is the whole sheet, still owned by the caller to unref;
 * the rule is the half-open byte range [*rs, *re) within it.  Handing back the
 * sheet rather than a copy is deliberate -- CSSRule is index-backed and every
 * accessor does this, so a copy per property read would be an allocation for
 * each `rule.selectorText`.
 *
 * \param node  The <style> element, may be NULL
 * \param idx   Index of the rule wanted
 * \param txt   Updated with a reference to the sheet text
 * \param rs    Updated with the rule's first byte
 * \param re    Updated with the byte after the rule
 * \return true if the rule exists
 */
static bool kos_css_rule_range(struct dom_node *node, unsigned int idx,
			       dom_string **txt, size_t *rs, size_t *re)
{
	dom_string *s = NULL;
	const char *mr;
	size_t mlen = 0;
	unsigned int mcount = (unsigned int) -1;

	*txt = NULL;
	*rs = *re = 0;

	if (node == NULL)
		return false;

	/* Mid-burst: the rule comes out of the model, as a string of its
	 * own. A copy per read, but only while a burst is open -- and the
	 * alternative was folding the whole sheet into the text first. */
	mr = nsk_cssom_model_rule(node, idx, &mlen, &mcount);
	if (mcount != (unsigned int) -1) {
		if (mr == NULL ||
		    dom_string_create((const uint8_t *) mr, mlen, &s) !=
				DOM_NO_ERR)
			return false;
		*txt = s;
		*rs = 0;
		*re = mlen;
		return true;
	}

	{
		const size_t *rg = NULL;
		unsigned int n = 0;

		if (nsk_cssom_ranges(node, &s, &rg, &n)) {
			if (idx >= n) {
				dom_string_unref(s);
				return false;
			}
			*txt = s;
			*rs = rg[idx * 2];
			*re = rg[idx * 2 + 1];
			return true;
		}
	}

	if (dom_node_get_text_content(node, &s) != DOM_NO_ERR || s == NULL)
		return false;

	if (kos_css_scan_rules(dom_string_data(s), dom_string_byte_length(s),
			       idx, rs, re) <= idx) {
		dom_string_unref(s);
		return false;
	}

	*txt = s;
	return true;
}

/**
 * The `type` an author reads off a rule. The legacy constants stop at
 * FONT_FEATURE_VALUES_RULE (14); a rule kind newer than them -- here the
 * @font-palette-values rule, kind 19 -- reports 0 (CSSOM section 6.4.1),
 * which is what Chrome and Firefox answer. The kind itself stays the key
 * to the prototype the rule object gets.
 */
static unsigned short kos_css_rule_type_public(unsigned short kind)
{
	return kind > 14 ? 0 : kind;
}

/**
 * Classify a rule from its text, as the CSSRule.type constants.
 *
 * The sheet is text here rather than a parsed libcss object, so this reads the
 * at-keyword the same way the CSS grammar does: everything that is not an
 * at-rule is a style rule.
 *
 * \param s    Rule text
 * \param len  Length of \a s
 * \return one of the CSSRule.*_RULE constants
 */
static unsigned short kos_css_rule_type(const char *s, size_t len)
{
	static const struct {
		const char *kw;
		size_t kwlen;
		unsigned short type;
	} atrules[] = {
		{ "charset",	7,  2 },
		{ "import",	6,  3 },
		{ "media",	5,  4 },
		{ "font-face",	9,  5 },
		{ "page",	4,  6 },
		{ "keyframes",	9,  7 },
		{ "namespace",	9, 10 },
		{ "counter-style", 13, 11 },
		{ "supports",	8, 12 },
		{ "font-feature-values", 19, 14 },
		{ "font-palette-values", 19, 19 },
	};
	size_t i = 0, j;

	while (i < len && isspace((unsigned char)s[i]))
		i++;

	if (i >= len || s[i] != '@')
		return 1; /* STYLE_RULE */
	i++;

	/* A vendor prefix names the same kind of rule: @-webkit-keyframes is
	 * a keyframes rule, and a script switching on the type must not have
	 * to know which prefixes exist. */
	if (i < len && s[i] == '-') {
		size_t k = i + 1;

		while (k < len && s[k] != '-')
			k++;
		if (k < len)
			i = k + 1;
	}

	for (j = 0; j < sizeof(atrules) / sizeof(atrules[0]); j++) {
		size_t n = atrules[j].kwlen;

		if (len - i < n || strncasecmp(s + i, atrules[j].kw, n) != 0)
			continue;

		/* The keyword has to end here rather than merely start:
		 * @import and @importantly are different at-rules. */
		if (len - i == n)
			return atrules[j].type;

		{
			char after = s[i + n];

			if (isspace((unsigned char)after) || after == '{' ||
			    after == '(' || after == ';' || after == '"' ||
			    after == '\'')
				return atrules[j].type;
		}
	}

	/* An at-rule this port does not know is still an at-rule, and
	 * reporting STYLE_RULE for it would have a caller try to read a
	 * selector off it.  0 is "not one of the known kinds". */
	return 0;
}

/**
 * Length of a rule's prelude -- the selector, or an at-rule's parameters.
 *
 * \param s    Rule text
 * \param len  Length of \a s
 * \return the number of bytes before the block, trailing space removed
 */
static size_t kos_css_rule_prelude(const char *s, size_t len)
{
	size_t n = 0;

	while (n < len && s[n] != '{' && s[n] != ';')
		n++;

	while (n > 0 && isspace((unsigned char)s[n - 1]))
		n--;

	return n;
}

/**
 * Body of a rule -- what is between its braces.
 *
 * \param s    Rule text
 * \param len  Length of \a s
 * \param off  Updated with the offset of the first byte inside the block
 * \return the length of the block contents, 0 when the rule has no block
 */
static size_t kos_css_rule_body(const char *s, size_t len, size_t *off)
{
	size_t open = 0, close;

	*off = 0;

	while (open < len && s[open] != '{')
		open++;
	if (open >= len)
		return 0;

	close = len;
	while (close > open + 1 && s[close - 1] != '}')
		close--;
	if (close <= open + 1)
		return 0;

	*off = open + 1;
	return (close - 1) - (open + 1);
}

/**
 * Replace one top-level rule's text in a <style> element.
 *
 * Writing the element's text is what schedules the re-parse -- it fires
 * DOMSubtreeModified, which html_css_update_style() debounces -- so a CSSOM
 * edit repaints without the caller doing anything else.
 *
 * \param node  The <style> element
 * \param idx   Index of the rule to replace
 * \param s     Replacement text
 * \param len   Length of \a s
 */
static void kos_css_rule_set(struct dom_node *node, unsigned int idx,
			     const char *s, size_t len)
{
	dom_string *old = NULL, *ns = NULL;
	size_t rs = 0, re = 0, olen;
	const char *odata;
	char *buf;

	/* Mid-burst the edit goes into the model, and the flush that is
	 * already armed folds it in with the rest. Writing the text here
	 * would fold a STALE sheet over the burst's inserts. */
	if (nsk_cssom_model_rule_set(node, idx, s, len))
		return;

	if (!kos_css_rule_range(node, idx, &old, &rs, &re))
		return;

	odata = dom_string_data(old);
	olen = dom_string_byte_length(old);

	buf = malloc(olen - (re - rs) + len + 1);
	if (buf != NULL) {
		memcpy(buf, odata, rs);
		memcpy(buf + rs, s, len);
		memcpy(buf + rs + len, odata + re, olen - re);

		if (dom_string_create((const uint8_t *)buf,
				      olen - (re - rs) + len, &ns) ==
				DOM_NO_ERR) {
			dom_node_set_text_content(node, ns);
			dom_string_unref(ns);
		}
		free(buf);
	}

	dom_string_unref(old);
}

/**
 * The parameters of an at-rule: its prelude with the at-keyword removed.
 *
 * `@media screen and (min-width: 40em) {` gives back
 * `screen and (min-width: 40em)`, which is what CSSMediaRule.media reports
 * and what @import, @namespace and friends all want a slice of too.
 *
 * \param s    Rule text
 * \param len  Length of \a s
 * \param off  Updated with the offset of the first parameter byte
 * \return the length of the parameters
 */
static size_t kos_css_at_params(const char *s, size_t len, size_t *off)
{
	size_t n = kos_css_rule_prelude(s, len);
	size_t i = 0;

	while (i < n && isspace((unsigned char)s[i]))
		i++;
	if (i < n && s[i] == '@') {
		i++;
		while (i < n && !isspace((unsigned char)s[i]) &&
		       s[i] != '(' && s[i] != '"' && s[i] != '\'')
			i++;
	}
	while (i < n && isspace((unsigned char)s[i]))
		i++;

	*off = i;
	return n - i;
}

/**
 * Strip a `url(...)` wrapper and any quotes from a value.
 *
 * @import writes its target four ways -- url("x"), url('x'), url(x) and a
 * bare "x" -- and CSSImportRule.href is specified to report the URL itself,
 * without any of that.
 *
 * \param s    Value text, updated to point at the URL
 * \param len  Length of \a s, updated to the URL's length
 */
static void kos_css_unwrap_url(const char **s, size_t *len)
{
	const char *p = *s;
	size_t n = *len;

	if (n > 4 && strncasecmp(p, "url(", 4) == 0) {
		p += 4;
		n -= 4;
		while (n > 0 && p[n - 1] != ')')
			n--;
		if (n > 0)
			n--; /* the ')' itself */
	}

	while (n > 0 && isspace((unsigned char)*p)) { p++; n--; }
	while (n > 0 && isspace((unsigned char)p[n - 1])) { n--; }

	if (n >= 2 && (*p == '"' || *p == '\'') && p[n - 1] == *p) {
		p++;
		n -= 2;
	}

	*s = p;
	*len = n;
}

/**
 * The CSSRule object, of the subclass its text says, for rule \a idx of the
 * sheet on \a node (a new object per call, as the rules were before).
 */
static JSValue kos_css_rule_object(JSContext *ctx, struct dom_node *node,
				   unsigned int idx)
{
	dom_string *txt = NULL;
	size_t rs = 0, re = 0;
	unsigned short type = 0;

	if (kos_css_rule_range(node, idx, &txt, &rs, &re)) {
		type = kos_css_rule_type(dom_string_data(txt) + rs, re - rs);
		dom_string_unref(txt);
	}

	switch (type) {
	case 1:  return nsq_css_style_rule___new(ctx, node, idx);
	case 3:  return nsq_css_import_rule___new(ctx, node, idx);
	case 4:  return nsq_css_media_rule___new(ctx, node, idx);
	case 5:  return nsq_css_font_face_rule___new(ctx, node, idx);
	case 6:  return nsq_css_page_rule___new(ctx, node, idx);
	case 9:  return nsq_css_margin_rule___new(ctx, node, idx);
	case 10: return nsq_css_namespace_rule___new(ctx, node, idx);
	case 11: return nsq_css_counter_style_rule___new(ctx, node, idx);
	case 12: return nsq_css_supports_rule___new(ctx, node, idx);
	case 14: return nsq_css_font_feature_values_rule___new(ctx, node, idx);
	case 19: return nsq_css_font_palette_values_rule___new(ctx, node, idx);
	default: return nsq_css_rule___new(ctx, node, idx);
	}
}

/* Is a rule object handed out earlier still the right KIND for the rule now
 * at its index? Rewriting the <style>'s text (textContent, innerHTML) swaps
 * the rules under the list without telling it, and the cached object went on
 * answering as what it was built for: css3test rewrites one <style> per
 * probe, so its `@page { }` came back a CSSStyleRule. */
static bool kos_css_rule_object_fits(JSValueConst obj, struct dom_node *node,
				     unsigned int idx)
{
	static const struct { unsigned short type; int klass; } leaf[] = {
		{ 1, NSQ_CLASS_CSS_STYLE_RULE },
		{ 3, NSQ_CLASS_CSS_IMPORT_RULE },
		{ 4, NSQ_CLASS_CSS_MEDIA_RULE },
		{ 5, NSQ_CLASS_CSS_FONT_FACE_RULE },
		{ 6, NSQ_CLASS_CSS_PAGE_RULE },
		{ 9, NSQ_CLASS_CSS_MARGIN_RULE },
		{ 10, NSQ_CLASS_CSS_NAMESPACE_RULE },
		{ 11, NSQ_CLASS_CSS_COUNTER_STYLE_RULE },
		{ 12, NSQ_CLASS_CSS_SUPPORTS_RULE },
		{ 14, NSQ_CLASS_CSS_FONT_FEATURE_VALUES_RULE },
		{ 19, NSQ_CLASS_CSS_FONT_PALETTE_VALUES_RULE },
	};
	dom_string *txt = NULL;
	size_t rs = 0, re = 0, i;
	unsigned short type = 0;
	bool any = false;

	if (kos_css_rule_range(node, idx, &txt, &rs, &re)) {
		type = kos_css_rule_type(dom_string_data(txt) + rs, re - rs);
		dom_string_unref(txt);
	}

	for (i = 0; i < sizeof(leaf) / sizeof(leaf[0]); i++) {
		bool is = nsq_unwrap(obj, leaf[i].klass) != NULL;

		if (leaf[i].type == type)
			return is;
		any = any || is;
	}
	/* a plain CSSRule: right only if the object is no leaf kind */
	return !any;
}

/* -------------------------------------------------------------------- */
/* Descriptors of an at-rule's block, by name, off the rule's text.
 *
 * @font-face, @counter-style and @font-palette-values carry descriptor
 * blocks that look like declaration blocks; the CSSOM exposes them as
 * attributes (CSSCounterStyleRule.symbols) or through a style declaration
 * (CSSFontFaceRule.style). These read and rewrite one descriptor in the
 * body between the braces, honouring strings and parentheses so a `;`
 * inside url() or a quoted symbol does not end a declaration early.
 */

/* One declaration of a block: name and value, both trimmed. */
struct kos_css_desc {
	const char *name;
	size_t namelen;
	const char *value;
	size_t valuelen;
	const char *start;	/* where the declaration begins */
	const char *end;	/* one past its ';' (or the block's end) */
};

static const char *kos_css_desc_skip_ws(const char *p, const char *end)
{
	while (p < end && isspace((unsigned char) *p))
		p++;
	return p;
}

/* Advance over a string or a bracketed group starting at *p. */
static const char *kos_css_desc_skip_nested(const char *p, const char *end)
{
	char q = *p;

	if (q == '"' || q == '\'') {
		p++;
		while (p < end && *p != q) {
			if (*p == '\\' && p + 1 < end)
				p++;
			p++;
		}
		return p < end ? p + 1 : end;
	}
	if (q == '(' || q == '[' || q == '{') {
		char close = (q == '(') ? ')' : (q == '[') ? ']' : '}';
		int depth = 0;

		while (p < end) {
			if (*p == '"' || *p == '\'') {
				p = kos_css_desc_skip_nested(p, end);
				continue;
			}
			if (*p == q)
				depth++;
			else if (*p == close && --depth == 0)
				return p + 1;
			p++;
		}
		return end;
	}
	return p + 1;
}

/* The next declaration in [*pos, end). */
static bool kos_css_desc_next(const char **pos, const char *end,
			      struct kos_css_desc *d)
{
	const char *p = kos_css_desc_skip_ws(*pos, end);
	const char *colon = NULL, *semi = NULL, *q;

	while (p < end && *p == ';')
		p = kos_css_desc_skip_ws(p + 1, end);
	if (p >= end)
		return false;

	d->start = p;
	for (q = p; q < end; ) {
		if (*q == '"' || *q == '\'' || *q == '(' || *q == '[' ||
		    *q == '{') {
			q = kos_css_desc_skip_nested(q, end);
			continue;
		}
		if (*q == ':' && colon == NULL)
			colon = q;
		if (*q == ';') {
			semi = q;
			break;
		}
		q++;
	}
	d->end = (semi != NULL) ? semi + 1 : end;
	*pos = d->end;

	if (colon == NULL) {
		/* Not a declaration; skip it. */
		return kos_css_desc_next(pos, end, d);
	}

	d->name = p;
	d->namelen = colon - p;
	while (d->namelen > 0 && isspace((unsigned char) d->name[d->namelen - 1]))
		d->namelen--;
	d->value = kos_css_desc_skip_ws(colon + 1, (semi != NULL) ? semi : end);
	d->valuelen = ((semi != NULL) ? semi : end) - d->value;
	while (d->valuelen > 0 &&
	       isspace((unsigned char) d->value[d->valuelen - 1]))
		d->valuelen--;

	return true;
}

/**
 * Copy the value of descriptor `name` in rule `idx` into `out`.
 *
 * \return true if the descriptor is present
 */
/* CSSOM serialisation of a style rule: `sel { name: value; name: value; }`
 * -- the exact spacing Chrome and Firefox produce, which is what a script
 * reading cssText back is written against.
 *
 * The rule used to come back as the raw source text, and stitches (WPDS,
 * washingtonpost.com) decides whether a server-rendered sheet is its own by
 * `rules[i].cssText.slice(14, -1)` on the `--sxs{--sxs:0 t-xxx}` marker
 * rule -- fourteen characters being the length of `--sxs { --sxs:`. On the
 * raw text the slice landed inside the hash, the group name came out as
 * garbage, the sheet was passed over, and the runtime built a NEW <style>
 * and re-rendered every rule it had ever emitted into it: 623 KB in one
 * element, reparsed per burst, with the cascade order of the SSR sheet
 * lost (its `border:none` overrides landed before the rules they were
 * meant to beat, hence bordered pills around the top-nav links).
 *
 * Only a flat style rule is rewritten: an at-rule or a rule with a nested
 * block is returned as NULL and the caller uses the raw text. The result
 * is malloc'd. */
static char *kos_css_rule_csstext(const char *s, size_t len, size_t *outlen)
{
	size_t plen, off, blen, used = 0, i;
	const char *body, *end, *pos, *p;
	struct kos_css_desc d;
	char quote = 0;
	char *out;

	if (kos_css_rule_type(s, len) != 1)
		return NULL;

	plen = kos_css_rule_prelude(s, len);
	blen = kos_css_rule_body(s, len, &off);
	if (off == 0)
		return NULL;	/* no block */
	body = s + off;
	end = body + blen;

	/* A nested block (CSS nesting, or a broken rule) is left alone. */
	for (p = body; p < end; p++) {
		if (quote != 0) {
			if (*p == '\\' && p + 1 < end)
				p++;
			else if (*p == quote)
				quote = 0;
			continue;
		}
		if (*p == '"' || *p == '\'')
			quote = *p;
		else if (*p == '{')
			return NULL;
	}

	/* `a:b;` (4) becomes `a: b; ` (6); nothing grows faster. */
	out = malloc(len * 2 + 8);
	if (out == NULL)
		return NULL;

	i = 0;
	while (i < plen && isspace((unsigned char) s[i]))
		i++;
	memcpy(out, s + i, plen - i);
	used = plen - i;
	out[used++] = ' ';
	out[used++] = '{';
	out[used++] = ' ';

	pos = body;
	while (kos_css_desc_next(&pos, end, &d)) {
		size_t k;

		if (d.namelen == 0)
			continue;
		/* Property names serialise lower-case; a custom property
		 * keeps its spelling. */
		for (k = 0; k < d.namelen; k++) {
			char c = d.name[k];

			out[used++] = (d.namelen >= 2 && d.name[0] == '-' &&
					d.name[1] == '-') ? c :
					(char) tolower((unsigned char) c);
		}
		out[used++] = ':';
		out[used++] = ' ';
		memcpy(out + used, d.value, d.valuelen);
		used += d.valuelen;
		out[used++] = ';';
		out[used++] = ' ';
	}
	out[used++] = '}';
	out[used] = '\0';

	*outlen = used;
	return out;
}

static bool kos_css_rule_descriptor(struct dom_node *node, unsigned int idx,
				    const char *name, char *out, size_t outlen)
{
	dom_string *txt = NULL;
	size_t rs = 0, re = 0, off = 0, blen;
	const char *body, *pos, *end;
	struct kos_css_desc d;
	size_t nlen = strlen(name);
	bool found = false;

	out[0] = '\0';
	if (!kos_css_rule_range(node, idx, &txt, &rs, &re))
		return false;

	blen = kos_css_rule_body(dom_string_data(txt) + rs, re - rs, &off);
	body = dom_string_data(txt) + rs + off;
	pos = body;
	end = body + blen;

	while (kos_css_desc_next(&pos, end, &d)) {
		if (d.namelen == nlen && strncasecmp(d.name, name, nlen) == 0) {
			size_t n = d.valuelen < outlen - 1 ? d.valuelen :
					outlen - 1;

			memcpy(out, d.value, n);
			out[n] = '\0';
			found = true;
			/* The last declaration of a name wins, as in a
			 * style block. */
		}
	}

	dom_string_unref(txt);
	return found;
}

/**
 * Set descriptor `name` of rule `idx` to `value`, replacing an existing
 * declaration in place or appending one; an empty value removes it.
 */
static void kos_css_rule_descriptor_set(struct dom_node *node,
					unsigned int idx, const char *name,
					const char *value)
{
	dom_string *txt = NULL;
	size_t rs = 0, re = 0, off = 0, blen, rlen, vlen, nlen;
	const char *rule, *body, *pos, *end;
	struct kos_css_desc d;
	const char *hit_start = NULL, *hit_end = NULL;
	char *buf;
	size_t used = 0;

	if (!kos_css_rule_range(node, idx, &txt, &rs, &re))
		return;

	rule = dom_string_data(txt) + rs;
	rlen = re - rs;
	blen = kos_css_rule_body(rule, rlen, &off);
	if (blen == 0 && off == 0) {
		/* No block at all ("@font-face;"): nothing to rewrite. */
		dom_string_unref(txt);
		return;
	}
	body = rule + off;
	pos = body;
	end = body + blen;
	nlen = strlen(name);
	vlen = strlen(value);

	while (kos_css_desc_next(&pos, end, &d)) {
		if (d.namelen == nlen && strncasecmp(d.name, name, nlen) == 0) {
			hit_start = d.start;
			hit_end = d.end;
		}
	}

	buf = malloc(rlen + nlen + vlen + 8);
	if (buf == NULL) {
		dom_string_unref(txt);
		return;
	}

	if (hit_start != NULL) {
		memcpy(buf, rule, hit_start - rule);
		used = hit_start - rule;
		if (vlen > 0) {
			used += sprintf(buf + used, "%s: %s;", name, value);
		}
		memcpy(buf + used, hit_end, (rule + rlen) - hit_end);
		used += (rule + rlen) - hit_end;
	} else {
		if (vlen == 0) {
			free(buf);
			dom_string_unref(txt);
			return;
		}
		/* Append before the closing brace. */
		memcpy(buf, rule, (body + blen) - rule);
		used = (body + blen) - rule;
		used += sprintf(buf + used, " %s: %s; ", name, value);
		memcpy(buf + used, body + blen, (rule + rlen) - (body + blen));
		used += (rule + rlen) - (body + blen);
	}

	dom_string_unref(txt);
	kos_css_rule_set(node, idx, buf, used);
	free(buf);
}

/**
 * Copy the at-rule's prelude parameters (after the keyword) into `out`.
 */
static void kos_css_rule_params_copy(struct dom_node *node, unsigned int idx,
				     char *out, size_t outlen)
{
	dom_string *txt = NULL;
	size_t rs = 0, re = 0, off = 0, len = 0;

	out[0] = '\0';
	if (!kos_css_rule_range(node, idx, &txt, &rs, &re))
		return;

	len = kos_css_at_params(dom_string_data(txt) + rs, re - rs, &off);
	if (len > outlen - 1)
		len = outlen - 1;
	memcpy(out, dom_string_data(txt) + rs + off, len);
	out[len] = '\0';
	dom_string_unref(txt);
}

/**
 * Replace the at-rule's prelude parameters with `params`.
 */
static void kos_css_rule_params_set(struct dom_node *node, unsigned int idx,
				    const char *params)
{
	dom_string *txt = NULL;
	size_t rs = 0, re = 0, off = 0, len = 0, plen = strlen(params);
	const char *rule;
	char *buf;
	size_t used;

	if (!kos_css_rule_range(node, idx, &txt, &rs, &re))
		return;

	rule = dom_string_data(txt) + rs;
	len = kos_css_at_params(rule, re - rs, &off);

	buf = malloc((re - rs) + plen + 2);
	if (buf != NULL) {
		memcpy(buf, rule, off);
		used = off;
		if (len == 0 && plen > 0)
			buf[used++] = ' ';
		memcpy(buf + used, params, plen);
		used += plen;
		memcpy(buf + used, rule + off + len, (re - rs) - (off + len));
		used += (re - rs) - (off + len);
		dom_string_unref(txt);
		kos_css_rule_set(node, idx, buf, used);
		free(buf);
		return;
	}

	dom_string_unref(txt);
}

#ifndef KOS_CSS_MEDIA_LIST
#define KOS_CSS_MEDIA_LIST
/* A MediaList stand-in: mediaText, length and [0]. */
static inline JSValue kos_css_media_list(JSContext *ctx, const char *text, size_t len)
{
	JSValue o = JS_NewObject(ctx);

	if (JS_IsException(o))
		return o;
	JS_SetPropertyStr(ctx, o, "mediaText", JS_NewStringLen(ctx, text, len));
	JS_SetPropertyStr(ctx, o, "length", JS_NewInt32(ctx, len > 0 ? 1 : 0));
	if (len > 0)
		JS_SetPropertyUint32(ctx, o, 0, JS_NewStringLen(ctx, text, len));
	return o;
}
#endif

#endif

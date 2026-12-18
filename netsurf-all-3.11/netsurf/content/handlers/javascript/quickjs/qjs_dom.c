/*
 * Copyright 2026 NetSurf ColibriOS port
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * Released under the terms of the MIT License,
 *         http://www.opensource.org/licenses/mit-license
 */

/**
 * \file
 * DOM helpers the bindings share (see qjs_dom.h). Was the netsurf.bnd
 * prologue, which nsgenbind copied into every generated file.
 */

#include <string.h>
#include <stdlib.h>
#include <nsutils/time.h>

#include <dom/dom.h>
#include <dom/bindings/hubbub/parser.h>

#include "utils/corestrings.h"
#include "utils/log.h"
#include "html/form_internal.h"
#include "html/private.h"
#include "html/popover.h"
#include "html/shadow.h"

#include "javascript/quickjs/qjs_dom.h"
#include "javascript/quickjs/nsk_forms.h"
#include "quickjs/private.h"
#include "quickjs/prototype.h"

/* ---- ColibriOS minimal querySelector(All) --------------------------------
 * A small, dependency-free CSS selector matcher covering the selectors real
 * pages use in hand-written scripts: type, #id, .class (compound, e.g.
 * div#x.a.b), [attr] with the =, ~=, ^=, $=, *= and |= operators, the
 * universal *, descendant combinators ("#dots .dot") and comma-separated
 * selector lists.
 * the child ('>'), adjacent sibling ('+') and general sibling ('~')
 * combinators. Of the pseudo-classes :not(<simple list>), :scope
 * and the form-state ones (:disabled, :enabled, :checked, :indeterminate)
 * are understood; any other one makes its compound match nothing.
 * querySelectorAll returns a plain JS array (scripts use length/[i]/forEach).
 */
#define NSK_QSA_MAXCOMP  8
#define NSK_QSA_MAXGROUP 8
#define NSK_QSA_MAXCLASS 8
#define NSK_QSA_MAXATTR  4
/* :nth-child(...) tests per compound. Two is enough for :only-child (a
 * first-child and a last-child test); four leaves room for the shapes a
 * script actually writes. */
#define NSK_QSA_MAXNTH   4
#define NSK_QSA_NTH_CHILD      0
#define NSK_QSA_NTH_LAST_CHILD 1
#define NSK_QSA_NTH_TYPE       2
#define NSK_QSA_NTH_LAST_TYPE  3
/* Room for one class name, id or attribute name.
 *
 * 48 was not enough, and the way it failed was silent: a longer name was
 * TRUNCATED and then matched -- and interned -- as the truncation, so the
 * selector quietly named an element that does not exist. Generated class
 * names blow past 48 routinely. tomshardware.com's Firework carousel tags
 * each tile `scrollTo_<widget uuid>_<video id>` (52 characters) and its
 * "next" arrow finds the tile to scroll to with `querySelector('.' + that)`:
 * the query answered null, the arrow scrolled the strip to offset 0, and
 * the Quick Takes videos never advanced.
 *
 * Class names also reach the element through the interned lwc_string, which
 * is now made from the name AS PARSED and so is right whatever this is; the
 * inline copy is the fallback for a failed intern, and for ids and attribute
 * names it is the only copy there is. */
#define NSK_QSA_NAMELEN  128

typedef struct {
	char tag[32];			/* empty => any */
	char id[NSK_QSA_NAMELEN];	/* empty => none */
	char cls[NSK_QSA_MAXCLASS][NSK_QSA_NAMELEN];
	int  n_cls;
	char attr[NSK_QSA_MAXATTR][NSK_QSA_NAMELEN];	 /* attribute name */
	/* 512: attribute selectors carry full URLs. At the old 96 a live
	 * bbc.com chunk URL (~121 bytes) was silently TRUNCATED, so
	 * [src="url"] matched nothing while [src^="url?"] matched every
	 * script sharing the 95-byte CDN prefix -- 54 of them. Turbopack's
	 * chunk loader read that as "chunk already on the page", hooked a
	 * long-dead script and waited forever: hydration never finished and
	 * bbc.com kept its SSR skeleton. */
	char aval[NSK_QSA_MAXATTR][512]; /* expected value */
	bool aval_set[NSK_QSA_MAXATTR];	 /* false => presence test only */
	bool aval_over[NSK_QSA_MAXATTR]; /* value overflowed: match nothing */
	char aop[NSK_QSA_MAXATTR];	 /* '=', '~', '^', '$', '*' or '|' */
	/* attr[] as a dom_string, made once at parse time: the match used
	 * to dom_string_create() the name for EVERY element of the walk,
	 * and Optimizely's `[data-uri*="/container/"]` on cnn.com walked
	 * ~10k nodes a call. NULL if creation failed (matched the slow way). */
	dom_string *attr_ds[NSK_QSA_MAXATTR];
	bool aneg[NSK_QSA_MAXATTR];	 /* test came from :not([...]) */
	int  n_attr;
	/* :not(...) with non-attribute arguments. Each entry is one negated
	 * simple test; a compound argument (":not(.a.b)") is flattened into
	 * independent negations, which is stricter than the spec for that
	 * rare shape but exact for the common list form ":not(.a, .b)". */
	char neg_tag[2][32];		 int n_neg_tag;
	char neg_id[2][NSK_QSA_NAMELEN]; int n_neg_id;
	char neg_cls[NSK_QSA_MAXCLASS][NSK_QSA_NAMELEN]; int n_neg_cls;
	/* The class names above, interned, so a compound can ask the
	 * element's class bloom (dom_element_has_class) instead of fetching
	 * the class attribute and scanning it word by word. NULL when the
	 * intern failed; the string test still answers then. Released by
	 * nsk_qsa_free_list(). */
	lwc_string *cls_lwc[NSK_QSA_MAXCLASS];
	lwc_string *neg_cls_lwc[NSK_QSA_MAXCLASS];
	/* An unsupported pseudo-class was seen: the compound matches nothing,
	 * the same answer the old parser gave by gluing ":hover" onto the tag
	 * name -- but without corrupting the rest of the compound. meta.com
	 * died on the difference: its ServerJS payload consumer selects
	 * "script[data-sjs]:not([data-processed])", got zero elements, and
	 * silently never defined the config modules the whole page hangs
	 * from. */
	bool never;
	/* ":scope" -- the element the query was rooted at. jQuery emits it on
	 * every `$(el).find("> .child")`: when the engine reports :scope
	 * support it rewrites the leading combinator as ":scope > .child"
	 * rather than tagging the context with a temporary id. Treating it as
	 * an unknown pseudo-class made every such find() come back empty,
	 * which is how Gitea's "Add File" menu died -- its aria wrapper does
	 * `$el.find("> .menu")[0].classList.add(...)` and threw on undefined.
	 *
	 * Only the anchoring sense is implemented: the compound matches the
	 * scope element and nothing else. A bare qsa(":scope") still returns
	 * empty, because the walk only ever visits descendants. */
	bool scope;
	/* Form-state pseudo-classes, one bit each (NSK_QSA_ST_*). These read
	 * live control state rather than attributes, so no [attr] test can
	 * stand in for them -- `qsa("input:checked")` is the ordinary way a
	 * script collects a checked set, and answering it with nothing is
	 * worse than not supporting the selector at all. */
	unsigned state;
	/* The combinator BETWEEN the previous compound and this one:
	 * ' ' descendant, '>' child, '+' adjacent sibling, '~' general
	 * sibling. Unused on comp[0].
	 *
	 * '>' used to be downgraded to a descendant combinator, which is a
	 * looser answer and so looks safe -- but a script that counts direct
	 * children with it gets a number that grows with its own output.
	 * soundcloud.com's trending marquee does exactly that: it keeps its
	 * clones apart from the originals with
	 *
	 *	ul.querySelectorAll(":scope > :not([aria-hidden])")
	 *
	 * and re-clones from a MutationObserver whenever that count changes.
	 * Downgraded, the count swept up every non-hidden node INSIDE each
	 * clone, so every re-clone changed it again: 20 <li> became 151797px
	 * of document over five rounds, the last reflow alone costing 177s.
	 * The page never stopped growing, which is what the hang was. */
	char comb;
	/* Structural pseudo-classes: the :nth-child family, plus :empty and
	 * :root.
	 *
	 * The CSS cascade has always understood these -- they come out of
	 * libcss -- but this matcher, which is what querySelector(All),
	 * matches() and closest() run on, treated every one of them as an
	 * unknown pseudo-class and so matched NOTHING. cnn.com's header fits
	 * its nav to the window with
	 *
	 *	c.querySelectorAll(`.header__nav-item:nth-child(n+${n-m})`)
	 *
	 * inside `for (; left > max;) { hide(m); left = measure(); m++; }`.
	 * With the selector answering zero the loop hid nothing, the header
	 * never got narrower and the condition never went false: 430 000
	 * iterations of querySelectorAll + getBoundingClientRect until the
	 * 120 s watchdog cut the callback off -- twice, because a
	 * ResizeObserver delivery starts it again. Four minutes of a cnn.com
	 * load were that one loop.
	 *
	 * Stored as up to NSK_QSA_MAXNTH An+B tests, each against one of the
	 * four sibling indices; :first-child and friends are the a=0,b=1
	 * cases of the same test and :only-child is two of them. */
	struct {
		unsigned char kind;	/* NSK_QSA_NTH_* */
		int a, b;
	} nth[NSK_QSA_MAXNTH];
	int n_nth;
	bool empty;			/* :empty */
	bool root;			/* :root */
	/* `:has()`, parsed as a selector list of its own.
	 *
	 * The cascade has had it for a while (libcss match_has), but this
	 * matcher -- what querySelector(All), matches() and closest() run on
	 * -- treated it as an unknown pseudo-class, so the compound matched
	 * NOTHING. That is the worse half of the two answers: a script
	 * asking `el.matches(":has(input:checked)")` was told a flat no
	 * rather than being left to its own fallback.
	 *
	 * `has_comb` is the combinator the argument opens with -- ' ' for
	 * `:has(.a)`, '>' for `:has(> .a)`, '+' and '~' for the sibling
	 * forms -- and says which nodes are eligible. One per compound:
	 * a second `:has()` sets `never`, the same answer this matcher
	 * already gives every shape it cannot represent. */
	struct nsk_qsa_group_s *has_grp;
	int has_ngrp;
	char has_comb;
} nsk_qsa_compound;

typedef struct nsk_qsa_group_s nsk_qsa_group;

#define NSK_QSA_ST_DISABLED		(1u << 0)
#define NSK_QSA_ST_ENABLED		(1u << 1)
#define NSK_QSA_ST_CHECKED		(1u << 2)
#define NSK_QSA_ST_INDETERMINATE	(1u << 3)
/* The validity and editability states. A form widget styles its own errors
 * from script as often as from CSS -- `form.querySelectorAll(':invalid')` is
 * how a submit handler finds what to point at -- and every one of these used
 * to make its compound match nothing, so the handler concluded the form was
 * clean. */
#define NSK_QSA_ST_VALID		(1u << 4)
#define NSK_QSA_ST_INVALID		(1u << 5)
#define NSK_QSA_ST_REQUIRED		(1u << 6)
#define NSK_QSA_ST_OPTIONAL		(1u << 7)
#define NSK_QSA_ST_READWRITE		(1u << 8)
#define NSK_QSA_ST_READONLY		(1u << 9)
#define NSK_QSA_ST_INRANGE		(1u << 10)
#define NSK_QSA_ST_OUTOFRANGE		(1u << 11)
#define NSK_QSA_ST_PLACEHOLDER_SHOWN	(1u << 12)

/* One comma-separated selector in a list: its descendant compounds, matched
 * right-to-left. */
struct nsk_qsa_group_s {
	nsk_qsa_compound comp[NSK_QSA_MAXCOMP];
	int ncomp;
};

/* Parse one "[name]", "[name=value]" or "[name*=value]" chunk, value
 * optionally quoted.  `i` points just past the '['; returns the index just
 * past the ']'. */
static size_t nsk_qsa_parse_attr(const char *s, size_t len, size_t i,
		nsk_qsa_compound *c)
{
	char name[NSK_QSA_NAMELEN], val[512];
	size_t n = 0, v = 0;
	bool has_val = false;
	bool overflow = false;
	char op = '=';

	while (i < len && s[i] != '=' && s[i] != ']' && s[i] != '~' &&
	       s[i] != '^' && s[i] != '$' && s[i] != '*' && s[i] != '|') {
		if (n < sizeof(name) - 1)
			name[n++] = s[i];
		else
			/* A truncated attribute NAME names a different
			 * attribute, so it is the same wrong answer a
			 * truncated value would be. */
			overflow = true;
		i++;
	}
	name[n] = 0;

	/* An operator prefix only counts when the '=' actually follows it:
	 * a stray '*' or '|' in an unquoted value is then left alone. */
	if (i + 1 < len && s[i] != '=' && s[i] != ']' && s[i + 1] == '=') {
		op = s[i];
		i++;
	}

	if (i < len && s[i] == '=') {
		char quote = 0;
		has_val = true;
		i++;
		if (i < len && (s[i] == '"' || s[i] == '\'')) {
			quote = s[i++];
		}
		while (i < len && s[i] != ']' && (quote == 0 || s[i] != quote)) {
			if (v < sizeof(val) - 1)
				val[v++] = s[i];
			else
				overflow = true; /* truncated: see aval_over */
			i++;
		}
		if (quote != 0 && i < len && s[i] == quote)
			i++;
	}
	val[v] = 0;

	if (i < len && s[i] == ']')
		i++;

	if (n > 0 && c->n_attr < NSK_QSA_MAXATTR) {
		strncpy(c->attr[c->n_attr], name, sizeof(c->attr[0]) - 1);
		if (dom_string_create((const uint8_t *) c->attr[c->n_attr],
				      strlen(c->attr[c->n_attr]),
				      &c->attr_ds[c->n_attr]) != DOM_NO_ERR)
			c->attr_ds[c->n_attr] = NULL;
		strncpy(c->aval[c->n_attr], val, sizeof(c->aval[0]) - 1);
		c->aval_set[c->n_attr] = has_val;
		/* A value that did not fit can never compare correctly; a
		 * truncated one must match NOTHING, not "everything with
		 * this prefix". */
		c->aval_over[c->n_attr] = overflow;
		c->aop[c->n_attr] = op;
		c->n_attr++;
	}

	return i;
}

/* Parse the argument of :not(...): a list of simple selectors, each one
 * becoming an independent negated test on the enclosing compound. */
static nsk_qsa_group *nsk_qsa_parse_list(const char *sel, size_t sel_len,
		int *ngrp);
static void nsk_qsa_free_list(nsk_qsa_group *grp, int ngrp);

/* Parse the argument of `:has()` into its own selector list.
 *
 * The argument is a <relative-selector-list>: each alternative may open with
 * a combinator relating it to the element under test rather than to a
 * preceding compound. Only ONE leading combinator is kept, for the whole
 * argument -- `:has(> .a, + .b)` mixes two and is rarer than the parser is
 * worth; the mixed form falls back to `never`.
 *
 * `:has()` inside `:has()` is invalid per Selectors 4, and this parser has
 * no depth counter, so the nested form is refused outright rather than
 * recursed into.
 */
static void nsk_qsa_parse_has(const char *s, size_t len, nsk_qsa_compound *c)
{
	size_t i = 0, j;
	char comb = ' ';
	int ngrp = 0;

	if (c->has_grp != NULL) {
		/* A second :has() in one compound: not representable here. */
		c->never = true;
		return;
	}

	while (i < len && (s[i] == ' ' || s[i] == 0x09))
		i++;
	if (i < len && (s[i] == '>' || s[i] == '+' || s[i] == '~')) {
		comb = s[i];
		i++;
		while (i < len && (s[i] == ' ' || s[i] == 0x09))
			i++;
	}

	if (i >= len) {
		c->never = true;	/* `:has()` with nothing in it */
		return;
	}

	/* No nesting, and no second leading combinator hiding after a comma. */
	for (j = i; j + 5 <= len; j++) {
		if ((s[j] == ':') && strncasecmp(s + j, ":has(", 5) == 0) {
			c->never = true;
			return;
		}
	}
	for (j = i; j < len; j++) {
		if (s[j] == ',') {
			size_t k = j + 1;

			while (k < len && (s[k] == ' ' || s[k] == 0x09))
				k++;
			if (k < len && (s[k] == '>' || s[k] == '+' ||
					s[k] == '~')) {
				c->never = true;
				return;
			}
		}
	}

	c->has_grp = nsk_qsa_parse_list(s + i, len - i, &ngrp);
	if (c->has_grp == NULL || ngrp == 0) {
		if (c->has_grp != NULL)
			nsk_qsa_free_list(c->has_grp, ngrp);
		c->has_grp = NULL;
		c->has_ngrp = 0;
		c->never = true;
		return;
	}
	c->has_ngrp = ngrp;
	c->has_comb = comb;
}

static void nsk_qsa_parse_not(const char *s, size_t len, nsk_qsa_compound *c)
{
	size_t i = 0;

	while (i < len) {
		while (i < len && (s[i] == ' ' || s[i] == '\t' || s[i] == ','))
			i++;
		if (i >= len)
			break;
		if (s[i] == '[') {
			int before = c->n_attr;
			i = nsk_qsa_parse_attr(s, len, i + 1, c);
			if (c->n_attr > before)
				c->aneg[c->n_attr - 1] = true;
		} else if (s[i] == '.' || s[i] == '#') {
			char kind = s[i++];
			char buf[256];	/* see the compound parser */
			size_t b = 0;
			bool over = false;
			while (i < len && s[i] != '#' && s[i] != '.' &&
			       s[i] != '[' && s[i] != ':' && s[i] != ',' &&
			       s[i] != ' ' && s[i] != '\t') {
				if (b < sizeof(buf) - 1)
					buf[b++] = s[i];
				else
					over = true;
				i++;
			}
			buf[b] = 0;
			if (b == 0)
				continue;
			if (over) {
				c->never = true;
				return;
			}
			if (kind == '.' && c->n_neg_cls < NSK_QSA_MAXCLASS) {
				int k = c->n_neg_cls;

				if (lwc_intern_string(buf, b,
						&c->neg_cls_lwc[k]) !=
						lwc_error_ok)
					c->neg_cls_lwc[k] = NULL;
				if (b < sizeof(c->neg_cls[k]))
					memcpy(c->neg_cls[k], buf, b + 1);
				else if (c->neg_cls_lwc[k] == NULL)
					c->never = true;
				c->n_neg_cls++;
			} else if (kind == '#' && c->n_neg_id < 2) {
				if (b >= sizeof(c->neg_id[0]))
					c->never = true;
				else
					memcpy(c->neg_id[c->n_neg_id++],
					       buf, b + 1);
			}
		} else if (s[i] == ':' || s[i] == '*') {
			/* :not(*) matches nothing; a pseudo-class inside
			 * :not() is beyond this matcher. Both poison the
			 * compound rather than mis-match. */
			c->never = true;
			return;
		} else {
			char buf[32];
			size_t b = 0;
			while (i < len && s[i] != '#' && s[i] != '.' &&
			       s[i] != '[' && s[i] != ':' && s[i] != ',' &&
			       s[i] != ' ' && s[i] != '\t' &&
			       b < sizeof(buf) - 1)
				buf[b++] = s[i++];
			buf[b] = 0;
			if (b > 0 && c->n_neg_tag < 2)
				strncpy(c->neg_tag[c->n_neg_tag++], buf,
					sizeof(c->neg_tag[0]) - 1);
		}
	}
}

/* Parse the An+B microsyntax of :nth-child() and friends.
 *
 * Accepts what the grammar allows and a script writes: `odd`, `even`, a
 * bare integer, `n`, `-n`, `2n`, `n+5`, `2n-1`, `-n+3`, with optional
 * whitespace around the sign. Anything else -- including the Selectors 4
 * `An+B of <selector>` form -- returns false, and the caller poisons the
 * compound rather than guessing.
 */
static bool nsk_qsa_parse_nth(const char *s, size_t len, int *pa, int *pb)
{
	size_t i = 0;
	int sign = 1, num = 0, b = 0;
	bool have_num = false;

	while (i < len && (s[i] == ' ' || s[i] == '\t'))
		i++;
	while (len > i && (s[len - 1] == ' ' || s[len - 1] == '\t'))
		len--;
	if (i >= len)
		return false;

	if (len - i == 3 && strncasecmp(s + i, "odd", 3) == 0) {
		*pa = 2; *pb = 1;
		return true;
	}
	if (len - i == 4 && strncasecmp(s + i, "even", 4) == 0) {
		*pa = 2; *pb = 0;
		return true;
	}

	if (s[i] == '+' || s[i] == '-') {
		if (s[i] == '-')
			sign = -1;
		i++;
	}
	while (i < len && s[i] >= '0' && s[i] <= '9') {
		num = num * 10 + (s[i] - '0');
		have_num = true;
		i++;
	}

	if (i < len && (s[i] == 'n' || s[i] == 'N')) {
		i++;
		*pa = sign * (have_num ? num : 1);
		while (i < len && (s[i] == ' ' || s[i] == '\t'))
			i++;
		if (i < len && (s[i] == '+' || s[i] == '-')) {
			int bs = (s[i] == '-') ? -1 : 1;
			bool bd = false;

			i++;
			while (i < len && (s[i] == ' ' || s[i] == '\t'))
				i++;
			while (i < len && s[i] >= '0' && s[i] <= '9') {
				b = b * 10 + (s[i] - '0');
				bd = true;
				i++;
			}
			if (!bd)
				return false;
			b *= bs;
		}
		*pb = b;
	} else {
		if (!have_num)
			return false;
		*pa = 0;
		*pb = sign * num;
	}

	return i == len;
}

/* Record one An+B test on the compound, or poison it if there is no room. */
static void nsk_qsa_add_nth(nsk_qsa_compound *c, unsigned char kind,
		int a, int b)
{
	if (c->n_nth >= NSK_QSA_MAXNTH) {
		c->never = true;
		return;
	}
	c->nth[c->n_nth].kind = kind;
	c->nth[c->n_nth].a = a;
	c->nth[c->n_nth].b = b;
	c->n_nth++;
}

static void nsk_qsa_parse_compound(const char *s, size_t len,
		nsk_qsa_compound *c)
{
	size_t i = 0, t = 0;
	memset(c, 0, sizeof(*c));
	while (i < len && s[i] != '#' && s[i] != '.' && s[i] != '*' &&
	       s[i] != '[' && s[i] != ':' && t < sizeof(c->tag) - 1)
		c->tag[t++] = s[i++];
	c->tag[t] = 0;
	if (i < len && s[i] == '*')
		i++;
	while (i < len) {
		char kind = s[i++];
		/* Wider than NSK_QSA_NAMELEN on purpose: the name that gets
		 * INTERNED is read out of here, so this must hold the whole
		 * of it even when the inline copy below cannot. */
		char buf[256];
		size_t b = 0;
		bool over = false;

		if (kind == '[') {
			i = nsk_qsa_parse_attr(s, len, i, c);
			continue;
		}

		if (kind == ':') {
			/* Pseudo-class. Only :not(<simple list>) is
			 * understood; everything else marks the compound as
			 * matching nothing (the same net answer as before,
			 * minus the parser corruption). */
			char pn[24];	/* "nth-last-of-type" is 16 */
			size_t p = 0;
			while (i < len &&
			       ((s[i] >= 'a' && s[i] <= 'z') ||
				(s[i] >= 'A' && s[i] <= 'Z') || s[i] == '-') &&
			       p < sizeof(pn) - 1)
				pn[p++] = s[i++];
			pn[p] = 0;
			if (i < len && s[i] == '(') {
				/* find the balanced closing paren */
				size_t depth = 1, start = ++i;
				while (i < len && depth > 0) {
					if (s[i] == '(')
						depth++;
					else if (s[i] == ')')
						depth--;
					if (depth > 0)
						i++;
				}
				if (strcasecmp(pn, "not") == 0) {
					nsk_qsa_parse_not(s + start,
							  i - start, c);
				} else if (strcasecmp(pn, "has") == 0) {
					nsk_qsa_parse_has(s + start,
							  i - start, c);
				} else {
					int a = 0, b = 0;
					unsigned char kind = 0;
					bool is_nth = true;

					if (strcasecmp(pn, "nth-child") == 0)
						kind = NSK_QSA_NTH_CHILD;
					else if (strcasecmp(pn,
							"nth-last-child") == 0)
						kind = NSK_QSA_NTH_LAST_CHILD;
					else if (strcasecmp(pn,
							"nth-of-type") == 0)
						kind = NSK_QSA_NTH_TYPE;
					else if (strcasecmp(pn,
						    "nth-last-of-type") == 0)
						kind = NSK_QSA_NTH_LAST_TYPE;
					else
						is_nth = false;

					if (is_nth &&
					    nsk_qsa_parse_nth(s + start,
							      i - start,
							      &a, &b))
						nsk_qsa_add_nth(c, kind, a, b);
					else
						c->never = true;
				}
				if (i < len)
					i++; /* the ')' */
			} else if (strcasecmp(pn, "scope") == 0) {
				c->scope = true;
			} else if (strcasecmp(pn, "first-child") == 0) {
				nsk_qsa_add_nth(c, NSK_QSA_NTH_CHILD, 0, 1);
			} else if (strcasecmp(pn, "last-child") == 0) {
				nsk_qsa_add_nth(c, NSK_QSA_NTH_LAST_CHILD,
						0, 1);
			} else if (strcasecmp(pn, "only-child") == 0) {
				nsk_qsa_add_nth(c, NSK_QSA_NTH_CHILD, 0, 1);
				nsk_qsa_add_nth(c, NSK_QSA_NTH_LAST_CHILD,
						0, 1);
			} else if (strcasecmp(pn, "first-of-type") == 0) {
				nsk_qsa_add_nth(c, NSK_QSA_NTH_TYPE, 0, 1);
			} else if (strcasecmp(pn, "last-of-type") == 0) {
				nsk_qsa_add_nth(c, NSK_QSA_NTH_LAST_TYPE, 0, 1);
			} else if (strcasecmp(pn, "only-of-type") == 0) {
				nsk_qsa_add_nth(c, NSK_QSA_NTH_TYPE, 0, 1);
				nsk_qsa_add_nth(c, NSK_QSA_NTH_LAST_TYPE, 0, 1);
			} else if (strcasecmp(pn, "empty") == 0) {
				c->empty = true;
			} else if (strcasecmp(pn, "root") == 0) {
				c->root = true;
			} else if (strcasecmp(pn, "disabled") == 0) {
				c->state |= NSK_QSA_ST_DISABLED;
			} else if (strcasecmp(pn, "enabled") == 0) {
				c->state |= NSK_QSA_ST_ENABLED;
			} else if (strcasecmp(pn, "checked") == 0) {
				c->state |= NSK_QSA_ST_CHECKED;
			} else if (strcasecmp(pn, "indeterminate") == 0) {
				c->state |= NSK_QSA_ST_INDETERMINATE;
			} else if (strcasecmp(pn, "valid") == 0) {
				c->state |= NSK_QSA_ST_VALID;
			} else if (strcasecmp(pn, "invalid") == 0) {
				c->state |= NSK_QSA_ST_INVALID;
			} else if (strcasecmp(pn, "required") == 0) {
				c->state |= NSK_QSA_ST_REQUIRED;
			} else if (strcasecmp(pn, "optional") == 0) {
				c->state |= NSK_QSA_ST_OPTIONAL;
			} else if (strcasecmp(pn, "read-write") == 0) {
				c->state |= NSK_QSA_ST_READWRITE;
			} else if (strcasecmp(pn, "read-only") == 0) {
				c->state |= NSK_QSA_ST_READONLY;
			} else if (strcasecmp(pn, "in-range") == 0) {
				c->state |= NSK_QSA_ST_INRANGE;
			} else if (strcasecmp(pn, "out-of-range") == 0) {
				c->state |= NSK_QSA_ST_OUTOFRANGE;
			} else if (strcasecmp(pn, "placeholder-shown") == 0) {
				c->state |= NSK_QSA_ST_PLACEHOLDER_SHOWN;
			} else {
				c->never = true;
			}
			continue;
		}

		while (i < len && s[i] != '#' && s[i] != '.' && s[i] != '[' &&
		       s[i] != ':') {
			if (b < sizeof(buf) - 1)
				buf[b++] = s[i];
			else
				over = true;
			i++;
		}
		buf[b] = 0;
		/* Truncating a name and then matching by it is not a partial
		 * answer, it is a wrong one: the selector ends up naming an
		 * element nobody asked about. Say "matches nothing" instead --
		 * the same rule the attribute VALUE already follows. */
		if (over) {
			c->never = true;
			continue;
		}
		if (kind == '#') {
			/* An id is only ever compared as a string. */
			if (b >= sizeof(c->id))
				c->never = true;
			else
				memcpy(c->id, buf, b + 1);
		} else if (kind == '.' && c->n_cls < NSK_QSA_MAXCLASS) {
			int k = c->n_cls;

			/* Intern the name AS PARSED, not the inline copy:
			 * dom_element_has_class() is what actually answers a
			 * class test, and it has to be asked about the whole
			 * name. */
			if (lwc_intern_string(buf, b, &c->cls_lwc[k]) !=
					lwc_error_ok)
				c->cls_lwc[k] = NULL;
			if (b < sizeof(c->cls[k]))
				memcpy(c->cls[k], buf, b + 1);
			else if (c->cls_lwc[k] == NULL)
				c->never = true;   /* no way left to ask */
			c->n_cls++;
		}
	}
}

/* Release what nsk_qsa_parse_list() interned, then the list itself. */
static void nsk_qsa_free_list(nsk_qsa_group *grp, int ngrp)
{
	int g, ci, k;

	if (grp == NULL)
		return;
	for (g = 0; g < ngrp; g++) {
		for (ci = 0; ci < grp[g].ncomp; ci++) {
			nsk_qsa_compound *c = &grp[g].comp[ci];

			for (k = 0; k < c->n_cls; k++)
				if (c->cls_lwc[k] != NULL)
					lwc_string_unref(c->cls_lwc[k]);
			for (k = 0; k < c->n_neg_cls; k++)
				if (c->neg_cls_lwc[k] != NULL)
					lwc_string_unref(c->neg_cls_lwc[k]);
			for (k = 0; k < c->n_attr; k++)
				if (c->attr_ds[k] != NULL)
					dom_string_unref(c->attr_ds[k]);
			if (c->has_grp != NULL)
				nsk_qsa_free_list(c->has_grp, c->has_ngrp);
		}
	}
	free(grp);
}

/* Apply one attribute operator to a value already read off the element.
 * `have`/`hl` are not NUL-terminated -- dom_string data is a byte range. */
static bool nsk_qsa_attr_op(char op, const char *have, size_t hl,
		const char *want)
{
	size_t wl = strlen(want);
	size_t p;

	/* [attr*=""] and friends match nothing, per Selectors 4. */
	if (wl == 0)
		return op == '=' ? hl == 0 : false;

	switch (op) {
	case '^':
		return hl >= wl && strncmp(have, want, wl) == 0;
	case '$':
		return hl >= wl && strncmp(have + hl - wl, want, wl) == 0;
	case '*':
		if (hl < wl)
			return false;
		for (p = 0; p + wl <= hl; p++) {
			if (strncmp(have + p, want, wl) == 0)
				return true;
		}
		return false;
	case '~':
		/* whitespace-separated word */
		p = 0;
		while (p < hl) {
			size_t st;
			while (p < hl && (have[p] == ' ' || have[p] == '\t' ||
					  have[p] == '\n' || have[p] == '\r' ||
					  have[p] == '\f'))
				p++;
			st = p;
			while (p < hl && have[p] != ' ' && have[p] != '\t' &&
			       have[p] != '\n' && have[p] != '\r' &&
			       have[p] != '\f')
				p++;
			if (p - st == wl && strncmp(have + st, want, wl) == 0)
				return true;
		}
		return false;
	case '|':
		return hl == wl ? strncmp(have, want, wl) == 0 :
		       (hl > wl && have[wl] == '-' &&
			strncmp(have, want, wl) == 0);
	default:	/* '=' */
		return hl == wl && strncmp(have, want, wl) == 0;
	}
}

/* [name] / [name="value"] / [name*="value"]: presence, or operator match. */
static bool nsk_qsa_attr_matches(dom_element *e, const char *name,
		dom_string *name_ds,
		const char *want, bool want_set, char op)
{
	dom_string *aname = name_ds;
	dom_string *v = NULL;
	bool ok;

	if (aname == NULL &&
	    dom_string_create((const uint8_t *)name, strlen(name), &aname) !=
	    DOM_NO_ERR)
		return false;

	if (dom_element_get_attribute(e, aname, &v) != DOM_NO_ERR || v == NULL) {
		if (aname != name_ds)
			dom_string_unref(aname);
		return false;
	}
	if (aname != name_ds)
		dom_string_unref(aname);

	if (!want_set) {
		dom_string_unref(v);
		return true;
	}

	ok = nsk_qsa_attr_op(op, dom_string_data(v), dom_string_byte_length(v),
			     want);
	dom_string_unref(v);
	return ok;
}

static bool nsk_qsa_attr_has_word(dom_element *e, dom_string *attr,
		const char *word)
{
	dom_string *v = NULL;
	const char *d;
	size_t dl, wl = strlen(word), p = 0;
	bool found = false;

	if (dom_element_get_attribute(e, attr, &v) != DOM_NO_ERR || v == NULL)
		return false;
	d = dom_string_data(v);
	dl = dom_string_byte_length(v);
	while (p < dl) {
		size_t st;
		while (p < dl && d[p] == ' ')
			p++;
		st = p;
		while (p < dl && d[p] != ' ')
			p++;
		if (p - st == wl && strncmp(d + st, word, wl) == 0) {
			found = true;
			break;
		}
	}
	dom_string_unref(v);
	return found;
}

/* Does the element carry this class?
 *
 * Through dom_element_has_class(), which answers a miss from the 64-bit
 * bloom beside element->classes without touching the attribute -- and a
 * miss is what nearly every element gives nearly every selector. The
 * attribute scan below is the fallback for a name that would not intern.
 * document.querySelectorAll on cnn.com cost 29 ms a call this way round
 * (a full walk fetching and scanning the class attribute per element),
 * and Optimizely made 9433 of them in one load. */
static bool nsk_qsa_has_class(dom_element *e, lwc_string *lwc,
		const char *word)
{
	bool match = false;

	if (lwc != NULL &&
	    dom_element_has_class(e, lwc, &match) == DOM_NO_ERR)
		return match;
	return nsk_qsa_attr_has_word(e, corestring_dom_class, word);
}

static bool nsk_qsa_tag_is(dom_node *node, const char *tag)
{
	dom_string *tn = NULL;
	bool ok;

	if (dom_element_get_tag_name((dom_element *)node, &tn) != DOM_NO_ERR ||
	    tn == NULL)
		return false;
	ok = (strlen(tag) == dom_string_byte_length(tn)) &&
	     (strncasecmp(dom_string_data(tn), tag,
			  dom_string_byte_length(tn)) == 0);
	dom_string_unref(tn);
	return ok;
}

/* `scope` is the node ":scope" stands for: the element the query was rooted
 * at for querySelectorAll, and the element itself for matches()/closest().
 * NULL means the caller cannot resolve one, so a ":scope" compound matches
 * nothing. */
/* Does the element satisfy every form-state pseudo-class in the compound?
 *
 * The answers come from the same places the CSS side reads them, so a script
 * and a stylesheet cannot disagree: form_node_is_disabled() for the disabled
 * state (which includes an enclosing `<fieldset disabled>`),
 * form_node_get_indeterminate() for the checkbox third state, and the DOM's
 * own checkedness/selectedness for :checked. */
/* Is this element mutable -- the :read-write half of the pair?
 *
 * Two unrelated things carry the state. A text-entry control is mutable
 * unless it says otherwise, and every other element is mutable only inside a
 * contenteditable region, which is inherited: the nearest ancestor carrying
 * the attribute decides, and `contenteditable="false"` on a child of an
 * editable region turns it back off. Walking up is therefore not an
 * optimisation, it is the definition.
 */
static bool nsk_qsa_is_editable(dom_node *node)
{
	static const char *entry_types[] = {
		"text", "search", "url", "tel", "email", "password", "number",
		"date", "month", "week", "time", "datetime-local", NULL
	};
	dom_string *tn = NULL, *val = NULL;
	bool is_input, is_textarea;
	dom_node *cur, *parent;

	if (dom_node_get_node_name(node, &tn) != DOM_NO_ERR || tn == NULL)
		return false;
	is_input = dom_string_caseless_lwc_isequal(tn, corestring_lwc_input);
	is_textarea = dom_string_caseless_lwc_isequal(tn,
			corestring_lwc_textarea);
	dom_string_unref(tn);

	if (is_input || is_textarea) {
		bool entry = is_textarea;

		if (is_input) {
			int i;
			char type[24] = "text";	/* the missing-value default */

			if (dom_element_get_attribute((dom_element *)node,
					corestring_dom_type, &val) ==
					DOM_NO_ERR && val != NULL) {
				size_t n = dom_string_byte_length(val);

				if (n < sizeof(type)) {
					memcpy(type, dom_string_data(val), n);
					type[n] = '\0';
				} else {
					type[0] = '\0';
				}
				dom_string_unref(val);
				val = NULL;
			}
			for (i = 0; entry_types[i] != NULL; i++) {
				if (strcasecmp(type, entry_types[i]) == 0) {
					entry = true;
					break;
				}
			}
		}

		if (entry) {
			bool readonly = false;

			if (dom_element_has_attribute((dom_element *)node,
					corestring_dom_readonly, &readonly) ==
					DOM_NO_ERR && readonly)
				return false;

			return !form_node_is_disabled(node);
		}

		return false;
	}

	cur = node;
	dom_node_ref(cur);
	while (cur != NULL) {
		dom_node_type nt;

		if (dom_node_get_node_type(cur, &nt) != DOM_NO_ERR ||
		    nt != DOM_ELEMENT_NODE)
			break;

		if (dom_element_get_attribute((dom_element *)cur,
				corestring_dom_contenteditable, &val) ==
				DOM_NO_ERR && val != NULL) {
			const char *s = (const char *)dom_string_data(val);
			size_t n = dom_string_byte_length(val);
			bool on = (n == 0) ||
				  (n == 4 && strncasecmp(s, "true", 4) == 0);
			bool off = (n == 5 && strncasecmp(s, "false", 5) == 0);

			dom_string_unref(val);
			val = NULL;
			if (on || off) {
				dom_node_unref(cur);
				return on;
			}
			/* "inherit", or anything else: keep looking up. */
		}

		parent = NULL;
		dom_node_get_parent_node(cur, &parent);
		dom_node_unref(cur);
		cur = parent;
	}
	if (cur != NULL)
		dom_node_unref(cur);

	return false;
}

/* `:placeholder-shown` -- a text entry that has a placeholder and has not
 * been typed into.
 *
 * The cascade answers this in node_state_placeholder_shown()
 * (css/select.c); this is the same three questions for the querySelector
 * side, which has its own matcher and its own list of what it knows. A name
 * missing from that list is not "no match" but "this compound matches
 * NOTHING" (c->never), so a script asking
 * `querySelectorAll("input:placeholder-shown")` -- the ordinary way to find
 * the empty fields of a form -- got an empty list back.
 */
static bool nsk_qsa_placeholder_shown(dom_node *node)
{
	static const char *entry_types[] = {
		"text", "search", "url", "tel", "email", "password", "number",
		NULL
	};
	dom_string *tn = NULL, *val = NULL;
	bool is_input, is_textarea, shown;

	if (dom_node_get_node_name(node, &tn) != DOM_NO_ERR || tn == NULL)
		return false;
	is_input = dom_string_caseless_lwc_isequal(tn, corestring_lwc_input);
	is_textarea = dom_string_caseless_lwc_isequal(tn,
			corestring_lwc_textarea);
	dom_string_unref(tn);

	if (is_input) {
		char type[24] = "text";	/* the missing-value default */
		int i;
		bool entry = false;

		if (dom_element_get_attribute((dom_element *) node,
				corestring_dom_type, &val) == DOM_NO_ERR &&
				val != NULL) {
			size_t n = dom_string_byte_length(val);

			if (n < sizeof(type)) {
				memcpy(type, dom_string_data(val), n);
				type[n] = '\0';
			} else {
				type[0] = '\0';
			}
			dom_string_unref(val);
			val = NULL;
		}
		for (i = 0; entry_types[i] != NULL; i++) {
			if (strcasecmp(type, entry_types[i]) == 0) {
				entry = true;
				break;
			}
		}
		if (!entry)
			return false;
	} else if (!is_textarea) {
		return false;
	}

	if (dom_element_get_attribute((dom_element *) node,
			corestring_dom_placeholder, &val) != DOM_NO_ERR ||
			val == NULL)
		return false;
	shown = dom_string_byte_length(val) > 0;
	dom_string_unref(val);
	val = NULL;
	if (!shown)
		return false;

	/* The live value, not the attribute: a field the user has typed into
	 * shows no placeholder however the markup started out. */
	if (is_input) {
		if (dom_html_input_element_get_value(
				(dom_html_input_element *) node, &val) !=
				DOM_NO_ERR)
			return false;
	} else {
		if (dom_html_text_area_element_get_value(
				(dom_html_text_area_element *) node, &val) !=
				DOM_NO_ERR)
			return false;
	}
	if (val != NULL) {
		shown = dom_string_byte_length(val) == 0;
		dom_string_unref(val);
	}

	return shown;
}

static bool nsk_qsa_match_state(JSContext *ctx, dom_node *node,
		unsigned state)
{
	dom_string *tn = NULL;
	bool is_input = false, is_option = false;
	bool disabled;

	if (state == 0)
		return true;

	if (dom_node_get_node_name(node, &tn) != DOM_NO_ERR || tn == NULL)
		return false;
	is_input = dom_string_caseless_lwc_isequal(tn, corestring_lwc_input);
	is_option = dom_string_caseless_lwc_isequal(tn, corestring_lwc_option);
	dom_string_unref(tn);

	if (state & (NSK_QSA_ST_DISABLED | NSK_QSA_ST_ENABLED)) {
		disabled = form_node_is_disabled(node);

		if ((state & NSK_QSA_ST_DISABLED) && !disabled)
			return false;
		/* :enabled is form controls only, so an element that is not
		 * one matches neither -- but this matcher has no list of what
		 * counts, and every caller writes it as `input:enabled` or
		 * `button:enabled` anyway. Treating "not disabled" as enabled
		 * is the useful reading. */
		if ((state & NSK_QSA_ST_ENABLED) && disabled)
			return false;
	}

	if (state & NSK_QSA_ST_CHECKED) {
		bool on = false;

		if (is_input) {
			if (dom_html_input_element_get_checked(
				(dom_html_input_element *) node, &on) !=
					DOM_NO_ERR)
				return false;
		} else if (is_option) {
			if (dom_html_option_element_get_selected(
				(dom_html_option_element *) node, &on) !=
					DOM_NO_ERR)
				return false;
		}

		if (!on)
			return false;
	}

	if (state & NSK_QSA_ST_INDETERMINATE) {
		if (!is_input || !form_node_get_indeterminate(node))
			return false;
	}

	/* :valid / :invalid are defined only for candidates for constraint
	 * validation (and for forms and fieldsets, which this does not do):
	 * a <div> is neither, so both must fail rather than one succeed. */
	if (state & (NSK_QSA_ST_VALID | NSK_QSA_ST_INVALID)) {
		bool ok;

		if (!nsk_will_validate(node))
			return false;
		ok = nsk_control_is_valid(ctx, node);

		if ((state & NSK_QSA_ST_VALID) && !ok)
			return false;
		if ((state & NSK_QSA_ST_INVALID) && ok)
			return false;
	}

	if (state & (NSK_QSA_ST_REQUIRED | NSK_QSA_ST_OPTIONAL)) {
		dom_string *name = NULL;
		bool listed, required = false;

		if (dom_node_get_node_name(node, &name) != DOM_NO_ERR ||
		    name == NULL)
			return false;
		listed = dom_string_caseless_lwc_isequal(name,
				corestring_lwc_input) ||
			 dom_string_caseless_lwc_isequal(name,
				corestring_lwc_select) ||
			 dom_string_caseless_lwc_isequal(name,
				corestring_lwc_textarea);
		dom_string_unref(name);

		/* Only those three can be required, so nothing else is
		 * :optional either -- "optional" is not "not required". */
		if (!listed)
			return false;
		if (dom_element_has_attribute((dom_element *)node,
				corestring_dom_required, &required) != DOM_NO_ERR)
			return false;

		if ((state & NSK_QSA_ST_REQUIRED) && !required)
			return false;
		if ((state & NSK_QSA_ST_OPTIONAL) && required)
			return false;
	}

	if (state & (NSK_QSA_ST_READWRITE | NSK_QSA_ST_READONLY)) {
		/* :read-only is the complement, and it really does match a
		 * plain <div> -- unlike :optional above, it is defined that
		 * way rather than as a control-only selector. */
		bool editable = nsk_qsa_is_editable(node);

		if ((state & NSK_QSA_ST_READWRITE) && !editable)
			return false;
		if ((state & NSK_QSA_ST_READONLY) && editable)
			return false;
	}

	if (state & (NSK_QSA_ST_INRANGE | NSK_QSA_ST_OUTOFRANGE)) {
		bool outside = false;

		if (!nsk_has_range_limits(ctx, node, &outside))
			return false;

		if ((state & NSK_QSA_ST_INRANGE) && outside)
			return false;
		if ((state & NSK_QSA_ST_OUTOFRANGE) && !outside)
			return false;
	}

	if ((state & NSK_QSA_ST_PLACEHOLDER_SHOWN) &&
	    !nsk_qsa_placeholder_shown(node))
		return false;

	return true;
}

/* Do the two element nodes have the same type, for :nth-of-type?
 *
 * The tag name is what "type" means here; comparing it caselessly keeps
 * HTML's case-insensitivity without special-casing the parser's own
 * normalisation. */
static bool nsk_qsa_same_type(dom_node *a, dom_node *b)
{
	dom_string *na = NULL, *nb = NULL;
	bool same = false;

	if (a == b)
		return true;
	if (dom_node_get_node_name(a, &na) != DOM_NO_ERR || na == NULL)
		return false;
	if (dom_node_get_node_name(b, &nb) != DOM_NO_ERR || nb == NULL) {
		dom_string_unref(na);
		return false;
	}
	same = dom_string_caseless_isequal(na, nb);
	dom_string_unref(na);
	dom_string_unref(nb);
	return same;
}

/* The element's 1-based index among its element siblings, counting from the
 * start or the end and optionally only same-type siblings. 0 means "no
 * parent element", which is where :nth-child never matches. */
static int nsk_qsa_sibling_index(dom_node *node, bool from_end, bool of_type)
{
	dom_node *cur = NULL;
	int idx = 1;

	if (from_end) {
		if (dom_node_get_next_sibling(node, &cur) != DOM_NO_ERR)
			return 0;
	} else {
		if (dom_node_get_previous_sibling(node, &cur) != DOM_NO_ERR)
			return 0;
	}

	while (cur != NULL) {
		dom_node *nxt = NULL;
		dom_node_type nt = DOM_ELEMENT_NODE;

		if (dom_node_get_node_type(cur, &nt) == DOM_NO_ERR &&
		    nt == DOM_ELEMENT_NODE &&
		    (of_type == false || nsk_qsa_same_type(cur, node)))
			idx++;

		if (from_end) {
			if (dom_node_get_next_sibling(cur, &nxt) != DOM_NO_ERR)
				nxt = NULL;
		} else {
			if (dom_node_get_previous_sibling(cur, &nxt) !=
			    DOM_NO_ERR)
				nxt = NULL;
		}
		dom_node_unref(cur);
		cur = nxt;
	}

	return idx;
}

/* An+B against a 1-based index: is there an n >= 0 with a*n + b == idx? */
static bool nsk_qsa_nth_ok(int a, int b, int idx)
{
	if (idx <= 0)
		return false;
	if (a == 0)
		return idx == b;
	if (((idx - b) % a) != 0)
		return false;
	return ((idx - b) / a) >= 0;
}

/* :empty -- no child elements and no text, per Selectors. Comments and
 * processing instructions do not count; a single space does. */
static bool nsk_qsa_is_empty(dom_node *node)
{
	dom_node *child = NULL;
	bool empty = true;

	if (dom_node_get_first_child(node, &child) != DOM_NO_ERR)
		return false;

	while (child != NULL) {
		dom_node *next = NULL;
		dom_node_type nt = DOM_ELEMENT_NODE;

		if (dom_node_get_node_type(child, &nt) == DOM_NO_ERR &&
		    (nt == DOM_ELEMENT_NODE || nt == DOM_TEXT_NODE ||
		     nt == DOM_CDATA_SECTION_NODE)) {
			/* A zero-length text node cannot exist in a parsed
			 * document, so any text at all is content. */
			empty = false;
			dom_node_unref(child);
			break;
		}
		if (dom_node_get_next_sibling(child, &next) != DOM_NO_ERR)
			next = NULL;
		dom_node_unref(child);
		child = next;
	}

	return empty;
}

/* :root -- the document element, i.e. an element whose parent is the
 * document itself. */
static bool nsk_qsa_is_root(dom_node *node)
{
	dom_node *parent = NULL;
	dom_node_type nt = DOM_ELEMENT_NODE;
	bool root;

	if (dom_node_get_parent_node(node, &parent) != DOM_NO_ERR ||
	    parent == NULL)
		return false;
	root = (dom_node_get_node_type(parent, &nt) == DOM_NO_ERR &&
		nt == DOM_DOCUMENT_NODE);
	dom_node_unref(parent);
	return root;
}

/* Every structural test on the compound. The sibling index is computed at
 * most once per direction and reused, so ":nth-child(2n) :only-child" costs
 * two walks, not four. */
static bool nsk_qsa_match_structural(dom_node *node, nsk_qsa_compound *c)
{
	int idx[4] = { 0, 0, 0, 0 };
	bool have[4] = { false, false, false, false };
	int k;

	if (c->empty && !nsk_qsa_is_empty(node))
		return false;
	if (c->root && !nsk_qsa_is_root(node))
		return false;

	for (k = 0; k < c->n_nth; k++) {
		unsigned char kind = c->nth[k].kind;

		if (!have[kind]) {
			idx[kind] = nsk_qsa_sibling_index(node,
					kind == NSK_QSA_NTH_LAST_CHILD ||
					kind == NSK_QSA_NTH_LAST_TYPE,
					kind == NSK_QSA_NTH_TYPE ||
					kind == NSK_QSA_NTH_LAST_TYPE);
			have[kind] = true;
		}
		if (!nsk_qsa_nth_ok(c->nth[k].a, c->nth[k].b, idx[kind]))
			return false;
	}

	return true;
}

static bool nsk_qsa_match_groups(JSContext *ctx, dom_node *node,
		nsk_qsa_group *grp, int ngrp, dom_node *scope);

/* How deep a `:has()` descendant walk will go. Real documents nest an order
 * of magnitude less than this; the cap is what keeps a pathological one off
 * the stack. */
#define NSK_QSA_HAS_MAXDEPTH 128

/* Does anything in `node`s subtree match the `:has()` argument? */
static bool nsk_qsa_has_descendant(JSContext *ctx, dom_node *node,
		nsk_qsa_compound *c, int depth)
{
	dom_node *child = NULL;
	bool found = false;

	if (dom_node_get_first_child(node, &child) != DOM_NO_ERR)
		return false;

	while (child != NULL) {
		dom_node *next = NULL;
		dom_node_type nt = DOM_ELEMENT_NODE;

		if (dom_node_get_node_type(child, &nt) == DOM_NO_ERR &&
		    nt == DOM_ELEMENT_NODE) {
			if (nsk_qsa_match_groups(ctx, child, c->has_grp,
					c->has_ngrp, child)) {
				found = true;
			} else if (depth + 1 < NSK_QSA_HAS_MAXDEPTH) {
				found = nsk_qsa_has_descendant(ctx, child, c,
						depth + 1);
			}
		}
		if (found) {
			dom_node_unref(child);
			return true;
		}
		if (dom_node_get_next_sibling(child, &next) != DOM_NO_ERR)
			next = NULL;
		dom_node_unref(child);
		child = next;
	}

	return false;
}

/* `:has()` on one element: which nodes are eligible depends on the
 * combinator the argument opened with.
 *
 * For `>` the eligible set is the children -- but only while the argument is
 * a single compound. `:has(> a > b)` has `b` for its subject, a GRANDchild,
 * which a child-only loop can never offer, so such an argument matched
 * nothing at all. It falls back to the descendant walk, which finds the
 * subject wherever it is and lets the argument`s own combinators check the
 * shape above it; what that drops is the "and the top of the chain is a
 * child of this node" half. libcss does the same (select.c, match_has).
 */
static bool nsk_qsa_match_has(JSContext *ctx, dom_node *node,
		nsk_qsa_compound *c)
{
	dom_node *n = NULL;
	bool multi = false;
	int g;

	for (g = 0; g < c->has_ngrp; g++) {
		if (c->has_grp[g].ncomp > 1)
			multi = true;
	}

	if (c->has_comb == ' ' || (c->has_comb == '>' && multi))
		return nsk_qsa_has_descendant(ctx, node, c, 0);

	if (c->has_comb == '>') {
		if (dom_node_get_first_child(node, &n) != DOM_NO_ERR)
			return false;
	} else {
		if (dom_node_get_next_sibling(node, &n) != DOM_NO_ERR)
			return false;
	}

	while (n != NULL) {
		dom_node *next = NULL;
		dom_node_type nt = DOM_ELEMENT_NODE;
		bool is_el = (dom_node_get_node_type(n, &nt) == DOM_NO_ERR &&
			      nt == DOM_ELEMENT_NODE);

		if (is_el && nsk_qsa_match_groups(ctx, n, c->has_grp,
				c->has_ngrp, n)) {
			dom_node_unref(n);
			return true;
		}

		if (dom_node_get_next_sibling(n, &next) != DOM_NO_ERR)
			next = NULL;
		dom_node_unref(n);
		n = next;

		/* `:has(+ x)` is the NEXT element sibling and only it. */
		if (c->has_comb == '+' && is_el)
			break;
	}
	if (n != NULL)
		dom_node_unref(n);

	return false;
}

static bool nsk_qsa_match_compound(JSContext *ctx, dom_node *node,
		nsk_qsa_compound *c, dom_node *scope)
{
	int k;
	if (c->never)
		return false; /* unsupported pseudo-class in the compound */
	if (c->scope && node != scope)
		return false;
	/* Classes first: the bloom makes them the cheapest test and, on a
	 * page of thousands of elements, the most selective one. */
	for (k = 0; k < c->n_cls; k++) {
		if (!nsk_qsa_has_class((dom_element *)node, c->cls_lwc[k],
				       c->cls[k]))
			return false;
	}
	if (c->tag[0] && !nsk_qsa_tag_is(node, c->tag))
		return false;
	if (c->state != 0 && !nsk_qsa_match_state(ctx, node, c->state))
		return false;
	if (c->id[0] &&
	    !nsk_qsa_attr_has_word((dom_element *)node, corestring_dom_id,
				   c->id))
		return false;
	for (k = 0; k < c->n_attr; k++) {
		if (c->aval_over[k])
			return false; /* truncated value: match nothing */
		/* a test born inside :not([...]) must NOT match */
		if (nsk_qsa_attr_matches((dom_element *)node, c->attr[k],
					 c->attr_ds[k],
					 c->aval[k], c->aval_set[k],
					 c->aop[k]) == c->aneg[k])
			return false;
	}
	for (k = 0; k < c->n_neg_tag; k++) {
		if (nsk_qsa_tag_is(node, c->neg_tag[k]))
			return false;
	}
	for (k = 0; k < c->n_neg_id; k++) {
		if (nsk_qsa_attr_has_word((dom_element *)node,
					  corestring_dom_id, c->neg_id[k]))
			return false;
	}
	for (k = 0; k < c->n_neg_cls; k++) {
		if (nsk_qsa_has_class((dom_element *)node, c->neg_cls_lwc[k],
				      c->neg_cls[k]))
			return false;
	}
	/* Last, because it is the only test that walks the sibling list. */
	if ((c->n_nth > 0 || c->empty || c->root) &&
	    !nsk_qsa_match_structural(node, c))
		return false;
	/* After that, because it is the only test that walks a whole
	 * SUBTREE. */
	if (c->has_grp != NULL && !nsk_qsa_match_has(ctx, node, c))
		return false;
	return true;
}

static bool nsk_qsa_match_selector(JSContext *ctx, dom_node *node,
		nsk_qsa_compound *comp, int ncomp, dom_node *scope)
{
	int ci;
	dom_node *cur;

	if (!nsk_qsa_match_compound(ctx, node, &comp[ncomp - 1], scope))
		return false;

	/* Walk outwards, matching the remaining compounds right-to-left. The
	 * combinator recorded on compound ci+1 says how to get from the node
	 * that matched it to the candidates for compound ci.
	 *
	 * No backtracking: the descendant and general-sibling steps take the
	 * nearest match and never reconsider it. That is what the ancestor
	 * walk here has always done, and it is exact for every shape short of
	 * a repeated compound ("div div > .x" against nested divs). */
	cur = node;
	dom_node_ref(cur);
	for (ci = ncomp - 2; ci >= 0; ci--) {
		char comb = comp[ci + 1].comb;
		dom_node *p = NULL;
		bool matched = false;

		if (comb == '+' || comb == '~') {
			dom_node_get_previous_sibling(cur, &p);
			dom_node_unref(cur);
			while (p != NULL) {
				dom_node_type nt;
				dom_node *pp = NULL;
				dom_node_get_node_type(p, &nt);
				if (nt == DOM_ELEMENT_NODE) {
					if (nsk_qsa_match_compound(ctx, p,
							&comp[ci], scope)) {
						matched = true;
						break;
					}
					/* '+' gets one shot: the element
					 * immediately before, nothing else. */
					if (comb == '+')
						break;
				}
				dom_node_get_previous_sibling(p, &pp);
				dom_node_unref(p);
				p = pp;
			}
		} else {
			dom_node_get_parent_node(cur, &p);
			dom_node_unref(cur);
			while (p != NULL) {
				dom_node_type nt;
				dom_node *pp = NULL;
				dom_node_get_node_type(p, &nt);
				if (nt == DOM_ELEMENT_NODE &&
				    nsk_qsa_match_compound(ctx, p, &comp[ci],
							   scope)) {
					matched = true;
					break;
				}
				/* '>' looks at the parent and stops. */
				if (comb == '>')
					break;
				dom_node_get_parent_node(p, &pp);
				dom_node_unref(p);
				p = pp;
			}
		}

		if (!matched) {
			if (p != NULL)
				dom_node_unref(p);
			return false;
		}
		cur = p;	/* keep ref, becomes next start point */
	}
	dom_node_unref(cur);
	return true;
}

/* Does the node match ANY selector in the list? A comma group is an OR. */
static bool nsk_qsa_match_groups(JSContext *ctx, dom_node *node,
		nsk_qsa_group *grp, int ngrp, dom_node *scope)
{
	int g;

	for (g = 0; g < ngrp; g++) {
		if (grp[g].ncomp > 0 &&
		    nsk_qsa_match_selector(ctx, node, grp[g].comp,
					   grp[g].ncomp, scope))
			return true;
	}
	return false;
}

/* Recursively collect matches under `node` into the JS array at `arr_idx`.
 *
 * Document order is what querySelectorAll promises, and a selector list must
 * not disturb it: matching every group against each element in one tree walk
 * gives that for free, where a walk per group would return the whole first
 * group before the second. */
static void nsk_qsa_walk(JSContext *ctx, dom_node *node,
		nsk_qsa_group *grp, int ngrp,
		bool first_only, JSValueConst arr, uint32_t *count,
		dom_node *scope)
{
	dom_node *child = NULL;
	dom_node_get_first_child(node, &child);
	while (child != NULL) {
		dom_node *next = NULL;
		dom_node_type nt;
		dom_node_get_node_type(child, &nt);
		if (nt == DOM_ELEMENT_NODE) {
			if (nsk_qsa_match_groups(ctx, child, grp, ngrp, scope)) {
				JS_SetPropertyUint32(ctx, arr, (*count)++,
						     nsq_node(ctx, child));
				if (first_only) {
					dom_node_unref(child);
					return;
				}
			}
			nsk_qsa_walk(ctx, child, grp, ngrp, first_only,
				     arr, count, scope);
			if (first_only && *count > 0) {
				dom_node_unref(child);
				return;
			}
		}
		dom_node_get_next_sibling(child, &next);
		dom_node_unref(child);
		child = next;
	}
}

/* Split one selector into compounds on the combinators, ignoring whitespace
 * inside [...] so [title="two words"] stays one compound, and inside (...) so
 * ":not(.a, .b)" does too -- which is also what keeps the '+' of
 * ":nth-child(2n+1)" and the '~' of "[class~=x]" out of the split.
 * Each compound records the combinator that precedes it.
 * Returns how many compounds were written. */
static int nsk_qsa_split(const char *sel, size_t sel_len,
		nsk_qsa_compound *comp)
{
	int ncomp = 0;
	size_t i = 0;

	while (i < sel_len && ncomp < NSK_QSA_MAXCOMP) {
		size_t st;
		int depth = 0, paren = 0;
		char comb = ' ';

		/* The run of whitespace and combinator characters before the
		 * compound. An explicit combinator wins over the whitespace
		 * around it, so "a > b" and "a>b" parse alike. */
		while (i < sel_len && (sel[i] == ' ' || sel[i] == '\t' ||
				       sel[i] == '>' || sel[i] == '+' ||
				       sel[i] == '~')) {
			if (sel[i] != ' ' && sel[i] != '\t')
				comb = sel[i];
			i++;
		}
		st = i;
		while (i < sel_len &&
		       (depth > 0 || paren > 0 ||
			(sel[i] != ' ' && sel[i] != '\t' && sel[i] != '>' &&
			 sel[i] != '+' && sel[i] != '~'))) {
			if (sel[i] == '[')
				depth++;
			else if (sel[i] == ']' && depth > 0)
				depth--;
			else if (sel[i] == '(')
				paren++;
			else if (sel[i] == ')' && paren > 0)
				paren--;
			i++;
		}
		if (i > st) {
			nsk_qsa_parse_compound(sel + st, i - st,
					       &comp[ncomp]);
			comp[ncomp++].comb = comb;
		}
	}

	return ncomp;
}

/* Parse a full selector LIST -- "a, b c, d" -- into groups.
 *
 * The groups are heap-allocated rather than a local array: a group is ~8 KiB
 * of compounds, and eight of them on the stack of a JS call is more than this
 * frontend's threads have to spare.  Returns NULL (and *ngrp 0) for a
 * selector that parses to nothing; the caller frees.
 *
 * Commas inside [...] belong to an attribute value, not the list, and commas
 * inside (...) belong to the pseudo-class argument. Splitting on the latter
 * was a live bug: board.kolibrios.org's phpBB collapses its link lists with
 *
 *	.linklist:not(.navlinks, [data-skip-responsive])
 *
 * which split into ".linklist:not(.navlinks" plus a group of
 * "[data-skip-responsive]" -- an opt-OUT marker turned into a selector that
 * matches every element carrying it. The header nav items the style marks to
 * be left alone were then exactly the ones forum_fn.js collapsed into a
 * responsive dropdown, which is the icon soup that appeared top right. */
static nsk_qsa_group *nsk_qsa_parse_list(const char *sel, size_t sel_len,
		int *ngrp)
{
	nsk_qsa_group *grp;
	int n = 0, want = 1;
	size_t i = 0;

	*ngrp = 0;

	/* Only as many groups as the selector has commas. A parsed compound
	 * is a few kilobytes (it carries the class names, the attribute
	 * values and the :not() lists inline), so eight groups is a third of
	 * a megabyte -- allocated and freed on every querySelector call, and
	 * pages make thousands of those. Nearly all of them are a single
	 * selector with no comma in it at all. */
	for (i = 0; i < sel_len; i++) {
		if (sel[i] == ',')
			want++;
	}
	if (want > NSK_QSA_MAXGROUP)
		want = NSK_QSA_MAXGROUP;
	i = 0;

	grp = malloc(sizeof(*grp) * (size_t) want);
	if (grp == NULL)
		return NULL;

	while (i <= sel_len && n < want) {
		size_t st = i;
		int depth = 0, paren = 0;

		while (i < sel_len &&
		       (depth > 0 || paren > 0 || sel[i] != ',')) {
			if (sel[i] == '[')
				depth++;
			else if (sel[i] == ']' && depth > 0)
				depth--;
			else if (sel[i] == '(')
				paren++;
			else if (sel[i] == ')' && paren > 0)
				paren--;
			i++;
		}

		grp[n].ncomp = nsk_qsa_split(sel + st, i - st, grp[n].comp);
		if (grp[n].ncomp > 0)
			n++;

		if (i >= sel_len)
			break;
		i++;		/* step over the ',' */
	}

	if (n == 0) {
		free(grp);
		return NULL;
	}

	*ngrp = n;
	return grp;
}

/**
 * Element.matches(): does this element match the selector?
 */
bool nsk_matches(JSContext *ctx, dom_node *node, const char *sel,
		size_t sel_len)
{
	nsk_qsa_group *grp;
	int ngrp;
	bool ok;

	if (node == NULL)
		return false;

	grp = nsk_qsa_parse_list(sel, sel_len, &ngrp);
	if (grp == NULL)
		return false;

	/* In matches() and closest() ":scope" is the element the method was
	 * called on, not the one being tested. */
	ok = nsk_qsa_match_groups(ctx, node, grp, ngrp, node);
	nsk_qsa_free_list(grp, ngrp);
	return ok;
}

/**
 * Element.closest(): this element or its nearest ancestor matching the
 * selector, else NULL.
 *
 * Returns a borrowed reference the caller must not unref -- it is either
 * `node` itself or an ancestor the tree keeps alive.
 */
JSValue nsk_closest(JSContext *ctx, dom_node *node,
		const char *sel, size_t sel_len)
{
	nsk_qsa_group *grp;
	int ngrp;
	dom_node *cur = node;

	grp = node == NULL ? NULL : nsk_qsa_parse_list(sel, sel_len, &ngrp);
	if (grp == NULL) {
		return JS_NULL;
	}

	dom_node_ref(cur);
	while (cur != NULL) {
		dom_node_type type;
		dom_node *parent = NULL;

		if (dom_node_get_node_type(cur, &type) == DOM_NO_ERR &&
		    type == DOM_ELEMENT_NODE &&
		    nsk_qsa_match_groups(ctx, cur, grp, ngrp, node)) {
			JSValue r = nsq_node(ctx, cur);
			dom_node_unref(cur);
			nsk_qsa_free_list(grp, ngrp);
			return r;
		}

		if (dom_node_get_parent_node(cur, &parent) != DOM_NO_ERR)
			parent = NULL;
		dom_node_unref(cur);
		cur = parent;
	}

	nsk_qsa_free_list(grp, ngrp);
	return JS_NULL;
}

/**
 * NodeList.item(): the one collection method a plain array does not have.
 *
 * The collections in this port are plain JS arrays -- length, [i] and
 * forEach cover nearly everything a page does with one -- but `list.item(n)`
 * is still in wide use, and an array answers it with a TypeError that takes
 * the whole script down with it. chatgpt.com's pre-hydration bootstrap runs
 *
 *     let a = document.querySelectorAll('[data-message-role]');
 *     a.item(a.length - 1)?.setAttribute(...)
 *
 * and the statements it never reached are the ones that clear `disabled`
 * off the composer's textarea and buttons -- so the Send button stayed
 * disabled, and no question could be asked however it was submitted.
 *
 * Out of range is null, which is what the DOM says, not undefined.
 */
static JSValue nsk_list_item(JSContext *ctx, JSValueConst this_val,
			     int argc, JSValueConst *argv)
{
	int32_t i = 0;
	JSValue v;

	if (argc > 0 && JS_ToInt32(ctx, &i, argv[0]) != 0)
		return JS_EXCEPTION;
	if (i < 0)
		return JS_NULL;
	v = JS_GetPropertyUint32(ctx, this_val, (uint32_t)i);
	if (JS_IsUndefined(v))
		return JS_NULL;
	return v;
}

/**
 * Finish an array that stands in for a NodeList/HTMLCollection.
 *
 * Non-enumerable, so Object.keys() and JSON.stringify() still see a plain
 * list of elements and nothing else.
 *
 * \param ctx      JS context
 * \param arr_idx  absolute stack index of the array
 */
void nsk_list_finish(JSContext *ctx, JSValueConst arr)
{
	JS_DefinePropertyValueStr(ctx, arr, "item",
				  JS_NewCFunction(ctx, nsk_list_item, "item", 1),
				  JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
}

/* Anchoring a descendant selector on its LEFTMOST compound.
 *
 * The walker matches right-to-left: every element is tested against the
 * last compound, and each hit then walks its ancestors for the rest. For
 * `.zone-2-observer div [class*="stack"]:nth-child(3) a` that is every <a>
 * on the page, each climbing its ancestry and counting siblings, to find
 * that no `.zone-2-observer` exists at all -- 71 ms a call on cnn.com, and
 * Optimizely re-ran it after every mutation and every image load, ~9 s of
 * a load for an answer that was always empty.
 *
 * When the leftmost compound names a class or an id, the elements matching
 * it are cheap to find (the class bloom answers the misses) and everything
 * the selector can match lies inside their subtrees, provided the second
 * compound hangs off the first by a descendant or child combinator -- and
 * then so does every compound after it. So: collect those anchors, walk
 * only their subtrees (nested anchors are skipped, the outer walk covers
 * them), and an empty anchor set is an empty answer. Document order is
 * kept because the anchors come in document order and their subtrees do
 * not interleave. Only for a single-group list: with several groups the
 * one shared walk is what keeps their matches in document order. More
 * anchors than fit here means the compound is not selective; fall back. */
#define NSK_QSA_MAXANCHOR 48

static int nsk_qsa_collect_anchors(JSContext *ctx, dom_node *node,
		nsk_qsa_compound *c, dom_node *scope,
		dom_node **out, int n)
{
	dom_node *child = NULL;

	dom_node_get_first_child(node, &child);
	while (child != NULL) {
		dom_node *next = NULL;
		dom_node_type nt;

		dom_node_get_node_type(child, &nt);
		if (nt == DOM_ELEMENT_NODE) {
			if (nsk_qsa_match_compound(ctx, child, c, scope)) {
				if (n >= NSK_QSA_MAXANCHOR) {
					dom_node_unref(child);
					return -1;
				}
				out[n++] = child;
				dom_node_ref(child);
			}
			n = nsk_qsa_collect_anchors(ctx, child, c, scope,
						    out, n);
			if (n < 0) {
				dom_node_unref(child);
				return -1;
			}
		}
		dom_node_get_next_sibling(child, &next);
		dom_node_unref(child);
		child = next;
	}
	return n;
}

/* Is `n` inside the subtree of any of anchors[0..count)? */
static bool nsk_qsa_under_anchor(dom_node *n, dom_node **anchors, int count)
{
	dom_node *p = NULL;
	bool found = false;

	dom_node_get_parent_node(n, &p);
	while (p != NULL && !found) {
		dom_node *pp = NULL;
		int i;

		for (i = 0; i < count; i++) {
			if (anchors[i] == p) {
				found = true;
				break;
			}
		}
		if (!found)
			dom_node_get_parent_node(p, &pp);
		dom_node_unref(p);
		p = pp;
	}
	return found;
}

/* The anchored walk described above. Returns false when it does not apply
 * (the caller then does the plain walk). */
static bool nsk_qsa_walk_anchored(JSContext *ctx, dom_node *root,
		nsk_qsa_group *grp, int ngrp, bool first_only,
		JSValueConst arr_idx, uint32_t *count, dom_node *scope)
{
	nsk_qsa_compound *c0;
	dom_node *anchors[NSK_QSA_MAXANCHOR];
	int na, i;

	if (ngrp != 1 || grp[0].ncomp < 2)
		return false;
	c0 = &grp[0].comp[0];
	if ((c0->n_cls == 0 && c0->id[0] == '\0') || c0->never || c0->scope)
		return false;
	if (grp[0].comp[1].comb != ' ' && grp[0].comp[1].comb != '>')
		return false;

	/* The query root itself may be the anchor -- `root.querySelectorAll(
	 * "#root > code")` matches root's children, since the ancestors of
	 * the root take part in matching even though the root is never a
	 * result. Every anchor below it lies in its subtree, so the plain
	 * walk from the root is the anchored walk in that case. */
	{
		dom_node_type rt;

		dom_node_get_node_type(root, &rt);
		if (rt == DOM_ELEMENT_NODE &&
		    nsk_qsa_match_compound(ctx, root, c0, scope))
			return false;
	}

	na = nsk_qsa_collect_anchors(ctx, root, c0, scope, anchors, 0);
	if (na < 0)
		return false;

	for (i = 0; i < na; i++) {
		if (!nsk_qsa_under_anchor(anchors[i], anchors, i)) {
			nsk_qsa_walk(ctx, anchors[i], grp, ngrp, first_only,
				     arr_idx, count, scope);
		}
		if (first_only && *count > 0)
			break;
	}
	for (i = 0; i < na; i++)
		dom_node_unref(anchors[i]);
	return true;
}

/* Which selector a page runs MOST OFTEN, as opposed to slowest.
 *
 * QSASLOW below names any single call over 20 ms, which is what found
 * Optimizely's 29 ms document walks. It is blind to the other shape of the
 * same bill: cnn.com's 2026-09-04 load spent 129 s inside ONE
 * ResizeObserver callback that made 468k querySelectorAll calls of ~0.1 ms
 * each -- not one of them slow, together half the load, and the log could
 * not say what any of them asked for.
 *
 * The table lives in qjs_prof.c, next to the other profiling tables, with
 * the dump (QSATOP) that Window.bnd's slow-dispatch report calls.
 */
extern void nsk_qsa_census(const char *sel, size_t sel_len, int first_only,
			   unsigned int hits);

JSValue nsk_query_selector(JSContext *ctx, dom_node *root,
		const char *sel, size_t sel_len, bool first_only)
{
	nsk_qsa_group *grp;
	int ngrp = 0;
	JSValue arr_idx;
	uint32_t count = 0;
#ifdef _KOLIBRIOS
	/* Which selectors a page pays for. cnn.com's Optimizely made 9.4k
	 * querySelectorAll calls of ~30 ms each and the log could not say
	 * what they asked; a full walk costs the same for "#id" and for
	 * "[data-x] > a", and only the text says which index would help.
	 * 10 ms clock, so only calls that clearly cross it; budgeted. */
	static int qsa_slow_budget = 80;
	uint64_t qt0 = 0;

	nsu_getmonotonic_ms(&qt0);
#endif

	grp = nsk_qsa_parse_list(sel, sel_len, &ngrp);

	arr_idx = JS_NewArray(ctx);
	if (JS_IsException(arr_idx)) {
		nsk_qsa_free_list(grp, ngrp);
		return arr_idx;
	}
	if (grp != NULL && root != NULL &&
	    !nsk_qsa_walk_anchored(ctx, root, grp, ngrp, first_only,
				   arr_idx, &count, root))
		nsk_qsa_walk(ctx, root, grp, ngrp, first_only, arr_idx,
			     &count, root);
	nsk_qsa_free_list(grp, ngrp);

#ifdef _KOLIBRIOS
	{
		uint64_t qt1 = 0;

		nsu_getmonotonic_ms(&qt1);
		nsk_qsa_census(sel, sel_len, first_only ? 1 : 0,
			       (unsigned int) count);
		if (qt1 - qt0 >= 20 && qsa_slow_budget > 0) {
			char b[200];

			qsa_slow_budget--;
			snprintf(b, sizeof(b),
				 "QSASLOW ms=%u hits=%u first=%d sel=%.*s\n",
				 (unsigned) (qt1 - qt0), (unsigned) count,
				 first_only ? 1 : 0,
				 (int) (sel_len > 120 ? 120 : sel_len), sel);
			nsk_log(b);
		}
	}
#endif

	if (first_only) {
		JSValue r = count > 0 ? JS_GetPropertyUint32(ctx, arr_idx, 0)
				      : JS_NULL;
		JS_FreeValue(ctx, arr_idx);
		return r;
	}
	nsk_list_finish(ctx, arr_idx);
	return arr_idx;
}

/* ---- blank documents ---- */

static dom_exception nsk_append_new(struct dom_document *doc,
				    struct dom_node *parent, dom_string *name,
				    struct dom_node **out)
{
	struct dom_html_element *el = NULL;
	struct dom_node *spare = NULL;
	dom_exception exc;

	exc = dom_document_create_element_ns(doc,
			corestring_dom_html_namespace, name, &el);
	if (exc != DOM_NO_ERR) {
		return exc;
	}
	exc = dom_node_append_child(parent, el, &spare);
	if (spare != NULL) {
		dom_node_unref(spare);
	}
	if (exc == DOM_NO_ERR && out != NULL) {
		*out = (struct dom_node *)el;
	} else {
		dom_node_unref(el);
	}
	return exc;
}

/* exported interface documented in qjs_dom.h */
dom_exception nsk_new_html_document(dom_string *title,
				    struct dom_document **out)
{
	struct dom_document *doc = NULL;
	struct dom_document_type *doctype = NULL;
	struct dom_node *html = NULL, *head = NULL, *t = NULL, *spare = NULL;
	dom_exception exc;

	*out = NULL;
	exc = dom_implementation_create_document(DOM_IMPLEMENTATION_HTML,
			NULL, NULL, NULL, NULL, NULL, &doc);
	if (exc != DOM_NO_ERR) {
		return exc;
	}
	exc = dom_implementation_create_document_type("html", NULL, NULL,
						      &doctype);
	if (exc == DOM_NO_ERR) {
		exc = dom_node_append_child(doc, doctype, &spare);
		if (spare != NULL) {
			dom_node_unref(spare);
		}
		dom_node_unref(doctype);
	}
	if (exc == DOM_NO_ERR) {
		exc = nsk_append_new(doc, (struct dom_node *)doc,
				     corestring_dom_HTML, &html);
	}
	if (exc == DOM_NO_ERR) {
		exc = nsk_append_new(doc, html, corestring_dom_HEAD, &head);
	}
	if (exc == DOM_NO_ERR && title != NULL) {
		exc = nsk_append_new(doc, head, corestring_dom_TITLE, &t);
		if (exc == DOM_NO_ERR) {
			exc = dom_node_set_text_content(t, title);
		}
	}
	if (exc == DOM_NO_ERR) {
		exc = nsk_append_new(doc, html, corestring_dom_BODY, NULL);
	}
	if (t != NULL) {
		dom_node_unref(t);
	}
	if (head != NULL) {
		dom_node_unref(head);
	}
	if (html != NULL) {
		dom_node_unref(html);
	}
	if (exc != DOM_NO_ERR) {
		dom_node_unref(doc);
		return exc;
	}
	*out = doc;
	return DOM_NO_ERR;
}

/* ---- live element collections --------------------------------------------
 *
 * getElementsByClassName and getElementsByName both answered with a plain JS
 * array built by the selector walker above -- a static snapshot, where the
 * spec asks for a live HTMLCollection and a live NodeList. That was a
 * deliberate trade while a live list was expensive: libdom's NodeList and
 * HTMLCollection re-walked the subtree from the root on every .length and
 * every [i]. Both were given a memoised walk on 2026-08-30 (libdom
 * core/nodelist.c, html/html_collection.c), stamped with a document
 * generation that every tree change and every attribute write bumps, so the
 * live version now costs about what the snapshot did -- and a page that
 * holds the collection and mutates the tree sees the mutation, which a
 * snapshot never did.
 *
 * libdom names a collection per HTML DOM member (images, forms, rows...) and
 * has none for these two; dom_html_collection_create_by_class_name() and
 * _by_attribute() are the general form, added for this. Everything from
 * there down -- the proxy that makes coll[i] work, namedItem, the iterator --
 * is what table.rows already goes through.
 *
 * getElementsByName is specified as a NodeList rather than an HTMLCollection.
 * It is one here because that is the live list libdom can express with a
 * predicate; the difference a page can see is `instanceof NodeList` and the
 * constructor name. forEach and for..of work on both (polyfill.js defines
 * forEach on either prototype, and makeListProxy supplies @@iterator).
 */

/**
 * Hand a live collection to JS, wrapped so that coll[i] works.
 *
 * Takes over the caller's reference on \a coll. Returns 1 with the wrapper
 * on the stack, or 0 -- which the caller must turn into something a script
 * can still read .length off.
 */
JSValue nsk_collection(JSContext *ctx, struct dom_html_collection *coll)
{
	JSValue r = nsq_html_collection___new(ctx, coll);

	dom_html_collection_unref(coll);
	return r;
}

JSValue nsk_form_controls_collection(JSContext *ctx,
				     struct dom_html_collection *coll)
{
	JSValue r = nsq_html_form_controls_collection___new(ctx, coll);

	dom_html_collection_unref(coll);
	return r;
}

/**
 * The empty list these fall back to when a collection cannot be built.
 *
 * Every caller of getElementsByClassName reads .length or indexes straight
 * away, so returning undefined would turn an allocation failure into a
 * TypeError in page code. An empty list is the same answer the snapshot
 * version gave for a root it could not walk.
 */
static JSValue nsk_empty_list(JSContext *ctx)
{
	JSValue arr = JS_NewArray(ctx);

	if (!JS_IsException(arr))
		nsk_list_finish(ctx, arr);
	return arr;
}

/**
 * getElementsByClassName(): descendants carrying all the named classes.
 *
 * The argument is a whitespace-separated list and an element must have every
 * name in it. libdom does the splitting and the matching, against the
 * element's pre-separated class list -- so, unlike the selector compound
 * this used to build, there is no cap on how many names may be asked for and
 * no truncation of a long one. An empty or whitespace-only argument matches
 * nothing, per spec.
 */
JSValue nsk_get_elements_by_class_name(JSContext *ctx,
		dom_node *root, const char *names, size_t names_len)
{
	struct dom_html_collection *coll = NULL;
	dom_string *str = NULL;
	dom_exception exc;

	if (root == NULL)
		return nsk_empty_list(ctx);

	if (dom_string_create((const uint8_t *)names, names_len,
			      &str) != DOM_NO_ERR)
		return nsk_empty_list(ctx);

	exc = dom_html_collection_create_by_class_name(root, str, &coll);
	dom_string_unref(str);

	if (exc != DOM_NO_ERR || coll == NULL)
		return nsk_empty_list(ctx);

	return nsk_collection(ctx, coll);
}

/**
 * getElementsByName(): descendants whose name attribute is `name`.
 *
 * HTML matches on any element carrying the attribute, not just form
 * controls, and compares the value exactly.
 */
JSValue nsk_get_elements_by_name(JSContext *ctx, dom_node *root,
		const char *name, size_t name_len)
{
	struct dom_html_collection *coll = NULL;
	dom_string *str = NULL;
	dom_exception exc;

	if (root == NULL)
		return nsk_empty_list(ctx);

	if (dom_string_create((const uint8_t *)name, name_len,
			      &str) != DOM_NO_ERR)
		return nsk_empty_list(ctx);

	exc = dom_html_collection_create_by_attribute(root, corestring_dom_name,
						      str, &coll);
	dom_string_unref(str);

	if (exc != DOM_NO_ERR || coll == NULL)
		return nsk_empty_list(ctx);

	return nsk_collection(ctx, coll);
}

/* ---- ChildNode / ParentNode ----------------------------------------------
 *
 * DOM 4.2.6 and 4.2.8 hang the same insertion operations off several
 * interfaces: remove(), before(), after() and replaceWith() on anything with a
 * parent (Element, CharacterData), append() and prepend() on anything that can
 * hold children (Element, Document, DocumentFragment).
 *
 * They share the two things worth writing carefully -- the variadic
 * "(Node or DOMString)..." argument list, where a string means a Text node in
 * the context node's document, and picking an insertion point that ignores the
 * nodes being inserted -- so they are driven from here rather than open-coded
 * per binding.
 */

static void nsk_mixin_release(dom_node **nodes, int count)
{
	int i;

	if (nodes == NULL)
		return;

	for (i = 0; i < count; i++) {
		if (nodes[i] != NULL)
			dom_node_unref(nodes[i]);
	}
	free(nodes);
}

/**
 * Turn this call's arguments into nodes.
 *
 * Every node in the returned array carries a reference the caller must drop
 * with nsk_mixin_release(). Returns the number collected, or -1 on failure
 * (in which case nothing is allocated).
 */
static int nsk_mixin_collect(JSContext *ctx, dom_node *ctxnode,
			     int argc, JSValueConst *argv,
			     dom_node ***nodes_out)
{
	dom_node **nodes;
	dom_document *doc = NULL;
	int i;

	*nodes_out = NULL;

	if (argc <= 0)
		return 0;

	nodes = calloc((size_t)argc, sizeof(*nodes));
	if (nodes == NULL)
		return -1;

	for (i = 0; i < argc; i++) {
		node_private_t *np = nsq_unwrap(argv[i], NSQ_CLASS_NODE);

		if (np != NULL) {
			if (np->node == NULL)
				goto fail;

			nodes[i] = np->node;
			dom_node_ref(nodes[i]);
		} else {
			dom_string *str;
			dom_node *text = NULL;

			/* The document is only needed once a string turns up,
			 * so it is fetched lazily -- append(el) must work on a
			 * node that has been created but not yet adopted. */
			if (doc == NULL &&
			    dom_node_get_owner_document(ctxnode,
							&doc) != DOM_NO_ERR)
				goto fail;
			if (doc == NULL)
				goto fail;

			if (nsq_to_dom_string(ctx, argv[i], &str) != 0)
				goto fail;

			if (dom_document_create_text_node(doc, str,
							  &text) != DOM_NO_ERR) {
				dom_string_unref(str);
				goto fail;
			}
			dom_string_unref(str);
			nodes[i] = text;	/* the create gave us the ref */
		}
	}

	if (doc != NULL)
		dom_node_unref(doc);

	*nodes_out = nodes;
	return argc;

fail:
	if (doc != NULL)
		dom_node_unref(doc);
	nsk_mixin_release(nodes, argc);
	return -1;
}

static bool nsk_mixin_is_arg(dom_node *node, dom_node **nodes, int count)
{
	int i;

	for (i = 0; i < count; i++) {
		if (nodes[i] == node)
			return true;
	}
	return false;
}

/**
 * Insert every collected node into `parent`, in order, before `ref`.
 *
 * A NULL `ref` appends. Nodes already in the tree are moved, which is what
 * insert-before means for them.
 */
static void nsk_mixin_insert(dom_node *parent, dom_node *ref,
			     dom_node **nodes, int count)
{
	int i;

	for (i = 0; i < count; i++) {
		dom_node *spare = NULL;

		if (nodes[i] == NULL || nodes[i] == ref)
			continue;

		if (dom_node_insert_before(parent, nodes[i], ref,
					   &spare) != DOM_NO_ERR)
			continue;
		if (spare != NULL)
			dom_node_unref(spare);
	}
}

/** ChildNode.remove() */
JSValue nsk_child_node_remove(JSContext *ctx, dom_node *node)
{
	dom_node *parent = NULL;
	dom_node *spare = NULL;

	(void)ctx;

	if (dom_node_get_parent_node(node, &parent) != DOM_NO_ERR ||
	    parent == NULL)
		return JS_UNDEFINED;

	if (dom_node_remove_child(parent, node, &spare) == DOM_NO_ERR &&
	    spare != NULL)
		dom_node_unref(spare);

	dom_node_unref(parent);
	return JS_UNDEFINED;
}

/** ChildNode.before(), .after() and .replaceWith() */
JSValue nsk_child_node_insert(JSContext *ctx, dom_node *node,
			      bool after, bool replace,
			      int argc, JSValueConst *argv)
{
	dom_node *parent = NULL;
	dom_node *ref = NULL;
	dom_node **nodes = NULL;
	int count;

	/* An unparented node has nowhere to put anything, and the spec makes
	 * that a silent no-op rather than an error. */
	if (dom_node_get_parent_node(node, &parent) != DOM_NO_ERR ||
	    parent == NULL)
		return JS_UNDEFINED;

	count = nsk_mixin_collect(ctx, node, argc, argv, &nodes);
	if (count < 0) {
		dom_node_unref(parent);
		return JS_HasException(ctx) ? JS_EXCEPTION : JS_UNDEFINED;
	}

	if (after || replace) {
		/* The viable next sibling: the first one that is not itself
		 * being inserted, since those are about to move. */
		if (dom_node_get_next_sibling(node, &ref) != DOM_NO_ERR)
			ref = NULL;

		while (ref != NULL && nsk_mixin_is_arg(ref, nodes, count)) {
			dom_node *next = NULL;

			if (dom_node_get_next_sibling(ref, &next) != DOM_NO_ERR)
				next = NULL;
			dom_node_unref(ref);
			ref = next;
		}
	} else {
		ref = node;
		dom_node_ref(ref);
	}

	/* replaceWith() takes the node out first, and only when it is not one
	 * of its own arguments. `x.replaceWith(x)` is a no-op in every browser
	 * -- the spec converts the arguments into a fragment, which moves x
	 * out, and then inserts that fragment before x's viable next sibling,
	 * i.e. right back where it was. Here the reference was x itself, the
	 * insert skipped x as "already at the reference", and the removal
	 * afterwards deleted it: the node simply vanished. adobe.com's milo
	 * decorates every footer link with `link.replaceWith(decorate(link))`,
	 * where decorate() returns the same <a> with a class added, so each
	 * footer column kept its <li>s and lost every link in them. Removing
	 * while `parent` still holds it; an argument that was an ancestor
	 * makes the removal fail harmlessly, as before. */
	if (replace && nsk_mixin_is_arg(node, nodes, count) == false) {
		dom_node *spare = NULL;

		if (dom_node_remove_child(parent, node, &spare) == DOM_NO_ERR &&
		    spare != NULL)
			dom_node_unref(spare);
	}

	nsk_mixin_insert(parent, ref, nodes, count);

	if (ref != NULL)
		dom_node_unref(ref);
	nsk_mixin_release(nodes, count);
	dom_node_unref(parent);
	return JS_UNDEFINED;
}

/** ParentNode.append() and .prepend() */
JSValue nsk_parent_node_insert(JSContext *ctx, dom_node *parent,
			       bool prepend, int argc, JSValueConst *argv)
{
	dom_node *ref = NULL;
	dom_node **nodes = NULL;
	int count;

	count = nsk_mixin_collect(ctx, parent, argc, argv, &nodes);
	if (count < 0)
		return JS_HasException(ctx) ? JS_EXCEPTION : JS_UNDEFINED;

	if (prepend && dom_node_get_first_child(parent, &ref) != DOM_NO_ERR)
		ref = NULL;

	nsk_mixin_insert(parent, ref, nodes, count);

	if (ref != NULL)
		dom_node_unref(ref);
	nsk_mixin_release(nodes, count);
	return JS_UNDEFINED;
}

/* ---- URL decomposition ---------------------------------------------------
 *
 * The URL spec gives HTMLAnchorElement, HTMLAreaElement, Location and URL the
 * same set of component accessors. Location has its own copy because every
 * assignment there is a navigation; everything else only reads and rewrites a
 * URL, which is what these two helpers do.
 */


/**
 * Push one component of `url` as the URL spec spells it.
 *
 * Two kinds of value here. href, origin and host span more than one component
 * and want nsurl's serialiser, which puts the "://" and the ":" between host
 * and port in the right places. The rest are single components and must NOT go
 * through it: nsurl_get() prefixes a lone port or password with ':'
 * unconditionally (unlike the query and fragment marks, which it only adds
 * when the neighbours are present), so asking it for NSURL_PORT alone answers
 * ":8080" where the spec says "8080". Those come from nsurl_get_component(),
 * which is the raw value, and the punctuation the spec *does* want -- protocol
 * is "https:", search is "?a=1", hash is "#top" -- is added here.
 */
JSValue nsk_push_url_part(JSContext *ctx, nsurl *url,
				   enum nsk_url_part part)
{
	nsurl_component multi = 0;
	lwc_string *comp = NULL;
	const char *prefix = NULL;

	if (url == NULL) {
		return JS_NewStringLen(ctx, "", 0);
	}

	switch (part) {
	case NSK_URL_HREF:	multi = NSURL_WITH_FRAGMENT;		break;
	case NSK_URL_ORIGIN:	multi = NSURL_SCHEME | NSURL_HOST |
					NSURL_PORT;			break;
	case NSK_URL_HOST:	multi = NSURL_HOST | NSURL_PORT;	break;
	default:							break;
	}

	if (multi != 0) {
		char *s = NULL;
		size_t l = 0;

		nsurl_get(url, multi, &s, &l);
		JSValue r = JS_NewStringLen(ctx, s == NULL ? "" : s,
					    s == NULL ? 0 : l);
		free(s);
		return r;
	}

	switch (part) {
	case NSK_URL_PROTOCOL:	comp = nsurl_get_component(url, NSURL_SCHEME);
									break;
	case NSK_URL_USERNAME:	comp = nsurl_get_component(url, NSURL_USERNAME);
									break;
	case NSK_URL_PASSWORD:	comp = nsurl_get_component(url, NSURL_PASSWORD);
									break;
	case NSK_URL_HOSTNAME:	comp = nsurl_get_component(url, NSURL_HOST);
									break;
	case NSK_URL_PORT:	comp = nsurl_get_component(url, NSURL_PORT);
									break;
	case NSK_URL_PATHNAME:	comp = nsurl_get_component(url, NSURL_PATH);
									break;
	case NSK_URL_SEARCH:	comp = nsurl_get_component(url, NSURL_QUERY);
				prefix = "?";				break;
	case NSK_URL_HASH:
	default:		comp = nsurl_get_component(url, NSURL_FRAGMENT);
				prefix = "#";				break;
	}

	if (comp == NULL || lwc_string_length(comp) == 0) {
		/* An absent component is the empty string, not bare
		 * punctuation. */
		if (comp != NULL)
			lwc_string_unref(comp);
		return JS_NewStringLen(ctx, "", 0);
	}

	{
		size_t cl = lwc_string_length(comp);
		char *b = malloc(cl + 2);
		JSValue r;

		if (b == NULL) {
			lwc_string_unref(comp);
			return JS_ThrowOutOfMemory(ctx);
		}
		if (prefix != NULL) {
			b[0] = prefix[0];
			memcpy(b + 1, lwc_string_data(comp), cl);
			cl++;
		} else if (part == NSK_URL_PROTOCOL) {
			memcpy(b, lwc_string_data(comp), cl);
			b[cl++] = ':';
		} else {
			memcpy(b, lwc_string_data(comp), cl);
		}
		r = JS_NewStringLen(ctx, b, cl);
		free(b);
		lwc_string_unref(comp);
		return r;
	}
}

/**
 * Rebuild `url` with one component replaced by `value`.
 *
 * query and fragment can each be expressed as a relative reference, so they go
 * through nsurl_join and get RFC 3986's own resolution. The rest are
 * substituted into the components directly and the result parsed back, which
 * validates and normalises it rather than trusting the caller.
 *
 * The path could be written as a relative reference too, but must not be:
 * resolving "/other" against "http://h/a/b?x=1" drops the query, because RFC
 * 3986 gives a reference with a path and no query an empty one -- while the
 * URL spec says assigning pathname leaves query and fragment alone. That is
 * the difference between the two specs, not a detail, and it is why the path
 * is substituted rather than joined.
 *
 * Returns NULL if the assignment cannot be made, which the spec treats as a
 * no-op rather than an error.
 */
nsurl *nsk_url_with_part(nsurl *url, enum nsk_url_part part,
				const char *value)
{
	lwc_string *comp[8] = { NULL };
	const char *scheme, *user, *pass, *host, *port, *path, *query, *frag;
	char *host_buf = NULL;
	char *path_buf = NULL;
	char *built = NULL;
	nsurl *out = NULL;
	size_t len;
	int i;

	if (url == NULL || value == NULL)
		return NULL;

	switch (part) {
	case NSK_URL_HREF:
		nsurl_create(value, &out);
		return out;

	case NSK_URL_SEARCH:
	case NSK_URL_HASH: {
		const char sep = (part == NSK_URL_SEARCH) ? '?' : '#';
		char *rel;

		/* The separator is optional in the assigned value. */
		while (*value == sep)
			value++;

		rel = malloc(strlen(value) + 2);
		if (rel == NULL)
			return NULL;
		rel[0] = sep;
		strcpy(rel + 1, value);

		if (nsurl_join(url, rel, &out) != NSERROR_OK)
			out = NULL;
		free(rel);
		return out;
	}

	default:
		break;
	}

	comp[0] = nsurl_get_component(url, NSURL_SCHEME);
	comp[1] = nsurl_get_component(url, NSURL_USERNAME);
	comp[2] = nsurl_get_component(url, NSURL_PASSWORD);
	comp[3] = nsurl_get_component(url, NSURL_HOST);
	comp[4] = nsurl_get_component(url, NSURL_PORT);
	comp[5] = nsurl_get_component(url, NSURL_PATH);
	comp[6] = nsurl_get_component(url, NSURL_QUERY);
	comp[7] = nsurl_get_component(url, NSURL_FRAGMENT);

	scheme = comp[0] ? lwc_string_data(comp[0]) : "";
	user   = comp[1] ? lwc_string_data(comp[1]) : NULL;
	pass   = comp[2] ? lwc_string_data(comp[2]) : NULL;
	host   = comp[3] ? lwc_string_data(comp[3]) : "";
	port   = comp[4] ? lwc_string_data(comp[4]) : NULL;
	path   = comp[5] ? lwc_string_data(comp[5]) : "/";
	query  = comp[6] ? lwc_string_data(comp[6]) : NULL;
	frag   = comp[7] ? lwc_string_data(comp[7]) : NULL;

	switch (part) {
	case NSK_URL_PROTOCOL:
		scheme = value;
		break;

	case NSK_URL_USERNAME:
		user = (*value == '\0') ? NULL : value;
		break;

	case NSK_URL_PASSWORD:
		pass = (*value == '\0') ? NULL : value;
		break;

	case NSK_URL_PORT:
		port = (*value == '\0') ? NULL : value;
		break;

	case NSK_URL_PATHNAME:
		/* nsurl stores the path with its leading '/', and the URL
		 * spec parses the assigned value as a path whether or not the
		 * caller wrote one. */
		if (value[0] == '/') {
			path = value;
		} else {
			path_buf = malloc(strlen(value) + 2);
			if (path_buf == NULL)
				goto out;
			path_buf[0] = '/';
			strcpy(path_buf + 1, value);
			path = path_buf;
		}
		break;

	case NSK_URL_HOSTNAME:
	case NSK_URL_HOST:
	default:
		host_buf = strdup(value);
		if (host_buf == NULL)
			goto out;
		host = host_buf;
		/* host takes "example.org:8080"; hostname is the host alone,
		 * so a port wrongly included there is dropped. */
		{
			char *colon = strchr(host_buf, ':');

			if (colon != NULL) {
				*colon = '\0';
				if (part == NSK_URL_HOST) {
					port = (colon[1] == '\0') ? NULL :
						colon + 1;
				}
			}
		}
		break;
	}

	/* A URL with no host cannot grow one this way, and one with a host
	 * must keep it: either would produce something nsurl_create rejects
	 * or, worse, silently reinterprets. */
	if (*scheme == '\0' || *host == '\0')
		goto out;

	len = strlen(scheme) + 3 + strlen(host) + strlen(path) + 1;
	len += user ? strlen(user) + 1 : 0;
	len += pass ? strlen(pass) + 1 : 0;
	len += port ? strlen(port) + 1 : 0;
	len += query ? strlen(query) + 1 : 0;
	len += frag ? strlen(frag) + 1 : 0;

	built = malloc(len);
	if (built == NULL)
		goto out;

	strcpy(built, scheme);
	strcat(built, "://");
	if (user != NULL) {
		strcat(built, user);
		if (pass != NULL) {
			strcat(built, ":");
			strcat(built, pass);
		}
		strcat(built, "@");
	}
	strcat(built, host);
	if (port != NULL) {
		strcat(built, ":");
		strcat(built, port);
	}
	strcat(built, path);
	if (query != NULL) {
		strcat(built, "?");
		strcat(built, query);
	}
	if (frag != NULL) {
		strcat(built, "#");
		strcat(built, frag);
	}

	if (nsurl_create(built, &out) != NSERROR_OK)
		out = NULL;

out:
	free(built);
	free(host_buf);
	free(path_buf);
	for (i = 0; i < 8; i++) {
		if (comp[i] != NULL)
			lwc_string_unref(comp[i]);
	}
	return out;
}

/* ---- href elements -------------------------------------------------------
 *
 * html.idl says both "HTMLAnchorElement implements URLUtils" and
 * "HTMLAreaElement implements URLUtils": <a> and <area> expose the same
 * decomposition over the same href attribute, so they share it here.
 */
/* dom_string_data() is not guaranteed NUL-terminated, and nsurl's API is all
 * C strings. */
static char *nsk_dom_string_dup(dom_string *s)
{
	size_t len = dom_string_byte_length(s);
	char *z = malloc(len + 1);

	if (z == NULL)
		return NULL;

	memcpy(z, dom_string_data(s), len);
	z[len] = '\0';
	return z;
}

/**
 * The absolute URL the named attribute denotes, resolved against the node's
 * base, or NULL if the attribute is absent or will not parse.
 *
 * Caller owns the returned reference.
 */
static nsurl *nsk_doc_base_url(dom_node *node);

nsurl *nsk_attr_url(dom_node *node, dom_string *attr)
{
	dom_string *href = NULL;
	dom_string *base = NULL;
	char *href_z = NULL;
	char *base_z = NULL;
	nsurl *base_url = NULL;
	nsurl *out = NULL;

	if (dom_element_get_attribute(node, attr,
				      &href) != DOM_NO_ERR || href == NULL)
		return NULL;

	/* The document's base URL, <base href> and all -- libdom's baseURI is
	 * the document's address and knows nothing of <base>. */
	base_url = nsk_doc_base_url(node);
	if (base_url != NULL) {
		href_z = nsk_dom_string_dup(href);
		if (href_z != NULL &&
		    nsurl_join(base_url, href_z, &out) != NSERROR_OK)
			out = NULL;
		goto out;
	}

	if (dom_node_get_base(node, &base) != DOM_NO_ERR || base == NULL)
		goto out;

	href_z = nsk_dom_string_dup(href);
	base_z = nsk_dom_string_dup(base);
	if (href_z == NULL || base_z == NULL)
		goto out;

	if (nsurl_create(base_z, &base_url) != NSERROR_OK)
		goto out;

	if (nsurl_join(base_url, href_z, &out) != NSERROR_OK)
		out = NULL;

out:
	if (base_url != NULL)
		nsurl_unref(base_url);
	free(href_z);
	free(base_z);
	if (base != NULL)
		dom_string_unref(base);
	dom_string_unref(href);
	return out;
}

/**
 * The absolute URL an anchor denotes, or NULL if it has no usable href.
 *
 * Caller owns the returned reference.
 */
static nsurl *nsk_hrefel_url(dom_node *node)
{
	return nsk_attr_url(node, corestring_dom_href);
}

/**
 * The base URL of NODE's document -- htmlc->base_url, which is what the rest
 * of the browser resolves against -- or NULL (a document with no content
 * behind it, or a <base> element), and the caller falls back to libdom's
 * baseURI.
 *
 * libdom answers baseURI with the document's address and ignores <base>
 * entirely, so a.href, area.href and source.src came out wrong on every page
 * with a <base> -- music.youtube.com's `<base href="/">` among them: a track
 * link written `watch?v=...` read back from /channel/UC... as
 * /channel/watch?v=..., and the router pushed exactly that (2026-09-21).
 *
 * The content is found through the document's own user data, as form.c does,
 * rather than through the global Window: a prototype getter can run in the
 * heap realm, whose global has no Window at all.
 *
 * Caller owns the returned reference.
 */
static nsurl *nsk_doc_base_url(dom_node *node)
{
	dom_document *doc = NULL;
	html_content *htmlc = NULL;
	dom_html_element_type tag;
	nsurl *base = NULL;

	/* <base> itself resolves against the document's ADDRESS, which is
	 * what libdom's baseURI is (see HTMLBaseElement.bnd); against its own
	 * result, a relative <base href="sub/"> would read back doubled. */
	if (dom_html_element_get_tag_type(node, &tag) == DOM_NO_ERR &&
	    tag == DOM_HTML_ELEMENT_TYPE_BASE)
		return NULL;

	if (dom_node_get_owner_document(node, &doc) != DOM_NO_ERR ||
	    doc == NULL)
		return NULL;

	if (dom_node_get_user_data((dom_node *) doc,
			corestring_dom___ns_key_html_content_data,
			&htmlc) == DOM_NO_ERR &&
	    htmlc != NULL && htmlc->base_url != NULL)
		base = nsurl_ref(htmlc->base_url);
	dom_node_unref(doc);
	return base;
}

/**
 * Push a content attribute as a plain string, absent reading as "".
 *
 * For the elements libdom types as a bare dom_html_element there are no
 * generated dom_html_*_element_get_*() accessors to bind against, so the
 * reflection IDL asks for is done here instead.
 */
/**
 * A DOMTokenList over an attribute, cached on the element.
 *
 * relList, sandbox and the rest are all the same object classList is, over a
 * different attribute.  They were undefined, and the usual use is
 * `a.relList.contains('noopener')` -- a TypeError on the very next character.
 *
 * The list is memoised under \a magic so repeated reads return the same
 * object, which is what `SameObject` in the IDL asks for and what code
 * comparing two reads relies on.
 */
/*
 * The one CSSStyleSheet that speaks for a <style>/<link> element, kept on
 * the element's wrapper (which the node map keeps for as long as the node
 * lives): it holds the pending-rule model insertRule() builds, and a
 * scheduled callback folds that back into the element's text, so it needs
 * an identity that outlives one property read.
 */
JSValue nsq_stylesheet(JSContext *ctx, struct dom_node *node)
{
	element_private_t *ep;
	JSValue el, sheet;

	if (node == NULL) {
		return JS_NULL;
	}
	el = nsq_node(ctx, node);
	ep = nsq_unwrap(el, NSQ_CLASS_ELEMENT);
	if (ep == NULL) {
		JS_FreeValue(ctx, el);
		return JS_IsException(el) ? JS_EXCEPTION : JS_NULL;
	}
	if (!JS_IsObject(ep->sheet)) {
		sheet = nsq_css_style_sheet___new(ctx, node);
		if (JS_IsException(sheet)) {
			JS_FreeValue(ctx, el);
			return sheet;
		}
		ep->sheet = sheet;
	}
	sheet = JS_DupValue(ctx, ep->sheet);
	JS_FreeValue(ctx, el);
	return sheet;
}

JSValue nsk_token_list(JSContext *ctx, JSValueConst this_val, dom_node *node,
		       dom_string *attr)
{
	element_private_t *ep = nsq_unwrap(this_val, NSQ_CLASS_ELEMENT);
	dom_tokenlist *tokens;
	dom_token_list_private_t *tp;
	JSAtom key;
	JSValue list;

	if (ep == NULL)
		return JS_UNDEFINED;

	/* [SameObject]: one list per element and attribute, kept by the
	 * element's wrapper */
	if (!JS_IsObject(ep->token_lists)) {
		ep->token_lists = JS_NewObjectProto(ctx, JS_NULL);
		if (JS_IsException(ep->token_lists)) {
			ep->token_lists = JS_UNDEFINED;
			return JS_EXCEPTION;
		}
	}
	key = JS_NewAtomLen(ctx, dom_string_data(attr),
			    dom_string_byte_length(attr));
	list = JS_GetProperty(ctx, ep->token_lists, key);
	if (JS_IsObject(list)) {
		JS_FreeAtom(ctx, key);
		return list;
	}
	JS_FreeValue(ctx, list);

	if (dom_tokenlist_create((dom_element *)node, attr,
				 &tokens) != DOM_NO_ERR) {
		JS_FreeAtom(ctx, key);
		return JS_UNDEFINED;
	}
	list = nsq_dom_settable_token_list___new(ctx, tokens);
	dom_tokenlist_unref(tokens);
	if (JS_IsException(list)) {
		JS_FreeAtom(ctx, key);
		return list;
	}

	/* which attribute the list is over: supports() needs it, and libdom
	 * keeps it with no accessor */
	tp = nsq_unwrap(list, NSQ_CLASS_DOM_TOKEN_LIST);
	if (tp != NULL && tp->attr == NULL)
		tp->attr = dom_string_ref(attr);

	JS_SetProperty(ctx, ep->token_lists, key, JS_DupValue(ctx, list));
	JS_FreeAtom(ctx, key);
	return list;
}

/**
 * The <label> elements associated with a form control.
 *
 * Two ways to associate one: a `for` naming the control's id, or a label
 * that contains it.  Every labelable interface declares this and none
 * implemented it, so the standard "click the control when its label is
 * clicked" and "read the field's own label text" both threw.
 *
 * A plain array, like the other collections in this port.
 */
JSValue nsk_element_labels(JSContext *ctx, dom_node *node)
{
	dom_document *doc = NULL;
	dom_nodelist *labels = NULL;
	dom_string *id = NULL;
	JSValue arr;
	uint32_t out = 0;
	uint32_t len = 0, i;

	arr = JS_NewArray(ctx);
	if (JS_IsException(arr))
		return arr;

	if (node == NULL ||
	    dom_node_get_owner_document(node, &doc) != DOM_NO_ERR ||
	    doc == NULL) {
		return arr;
	}

	if (dom_element_get_attribute((dom_element *)node, corestring_dom_id,
				      &id) != DOM_NO_ERR) {
		id = NULL;
	}

	if (dom_document_get_elements_by_tag_name(doc, corestring_dom_LABEL,
						  &labels) == DOM_NO_ERR &&
	    labels != NULL) {
		if (dom_nodelist_get_length(labels, &len) != DOM_NO_ERR) {
			len = 0;
		}

		for (i = 0; i < len; i++) {
			dom_node *label = NULL;
			dom_string *for_id = NULL;
			bool match = false;

			if (dom_nodelist_item(labels, i, &label) !=
					DOM_NO_ERR || label == NULL) {
				continue;
			}

			if (id != NULL &&
			    dom_element_get_attribute((dom_element *)label,
					corestring_dom_for, &for_id) ==
					DOM_NO_ERR && for_id != NULL) {
				match = dom_string_isequal(for_id, id);
				dom_string_unref(for_id);
			}

			if (!match) {
				/* Wrapping label: walk up from the control. */
				dom_node *up = node;

				dom_node_ref(up);
				while (up != NULL) {
					dom_node *parent = NULL;

					if (up == label) {
						match = true;
						dom_node_unref(up);
						break;
					}
					if (dom_node_get_parent_node(up,
							&parent) != DOM_NO_ERR) {
						parent = NULL;
					}
					dom_node_unref(up);
					up = parent;
				}
			}

			if (match) {
				JS_SetPropertyUint32(ctx, arr, out++,
						     nsq_node(ctx, label));
			}
			dom_node_unref(label);
		}

		dom_nodelist_unref(labels);
	}

	if (id != NULL) {
		dom_string_unref(id);
	}
	dom_node_unref((dom_node *)doc);

	return arr;
}

/**
 * Reflect a boolean IDL attribute onto a content attribute.
 *
 * Presence is the value: setting adds an empty attribute, clearing removes
 * it.  This is what makes `details.open = true` visible to the renderer,
 * which reads the attribute and knows nothing about the IDL property.
 */
void nsk_set_bool_attr(dom_node *node, dom_string *attr, bool on)
{
	if (node == NULL) {
		return;
	}

	if (on) {
		dom_string *empty = NULL;

		if (dom_string_create((const uint8_t *)"", 0, &empty) ==
				DOM_NO_ERR) {
			dom_element_set_attribute((dom_element *)node, attr,
						  empty);
			dom_string_unref(empty);
		}
	} else {
		dom_element_remove_attribute((dom_element *)node, attr);
	}
}

JSValue nsk_reflect_get(JSContext *ctx, dom_node *node, dom_string *attr)
{
	dom_string *val = NULL;

	if (dom_element_get_attribute(node, attr, &val) != DOM_NO_ERR)
		val = NULL;
	return nsq_dom_string_take(ctx, val, false);
}

/** Write a JS value back to a content attribute. */
JSValue nsk_reflect_set(JSContext *ctx, dom_node *node, dom_string *attr,
			JSValueConst v)
{
	dom_string *val = NULL;

	if (nsq_to_dom_string(ctx, v, &val) != 0)
		return JS_EXCEPTION;

	dom_element_set_attribute(node, attr, val);
	dom_string_unref(val);
	return JS_UNDEFINED;
}

/** Push one component of the anchor's URL. */
JSValue nsk_hrefel_get(JSContext *ctx, dom_node *node,
				enum nsk_url_part part)
{
	nsurl *url = nsk_hrefel_url(node);
	JSValue ret;

	if (url == NULL) {
		/* No href, or one that will not parse. The href getter still
		 * owes the caller the literal attribute in the second case;
		 * everything else is the empty string. */
		if (part == NSK_URL_HREF) {
			dom_string *href = NULL;

			if (dom_element_get_attribute(node, corestring_dom_href,
						      &href) == DOM_NO_ERR &&
			    href != NULL) {
				return nsq_dom_string_take(ctx, href, false);
			}
		}
		return JS_NewStringLen(ctx, "", 0);
	}

	ret = nsk_push_url_part(ctx, url, part);
	nsurl_unref(url);
	return ret;
}

/** Rewrite the href attribute so that `part` reads back as `value`. */
JSValue nsk_hrefel_set(JSContext *ctx, dom_node *node,
		       enum nsk_url_part part, JSValueConst v)
{
	nsurl *url;
	nsurl *newurl;
	dom_string *str = NULL;
	size_t slen;
	const char *value = JS_ToCStringLen(ctx, &slen, v);
	const char *access;

	if (value == NULL)
		return JS_EXCEPTION;

	/* href is set verbatim: the attribute is allowed to stay relative,
	 * and an anchor with no href at all gains one this way. */
	if (part == NSK_URL_HREF) {
		if (dom_string_create((const uint8_t *)value, slen,
				      &str) == DOM_NO_ERR) {
			dom_element_set_attribute(node, corestring_dom_href,
						  str);
			dom_string_unref(str);
		}
		JS_FreeCString(ctx, value);
		return JS_UNDEFINED;
	}

	url = nsk_hrefel_url(node);
	if (url == NULL) {
		JS_FreeCString(ctx, value);
		return JS_UNDEFINED;	/* nothing to rewrite; a no-op */
	}

	newurl = nsk_url_with_part(url, part, value);
	nsurl_unref(url);
	JS_FreeCString(ctx, value);
	if (newurl == NULL)
		return JS_UNDEFINED;

	access = nsurl_access(newurl);
	if (dom_string_create((const uint8_t *)access, strlen(access),
			      &str) == DOM_NO_ERR) {
		dom_element_set_attribute(node, corestring_dom_href, str);
		dom_string_unref(str);
	}
	nsurl_unref(newurl);
	return JS_UNDEFINED;
}

/* ---- <progress>, <meter> and <output> ------------------------------------
 *
 * libdom keeps all three as plain HTMLElements, so their whole interface is
 * built here out of attributes. That is enough: every one of the properties
 * below is defined by the spec as a reflection of an attribute (or, for
 * output.value, of the element's text), with a default and a clamp.
 */

/* An element attribute as a double, or `dflt` when absent or not a valid
 * floating-point number. The HTML "valid floating-point number" rules are
 * stricter than strtod (no leading whitespace, no hex, no inf/nan); a string
 * that fails them is the same as an absent attribute. */
double nsk_el_attr_double(struct dom_node *node, dom_string *name,
				 double dflt)
{
	dom_string *val = NULL;
	const char *str;
	char *end = NULL;
	size_t len;
	double d;

	if (dom_element_get_attribute((dom_element *) node, name, &val) !=
			DOM_NO_ERR || val == NULL) {
		return dflt;
	}

	str = (const char *) dom_string_data(val);
	len = dom_string_byte_length(val);

	/* Leading whitespace is not part of a valid floating-point number,
	 * and neither is an empty attribute. */
	if (len == 0 || str[0] == 0x20 || str[0] == 0x09 ||
	    str[0] == 0x0a || str[0] == 0x0d || str[0] == 0x0c) {
		dom_string_unref(val);
		return dflt;
	}

	d = strtod(str, &end);
	if (end == str || end == NULL || (size_t) (end - str) != len) {
		dom_string_unref(val);
		return dflt;
	}
	dom_string_unref(val);

	/* strtod accepts "inf" and "nan"; the HTML grammar does not. */
	if (!(d == d) || d > 1.0e300 || d < -1.0e300) {
		return dflt;
	}

	return d;
}

/* Write a double back to an attribute, in the shortest form a script would
 * recognise: "3" rather than "3.000000". */
void nsk_el_set_attr_double(struct dom_node *node, dom_string *name,
				   double d)
{
	dom_string *val = NULL;
	char buf[40];
	int n;

	if (d == (double) (long) d && d < 1.0e9 && d > -1.0e9) {
		n = snprintf(buf, sizeof(buf), "%ld", (long) d);
	} else {
		n = snprintf(buf, sizeof(buf), "%g", d);
	}
	if (n <= 0) {
		return;
	}

	if (dom_string_create((const uint8_t *) buf, (size_t) n, &val) !=
			DOM_NO_ERR) {
		return;
	}

	dom_element_set_attribute((dom_element *) node, name, val);
	dom_string_unref(val);
}

/* progress.max: strictly positive; a zero or negative `max` attribute falls
 * back to the default of 1, as does an absent one. */
double nsk_progress_max(struct dom_node *node)
{
	double max = nsk_el_attr_double(node, corestring_dom_max, 1.0);

	return max > 0.0 ? max : 1.0;
}

/* Whether the element carries a usable `value` attribute at all. A <progress>
 * without one is INDETERMINATE, which is a different thing from one at zero:
 * position reports -1 and the bar is drawn as a track with no fill. */
bool nsk_el_has_value(struct dom_node *node)
{
	dom_string *val = NULL;
	bool has;

	if (dom_element_get_attribute((dom_element *) node,
			corestring_dom_value, &val) != DOM_NO_ERR || val == NULL) {
		return false;
	}

	has = dom_string_byte_length(val) > 0;
	dom_string_unref(val);

	return has;
}


void nsk_meter_values(struct dom_node *node,
			     struct nsk_meter_values *m)
{
	m->min = nsk_el_attr_double(node, corestring_dom_min, 0.0);
	m->max = nsk_el_attr_double(node, corestring_dom_max, 1.0);
	if (m->max < m->min) {
		m->max = m->min;
	}

	m->value = nsk_el_attr_double(node, corestring_dom_value, 0.0);
	if (m->value < m->min) {
		m->value = m->min;
	}
	if (m->value > m->max) {
		m->value = m->max;
	}

	m->low = nsk_el_attr_double(node, corestring_dom_low, m->min);
	if (m->low < m->min) {
		m->low = m->min;
	}
	if (m->low > m->max) {
		m->low = m->max;
	}

	m->high = nsk_el_attr_double(node, corestring_dom_high, m->max);
	if (m->high < m->low) {
		m->high = m->low;
	}
	if (m->high > m->max) {
		m->high = m->max;
	}

	m->optimum = nsk_el_attr_double(node, corestring_dom_optimum,
					(m->min + m->max) / 2.0);
	if (m->optimum < m->min) {
		m->optimum = m->min;
	}
	if (m->optimum > m->max) {
		m->optimum = m->max;
	}
}



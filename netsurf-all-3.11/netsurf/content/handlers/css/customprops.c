/*
 * Copyright 2026 NetSurf KolibriOS port
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * Minimal CSS Custom Properties (var()) resolver -- see customprops.h.
 */

#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <ctype.h>

#include <libcss/select.h>

#include "content/handlers/css/customprops.h"
/* The fused rewrite pass at the end of this file runs the gradient rewrite
 * alongside the others, one offset at a time. */
#include "content/handlers/html/gradient.h"

/* Safety limits: don't attempt to process pathologically large sheets and
 * bound the number of substitution passes (each pass resolves one more level
 * of var() nesting via fallbacks). */
#define CP_MAX_SRC   (8u * 1024u * 1024u)
#define CP_MAX_PASS  8

/* --- growable byte buffer ------------------------------------------------ */

struct cp_buf {
	char *data;
	size_t len;
	size_t cap;
};

static int cp_buf_reserve(struct cp_buf *b, size_t extra)
{
	if (b->len + extra + 1 > b->cap) {
		size_t nc = b->cap ? b->cap : 1024;
		char *nd;
		while (nc < b->len + extra + 1)
			nc *= 2;
		nd = realloc(b->data, nc);
		if (nd == NULL)
			return -1;
		b->data = nd;
		b->cap = nc;
	}
	return 0;
}

static int cp_buf_add(struct cp_buf *b, const char *s, size_t n)
{
	if (n == 0)
		return 0;
	if (cp_buf_reserve(b, n) != 0)
		return -1;
	memcpy(b->data + b->len, s, n);
	b->len += n;
	b->data[b->len] = '\0';
	return 0;
}

/* --- definition map ------------------------------------------------------ */

struct cp_def {
	char *name;		/* malloc'd copy (map outlives the source) */
	size_t namelen;
	char *val;		/* malloc'd, NUL-terminated, resolvable in place */
	size_t vallen;
	char *raw;		/* \a val as it was collected, before any
				 * cp_resolve_map() substituted var() away in
				 * place. The collector is incremental (a sheet
				 * is scanned once per document, not once per
				 * selection-context build), so the raw text is
				 * the only way back: a def whose reference was
				 * undefined when it was first scanned must be
				 * re-resolved once a LATER sheet defines the
				 * name. See nscss_customprops_unresolve(). */
	size_t rawlen;
	int weak;		/* value was a pure `var(--undefined, X)` alias:
				 * a scoped variant switch (design-system mode
				 * plumbing). A usage with its own fallback
				 * should prefer THAT fallback over this. */
	int rank;		/* defining rule's scope: 3 = :root/html/body/*
				 * (document-wide, authoritative), 2 = selector
				 * mentions "light" (we present as a light UA),
				 * 1 = any other class scope. Higher wins. */
	int scoped;		/* some definition of this name came from a
				 * class/id-scoped rule, so an individual
				 * element may hold a different value for it
				 * (see the per-element cascade below). Sticky:
				 * never cleared once set. */
	int conflict;		/* two rank-1 scopes define DIFFERENT values: a
				 * per-variant component token (hero vs card
				 * font, dark-band vs light-band colour). No
				 * single global value is right -- treat the
				 * def as absent so usages fall back / unset. */
};

struct cp_map {
	struct cp_def *defs;
	size_t count;
	size_t cap;
	/* name -> defs index, open addressing, (unsigned)-1 = empty slot.
	 * Built lazily once the map outgrows a linear scan: discord's app
	 * bundle defines ~9000 tokens and uses var() ~12000 times, and the
	 * end-to-start scan below made that pass quadratic (95ms for a 731K
	 * sheet against 38ms for a 2.5MB one with 67 tokens). Names in
	 * `defs` are unique (cp_map_set replaces in place), so one slot per
	 * name is enough. */
	unsigned *idx;
	size_t idxcap;		/* power of two; 0 = no index yet */
};

#define CP_MAP_IDX_MIN 32	/* below this a linear scan wins */

static unsigned cp_name_hash(const char *s, size_t n)
{
	unsigned h = 5381u;

	while (n--)
		h = h * 33u + (unsigned char) *s++;
	return h;
}

static void cp_map_index_add(struct cp_map *m, unsigned di)
{
	size_t mask = m->idxcap - 1;
	size_t p = cp_name_hash(m->defs[di].name,
			m->defs[di].namelen) & mask;

	while (m->idx[p] != (unsigned) -1)
		p = (p + 1) & mask;
	m->idx[p] = di;
}

static void cp_map_index_build(struct cp_map *m)
{
	size_t cap = CP_MAP_IDX_MIN * 2;
	size_t i;

	while (cap < m->count * 2)
		cap *= 2;
	free(m->idx);
	m->idx = malloc(cap * sizeof(*m->idx));
	if (m->idx == NULL) {
		m->idxcap = 0;	/* OOM: keep falling back to the scan */
		return;
	}
	m->idxcap = cap;
	memset(m->idx, 0xff, cap * sizeof(*m->idx));
	for (i = 0; i < m->count; i++)
		cp_map_index_add(m, (unsigned) i);
}

static struct cp_def *cp_map_find(struct cp_map *m, const char *name,
		size_t namelen)
{
	size_t i;

	if (m->idxcap != 0) {
		size_t mask = m->idxcap - 1;
		size_t p = cp_name_hash(name, namelen) & mask;

		while (m->idx[p] != (unsigned) -1) {
			struct cp_def *d = &m->defs[m->idx[p]];

			if (d->namelen == namelen &&
					memcmp(d->name, name, namelen) == 0)
				return d;
			p = (p + 1) & mask;
		}
		return NULL;
	}

	/* last definition wins: scan from the end */
	for (i = m->count; i-- > 0; ) {
		if (m->defs[i].namelen == namelen &&
				memcmp(m->defs[i].name, name, namelen) == 0)
			return &m->defs[i];
	}
	return NULL;
}

static int cp_map_set(struct cp_map *m, const char *name, size_t namelen,
		const char *val, size_t vallen, int rank)
{
	char *copy;
	struct cp_def *old;

	/* Within a rank, the LAST definition wins, matching the CSS cascade for
	 * equal-specificity declarations (the collector already skips
	 * non-matching @media blocks, prefers-color-scheme:dark included: BBC
	 * reveals its header menu by overriding `--nav-item-display-N:none`
	 * with `:initial` inside `@media (min-width: 37.5rem)`).
	 *
	 * ACROSS ranks, broader scope wins: :root/html/body (3) over "light"
	 * theme scopes (2) over arbitrary class scopes (1). And two DIFFERENT
	 * values from rank-1 scopes mark the def conflicted -- per-variant
	 * component tokens (abcnews' prism: hero vs list fonts, dark-band vs
	 * light-band colours) have no correct global value, so usages must use
	 * their own fallback / unset instead of a variant lottery. */
	/* `--x: none!important` makes the DECLARATION important; the token's
	 * value is just `none`. Carrying the flag into the value doubles it at
	 * every usage that is itself important -- tailwind's `.border-none\!`
	 * emits `border-style:var(--tw-border-style)!important` against
	 * `--tw-border-style:none!important` -- and `none!important!important`
	 * is a parse error, so libcss drops the whole declaration. */
	while (vallen > 0 && isspace((unsigned char)val[vallen - 1]))
		vallen--;
	if (vallen >= 10 && strncasecmp(val + vallen - 10, "!important", 10) == 0) {
		size_t t = vallen - 10;
		while (t > 0 && isspace((unsigned char)val[t - 1]))
			t--;
		if (t > 0)
			vallen = t;
	}

	old = cp_map_find(m, name, namelen);
	if (old != NULL) {
		if (rank < 3)
			old->scoped = 1;	/* sticky, see cp_def */
		if (rank < old->rank)
			return 0;	/* narrower scope never overrides */
		/* Compare with the text as written: cp_resolve_map() rewrites
		 * ->val in place, so `var(--y)` from a second sheet would
		 * otherwise differ from its own resolved `red`. */
		if (rank == old->rank && rank == 1 &&
				(old->rawlen != vallen ||
				 memcmp(old->raw, val, vallen) != 0))
			old->conflict = 1;
		copy = malloc(vallen + 1);
		if (copy == NULL)
			return -1;
		memcpy(copy, val, vallen);
		copy[vallen] = '\0';
		{
			char *rawcopy = malloc(vallen + 1);
			if (rawcopy == NULL) {
				free(copy);
				return -1;
			}
			memcpy(rawcopy, val, vallen);
			rawcopy[vallen] = '\0';
			free(old->raw);
			old->raw = rawcopy;
			old->rawlen = vallen;
		}
		free(old->val);
		old->val = copy;
		old->vallen = vallen;
		old->weak = 0;	/* new value: re-detect in cp_resolve_map */
		if (rank > old->rank) {
			old->rank = rank;
			old->conflict = 0;	/* authoritative now */
		}
		return 0;
	}

	copy = malloc(vallen + 1);
	if (copy == NULL)
		return -1;
	memcpy(copy, val, vallen);
	copy[vallen] = '\0';

	if (m->count == m->cap) {
		size_t nc = m->cap ? m->cap * 2 : 32;
		struct cp_def *nd = realloc(m->defs, nc * sizeof(*nd));
		if (nd == NULL) {
			free(copy);
			return -1;
		}
		m->defs = nd;
		m->cap = nc;
	}
	{
		char *namecopy = malloc(namelen + 1);
		if (namecopy == NULL) {
			free(copy);
			return -1;
		}
		memcpy(namecopy, name, namelen);
		namecopy[namelen] = '\0';
		m->defs[m->count].name = namecopy;
	}
	{
		char *rawcopy = malloc(vallen + 1);
		if (rawcopy == NULL) {
			free(m->defs[m->count].name);
			free(copy);
			return -1;
		}
		memcpy(rawcopy, val, vallen);
		rawcopy[vallen] = '\0';
		m->defs[m->count].raw = rawcopy;
		m->defs[m->count].rawlen = vallen;
	}
	m->defs[m->count].namelen = namelen;
	m->defs[m->count].val = copy;
	m->defs[m->count].vallen = vallen;
	m->defs[m->count].weak = 0;
	m->defs[m->count].rank = rank;
	m->defs[m->count].scoped = (rank < 3);
	m->defs[m->count].conflict = 0;
	m->count++;

	if (m->idxcap != 0) {
		if (m->count * 2 > m->idxcap)
			cp_map_index_build(m);	/* grow + rehash */
		else
			cp_map_index_add(m, (unsigned) (m->count - 1));
	} else if (m->count >= CP_MAP_IDX_MIN) {
		cp_map_index_build(m);
	}
	return 0;
}

static void cp_map_free(struct cp_map *m)
{
	size_t i;
	for (i = 0; i < m->count; i++) {
		free(m->defs[i].name);
		free(m->defs[i].val);
		free(m->defs[i].raw);
	}
	free(m->defs);
	m->defs = NULL;
	m->count = m->cap = 0;
	free(m->idx);
	m->idx = NULL;
	m->idxcap = 0;
}

/* --- scanning helpers ---------------------------------------------------- */

static int cp_is_name_ch(int c)
{
	return isalnum((unsigned char)c) || c == '-' || c == '_';
}

/* Skip a C-style CSS comment starting at s[i] (the '/'). Returns the index
 * just past the closing delimiter. */
static size_t cp_skip_comment(const char *s, size_t len, size_t i)
{
	i += 2; /* skip / and * */
	while (i + 1 < len && !(s[i] == '*' && s[i + 1] == '/'))
		i++;
	i += 2;
	if (i > len)
		i = len;
	return i;
}

/* Skip a quoted string starting at s[i] (the quote). Returns index past it. */
static size_t cp_skip_string(const char *s, size_t len, size_t i)
{
	char q;
	size_t bs = 0;

	/* A BACKSLASH-ESCAPED quote is a literal character, not the start of a
	 * string. Tailwind emits them inside class selectors -- brave.com has
	 * `.after\:content-\[\'\'\]::after` -- and treating that `'` as a
	 * string opener made the scan run on to the next quote somewhere in a
	 * later declaration. Every rule after that point was then skipped,
	 * which silently disabled the :not()/:is() rewrite for the whole tail
	 * of the sheet (brave.com's `.-desktop\:hidden:not(.is-desktop *)`
	 * kept its unsupported guard, libcss dropped the rule, and a hidden
	 * lightbox overlay was laid out as visible page content).
	 *
	 * Count the run of backslashes before the quote: an ODD number escapes
	 * it, an even number is itself escaped and the quote is real. */
	while (bs < i && s[i - 1 - bs] == '\\')
		bs++;
	if ((bs & 1) != 0)
		return i + 1;

	q = s[i++];
	while (i < len && s[i] != q) {
		if (s[i] == '\\' && i + 1 < len)
			i++;
		i++;
	}
	if (i < len)
		i++; /* consume closing quote */
	return i;
}

/* --- one scan for every pass's fast-reject ------------------------------- */

/* ASCII lower-case, for prefiltering against lower-case keyword tables.
 * Letters only: '@' with 0x20 set is a backquote, and '-' collides with a
 * carriage return. */
static char cp_lc(char c)
{
	return (c >= 'A' && c <= 'Z') ? (char) (c | 0x20) : c;
}

/* Does the literal `lit` (without its NUL) start at s[i]?
 *
 * The switch below has already matched s[i]; test s[i + 1] inline before
 * committing to a call, or the letters CSS is made of (c, i, t, s, p) cost
 * several strncasecmp() calls per byte of the sheet. */
#define CP_TOK(lit) (i + (sizeof(lit) - 1) <= len && \
		cp_lc(s[i + 1]) == cp_lc((lit)[1]) && \
		strncasecmp(s + i + 2, (lit) + 2, sizeof(lit) - 3) == 0)

/* Bytes that can begin a token above, or that matter for block structure.
 * Everything else -- whitespace, digits, most punctuation, and the letters
 * no keyword starts with -- is skipped without a single comparison, which
 * is what keeps the scan cheaper than the per-pass guards it replaces. */
static const unsigned char cp_scan_start[256] = {
	['/'] = 1, ['"'] = 1, ['\''] = 1,
	['@'] = 1, [':'] = 1, ['&'] = 1, ['-'] = 1,
	['{'] = 1, ['}'] = 1, [';'] = 1,
	['a'] = 1, ['c'] = 1, ['f'] = 1, ['g'] = 1, ['i'] = 1, ['o'] = 1,
	['p'] = 1, ['r'] = 1, ['s'] = 1, ['t'] = 1, ['v'] = 1,
	['A'] = 1, ['C'] = 1, ['F'] = 1, ['G'] = 1, ['I'] = 1, ['O'] = 1,
	['P'] = 1, ['R'] = 1, ['S'] = 1, ['T'] = 1, ['V'] = 1
};

/* Does the prelude at s[seg .. brace) begin with an at-rule keyword?
 * Leading whitespace and comments do not count: styled-components separates
 * rules with a bang-comment marker, so an @media prelude commonly arrives
 * behind one. */
static int cp_prelude_is_atrule(const char *s, size_t seg, size_t brace)
{
	while (seg < brace) {
		if (isspace((unsigned char) s[seg])) {
			seg++;
			continue;
		}
		if (s[seg] == '/' && seg + 1 < brace && s[seg + 1] == '*') {
			seg = cp_skip_comment(s, brace, seg);
			continue;
		}
		return s[seg] == '@';
	}
	return 0;
}

/* exported interface documented in css/customprops.h */
unsigned int nscss_prescan_sheet(const char *s, size_t len)
{
	unsigned int f = 0;
	size_t i = 0;
	size_t seg = 0;		/* first byte of the prelude being read */
	/* 1 = the brace at this depth was opened by an at-rule prelude. Any
	 * other block holding a `{` is CSS nesting, which is the one pass
	 * with no cheap token of its own to look for. */
	unsigned char atstack[64];
	size_t sp = 0;

	if (s == NULL || len == 0)
		return 0;

	while (i < len) {
		char c = s[i];

		if (cp_scan_start[(unsigned char) c] == 0) {
			i++;
			continue;
		}

		if (c == '/') {
			if (i + 1 < len && s[i + 1] == '*') {
				i = cp_skip_comment(s, len, i);
				continue;
			}
			i++;
			continue;
		}
		if (c == '"' || c == '\'') {
			i = cp_skip_string(s, len, i);
			continue;
		}

		switch (cp_lc(c)) {
		case '@':
			if (CP_TOK("@layer"))
				f |= NSCSS_SCAN_LAYER;
			else if (CP_TOK("@supports"))
				f |= NSCSS_SCAN_SUPPORTS;
			else if (CP_TOK("@container"))
				f |= NSCSS_SCAN_CONTAINER;
			else if (CP_TOK("@property"))
				f |= NSCSS_SCAN_ATPROPERTY;
			else if (CP_TOK("@media")) {
				/* The two @media passes want opposite halves:
				 * flattening acts only on nested ones, pruning
				 * only on top-level ones. */
				if (sp > 0)
					f |= NSCSS_SCAN_MEDIA;
				else
					f |= NSCSS_SCAN_MEDIA_TOP;
			}
			break;
		case ':':
			/* `::part()` is deliberately absent: it needs no
			 * rewrite, so a sheet whose only shadow selector is
			 * a part rule must not arm the pass at all. */
			if (CP_TOK(":host") || CP_TOK("::slotted"))
				f |= NSCSS_SCAN_SHADOW;
			else if (CP_TOK(":not(") || CP_TOK(":is(") ||
					CP_TOK(":where(") || CP_TOK(":has(") ||
					CP_TOK(":matches("))
				f |= NSCSS_SCAN_SEL_COMPAT;
			else if (CP_TOK("::-webkit-scrollbar"))
				f |= NSCSS_SCAN_WKSCROLLBAR;
			break;
		case 'a':
			break;
		case 'c':
			if (CP_TOK("color-scheme"))
				f |= NSCSS_SCAN_COLOR_SCHEME;
			else if (CP_TOK("content"))
				f |= NSCSS_SCAN_CONTENT;
			else if (CP_TOK("clip"))
				f |= NSCSS_SCAN_HIDDEN;
			break;
		case 'f':
			if (CP_TOK("fixed"))
				f |= NSCSS_SCAN_HIDDEN;
			else if (CP_TOK("filter") && i >= 9 &&
				 strncasecmp(s + i - 9, "backdrop-", 9) == 0)
				f |= NSCSS_SCAN_INVERT;	/* cp_try_backdrop() */
			break;
		case 'g':
			if (CP_TOK("gradient("))
				f |= NSCSS_SCAN_GRADIENT;
			break;
		case 'i':
			if (CP_TOK("invert"))
				f |= NSCSS_SCAN_INVERT;
			else if (CP_TOK("inset"))
				f |= NSCSS_SCAN_INSET;
			break;
		case 'o':
			if (CP_TOK("opacity"))
				f |= NSCSS_SCAN_HIDDEN;
			break;
		case 'p':
			if (CP_TOK("padding-top") || CP_TOK("padding-bottom"))
				f |= NSCSS_SCAN_PADDING_TB;
			else if (CP_TOK("place-"))
				f |= NSCSS_SCAN_LOGICAL;
			break;
		case 's':
			if (CP_TOK("scale"))
				f |= NSCSS_SCAN_HIDDEN;
			else if (CP_TOK("subgrid"))
				f |= NSCSS_SCAN_SUBGRID;
			else if (CP_TOK("stroke-"))
				f |= NSCSS_SCAN_SVGSTROKE;
			break;
		case 't':
			if (CP_TOK("text-shadow"))
				f |= NSCSS_SCAN_TEXTSHADOW;
			break;
		case 'v':
			if (CP_TOK("var("))
				f |= NSCSS_SCAN_VAR;
			break;
		case '-':
			if (CP_TOK("-webkit-text-fill-color"))
				f |= NSCSS_SCAN_TEXTFILL;
			else if (CP_TOK("-content")) {
				/* justify-content/align-content arm this on
				 * essentially every sheet; the pass only acts
				 * on the intrinsic sizing keywords. */
				if (i >= 3 &&
				    (strncasecmp(s + i - 3, "max", 3) == 0 ||
				     strncasecmp(s + i - 3, "min", 3) == 0 ||
				     strncasecmp(s + i - 3, "fit", 3) == 0))
					f |= NSCSS_SCAN_INTRINSIC;
			}
			else if (CP_TOK("--"))
				f |= NSCSS_SCAN_CUSTOMPROP;
			break;
		case '&':
			f |= NSCSS_SCAN_NESTING;
			break;
		case '{':
			if (sp > sizeof(atstack) ||
					(sp > 0 && sp <= sizeof(atstack) &&
					 atstack[sp - 1] == 0)) {
				/* Deeper than the stack reaches: assume the
				 * worst rather than lose a real nesting. */
				f |= NSCSS_SCAN_NESTING;
			}
			if (sp < sizeof(atstack))
				atstack[sp] = cp_prelude_is_atrule(s, seg, i);
			sp++;
			seg = i + 1;
			break;
		case '}':
			if (sp > 0)
				sp--;
			seg = i + 1;
			break;
		case ';':
			seg = i + 1;
			break;
		default:
			break;
		}

		i++;
	}

	if ((f & NSCSS_SCAN_CONTENT) != 0 && (f & NSCSS_SCAN_PADDING_TB) != 0)
		f |= NSCSS_SCAN_ASPECT;

	return f;
}

#undef CP_TOK

/* --- phase A: collect --name: value definitions -------------------------- */

static size_t cp_find_matching_brace(const char *s, size_t len, size_t i);

/* CSS px per rem (and per em) when evaluating an @media or @container
 * condition. Media Queries 4 s1.3 resolves font-relative units against the
 * INITIAL font size, and 16px is the initial size every responsive stylesheet
 * is written for -- `lg: 64rem` means 1024px to its author, whatever the
 * reader's preferred text size.
 *
 * It used to track this port's default instead (11pt = 14.67px, fed in through
 * nscss_customprops_set_root_font_px()), which made 64rem worth 938px and sent
 * a 997px window down the desktop branch of breakpoints Chrome resolves as
 * mobile. css_unit_len2px_mq() in libcss hard-codes the same 16px; the two MUST
 * agree, or the pruner deletes @media blocks libcss wanted to keep. */
#define CP_MQ_FONT_PX 16.0

/* Read a CSS length at s[i..ge) as device-independent px. Returns 0 if there
 * is no number there. On success *end (when non-NULL) receives the index just
 * past the value and its unit. */
static int cp_scan_len_px(const char *s, size_t i, size_t ge, double *out,
		size_t *end)
{
	double num = 0, frac = 0.1;
	int seen = 0;

	while (i < ge && isspace((unsigned char)s[i]))
		i++;
	while (i < ge && isdigit((unsigned char)s[i])) {
		num = num * 10 + (s[i] - '0');
		seen = 1;
		i++;
	}
	if (i < ge && s[i] == '.') {
		i++;
		while (i < ge && isdigit((unsigned char)s[i])) {
			num += (s[i] - '0') * frac;
			frac *= 0.1;
			seen = 1;
			i++;
		}
	}
	if (!seen)
		return 0;
	if (i + 1 < ge && (s[i] == 'e' || s[i] == 'E') &&
			(s[i + 1] == 'm' || s[i + 1] == 'M'))
		num *= CP_MQ_FONT_PX;		/* em */
	else if (i < ge && (s[i] == 'r' || s[i] == 'R'))
		num *= CP_MQ_FONT_PX;		/* rem */
	*out = num;
	if (end != NULL) {
		while (i < ge && (isalpha((unsigned char)s[i]) || s[i] == '%'))
			i++;
		*end = i;
	}
	return 1;
}

/* Read a `<`, `<=`, `>`, `>=` or `=` operator at s[i..ge), skipping leading
 * whitespace. Returns its length (0 = none); *op gets a two-char code where
 * op[0] is '<'/'>'/'=' and op[1] is '=' for the inclusive forms, and *end the
 * index just past it. */
static int cp_scan_cmp_op(const char *s, size_t i, size_t ge, char op[2],
		size_t *end)
{
	while (i < ge && isspace((unsigned char)s[i]))
		i++;
	if (i >= ge || (s[i] != '<' && s[i] != '>' && s[i] != '='))
		return 0;
	op[0] = s[i];
	op[1] = '\0';
	i++;
	if (op[0] != '=' && i < ge && s[i] == '=') {
		op[1] = '=';
		i++;
	}
	*end = i;
	return 1;
}

/* Is `lhs <op> rhs` true? */
static int cp_cmp_holds(double lhs, const char op[2], double rhs)
{
	if (op[0] == '=')
		return lhs == rhs;
	if (op[0] == '<')
		return op[1] == '=' ? lhs <= rhs : lhs < rhs;
	return op[1] == '=' ? lhs >= rhs : lhs > rhs;
}

/* Evaluate the Media Queries level 4 range forms of the `width` feature inside
 * one prelude group [gs, ge): `(width >= 960px)`, `(width<=959px)` and the
 * two-sided `(400px <= width < 900px)`. CNN (and every other site built on a
 * modern toolchain) now emits ONLY this syntax -- `min-width:` has vanished --
 * so without it the pre-processor sees no width condition at all and treats
 * both the desktop and the mobile branch as matching.
 *
 * Returns 1 if a width range term was present, with the verdict in *match;
 * 0 means "nothing to say, leave the group to the other checks". `inline-size`
 * (the @container spelling) is accepted as a synonym. */
static int cp_group_width_range(const char *s, size_t gs, size_t ge, int vw,
		int *match)
{
	size_t i;
	int found = 0, ok = 1;

	if (vw <= 0)
		return 0;

	for (i = gs; i < ge; i++) {
		size_t nlen = 0, after, vend;
		char op[2];
		double v;

		if ((s[i] == 'w' || s[i] == 'W') && i + 5 <= ge &&
				strncasecmp(s + i, "width", 5) == 0)
			nlen = 5;
		else if ((s[i] == 'i' || s[i] == 'I') && i + 11 <= ge &&
				strncasecmp(s + i, "inline-size", 11) == 0)
			nlen = 11;
		if (nlen == 0)
			continue;
		/* whole-word only: skips min-width/max-width (handled below)
		 * and device-width, max-inline-size, ... */
		if (i > gs && cp_is_name_ch((unsigned char) s[i - 1]))
			continue;
		if (i + nlen < ge && cp_is_name_ch((unsigned char) s[i + nlen]))
			continue;

		/* `width <op> <len>` */
		if (cp_scan_cmp_op(s, i + nlen, ge, op, &after) != 0 &&
				cp_scan_len_px(s, after, ge, &v, &vend) != 0) {
			found = 1;
			if (!cp_cmp_holds((double) vw, op, v))
				ok = 0;
			/* No `continue`: in the two-sided form the lower bound
			 * sits BEFORE the name (`400px <= width < 900px`), and
			 * the backward check below is what reads it. */
		}

		/* `<len> <op> width` -- walk back over the operator and value */
		{
			size_t j = i;
			size_t opstart, vstart;

			while (j > gs && isspace((unsigned char) s[j - 1]))
				j--;
			if (j == gs || (s[j - 1] != '<' && s[j - 1] != '>' &&
					s[j - 1] != '='))
				continue;
			j--;
			if (s[j] == '=' && j > gs &&
					(s[j - 1] == '<' || s[j - 1] == '>'))
				j--;
			opstart = j;
			while (j > gs && isspace((unsigned char) s[j - 1]))
				j--;
			/* value: unit letters then digits/dot, backwards */
			while (j > gs && (isalpha((unsigned char) s[j - 1]) ||
					s[j - 1] == '%'))
				j--;
			vstart = j;
			while (vstart > gs &&
					(isdigit((unsigned char) s[vstart - 1]) ||
					 s[vstart - 1] == '.'))
				vstart--;
			if (vstart == j)	/* no number before the operator */
				continue;
			if (cp_scan_cmp_op(s, opstart, ge, op, &after) == 0 ||
					cp_scan_len_px(s, vstart, ge, &v,
						NULL) == 0)
				continue;
			found = 1;
			if (!cp_cmp_holds(v, op, (double) vw))
				ok = 0;
		}
	}

	if (!found)
		return 0;
	*match = ok;
	return 1;
}

/* Viewport height in css px for @media evaluation; 0 = unknown (permissive).
 * Set through nscss_customprops_set_viewport_height(); unlike the width it is
 * not threaded through every call, as most callers only know the width. */
static int g_viewport_h = 0;

/* Is scripting enabled for this document? Answers `(scripting: none|enabled)`.
 * Set through nscss_customprops_set_scripting(); defaults to enabled. */
static int g_scripting = 1;

/* Which colour scheme does this UA present as? Three separate decisions in
 * this file follow it: `(prefers-color-scheme: dark|light)` in an @media
 * prelude, which half of `color-scheme: light dark` cp_scheme_of() picks for
 * light-dark(), and which of a page's two theme scopes cp_selector_rank()
 * promotes. Set through nscss_customprops_set_dark_mode() from
 * nsoption_bool(prefer_dark_mode); defaults to light.
 *
 * It used to be hard-coded light in all three, which is why enabling dark
 * mode left git.kolibrios.org light: gitea's `gitea-auto` theme puts its whole
 * dark palette in `@media (prefers-color-scheme: dark){:root{...}}`, and
 * nscss_prune_media() deleted that block from the sheet before libcss ever
 * saw it. */
static int g_dark = 0;

/* The colour scheme the DOCUMENT declares on its root -- `<html
 * data-mui-color-scheme="dark">`, `data-theme`, `class="dark"` -- as opposed
 * to the one the UA presents as. Overrides g_dark for the theme-scope rank
 * ONLY: a page that puts its palette under `[data-theme=dark]{--bg:...}`
 * and flips the attribute has switched theme whatever the OS prefers, while
 * `(prefers-color-scheme)` is still the OS's question and light-dark()
 * follows the page's own `color-scheme` declaration. -1 = not declared. Set
 * through nscss_customprops_set_document_scheme(). */
static int g_doc_dark = -1;

/* The class attributes of the document's <html> and <body>, NULL = unknown.
 *
 * A document-wide palette qualified by a class -- `html.X{--bg:...}` -- only
 * applies when <html> carries X. ru.wikipedia ships its night palette as
 * `html.skin-theme-clientpref-night{--background-color-base:#101418}` after
 * the light one, on an <html class="skin-theme-clientpref-day">; "night" is
 * not a word the theme ranking knows, so the dark block ranked document-wide
 * and won, and `.vector-sticky-pinned-container::after`'s white fade came out
 * as two black bars across the page head.
 *
 * g_cls_seen remembers each class this answer was asked about and what it
 * said, so a class change on the root forces a re-collect only when it flips
 * one of THOSE answers -- scripts toggle classes on <html> all the time. */
static char *g_root_cls = NULL;
static char *g_body_cls = NULL;
#define CP_CLS_SEEN_MAX 32
static struct {
	char name[48];
	unsigned char on_body;
	unsigned char present;
} g_cls_seen[CP_CLS_SEEN_MAX];
static unsigned g_cls_seen_n = 0;
/* A class the table could not hold (full, or name too long): any change of
 * the class lists must then count as a change, we cannot tell which. */
static int g_cls_untracked = 0;

/* Are two possibly-NULL strings equal? */
static int cp_str_eq_null(const char *a, const char *b)
{
	if (a == NULL || b == NULL)
		return a == b;
	return strcmp(a, b) == 0;
}

/* Is class [nm, nm+nl) one of the whitespace-separated tokens of \a list? */
static int cp_cls_in(const char *list, const char *nm, size_t nl)
{
	const char *p = list;

	while (*p != '\0') {
		const char *q;

		while (*p != '\0' && isspace((unsigned char) *p))
			p++;
		q = p;
		while (*q != '\0' && !isspace((unsigned char) *q))
			q++;
		if ((size_t) (q - p) == nl && memcmp(p, nm, nl) == 0)
			return 1;
		p = q;
	}
	return 0;
}

/* Does the compound that starts right after the html/:root/body token at
 * \a p (up to \a ge) require a class that element has not got? Only the
 * compound's own `.class` parts count; attributes and pseudo-classes (with
 * their arguments, :not() included) are stepped over, not judged. */
static int cp_wide_class_missing(const char *s, size_t p, size_t ge,
		int on_body)
{
	const char *list = on_body ? g_body_cls : g_root_cls;

	if (list == NULL)
		return 0;

	while (p < ge) {
		if (s[p] == '.') {
			size_t ns = ++p;
			unsigned k;
			int present;

			while (p < ge && cp_is_name_ch((unsigned char) s[p]))
				p++;
			/* s[ns - 1] is the '.' itself; the character that
			 * would escape it sits one before. */
			if (p == ns || (ns >= 2 && s[ns - 2] == '\\') ||
					(p < ge && s[p] == '\\'))
				return 0;	/* escaped name: don't guess */
			present = cp_cls_in(list, s + ns, p - ns);

			for (k = 0; k < g_cls_seen_n; k++) {
				if (g_cls_seen[k].on_body == on_body &&
				    strlen(g_cls_seen[k].name) == p - ns &&
				    memcmp(g_cls_seen[k].name, s + ns,
						p - ns) == 0)
					break;
			}
			if (k == g_cls_seen_n && (k >= CP_CLS_SEEN_MAX ||
					p - ns >= sizeof(g_cls_seen[0].name))) {
				g_cls_untracked = 1;
			} else if (k == g_cls_seen_n) {
				memcpy(g_cls_seen[k].name, s + ns, p - ns);
				g_cls_seen[k].name[p - ns] = '\0';
				g_cls_seen[k].on_body = (unsigned char) on_body;
				g_cls_seen[k].present = (unsigned char) present;
				g_cls_seen_n++;
			}
			if (!present)
				return 1;
		} else if (s[p] == '[') {
			while (p < ge && s[p] != ']')
				p++;
			if (p < ge)
				p++;
		} else if (s[p] == ':') {
			p++;
			if (p < ge && s[p] == ':')
				p++;
			while (p < ge && cp_is_name_ch((unsigned char) s[p]))
				p++;
			if (p < ge && s[p] == '(') {
				int depth = 1;

				p++;
				while (p < ge && depth > 0) {
					if (s[p] == '(')
						depth++;
					else if (s[p] == ')')
						depth--;
					p++;
				}
			}
		} else {
			break;			/* end of the compound */
		}
	}
	return 0;
}

/* Does an @media prelude [s, s+len) match? Evaluates the conditions we can:
 * min-width/max-width (px/em/rem, 1rem = 16 device-independent px) against
 * \a vw (viewport css px; <= 0 = unknown -> everything matches),
 * min-height/max-height against the viewport height when known, and
 * prefers-color-scheme (this port presents as a LIGHT UA). Anything else
 * (hover, pointer, orientation, ...) is permissive. Comma-separated groups
 * are OR'd; terms inside a group AND'd.
 *
 * NOTE: the level 4 range spelling is handled for width only
 * (cp_group_width_range); `(height >= 700px)` still matches permissively. */
/* Does the media TYPE named at the head of one comma group let the group
 * apply to this UA (a screen)? `[not|only]? <type>`, where the type is an
 * ident that is not `not`/`only`/`and`; a group with no type at all (it
 * starts with a `(` condition) is typeless and applies.
 *
 * Returns 1 = may apply, 0 = can never apply here.
 *
 * This is NOT cosmetic bookkeeping: nscss_flatten_nested_media() splices the
 * body of a "matching" nested @media into its parent, prelude and all. Once
 * @layer stopped being flattened out of the text, every @media inside a layer
 * became a NESTED one -- and olx.ua keeps the bootstrap `@media print` reset
 * inside `@layer base`, so the print rules (a[href]:after{content:" (" attr
 * (href) ")"} among them) were spliced to top level and applied on screen. */
static int cp_media_group_type_ok(const char *s, size_t gs, size_t ge)
{
	size_t p = gs, ws, we;
	int negate = 0;

	while (p < ge && isspace((unsigned char) s[p]))
		p++;
	if (p >= ge || !cp_is_name_ch((unsigned char) s[p]))
		return 1;		/* a condition, or nothing: typeless */

	ws = p;
	while (p < ge && cp_is_name_ch((unsigned char) s[p]))
		p++;
	we = p;

	if (we - ws == 3 && strncasecmp(s + ws, "not", 3) == 0) {
		negate = 1;
	} else if (we - ws == 4 && strncasecmp(s + ws, "only", 4) == 0) {
		/* `only` is a legacy cloak, not a type */
	} else {
		goto have_type;
	}

	while (p < ge && isspace((unsigned char) s[p]))
		p++;
	if (p >= ge || !cp_is_name_ch((unsigned char) s[p]))
		return 1;		/* `not (hover)` -- a condition, not a type */
	ws = p;
	while (p < ge && cp_is_name_ch((unsigned char) s[p]))
		p++;
	we = p;

have_type:
	{
		size_t n = we - ws;
		int ours = (n == 6 && strncasecmp(s + ws, "screen", 6) == 0) ||
			   (n == 3 && strncasecmp(s + ws, "all", 3) == 0);

		if (n == 3 && strncasecmp(s + ws, "and", 3) == 0)
			return 1;	/* malformed; stay permissive */

		if (negate == 0)
			return ours;

		/* `not print` applies to us. `not screen` does not -- unless
		 * it carries conditions we only guess at, where negating a
		 * guess could drop rules we want; stay permissive there. */
		if (ours == 0)
			return 1;
		while (p < ge && isspace((unsigned char) s[p]))
			p++;
		return p < ge ? 1 : 0;
	}
}

/* Is one comma group `not <a type we are> and <conditions>`?
 *
 * cp_media_group_type_ok() answers 1 (permissive) for these, because negating
 * a condition we only guessed at drops rules we wanted. But when every term in
 * the group is a WIDTH term we do not guess -- we know the viewport -- and the
 * negation can be honoured exactly. Tailwind v4 spells its whole `max-*`
 * family this way (`@media not all and (width>=640px)` is `max-sm:`), so
 * staying permissive there meant every small-screen utility applied at every
 * width: on shopify.com `.max-sm\:hidden` display:none'd the header's "Log in"
 * at 1253px. */
static int cp_rest_is_width_only(const char *s, size_t gs, size_t p,
		size_t ge);

static int cp_group_negated_width_only(const char *s, size_t gs, size_t ge)
{
	size_t p = gs, ws, we;

	while (p < ge && isspace((unsigned char) s[p]))
		p++;
	ws = p;
	while (p < ge && cp_is_name_ch((unsigned char) s[p]))
		p++;
	if (p - ws != 3 || strncasecmp(s + ws, "not", 3) != 0)
		return 0;

	while (p < ge && isspace((unsigned char) s[p]))
		p++;
	ws = p;
	while (p < ge && cp_is_name_ch((unsigned char) s[p]))
		p++;
	we = p;
	if (!((we - ws == 3 && strncasecmp(s + ws, "all", 3) == 0) ||
	      (we - ws == 6 && strncasecmp(s + ws, "screen", 6) == 0)))
		return 0;

	return cp_rest_is_width_only(s, gs, p, ge);
}

/* Is one @container comma group `[name] not (<width condition>)`?
 *
 * The @container prelude has no media type, so `not` negates the condition
 * directly, and the type-less scan below used to read straight past it.
 * Tailwind v4 spells its whole `@max-*` container family this way
 * (`@max-[theme(--breakpoint-lg)]:hidden` is `@container not
 * (min-width:64rem)`), so every one of them was taken as its OPPOSITE: on
 * tailwindcss.com the "Responsive design" demo showed its desktop-only
 * "Check availability" button cut in half under "Show more", and the
 * small-container "Show more" link inside the paragraph as well.
 *
 * Honoured only for a single parenthesised width condition: negating a term
 * we merely guess at would drop rules we want. */
static int cp_container_group_negated(const char *s, size_t gs, size_t ge)
{
	size_t p = gs, ws;
	int depth = 0;

	while (p < ge && isspace((unsigned char) s[p]))
		p++;
	ws = p;
	while (p < ge && cp_is_name_ch((unsigned char) s[p]))
		p++;
	if (p - ws != 3 || strncasecmp(s + ws, "not", 3) != 0) {
		/* a container name may come first */
		while (p < ge && isspace((unsigned char) s[p]))
			p++;
		ws = p;
		while (p < ge && cp_is_name_ch((unsigned char) s[p]))
			p++;
		if (p - ws != 3 || strncasecmp(s + ws, "not", 3) != 0)
			return 0;
	}

	while (p < ge && isspace((unsigned char) s[p]))
		p++;
	if (p >= ge || s[p] != '(')
		return 0;

	/* exactly one top-level group: `not (a) and (b)` is not a negation of
	 * the whole */
	for (ws = p; ws < ge; ws++) {
		if (s[ws] == '(')
			depth++;
		else if (s[ws] == ')' && --depth == 0)
			break;
	}
	for (ws++; ws < ge; ws++) {
		if (!isspace((unsigned char) s[ws]))
			return 0;
	}

	return cp_rest_is_width_only(s, gs, p, ge);
}

/* Is every identifier in [p, ge) one we act on, with at least one width term?
 * A run preceded by a digit or `.` is a unit (`640px`), not a feature name. */
static int cp_rest_is_width_only(const char *s, size_t gs, size_t p, size_t ge)
{
	size_t ws;
	int seen_width = 0;

	while (p < ge) {
		size_t n;

		if (!cp_is_name_ch((unsigned char) s[p])) {
			p++;
			continue;
		}
		ws = p;
		while (p < ge && cp_is_name_ch((unsigned char) s[p]))
			p++;
		n = p - ws;

		/* cp_is_name_ch() spans digits, so `640px` comes back as one
		 * run: a run starting with a digit is a value, not a name. */
		if (isdigit((unsigned char) s[ws]))
			continue;
		if (ws > gs && (isdigit((unsigned char) s[ws - 1]) ||
				s[ws - 1] == '.'))
			continue;	/* a unit after a decimal point */

		if (n == 3 && strncasecmp(s + ws, "and", 3) == 0)
			continue;
		if ((n == 5 && strncasecmp(s + ws, "width", 5) == 0) ||
		    (n == 9 && (strncasecmp(s + ws, "min-width", 9) == 0 ||
				strncasecmp(s + ws, "max-width", 9) == 0))) {
			seen_width = 1;
			continue;
		}

		return 0;		/* something we would have guessed at */
	}

	return seen_width;
}

/* Does this comma group name a media feature only Internet Explorer ever had?
 *
 * `-ms-high-contrast` is the IE10/11 targeting hack, and firefox.com still
 * ships it: the page links its pre-cascade-layer fallback sheet as
 * `<link href="flare_base.css" media="all and (-ms-high-contrast: none)">`,
 * beside a `<!--[if lte IE 9]>` copy of the same file. Every modern UA drops
 * that sheet -- an unknown media feature makes the whole query false (MQ4) --
 * and styles the page from the layered `flare.css` alone. Taking the fallback
 * as well ALSO took its UNLAYERED `body{width:700px}`, which outranks every
 * layer including the `@layer defaults{body{inline-size:100%}}` that is meant
 * to win, so www.firefox.com rendered as a 700px column centred in the window.
 *
 * The rule is the vendor prefix, not the single feature name: no non-IE engine
 * implements any `-ms-` media feature, so a group naming one can never apply
 * here. Other prefixes stay permissive on purpose --
 * `-webkit-min-device-pixel-ratio` is a live feature real browsers answer.
 *
 * A feature name is what follows a `(`, so that is the only place we look; a
 * `-ms-` run anywhere else in the prelude is a value, not a name. */
static int cp_group_has_ie_only_feature(const char *s, size_t gs, size_t ge)
{
	size_t p = gs;

	while (p < ge) {
		if (s[p] != '(') {
			p++;
			continue;
		}
		p++;
		while (p < ge && isspace((unsigned char) s[p]))
			p++;
		if (p + 4 <= ge && strncasecmp(s + p, "-ms-", 4) == 0)
			return 1;
	}

	return 0;
}

static int cp_calc_eval(const char *s, size_t n, double *v, int *u);

/* \a check_type: also honour the media TYPE (`print`, `speech`, ...). Off for
 * @container preludes, whose leading ident is a container NAME. */
static int cp_media_prelude_matches_ex(const char *s, size_t len, int vw,
		int check_type)
{
	size_t gs = 0;
	int any = 0, groups = 0;

	while (gs <= len) {
		size_t ge = gs;
		int match = 1;
		int rmatch = 1;
		int invert = 0;
		size_t i;

		while (ge < len && s[ge] != ',')
			ge++;

		if (check_type && !cp_media_group_type_ok(s, gs, ge))
			match = 0;
		else if (check_type && cp_group_negated_width_only(s, gs, ge))
			invert = 1;	/* applied once the terms are scanned */
		else if (!check_type && cp_container_group_negated(s, gs, ge))
			invert = 1;

		/* An IE-only feature makes the group unevaluable, and an
		 * unevaluable query never matches -- not even under `not`. */
		if (cp_group_has_ie_only_feature(s, gs, ge)) {
			match = 0;
			invert = 0;
		}

		/* level 4 range terms (`width >= 960px`) first; the legacy
		 * min-/max- scan below cannot see them. */
		if (cp_group_width_range(s, gs, ge, vw, &rmatch) != 0 &&
				rmatch == 0)
			match = 0;

		for (i = gs; i + 9 < ge; i++) {
			int ismin = (strncasecmp(s + i, "min-width", 9) == 0);
			int ismax = (strncasecmp(s + i, "max-width", 9) == 0);
			if ((ismin || ismax) &&
					(i == gs || !cp_is_name_ch(s[i - 1]))) {
				size_t j = i + 9;
				double num = 0, frac = 0.1;
				int seen = 0, lim;
				while (j < ge && (isspace((unsigned char)s[j]) ||
						s[j] == ':'))
					j++;
				/* `(max-width: calc(640px - 1px))` -- MediaWiki's
				 * mobile breakpoints are all spelled so. Unread,
				 * the term stayed permissive and ru.wikipedia's
				 * `.mw-parser-output table{width:fit-content}`
				 * phone rule stretched the infobox across a 997px
				 * window. A percent result has no meaning here. */
				if (j + 5 <= ge && strncasecmp(s + j, "calc(", 5) == 0) {
					size_t e = j + 5;
					int depth = 1, cu;
					double cv;

					while (e < ge && depth > 0) {
						if (s[e] == '(')
							depth++;
						else if (s[e] == ')')
							depth--;
						e++;
					}
					if (depth == 0 &&
					    cp_calc_eval(s + j + 5, e - 1 - (j + 5),
							&cv, &cu) &&
					    cu != 2 /* CP_CU_PCT */) {
						num = cv;
						seen = 1;
					}
					j = e;
				}
				/* calc() already gave a px value: skip the literal
				 * reader and the unit suffix. Testing `seen` in the
				 * digit loop instead stopped it after ONE digit --
				 * `1279px` read as 1, and every max-width query on
				 * bbc.com failed at 997px. */
				if (seen)
					goto have_num;
				while (j < ge && isdigit((unsigned char)s[j])) {
					num = num * 10 + (s[j] - '0');
					seen = 1;
					j++;
				}
				if (j < ge && s[j] == '.') {
					j++;
					while (j < ge &&
							isdigit((unsigned char)s[j])) {
						num += (s[j] - '0') * frac;
						frac *= 0.1;
						seen = 1;
						j++;
					}
				}
				if (!seen)
					continue;
				if (j + 1 < ge && (s[j] == 'e' || s[j] == 'E') &&
						(s[j + 1] == 'm' || s[j + 1] == 'M'))
					num *= CP_MQ_FONT_PX;	/* em */
				else if (j < ge && (s[j] == 'r' || s[j] == 'R'))
					num *= CP_MQ_FONT_PX;	/* rem */
				/* px (or unitless): as-is */
have_num:
				lim = (int)(num + 0.5);
				if (vw > 0) {
					if (ismin && vw < lim)
						match = 0;
					if (ismax && vw > lim)
						match = 0;
				}
				i = j;
			} else if (i + 10 < ge &&
					(strncasecmp(s + i, "min-height", 10) == 0 ||
					 strncasecmp(s + i, "max-height", 10) == 0) &&
					(i == gs || !cp_is_name_ch(s[i - 1]))) {
				/* Height features decide which variant of a
				 * responsive hero a site serves. Ignoring them
				 * (permissive) made apple.com take the TALL
				 * branch at a 644px-high viewport:
				 * --hero-content-height became 650px instead of
				 * 570px, and <picture> picked the 1068x650
				 * "mediumtall" source, so the photo overshot the
				 * tile. */
				int ismin = (strncasecmp(s + i, "min-height",
						10) == 0);
				size_t j = i + 10;
				double num = 0, frac = 0.1;
				int seen = 0, lim;
				while (j < ge && (isspace((unsigned char)s[j]) ||
						s[j] == ':'))
					j++;
				while (j < ge && isdigit((unsigned char)s[j])) {
					num = num * 10 + (s[j] - '0');
					seen = 1;
					j++;
				}
				if (j < ge && s[j] == '.') {
					j++;
					while (j < ge &&
							isdigit((unsigned char)s[j])) {
						num += (s[j] - '0') * frac;
						frac *= 0.1;
						seen = 1;
						j++;
					}
				}
				if (!seen)
					continue;
				if (j + 1 < ge && (s[j] == 'e' || s[j] == 'E') &&
						(s[j + 1] == 'm' || s[j + 1] == 'M'))
					num *= CP_MQ_FONT_PX;	/* em */
				else if (j < ge && (s[j] == 'r' || s[j] == 'R'))
					num *= CP_MQ_FONT_PX;	/* rem */
				lim = (int)(num + 0.5);
				if (g_viewport_h > 0) {
					if (ismin && g_viewport_h < lim)
						match = 0;
					if (!ismin && g_viewport_h > lim)
						match = 0;
				}
				i = j;
			} else if (strncasecmp(s + i, "prefers-reduced-motion",
					22) == 0 &&
					(i == gs || !cp_is_name_ch(s[i - 1]))) {
				/* We are `reduce`. This port runs no CSS
				 * animations and no transitions at all, and
				 * `reduce` is the branch an author writes for
				 * a UA that will not move anything: complete,
				 * and visible immediately.
				 *
				 * Answering `no-preference` instead is what
				 * breaks: it turns on every `motion-safe:`
				 * ENTRY STATE -- `motion-safe:opacity-0`,
				 * `motion-safe:translate-y-4` -- which exist
				 * only to be transitioned away by a scroll
				 * observer we never run. shopify.com's "Build
				 * fast on Shopify" photos sat at opacity 0
				 * forever that way. The `motion-reduce:`
				 * counterparts we take instead are the static
				 * variants, e.g. `motion-reduce:not-sr-only`
				 * revealing the plain `<h1>Be the next AI
				 * all-star</h1>` in place of the word
				 * rotator. */
				size_t j = i + 22;

				while (j < ge && (isspace((unsigned char)s[j]) ||
						s[j] == ':'))
					j++;
				if (j + 13 <= ge &&
						strncasecmp(s + j,
							"no-preference",
							13) == 0)
					match = 0;
				i = j;
			} else if (strncasecmp(s + i, "scripting", 9) == 0 &&
					(i == gs || !cp_is_name_ch(s[i - 1]))) {
				/* `(scripting: none)` is the no-JS branch; a
				 * site serves its static fallback there and
				 * hides the interactive one. Which way round
				 * we are is a run-time option, so ask. */
				size_t j = i + 9;
				int wants_none;

				while (j < ge && (isspace((unsigned char)s[j]) ||
						s[j] == ':'))
					j++;
				wants_none = (j + 4 <= ge &&
						strncasecmp(s + j, "none",
							4) == 0);
				if (wants_none == (g_scripting != 0))
					match = 0;
				i = j;
			} else if (strncasecmp(s + i, "prefers-color-scheme",
					20) == 0) {
				/* Which scheme we present as is a run-time
				 * option, so ask. A bare
				 * `(prefers-color-scheme)` with no value is a
				 * support probe and matches either way. */
				size_t j = i + 20;
				while (j < ge && (isspace((unsigned char)s[j]) ||
						s[j] == ':'))
					j++;
				if (j + 4 <= ge &&
						strncasecmp(s + j, "dark", 4) == 0)
					match = g_dark ? match : 0;
				else if (j + 5 <= ge &&
						strncasecmp(s + j, "light",
							5) == 0)
					match = g_dark ? 0 : match;
				i = j;
			} else if ((strncasecmp(s + i, "pointer", 7) == 0 ||
					strncasecmp(s + i, "any-pointer",
						11) == 0 ||
					strncasecmp(s + i, "hover", 5) == 0 ||
					strncasecmp(s + i, "any-hover",
						9) == 0) &&
					(i == gs || !cp_is_name_ch(s[i - 1]))) {
				/* We are a mouse-driven UA: a fine pointer that
				 * can hover. Letting the touch branch through
				 * (the permissive default) is not cosmetic --
				 * bbc.com/sport hides its nav scrollbar behind
				 * `@media (pointer: coarse){overflow-x:scroll}`,
				 * and honouring that reserved a 16px horizontal
				 * scrollbar, leaving an empty yellow strip under
				 * the menu row. */
				size_t j = i;
				int coarse;

				while (j < ge && cp_is_name_ch(s[j]))
					j++;
				while (j < ge && (isspace((unsigned char)s[j]) ||
						s[j] == ':'))
					j++;
				coarse = (j + 6 <= ge &&
						strncasecmp(s + j, "coarse",
							6) == 0) ||
					(j + 4 <= ge &&
						strncasecmp(s + j, "none",
							4) == 0);
				if (coarse)
					match = 0;
				i = j;
			}
		}

		groups++;
		if (invert)
			match = !match;
		if (match)
			any = 1;
		if (ge >= len)
			break;
		gs = ge + 1;
	}
	return groups == 0 ? 1 : any;
}

static int cp_media_prelude_matches(const char *s, size_t len, int vw)
{
	return cp_media_prelude_matches_ex(s, len, vw, 0);
}

/* An @media prelude, type included. */
static int cp_media_query_matches(const char *s, size_t len, int vw)
{
	return cp_media_prelude_matches_ex(s, len, vw, 1);
}


/* exported interface documented in css/customprops.h */
bool nscss_media_condition_matches(const char *cond, size_t len, int viewport_px)
{
	if (cond == NULL || len == 0)
		return true;

	return cp_media_prelude_matches(cond, len, viewport_px) != 0;
}

/* exported interface documented in css/customprops.h */
bool nscss_media_query_matches(const char *query, size_t len, int viewport_px)
{
	if (query == NULL || len == 0)
		return true;

	return cp_media_query_matches(query, len, viewport_px) != 0;
}

/* Is the "light" mention at [s + at] a light-THEME scope, or just a class
 * that happens to contain the word?
 *
 * A theme scope names an ancestor -- `.light .card`, `[data-theme=light] .x`
 * -- or is the whole subject (`.light{--x:...}`). What it is NOT is a token
 * fused into a compound with the component's own class: nbcnews writes
 * `.light.styles_quickLinks__qK_Tl{--bg-rgb:255,255,255}` for the state the
 * trending bar takes when it sticks to the top of the window, next to the
 * plain `.styles_quickLinks__qK_Tl{--bg-rgb:16,32,57}` it normally has.
 * Ranking that as a theme let it beat the real definition, and the bar's edge
 * fades -- `linear-gradient(90deg,rgba(var(--bg-rgb),0),rgba(var(--bg-rgb),1))`
 * -- came out white instead of the navy they are meant to disappear into.
 *
 * \param s   selector text
 * \param n   its length
 * \param at  offset of the "light" match
 * 
eturn true if this reads as a theme scope
 */
static int cp_light_is_theme(const char *s, size_t n, size_t at)
{
	size_t start = 0, end = n, i, sub;
	int depth = 0;

	/* the comma-separated selector this mention belongs to */
	for (i = 0; i < n; i++) {
		if (s[i] == '(' || s[i] == '[')
			depth++;
		else if (s[i] == ')' || s[i] == ']')
			depth--;
		else if (s[i] == ',' && depth <= 0) {
			if (i < at)
				start = i + 1;
			else {
				end = i;
				break;
			}
		}
	}

	/* start of the SUBJECT compound: past the last top-level combinator */
	sub = start;
	depth = 0;
	for (i = start; i < end; i++) {
		if (s[i] == '(' || s[i] == '[')
			depth++;
		else if (s[i] == ')' || s[i] == ']')
			depth--;
		else if (depth <= 0 && (isspace((unsigned char) s[i]) ||
				s[i] == '>' || s[i] == '+' || s[i] == '~'))
			sub = i + 1;
	}

	if (at < sub)
		return 1;	/* names an ancestor: a real theme scope */

	/* In the subject. A theme class stands alone there; compounded with
	 * the component's own class it is a variant of that component. */
	depth = 0;
	for (i = sub; i < end; i++) {
		if (s[i] == '(' || s[i] == '[') {
			depth++;
			continue;
		}
		if (s[i] == ')' || s[i] == ']') {
			depth--;
			continue;
		}
		if (depth > 0 || (s[i] != '.' && s[i] != '#'))
			continue;

		/* another class/id in the same compound, and not the one the
		 * mention sits in */
		{
			size_t e = i + 1;

			while (e < end && cp_is_name_ch((unsigned char) s[e]))
				e++;
			if (at < i || at >= e)
				return 0;
			i = e - 1;
		}
	}

	return 1;
}

/* Does the comma group [gs, ge) of selector [s, s+n) name the theme scope
 * `theme`, outside any :not() and as a real scope rather than a component
 * variant?
 *
 * The mention has to stand as its own identifier: `.dark`, `:host(.dark)` and
 * `[data-theme=dark]` all name a theme, `.dark-band` and `.sidebar-dark` name
 * a component. That boundary test is what keeps cp_group_rank()'s off-theme
 * arm -- which DISCARDS definitions -- from firing on a class that merely has
 * the word in it.
 */
static int cp_theme_mention(const char *s, size_t n, size_t gs, size_t ge,
		const char *theme, size_t themelen)
{
	size_t i;

	for (i = gs; i + themelen <= ge; i++) {
		size_t j;
		int depth = 0, innot = 0;

		if (strncasecmp(s + i, theme, themelen) != 0)
			continue;
		if (i > 0 && cp_is_name_ch((unsigned char) s[i - 1]))
			continue;
		if (i + themelen < n &&
				cp_is_name_ch((unsigned char) s[i + themelen]))
			continue;

		/* "light" inside a :not(...) argument is a DARK guard
		 * (`.theme-dark:not(.theme-light)` -- apple.com), not a
		 * light-theme scope: promoting it painted white-on-white
		 * feature cards. Only count a mention outside any :not().
		 * The same holds mirrored for "dark" under dark mode. */
		for (j = 0; j < i; j++) {
			if (s[j] == ':' && j + 5 <= n &&
					strncasecmp(s + j, ":not(", 5) == 0) {
				if (depth == 0)
					innot = 1;
				depth++;
				j += 4;
			} else if (s[j] == '(') {
				if (depth > 0)
					depth++;
			} else if (s[j] == ')') {
				if (depth > 0 && --depth == 0)
					innot = 0;
			}
		}

		if (!innot && cp_light_is_theme(s, n, i))
			return 1;
	}

	return 0;
}

/* Scope rank of ONE comma group [gs, ge) of selector [s, s+n): 3 =
 * :root/html/body/* (document wide), 2 = names the theme scope we present as
 * ("light", or "dark" when nsoption prefer_dark_mode is set), 1 = any other
 * (component/variant) scope, 0 = cannot match this document at all. */
static int cp_group_rank(const char *s, size_t n, size_t gs, size_t ge)
{
	const int dark = g_doc_dark >= 0 ? g_doc_dark : g_dark;
	const char *theme = dark ? "dark" : "light";
	const size_t themelen = dark ? 4 : 5;
	const char *other = dark ? "light" : "dark";
	const size_t otherlen = dark ? 5 : 4;
	size_t i;
	int wide = 0, on_body = 0;
	size_t wend = 0;

	for (i = gs; i < ge; i++) {
		if (s[i] == ':' && i + 5 <= ge &&
				strncasecmp(s + i, ":root", 5) == 0) {
			wide = 1;
			wend = i + 5;
			break;
		}
		if ((s[i] == 'h' || s[i] == 'H') && i + 4 <= ge &&
				strncasecmp(s + i, "html", 4) == 0 &&
				(i == gs || !cp_is_name_ch(s[i - 1])) &&
				(i + 4 == ge || !cp_is_name_ch(s[i + 4]))) {
			wide = 1;
			wend = i + 4;
			break;
		}
		if ((s[i] == 'b' || s[i] == 'B') && i + 4 <= ge &&
				strncasecmp(s + i, "body", 4) == 0 &&
				(i == gs || !cp_is_name_ch(s[i - 1])) &&
				(i + 4 == ge || !cp_is_name_ch(s[i + 4]))) {
			wide = 1;
			wend = i + 4;
			on_body = 1;
			break;
		}
	}

	/* `html.X{...}` on a document whose <html> has no X: the block
	 * cannot apply at all (ru.wikipedia's night palette). */
	if (wide && cp_wide_class_missing(s, wend, ge, on_body))
		return 0;

	if (wide) {
		/* A document-wide palette scoped to the theme we are NOT
		 * presenting as -- `:root.dark{--x:...}`, which wants a `dark`
		 * class on <html> this document has not got. Ranking it 3 made
		 * it the LAST rank-3 definition and therefore the winning one,
		 * handing every var() usage the dark value.
		 *
		 * brave.com fades the right end of its search box with
		 * `linear-gradient(90deg, rgba(248,249,250,0),
		 * var(--color-serp-bar-bg))` over a white bar. Its light
		 * `:root{...#ffffff}` block is followed by an unconditional
		 * `:root.dark{...#242731}` one, so the fade came out as a
		 * solid dark slab sitting inside the search field.
		 *
		 * Only on the document-wide arm: a component scope that
		 * happens to name the other theme (abcnews' dark-band vs
		 * light-band tokens) keeps the conflict handling it had. */
		if (cp_theme_mention(s, n, gs, ge, other, otherlen))
			return 0;
		return 3;
	}

	if (cp_theme_mention(s, n, gs, ge, theme, themelen))
		return 2;

	/* a bare `*` universal selector is document-wide too */
	for (i = gs; i < ge; i++) {
		if (s[i] == '*')
			return 3;
		if (!isspace((unsigned char)s[i]))
			break;
	}
	return 1;
}

/* Scope rank of a rule selector [s, s+n): the best rank of its comma groups,
 * or 0 when no group of it can match this document (see cp_group_rank()), in
 * which case the collector drops the block's definitions entirely. */
static int cp_selector_rank(const char *s, size_t n)
{
	size_t gs = 0, i;
	int depth = 0;
	int best = 0;
	int seen = 0;

	for (i = 0; i <= n; i++) {
		if (i < n) {
			if (s[i] == '(' || s[i] == '[') {
				depth++;
				continue;
			}
			if (s[i] == ')' || s[i] == ']') {
				if (depth > 0)
					depth--;
				continue;
			}
			if (s[i] != ',' || depth > 0)
				continue;
		}

		if (i > gs) {
			int r = cp_group_rank(s, n, gs, i);

			seen = 1;
			if (r > best)
				best = r;
		}
		gs = i + 1;
	}

	/* Nothing that reads as a selector at all (the collector also lands
	 * here on an at-rule prelude): keep the old permissive answer rather
	 * than throwing the block's definitions away. */
	return seen ? best : 1;
}

static int cp_collect_defs(const char *s, size_t len, struct cp_map *map,
		int vw)
{
	size_t i = 0;
	size_t sel_start = 0;
	int cur_rank = 1;
	char prev = ';'; /* pretend we are at the start of a block */

	while (i < len) {
		char c = s[i];

		if (c == '/' && i + 1 < len && s[i + 1] == '*') {
			i = cp_skip_comment(s, len, i);
			continue;
		}

		/* @media: skip the whole block when its condition can't match
		 * the current viewport / colour scheme, so a wide-viewport
		 * override collected later (last-wins) is the effective one.
		 * A matching block is simply walked into. */
		if (c == '@' && i + 6 <= len &&
				strncasecmp(s + i, "@media", 6) == 0 &&
				(i + 6 == len || !cp_is_name_ch(s[i + 6]))) {
			size_t k = i + 6;
			while (k < len && s[k] != '{' && s[k] != ';')
				k++;
			if (k >= len)
				break;
			if (s[k] == ';') {
				i = k + 1;
				prev = ';';
				continue;
			}
			if (!cp_media_query_matches(s + i + 6, k - (i + 6),
					vw)) {
				size_t e = cp_find_matching_brace(s, len, k);
				i = (e < len) ? e + 1 : len;
				prev = ';';
				sel_start = i;
				continue;
			}
			i = k + 1;
			prev = '{';
			sel_start = i;	/* rules inside get their own selector */
			continue;
		}
		if (c == '"' || c == '\'') {
			i = cp_skip_string(s, len, i);
			prev = c;
			continue;
		}
		if (isspace((unsigned char)c)) {
			i++;
			continue;
		}

		/* Custom property declaration: `--name : value` where a
		 * declaration may start (right after '{' or ';'). This guard
		 * excludes var(--x) uses, whose '--' follows '('. */
		if (c == '-' && i + 1 < len && s[i + 1] == '-' &&
				(prev == '{' || prev == ';')) {
			size_t ns = i;
			size_t nl, vs, ve;
			int depth = 0;

			i += 2;
			while (i < len && cp_is_name_ch(s[i]))
				i++;
			nl = i - ns;

			while (i < len && isspace((unsigned char)s[i]))
				i++;
			if (i >= len || s[i] != ':') {
				prev = '-';
				continue;
			}
			i++; /* ':' */
			while (i < len && isspace((unsigned char)s[i]))
				i++;

			vs = i;
			while (i < len) {
				char d = s[i];
				if (d == '/' && i + 1 < len && s[i + 1] == '*') {
					i = cp_skip_comment(s, len, i);
					continue;
				}
				if (d == '"' || d == '\'') {
					i = cp_skip_string(s, len, i);
					continue;
				}
				if (d == '(') {
					depth++;
				} else if (d == ')') {
					if (depth > 0)
						depth--;
				} else if ((d == ';' || d == '}') && depth == 0) {
					break;
				}
				i++;
			}
			ve = i;
			while (ve > vs && isspace((unsigned char)s[ve - 1]))
				ve--;

			/* rank 0 = the selector cannot match this document
			 * (a `:root.dark` palette while we present light), so
			 * its definitions are not ours to collect. */
			if (cur_rank > 0 &&
					cp_map_set(map, s + ns, nl, s + vs,
						ve - vs, cur_rank) != 0)
				return -1;

			/* leave the terminator (';' or '}') for the main loop
			 * to consume so `prev` is updated correctly */
			continue;
		}

		if (c == '{') {
			cur_rank = cp_selector_rank(s + sel_start,
					i - sel_start);
			/* the first rule inside an at-rule (or a nested rule)
			 * must not be ranked with the outer prelude */
			sel_start = i + 1;
		} else if (c == '}' || c == ';') {
			sel_start = i + 1;
		}
		prev = c;
		i++;
	}
	return 0;
}

/* --- var() substitution -------------------------------------------------- */

/* Match a case-insensitive "var(" function token at s[i], with a token
 * boundary before it. Returns true and sets *paren to the index of '('. */
static int cp_match_var(const char *s, size_t len, size_t i, size_t *paren)
{
	if (i + 4 > len)
		return 0;
	if (!((s[i] == 'v' || s[i] == 'V') &&
	      (s[i + 1] == 'a' || s[i + 1] == 'A') &&
	      (s[i + 2] == 'r' || s[i + 2] == 'R')))
		return 0;
	/* Reject when the immediately preceding character continues an
	 * identifier (e.g. "foo-var("), so only a real var() token matches.
	 * Note this looks at the byte just before 'v', not the last
	 * non-whitespace char -- "solid var(" is a valid boundary. */
	if (i > 0 && cp_is_name_ch((unsigned char)s[i - 1]))
		return 0;
	if (s[i + 3] != '(')
		return 0;
	*paren = i + 3;
	return 1;
}

/* End of the var() reference starting at s[i] (index just past its ')'). */
static size_t cp_var_extent(const char *s, size_t len, size_t i)
{
	size_t j = i + 4;	/* past "var(" */
	int depth = 1;

	while (j < len && depth > 0) {
		char c = s[j];

		if (c == '/' && j + 1 < len && s[j + 1] == '*') {
			j = cp_skip_comment(s, len, j);
			continue;
		}
		if (c == '"' || c == '\'') {
			j = cp_skip_string(s, len, j);
			continue;
		}
		if (c == '(')
			depth++;
		else if (c == ')')
			depth--;
		j++;
	}

	return j;
}

/* Substitute one level of var() over the whole source into out.
 * *changed is set if any substitution happened. Returns 0 on success. */
/**
 * One substitution pass over [s, s+len).
 *
 * \param expand  0: leave every var() reference verbatim (libcss resolves it
 *                itself, per element and with the real cascade behind it --
 *                see the comment at the head of the var() branch below).
 *                1: perform the substitution, for the two callers that need
 *                a *value* rather than a stylesheet: resolving nested var()
 *                inside the definitions themselves (cp_resolve_map) and
 *                nscss_customprops_expand_value().
 */
/* Set by cp_substitute_once() when it met a var() with no definition and no
 * fallback; cp_resolve_map() reads it per definition. */
static int g_cp_undef_nofb = 0;

static int cp_substitute_once(const char *s, size_t len, struct cp_map *local,
		struct cp_map *global, int expand, struct cp_buf *out,
		int *changed)
{
	size_t i = 0;

	out->len = 0;
	if (out->data != NULL)
		out->data[0] = '\0';
	*changed = 0;

	while (i < len) {
		char c = s[i];
		size_t paren;

		/* Copy comments and strings verbatim (no substitution). */
		if (c == '/' && i + 1 < len && s[i + 1] == '*') {
			size_t e = cp_skip_comment(s, len, i);
			if (cp_buf_add(out, s + i, e - i) != 0)
				return -1;
			i = e;
			continue;
		}
		if (c == '"' || c == '\'') {
			size_t e = cp_skip_string(s, len, i);
			if (cp_buf_add(out, s + i, e - i) != 0)
				return -1;
			i = e;
			continue;
		}

		if (cp_match_var(s, len, i, &paren)) {
			size_t j = paren + 1; /* first char after '(' */
			int depth = 1;
			size_t ns, nl, fbs = 0, fbe = 0;
			struct cp_def *d;

			/* libcss resolves var() itself now -- per element,
			 * with the real cascade behind it, and inside the
			 * math functions too, since substitution happens
			 * before the value is parsed. Nothing here can do
			 * better, and everything here does it globally, so
			 * leave var() alone.
			 *
			 * The exception is a math function that mixes a
			 * percentage with a length. libcss must reject those
			 * -- a computed style has one (value, unit) slot per
			 * property -- so the approximation further down is
			 * the only thing standing between gitea's page
			 * container (`max-width: calc(100% - calc(2 *
			 * var(--page-margin-x)))`) and no max-width at all.
			 * It is a text pass, so it needs the value
			 * substituted first. */
			if (!expand) {
				size_t e = cp_var_extent(s, len, i);

				if (cp_buf_add(out, s + i, e - i) != 0)
					return -1;
				i = e;
				continue;
			}

			while (j < len && isspace((unsigned char)s[j]))
				j++;
			ns = j;
			while (j < len && cp_is_name_ch(s[j]))
				j++;
			nl = j - ns;

			/* find ',' (fallback) or matching ')' at depth 0 */
			while (j < len && depth > 0) {
				char d2 = s[j];
				if (d2 == '/' && j + 1 < len && s[j + 1] == '*') {
					j = cp_skip_comment(s, len, j);
					continue;
				}
				if (d2 == '"' || d2 == '\'') {
					j = cp_skip_string(s, len, j);
					continue;
				}
				if (d2 == '(') {
					depth++;
				} else if (d2 == ')') {
					depth--;
					if (depth == 0)
						break;
				} else if (d2 == ',' && depth == 1 && fbs == 0) {
					fbs = j + 1;
				}
				j++;
			}
			/* j now at matching ')' (or len) */
			if (fbs != 0) {
				fbe = j; /* fallback is [fbs, j) */
				/* trim surrounding whitespace of fallback */
				while (fbs < fbe &&
						isspace((unsigned char)s[fbs]))
					fbs++;
				while (fbe > fbs &&
						isspace((unsigned char)s[fbe - 1]))
					fbe--;
			}

			d = NULL;
			if (nl > 2) {
				if (local != NULL)
					d = cp_map_find(local, s + ns, nl);
				if (d == NULL)
					d = cp_map_find(global, s + ns, nl);
			}
			/* `--x: initial` makes the custom property
			 * guaranteed-invalid (CSS Variables 1 §7.3), so
			 * var(--x, fb) must take its FALLBACK -- that is how
			 * BBC re-reveals its header menu items at desktop
			 * widths. Treat such a definition as absent. */
			if (d != NULL && d->vallen == 7 &&
					strncasecmp(d->val, "initial", 7) == 0)
				d = NULL;
			/* Weak def (pure alias of an undefined property, i.e. a
			 * scoped variant switch): a usage-site fallback is the
			 * design system's actual default -- prefer it. */
			if (d != NULL && d->weak && fbs != 0)
				d = NULL;
			/* Conflicted def (several class scopes define different
			 * values -- a per-variant component token): no global
			 * value is right, treat as absent (usage fallback or
			 * the unset emission below). */
			if (d != NULL && d->conflict)
				d = NULL;
			/* A def that only ever appeared inside a class/id scope is
			 * not document-wide: substituting it into an unrelated rule
			 * hands one component's token to another. brave.com declares
			 * `--content-grid` on `.track-article` (a 3-track article
			 * layout) while the page shell `.layout` asks for
			 * `var(--content-grid, minmax(0,1fr))`. Taking the article's
			 * value grew the shell's track list from 3 to 5, so the
			 * grid->flex rewrite emitted `.layout > * {flex-basis:18%}`
			 * and every top-level section -- header, hero, footer -- was
			 * squeezed into a ~175px column: the nav wrapped one word per
			 * line and the 80px <h1> overflowed into it. When the usage
			 * carries a fallback, that fallback is the using rule's own
			 * intent, so prefer it. */
			if (d != NULL && d->rank < 3 && d->scoped && fbs != 0)
				d = NULL;
			if (d != NULL) {
				if (cp_buf_add(out, d->val, d->vallen) != 0)
					return -1;
			} else if (fbs != 0) {
				/* emit fallback raw; nested var() is resolved by
				 * a subsequent pass */
				if (cp_buf_add(out, s + fbs, fbe - fbs) != 0)
					return -1;
			} else {
				g_cp_undef_nofb = 1;	/* see cp_resolve_map */
				/* Unknown var, no fallback. Emitting NOTHING
				 * used to leave empty declarations
				 * (`background:}` -- abcnews' fusion produced
				 * 375 of them), which libcss error-recovery can
				 * mishandle, killing neighbouring rules and the
				 * page structure with them. Per spec the
				 * declaration is invalid at computed-value time
				 * -> 'unset': inherit for inherited properties,
				 * initial otherwise. Find the property name by
				 * scanning back and emit the right keyword
				 * (both parse cleanly in libcss; if the var()
				 * sat inside a larger value the keyword makes
				 * that value invalid and the declaration is
				 * dropped whole, which is also correct). */
				size_t b = i, pe, ps2;
				int inh = 0;
				while (b > 0 && s[b - 1] != ';' &&
						s[b - 1] != '{' &&
						s[b - 1] != '}')
					b--;
				while (b < i && isspace((unsigned char)s[b]))
					b++;
				ps2 = b;
				pe = b;
				while (pe < i && cp_is_name_ch(s[pe]))
					pe++;
				if (pe > ps2) {
					static const char *inherited[] = {
						"color", "font", "line-",
						"letter-", "word-", "text-",
						"white-", "visibility",
						"list-", "cursor", "direction",
						"quotes", "border-collapse",
						"border-spacing", "caption",
						NULL
					};
					size_t nl2 = pe - ps2, t;
					for (t = 0; inherited[t] != NULL; t++) {
						size_t pl = strlen(inherited[t]);
						if (nl2 >= pl &&
						    strncasecmp(s + ps2,
							inherited[t], pl) == 0) {
							inh = 1;
							break;
						}
					}
				}
				if (cp_buf_add(out, inh ? "inherit" : "initial",
						7) != 0)
					return -1;
			}

			*changed = 1;
			i = (j < len) ? j + 1 : len; /* past ')' */
			continue;
		}

		/* Copy the run up to the next character that could start
		 * something interesting in one go. Appending a byte at a time
		 * meant a call and a capacity check per character of every
		 * block handed to this function -- the ordinary case here is
		 * long stretches with nothing to substitute. */
		{
			size_t run = i;

			do {
				i++;
			} while (i < len && s[i] != '/' && s[i] != '"' &&
					s[i] != '\'' && s[i] != 'v' &&
					s[i] != 'V');

			if (cp_buf_add(out, s + run, i - run) != 0)
				return -1;
		}
	}
	return 0;
}

/* Resolve nested var() inside the definition values themselves. */
static int cp_resolve_map(struct cp_map *map)
{
	size_t i;
	int pass;
	struct cp_buf tmp = { NULL, 0, 0 };

	/* Weak-def detection (before resolution mangles the values): a def whose
	 * ENTIRE value is `var(--other, X)` with --other nowhere in the map is a
	 * scoped variant switch (e.g. fusion's carousel
	 * `--carousel-overflowHidden-overflow: var(--cardCarousel-overflowPeek-
	 * overflow, visible)` under `.pKQSV`). Globalising the exception inverts
	 * the design system's default; a var() usage carrying its OWN fallback
	 * (the real default) must win over such a def. abcnews' carousel clip
	 * (`overflow:var(--carousel-overflowHidden-overflow, hidden)`) came back
	 * as `visible` for every carousel without this, un-clipping the nowrap
	 * card track and blowing the document extent to 17000px+. */
	for (i = 0; i < map->count; i++) {
		const char *v = map->defs[i].val;
		size_t n = map->defs[i].vallen, p = 0, ns, nl;

		/* only upgrade 0->1: a later cp_resolve_map call sees the
		 * already-resolved (non-var) value and must not clear it.
		 * cp_map_set clears the flag when a def is overwritten. */
		if (map->defs[i].weak)
			continue;
		while (p < n && isspace((unsigned char)v[p])) p++;
		if (p + 4 > n || strncasecmp(v + p, "var(", 4) != 0)
			continue;
		p += 4;
		while (p < n && isspace((unsigned char)v[p])) p++;
		ns = p;
		while (p < n && cp_is_name_ch(v[p])) p++;
		nl = p - ns;
		if (nl <= 2 || v[ns] != '-' || v[ns + 1] != '-')
			continue;
		/* inner name must be undefined in the map */
		if (cp_map_find(map, v + ns, nl) != NULL)
			continue;
		/* rest must be a well-formed tail ending at the final ')' with
		 * nothing (but whitespace) after it */
		{
			int depth = 1;
			size_t q = p;
			while (q < n && depth > 0) {
				if (v[q] == '(') depth++;
				else if (v[q] == ')') depth--;
				q++;
			}
			if (depth != 0)
				continue;
			while (q < n && isspace((unsigned char)v[q])) q++;
			if (q != n)
				continue;
		}
		map->defs[i].weak = 1;
	}

	for (pass = 0; pass < CP_MAX_PASS; pass++) {
		int any = 0;
		for (i = 0; i < map->count; i++) {
			int changed = 0;
			if (memchr(map->defs[i].val, 'v', map->defs[i].vallen) ==
					NULL &&
			    memchr(map->defs[i].val, 'V', map->defs[i].vallen) ==
					NULL)
				continue; /* cheap skip: no v/V -> no var( */
			g_cp_undef_nofb = 0;
			if (cp_substitute_once(map->defs[i].val,
					map->defs[i].vallen, NULL, map, 1, &tmp,
					&changed) != 0) {
				free(tmp.data);
				return -1;
			}
			/* A var() with no definition and no fallback makes the
			 * whole custom property guaranteed-invalid (CSS
			 * Variables 1 s3.1), not just the one token: `--a:
			 * calc(1px + var(--none))` must let `var(--a, 10px)`
			 * take its fallback. The keyword spliced in mid-value
			 * hid that from the `initial` check at the usage. */
			if (changed && g_cp_undef_nofb) {
				tmp.len = 0;
				if (cp_buf_add(&tmp, "initial", 7) != 0) {
					free(tmp.data);
					return -1;
				}
			}
			if (changed) {
				char *copy = malloc(tmp.len + 1);
				if (copy == NULL) {
					free(tmp.data);
					return -1;
				}
				memcpy(copy, tmp.data ? tmp.data : "", tmp.len);
				copy[tmp.len] = '\0';
				free(map->defs[i].val);
				map->defs[i].val = copy;
				map->defs[i].vallen = tmp.len;
				any = 1;
			}
		}
		if (!any)
			break;
	}
	free(tmp.data);
	return 0;
}

static const char *cp_memstr(const char *h, size_t hlen, const char *n,
		size_t nlen)
{
	if (nlen == 0 || hlen < nlen)
		return NULL;
	{
		size_t i;
		for (i = 0; i + nlen <= hlen; i++) {
			if (h[i] == n[0] && memcmp(h + i, n, nlen) == 0)
				return h + i;
		}
	}
	return NULL;
}

/* --- document-wide map + entry points ------------------------------------ */

/* A site's palette is typically defined in a dedicated theme stylesheet and
 * used from other, separately-fetched stylesheets, so the map must span the
 * whole document rather than a single sheet. It is reset per top-level
 * document conversion (nscss_customprops_reset). */
static struct cp_map g_map = { NULL, 0, 0 };
static int g_map_dirty = 0;	/* map values may contain unresolved var() */
static int g_viewport = 0;	/* css px for @media evaluation; 0 = unknown */

static unsigned g_map_gen = 0;	/* bumped by every reset; see the header */

void nscss_customprops_reset(void)
{
	cp_map_free(&g_map);
	g_map_dirty = 0;
	g_map_gen++;
	/* the classes seen belong to the old document's sheets */
	g_cls_seen_n = 0;
	g_cls_untracked = 0;
}

unsigned nscss_customprops_generation(void)
{
	return g_map_gen;
}

/* exported function documented in css/customprops.h */
unsigned nscss_customprops_debug_count(void)
{
	return (unsigned) g_map.count;
}

/* exported function documented in css/customprops.h */
bool nscss_customprops_debug_get(unsigned i, const char **name,
		const char **val, const char **raw, int *flags)
{
	const struct cp_def *d;

	if (i >= g_map.count)
		return false;
	d = &g_map.defs[i];
	if (name != NULL)
		*name = d->name;
	if (val != NULL)
		*val = d->val;
	if (raw != NULL)
		*raw = d->raw;
	if (flags != NULL)
		*flags = d->weak | (d->rank << 1) | (d->scoped << 4) |
				(d->conflict << 5);
	return true;
}

/* exported function documented in css/customprops.h */
void nscss_customprops_unresolve(void)
{
	size_t i;

	for (i = 0; i < g_map.count; i++) {
		struct cp_def *d = &g_map.defs[i];
		char *copy;

		if (d->raw == NULL)
			continue;
		/* Untouched by any resolve: nothing to restore, and the weak
		 * flag it carries was derived from this same text. */
		if (d->vallen == d->rawlen &&
				memcmp(d->val, d->raw, d->rawlen) == 0)
			continue;

		copy = malloc(d->rawlen + 1);
		if (copy == NULL)
			continue;	/* keep the resolved value; no worse */
		memcpy(copy, d->raw, d->rawlen);
		copy[d->rawlen] = '\0';
		free(d->val);
		d->val = copy;
		d->vallen = d->rawlen;
		/* Re-derive in cp_resolve_map, exactly as cp_map_set does when
		 * a full rescan overwrites the def with the same text. */
		d->weak = 0;
		g_map_dirty = 1;
	}
}

void nscss_customprops_set_viewport_height(int viewport_px)
{
	g_viewport_h = viewport_px > 0 ? viewport_px : 0;
}

void nscss_customprops_set_scripting(bool enabled)
{
	g_scripting = enabled ? 1 : 0;
}

void nscss_customprops_set_dark_mode(bool dark)
{
	g_dark = dark ? 1 : 0;
}

bool nscss_customprops_dark_mode(void)
{
	return g_dark != 0;
}

void nscss_customprops_set_document_scheme(int scheme)
{
	g_doc_dark = scheme == 2 ? 1 : scheme == 1 ? 0 : -1;
}

bool nscss_customprops_set_root_classes(const char *html_cls,
		const char *body_cls)
{
	bool changed = false;
	unsigned k;

	if (g_cls_untracked &&
	    (!cp_str_eq_null(g_root_cls, html_cls) ||
	     !cp_str_eq_null(g_body_cls, body_cls)))
		changed = true;

	free(g_root_cls);
	free(g_body_cls);
	g_root_cls = html_cls != NULL ? strdup(html_cls) : NULL;
	g_body_cls = body_cls != NULL ? strdup(body_cls) : NULL;

	for (k = 0; k < g_cls_seen_n; k++) {
		const char *list = g_cls_seen[k].on_body ?
				g_body_cls : g_root_cls;
		unsigned char now = list != NULL && cp_cls_in(list,
				g_cls_seen[k].name,
				strlen(g_cls_seen[k].name));

		if (now != g_cls_seen[k].present) {
			g_cls_seen[k].present = now;
			changed = true;
		}
	}
	return changed;
}

void nscss_customprops_collect(const char *src, size_t len, int viewport_px)
{
	if (viewport_px > 0)
		g_viewport = viewport_px;

	if (src == NULL || len == 0 || len > CP_MAX_SRC)
		return;
	/* Cheap skip: no custom property definition can exist without "--". */
	if (cp_memstr(src, len, "--", 2) == NULL)
		return;

	if (cp_collect_defs(src, len, &g_map, g_viewport) != 0)
		return;
	/* Last-wins overwrites don't change the count, so any successful
	 * collect may have introduced values needing a nested-var pass. */
	if (g_map.count > 0)
		g_map_dirty = 1;
}

uint64_t nscss_customprops_fingerprint(void)
{
	/* FNV-1a 64 per entry, XOR-combined so collection order is
	 * irrelevant (names are unique in the map, so entries cannot
	 * cancel each other out). */
	uint64_t sum = 1469598103934665603ULL;
	size_t i;

	for (i = 0; i < g_map.count; i++) {
		const struct cp_def *d = &g_map.defs[i];
		uint64_t h = 1469598103934665603ULL;
		size_t k;

		for (k = 0; k < d->namelen; k++)
			h = (h ^ (unsigned char) d->name[k]) *
					1099511628211ULL;
		h = (h ^ (unsigned char) ':') * 1099511628211ULL;
		for (k = 0; k < d->vallen; k++)
			h = (h ^ (unsigned char) d->val[k]) *
					1099511628211ULL;
		h = (h ^ (unsigned) (d->weak | d->rank << 1 |
				d->scoped << 3 | d->conflict << 4)) *
				1099511628211ULL;
		sum ^= h;
	}

	sum ^= (uint64_t) g_map.count << 32;
	sum ^= (unsigned) g_viewport_h;

	return sum;
}

/* From s[i] == '{', return the index of the matching '}' (depth-balanced,
 * skipping strings/comments), or len if unbalanced. */
static size_t cp_find_matching_brace(const char *s, size_t len, size_t i)
{
	int depth = 0;
	while (i < len) {
		char c = s[i];
		if (c == '/' && i + 1 < len && s[i + 1] == '*') {
			i = cp_skip_comment(s, len, i);
			continue;
		}
		if (c == '"' || c == '\'') {
			i = cp_skip_string(s, len, i);
			continue;
		}
		if (c == '{') {
			depth++;
		} else if (c == '}') {
			depth--;
			if (depth == 0)
				return i;
		}
		i++;
	}
	return len;
}

static int gc_isspace(char ch);	/* defined below */

/* Substitute var() over [s, s+len) repeatedly until it stabilises, resolving
 * against `local` first then `global`. Returns a malloc'd NUL-terminated
 * buffer (caller frees) and sets *out_len, or NULL on OOM. */
static char *cp_resolve_text(const char *s, size_t len, struct cp_map *local,
		struct cp_map *global, int expand, size_t *out_len)
{
	struct cp_buf cur = { NULL, 0, 0 };
	struct cp_buf nxt = { NULL, 0, 0 };
	int pass;

	if (cp_buf_add(&cur, s, len) != 0) {
		free(cur.data);
		return NULL;
	}

	for (pass = 0; pass < CP_MAX_PASS; pass++) {
		int changed = 0;
		if (cp_substitute_once(cur.data, cur.len, local, global, expand,
				&nxt, &changed) != 0) {
			free(cur.data);
			free(nxt.data);
			return NULL;
		}
		{ struct cp_buf t = cur; cur = nxt; nxt = t; }
		if (!changed)
			break;
		if (cp_memstr(cur.data, cur.len, "var(", 4) == NULL &&
				cp_memstr(cur.data, cur.len, "VAR(", 4) == NULL)
			break;
	}

	free(nxt.data);
	*out_len = cur.len;
	if (cur.data == NULL) {
		/* empty range: hand back an empty NUL-terminated buffer */
		cur.data = malloc(1);
		if (cur.data == NULL)
			return NULL;
		cur.data[0] = '\0';
	}
	return cur.data;
}



char *nscss_customprops_expand_value(const char *src, size_t len,
		size_t *out_len)
{
	if (src == NULL || len == 0 || len > CP_MAX_SRC)
		return NULL;

	/* Fast path: no reference, nothing to expand. Keeps the cost of this
	 * entry point at one substring search for the common case. */
	if (cp_memstr(src, len, "var(", 4) == NULL &&
			cp_memstr(src, len, "VAR(", 4) == NULL)
		return NULL;

	if (g_map_dirty) {
		if (cp_resolve_map(&g_map) != 0)
			return NULL;
		g_map_dirty = 0;
	}

	return cp_resolve_text(src, len, NULL, &g_map, 1, out_len);
}

char *nscss_resolve_custom_properties(const char *src, size_t len,
		size_t *out_len)
{
	(void) out_len;

	if (src == NULL || len == 0 || len > CP_MAX_SRC)
		return NULL;

	/* Register this sheet's own definitions. The browser's pipeline no
	 * longer runs this pass at all -- html_css_new_selection_context()
	 * has already collected the palette from every sheet's source, so
	 * doing it again off rewritten text found nothing new (see the
	 * retirement note in html/css.c). It stays for the host harnesses,
	 * which drive the standalone rewrites one by one and expect this one
	 * to keep the palette fed. */
	nscss_customprops_collect(src, len, 0);

	/* The substitution itself is gone. libcss resolves var() per element,
	 * with the real cascade behind it (see cp_substitute_once), so the
	 * sheet-path walk had been emitting every reference verbatim for some
	 * time -- while still indexing the sheet by selector, collecting each
	 * block's definitions, and copying the whole text twice per block to
	 * produce it byte for byte. On ibm.com's two megabyte bundles that
	 * was 1.04s of the rewrite pipeline for a 0-byte change, and the
	 * "changed" result then forced a libcss re-parse of a sheet that
	 * nothing else had touched. Returning NULL is the honest answer: the
	 * caller keeps the text it has, and a sheet no other pass rewrote
	 * keeps its original parse.
	 *
	 * The per-block scoping that walk carried (a rule-local map, then the
	 * tokens of every other block with the same selector -- apple.com's
	 * split `.button` rules -- then the global palette) went with it: it
	 * only ever fed a substitution that no longer happens. The expand=1
	 * callers resolve against the global palette. */
	return NULL;
}

/* ---- grid-template-columns -> column-count proxy ------------------------ */

static int gc_isident(char ch)
{
	return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
	       (ch >= '0' && ch <= '9') || ch == '-' || ch == '_';
}

static int gc_isspace(char ch)
{
	return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\f';
}

/* ---- place-* shorthands -> their longhands ------------------------------ */

/* The flow-relative (logical) properties are libcss's own: it parses every
 * longhand and shorthand and maps each to its physical side from the
 * element's computed writing-mode and direction, so no text pass may touch
 * them -- a rename here could only assume LTR, and `direction: rtl` would
 * be lost. What remains of this pass is the Box Alignment shorthands, which
 * libcss predates: `place-self: A [B]` is align-self A / justify-self B (one
 * value = both). Both longhands of each pair are known to it, so the
 * expansion is exact. brave.com's comparison cards end their flex line with
 * `.place-self-end{place-self:end}`; with the shorthand dropped the button
 * kept align-self:auto and was STRETCHED to the leftover height of the card
 * instead of sitting at its own 44px against the bottom edge. */
/* `whole` = the value is NOT split between the two sides: it is one value
 * both longhands take in full. Unused by the remaining entries; kept so the
 * expander stays general. */
struct logshort { const char *logical; const char *first; const char *second;
		int whole; };

static const struct logshort logical_shorthands[] = {
	{ "place-self",     "align-self",     "justify-self"     },
	{ "place-items",    "align-items",    "justify-items"    },
	{ "place-content",  "align-content",  "justify-content"  },
	{ NULL, NULL, NULL }
};

/* Expand one `<logical-shorthand>: <v1> [<v2>]` at SRC[i]. Returns the offset
 * just past the value on success (so the caller can drop the original text),
 * or 0 if this is not such a declaration. */
static size_t cp_expand_logical_shorthand(const char *src, size_t len, size_t i,
		const struct logshort *m, struct cp_buf *out)
{
	size_t k, vs, ve, depth = 0, split;
	int important = 0;

	k = i + strlen(m->logical);
	while (k < len && gc_isspace(src[k]))
		k++;
	if (k >= len || src[k] != ':')
		return 0;
	k++;
	while (k < len && gc_isspace(src[k]))
		k++;

	vs = k;
	while (k < len) {
		char c = src[k];
		if (c == '"' || c == '\'') {
			k = cp_skip_string(src, len, k);
			continue;
		}
		if (c == '(') {
			depth++;
		} else if (c == ')') {
			/* a `)` that closes nothing: an @supports prelude,
			 * not a declaration (see nscss_rewrite_inset) */
			if (depth == 0)
				return 0;
			depth--;
		} else if (depth == 0 && c == '{') {
			return 0;	/* a selector such as `.place-items:hover{` */
		} else if (depth == 0 && (c == ';' || c == '}')) {
			break;
		}
		k++;
	}
	ve = k;
	while (ve > vs && gc_isspace(src[ve - 1]))
		ve--;
	/* `!important` belongs to both longhands, not to the second value */
	if (ve - vs >= 10 && strncasecmp(src + ve - 10, "!important", 10) == 0) {
		important = 1;
		ve -= 10;
		while (ve > vs && gc_isspace(src[ve - 1]))
			ve--;
	}
	if (ve == vs)
		return 0;

	/* Split on the first top-level space: two values, else one for both.
	 * A `whole` entry never splits -- both edges take the value entire. */
	split = m->whole ? ve : vs;
	depth = 0;
	while (split < ve) {
		char c = src[split];
		if (c == '"' || c == '\'') {
			split = cp_skip_string(src, ve, split);
			continue;
		}
		if (c == '(')
			depth++;
		else if (c == ')' && depth > 0)
			depth--;
		else if (depth == 0 && gc_isspace(c))
			break;
		split++;
	}

	{
		const char *v1 = src + vs;
		size_t v1len = split - vs;
		const char *v2 = v1;
		size_t v2len = v1len;

		if (split < ve) {
			size_t s2 = split;
			while (s2 < ve && gc_isspace(src[s2]))
				s2++;
			v2 = src + s2;
			v2len = ve - s2;
		}
		if (cp_buf_add(out, m->first, strlen(m->first)) != 0 ||
		    cp_buf_add(out, ":", 1) != 0 ||
		    cp_buf_add(out, v1, v1len) != 0 ||
		    (important && cp_buf_add(out, " !important", 11) != 0) ||
		    cp_buf_add(out, ";", 1) != 0 ||
		    cp_buf_add(out, m->second, strlen(m->second)) != 0 ||
		    cp_buf_add(out, ":", 1) != 0 ||
		    cp_buf_add(out, v2, v2len) != 0 ||
		    (important && cp_buf_add(out, " !important", 11) != 0))
			return 0;
	}
	return k;
}

/* ---- `inset` shorthand -> top/right/bottom/left -------------------------- */

/* libcss predates the `inset` shorthand, so `position:absolute; inset:0` --
 * the modern way to write "fill the containing block" -- leaves the box
 * absolutely positioned with all four offsets `auto`, i.e. sitting at its
 * static position at content size. CNN's carousel cards put their duration
 * badge and gradient overlay in such a box, so both dropped out of the card
 * and landed under the image instead of on top of it.
 *
 * Expand the shorthand the way the box-side shorthands work:
 *   inset:A            -> top/right/bottom/left:A
 *   inset:A B          -> top/bottom:A  right/left:B
 *   inset:A B C        -> top:A  right/left:B  bottom:C
 *   inset:A B C D      -> top:A  right:B  bottom:C  left:D
 * (inset-block / inset-inline are flow-relative and libcss's own.)
 * A trailing !important is carried onto every emitted declaration. */

/* Split a declaration value into whitespace-separated top-level components,
 * keeping bracketed groups (calc(...)) intact. Returns the count (<= max),
 * with each component as a (start,len) pair. */
static int cp_split_value(const char *v, size_t n, size_t *starts,
		size_t *lens, int max, int *important)
{
	int cnt = 0;
	size_t i = 0;

	*important = 0;
	/* strip a trailing !important */
	{
		size_t e = n;
		while (e > 0 && gc_isspace(v[e - 1]))
			e--;
		if (e >= 10 && strncasecmp(v + e - 10, "!important", 10) == 0) {
			*important = 1;
			n = e - 10;
		}
	}

	while (i < n && cnt < max) {
		size_t s;
		int depth = 0;

		while (i < n && gc_isspace(v[i]))
			i++;
		if (i >= n)
			break;
		s = i;
		while (i < n && (depth > 0 || !gc_isspace(v[i]))) {
			if (v[i] == '(')
				depth++;
			else if (v[i] == ')')
				depth--;
			i++;
		}
		starts[cnt] = s;
		lens[cnt] = i - s;
		cnt++;
	}
	return cnt;
}

char *nscss_rewrite_inset(const char *src, size_t len, size_t *out_len)
{
	struct cp_buf out = { NULL, 0, 0 };
	size_t i = 0, copied = 0;
	int changed = 0;

	if (src == NULL || len == 0 || len > CP_MAX_SRC)
		return NULL;
	if (cp_memstr(src, len, "inset", 5) == NULL &&
			cp_memstr(src, len, "INSET", 5) == NULL)
		return NULL;

	while (i < len) {
		char ch = src[i];
		size_t nl = 0;

		if (ch == '/' && i + 1 < len && src[i + 1] == '*') {
			i = cp_skip_comment(src, len, i);
			continue;
		}
		if (ch == '"' || ch == '\'') {
			i = cp_skip_string(src, len, i);
			continue;
		}
		if ((ch != 'i' && ch != 'I') ||
				(i > 0 && cp_is_name_ch((unsigned char) src[i - 1]))) {
			i++;
			continue;
		}

		if (i + 5 <= len &&
				strncasecmp(src + i, "inset", 5) == 0 &&
				(i + 5 == len || !cp_is_name_ch(
					(unsigned char) src[i + 5]))) {
			nl = 5;
		}
		if (nl == 0) {
			i++;
			continue;
		}

		{
			size_t k = i + nl, vs, ve;
			size_t starts[4], lens[4];
			int cnt, important, n;
			const char *sides[4];
			const char *vals[4];
			size_t vlens[4];

			while (k < len && gc_isspace(src[k]))
				k++;
			if (k >= len || src[k] != ':') {
				i += nl;
				continue;
			}
			vs = k + 1;
			ve = vs;
			{
				/* The value ends at `;` or `}` outside any
				 * parentheses. A `{`, or a `)` that closes
				 * nothing, means this was never a declaration:
				 * `@supports (inset:0){` reads as inset: with the
				 * value `0`, and without these two stops the scan
				 * ran on through the prelude's `)` (depth -1, so
				 * no `;` ever counted) to the END OF THE SHEET,
				 * and the rewrite pasted four side declarations
				 * over everything after it. hosttools/declpos.css
				 * keeps the case. */
				int depth = 0, decl = 1;
				while (ve < len) {
					char c = src[ve];
					if (c == '(') {
						depth++;
					} else if (c == ')') {
						if (depth == 0) {
							decl = 0;
							break;
						}
						depth--;
					} else if (depth == 0 && c == '{') {
						decl = 0;
						break;
					} else if (depth == 0 &&
							(c == ';' || c == '}')) {
						break;
					}
					ve++;
				}
				if (!decl) {
					i += nl;
					continue;
				}
			}

			cnt = cp_split_value(src + vs, ve - vs, starts, lens,
					4, &important);
			if (cnt < 1) {
				i = ve;
				continue;
			}
			for (n = 0; n < cnt; n++) {
				vals[n] = src + vs + starts[n];
				vlens[n] = lens[n];
			}

			{
				sides[0] = "top";
				sides[1] = "right";
				sides[2] = "bottom";
				sides[3] = "left";
				n = 4;
				if (cnt == 1) {
					vals[1] = vals[2] = vals[3] = vals[0];
					vlens[1] = vlens[2] = vlens[3] =
							vlens[0];
				} else if (cnt == 2) {
					vals[2] = vals[0]; vlens[2] = vlens[0];
					vals[3] = vals[1]; vlens[3] = vlens[1];
				} else if (cnt == 3) {
					vals[3] = vals[1]; vlens[3] = vlens[1];
				}
			}

			if (cp_buf_add(&out, src + copied, i - copied) != 0)
				goto oom;
			for (cnt = 0; cnt < n; cnt++) {
				if ((cnt != 0 && cp_buf_add(&out, ";", 1) != 0) ||
				    cp_buf_add(&out, sides[cnt],
						strlen(sides[cnt])) != 0 ||
				    cp_buf_add(&out, ":", 1) != 0 ||
				    cp_buf_add(&out, vals[cnt], vlens[cnt]) != 0)
					goto oom;
				if (important && cp_buf_add(&out, "!important",
						10) != 0)
					goto oom;
			}
			copied = ve;
			i = ve;
			changed = 1;
		}
	}

	if (!changed) {
		free(out.data);
		return NULL;
	}
	if (cp_buf_add(&out, src + copied, len - copied) != 0)
		goto oom;
	*out_len = out.len;
	return out.data;	/* NUL-terminated */

oom:
	free(out.data);
	return NULL;
}

char *nscss_rewrite_logical_props(const char *src, size_t len, size_t *out_len)
{
	struct cp_buf out = { NULL, 0, 0 };
	size_t i = 0, copied = 0;
	int changed = 0;

	if (src == NULL || len == 0 || len > CP_MAX_SRC)
		return NULL;

	/* fast reject: nothing this pass rewrites is here at all */
	if (cp_memstr(src, len, "place-", 6) == NULL)
		return NULL;

	while (i < len) {
		char ch = src[i];

		if (ch == '/' && i + 1 < len && src[i + 1] == '*') {
			i += 2;
			while (i + 1 < len &&
			       !(src[i] == '*' && src[i + 1] == '/'))
				i++;
			i = (i + 1 < len) ? i + 2 : len;
			continue;
		}
		if (ch == '"' || ch == '\'') {
			/* Escaped quotes in a selector are literals; see
			 * cp_skip_string(). An open-coded loop here used to
			 * swallow the rest of the sheet. */
			i = cp_skip_string(src, len, i);
			continue;
		}

		/* a property name begins after { ; or whitespace following one */
		if (ch == 'p' && (i == 0 || !gc_isident(src[i - 1]))) {
			const struct logshort *sh;

			for (sh = logical_shorthands; sh->logical != NULL; sh++) {
				size_t nl;
				size_t end, pre;

				/* Two byte compares before the strlen and the
				 * strncasecmp. `i`/`m`/`p`/`b`/`t` at an
				 * identifier start are everywhere in a real
				 * sheet, and running all 37 table entries at
				 * each one was the whole cost of this pass
				 * (73ms of 647ms on discord's 2.5MB sheet,
				 * for a sheet it does not even rewrite). */
				if (cp_lc(ch) != sh->logical[0] ||
				    i + 1 >= len ||
				    cp_lc(src[i + 1]) != sh->logical[1])
					continue;

				nl = strlen(sh->logical);
				if (i + nl > len ||
				    strncasecmp(src + i, sh->logical, nl) != 0)
					continue;
				pre = out.len;
				if (cp_buf_add(&out, src + copied, i - copied)
						!= 0) {
					free(out.data);
					return NULL;
				}
				end = cp_expand_logical_shorthand(src, len, i,
						sh, &out);
				if (end == 0) {
					/* not a declaration after all (or
					 * out of memory half way): un-commit
					 * the prefix and any partial output */
					out.len = pre;
					continue;
				}
				copied = end;
				i = end;
				changed = 1;
				break;
			}
			if (sh->logical != NULL)
				continue;

		}
		i++;
	}

	if (!changed) {
		free(out.data);
		return NULL;
	}
	if (cp_buf_add(&out, src + copied, len - copied) != 0) {
		free(out.data);
		return NULL;
	}
	*out_len = out.len;
	return out.data;	/* NUL-terminated */
}



/* Defined with the other text helpers, below. */
static const char *cp_memstr_ci(const char *h, size_t hlen, const char *n,
		size_t nlen);

/* exported interface documented in css/customprops.h */
char *nscss_rewrite_intrinsic_max(const char *src, size_t len, size_t *out_len)
{
	static const char INS[] = "align-self:flex-start;";
	struct cp_buf out = { NULL, 0, 0 };
	size_t i = 0, copied = 0;
	size_t block = 0;		/* offset of the current block's '{' */
	size_t done_block = (size_t) -1;	/* block already annotated */
	int changed = 0;

	if (src == NULL || len == 0 || len > CP_MAX_SRC)
		return NULL;

	/* fast reject: no intrinsic keyword anywhere */
	if (cp_memstr(src, len, "-content", 8) == NULL)
		return NULL;

	while (i < len) {
		char ch = src[i];

		if (ch == '/' && i + 1 < len && src[i + 1] == '*') {
			i += 2;
			while (i + 1 < len &&
			       !(src[i] == '*' && src[i + 1] == '/'))
				i++;
			i = (i + 1 < len) ? i + 2 : len;
			continue;
		}
		if (ch == '"' || ch == '\'') {
			/* Escaped quotes in a selector are literals; see
			 * cp_skip_string(). */
			i = cp_skip_string(src, len, i);
			continue;
		}
		if (ch == '{') {
			block = i;
			i++;
			continue;
		}

		/* An at-rule prelude is not a declaration list: `@media
		 * (max-width:1024.98px)` names the same word as a media
		 * FEATURE. Skip to the block's `{` (the handler above then
		 * records it) so nothing is ever inserted into the prelude --
		 * that would invalidate the query and drop every rule in it. */
		if (ch == '@') {
			while (i < len && src[i] != '{' && src[i] != ';')
				i++;
			if (i < len && src[i] == ';')
				i++;
			continue;
		}

		/* a `max-width` property name at a declaration boundary */
		if ((ch == 'm' || ch == 'M') &&
		    (i == 0 || !gc_isident(src[i - 1]))) {
			size_t j = i;

			while (j < len && gc_isident(src[j]))
				j++;

			if (j - i == 9 &&
			    strncasecmp(src + i, "max-width", 9) == 0) {
				size_t k = j;

				while (k < len && gc_isspace(src[k]))
					k++;
				if (k < len && src[k] == ':') {
					size_t v = k + 1;
					size_t ve;
					int intrinsic = 0;

					while (v < len && gc_isspace(src[v]))
						v++;
					ve = v;
					while (ve < len && src[ve] != ';' &&
					       src[ve] != '}' && src[ve] != '!' &&
					       src[ve] != '{' && src[ve] != ')')
						ve++;

					/* max-content | min-content |
					 * fit-content, with or without a
					 * vendor prefix */
					if (cp_memstr_ci(src + v, ve - v,
							"-content", 8) != NULL)
						intrinsic = 1;

					/* Tailwind emits the -moz- prefixed
					 * declaration alongside the plain one,
					 * so annotate each block only once. */
					if (done_block == block)
						intrinsic = 0;

					if (intrinsic != 0) {
						done_block = block;
						if (cp_buf_add(&out,
							src + copied,
							i - copied) != 0 ||
						    cp_buf_add(&out, INS,
							sizeof(INS) - 1) != 0) {
							free(out.data);
							return NULL;
						}
						copied = i;
						changed = 1;
					}
					i = ve;
					continue;
				}
			}
			i = j;
			continue;
		}
		i++;
	}

	if (!changed) {
		free(out.data);
		return NULL;
	}
	if (cp_buf_add(&out, src + copied, len - copied) != 0) {
		free(out.data);
		return NULL;
	}
	*out_len = out.len;
	return out.data;	/* NUL-terminated */
}


/* Defined with the other text helpers, below. */
static const char *cp_memstr_ci(const char *h, size_t hlen, const char *n,
		size_t nlen);

/* --- transform: translate() ------------------------------------------------
 *
 * libcss has no `transform` property at all, so the whole declaration is
 * dropped. The idiom that hurts most is centring an absolutely positioned
 * child with `top:50%; transform:translateY(-50%)`: without the translate the
 * child is pushed half its parent's height too far down. gitea's repository
 * header is full of it -- the `T`/`S` keyboard hints sit below their input
 * boxes and every dropdown caret hangs off the bottom of its button.
 *
 * Only the translation is recoverable; it is a pure painting offset, so it is
 * smuggled through two properties libcss parses and NetSurf never reads:
 * `column-rule-width` (x) and `column-width` (y). Rotation, scaling and
 * matrices stay ignored, exactly as they are without this rewrite.
 *
 *   transform: translateY(-50%)  ->  ;column-width:1499950px
 *
 * layout_get_translate() decodes them and shifts the box. */

/* --- a calc() just big enough for a translate argument --------------------
 *
 * tailwind no longer writes its fractions out: `-translate-y-1/2` is
 * `--tw-translate-y: calc(calc(1 / 2 * 100%) * -1)`. That has to collapse to
 * `-50%` here, because the carrier holds one number and one unit.
 *
 * Units: 0 = plain number, 1 = px, 2 = percent. Only one operand of a product
 * may carry a unit, a divisor must be a plain number, and a sum needs both
 * sides in the same unit -- anything else (em, vh, a px+% mix) is a value this
 * encoding cannot express, and is reported as failure rather than guessed at. */
enum { CP_CU_NUM = 0, CP_CU_PX = 1, CP_CU_PCT = 2 };

struct cp_calc {
	const char *s;
	size_t n;
	size_t i;
	int bad;
	int depth;	/* open factors: `calc(((((` and `- - - -` recurse */
};

static void cp_calc_ws(struct cp_calc *c)
{
	while (c->i < c->n && gc_isspace(c->s[c->i]))
		c->i++;
}

static void cp_calc_expr(struct cp_calc *c, double *v, int *u);
static void cp_calc_factor_1(struct cp_calc *c, double *v, int *u);

/* Every nesting level is a C stack frame, and a thread's stack here is
 * small: a hostile `calc(((((...` must fail, not overflow it. */
static void cp_calc_factor(struct cp_calc *c, double *v, int *u)
{
	if (c->depth >= 32) {
		c->bad = 1;
		return;
	}
	c->depth++;
	cp_calc_factor_1(c, v, u);
	c->depth--;
}

static void cp_calc_factor_1(struct cp_calc *c, double *v, int *u)
{
	cp_calc_ws(c);
	if (c->i >= c->n) {
		c->bad = 1;
		return;
	}

	if (c->s[c->i] == '+' || c->s[c->i] == '-') {
		int neg = c->s[c->i] == '-';
		c->i++;
		cp_calc_factor(c, v, u);
		if (neg)
			*v = -*v;
		return;
	}

	/* `calc(` and a bare `(` are the same thing to us */
	if (c->i + 5 <= c->n && strncasecmp(c->s + c->i, "calc(", 5) == 0)
		c->i += 4;
	if (c->s[c->i] == '(') {
		c->i++;
		cp_calc_expr(c, v, u);
		cp_calc_ws(c);
		if (c->i < c->n && c->s[c->i] == ')')
			c->i++;
		else
			c->bad = 1;
		return;
	}

	{
		char tmp[40];
		char *ep = NULL;
		size_t j = c->i, k;

		while (j < c->n && (c->s[j] == '.' || c->s[j] == '+' ||
				c->s[j] == '-' || (c->s[j] >= '0' &&
				c->s[j] <= '9') ||
				c->s[j] == 'e' || c->s[j] == 'E'))
			j++;
		k = j - c->i;
		if (k == 0 || k >= sizeof(tmp)) {
			c->bad = 1;
			return;
		}
		memcpy(tmp, c->s + c->i, k);
		tmp[k] = '\0';
		*v = strtod(tmp, &ep);
		if (ep == tmp) {
			c->bad = 1;
			return;
		}
		c->i += (size_t) (ep - tmp);	/* where strtod stopped, not j */

		*u = CP_CU_NUM;
		if (c->i < c->n && c->s[c->i] == '%') {
			*u = CP_CU_PCT;
			c->i++;
		} else if (c->i + 2 <= c->n &&
				strncasecmp(c->s + c->i, "px", 2) == 0) {
			*u = CP_CU_PX;
			c->i += 2;
		} else if (c->i < c->n && gc_isident(c->s[c->i])) {
			c->bad = 1;	/* em/rem/vh/...: not expressible */
		}
	}
}

static void cp_calc_term(struct cp_calc *c, double *v, int *u)
{
	cp_calc_factor(c, v, u);

	for (;;) {
		double rv = 0;
		int ru = CP_CU_NUM;
		char op;

		cp_calc_ws(c);
		if (c->bad || c->i >= c->n)
			return;
		op = c->s[c->i];
		if (op != '*' && op != '/')
			return;
		c->i++;
		cp_calc_factor(c, &rv, &ru);
		if (c->bad)
			return;

		if (op == '*') {
			if (*u != CP_CU_NUM && ru != CP_CU_NUM) {
				c->bad = 1;
				return;
			}
			*v *= rv;
			if (ru != CP_CU_NUM)
				*u = ru;
		} else {
			if (ru != CP_CU_NUM || rv == 0.0) {
				c->bad = 1;
				return;
			}
			*v /= rv;
		}
	}
}

static void cp_calc_expr(struct cp_calc *c, double *v, int *u)
{
	cp_calc_term(c, v, u);

	for (;;) {
		double rv = 0;
		int ru = CP_CU_NUM;
		char op;

		cp_calc_ws(c);
		if (c->bad || c->i >= c->n)
			return;
		op = c->s[c->i];
		if (op != '+' && op != '-')
			return;
		c->i++;
		cp_calc_term(c, &rv, &ru);
		if (c->bad)
			return;

		if (*u != ru && *v != 0.0 && rv != 0.0) {
			c->bad = 1;
			return;
		}
		if (*u == CP_CU_NUM)
			*u = ru;
		*v += (op == '+') ? rv : -rv;
	}
}

/* Evaluate a whole calc() body. Returns 1 and fills *v / *u on success. */
static int cp_calc_eval(const char *s, size_t n, double *v, int *u)
{
	struct cp_calc c;

	c.s = s;
	c.n = n;
	c.i = 0;
	c.depth = 0;
	c.bad = 0;
	*v = 0;
	*u = CP_CU_NUM;

	cp_calc_expr(&c, v, u);
	cp_calc_ws(&c);

	return !c.bad && c.i == n;
}

/* End of a declaration value starting at \a j: the `;` or `}` outside any
 * string, comment or parentheses (or \a len). `filter:url("data:...;...")`
 * must not end at the `;` inside the string -- the walk then resumed inside
 * the string and read every quote after it the wrong way round. */
static size_t cp_decl_value_end(const char *src, size_t len, size_t j)
{
	int depth = 0;

	while (j < len) {
		char c = src[j];

		if (c == '"' || c == '\'') {
			j = cp_skip_string(src, len, j);
			continue;
		}
		if (c == '/' && j + 1 < len && src[j + 1] == '*') {
			j = cp_skip_comment(src, len, j);
			continue;
		}
		if (c == '(')
			depth++;
		else if (c == ')' && depth > 0)
			depth--;
		else if (depth == 0 && (c == ';' || c == '}'))
			break;
		j++;
	}
	return j;
}

/* ---- filter: invert() (standalone pass) ------------------------------ */

/* Whitespace, and the comments CSS allows wherever whitespace is allowed.
 * photopea.com parks a disabled second filter function in a comment right
 * after its invert(), and without this the value read as a filter LIST and
 * was declined. */
static size_t cp_inv_ws(const char *s, size_t end, size_t i)
{
	for (;;) {
		while (i < end && gc_isspace(s[i]))
			i++;
		if (i + 1 >= end || s[i] != '/' || s[i + 1] != '*')
			return i;
		i += 2;
		while (i + 1 < end && !(s[i] == '*' && s[i + 1] == '/'))
			i++;
		i = (i + 1 < end) ? i + 2 : end;
	}
}

/* Offset just past the ')' of a var() reference at \a i, or 0 if there is
 * none. The fallback may itself hold parentheses and further var()s, so the
 * scan balances rather than looking for the first ')'. */
static size_t cp_inv_var_end(const char *s, size_t end, size_t i)
{
	unsigned depth;

	if (i + 4 > end || strncasecmp(s + i, "var(", 4) != 0)
		return 0;

	depth = 1;
	for (i += 4; i < end; i++) {
		if (s[i] == '"' || s[i] == 0x27) {
			i = cp_skip_string(s, end, i) - 1;
			continue;
		}
		if (s[i] == '(') {
			depth++;
		} else if (s[i] == ')') {
			if (--depth == 0)
				return i + 1;
		}
	}

	return 0;
}

char *nscss_rewrite_filter_invert(const char *src, size_t len,
		size_t *out_len)
{
	struct cp_buf out = { NULL, 0, 0 };
	size_t i = 0, copied = 0;
	int changed = 0;

	if (src == NULL || len == 0 || len > CP_MAX_SRC)
		return NULL;
	if (cp_memstr(src, len, "invert", 6) == NULL &&
	    cp_memstr(src, len, "INVERT", 6) == NULL)
		return NULL;

	while (i < len) {
		char ch = src[i];
		size_t plen = 0;

		if (ch == '/' && i + 1 < len && src[i + 1] == '*') {
			i += 2;
			while (i + 1 < len &&
			       !(src[i] == '*' && src[i + 1] == '/'))
				i++;
			i = (i + 1 < len) ? i + 2 : len;
			continue;
		}
		if (ch == '"' || ch == '\'') {
			i = cp_skip_string(src, len, i);
			continue;
		}

		if ((ch == 'f' || ch == 'F') && i + 6 <= len &&
		    strncasecmp(src + i, "filter", 6) == 0)
			plen = 6;
		else if (ch == '-' && i + 14 <= len &&
			 strncasecmp(src + i, "-webkit-filter", 14) == 0)
			plen = 14;

		if (plen != 0 && (i == 0 || !gc_isident(src[i - 1])) &&
		    (i + plen == len || !gc_isident(src[i + plen]))) {
			size_t j = i + plen;
			size_t vstart, vend, k, vre, vs2 = 0, vl2 = 0;
			char lit[64];
			double frac = 0.0;
			unsigned amount;

			while (j < len && gc_isspace(src[j]))
				j++;
			if (j >= len || src[j] != ':') {	/* not a decl */
				i += plen;
				continue;
			}
			j++;

			while (j < len && gc_isspace(src[j]))
				j++;
			vstart = j;
			j = cp_decl_value_end(src, len, j);
			vend = j;
			while (vend > vstart && gc_isspace(src[vend - 1]))
				vend--;

			/* invert( <number> [%] | var(--x) ) and nothing else */
			k = vstart;
			if (vend - k < 8 ||
			    strncasecmp(src + k, "invert(", 7) != 0) {
				i = vend;
				continue;
			}
			k += 7;
			k = cp_inv_ws(src, vend, k);
			vre = cp_inv_var_end(src, vend, k);
			if (vre != 0) {
				vs2 = k;
				vl2 = vre - k;
				k = vre;
			} else {
				/* strtod needs a NUL-terminated view */
				char num[32];
				size_t nl = 0;

				while (k + nl < vend && nl < sizeof(num) - 1 &&
				       (src[k + nl] == '.' ||
					(src[k + nl] >= '0' &&
					 src[k + nl] <= '9')))
					nl++;
				if (nl == 0) {
					i = vend;
					continue;
				}
				memcpy(num, src + k, nl);
				num[nl] = '\0';
				frac = strtod(num, NULL);
				k += nl;

				if (k < vend && src[k] == '%') {
					frac /= 100.0;
					k++;
				}
			}
			k = cp_inv_ws(src, vend, k);
			if (k >= vend || src[k] != ')') {
				i = vend;
				continue;
			}
			k++;
			k = cp_inv_ws(src, vend, k);
			if (k != vend) {	/* a filter list */
				i = vend;
				continue;
			}

			if (frac < 0.0) frac = 0.0;
			if (frac > 1.0) frac = 1.0;
			amount = (unsigned) (frac * 255.0 + 0.5);

			if (vl2 != 0) {
				snprintf(lit, sizeof(lit),
					";column-rule-color:#4e5500;"
					NSCSS_INVERT_VAR_PROP ":");
			} else {
				snprintf(lit, sizeof(lit),
					";column-rule-color:#4e54%02x",
					amount);
			}

			/* Keep the original declaration (libcss drops it) and
			 * append the carrier right after it. */
			if (cp_buf_add(&out, src + copied, vend - copied) != 0 ||
			    cp_buf_add(&out, lit, strlen(lit)) != 0 ||
			    (vl2 != 0 &&
			     cp_buf_add(&out, src + vs2, vl2) != 0)) {
				free(out.data);
				return NULL;
			}
			copied = vend;
			i = vend;
			changed = 1;
			continue;
		}
		i++;
	}

	if (!changed) {
		free(out.data);
		return NULL;
	}
	if (cp_buf_add(&out, src + copied, len - copied) != 0) {
		free(out.data);
		return NULL;
	}
	*out_len = out.len;
	return out.data;	/* NUL-terminated */
}

/* @layer used to be flattened here -- the wrappers stripped, the statement
 * form dropped -- because libcss skipped an unknown at-rule together with
 * its whole body, which for a Tailwind v4 site is the entire sheet. libcss
 * parses @layer natively now, AND ranks it below unlayered CSS of the same
 * origin (CSS Cascade 5 6.1, css__selector_rank()). That precedence is not
 * something a text rewrite can express, so the pass had to go rather than
 * stay as a fallback: it threw the layer away before the parser saw it. */

/* ---- shadow-DOM selectors ---------------------------------------------- */

/* Does the selector-list part [s, s+n) consist of / contain a shadow-DOM
 * selector at nesting depth 0?  Only `:host`, `:host()`, `:host-context()`
 * and `::slotted()` count; a `:host` buried inside `:not(...)` is left alone
 * rather than guessed at.
 *
 * `::part()` is NOT in the list: libcss understands it natively now (it is a
 * combinator that walks to the shadow host), so a selector that only uses it
 * must reach the parser untouched. It used to be here, and since
 * cp_host_part_rewrite() has no stand-in for it, every `::part()` rule was
 * silently deleted along with its block. */
static int cp_part_is_shadow(const char *s, size_t n)
{
	static const char *names[] = {
		"host-context", "host", "slotted"
	};
	size_t i;
	int depth = 0;

	for (i = 0; i < n; i++) {
		char ch = s[i];
		size_t k;

		if (ch == '/' && i + 1 < n && s[i + 1] == '*') {
			i = cp_skip_comment(s, n, i) - 1;
			continue;
		}
		if (ch == '"' || ch == '\'') {
			i = cp_skip_string(s, n, i) - 1;
			continue;
		}
		if (ch == '(' || ch == '[') {
			depth++;
			continue;
		}
		if (ch == ')' || ch == ']') {
			depth--;
			continue;
		}
		if (depth != 0 || ch != ':')
			continue;

		k = i + 1;
		if (k < n && s[k] == ':')	/* pseudo-element form */
			k++;

		for (size_t m = 0; m < sizeof(names) / sizeof(names[0]); m++) {
			size_t nl = strlen(names[m]);

			if (k + nl <= n &&
					strncasecmp(s + k, names[m], nl) == 0 &&
					(k + nl == n ||
					 !gc_isident(s[k + nl]))) {
				return 1;
			}
		}
	}

	return 0;
}

static size_t cp_match_paren(const char *s, size_t n, size_t i);

/* Length of the TYPE selector leading a compound selector, or 0 if it starts
 * with something else.
 *
 * `:host(sel)` becomes "the host, which must also match sel", written by
 * gluing sel onto the stand-in for the host. The order matters: a compound
 * selector names its element type FIRST, so `:-ns-host nyt-betamax-pool`
 * would be a DESCENDANT and `[data-ns-shadow]nyt-betamax-pool` (the older
 * stand-in) an outright parse error that made libcss drop the whole rule --
 * which is how nytimes' video carousel lost
 * `:host(nyt-betamax-pool){display:contents}` (and with it the poster sizing
 * and the cover overlay, all written the same way).
 */
static size_t cp_type_sel_len(const char *s, size_t n)
{
	size_t i = 0;

	if (n == 0)
		return 0;

	if (s[0] == '*') {
		i = 1;
	} else if (gc_isident(s[0]) && (s[0] < '0' || s[0] > '9') &&
			s[0] != '-') {
		while (i < n && gc_isident(s[i]))
			i++;
	} else {
		return 0;
	}

	/* `ns|name` / `ns|*`: the namespace prefix belongs to the type. The
	 * `|=` of an attribute selector cannot appear here (that starts with
	 * '[', handled above), but guard anyway. */
	if (i + 1 < n && s[i] == '|' && s[i + 1] != '=') {
		i++;
		if (s[i] == '*') {
			i++;
		} else {
			while (i < n && gc_isident(s[i]))
				i++;
		}
	}

	return i;
}

/* Emit `[a, a+alen)` -- the argument of a :host() -- around the host stand-in
 * `scope`, keeping any leading type selector in front of it. */
/* What `:host` becomes.
 *
 * It used to become `[data-ns-shadow="<id>"]` -- the tree's own id, written
 * into the sheet TEXT. That made two components shipping byte-identical CSS
 * compile to two different stylesheets: the compiled-sheet cache missed, the
 * duplicate drop could not see they were the same bytes, and ibm.com parsed
 * one 716KB masthead sheet thirteen times over, keeping 1.4MB of compiled
 * rules for each copy.
 *
 * The marker names no tree. libcss answers it by asking whether the node
 * hosts the tree the sheet being matched is bound to (`:-ns-host`, backed by
 * the node_host_scope handler), which is the same question the attribute
 * compare was asking -- so the rewritten sheet no longer depends on which
 * shadow tree it was found in, and every copy of it is one compiled sheet. */
#define CP_HOST_MARKER     ":-ns-host"
#define CP_HOST_MARKER_LEN (sizeof(CP_HOST_MARKER) - 1)

static int cp_emit_host_compound(struct cp_buf *out, const char *a,
		size_t alen)
{
	size_t tlen;

	while (alen > 0 && gc_isspace(*a)) {
		a++;
		alen--;
	}
	while (alen > 0 && gc_isspace(a[alen - 1]))
		alen--;

	tlen = cp_type_sel_len(a, alen);

	if (tlen != 0 && cp_buf_add(out, a, tlen) != 0)
		return -1;
	if (cp_buf_add(out, CP_HOST_MARKER, CP_HOST_MARKER_LEN) != 0)
		return -1;
	if (alen > tlen && cp_buf_add(out, a + tlen, alen - tlen) != 0)
		return -1;

	return 0;
}

/* Emit `::slotted(sel)`, found at \a at, as an ordinary child selector.
 *
 * The COMPONENT's rules match a slotted node through the flat tree
 * (css_select_active_scope != 0 in flat_parent_element()), where its parent
 * is the `<slot>` that renders it. So `::slotted(sel)` is `slot > sel`, and
 * whatever compound precedes the pseudo-element already describes that slot
 * and is kept in front of it.
 *
 * `:-ns-slotted` is appended to the slotted compound: the scope gate admits
 * the whole component sheet for a slotted node, and the marker is how
 * selection tells these rules -- the only ones entitled to a slotted
 * subject -- from the sheet's ordinary shadow-internal rules
 * (slotted_only in libcss). Without it, `:host(c4d-link-list-item) span`
 * (rewritten `:-ns-host span`) reached ibm.com's slotted arrow
 * icons and centred them in the row.
 *
 * The one over-match is a slot's FALLBACK content, which is a flat child of
 * the slot too when nothing is assigned; `::slotted()` does not style that
 * -- but the marker now refuses it, since fallback content is shadow
 * content and the sheet is not admitted for it as slotted.
 *
 * paypal.com's footer is a grid that places each of its cells twice over:
 * `.global-footer--wrapper>*{grid-column:3/7}` for the shadow content and
 * `::slotted(*){grid-column:3/7;width:100%}` for the two light-DOM blocks
 * slotted into it. Dropping the second left the legal disclosure with no
 * placement at all: it auto-flowed into a leftover 0px-wide column and came
 * out as a one-word-per-line ribbon down the right edge of the page.
 */
static int cp_emit_slotted(struct cp_buf *out, const char *s, size_t n,
		size_t at)
{
	size_t open = at + 9;		/* the '(' of "::slotted(" */
	size_t close = cp_match_paren(s, n, open);
	const char *a = s + open + 1;
	size_t alen = (close < n && close > open + 1) ? close - open - 1 : 0;
	size_t plen = at;
	int loose = (at == 0);		/* prefix does not end in a compound */

	while (alen > 0 && gc_isspace(*a)) {
		a++;
		alen--;
	}
	while (alen > 0 && gc_isspace(a[alen - 1]))
		alen--;

	while (plen > 0 && gc_isspace(s[plen - 1])) {
		plen--;
		loose = 1;		/* descendant combinator */
	}
	if (plen > 0 && (s[plen - 1] == '>' || s[plen - 1] == '+' ||
			s[plen - 1] == '~'))
		loose = 1;

	/* `slot[name=x]::slotted(a)` names its slot already; `.wrap ::slotted(a)`
	 * and a bare `::slotted(a)` need one supplied. */
	if (plen != 0 && cp_buf_add(out, s, plen) != 0)
		return -1;
	if (loose && cp_buf_add(out, plen != 0 ? " slot" : "slot",
			plen != 0 ? 5 : 4) != 0)
		return -1;

	if (cp_buf_add(out, " > ", 3) != 0)
		return -1;
	if (alen != 0) {
		if (cp_buf_add(out, a, alen) != 0)
			return -1;
	} else if (cp_buf_add(out, "*", 1) != 0) {
		return -1;
	}
	if (cp_buf_add(out, ":-ns-slotted", 12) != 0)
		return -1;

	/* Anything after the pseudo-element still describes the slotted node's
	 * own subtree, so it carries over unchanged. */
	if (close + 1 < n && cp_buf_add(out, s + close + 1, n - close - 1) != 0)
		return -1;

	return 0;
}

/* Rewrite the `:host` forms in one selector-list part into something that can
 * still match, and say whether that was possible.
 *
 * A shadow tree's own <style> is scoped before libcss ever sees it
 * (html_stylesheet_from_domnode), which turns `:host` into the `:-ns-host`
 * marker. A <link> inside the same shadow root gets no such treatment -- its
 * bytes arrive from the network long after the element was seen -- so its
 * `:host` rules used to be dropped here. paypal.com's global nav
 * hides itself with an inline `:host{visibility:hidden}` and un-hides itself
 * with `:host{visibility:visible}` from the LINKED sheet: only the first half
 * survived, and the whole header -- logo, nav, Log In and Sign Up -- was
 * painted with visibility:hidden.
 *
 * It gets the same `:-ns-host` marker: libcss resolves that against whichever
 * tree the sheet is bound to, so a linked sheet now says exactly what an
 * inline one says. (The stand-in here used to be a bare `[data-ns-shadow]`,
 * which matched ANY shadow host -- including a component nested inside the
 * tree -- because the value it needed was not known at rewrite time.)
 *
 * `::slotted()` is handled by cp_emit_slotted() above; `::part()` and
 * `:host-context()` have no stand-in at all and are still dropped.
 */
static int cp_host_part_rewrite(struct cp_buf *out, const char *s, size_t n)
{
	size_t i = 0, copied = 0;
	int hosts = 0;

	/* `::slotted()` is the one shadow selector that names a LIGHT node, so
	 * it is rewritten whole rather than in place: the compound before it
	 * describes the slot and has to go. */
	for (i = 0; i + 10 <= n; i++) {
		if (s[i] == '(') {
			i = cp_match_paren(s, n, i);
			continue;
		}
		if (s[i] == '[') {
			while (i < n && s[i] != ']')
				i++;
			continue;
		}
		if (s[i] == ':' && strncasecmp(s + i, "::slotted(", 10) == 0)
			return cp_emit_slotted(out, s, n, i) == 0;
	}

	for (i = 0; i < n; i++) {
		char ch = s[i];
		size_t rest;

		if (ch == '/' && i + 1 < n && s[i + 1] == '*') {
			i = cp_skip_comment(s, n, i) - 1;
			continue;
		}
		if (ch == '"' || ch == '\'') {
			i = cp_skip_string(s, n, i) - 1;
			continue;
		}
		if (ch == '(' || ch == '[') {
			/* A :host buried in :not(...) is not ours to touch;
			 * cp_part_is_shadow() ignores those too. */
			size_t k = i;
			int d = 0;

			for (; k < n; k++) {
				if (s[k] == '(' || s[k] == '[')
					d++;
				else if ((s[k] == ')' || s[k] == ']') && --d == 0)
					break;
			}
			i = k;
			continue;
		}
		if (ch != ':')
			continue;

		/* `::part()` is understood downstream, so it passes through
		 * untouched -- `:host::part(x)` rewrites its `:host` half and
		 * keeps the rest. */
		if (n - i >= 7 && strncasecmp(s + i, "::part", 6) == 0 &&
				!gc_isident(s[i + 6])) {
			i += 5;		/* the loop's i++ takes the sixth */
			continue;
		}

		/* `::slotted` and `:host-context` are unrepresentable: give up
		 * on the whole part. */
		if (i + 1 < n && s[i + 1] == ':')
			return 0;
		if (n - i >= 13 && strncasecmp(s + i, ":host-context", 13) == 0)
			return 0;
		if (n - i < 5 || strncasecmp(s + i, ":host", 5) != 0)
			continue;
		if (n - i > 5 && gc_isident(s[i + 5]))
			continue;	/* :hostile-looking-pseudo */

		rest = i + 5;
		if (cp_buf_add(out, s + copied, i - copied) != 0)
			return 0;

		/* `:host(sel)` -- the argument must match the host too, so it
		 * joins the same compound (type selector first). */
		if (rest < n && s[rest] == '(') {
			size_t close = cp_match_paren(s, n, rest);
			size_t a = rest + 1;
			size_t alen = (close < n && close > a) ? close - a : 0;

			if (cp_emit_host_compound(out, s + a, alen) != 0)
				return 0;
			rest = (close < n) ? close + 1 : n;
		} else if (cp_buf_add(out, CP_HOST_MARKER,
				CP_HOST_MARKER_LEN) != 0) {
			return 0;
		}

		copied = rest;
		i = rest - 1;
		hosts = 1;
	}

	if (hosts == 0)
		return 0;

	return cp_buf_add(out, s + copied, n - copied) == 0;
}

char *nscss_drop_shadow_selectors_scoped(const char *src, size_t len,
		size_t *out_len, bool in_shadow)
{
	struct cp_buf out = { NULL, 0, 0 };
	size_t i = 0, start = 0;
	int changed = 0;

	if (src == NULL || len == 0 || len > CP_MAX_SRC)
		return NULL;

	if (cp_memstr(src, len, ":host", 5) == NULL &&
			cp_memstr(src, len, ":HOST", 5) == NULL &&
			cp_memstr(src, len, "::slotted", 9) == NULL &&
			cp_memstr(src, len, "::part", 6) == NULL)
		return NULL;

	/* `start` is the first byte of the prelude being accumulated. Every
	 * construct that ends a prelude -- `{`, `}`, `;` -- resets it, so an
	 * at-rule's own prelude (which must never be touched, see the
	 * @media(max-width:...) trap) is recognised by its leading `@` and
	 * copied through untouched. */
	while (i < len) {
		char ch = src[i];
		size_t ps, pe, seg, j;
		int kept;

		if (ch == '/' && i + 1 < len && src[i + 1] == '*') {
			i = cp_skip_comment(src, len, i);
			continue;
		}
		if (ch == '"' || ch == '\'') {
			i = cp_skip_string(src, len, i);
			continue;
		}
		if (ch == '}' || ch == ';') {
			if (cp_buf_add(&out, src + start, i + 1 - start) != 0)
				goto oom;
			i++;
			start = i;
			continue;
		}
		if (ch != '{') {
			i++;
			continue;
		}

		/* [start, i) is a prelude. */
		ps = start;
		pe = i;
		while (ps < pe && gc_isspace(src[ps]))
			ps++;

		if (ps == pe || src[ps] == '@') {
			/* At-rule or empty: copy prelude and brace as is, and
			 * start a fresh prelude inside the block. */
			if (cp_buf_add(&out, src + start, i + 1 - start) != 0)
				goto oom;
			i++;
			start = i;
			continue;
		}

		/* Emit the leading whitespace we skipped, then the surviving
		 * comma-separated parts. */
		if (cp_buf_add(&out, src + start, ps - start) != 0)
			goto oom;

		kept = 0;
		seg = ps;
		for (j = ps; j <= pe; j++) {
			int depth = 0;

			if (j < pe) {
				char c2 = src[j];

				if (c2 == '/' && j + 1 < pe &&
						src[j + 1] == '*') {
					j = cp_skip_comment(src, pe, j) - 1;
					continue;
				}
				if (c2 == '"' || c2 == '\'') {
					j = cp_skip_string(src, pe, j) - 1;
					continue;
				}
				if (c2 == '(' || c2 == '[') {
					size_t k = j;
					int d = 0;

					/* skip balanced group wholesale so a
					 * comma inside :not(a,b) is not a
					 * list separator */
					for (; k < pe; k++) {
						if (src[k] == '(' ||
								src[k] == '[')
							d++;
						else if (src[k] == ')' ||
								src[k] == ']')
							if (--d == 0)
								break;
					}
					j = k;
					continue;
				}
				if (c2 != ',')
					continue;
				(void) depth;
			}

			/* [seg, j) is one part of the list. */
			if (!cp_part_is_shadow(src + seg, j - seg)) {
				if (kept && cp_buf_add(&out, ",", 1) != 0)
					goto oom;
				if (cp_buf_add(&out, src + seg,
						j - seg) != 0)
					goto oom;
				kept = 1;
			} else {
				struct cp_buf hb = { NULL, 0, 0 };

				if (in_shadow &&
					cp_host_part_rewrite(&hb, src + seg,
						j - seg) && hb.len != 0) {
					if ((kept &&
					     cp_buf_add(&out, ",", 1) != 0) ||
					    cp_buf_add(&out, hb.data,
							hb.len) != 0) {
						free(hb.data);
						goto oom;
					}
					kept = 1;
				}
				free(hb.data);
				changed = 1;
			}
			seg = j + 1;
		}

		if (kept == 0) {
			/* Whole list was unmatchable: drop the rule and its
			 * block. Roll the output back to where this prelude
			 * started. */
			int depth = 1;

			out.len -= (ps - start);
			if (out.data != NULL)
				out.data[out.len] = '\0';

			i++;
			while (i < len && depth > 0) {
				char c3 = src[i];

				if (c3 == '/' && i + 1 < len &&
						src[i + 1] == '*') {
					i = cp_skip_comment(src, len, i);
					continue;
				}
				if (c3 == '"' || c3 == '\'') {
					i = cp_skip_string(src, len, i);
					continue;
				}
				if (c3 == '{')
					depth++;
				else if (c3 == '}')
					depth--;
				i++;
			}
			changed = 1;
			start = i;
			continue;
		}

		if (cp_buf_add(&out, "{", 1) != 0)
			goto oom;
		i++;
		start = i;
	}

	if (cp_buf_add(&out, src + start, len - start) != 0)
		goto oom;

	if (!changed) {
		free(out.data);
		return NULL;
	}

	*out_len = out.len;
	return out.data;	/* NUL-terminated */

oom:
	free(out.data);
	return NULL;
}

/* The three-argument spelling every host harness and the pass tables use:
 * a plain document sheet, where `:host` matches nothing. */
char *nscss_drop_shadow_selectors(const char *src, size_t len,
		size_t *out_len)
{
	return nscss_drop_shadow_selectors_scoped(src, len, out_len, false);
}

/* True if an @supports condition [c, c+n) is a feature this port emulates and
 * should therefore be unwrapped (its rules promoted to top level). libcss knows
 * nothing of @supports, so per the CSS spec it discards the whole block --
 * taking the site's real grid/flex layout with it (e.g. BBC's card rows live
 * ENTIRELY inside `@supports (display: grid)`, so the page falls back to a
 * broken calc()-width flow libcss also can't compute). We emulate grid via the
 * grid->flex/table rewrites, so a positive `(display: grid)` / `(display: flex)`
 * test is effectively true for us: unwrap it. Negated tests (`not (...)`) guard
 * *fallback* rules meant for non-supporting UAs; leave those discarded. */
static int cp_supports_emulated(const char *c, size_t n)
{
	/* negated / "selector()" queries: leave to libcss (discarded) */
	if (cp_memstr(c, n, "not", 3) != NULL ||
			cp_memstr(c, n, "selector", 8) != NULL)
		return 0;
	return cp_memstr(c, n, "grid", 4) != NULL ||
		cp_memstr(c, n, "flex", 4) != NULL;
}

/* Unwrap `@supports (<emulated>) { ... }` blocks, promoting their contents to
 * top level so libcss (which drops all @supports) sees the grid/flex rules and
 * the grid->flex rewrites layered on them. Non-emulated / negated conditions
 * are left untouched (libcss discards them, as before). */
char *nscss_unwrap_supports(const char *src, size_t len, size_t *out_len)
{
	struct cp_buf out = { NULL, 0, 0 };
	size_t i = 0, copied = 0;
	int changed = 0;
	unsigned char sstack[128];	/* 1 = brace opened by an unwrapped @supports */
	int sp = 0;

	if (src == NULL || len == 0 || len > CP_MAX_SRC)
		return NULL;

	if (cp_memstr(src, len, "@supports", 9) == NULL &&
			cp_memstr(src, len, "@SUPPORTS", 9) == NULL)
		return NULL;

	while (i < len) {
		char ch = src[i];

		if (ch == '/' && i + 1 < len && src[i + 1] == '*') {
			i += 2;
			while (i + 1 < len &&
			       !(src[i] == '*' && src[i + 1] == '/'))
				i++;
			i = (i + 1 < len) ? i + 2 : len;
			continue;
		}
		if (ch == '"' || ch == '\'') {
			/* Escaped quotes in a selector are literals; see
			 * cp_skip_string(). An open-coded loop here used to
			 * swallow the rest of the sheet. */
			i = cp_skip_string(src, len, i);
			continue;
		}

		if (ch == '@' && i + 9 <= len &&
		    strncasecmp(src + i, "@supports", 9) == 0 &&
		    (i + 9 == len || gc_isspace(src[i + 9]) ||
		     src[i + 9] == '(')) {
			/* condition runs from here to the block '{' */
			size_t k = i + 9;

			while (k < len && src[k] != '{' && src[k] != ';')
				k++;
			if (k >= len || src[k] != '{') {
				/* malformed / statement form: leave as-is */
				i = (k < len) ? k + 1 : len;
				continue;
			}
			if (cp_supports_emulated(src + i + 9, k - (i + 9))) {
				/* drop the `@supports (...) {` prefix */
				if (cp_buf_add(&out, src + copied,
						i - copied) != 0) {
					free(out.data);
					return NULL;
				}
				if (sp >= (int) sizeof(sstack)) {
					free(out.data);
					return NULL;
				}
				sstack[sp++] = 1;
				copied = k + 1;
				i = k + 1;
				changed = 1;
			} else {
				/* keep block; its brace tracks as normal */
				if (sp >= (int) sizeof(sstack)) {
					free(out.data);
					return NULL;
				}
				sstack[sp++] = 0;
				i = k + 1;
			}
			continue;
		}

		if (ch == '{') {
			if (sp >= (int) sizeof(sstack)) {
				free(out.data);
				return NULL;
			}
			sstack[sp++] = 0;
			i++;
			continue;
		}
		if (ch == '}') {
			if (sp > 0 && sstack[--sp] == 1) {
				/* matching close of an unwrapped @supports: drop */
				if (cp_buf_add(&out, src + copied, i - copied)
						!= 0) {
					free(out.data);
					return NULL;
				}
				copied = i + 1;
				changed = 1;
			}
			i++;
			continue;
		}
		i++;
	}

	if (!changed) {
		free(out.data);
		return NULL;
	}
	if (cp_buf_add(&out, src + copied, len - copied) != 0) {
		free(out.data);
		return NULL;
	}
	*out_len = out.len;
	return out.data;	/* NUL-terminated */
}

/* --- @container unwrapping ----------------------------------------------- */

/* libcss knows nothing of container queries, so `@container (width >= 660px)
 * { ... }` is an unknown at-rule and its whole body is discarded. CNN puts a
 * large part of its card and rail layout there (61 blocks on the front page),
 * so the page loses those rules entirely.
 *
 * We have no per-container sizes -- layout hasn't run when the sheet is
 * pre-processed -- so evaluate the condition against the VIEWPORT, which is
 * the query container for the outermost (and, on CNN, the layout-defining)
 * blocks. Matching blocks are unwrapped to top level; non-matching ones are
 * left alone for libcss to discard, exactly as before. Modelled on
 * nscss_unwrap_supports.
 *
 * The viewport is an UPPER bound on any query container, though, so a whole
 * breakpoint ladder for one component matches at once and the widest step --
 * the last one out -- wins. hellomagazine.com sizes its "HELLO! VIP" badge
 * that way:
 *
 *   @container parent (min-width:160px){ .imBa{--badge-width:45px} }
 *   ... 245px -> 76px, 442px -> 125px, 640px -> 181px ...
 *   @container parent (min-width:960px){ .imBa{--badge-width:273px} }
 *
 * The badge sits in a ~220px card, so 45px is live; unwrapping all five gave
 * it 273px, and `max-width:100%` then stretched the plaque across the whole
 * card. So blocks are treated as a LADDER: where two matching blocks query
 * the same container name and style a selector in common, only the narrowest
 * step survives -- the conservative choice, since the real container can only
 * be narrower than the viewport. Blocks whose selectors are disjoint (CNN's
 * separate components) are independent and all still unwrap. */

#define CQ_MAX_BLOCKS	512
#define CQ_MAX_SEL	24

struct cq_block {
	size_t at;		/* offset of the '@', keys the rewrite pass */
	int matches;		/* condition holds for the viewport */
	int lower;		/* lower size bound in px, -1 if not plain */
	size_t name, namelen;	/* container name; namelen 0 = unnamed */
	struct { size_t off, len; } sel[CQ_MAX_SEL];
	int n_sel;
	int suppressed;		/* a narrower step of the same ladder matched */
};

/* Parse a <number><unit> at \a *ip, in px (em/rem via CP_MQ_FONT_PX). -1 if
 * none. */
static int cq_num_px(const char *s, size_t len, size_t *ip)
{
	size_t i = *ip;
	double num = 0, frac = 0.1;
	int seen = 0;

	while (i < len && isspace((unsigned char) s[i]))
		i++;
	while (i < len && isdigit((unsigned char) s[i])) {
		num = num * 10 + (s[i] - '0');
		seen = 1;
		i++;
	}
	if (i < len && s[i] == '.') {
		i++;
		while (i < len && isdigit((unsigned char) s[i])) {
			num += (s[i] - '0') * frac;
			frac *= 0.1;
			seen = 1;
			i++;
		}
	}
	if (!seen)
		return -1;
	if (i < len && (s[i] == 'e' || s[i] == 'E' ||
			s[i] == 'r' || s[i] == 'R'))
		num *= CP_MQ_FONT_PX;	/* em / rem */
	while (i < len && isalpha((unsigned char) s[i]))
		i++;
	*ip = i;
	return (int) (num + 0.5);
}

/* The lower width bound of a container condition, in px; -1 if it has none we
 * can read (`max-width` only, `style()`, orientation, ...). Understands the
 * legacy `min-width:`/`min-inline-size:` spelling and both orders of the
 * level 4 range form. */
static int cq_lower_bound(const char *s, size_t len)
{
	size_t i;

	for (i = 0; i + 9 <= len; i++) {
		size_t j;

		if (i > 0 && cp_is_name_ch((unsigned char) s[i - 1]))
			continue;

		if (strncasecmp(s + i, "min-width", 9) == 0)
			j = i + 9;
		else if (i + 15 <= len &&
				strncasecmp(s + i, "min-inline-size", 15) == 0)
			j = i + 15;
		else
			continue;

		while (j < len && (isspace((unsigned char) s[j]) ||
				s[j] == ':'))
			j++;
		return cq_num_px(s, len, &j);
	}

	for (i = 0; i + 5 <= len; i++) {
		size_t j, k;

		if (i > 0 && cp_is_name_ch((unsigned char) s[i - 1]))
			continue;
		if (strncasecmp(s + i, "width", 5) == 0)
			j = i + 5;
		else if (i + 11 <= len &&
				strncasecmp(s + i, "inline-size", 11) == 0)
			j = i + 11;
		else
			continue;
		if (j < len && cp_is_name_ch((unsigned char) s[j]))
			continue;

		/* `width >= 660px` */
		k = j;
		while (k < len && isspace((unsigned char) s[k]))
			k++;
		if (k < len && s[k] == '>') {
			k++;
			if (k < len && s[k] == '=')
				k++;
			return cq_num_px(s, len, &k);
		}

		/* `660px <= width` */
		k = i;
		while (k > 0 && isspace((unsigned char) s[k - 1]))
			k--;
		if (k > 1 && s[k - 1] == '=' && s[k - 2] == '<')
			k -= 2;
		else if (k > 0 && s[k - 1] == '<')
			k -= 1;
		else
			continue;
		while (k > 0 && isspace((unsigned char) s[k - 1]))
			k--;
		while (k > 0 && isalpha((unsigned char) s[k - 1]))
			k--;		/* unit */
		while (k > 0 && (isdigit((unsigned char) s[k - 1]) ||
				s[k - 1] == '.'))
			k--;
		return cq_num_px(s, len, &k);
	}

	return -1;
}

/* Index of the '}' closing the block opened at \a bs ('{'), or \a len. */
static size_t cq_block_end(const char *s, size_t len, size_t bs)
{
	size_t i = bs + 1;
	int depth = 1;

	while (i < len) {
		if (s[i] == '/' && i + 1 < len && s[i + 1] == '*') {
			i = cp_skip_comment(s, len, i);
			continue;
		}
		if (s[i] == '"' || s[i] == '\'') {
			i = cp_skip_string(s, len, i);
			continue;
		}
		if (s[i] == '{') {
			depth++;
		} else if (s[i] == '}') {
			if (--depth == 0)
				return i;
		}
		i++;
	}
	return len;
}

/* Record the selectors of the rulesets directly inside (bs, be), splitting
 * selector lists on commas and trimming. An at-rule prelude is recorded as
 * written; it starts with '@' and so can never equal a real selector, which
 * is all the ladder test needs. */
static void cq_collect_selectors(const char *s, size_t bs, size_t be,
		struct cq_block *blk)
{
	size_t i = bs, ss = bs;

	while (i < be) {
		if (s[i] == '/' && i + 1 < be && s[i + 1] == '*') {
			i = cp_skip_comment(s, be, i);
			continue;
		}
		if (s[i] == '"' || s[i] == '\'') {
			i = cp_skip_string(s, be, i);
			continue;
		}
		if (s[i] == '}' || s[i] == ';') {
			i++;
			ss = i;
			continue;
		}
		if (s[i] == '{') {
			size_t e = cq_block_end(s, be, i);
			size_t p = ss;

			while (p < i && blk->n_sel < CQ_MAX_SEL) {
				size_t q = p, r;

				while (q < i && s[q] != ',')
					q++;
				r = q;
				while (p < r && isspace((unsigned char) s[p]))
					p++;
				while (r > p &&
						isspace((unsigned char) s[r - 1]))
					r--;
				if (r > p) {
					blk->sel[blk->n_sel].off = p;
					blk->sel[blk->n_sel].len = r - p;
					blk->n_sel++;
				}
				p = q + 1;
			}

			i = (e < be) ? e + 1 : be;
			ss = i;
			continue;
		}
		i++;
	}
}

/* Do two blocks style any selector in common? */
static int cq_selectors_overlap(const char *s, const struct cq_block *a,
		const struct cq_block *b)
{
	int i, j;

	for (i = 0; i < a->n_sel; i++) {
		for (j = 0; j < b->n_sel; j++) {
			if (a->sel[i].len == b->sel[j].len &&
					memcmp(s + a->sel[i].off,
						s + b->sel[j].off,
						a->sel[i].len) == 0)
				return 1;
		}
	}
	return 0;
}

/* Same query container? Compared by name; unnamed blocks share a bucket. */
static int cq_same_container(const char *s, const struct cq_block *a,
		const struct cq_block *b)
{
	if (a->namelen != b->namelen)
		return 0;
	if (a->namelen == 0)
		return 1;
	return strncasecmp(s + a->name, s + b->name, a->namelen) == 0;
}

/* Collect every `@container` block, in source order, with what the ladder
 * test needs: whether it matches, its lower bound, its container name and the
 * selectors it styles. Scans exactly like the rewrite pass below, so \a at
 * offsets key one to the other. Returns the number recorded, or -1 if the
 * sheet has more blocks than we are willing to compare pairwise. */
static int cq_prescan(const char *src, size_t len, int viewport_px,
		struct cq_block *blocks, int max)
{
	size_t i = 0;
	int n = 0;

	while (i < len) {
		char ch = src[i];

		if (ch == '/' && i + 1 < len && src[i + 1] == '*') {
			i = cp_skip_comment(src, len, i);
			continue;
		}
		if (ch == '"' || ch == '\'') {
			i = cp_skip_string(src, len, i);
			continue;
		}
		if (ch == '@' && i + 10 <= len &&
		    strncasecmp(src + i, "@container", 10) == 0 &&
		    (i + 10 == len || gc_isspace(src[i + 10]) ||
		     src[i + 10] == '(')) {
			size_t cs = i + 10, k = cs, e, p;
			struct cq_block *b;

			while (k < len && src[k] != '{' && src[k] != ';')
				k++;
			if (k >= len || src[k] != '{') {
				i = (k < len) ? k + 1 : len;
				continue;
			}
			if (n >= max)
				return -1;

			b = &blocks[n++];
			memset(b, 0, sizeof(*b));
			b->at = i;
			/* `not (min-width:X)` is an UPPER bound, never a ladder
			 * step */
			b->lower = cp_container_group_negated(src + cs, 0, k - cs) ?
					-1 : cq_lower_bound(src + cs, k - cs);
			b->matches = cp_memstr(src + cs, k - cs,
						"style(", 6) == NULL &&
					cp_media_prelude_matches(src + cs,
						k - cs, viewport_px);

			/* an optional name precedes the condition */
			p = cs;
			while (p < k && gc_isspace(src[p]))
				p++;
			b->name = p;
			while (p < k && cp_is_name_ch((unsigned char) src[p]))
				p++;
			b->namelen = p - b->name;
			if (b->namelen == 3 &&
					strncasecmp(src + b->name, "not", 3) == 0)
				b->namelen = 0;

			e = cq_block_end(src, len, k);
			cq_collect_selectors(src, k + 1, e, b);
			i = k + 1;	/* descend: blocks can nest */
			continue;
		}
		i++;
	}

	return n;
}

/* Is the block at \a at a wider step of a ladder whose narrower step also
 * matched? Those are the ones we must not unwrap. */
static int cq_is_suppressed(const struct cq_block *blocks, int n, size_t at)
{
	int i;

	for (i = 0; i < n; i++) {
		if (blocks[i].at == at)
			return blocks[i].suppressed;
	}
	return 0;
}

char *nscss_unwrap_container(const char *src, size_t len, int viewport_px,
		size_t *out_len)
{
	struct cp_buf out = { NULL, 0, 0 };
	size_t i = 0, copied = 0;
	int changed = 0;
	unsigned char cstack[128];	/* 1 = brace opened by an unwrapped @container */
	int sp = 0;
	struct cq_block *blocks;
	int nblocks, bi, bj;

	if (src == NULL || len == 0 || len > CP_MAX_SRC)
		return NULL;

	if (cp_memstr(src, len, "@container", 10) == NULL &&
			cp_memstr(src, len, "@CONTAINER", 10) == NULL)
		return NULL;

	blocks = malloc(sizeof(*blocks) * CQ_MAX_BLOCKS);
	if (blocks == NULL)
		return NULL;
	nblocks = cq_prescan(src, len, viewport_px, blocks, CQ_MAX_BLOCKS);
	if (nblocks < 0)
		nblocks = 0;		/* too many: unwrap as before */

	for (bi = 0; bi < nblocks; bi++) {
		if (blocks[bi].matches == 0 || blocks[bi].lower < 0)
			continue;
		for (bj = 0; bj < nblocks; bj++) {
			if (bj == bi || blocks[bj].matches == 0 ||
					blocks[bj].lower < 0)
				continue;
			if (blocks[bj].lower >= blocks[bi].lower)
				continue;
			if (cq_same_container(src, &blocks[bi], &blocks[bj]) &&
					cq_selectors_overlap(src, &blocks[bi],
						&blocks[bj])) {
				blocks[bi].suppressed = 1;
				break;
			}
		}
	}

	while (i < len) {
		char ch = src[i];

		if (ch == '/' && i + 1 < len && src[i + 1] == '*') {
			i += 2;
			while (i + 1 < len &&
			       !(src[i] == '*' && src[i + 1] == '/'))
				i++;
			i = (i + 1 < len) ? i + 2 : len;
			continue;
		}
		if (ch == '"' || ch == '\'') {
			/* Escaped quotes in a selector are literals; see
			 * cp_skip_string(). An open-coded loop here used to
			 * swallow the rest of the sheet. */
			i = cp_skip_string(src, len, i);
			continue;
		}

		if (ch == '@' && i + 10 <= len &&
		    strncasecmp(src + i, "@container", 10) == 0 &&
		    (i + 10 == len || gc_isspace(src[i + 10]) ||
		     src[i + 10] == '(')) {
			size_t k = i + 10;
			const char *cond = src + k;

			while (k < len && src[k] != '{' && src[k] != ';')
				k++;
			if (k >= len || src[k] != '{') {
				/* malformed / statement form: leave as-is */
				i = (k < len) ? k + 1 : len;
				continue;
			}
			/* `style(...)` queries ask about custom properties of
			 * the container, which we cannot answer: leave them.
			 * A wider step of a ladder we already unwrapped is
			 * left behind too -- libcss drops it, which is what
			 * makes the narrow step the live one. */
			if (cp_memstr(cond, k - (i + 10), "style(", 6) == NULL &&
					cq_is_suppressed(blocks, nblocks,
						i) == 0 &&
					cp_media_prelude_matches(cond,
						k - (i + 10), viewport_px)) {
				if (cp_buf_add(&out, src + copied,
						i - copied) != 0) {
					free(out.data);
					free(blocks);
					return NULL;
				}
				if (sp >= (int) sizeof(cstack)) {
					free(out.data);
					free(blocks);
					return NULL;
				}
				cstack[sp++] = 1;
				copied = k + 1;
				i = k + 1;
				changed = 1;
			} else {
				if (sp >= (int) sizeof(cstack)) {
					free(out.data);
					free(blocks);
					return NULL;
				}
				cstack[sp++] = 0;
				i = k + 1;
			}
			continue;
		}

		if (ch == '{') {
			if (sp >= (int) sizeof(cstack)) {
				free(out.data);
				free(blocks);
				return NULL;
			}
			cstack[sp++] = 0;
			i++;
			continue;
		}
		if (ch == '}') {
			if (sp > 0 && cstack[--sp] == 1) {
				/* matching close of an unwrapped @container */
				if (cp_buf_add(&out, src + copied, i - copied)
						!= 0) {
					free(out.data);
					free(blocks);
					return NULL;
				}
				copied = i + 1;
				changed = 1;
			}
			i++;
			continue;
		}
		i++;
	}

	free(blocks);

	if (!changed) {
		free(out.data);
		return NULL;
	}
	if (cp_buf_add(&out, src + copied, len - copied) != 0) {
		free(out.data);
		return NULL;
	}
	*out_len = out.len;
	return out.data;	/* NUL-terminated */
}

/* --- nested @media flattening -------------------------------------------- */

/* libcss's parser only accepts `@media` as a top-level statement. Inside
 * another `@media` body the at-keyword is consumed as block content, the
 * language layer then tries to read its prelude as a SELECTOR, and the whole
 * inner block is discarded -- siblings of the nested block survive, so the
 * failure is silent.
 *
 * bbc.com/sport emits its responsive padding that way:
 *
 *   @media (min-width:0){ .Wrap{padding:0 8px}
 *     @media (min-width:25rem){ .Wrap{padding:0 16px} } }
 *
 * so every wrapper on the page lost its horizontal padding and the content
 * sat flush against the edge of its coloured container.
 *
 * The viewport is already known here, so rather than teach the parser about
 * nesting, evaluate the inner condition and either splice its body into the
 * outer block (condition holds -- the outer one holds too, since a
 * non-matching outer block is dropped as a unit) or delete the block
 * entirely. Deleting matters: left in place, libcss's recovery would leak the
 * inner rules into the outer body, applying them at every viewport.
 *
 * Only blocks nested at least one level deep are touched; a top-level @media
 * is what libcss already handles. Runs until no nested block is left, so
 * three-deep nesting flattens too. */
char *nscss_flatten_nested_media(const char *src, size_t len, int viewport_px,
		size_t *out_len)
{
	struct cp_buf out = { NULL, 0, 0 };
	size_t i = 0, copied = 0;
	int changed = 0;
	int depth = 0;			/* brace depth */
	unsigned char mstack[128];	/* 1 = brace opened by a spliced @media */
	int sp = 0;

	if (src == NULL || len == 0 || len > CP_MAX_SRC)
		return NULL;
	if (cp_memstr(src, len, "@media", 6) == NULL &&
			cp_memstr(src, len, "@MEDIA", 6) == NULL)
		return NULL;

	while (i < len) {
		char ch = src[i];

		if (ch == '/' && i + 1 < len && src[i + 1] == '*') {
			i += 2;
			while (i + 1 < len &&
			       !(src[i] == '*' && src[i + 1] == '/'))
				i++;
			i = (i + 1 < len) ? i + 2 : len;
			continue;
		}
		if (ch == '"' || ch == '\'') {
			i = cp_skip_string(src, len, i);
			continue;
		}

		if (ch == '@' && depth > 0 && i + 6 <= len &&
		    strncasecmp(src + i, "@media", 6) == 0 &&
		    (i + 6 == len || !cp_is_name_ch(src[i + 6]))) {
			size_t k = i + 6;
			const char *cond = src + k;

			while (k < len && src[k] != '{' && src[k] != ';')
				k++;
			if (k >= len || src[k] != '{') {
				i = (k < len) ? k + 1 : len;
				continue;
			}

			/* everything up to the at-keyword is kept either way */
			if (cp_buf_add(&out, src + copied, i - copied) != 0) {
				free(out.data);
				return NULL;
			}
			if (sp >= (int) sizeof(mstack)) {
				free(out.data);
				return NULL;
			}
			changed = 1;

			if (cp_media_query_matches(cond, k - (i + 6),
					viewport_px)) {
				/* splice the body in: drop the prelude and,
				 * later, the matching '}' */
				mstack[sp++] = 1;
				copied = k + 1;
				i = k + 1;
				depth++;
			} else {
				/* drop the block whole */
				size_t e = cp_find_matching_brace(src, len, k);
				i = (e < len) ? e + 1 : len;
				copied = i;
			}
			continue;
		}

		if (ch == '{') {
			if (sp >= (int) sizeof(mstack)) {
				free(out.data);
				return NULL;
			}
			mstack[sp++] = 0;
			depth++;
			i++;
			continue;
		}
		if (ch == '}') {
			if (depth > 0)
				depth--;
			if (sp > 0 && mstack[--sp] == 1) {
				if (cp_buf_add(&out, src + copied, i - copied)
						!= 0) {
					free(out.data);
					return NULL;
				}
				copied = i + 1;
			}
			i++;
			continue;
		}
		i++;
	}

	if (!changed) {
		free(out.data);
		return NULL;
	}
	if (cp_buf_add(&out, src + copied, len - copied) != 0) {
		free(out.data);
		return NULL;
	}

	/* A spliced body may itself have contained a nested @media that was
	 * two levels down; re-run until the sheet stops changing. */
	{
		size_t n = out.len;
		char *again = nscss_flatten_nested_media(out.data, n,
				viewport_px, &n);
		if (again != NULL) {
			free(out.data);
			out.data = again;
			out.len = n;
		}
	}

	*out_len = out.len;
	return out.data;	/* NUL-terminated */
}

/* --- drop top-level @media that cannot apply ----------------------------- */

/* True when [s, s+n) uses the `not` keyword at a word boundary. */
static int cp_media_has_not(const char *s, size_t n)
{
	size_t i;

	for (i = 0; i + 3 <= n; i++) {
		if (strncasecmp(s + i, "not", 3) != 0)
			continue;
		if (i != 0 && cp_is_name_ch((unsigned char) s[i - 1]))
			continue;
		if (i + 3 < n && cp_is_name_ch((unsigned char) s[i + 3]))
			continue;
		return 1;
	}
	return 0;
}

/* exported interface documented in css/customprops.h */
char *nscss_prune_media(const char *src, size_t len, int viewport_px,
		size_t *out_len)
{
	struct cp_buf out = { NULL, 0, 0 };
	size_t i = 0, copied = 0;
	int changed = 0;

	if (src == NULL || len == 0 || len > CP_MAX_SRC)
		return NULL;
	if (cp_memstr_ci(src, len, "@media", 6) == NULL)
		return NULL;

	/* Top level only: every block is skipped whole, so no depth to track.
	 * Nested @media are the previous pass's job. */
	while (i < len) {
		char c = src[i];
		size_t k, e;

		if (c == '/' && i + 1 < len && src[i + 1] == '*') {
			i = cp_skip_comment(src, len, i);
			continue;
		}
		if (c == '"' || c == '\'') {
			i = cp_skip_string(src, len, i);
			continue;
		}
		if (c != '@' && c != '{') {
			i++;
			continue;
		}
		if (c == '{') {			/* a ruleset: skip its body */
			e = cp_find_matching_brace(src, len, i);
			i = (e < len) ? e + 1 : len;
			continue;
		}

		/* an at-rule: statement (`@import ...;`) or block */
		k = i;
		while (k < len && src[k] != '{' && src[k] != ';')
			k++;
		if (k >= len || src[k] == ';') {
			i = (k < len) ? k + 1 : len;
			continue;
		}
		e = cp_find_matching_brace(src, len, k);
		if (e >= len)
			break;			/* unbalanced: leave the tail be */

		if (i + 6 <= len && strncasecmp(src + i, "@media", 6) == 0 &&
		    !cp_media_has_not(src + i + 6, k - (i + 6)) &&
		    !cp_media_query_matches(src + i + 6, k - (i + 6),
				viewport_px)) {
			if (cp_buf_add(&out, src + copied, i - copied) != 0) {
				free(out.data);
				return NULL;
			}
			copied = e + 1;
			changed = 1;
		}
		i = e + 1;
	}

	if (!changed) {
		free(out.data);
		return NULL;
	}
	if (cp_buf_add(&out, src + copied, len - copied) != 0) {
		free(out.data);
		return NULL;
	}
	*out_len = out.len;
	return out.data;	/* NUL-terminated */
}

/* --- Selectors level 4 -> level 3 ---------------------------------------- */

/* libcss implements Selectors 3: `:not()` takes a SIMPLE selector only, and
 * `:is()`/`:where()`/`:matches()` do not exist. A rule whose selector list
 * contains any of those is dropped ENTIRELY at parse time.
 *
 * That is fatal on sites that guard their rules with a compound `:not()`:
 * cnn.com prefixes essentially every layout rule with
 * `body:not(.layout-homepage-mobile.kiln-edit-mode):not(...)`, so 6100 of its
 * 6343 rules carried a `:not(` and the page had no layout at all -- fixing the
 * media queries alone changed nothing, because the rules behind them were
 * being thrown away too.
 *
 * Rewrites, per selector in the list:
 *   - `:not(<simple>)`            kept (libcss handles it)
 *   - `:not(<anything else>)`     dropped from the compound. The guard becomes
 *                                 a no-op, i.e. the rule applies where the
 *                                 site excluded it. In practice those
 *                                 exclusions name states this port never has
 *                                 (edit mode, mobile layout variants).
 *   - `:is(a, b)` / `:where(...)` left alone; libcss matches both for real
 *                                 now, and with their own specificity rules,
 *                                 which the old expansion destroyed (see
 *                                 cp_sel_expand_is()).
 *   - `:has(...)`                 left alone; libcss matches it for real now.
 */

/* Index of the ')' matching the '(' at s[i], or n if unbalanced. */
static size_t cp_sel_close_paren(const char *s, size_t n, size_t i)
{
	int depth = 0;

	for (; i < n; i++) {
		if (s[i] == '"' || s[i] == '\'') {
			i = cp_skip_string(s, n, i) - 1;
			continue;
		}
		if (s[i] == '(') {
			depth++;
		} else if (s[i] == ')') {
			if (--depth == 0)
				return i;
		}
	}
	return n;
}

/* Trim [*s, *s + *n) of surrounding whitespace. */
static void cp_trim(const char **s, size_t *n)
{
	while (*n > 0 && isspace((unsigned char)(*s)[0])) {
		(*s)++;
		(*n)--;
	}
	while (*n > 0 && isspace((unsigned char)(*s)[*n - 1]))
		(*n)--;
}

/* True if the :has() argument is nothing but a structural (child-counting)
 * pseudo-class, i.e. the rule is gated on how many children the element has
 * rather than on what they are. Those guards are safe to drop; anything that
 * names a class, id, attribute or descendant is not. */
static int cp_sel_arg_is_structural(const char *s, size_t n)
{
	/* Obsolete since libcss grew a real `:has()` (select.c, match_has):
	 * the guard is now evaluated rather than guessed at, so dropping it
	 * would turn a correct answer back into an approximation. Kept as a
	 * disabled function rather than deleted so that the shape of the old
	 * workaround -- and which arguments it considered safe -- is still on
	 * record if `:has()` ever has to be turned off again. */
	if (1)
		return 0;

	/* Only "at least N children" style guards: dropping one merely applies
	 * a multi-child layout to an element with fewer children (empty column,
	 * mild off-centering). ":only-child" is deliberately NOT here -- it is
	 * an "exactly one" guard, and applying a single-item layout to a
	 * multi-item element is the harmful direction. */
	static const char *ok[] = {
		":nth-child(", ":nth-last-child(", ":nth-of-type(",
		":nth-last-of-type(", ":first-child", ":last-child",
		":first-of-type", ":last-of-type", NULL
	};
	size_t t;

	cp_trim(&s, &n);
	if (n == 0 || s[0] != ':')
		return 0;
	for (t = 0; ok[t] != NULL; t++) {
		size_t l = strlen(ok[t]);
		if (n < l || strncasecmp(s, ok[t], l) != 0)
			continue;
		if (ok[t][l - 1] == '(') {
			/* the whole argument must be this one pseudo */
			size_t close = cp_sel_close_paren(s, n, l - 1);
			return close == n - 1;
		}
		return n == l;
	}
	return 0;
}

/* Set (per rule) when the declaration block behind the selector being fixed
 * only lays out columns -- the condition under which a structural :has() guard
 * may be dropped. Communicated by the sheet walker below; a plain flag keeps
 * the per-selector helpers' signatures unchanged. */
static int g_selhas_block_safe = 0;

/* True if every declaration in [s, len) is column-layout plumbing. Dropping a
 * count guard from such a rule costs at worst an empty grid column; dropping
 * it from a rule that hides or repositions things (`.nav:has(:nth-child(6))
 * {display:none}`) would wrongly apply that everywhere, so anything outside
 * this list keeps its guard (and the rule dies in libcss as before). Property
 * NAMES are matched at declaration starts -- a substring test would trip over
 * values like `min-content`. */
static int cp_block_column_safe(const char *s, size_t len)
{
	static const char *ok[] = {
		"grid-template-columns", "grid-template-rows",
		"grid-auto-flow", "column-count", "column-gap", "row-gap",
		"gap", "justify-content", "justify-items", "align-content",
		"align-items", "margin", "padding", NULL
	};
	size_t i = 0;

	while (i < len) {
		size_t ps, pe, t;
		int known = 0;

		while (i < len && (isspace((unsigned char)s[i]) || s[i] == ';'))
			i++;
		if (i >= len)
			break;
		ps = i;
		while (i < len && cp_is_name_ch(s[i]))
			i++;
		pe = i;
		while (i < len && isspace((unsigned char)s[i]))
			i++;
		if (i >= len || s[i] != ':' || pe == ps)
			return 0;	/* not a plain declaration: refuse */
		for (t = 0; ok[t] != NULL; t++) {
			size_t l = strlen(ok[t]);
			if (pe - ps == l ||
			    (pe - ps > l && s[ps + l] == '-')) {
				if (strncasecmp(s + ps, ok[t], l) == 0) {
					known = 1;
					break;
				}
			}
		}
		if (!known)
			return 0;
		/* skip the value (strings/parens may hide ';') */
		while (i < len && s[i] != ';') {
			if (s[i] == '"' || s[i] == '\'') {
				i = cp_skip_string(s, len, i);
				continue;
			}
			if (s[i] == '(') {
				int depth = 1;
				i++;
				while (i < len && depth > 0) {
					if (s[i] == '(')
						depth++;
					else if (s[i] == ')')
						depth--;
					i++;
				}
				continue;
			}
			i++;
		}
	}
	return 1;
}

/* Every pseudo-class libcss will parse: the names in its pseudo_lut, plus the
 * ones parsePseudo() keeps as valid-but-never-matching, plus any vendor
 * prefixed name (which it also swallows). Nothing else can appear inside a
 * `:not()`: the argument is not forgiving, so one unknown name invalidates the
 * whole selector and the rule is dropped -- which is when the guard has to be
 * stripped instead. */
static int cp_sel_pseudo_known(const char *s, size_t n)
{
	static const char *known[] = {
		/* pseudo_lut */
		"link", "visited", "hover", "active", "focus", "lang",
		"left", "right", "first", "root",
		"first-child", "last-child", "only-child",
		"first-of-type", "last-of-type", "only-of-type",
		"nth-child", "nth-last-child",
		"nth-of-type", "nth-last-of-type",
		"empty", "target", "enabled", "disabled", "checked",
		"not", "is", "where", "matches", "any", "has",
		"user-valid", "user-invalid",
		/* The Selectors 4 form and UI states. libcss has answered all
		 * of these through node_is_state() for some time, but this
		 * list never grew with it -- and a name missing from here is
		 * not a no-op: cp_sel_arg_parses() calls the argument
		 * unparsable and cp_sel_strip_bad_not() DELETES the whole
		 * `:not(...)`, so a rule the author wrote as an exclusion
		 * starts applying everywhere.
		 *
		 * reddit.com's search box is that bug end to end. Its
		 * component hides the native placeholder
		 * (`color: transparent`) and draws its own centred one, which
		 * `.label-container:not(:has(textarea:placeholder-shown))
		 *  .centered-placeholder{display:none}` is supposed to reveal
		 * while the field is empty. With the `:not()` stripped the
		 * rule matched unconditionally, so both hints were hidden and
		 * the field came up blank. */
		"any-link", "scope", "default", "indeterminate",
		"placeholder-shown", "required", "optional",
		"read-only", "read-write", "valid", "invalid",
		"in-range", "out-of-range", "open", "dir",
		"first-line", "first-letter", "before", "after",
		/* pseudoNeverMatches() */
		"host", "host-context", "slotted", "part", "defined",
		"fullscreen", "modal", "picture-in-picture", "popover-open",
		"autofill",
		"focus-within", "focus-visible",
		"selection", "marker", "backdrop", "placeholder",
		"file-selector-button", "target-text",
		"spelling-error", "grammar-error", "cue"
	};
	size_t i;

	if (n > 1 && s[0] == '-')
		return 1;			/* vendor prefixed */

	for (i = 0; i < sizeof(known) / sizeof(known[0]); i++) {
		if (strlen(known[i]) == n &&
				strncasecmp(s, known[i], n) == 0)
			return 1;
	}
	return 0;
}

/* Can libcss parse this `:not()` argument? Since Selectors 4 landed in the
 * port's libcss it takes a full selector list -- compounds, combinators,
 * nested `:is()`/`:not()` and all (hosttools/nottest.c pins the shapes down),
 * so the only thing left to catch is a pseudo-class it has never heard of. */
static int cp_sel_arg_parses(const char *s, size_t n)
{
	size_t i = 0;

	while (i < n) {
		if (s[i] == '"' || s[i] == '\'') {
			i = cp_skip_string(s, n, i);
			continue;
		}
		/* An escaped character is part of a name: Tailwind's
		 * `.md\:flex` holds a colon that is not a pseudo-class, and
		 * reading `flex` as one dropped the whole :not() guard. */
		if (s[i] == '\\') {
			i += (i + 1 < n) ? 2 : 1;
			continue;
		}
		if (s[i] != ':') {
			i++;
			continue;
		}
		i++;
		if (i < n && s[i] == ':')
			i++;			/* pseudo element */
		{
			size_t start = i;

			while (i < n && (cp_is_name_ch((unsigned char) s[i]) ||
					s[i] == '\\'))
				i++;
			if (i == start)
				return 0;	/* a bare ':' is not a selector */
			if (cp_sel_pseudo_known(s + start, i - start) == 0)
				return 0;
		}
	}
	return 1;
}

/* Append [s, s+n) to a NULL-terminated growable string list. */
struct cp_sellist {
	char **v;
	size_t n, cap;
};

static int cp_sellist_add(struct cp_sellist *l, const char *s, size_t n)
{
	char *copy;

	if (l->n == l->cap) {
		size_t cap = l->cap ? l->cap * 2 : 8;
		char **v = realloc(l->v, cap * sizeof(*v));
		if (v == NULL)
			return -1;
		l->v = v;
		l->cap = cap;
	}
	copy = malloc(n + 1);
	if (copy == NULL)
		return -1;
	memcpy(copy, s, n);
	copy[n] = '\0';
	l->v[l->n++] = copy;
	return 0;
}

static void cp_sellist_free(struct cp_sellist *l)
{
	size_t i;

	for (i = 0; i < l->n; i++)
		free(l->v[i]);
	free(l->v);
	l->v = NULL;
	l->n = l->cap = 0;
}

/* Remove every :not() whose argument libcss would reject. Returns a new
 * buffer, or NULL if nothing needed removing. */
static char *cp_sel_strip_bad_not(const char *s, size_t n, size_t *out_len)
{
	struct cp_buf out = { NULL, 0, 0 };
	size_t i = 0;
	int changed = 0;

	while (i < n) {
		if (s[i] == '"' || s[i] == '\'') {
			size_t e = cp_skip_string(s, n, i);
			if (cp_buf_add(&out, s + i, e - i) != 0)
				goto oom;
			i = e;
			continue;
		}
		/* `:has(<structural pseudo>)` is a COUNT guard: the site turns
		 * a layout on once the element has an Nth child. libcss cannot
		 * evaluate :has, so the whole rule was dropped and the layout
		 * never switched -- apple.com's
		 * `.tile-ctas:has(:nth-child(2)){grid-template-columns:
		 * min-content min-content}` is what puts a tile's two buttons
		 * in two columns, so "Learn more" and "Shop iPhone" ended up
		 * jammed in a single cell with nowhere to put the column-gap.
		 * Drop the guard: the rule then applies to every such element,
		 * which for a count guard is harmless (a one-child element
		 * simply leaves the extra column empty). Anything richer than a
		 * structural pseudo is still left alone -- we cannot guess it.
		 */
		if (s[i] == ':' && i + 5 <= n &&
				strncasecmp(s + i, ":has(", 5) == 0) {
			size_t open = i + 4;
			size_t close = cp_sel_close_paren(s, n, open);

			if (close >= n)
				goto oom;	/* malformed: leave it unchanged,
						 * not cut short */
			if (g_selhas_block_safe &&
					cp_sel_arg_is_structural(s + open + 1,
						close - open - 1)) {
				changed = 1;	/* drop the guard entirely */
				if (out.len == 0 && (close + 1 == n ||
						isspace((unsigned char)
							s[close + 1]))) {
					if (cp_buf_add(&out, "*", 1) != 0)
						goto oom;
				}
			} else {
				if (cp_buf_add(&out, s + i, close + 1 - i) != 0)
					goto oom;
			}
			i = close + 1;
			continue;
		}
		if (s[i] == ':' && i + 5 <= n &&
				strncasecmp(s + i, ":not(", 5) == 0) {
			size_t open = i + 4;
			size_t close = cp_sel_close_paren(s, n, open);

			if (close >= n)
				goto oom;	/* malformed: leave it unchanged,
						 * not cut short */
			if (cp_sel_arg_parses(s + open + 1,
					close - open - 1)) {
				if (cp_buf_add(&out, s + i, close + 1 - i) != 0)
					goto oom;
			} else {
				changed = 1;	/* drop the guard entirely */
				/* a selector that was ONLY `:not(...)` must not
				 * become empty */
				if (out.len == 0 && (close + 1 == n ||
						isspace((unsigned char)
							s[close + 1]))) {
					if (cp_buf_add(&out, "*", 1) != 0)
						goto oom;
				}
			}
			i = close + 1;
			continue;
		}
		if (cp_buf_add(&out, s + i, 1) != 0)
			goto oom;
		i++;
	}

	if (!changed) {
		free(out.data);
		return NULL;
	}
	*out_len = out.len;
	return out.data;

oom:
	free(out.data);
	return NULL;
}

/* Split [s, s+n) on top-level commas into \a parts. */
static int cp_sel_split_commas(const char *s, size_t n, struct cp_sellist *parts)
{
	size_t i, start = 0;
	int depth = 0;

	for (i = 0; i < n; i++) {
		if (s[i] == '"' || s[i] == '\'') {
			i = cp_skip_string(s, n, i) - 1;
			continue;
		}
		if (s[i] == '(' || s[i] == '[')
			depth++;
		else if (s[i] == ')' || s[i] == ']')
			depth--;
		else if (s[i] == ',' && depth == 0) {
			if (cp_sellist_add(parts, s + start, i - start) != 0)
				return -1;
			start = i + 1;
		}
	}
	return cp_sellist_add(parts, s + start, n - start);
}

#define CP_SEL_EXPAND_MAX 24

/* Expand :is()/:where()/:matches() in one selector into \a out. Returns -1 on
 * allocation failure. Selectors that cannot be expanded safely (a variant with
 * a combinator, or too many variants) are emitted unchanged, leaving libcss to
 * drop them as before. */
static int cp_sel_expand_is(const char *s, size_t n, struct cp_sellist *out,
		int depth)
{
	size_t i;

	for (i = 0; i < n; i++) {
		size_t open, close, k;
		struct cp_sellist vars = { NULL, 0, 0 };
		int fnlen = 0;

		if (s[i] == '"' || s[i] == '\'') {
			i = cp_skip_string(s, n, i) - 1;
			continue;
		}
		if (s[i] != ':')
			continue;
		/* `:is()` inside a `:not()` must be left to libcss, which
		 * matches it for real. Expanding it here is not equivalent:
		 * `.x:not(:is(.a,.b))` would become `.x:not(.a),.x:not(.b)`,
		 * i.e. "not both" instead of "neither", and `.x.a` would then
		 * pick the rule up through the second alternative. */
		if (i + 5 <= n && strncasecmp(s + i, ":not(", 5) == 0) {
			size_t nclose = cp_sel_close_paren(s, n, i + 4);

			if (nclose >= n)
				break;		/* malformed */
			i = nclose;
			continue;
		}
		if (i + 4 <= n && strncasecmp(s + i, ":is(", 4) == 0)
			fnlen = 4;
		else if (i + 7 <= n && strncasecmp(s + i, ":where(", 7) == 0)
			fnlen = 7;
		else if (i + 9 <= n && strncasecmp(s + i, ":matches(", 9) == 0)
			fnlen = 9;
		if (fnlen == 0)
			continue;

		/* libcss matches all three natively now, WITH their
		 * specificity rules -- `:is()` takes its most specific
		 * argument, `:where()` contributes nothing (Selectors 4 17.2,
		 * and hosttools/istest.c checks both). Expanding them here
		 * predates that and now only destroys the specificity the
		 * cascade needs:
		 *
		 *   :where(.wm-button){display:inline-flex;
		 *                      justify-content:center}
		 *   .wm-sidebar-navigationLink{display:grid;text-align:start}
		 *
		 * is chatgpt.com's sidebar. Written that way the second rule
		 * wins on specificity (0,1,0 beats 0,0,0) whatever the source
		 * order; with the `:where()` stripped the two tie at 0,1,0 and
		 * the LATER sheet won instead, so every row became a centred
		 * inline-flex button rather than a left-aligned three-column
		 * grid. The same loss applies to `:is(#id,.cls)`, which must
		 * carry the id's specificity into every expansion and cannot.
		 *
		 * Skip the whole function and leave the selector alone. A
		 * `:not()` inside it is left to libcss too, which is what
		 * happens for `:not(:is(...))` above in any case. */
		{
			size_t fclose_ = cp_sel_close_paren(s, n,
					i + fnlen - 1);

			if (fclose_ >= n)
				break;		/* malformed */
			i = fclose_;
			continue;
		}

		open = i + fnlen - 1;
		close = cp_sel_close_paren(s, n, open);
		if (close >= n || depth >= 3)
			break;			/* malformed / too deep */

		if (cp_sel_split_commas(s + open + 1, close - open - 1,
				&vars) != 0) {
			cp_sellist_free(&vars);
			return -1;
		}
		if (vars.n == 0 || vars.n > CP_SEL_EXPAND_MAX) {
			cp_sellist_free(&vars);
			break;
		}
		/* An EMPTY alternative -- `:is()`, or a stray comma in
		 * `:is(.a,,.b)`. cp_sel_split_commas() reports the empty
		 * argument as one empty part, and splicing that in deletes
		 * the pseudo-class: `:is() .icon` would become `.icon`,
		 * turning a selector that matches nothing (Selectors 4: an
		 * empty forgiving list is valid and never matches) into one
		 * that matches every icon on the page. chatgpt.com ships
		 * exactly that rule, and it painted the composer's voice
		 * button icon in the hover colour -- black on black.
		 *
		 * Hand the whole selector back to libcss, which matches
		 * `:is()` correctly (hosttools/istest.c covers it). */
		for (k = 0; k < vars.n; k++) {
			const char *v = vars.v[k];

			while (*v != '\0' && isspace((unsigned char) *v))
				v++;
			if (*v == '\0')
				break;
		}
		if (k != vars.n) {
			cp_sellist_free(&vars);
			break;
		}
		for (k = 0; k < vars.n; k++) {
			const char *v = vars.v[k];
			size_t vl = strlen(v), a = 0;

			while (a < vl && isspace((unsigned char) v[a]))
				a++;
			while (vl > a && isspace((unsigned char) v[vl - 1]))
				vl--;
			/* A variant with a combinator cannot be spliced into
			 * the middle of a compound selector. */
			for (; a < vl; a++) {
				if (isspace((unsigned char) v[a]) ||
						v[a] == '>' || v[a] == '+' ||
						v[a] == '~')
					break;
			}
			if (a != vl)
				break;
		}
		if (k != vars.n) {		/* gave up above */
			cp_sellist_free(&vars);
			break;
		}

		for (k = 0; k < vars.n; k++) {
			struct cp_buf b = { NULL, 0, 0 };
			const char *v = vars.v[k];
			size_t vl = strlen(v), a = 0;

			while (a < vl && isspace((unsigned char) v[a]))
				a++;
			while (vl > a && isspace((unsigned char) v[vl - 1]))
				vl--;
			if (cp_buf_add(&b, s, i) != 0 ||
					cp_buf_add(&b, v + a, vl - a) != 0 ||
					cp_buf_add(&b, s + close + 1,
						n - close - 1) != 0) {
				free(b.data);
				cp_sellist_free(&vars);
				return -1;
			}
			if (cp_sel_expand_is(b.data, b.len, out,
					depth + 1) != 0) {
				free(b.data);
				cp_sellist_free(&vars);
				return -1;
			}
			free(b.data);
		}
		cp_sellist_free(&vars);
		return 0;			/* handled by recursion */
	}

	return cp_sellist_add(out, s, n);
}

/* Rewrite one selector list [s, s+n). Returns a new buffer or NULL when the
 * list is already level 3. */
static char *cp_sel_fix_list(const char *s, size_t n, size_t *out_len)
{
	struct cp_sellist parts = { NULL, 0, 0 };
	struct cp_buf out = { NULL, 0, 0 };
	size_t i;
	int changed = 0;

	if (cp_sel_split_commas(s, n, &parts) != 0) {
		cp_sellist_free(&parts);
		return NULL;
	}

	for (i = 0; i < parts.n; i++) {
		struct cp_sellist expanded = { NULL, 0, 0 };
		size_t k, plen = strlen(parts.v[i]), total = 0;

		if (cp_sel_expand_is(parts.v[i], plen, &expanded, 0) != 0) {
			cp_sellist_free(&expanded);
			cp_sellist_free(&parts);
			free(out.data);
			return NULL;
		}
		for (k = 0; k < expanded.n; k++)
			total += strlen(expanded.v[k]) + 1;
		/* Nested :is() lists multiply out fast (CNN has selectors that
		 * reach 24KB expanded). Past a sane bound, keep the original
		 * and let libcss drop the rule -- as it did before -- rather
		 * than feed the parser a megabyte of duplicated text. */
		if (expanded.n > 1 && total > 512 && total > plen * 8) {
			cp_sellist_free(&expanded);
			if (cp_sellist_add(&expanded, parts.v[i], plen) != 0) {
				cp_sellist_free(&expanded);
				cp_sellist_free(&parts);
				free(out.data);
				return NULL;
			}
		}
		if (expanded.n != 1 || strcmp(expanded.v[0], parts.v[i]) != 0)
			changed = 1;

		for (k = 0; k < expanded.n; k++) {
			size_t sl = strlen(expanded.v[k]), nl = 0;
			char *stripped = cp_sel_strip_bad_not(expanded.v[k],
					sl, &nl);
			const char *emit = stripped ? stripped : expanded.v[k];
			size_t emitlen = stripped ? nl : sl;

			if (stripped != NULL)
				changed = 1;
			if ((out.len != 0 && cp_buf_add(&out, ",", 1) != 0) ||
					cp_buf_add(&out, emit, emitlen) != 0) {
				free(stripped);
				cp_sellist_free(&expanded);
				cp_sellist_free(&parts);
				free(out.data);
				return NULL;
			}
			free(stripped);
		}
		cp_sellist_free(&expanded);
	}
	cp_sellist_free(&parts);

	if (!changed) {
		free(out.data);
		return NULL;
	}
	*out_len = out.len;
	return out.data;
}

/* exported interface documented in css/customprops.h */
char *nscss_rewrite_selector_compat(const char *src, size_t len, size_t *out_len)
{
	struct cp_buf out = { NULL, 0, 0 };
	size_t i = 0, sel_start = 0;
	int changed = 0;

	if (src == NULL || len == 0 || len > CP_MAX_SRC)
		return NULL;
	if (cp_memstr(src, len, ":not(", 5) == NULL &&
			cp_memstr(src, len, ":is(", 4) == NULL &&
			cp_memstr(src, len, ":where(", 7) == NULL &&
			cp_memstr(src, len, ":has(", 5) == NULL &&
			cp_memstr(src, len, ":matches(", 9) == NULL)
		return NULL;

	while (i < len) {
		char ch = src[i];

		if (ch == '/' && i + 1 < len && src[i + 1] == '*') {
			i = cp_skip_comment(src, len, i);
			continue;
		}
		if (ch == '"' || ch == '\'') {
			i = cp_skip_string(src, len, i);
			continue;
		}

		if (ch == '{') {
			size_t p = sel_start;
			size_t sl, e;

			while (p < i && isspace((unsigned char) src[p]))
				p++;
			sl = i - p;

			if (sl > 0 && src[p] == '@') {
				/* at-rule: keep the prelude and descend into
				 * the body -- CNN's rules live inside @media,
				 * so skipping it would rewrite nothing. */
				if (cp_buf_add(&out, src + sel_start,
						i + 1 - sel_start) != 0)
					goto oom;
				i++;
				sel_start = i;
				continue;
			}

			/* Only a selector carrying one of the pseudo-classes
			 * the fixer acts on can come back changed; for the
			 * rest, cp_sel_fix_list() was pure malloc churn --
			 * split, expand, compare, free -- per rule over the
			 * whole sheet (discord.com: 29ms for zero rewrites). */
			if (sl > 0 &&
			    (cp_memstr(src + p, sl, ":not(", 5) != NULL ||
			     cp_memstr(src + p, sl, ":is(", 4) != NULL ||
			     cp_memstr(src + p, sl, ":where(", 7) != NULL ||
			     cp_memstr(src + p, sl, ":has(", 5) != NULL ||
			     cp_memstr(src + p, sl, ":matches(", 9) != NULL)) {
				size_t nl = 0;
				char *fixed;

				/* :has() guards may only be dropped when the
				 * block is column-layout plumbing; peek at it
				 * (cheap: only when the selector says :has). */
				g_selhas_block_safe = 0;
				if (cp_memstr(src + p, sl, ":has(", 5) != NULL) {
					/* block body is (i, be): be indexes the
					 * matching '}' or len if unbalanced */
					size_t be = cp_find_matching_brace(
							src, len, i);
					if (be > len)
						be = len;
					g_selhas_block_safe =
						cp_block_column_safe(
							src + i + 1,
							be - (i + 1));
				}
				fixed = cp_sel_fix_list(src + p, sl, &nl);

				if (fixed != NULL) {
					if (cp_buf_add(&out, src + sel_start,
							p - sel_start) != 0 ||
					    cp_buf_add(&out, fixed, nl) != 0) {
						free(fixed);
						goto oom;
					}
					free(fixed);
					changed = 1;
					sel_start = i;
				}
			}
			/* declaration block: copy verbatim */
			e = cp_find_matching_brace(src, len, i);
			if (e > len)
				e = len;
			if (cp_buf_add(&out, src + sel_start,
					e - sel_start) != 0)
				goto oom;
			i = e;
			sel_start = i;
			continue;
		}
		if (ch == '}' || ch == ';') {
			if (cp_buf_add(&out, src + sel_start,
					i + 1 - sel_start) != 0)
				goto oom;
			i++;
			sel_start = i;
			continue;
		}
		i++;
	}

	if (cp_buf_add(&out, src + sel_start, len - sel_start) != 0)
		goto oom;

	if (!changed) {
		free(out.data);
		return NULL;
	}
	*out_len = out.len;
	return out.data;	/* NUL-terminated */

oom:
	free(out.data);
	return NULL;
}

/* --- modern selector pseudo-classes: RETIRED ----------------------------- */

/* This used to strip `:any-link` out of its compound and map `:focus-visible`
 * onto `:focus`, because libcss dropped any rule whose selector list carried
 * an unknown pseudo-class -- BBC's footer links rendered UA blue because
 * `.NavigationLink:any-link{...}` vanished whole.
 *
 * libcss matches both itself now, and the stand-ins are actively wrong:
 * dropping `:any-link` made `.x:any-link` match every `.x`, so an `<a>` with
 * no href was styled as a link. Nothing arms the pass any more
 * (nscss_prescan_sheet no longer sets NSCSS_SCAN_MODERN_SEL). The entry point
 * stays because the host pipeline harnesses name it; it declines every sheet.
 * 	odo Remove it and its flag once those harnesses are updated. */
char *nscss_rewrite_modern_selectors(const char *src, size_t len,
		size_t *out_len)
{
	(void) src;
	(void) len;
	(void) out_len;

	return NULL;
}

/* --- hidden-idiom rewriting ---------------------------------------------- */

/* netsurf's framebuffer front end does not support CSS transforms, so UI chrome
 * that a real browser hides by collapsing it with `transform: scaleY(0)`
 * (dropdowns, accordions, off-canvas panels -- e.g. olx.ua's message panel) is
 * painted at full size as a big empty box over the page.  netsurf *does* honour
 * `visibility: hidden` (and it inherits), so append it to any ruleset carrying a
 * zeroing scale transform (scale(0)/scaleX(0)/scaleY(0)/scale3d(0)).  A zero
 * scale is unambiguous: the element occupies no pixels, so hiding it is always
 * correct.  We deliberately do NOT key off `opacity: 0` -- that is heavily used
 * for lazy-image fade-ins, and hiding those blanks out article thumbnails. */

static const char *cp_memstr_ci(const char *h, size_t hlen, const char *n,
		size_t nlen)
{
	size_t i, j;
	char lo, up;

	if (nlen == 0 || nlen > hlen)
		return NULL;

	/*
	 * Reject on the first byte before entering the folding loop. Without
	 * this every position in the haystack pays for two range tests and a
	 * compare -- and these scans are the fast-reject of most rewrite
	 * passes, run over a whole stylesheet. cp_memstr has always had the
	 * equivalent shortcut; this one did not, which is why a single
	 * caseless scan of discord's 2.5MB sheet cost 24ms.
	 */
	lo = n[0];
	if (lo >= 'A' && lo <= 'Z')
		lo += 32;
	up = (lo >= 'a' && lo <= 'z') ? (char) (lo - 32) : lo;

	for (i = 0; i + nlen <= hlen; i++) {
		if (h[i] != lo && h[i] != up)
			continue;
		for (j = 1; j < nlen; j++) {
			char a = h[i + j], b = n[j];
			if (a >= 'A' && a <= 'Z')
				a += 32;
			if (b >= 'A' && b <= 'Z')
				b += 32;
			if (a != b)
				break;
		}
		if (j == nlen)
			return h + i;
	}
	return NULL;
}

/* Is there a zero-scale transform function starting at b[i] ("scale" already
 * matched caselessly)?  Requires a word boundary before (so "grayscale(0)" is
 * not mistaken for it) and the scaled factor to be exactly zero. */
static int cp_is_zero_scale_at(const char *b, size_t n, size_t i)
{
	size_t k = i + 5;	/* past "scale" */
	size_t s;

	if (i > 0 && gc_isident(b[i - 1]))
		return 0;	/* e.g. grayscale( */

	if (k < n && (b[k] == 'x' || b[k] == 'X' ||
		      b[k] == 'y' || b[k] == 'Y')) {
		k++;
	} else if (k + 1 < n && b[k] == '3' &&
		   (b[k + 1] == 'd' || b[k + 1] == 'D')) {
		k += 2;
	}
	if (k >= n || b[k] != '(')
		return 0;
	k++;
	while (k < n && gc_isspace(b[k]))
		k++;
	/* factor must be all zeros/dots, then ')' or ',' */
	s = k;
	while (k < n && (b[k] == '0' || b[k] == '.'))
		k++;
	if (k == s)
		return 0;
	while (k < n && gc_isspace(b[k]))
		k++;
	return (k < n && (b[k] == ')' || b[k] == ','));
}

static int cp_block_has_zero_scale(const char *b, size_t n)
{
	const char *p = b;
	size_t rem = n;

	while ((p = cp_memstr_ci(p, rem, "scale", 5)) != NULL) {
		if (cp_is_zero_scale_at(b, n, (size_t) (p - b)))
			return 1;
		p += 5;
		rem = n - (size_t) (p - b);
	}
	return 0;
}

/* Does the block set `opacity: 0` (exactly)? */
static int cp_block_has_opacity0(const char *b, size_t n)
{
	const char *p = b;
	size_t rem = n;

	while ((p = cp_memstr_ci(p, rem, "opacity", 7)) != NULL) {
		size_t k = (size_t) (p - b) + 7;

		if (p > b && gc_isident(p[-1])) {	/* not a prop start */
			p += 7;
			rem = n - (size_t) (p - b);
			continue;
		}
		while (k < n && gc_isspace(b[k]))
			k++;
		if (k < n && b[k] == ':') {
			k++;
			while (k < n && gc_isspace(b[k]))
				k++;
			if (k < n && (b[k] == '0' || b[k] == '.')) {
				size_t s = k;
				while (k < n && (b[k] == '0' || b[k] == '.'))
					k++;
				while (k < n && gc_isspace(b[k]))
					k++;
				if (k > s && (k >= n || b[k] == ';' ||
					      b[k] == '}' || b[k] == '!'))
					return 1;
			}
		}
		p += 7;
		rem = n - (size_t) (p - b);
	}
	return 0;
}

/* --- hover-reveal (opacity swap) detection -------------------------------- */

/* Sites overlay two images and cross-fade them on hover: the resting one is
 * `opacity:1`, the revealed one `opacity:0`, swapped by a `:hover` rule.
 * netsurf has no opacity, so BOTH get painted, and the hidden one -- which is
 * usually `position:absolute` and so not laid out out-of-flow here -- lands on
 * its own line under the label (rozetka.ua's sidebar category icons).  A
 * pointer never rests on anything in a static render, so the hover state is by
 * definition inactive: an element whose only visible state is a hover reveal
 * can be dropped.  Keyed strictly off a matching `:hover ... {opacity:1}` rule
 * in the same sheet, so plain `opacity:0` (lazy-image fade-ins on habr) is
 * untouched -- see cp_block_is_hidden(). */

#define CP_HOVER_MAX 32
#define CP_HOVER_NAME 64

struct cp_hover_set {
	char name[CP_HOVER_MAX][CP_HOVER_NAME];
	/* Set when some rule with no `:hover` in it also puts this class back
	 * to `opacity:1` -- see cp_collect_hover_reveals(). Such a class is
	 * not hover-only, so its resting rule must keep its box. */
	unsigned char is_static[CP_HOVER_MAX];
	size_t count;
};

static struct cp_hover_set g_hover_reveal;

/* Rightmost class token of a selector, e.g. ".a:hover .b[attr]" -> "b".
 * Returns length, or 0 if the selector's key simple selector has no class. */
static size_t cp_selector_last_class(const char *s, size_t n,
		char *out, size_t out_sz)
{
	size_t i = 0, best = 0, best_len = 0;

	while (i < n) {
		if (s[i] == '[') {		/* skip attribute selector */
			while (i < n && s[i] != ']')
				i++;
			if (i < n)
				i++;
			continue;
		}
		if (s[i] == '.' && i + 1 < n && (gc_isident(s[i + 1]) ||
				s[i + 1] == '_' || s[i + 1] == '-')) {
			size_t k = i + 1;

			while (k < n && (gc_isident(s[k]) || s[k] == '-' ||
					s[k] == '_'))
				k++;
			best = i + 1;
			best_len = k - (i + 1);
			i = k;
			continue;
		}
		i++;
	}

	if (best_len == 0 || best_len >= out_sz)
		return 0;

	memcpy(out, s + best, best_len);
	out[best_len] = '\0';
	return best_len;
}

/* Pseudo-element targeted by a selector, normalised to its `::name` form, or
 * 0 length when the selector targets the element itself.
 *
 * `:hover`, `:focus` and friends are pseudo-CLASSES and must NOT be reported;
 * only the four CSS 2.1 pseudo-elements may be spelt with a single colon. */
static size_t cp_selector_pseudo_elt(const char *s, size_t n,
		char *out, size_t out_sz)
{
	static const char *elts[] = {
		"before", "after", "first-line", "first-letter"
	};
	size_t i = 0, best_len = 0;

	while (i < n) {
		size_t k, name, name_len;
		int dbl = 0;

		if (s[i] == '[') {		/* skip attribute selector */
			while (i < n && s[i] != ']')
				i++;
			if (i < n)
				i++;
			continue;
		}
		if (s[i] != ':') {
			i++;
			continue;
		}

		k = i + 1;
		if (k < n && s[k] == ':') {
			dbl = 1;
			k++;
		}
		name = k;
		while (k < n && (gc_isident(s[k]) || s[k] == '-' ||
				s[k] == '_'))
			k++;
		name_len = k - name;
		i = k;

		if (name_len == 0)
			continue;

		if (dbl == 0) {
			size_t p;
			int legacy = 0;

			for (p = 0; p < sizeof(elts) / sizeof(elts[0]); p++) {
				if (strlen(elts[p]) == name_len &&
				    strncasecmp(s + name, elts[p],
						name_len) == 0) {
					legacy = 1;
					break;
				}
			}
			if (legacy == 0)
				continue;	/* pseudo-class, not element */
		}

		if (name_len + 3 > out_sz)
			continue;

		out[0] = ':';
		out[1] = ':';
		memcpy(out + 2, s + name, name_len);
		out[name_len + 2] = '\0';
		best_len = name_len + 2;	/* keep the rightmost one */
	}

	return best_len;
}

/* Key identifying the BOX a hover-reveal rule acts on: its rightmost class
 * plus any pseudo-element, e.g. ".a:hover::after" -> "a::after".
 *
 * The pseudo-element half matters. bbc.com reveals an underline bar with
 * `.AccountLink:hover::after{opacity:1}` while the link itself rests at
 * `.AccountLink{opacity:0}` (it is faded in by their JS). Keyed on the class
 * alone those two look like a hover pair, so the whole sign-in link -- icon
 * and all -- was given `display:none` and vanished. They are different boxes,
 * so the keys must differ. */
static size_t cp_selector_hover_key(const char *s, size_t n,
		char *out, size_t out_sz)
{
	char pe[32];
	size_t cl, pl;

	cl = cp_selector_last_class(s, n, out, out_sz);
	if (cl == 0)
		return 0;

	pl = cp_selector_pseudo_elt(s, n, pe, sizeof(pe));
	if (pl == 0)
		return cl;

	if (cl + pl + 1 > out_sz)
		return 0;

	memcpy(out + cl, pe, pl);
	out[cl + pl] = '\0';

	return cl + pl;
}

/* Does the block set `opacity: 1` (exactly)? */
static int cp_block_has_opacity1(const char *b, size_t n)
{
	const char *p = b;
	size_t rem = n;

	while ((p = cp_memstr_ci(p, rem, "opacity", 7)) != NULL) {
		size_t k = (size_t) (p - b) + 7;

		if (p > b && gc_isident(p[-1])) {
			p += 7;
			rem = n - (size_t) (p - b);
			continue;
		}
		while (k < n && gc_isspace(b[k]))
			k++;
		if (k < n && b[k] == ':') {
			k++;
			while (k < n && gc_isspace(b[k]))
				k++;
			if (k < n && b[k] == '1') {
				k++;
				while (k < n && (b[k] == '.' || b[k] == '0'))
					k++;
				while (k < n && gc_isspace(b[k]))
					k++;
				if (k >= n || b[k] == ';' || b[k] == '}' ||
						b[k] == '!')
					return 1;
			}
		}
		p += 7;
		rem = n - (size_t) (p - b);
	}
	return 0;
}

static int cp_hover_set_has(const struct cp_hover_set *set,
		const char *name, size_t len)
{
	for (size_t i = 0; i < set->count; i++) {
		if (strlen(set->name[i]) == len &&
		    memcmp(set->name[i], name, len) == 0)
			return 1;
	}
	return 0;
}

/* As above, but only for a class whose ONLY way back to `opacity:1` is a
 * hover. One that a static modifier also reveals is not hover-only, so its
 * resting rule keeps its box. */
static int cp_hover_set_has_hover_only(const struct cp_hover_set *set,
		const char *name, size_t len)
{
	for (size_t i = 0; i < set->count; i++) {
		if (strlen(set->name[i]) == len &&
		    memcmp(set->name[i], name, len) == 0)
			return set->is_static[i] == 0;
	}
	return 0;
}

/* Is `s` the same class as `key`, or a BEM modifier/element of it
 * (`key--mod`, `key__part`)? A single hyphen is deliberately not enough:
 * `.tooltip` and `.tooltip-arrow` are two different boxes, and treating them
 * as one would keep the hover-only overlay in the flow for nothing. */
static int cp_class_is_key_or_bem(const char *s, size_t slen,
		const char *key, size_t klen)
{
	if (slen == klen)
		return memcmp(s, key, klen) == 0;
	if (slen < klen + 2 || memcmp(s, key, klen) != 0)
		return 0;

	return (s[klen] == '-' && s[klen + 1] == '-') ||
	       (s[klen] == '_' && s[klen + 1] == '_');
}

/* Collect the classes revealed by `:hover ... {opacity:1}` rules, then mark
 * the ones some rule reveals WITHOUT a hover.
 *
 * The second walk is what stops the reveal being read as hover-only. A design
 * system publishes the overlay hidden and offers a modifier that pins it open:
 * 2dehands.be has `.hz-Image-icons{opacity:0}` with a pair of `:hover`
 * reveals, and every listing card asks for `.hz-Image-icons--always-visible`,
 * which sets `opacity:1` and nothing else. Appending `display:none` to the
 * resting rule takes the box away for good -- the modifier never named
 * `display` and cannot give it back -- and the favourite (heart) button
 * vanished from all 240 cards.
 *
 * Cheap single pass each; brace nesting is ignored (at-rule bodies are scanned
 * too, which is what we want -- media-query variants reveal the same
 * classes). */
static void cp_collect_hover_reveals(const char *src, size_t len,
		struct cp_hover_set *set)
{
	size_t i = 0, seg = 0, k;

	set->count = 0;

	while (i < len) {
		if (src[i] == '{') {
			size_t j = i + 1;

			while (j < len && src[j] != '}' && src[j] != '{')
				j++;
			/* `{` of an at-rule (or a nesting parent): step inside, the
			 * rules in its body are ordinary rules. */
			if (j < len && src[j] == '{') {
				seg = i + 1;
				i++;
				continue;
			}
			if (j < len && src[j] == '}' &&
			    cp_memstr_ci(src + seg, i - seg, ":hover", 6) &&
			    cp_block_has_opacity1(src + i + 1, j - (i + 1)) &&
			    set->count < CP_HOVER_MAX) {
				char nm[CP_HOVER_NAME];

				if (cp_selector_hover_key(src + seg, i - seg,
						nm, sizeof(nm)) > 0 &&
				    !cp_hover_set_has(set, nm, strlen(nm))) {
					strcpy(set->name[set->count++], nm);
				}
			}
			seg = (j < len) ? j + 1 : len;
			i = seg;
			continue;
		}
		if (src[i] == '}' || src[i] == ';')
			seg = i + 1;
		i++;
	}

	for (k = 0; k != set->count; k++)
		set->is_static[k] = 0;
	if (set->count == 0)
		return;

	i = seg = 0;
	while (i < len) {
		if (src[i] == '{') {
			size_t j = i + 1;

			while (j < len && src[j] != '}' && src[j] != '{')
				j++;
			/* `{` of an at-rule (or a nesting parent): step inside, the
			 * rules in its body are ordinary rules. */
			if (j < len && src[j] == '{') {
				seg = i + 1;
				i++;
				continue;
			}
			if (j < len && src[j] == '}' &&
			    cp_memstr_ci(src + seg, i - seg, ":hover", 6) ==
					NULL &&
			    cp_block_has_opacity1(src + i + 1, j - (i + 1))) {
				char nm[CP_HOVER_NAME];
				size_t nl = cp_selector_hover_key(src + seg,
						i - seg, nm, sizeof(nm));

				for (k = 0; nl > 0 && k != set->count; k++) {
					if (cp_class_is_key_or_bem(nm, nl,
							set->name[k],
							strlen(set->name[k])))
						set->is_static[k] = 1;
				}
			}
			seg = (j < len) ? j + 1 : len;
			i = seg;
			continue;
		}
		if (src[i] == '}' || src[i] == ';')
			seg = i + 1;
		i++;
	}
}

/* Is this ruleset the resting half of a hover reveal (`opacity:0` on a class
 * that some `:hover` rule sets to `opacity:1`)? */
static int cp_rule_is_hover_hidden(const char *sel, size_t sel_len,
		const char *b, size_t n)
{
	char nm[CP_HOVER_NAME];

	if (g_hover_reveal.count == 0 || !cp_block_has_opacity0(b, n))
		return 0;
	if (cp_selector_hover_key(sel, sel_len, nm, sizeof(nm)) == 0)
		return 0;

	return cp_hover_set_has_hover_only(&g_hover_reveal, nm, strlen(nm));
}

/* Does the block set `display: none`? */
static int cp_block_has_display_none(const char *b, size_t n)
{
	const char *p = b;
	size_t rem = n;

	while ((p = cp_memstr_ci(p, rem, "display", 7)) != NULL) {
		size_t k = (size_t) (p - b) + 7;

		if (p > b && gc_isident(p[-1])) {	/* not a prop start */
			p += 7;
			rem = n - (size_t) (p - b);
			continue;
		}
		while (k < n && gc_isspace(b[k]))
			k++;
		if (k < n && b[k] == ':') {
			k++;
			while (k < n && gc_isspace(b[k]))
				k++;
			if (n - k >= 4 && cp_memstr_ci(b + k, 4, "none", 4)
					== b + k)
				return 1;
		}
		p += 7;
		rem = n - (size_t) (p - b);
	}
	return 0;
}

/* Does the block declare PROP with a value starting VAL? */
static int cp_block_has_decl(const char *b, size_t n,
		const char *prop, const char *val)
{
	size_t plen = strlen(prop), vlen = strlen(val);
	const char *p = b;
	size_t rem = n;

	while ((p = cp_memstr_ci(p, rem, prop, plen)) != NULL) {
		size_t k = (size_t) (p - b) + plen;

		if (p > b && (gc_isident(p[-1]) || p[-1] == '-')) {
			p += plen;		/* not a property start */
			rem = n - (size_t) (p - b);
			continue;
		}
		while (k < n && gc_isspace(b[k]))
			k++;
		if (k < n && b[k] == ':') {
			k++;
			while (k < n && gc_isspace(b[k]))
				k++;
			if (n - k >= vlen &&
			    cp_memstr_ci(b + k, vlen, val, vlen) == b + k)
				return 1;
		}
		p += plen;
		rem = n - (size_t) (p - b);
	}
	return 0;
}

/* Locate the value of PROP in the block: returns a pointer to its first
 * character with the length in *vlen, or NULL if the block does not declare
 * it. The value runs to the next ';' or to the end of the block, trailing
 * whitespace trimmed. */
static const char *cp_block_decl_value(const char *b, size_t n,
		const char *prop, size_t *vlen)
{
	size_t plen = strlen(prop);
	const char *p = b;
	size_t rem = n;

	while ((p = cp_memstr_ci(p, rem, prop, plen)) != NULL) {
		size_t k = (size_t) (p - b) + plen;

		if (p > b && (gc_isident(p[-1]) || p[-1] == '-')) {
			p += plen;		/* not a property start */
			rem = n - (size_t) (p - b);
			continue;
		}
		while (k < n && gc_isspace(b[k]))
			k++;
		if (k < n && b[k] == ':') {
			size_t e;

			k++;
			while (k < n && gc_isspace(b[k]))
				k++;
			e = k;
			while (e < n && b[e] != ';')
				e++;
			while (e > k && gc_isspace(b[e - 1]))
				e--;
			*vlen = e - k;
			return b + k;
		}
		p += plen;
		rem = n - (size_t) (p - b);
	}
	return NULL;
}

/* Parse an unsigned number at *i, skipping leading space. *out gets its
 * integer part, *nonzero whether any digit at all was non-zero (so "0.5"
 * reads as non-zero while its integer part is 0). Returns 0 if there is no
 * number there. */
static int cp_parse_num(const char *v, size_t n, size_t *i, long *out,
		int *nonzero)
{
	size_t k = *i;
	long val = 0;
	int digits = 0, nz = 0;

	while (k < n && gc_isspace(v[k]))
		k++;
	while (k < n && v[k] >= '0' && v[k] <= '9') {
		val = val * 10 + (v[k] - '0');
		nz |= (v[k] != '0');
		k++;
		digits = 1;
	}
	if (k < n && v[k] == '.') {
		k++;
		while (k < n && v[k] >= '0' && v[k] <= '9') {
			nz |= (v[k] != '0');
			k++;
			digits = 1;
		}
	}
	if (digits == 0)
		return 0;
	*i = k;
	*out = val;
	*nonzero = nz;
	return 1;
}

/* Do two polygon vertices have the same text, ignoring how much whitespace
 * separates their two coordinates? */
static int cp_point_eq(const char *a, size_t alen, const char *b, size_t blen)
{
	size_t i = 0, j = 0;

	for (;;) {
		while (i < alen && gc_isspace(a[i]))
			i++;
		while (j < blen && gc_isspace(b[j]))
			j++;
		if (i >= alen || j >= blen)
			return (i >= alen && j >= blen);
		if (a[i] != b[j])
			return 0;
		i++;
		j++;
	}
}

/* Is this <basic-shape> one that encloses no area whatsoever, so that the
 * box it clips can never paint a single pixel?
 *
 * This is how ebay.com hides its screen-reader labels ("Skip to main
 * content", "Expand My eBay"): `clip-path:polygon(0 0,0 0)` -- two vertices,
 * no area. Others use `inset(50%)` or `inset(100%)`. Without clip-path
 * support the labels were painted on top of the masthead.
 *
 * Anything we cannot prove empty is treated as visible, so the ordinary
 * decorative uses of clip-path (cut corners, sprite crops) are untouched. */
static int cp_shape_is_empty(const char *v, size_t n)
{
	size_t i = 0;
	long num;
	int nz;

	if (n > 6 && cp_memstr_ci(v, 6, "inset(", 6) == v) {
		/* Insets of half the box or more from opposite sides leave
		 * nothing between them. One value applies to all four. */
		i = 6;
		if (cp_parse_num(v, n, &i, &num, &nz) == 0)
			return 0;
		return (i < n && v[i] == '%' && num >= 50);
	}

	if (n > 7 && cp_memstr_ci(v, 7, "circle(", 7) == v) {
		i = 7;
		if (cp_parse_num(v, n, &i, &num, &nz) == 0)
			return 0;
		return (nz == 0);
	}

	if (n > 8 && cp_memstr_ci(v, 8, "polygon(", 8) == v) {
		const char *pt[8];
		size_t ptlen[8];
		size_t npt = 0, start;
		int k;

		i = 8;
		/* An optional <fill-rule> comes first; it is not a vertex. */
		while (i < n && gc_isspace(v[i]))
			i++;
		if (n - i > 8 && cp_memstr_ci(v + i, 8, "nonzero,", 8) == v + i)
			i += 8;
		else if (n - i > 8 &&
			 cp_memstr_ci(v + i, 8, "evenodd,", 8) == v + i)
			i += 8;

		start = i;
		while (i < n && v[i] != ')') {
			if (v[i] == '(')	/* calc() etc: give up */
				return 0;
			if (v[i] == ',') {
				if (npt < 8) {
					pt[npt] = v + start;
					ptlen[npt] = i - start;
					npt++;
				} else {
					return 0;	/* plenty of area */
				}
				start = i + 1;
			}
			i++;
		}
		if (i >= n)			/* unterminated */
			return 0;
		if (npt < 8) {
			pt[npt] = v + start;
			ptlen[npt] = i - start;
			npt++;
		}

		/* Fewer than three vertices cannot enclose anything, and
		 * neither can any number of coincident ones. */
		if (npt < 3)
			return 1;
		for (k = 1; k < (int) npt; k++) {
			if (cp_point_eq(pt[0], ptlen[0], pt[k],
					ptlen[k]) == 0)
				return 0;
		}
		return 1;
	}

	return 0;
}

/* Is this the "visually hidden" / "sr-only" idiom -- a positioned 1px box
 * clipped away to nothing, holding label text meant only for screen readers?
 *
 * netsurf implements neither `clip` nor `clip-path`, and it lays absolutely
 * positioned boxes out in flow, so the text is not merely painted: it also
 * takes horizontal space. bbc.com's sign-in link carries "Your account" this
 * way, and it pushed the whole masthead nav off the right edge.
 *
 * Kept deliberately narrow -- absolute positioning AND a clip AND a 1px (or
 * zero) side -- so that the old sprite-cropping use of `clip:rect()`, which
 * crops a real, visible image, is not caught. */
static int cp_block_is_sr_only(const char *b, size_t n)
{
	const char *v;
	size_t vlen;
	int clipped, tiny;

	/* An empty clip-path is conclusive on its own: whatever the box's
	 * position or size, no part of it can be painted. ebay.com's skip
	 * link is `position:static` and its flyout labels have no width or
	 * height of their own, so neither meets the narrow test below. */
	v = cp_block_decl_value(b, n, "clip-path", &vlen);
	if (v != NULL && cp_shape_is_empty(v, vlen))
		return 1;

	if (cp_block_has_decl(b, n, "position", "absolute") == 0 &&
	    cp_block_has_decl(b, n, "position", "fixed") == 0)
		return 0;

	clipped = cp_block_has_decl(b, n, "clip", "rect(") ||
		  cp_block_has_decl(b, n, "clip-path", "inset(100%");
	if (clipped == 0)
		return 0;

	tiny = (cp_block_has_decl(b, n, "width", "1px") ||
		cp_block_has_decl(b, n, "width", "0")) &&
	       (cp_block_has_decl(b, n, "height", "1px") ||
		cp_block_has_decl(b, n, "height", "0"));

	return tiny;
}

/* The counterpart: a block that UNDOES the sr-only idiom -- Tailwind's
 * `.not-sr-only` and its variants.
 *
 * Since we hide sr-only with a synthetic `display: none`, and the author's
 * un-hide rule resets only the properties the author set (clip, size,
 * position, overflow -- never `display`, because a real browser never needed
 * one), that rule cannot undo our addition. So we have to undo it ourselves:
 * `display: revert` hands the element back whatever the UA sheet gives it,
 * which is right for a <div> and a <span> alike.
 *
 * shopify.com is the case: with JS off, `@media (scripting: none)` turns on
 * `.js-disabled\:not-sr-only` to reveal the static `<h1>Be the next AI
 * all-star</h1>` -- and it stayed invisible, so the hero had no headline in
 * either branch. */
static int cp_block_is_not_sr_only(const char *b, size_t n)
{
	return (cp_block_has_decl(b, n, "clip-path", "none") ||
		cp_block_has_decl(b, n, "clip", "auto")) &&
	       cp_block_has_decl(b, n, "position", "static") &&
	       cp_block_has_decl(b, n, "overflow", "visible") &&
	       cp_block_has_decl(b, n, "width", "auto") &&
	       cp_block_has_decl(b, n, "height", "auto");
}

/* An "entry animation": the block authors `opacity: 0` and hands the reveal to
 * a CSS animation (nearly always with `animation-fill-mode: forwards`).
 *
 * The port runs no animations and libcss drops the `animation` properties
 * outright, so that opacity: 0 is permanent and the content is simply never
 * painted. paypal.com's whole hero goes this way -- the section plate, the
 * "Send money easily" headline and the phone frame each carry their own entry
 * animation -- and the idiom is everywhere on marketing pages.
 *
 * Requiring `opacity: 0` in the SAME block is what keeps a fade-OUT from
 * matching: those animate away from a visible element, so their base opacity
 * is 1. `animation: none` resets rather than reveals and is not a match
 * either.
 */
/* Does a declaration value hold this keyword as a whole identifier? */
static int cp_value_has_word(const char *v, size_t vlen, const char *w)
{
	size_t wl = strlen(w), i;

	for (i = 0; v != NULL && i + wl <= vlen; i++) {
		if (strncasecmp(v + i, w, wl) == 0 &&
		    (i == 0 || !gc_isident(v[i - 1])) &&
		    (i + wl == vlen || !gc_isident(v[i + wl])))
			return 1;
	}
	return 0;
}

static int cp_block_is_entry_animation(const char *b, size_t n)
{
	const char *v, *f;
	size_t vlen = 0, flen = 0;
	int shorthand = 0;

	if (cp_block_has_opacity0(b, n) == 0)
		return 0;

	v = cp_block_decl_value(b, n, "animation-name", &vlen);
	if (v == NULL) {
		v = cp_block_decl_value(b, n, "animation", &vlen);
		shorthand = 1;
	}
	if (v == NULL || vlen == 0)
		return 0;

	if (vlen >= 4 && strncasecmp(v, "none", 4) == 0 &&
	    (vlen == 4 || !gc_isident(v[4])))
		return 0;

	/* A finite animation with no fill ends back on the block's own
	 * opacity: 0, and libcss works the resting keyframe out for itself
	 * now. The shorthand states the fill mode and the count, so when it
	 * names neither a fill nor `infinite` the element is meant to end up
	 * invisible (tests/showcase/keyframes.html, "fadeIn, no fill"). */
	if (shorthand && !cp_value_has_word(v, vlen, "forwards") &&
	    !cp_value_has_word(v, vlen, "both") &&
	    !cp_value_has_word(v, vlen, "infinite")) {
		f = cp_block_decl_value(b, n, "animation-fill-mode", &flen);
		if (cp_value_has_word(f, flen, "forwards") ||
		    cp_value_has_word(f, flen, "both"))
			return 1;
		f = cp_block_decl_value(b, n, "animation-iteration-count",
				&flen);
		if (cp_value_has_word(f, flen, "infinite"))
			return 1;
		return 0;
	}

	return 1;
}

static int cp_block_is_hidden(const char *b, size_t n)
{
	/* A block that already says `display:none` is hidden by the author's
	 * own rule, so there is nothing for us to add -- and adding
	 * visibility:hidden actively breaks the commonest JS dropdown idiom:
	 * the script reveals the panel with `style.display = "block"`, which
	 * can never undo a visibility:hidden baked into the stylesheet. This
	 * is exactly kolibrios.org's language menu
	 * (`#lang-dropdown{position:fixed;display:none;opacity:0}`), which
	 * stopped opening when the opacity:0+fixed gate was added. */
	if (cp_block_has_display_none(b, n))
		return 0;

	/* A zeroing scale transform is unambiguously hidden (collapsed to
	 * nothing) -- used for dropdowns/panels. */
	if (cp_block_has_zero_scale(b, n))
		return 1;
	/* `opacity: 0` together with position:FIXED is UI chrome hidden until
	 * activated (e.g. olx.ua's off-screen "skip to content" wrapper). We
	 * deliberately require *fixed*, NOT absolute: lazy-loaded images fade in
	 * from `opacity:0` while absolutely positioned in an aspect-ratio box,
	 * and hiding those blanks out article thumbnails (habr.com). Fixed
	 * positioning is for overlays, not in-flow images. */
	if (cp_memstr_ci(b, n, "fixed", 5) != NULL &&
	    cp_block_has_opacity0(b, n))
		return 1;
	return 0;
}

char *nscss_rewrite_hidden_idioms(const char *src, size_t len, size_t *out_len)
{
	struct cp_buf out = { NULL, 0, 0 };
	size_t i = 0, copied = 0, seg = 0;
	int changed = 0;

	if (src == NULL || len == 0 || len > CP_MAX_SRC)
		return NULL;

	if (cp_memstr_ci(src, len, "scale", 5) == NULL &&
	    cp_memstr_ci(src, len, "fixed", 5) == NULL &&
	    cp_memstr_ci(src, len, "clip", 4) == NULL &&
	    cp_memstr_ci(src, len, "opacity", 7) == NULL)
		return NULL;

	cp_collect_hover_reveals(src, len, &g_hover_reveal);

	while (i < len) {
		char ch = src[i];

		if (ch == '/' && i + 1 < len && src[i + 1] == '*') {
			i += 2;
			while (i + 1 < len &&
			       !(src[i] == '*' && src[i + 1] == '/'))
				i++;
			i = (i + 1 < len) ? i + 2 : len;
			continue;
		}
		if (ch == '"' || ch == '\'') {
			/* Escaped quotes in a selector are literals; see
			 * cp_skip_string(). An open-coded loop here used to
			 * swallow the rest of the sheet. */
			i = cp_skip_string(src, len, i);
			continue;
		}

		if (ch == '{') {
			size_t ps = seg;

			while (ps < i && gc_isspace(src[ps]))
				ps++;
			if (ps < i && src[ps] == '@') {
				/* at-rule block: descend, don't treat as a
				 * declaration block */
				seg = i + 1;
				i++;
				continue;
			}
			/* ruleset: find matching '}' (declarations don't nest
			 * braces; bail out if one appears unexpectedly) */
			{
				size_t j = i + 1;
				int bail = 0;

				while (j < len && src[j] != '}') {
					if (src[j] == '/' && j + 1 < len &&
					    src[j + 1] == '*') {
						j += 2;
						while (j + 1 < len &&
						       !(src[j] == '*' &&
							 src[j + 1] == '/'))
							j++;
						j = (j + 1 < len) ? j + 2 : len;
						continue;
					}
					if (src[j] == '"' || src[j] == '\'') {
						/* see the note above: escaped quotes are literals */
						j = cp_skip_string(src, len, j);
						continue;
					}
					if (src[j] == '{') {
						bail = 1;
						break;
					}
					j++;
				}
				if (bail || j >= len) {
					seg = i + 1;
					i++;
					continue;
				}
				if (cp_block_is_sr_only(src + i + 1,
						j - (i + 1))) {
					/* Out of the flow entirely: the port
					 * lays absolute boxes out in flow, so
					 * visibility:hidden would still let the
					 * label reserve its width. */
					if (cp_buf_add(&out, src + copied,
							j - copied) != 0 ||
					    cp_buf_add(&out, ";display:none",
							13) != 0) {
						free(out.data);
						return NULL;
					}
					copied = j;
					changed = 1;
				} else if (cp_block_is_not_sr_only(src + i + 1,
						j - (i + 1))) {
					if (cp_buf_add(&out, src + copied,
							j - copied) != 0 ||
					    cp_buf_add(&out, ";display:revert",
							15) != 0) {
						free(out.data);
						return NULL;
					}
					copied = j;
					changed = 1;
				} else if (cp_block_is_hidden(src + i + 1,
						j - (i + 1))) {
					if (cp_buf_add(&out, src + copied,
							j - copied) != 0 ||
					    cp_buf_add(&out,
							";visibility:hidden",
							18) != 0) {
						free(out.data);
						return NULL;
					}
					copied = j;
					changed = 1;
				} else if (cp_block_is_entry_animation(
						src + i + 1, j - (i + 1))) {
					/* Appended, not substituted: a later
					 * declaration of the same property wins
					 * at equal specificity, so the block's
					 * own `opacity: 0` need not be found. */
					if (cp_buf_add(&out, src + copied,
							j - copied) != 0 ||
					    cp_buf_add(&out, ";opacity:1",
							10) != 0) {
						free(out.data);
						return NULL;
					}
					copied = j;
					changed = 1;
				} else if (cp_rule_is_hover_hidden(src + seg,
						i - seg, src + i + 1,
						j - (i + 1))) {
					/* display:none, not visibility:hidden:
					 * the hidden twin must leave the flow,
					 * or it still reserves a slot beside
					 * the label. */
					if (cp_buf_add(&out, src + copied,
							j - copied) != 0 ||
					    cp_buf_add(&out, ";display:none",
							13) != 0) {
						free(out.data);
						return NULL;
					}
					copied = j;
					changed = 1;
				}
				seg = j + 1;
				i = j + 1;
				continue;
			}
		}
		if (ch == '}' || ch == ';') {
			seg = i + 1;
			i++;
			continue;
		}
		i++;
	}

	if (!changed) {
		free(out.data);
		return NULL;
	}
	if (cp_buf_add(&out, src + copied, len - copied) != 0) {
		free(out.data);
		return NULL;
	}
	*out_len = out.len;
	return out.data;	/* NUL-terminated */
}


/* ==== one walk instead of seven ===========================================
 *
 * Each of the seven rewrites above is a full pass: scan the whole sheet,
 * build a whole new copy, hand it to the next one. On youtube's 3.1MB kevlar
 * sheet that is seven scans and six three-megabyte copies for work that is
 * almost entirely local to one declaration -- 200ms of the 496ms pipeline on
 * the host, and about 2s of the 4.8s the device spends rewriting.
 *
 * They fuse because none of them reads what an earlier one wrote. The
 * carriers (column-rule-*, column-width), the physical property names and the
 * x-grad urls they emit match no later pass's trigger -- the same analysis
 * html_css_rewrite_sheet() already relies on when it declines to re-scan
 * between passes. So a single walk can offer every offset to each rewrite in
 * pipeline order and take the first that bites.
 *
 * Fusing does not mean loosening any of them: each keeps its own trigger
 * characters (including the ones that are deliberately case-sensitive), its
 * own idea of where a declaration may begin, and its own jumps over text it
 * has read and declined -- `next_ok` below records the last of those per
 * rewrite, so a nested linear-gradient() inside a gradient this pass refuses
 * stays refused. The result is byte-identical to running the seven in
 * sequence; hosttools/fusetest.c checks that over the whole sheet corpus.
 *
 * The block-level rewrite (hidden idioms) cannot consume its block, or the
 * declaration rewrites inside it would never be offered the text. It runs at
 * the closing brace instead, and analyses the block as it appears in the
 * OUTPUT buffer -- which is what it would have seen as the last pass of the
 * seven, rewrites and all.
 */

enum {
	CP_RW_INVERT = 0,
	CP_RW_GRADIENT,
	CP_RW_LOGICAL,
	CP_RW_INSET,
	CP_RW_INTRINSIC,
	CP_RW_COUNT
};

/* State the rewrites keep between offsets, which the walk maintains once on
 * their behalf rather than each of them tracking it over its own pass. */
struct cp_fuse {
	const char *src;
	size_t len;
	size_t block;		/* offset of the innermost '{' */
	size_t blk;		/* just past it */
	size_t done_block;	/* block already given an align-self carrier */
	unsigned int depth;	/* open braces enclosing this offset */
	int at_start;		/* a declaration may begin at this offset */
	int in_prelude;		/* between an at-rule's '@' and its '{' or ';' */
	char prev;		/* last byte emitted before this offset */
};

/* One rewrite's attempt at src[i].
 *
 * On a match the replacement for the consumed source is written to \a rep
 * (reset by the caller) and the offset just past the consumed source is
 * returned; \a back is the number of already-pending bytes AHEAD of \a i to
 * drop first. On no match 0 is returned and \a skip, if set, is an offset
 * this rewrite must not be retried before. */
typedef size_t (*cp_try_fn)(struct cp_fuse *f, size_t i, struct cp_buf *rep,
		size_t *back, size_t *skip);

/* ---- filter: invert() ---------------------------------------------------- */

/* `backdrop-filter: <value>`, the name ending at  i (the `f` of
 * "filter", the name starting at a declaration boundary): keep the
 * declaration and append the paint-time carrier, `column-rule-color:#4e5600`
 * plus the value again in NSCSS_BDF_PROP (see customprops.h). `none` needs
 * nothing. Returns the end of the value, or 0 to leave it alone. */
static size_t cp_try_backdrop(const char *src, size_t len, size_t i,
		struct cp_buf *rep, size_t *skip)
{
	static const char lit[] = ";column-rule-color:#4e5600;"
			NSCSS_BDF_PROP ":";
	size_t j = i + 6, vstart, vend;

	if (j != len && gc_isident(src[j]))
		return 0;

	while (j < len && gc_isspace(src[j]))
		j++;
	if (j >= len || src[j] != ':') {	/* not a decl */
		*skip = i + 6;
		return 0;
	}
	j++;
	while (j < len && gc_isspace(src[j]))
		j++;
	vstart = j;
	vend = cp_decl_value_end(src, len, j);
	while (vend > vstart && gc_isspace(src[vend - 1]))
		vend--;
	if (vend == vstart) {
		*skip = vend;
		return 0;
	}
	/* `none` still has to reach paint: it overrides a carrier an earlier
	 * rule set on the same element. The carrier colour is left alone --
	 * it may be an invert carrier -- and paint reads the `none`. */
	if (vend - vstart == 4 && strncasecmp(src + vstart, "none", 4) == 0) {
		if (cp_buf_add(rep, src + i, vend - i) != 0 ||
		    cp_buf_add(rep, ";" NSCSS_BDF_PROP ":none", 14) != 0)
			return 0;
		return vend;
	}

	if (cp_buf_add(rep, src + i, vend - i) != 0 ||
	    cp_buf_add(rep, lit, sizeof(lit) - 1) != 0 ||
	    cp_buf_add(rep, src + vstart, vend - vstart) != 0)
		return 0;
	return vend;
}

static size_t cp_try_invert(struct cp_fuse *f, size_t i, struct cp_buf *rep,
		size_t *back, size_t *skip)
{
	const char *src = f->src;
	size_t len = f->len;
	char ch = src[i];
	size_t plen = 0;
	size_t j, vstart, vend, k, vre, vs2 = 0, vl2 = 0;
	char lit[64];
	double frac = 0.0;
	unsigned amount;

	(void) back;

	/* This rewrite is declaration-start only, so the backdrop form is
	 * caught by its first byte. The declaration is copied from  i. */
	if ((ch == 'b' || ch == 'B') && i + 15 <= len &&
	    strncasecmp(src + i, "backdrop-filter", 15) == 0) {
		size_t e;

		rep->len = 0;
		if (cp_buf_add(rep, src + i, 9) != 0)
			return 0;
		e = cp_try_backdrop(src, len, i + 9, rep, skip);
		return e;
	}
	if (ch == '-' && i + 23 <= len &&
	    strncasecmp(src + i, "-webkit-backdrop-filter", 23) == 0) {
		rep->len = 0;
		if (cp_buf_add(rep, src + i, 17) != 0)
			return 0;
		return cp_try_backdrop(src, len, i + 17, rep, skip);
	}

	if ((ch == 'f' || ch == 'F') && i + 6 <= len &&
	    strncasecmp(src + i, "filter", 6) == 0)
		plen = 6;
	else if (ch == '-' && i + 14 <= len &&
		 strncasecmp(src + i, "-webkit-filter", 14) == 0)
		plen = 14;

	if (plen == 0)
		return 0;
	if ((i != 0 && gc_isident(src[i - 1])) ||
	    (i + plen != len && gc_isident(src[i + plen])))
		return 0;

	j = i + plen;
	while (j < len && gc_isspace(src[j]))
		j++;
	if (j >= len || src[j] != ':') {	/* not a decl */
		*skip = i + plen;
		return 0;
	}
	j++;

	while (j < len && gc_isspace(src[j]))
		j++;
	vstart = j;
	j = cp_decl_value_end(src, len, j);
	vend = j;
	while (vend > vstart && gc_isspace(src[vend - 1]))
		vend--;

	/* invert( <number> [%] | var(--x) ) and nothing else */
	k = vstart;
	if (vend - k < 8 || strncasecmp(src + k, "invert(", 7) != 0) {
		*skip = vend;
		return 0;
	}
	k += 7;
	k = cp_inv_ws(src, vend, k);
	vre = cp_inv_var_end(src, vend, k);
	if (vre != 0) {
		vs2 = k;
		vl2 = vre - k;
		k = vre;
	} else {
		/* strtod needs a NUL-terminated view */
		char num[32];
		size_t nl = 0;

		while (k + nl < vend && nl < sizeof(num) - 1 &&
		       (src[k + nl] == '.' ||
			(src[k + nl] >= '0' && src[k + nl] <= '9')))
			nl++;
		if (nl == 0) {
			*skip = vend;
			return 0;
		}
		memcpy(num, src + k, nl);
		num[nl] = '\0';
		frac = strtod(num, NULL);
		k += nl;

		if (k < vend && src[k] == '%') {
			frac /= 100.0;
			k++;
		}
	}
	k = cp_inv_ws(src, vend, k);
	if (k >= vend || src[k] != ')') {
		*skip = vend;
		return 0;
	}
	k++;
	k = cp_inv_ws(src, vend, k);
	if (k != vend) {		/* a filter list */
		*skip = vend;
		return 0;
	}

	if (frac < 0.0) frac = 0.0;
	if (frac > 1.0) frac = 1.0;
	amount = (unsigned) (frac * 255.0 + 0.5);

	if (vl2 != 0) {
		snprintf(lit, sizeof(lit), ";column-rule-color:#4e5500;"
				NSCSS_INVERT_VAR_PROP ":");
	} else {
		snprintf(lit, sizeof(lit), ";column-rule-color:#4e54%02x",
				amount);
	}

	/* Keep the original declaration (libcss drops it) and append the
	 * carrier right after it. */
	if (cp_buf_add(rep, src + i, vend - i) != 0 ||
	    cp_buf_add(rep, lit, strlen(lit)) != 0 ||
	    (vl2 != 0 && cp_buf_add(rep, src + vs2, vl2) != 0))
		return 0;
	return vend;
}

/* ---- linear-gradient() --------------------------------------------------- */

static size_t cp_try_gradient(struct cp_fuse *f, size_t i, struct cp_buf *rep,
		size_t *back, size_t *skip)
{
	const char *g = NULL;
	size_t glen = 0;
	size_t end = nscss_try_gradient(f->src, f->len, i, &g, &glen, back,
			skip);

	if (end == 0)
		return 0;
	if (cp_buf_add(rep, g, glen) != 0)
		return 0;
	return end;
}

/* ---- logical properties -------------------------------------------------- */

static size_t cp_try_logical(struct cp_fuse *f, size_t i, struct cp_buf *rep,
		size_t *back, size_t *skip)
{
	const char *src = f->src;
	size_t len = f->len;
	char ch = src[i];
	const struct logshort *sh;

	(void) back;
	(void) skip;

	/* a property name begins after { ; or whitespace following one */
	if (ch != 'p')
		return 0;
	if (i != 0 && gc_isident(src[i - 1]))
		return 0;

	for (sh = logical_shorthands; sh->logical != NULL; sh++) {
		size_t nl, end;

		/* Two byte compares before the strlen and the strncasecmp.
		 * `i`/`m`/`p`/`b`/`t` at an identifier start are everywhere in
		 * a real sheet. */
		if (cp_lc(ch) != sh->logical[0] || i + 1 >= len ||
		    cp_lc(src[i + 1]) != sh->logical[1])
			continue;

		nl = strlen(sh->logical);
		if (i + nl > len || strncasecmp(src + i, sh->logical, nl) != 0)
			continue;
		end = cp_expand_logical_shorthand(src, len, i, sh, rep);
		if (end == 0) {
			/* not a declaration after all: un-commit */
			rep->len = 0;
			continue;
		}
		return end;
	}

	return 0;
}

/* ---- the `inset` shorthand ----------------------------------------------- */

static size_t cp_try_inset(struct cp_fuse *f, size_t i, struct cp_buf *rep,
		size_t *back, size_t *skip)
{
	const char *src = f->src;
	size_t len = f->len;
	char ch = src[i];
	size_t nl = 0, k, vs, ve;
	size_t starts[4], lens[4];
	int cnt, important, n;
	const char *sides[4];
	const char *vals[4];
	size_t vlens[4];

	(void) back;

	if ((ch != 'i' && ch != 'I') ||
	    (i > 0 && cp_is_name_ch((unsigned char) src[i - 1])))
		return 0;

	if (i + 5 <= len && strncasecmp(src + i, "inset", 5) == 0 &&
		   (i + 5 == len || !cp_is_name_ch((unsigned char) src[i + 5]))) {
		nl = 5;
	}
	if (nl == 0)
		return 0;

	k = i + nl;
	while (k < len && gc_isspace(src[k]))
		k++;
	if (k >= len || src[k] != ':') {
		*skip = i + nl;
		return 0;
	}
	vs = k + 1;
	ve = vs;
	{
		/* Same bounds as the standalone (see nscss_rewrite_inset):
		 * a `{` or an unmatched `)` says this is not a declaration.
		 * The walk's decl_only gate already keeps this rewrite out
		 * of at-rule preludes; the bound is the belt to that brace. */
		int depth = 0;

		while (ve < len) {
			char c = src[ve];

			if (c == '(') {
				depth++;
			} else if (c == ')') {
				if (depth == 0) {
					*skip = i + nl;
					return 0;
				}
				depth--;
			} else if (depth == 0 && c == '{') {
				*skip = i + nl;
				return 0;
			} else if (depth == 0 && (c == ';' || c == '}')) {
				break;
			}
			ve++;
		}
	}

	cnt = cp_split_value(src + vs, ve - vs, starts, lens, 4, &important);
	if (cnt < 1) {
		*skip = ve;
		return 0;
	}
	for (n = 0; n < cnt; n++) {
		vals[n] = src + vs + starts[n];
		vlens[n] = lens[n];
	}

	{
		sides[0] = "top";
		sides[1] = "right";
		sides[2] = "bottom";
		sides[3] = "left";
		n = 4;
		if (cnt == 1) {
			vals[1] = vals[2] = vals[3] = vals[0];
			vlens[1] = vlens[2] = vlens[3] = vlens[0];
		} else if (cnt == 2) {
			vals[2] = vals[0]; vlens[2] = vlens[0];
			vals[3] = vals[1]; vlens[3] = vlens[1];
		} else if (cnt == 3) {
			vals[3] = vals[1]; vlens[3] = vlens[1];
		}
	}

	for (cnt = 0; cnt < n; cnt++) {
		if ((cnt != 0 && cp_buf_add(rep, ";", 1) != 0) ||
		    cp_buf_add(rep, sides[cnt], strlen(sides[cnt])) != 0 ||
		    cp_buf_add(rep, ":", 1) != 0 ||
		    cp_buf_add(rep, vals[cnt], vlens[cnt]) != 0)
			return 0;
		if (important && cp_buf_add(rep, "!important", 10) != 0)
			return 0;
	}
	return ve;
}

/* ---- max-width: <intrinsic> ---------------------------------------------- */

static size_t cp_try_intrinsic(struct cp_fuse *f, size_t i, struct cp_buf *rep,
		size_t *back, size_t *skip)
{
	static const char INS[] = "align-self:flex-start;";
	const char *src = f->src;
	size_t len = f->len;
	char ch = src[i];
	size_t j, k, v, ve;
	int intrinsic = 0;

	(void) back;

	/* An at-rule prelude is not a declaration list: `@media
	 * (max-width:1024.98px)` names the same word as a media FEATURE, and
	 * a carrier inserted there would invalidate the query and drop every
	 * rule in it. */
	if (f->in_prelude)
		return 0;
	if ((ch != 'm' && ch != 'M') || (i != 0 && gc_isident(src[i - 1])))
		return 0;

	j = i;
	while (j < len && gc_isident(src[j]))
		j++;
	if (j - i != 9 || strncasecmp(src + i, "max-width", 9) != 0) {
		*skip = j;
		return 0;
	}

	k = j;
	while (k < len && gc_isspace(src[k]))
		k++;
	if (k >= len || src[k] != ':') {
		*skip = j;
		return 0;
	}

	v = k + 1;
	while (v < len && gc_isspace(src[v]))
		v++;
	ve = v;
	while (ve < len && src[ve] != ';' && src[ve] != '}' &&
	       src[ve] != '!' && src[ve] != '{' && src[ve] != ')')
		ve++;

	/* max-content | min-content | fit-content, with or without a vendor
	 * prefix */
	if (cp_memstr_ci(src + v, ve - v, "-content", 8) != NULL)
		intrinsic = 1;

	/* Tailwind emits the -moz- prefixed declaration alongside the plain
	 * one, so annotate each block only once. */
	if (f->done_block == f->block)
		intrinsic = 0;

	if (intrinsic == 0) {
		*skip = ve;
		return 0;
	}

	f->done_block = f->block;
	/* The carrier goes in AHEAD of the declaration, which is kept. */
	if (cp_buf_add(rep, INS, sizeof(INS) - 1) != 0 ||
	    cp_buf_add(rep, src + i, ve - i) != 0)
		return 0;
	return ve;
}

/* ---- the walk ------------------------------------------------------------ */

/* Blocks whose braces an observer still has to look at. Deeper nesting than
 * this is not a declaration list worth analysing. */
#define CP_FUSE_DEPTH 32

/* Room for the longer of the two rewrite tables; the trigger mask is one
 * byte, so a table may not outgrow that either. */
#define CP_FUSE_MAX_RW 8

struct cp_fuse_block {
	size_t sel_out;		/* selector start, as an output offset */
	size_t body_out;	/* block body start, as an output offset */
	int is_at;		/* at-rule block, not a declaration list */
	int nested;		/* a '{' appeared inside it */
};

struct cp_rewriter {
	unsigned int flag;	/* prescan token that arms it */
	const char *triggers;	/* first bytes it can start at */
	cp_try_fn fn;
	/* Rewrites a PROPERTY, so it can only ever match where a declaration
	 * may begin (f->at_start: right after `{`, `;` or `}`, comments and
	 * blanks skipped). The walk then does not offer it the other 90% of
	 * its trigger bytes -- the `m` of margin in a value, the `l` of
	 * .list in a selector. Measured on the device (css_rw_profile):
	 * a rejected probe is not free, and on a 1.6MB sheet the walk made
	 * ~940k of them, most against rewrites that could not have matched
	 * at that offset. A value rewrite (gradients, var() fallbacks) or a
	 * selector rewrite (modern-sel) leaves this 0. */
	int decl_only;
};

/* Some rewrites are not local to an offset: they read a whole selector or a
 * whole block. Those run as observers on the braces, over the OUTPUT buffer --
 * which by then holds exactly what they would have seen as a later pass of the
 * sequence, rewrites of the earlier ones included. The walk flushes the
 * pending run before calling them, so `out` is complete up to that brace.
 *
 * An observer returns 0, or -1 on allocation failure, and sets *changed if it
 * touched anything. */

/* At a '{': the selector is out->data[sel_out, out->len). */
typedef int (*cp_open_fn)(struct cp_fuse *f, size_t i, struct cp_buf *out,
		size_t sel_out, int *changed);

/* At a '}': the rule is out->data[fr->sel_out, out->len), its body starting
 * at fr->body_out. */
typedef int (*cp_close_fn)(struct cp_fuse *f, size_t i, struct cp_buf *out,
		const struct cp_fuse_block *fr, int *changed);

struct cp_fuse_spec {
	const struct cp_rewriter *rw;
	unsigned int nrw;
	unsigned int armed;		/* bitmask over rw */

	cp_open_fn on_open;
	/* Cheap source-side test for whether on_open can possibly do
	 * anything, so a rule that is of no interest does not pay for the
	 * flush. NULL = always call. */
	int (*open_wants)(const char *src, size_t seg, size_t i);

	cp_close_fn on_close;
};

/* One walk of the sheet applying everything in \a spec. */
static char *cp_fuse_walk(const char *src, size_t len,
		const struct cp_fuse_spec *spec, size_t *out_len)
{
	struct cp_buf out = { NULL, 0, 0 };
	struct cp_buf rep = { NULL, 0, 0 };
	struct cp_fuse f;
	struct cp_fuse_block stack[CP_FUSE_DEPTH];
	size_t next_ok[CP_FUSE_MAX_RW];
	unsigned char trigger[256];
	unsigned int decl_only = 0;	/* bitmask over rw, see cp_rewriter */
	size_t i = 0, copied = 0;
	size_t seg = 0, seg_out = 0;
	unsigned int depth = 0;
	int changed = 0;
	int fired;
	unsigned int r;

	memset(trigger, 0, sizeof(trigger));
	for (r = 0; r != spec->nrw; r++) {
		const char *t;

		next_ok[r] = 0;
		if ((spec->armed & (1u << r)) == 0)
			continue;
		for (t = spec->rw[r].triggers; *t != '\0'; t++)
			trigger[(unsigned char) *t] |= (unsigned char) (1u << r);
		if (spec->rw[r].decl_only)
			decl_only |= 1u << r;
	}

	f.src = src;
	f.len = len;
	f.block = 0;
	f.blk = 0;
	f.done_block = (size_t) -1;
	f.depth = 0;
	f.at_start = 0;
	f.in_prelude = 0;

	while (i < len) {
		char ch = src[i];
		unsigned int m;

		if (ch == '/' && i + 1 < len && src[i + 1] == '*') {
			i = cp_skip_comment(src, len, i);
			continue;
		}
		if (ch == '"' || ch == '\'') {
			i = cp_skip_string(src, len, i);
			f.at_start = 0;
			continue;
		}
		if (ch == '@') {
			f.in_prelude = 1;
			f.at_start = 0;
			i++;
			continue;
		}
		if (ch == '{') {
			int is_at;
			size_t ps = seg;

			while (ps < i && gc_isspace(src[ps]))
				ps++;
			is_at = (ps < i && src[ps] == '@');

			if (spec->on_open != NULL && !is_at &&
			    (spec->open_wants == NULL ||
			     spec->open_wants(src, seg, i))) {
				if (cp_buf_add(&out, src + copied,
						i - copied) != 0)
					goto oom;
				copied = i;
				if (spec->on_open(&f, i, &out, seg_out,
						&changed) != 0)
					goto oom;
			}

			if (depth != 0 && depth <= CP_FUSE_DEPTH)
				stack[depth - 1].nested = 1;
			if (depth < CP_FUSE_DEPTH) {
				stack[depth].sel_out = seg_out;
				stack[depth].body_out = out.len + (i + 1 - copied);
				stack[depth].is_at = is_at;
				stack[depth].nested = 0;
			}
			depth++;

			f.block = i;
			f.blk = i + 1;
			f.depth = depth;
			f.at_start = 1;
			f.in_prelude = 0;
			seg = i + 1;
			seg_out = out.len + (i + 1 - copied);
			i++;
			continue;
		}
		if (ch == '}') {
			int popped = (depth != 0);

			if (popped)
				depth--;
			if (spec->on_close != NULL && popped &&
			    depth < CP_FUSE_DEPTH && stack[depth].is_at == 0) {
				if (cp_buf_add(&out, src + copied,
						i - copied) != 0)
					goto oom;
				copied = i;
				if (spec->on_close(&f, i, &out, &stack[depth],
						&changed) != 0)
					goto oom;
			}
			f.depth = depth;
			f.at_start = 1;
			f.in_prelude = 0;
			seg = i + 1;
			seg_out = out.len + (i + 1 - copied);
			i++;
			continue;
		}
		if (ch == ';') {
			f.at_start = 1;
			f.in_prelude = 0;
			seg = i + 1;
			seg_out = out.len + (i + 1 - copied);
			i++;
			continue;
		}
		if (gc_isspace(ch)) {
			/* whitespace does not end a declaration boundary */
			i++;
			continue;
		}

		fired = 0;
		m = trigger[(unsigned char) ch] & spec->armed;
		if (!f.at_start)
			m &= ~decl_only;
		if (m != 0) {
			/* The byte a rewrite would see behind it: still in
			 * the pending run, or the tail of the output when an
			 * earlier rewrite ended right here. */
			f.prev = (copied < i) ? src[i - 1] :
				(out.len > 0 ? out.data[out.len - 1] : ' ');
		}
		while (m != 0) {
			size_t back = 0, skip = 0, end;

			r = 0;
			while ((m & (1u << r)) == 0)
				r++;
			m &= ~(1u << r);

			if (i < next_ok[r])
				continue;

			rep.len = 0;
			end = spec->rw[r].fn(&f, i, &rep, &back, &skip);
			/* A rewrite that consumed nothing would leave the
			 * walk sitting on the same byte for ever; none of
			 * them does, and none of them may. */
			if (end <= i) {
				if (skip > next_ok[r])
					next_ok[r] = skip;
				continue;
			}

			/* `back` is the vendor prefix a gradient swallows.
			 * It is normally still pending, but a rewrite ending
			 * inside the prefix would have flushed part of it. */
			if (back > i - copied) {
				size_t done = back - (i - copied);

				back = i - copied;
				if (done > out.len)
					done = out.len;
				out.len -= done;
			}
			if (cp_buf_add(&out, src + copied,
					(i - back) - copied) != 0 ||
			    cp_buf_add(&out, rep.data, rep.len) != 0)
				goto oom;
			copied = end;
			i = end;
			changed = 1;
			fired = 1;
			break;
		}

		/* Whatever fired (or did not), an identifier byte is not a
		 * declaration boundary; every rewrite that consumes text
		 * leaves off at a delimiter, which sets the flag again. */
		f.at_start = 0;
		if (!fired)
			i++;
	}

	free(rep.data);

	if (!changed) {
		free(out.data);
		return NULL;
	}
	if (cp_buf_add(&out, src + copied, len - copied) != 0) {
		free(out.data);
		return NULL;
	}
	*out_len = out.len;
	return out.data;		/* NUL-terminated */

oom:
	free(rep.data);
	free(out.data);
	return NULL;
}

/* ---- hidden idioms, as the closing-brace observer ------------------------ */

/* Cheap gate for the five idioms below. Every one of them needs `clip`,
 * `scale` or `opacity` somewhere in the block:
 *
 *   sr_only        clip-path:<empty shape>, or clip:rect(/clip-path:inset(100%)
 *   not_sr_only    clip-path:none or clip:auto
 *   hidden         a zeroing scale(), or fixed + opacity:0
 *   entry_animation, hover_hidden   both start at opacity:0
 *
 * and hardly any block has one. Without the gate each predicate ran its own
 * case-insensitive search and the chain came to about ten scans of every
 * block body in the sheet -- 44% of the fused decl walk on ibm.com's 1.6MB
 * bundle (hosttools/decltime.c), for a handful of matches.
 *
 * These are the same three tokens nscss_rewrite_decls() tests for before it
 * installs this observer at all. That test is over the WHOLE sheet, where on
 * anything this size it always passes; the tokens only start rejecting
 * anything when the question is asked per block. One pass, not three, because
 * the answer is almost always "none of them" and that costs a full scan
 * either way. */
static int cp_block_maybe_hidden(const char *b, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++) {
		switch (b[i]) {
		case 'c': case 'C':
			if (n - i >= 4 && strncasecmp(b + i, "clip", 4) == 0)
				return 1;
			break;
		case 's': case 'S':
			if (n - i >= 5 && strncasecmp(b + i, "scale", 5) == 0)
				return 1;
			break;
		case 'o': case 'O':
			if (n - i >= 7 && strncasecmp(b + i, "opacity", 7) == 0)
				return 1;
			break;
		}
	}

	return 0;
}

static int cp_close_hidden(struct cp_fuse *f, size_t i, struct cp_buf *out,
		const struct cp_fuse_block *fr, int *changed)
{
	const char *add = NULL;
	const char *body = out->data + fr->body_out;
	size_t blen = out->len - fr->body_out;

	(void) f;
	(void) i;

	/* declarations do not nest braces; a block that did is not one */
	if (fr->nested)
		return 0;

	if (!cp_block_maybe_hidden(body, blen))
		return 0;

	if (cp_block_is_sr_only(body, blen)) {
		/* Out of the flow entirely: the port lays absolute boxes out
		 * in flow, so visibility:hidden would still let the label
		 * reserve its width. */
		add = ";display:none";
	} else if (cp_block_is_not_sr_only(body, blen)) {
		/* ...which the author's own un-hide rule cannot undo, since
		 * it never had to name `display`. Hand the element back to
		 * the UA sheet. */
		add = ";display:revert";
	} else if (cp_block_is_hidden(body, blen)) {
		add = ";visibility:hidden";
	} else if (cp_block_is_entry_animation(body, blen)) {
		/* Appended, not substituted: a later declaration of the same
		 * property wins at equal specificity, so the block's own
		 * `opacity: 0` need not be found. */
		add = ";opacity:1";
	} else if (cp_rule_is_hover_hidden(out->data + fr->sel_out,
			fr->body_out - 1 - fr->sel_out, body, blen)) {
		/* display:none, not visibility:hidden: the hidden twin must
		 * leave the flow, or it still reserves a slot beside the
		 * label. */
		add = ";display:none";
	}

	if (add == NULL)
		return 0;
	if (cp_buf_add(out, add, strlen(add)) != 0)
		return -1;
	*changed = 1;
	return 0;
}

static const struct cp_rewriter cp_rw_postvar[CP_RW_COUNT] = {
	{ NSCSS_SCAN_INVERT,    "fF-bB",  cp_try_invert,    1 },
	{ NSCSS_SCAN_GRADIENT,  "lLrR",   cp_try_gradient,  0 },
	/* deliberately lower case only, as the standalone pass is */
	{ NSCSS_SCAN_LOGICAL,   "p",      cp_try_logical,   1 },
	{ NSCSS_SCAN_INSET,     "iI",     cp_try_inset,     1 },
	{ NSCSS_SCAN_INTRINSIC, "mM",     cp_try_intrinsic, 1 }
};

/* exported interface documented in css/customprops.h */
char *nscss_rewrite_decls(const char *src, size_t len, unsigned int scan,
		size_t *out_len)
{
	struct cp_fuse_spec spec;
	unsigned int r;

	if (src == NULL || len == 0 || len > CP_MAX_SRC)
		return NULL;

	spec.rw = cp_rw_postvar;
	spec.nrw = CP_RW_COUNT;
	spec.armed = 0;
	spec.on_open = NULL;
	spec.open_wants = NULL;
	spec.on_close = NULL;

	for (r = 0; r != CP_RW_COUNT; r++) {
		if ((scan & cp_rw_postvar[r].flag) != 0)
			spec.armed |= 1u << r;
	}

	/* The block rewrite keeps its own fast reject: it is the one with a
	 * side effect (the hover-reveal set) to set up. */
	if ((scan & NSCSS_SCAN_HIDDEN) != 0 &&
	    (cp_memstr_ci(src, len, "scale", 5) != NULL ||
	     cp_memstr_ci(src, len, "fixed", 5) != NULL ||
	     cp_memstr_ci(src, len, "clip", 4) != NULL ||
	     cp_memstr_ci(src, len, "opacity", 7) != NULL)) {
		cp_collect_hover_reveals(src, len, &g_hover_reveal);
		spec.on_close = cp_close_hidden;
	}

	if (spec.armed == 0 && spec.on_close == NULL)
		return NULL;

	return cp_fuse_walk(src, len, &spec, out_len);
}


/* ---- SVG presentation properties the cascade never sees ------------------
 *
 * libcss implements a few of the SVG properties -- fill, stroke, their
 * opacities, fill-rule -- and none of the stroke geometry. The missing ones
 * are not dead weight here: an inline <svg> is serialised back out of the DOM
 * and decoded by libsvgtiny (html/svg_inline.c), and svgtiny reads each of
 * these straight out of the element's own `style` attribute. A declaration
 * that reaches that attribute reaches the picture, with no cascade involved
 * anywhere.
 *
 * So the CSSOM gate has to accept them, or a script cannot write one at all.
 * apple.com sizes the progress ring on every inline-video card with
 *
 *   circle.style.strokeDasharray = Math.ceil(circle.getTotalLength());
 *
 * -- the gate asked libcss, libcss had never heard of stroke-dasharray, and
 * the declaration was dropped. The ring painted as a solid circle with no
 * progress in it (2026-09-10).
 *
 * The grammar below is svgtiny's rather than SVG's, because this gate is what
 * a page feature-tests against: it must answer yes exactly when the renderer
 * can act on the value. That is also why the CSS-wide keywords are refused --
 * svgtiny has no cascade to take `inherit` or `initial` from, and its length
 * parser answers 0 for both, so accepting one would replace a stroke with
 * nothing at all. Dropping the declaration instead leaves the presentation
 * attribute in place, which is what the author's markup already said.
 */

/* Longest declaration value carried into a custom property. A dash pattern
 * is the only one of the five that is a list at all, and svgtiny keeps
 * SVGTINY_MAX_DASHES of it; anything longer than this is not a stroke
 * anybody meant. */
#define CP_SVG_VALUE_MAX 128

enum cp_svg_grammar {
	CP_SVG_LENGTH,		/**< <length> | <percentage> | <number> */
	CP_SVG_DASHARRAY,	/**< none | a list of those */
	CP_SVG_LINECAP,		/**< butt | round | square */
	CP_SVG_LINEJOIN		/**< miter | round | bevel */
};

static const struct {
	const char *name;
	enum cp_svg_grammar grammar;
	const char *carrier;	/* what a stylesheet declaration becomes */
} cp_svg_props[] = {
	{ "stroke-width",	CP_SVG_LENGTH,	  "--ns-stroke-width" },
	{ "stroke-dasharray",	CP_SVG_DASHARRAY, "--ns-stroke-dasharray" },
	{ "stroke-dashoffset",	CP_SVG_LENGTH,	  "--ns-stroke-dashoffset" },
	{ "stroke-linecap",	CP_SVG_LINECAP,	  "--ns-stroke-linecap" },
	{ "stroke-linejoin",	CP_SVG_LINEJOIN,  "--ns-stroke-linejoin" }
};

static bool cp_svg_space(char c)
{
	return c == ' ' || c == '\t' || c == '\r' || c == '\n' ||
	       c == '\f';
}

/**
 * Step over one number with an optional unit, in the units svgtiny converts.
 *
 * Anything else -- an exponent, an unknown unit -- is left for the caller to
 * reject: _svgtiny_parse_length() hands out 0 for those, and a stroke of
 * width 0 is an invisible one.
 */
static bool cp_svg_length(const char *v, size_t len, size_t *pos)
{
	static const char *units[] = { "%", "px", "pt", "pc", "mm", "cm",
				       "in", "em", "ex", "rem" };
	size_t i = *pos, u;
	bool digits = false;

	if (i < len && (v[i] == '+' || v[i] == '-'))
		i++;
	while (i < len && v[i] >= '0' && v[i] <= '9') {
		i++;
		digits = true;
	}
	if (i < len && v[i] == '.') {
		i++;
		while (i < len && v[i] >= '0' && v[i] <= '9') {
			i++;
			digits = true;
		}
	}
	if (digits == false)
		return false;

	for (u = 0; u < sizeof(units) / sizeof(units[0]); u++) {
		size_t n = strlen(units[u]);

		if (i + n <= len && strncasecmp(v + i, units[u], n) == 0) {
			i += n;
			break;
		}
	}

	*pos = i;
	return true;
}

/** Is the rest of the value nothing but whitespace? */
static bool cp_svg_end(const char *v, size_t pos, size_t len)
{
	while (pos < len && cp_svg_space(v[pos]))
		pos++;

	return pos >= len;
}

/** Is the value, from \a pos on, exactly this keyword? */
static bool cp_svg_keyword(const char *v, size_t pos, size_t len,
		const char *word)
{
	size_t n = strlen(word);

	return pos + n <= len && strncasecmp(v + pos, word, n) == 0 &&
	       cp_svg_end(v, pos + n, len);
}

/** Length of the value with any `!important` suffix and padding removed. */
static size_t cp_svg_unimportant(const char *v, size_t len)
{
	size_t n = len;

	while (n > 0 && cp_svg_space(v[n - 1]))
		n--;
	if (n >= 9 && strncasecmp(v + n - 9, "important", 9) == 0) {
		size_t m = n - 9;

		while (m > 0 && cp_svg_space(v[m - 1]))
			m--;
		if (m > 0 && v[m - 1] == '!') {
			m--;
			while (m > 0 && cp_svg_space(v[m - 1]))
				m--;
			return m;
		}
	}

	return n;
}

static bool cp_svg_value_ok(enum cp_svg_grammar grammar, const char *v)
{
	/* `!important` is carried in the value text here (see
	 * kos_decl_unimportant in CSSStyleDeclaration.bnd) and is legal on
	 * any declaration; the grammar question is about what precedes it. */
	size_t len = cp_svg_unimportant(v, strlen(v));
	size_t i = 0;
	bool item = false;

	while (i < len && cp_svg_space(v[i]))
		i++;
	if (i >= len)
		return false;

	switch (grammar) {
	case CP_SVG_LINECAP:
		return cp_svg_keyword(v, i, len, "butt") ||
		       cp_svg_keyword(v, i, len, "round") ||
		       cp_svg_keyword(v, i, len, "square");

	case CP_SVG_LINEJOIN:
		return cp_svg_keyword(v, i, len, "miter") ||
		       cp_svg_keyword(v, i, len, "round") ||
		       cp_svg_keyword(v, i, len, "bevel");

	case CP_SVG_LENGTH:
		return cp_svg_length(v, len, &i) && cp_svg_end(v, i, len);

	case CP_SVG_DASHARRAY:
		if (cp_svg_keyword(v, i, len, "none"))
			return true;
		/* Whitespace and/or a single comma between the entries. */
		while (i < len) {
			if (cp_svg_length(v, len, &i) == false)
				return false;
			item = true;
			while (i < len && cp_svg_space(v[i]))
				i++;
			if (i < len && v[i] == ',') {
				i++;
				while (i < len && cp_svg_space(v[i]))
					i++;
				/* A trailing comma ends the list at
				 * nothing, which is not a list. */
				if (i >= len)
					return false;
			}
		}
		return item;
	}

	return false;
}

/* ---- what the SVG renderer will act on, for the CSSOM entry points ------- */

uint32_t nscss_svg_presentation_count(void)
{
	return (uint32_t) (sizeof(cp_svg_props) / sizeof(cp_svg_props[0]));
}

const char *nscss_svg_presentation_name(uint32_t idx)
{
	if (idx >= nscss_svg_presentation_count())
		return NULL;

	return cp_svg_props[idx].name;
}

const char *nscss_svg_carrier_name(uint32_t idx)
{
	if (idx >= nscss_svg_presentation_count())
		return NULL;

	return cp_svg_props[idx].carrier;
}

/* Set the first time a sheet in this process really carries one. Reading the
 * five carriers costs an intern and a hash lookup per SVG element per
 * serialisation, on a path that already showed up in a profile (see
 * svg_paint_of), and the overwhelming majority of pages never style an SVG
 * stroke from a sheet at all. One-way: a page that used one leaves the reads
 * armed for the rest of the session, which costs those pages nothing they
 * were not already paying. */
static int cp_svg_carrier_minted;

bool nscss_svg_carrier_minted(void)
{
	return cp_svg_carrier_minted != 0;
}

bool nscss_svg_presentation_supports(const char *name, const char *value)
{
	uint32_t i;

	if (name == NULL || value == NULL)
		return false;

	for (i = 0; i < nscss_svg_presentation_count(); i++) {
		if (strcasecmp(name, cp_svg_props[i].name) == 0)
			return cp_svg_value_ok(cp_svg_props[i].grammar, value);
	}

	return false;
}

/* ==== and one walk instead of the five before var() ======================= */

/* Same idea one stage earlier. These five ran between the media pruning and
 * var() resolution, each over the whole sheet:
 *
 *   color-scheme          -> a --ns-color-scheme custom property
 *   grid-template-*:subgrid -> a --ns-subgrid-* carrier
 *   :any-link / :focus-visible -> selectors libcss parses
 *   Selectors 4 :is()/:where()/complex :not() -> level 3
 *   ::before/::after aspect spacers -> aspect-ratio on the base element
 *
 * The first three are local to an offset, as the post-var seven are. The last
 * two are not: the selector fixer reads a whole selector, and the aspect
 * rewrite reads a selector AND its block. Those two run as brace observers
 * over the OUTPUT, which is what makes the fusion exact -- the selector fixer
 * sees the :any-link the third rewrite already removed, and the aspect
 * rewrite sees the selector the fixer already expanded, exactly as running
 * them in sequence gives.
 *
 * The aspect rewrite is length-preserving (it blanks the pseudo tokens and
 * overwrites the block body with spaces), so it can do its edit in place in
 * the output buffer without moving anything recorded before it. */

enum {
	CP_RWB_COLOR_SCHEME = 0,
	CP_RWB_SUBGRID,
	CP_RWB_SVGSTROKE,
	CP_RWB_MODERN_SEL,
	CP_RWB_TEXT_FILL,
	CP_RWB_TEXT_SHADOW,
	CP_RWB_ATPROP,
	CP_RWB_COUNT
};

/* Defined with the other helpers, below. */
static const char *cp_scheme_of(const char *s, size_t len);
/* These two live beside the standalone passes they duplicate, further down:
 * the text-fill rename and the @property fallback both need the state and the
 * helpers those passes already carry. */
static size_t cp_try_text_fill(struct cp_fuse *f, size_t i, struct cp_buf *rep,
		size_t *back, size_t *skip);
static size_t cp_try_text_shadow(struct cp_fuse *f, size_t i,
		struct cp_buf *rep, size_t *back, size_t *skip);
static size_t cp_try_atprop(struct cp_fuse *f, size_t i, struct cp_buf *rep,
		size_t *back, size_t *skip);
static int cp_atprop_any(void);
static const char *cp_as_find_pseudo(const char *s, size_t n, size_t *plen);
static int cp_as_block_is_spacer(const char *b, size_t n, char *pad_out,
		size_t cap);
static int cp_as_overridden(const char *sheet, size_t sheet_len,
		const char *sel, size_t sn);
static void cp_as_forget(void);

/* ---- color-scheme -> --ns-color-scheme ----------------------------------- */

static size_t cp_try_color_scheme(struct cp_fuse *f, size_t i,
		struct cp_buf *rep, size_t *back, size_t *skip)
{
	const char *src = f->src;
	size_t len = f->len;
	char ch = src[i];
	size_t k, vs, ve;
	const char *scheme;

	(void) back;
	(void) skip;

	/* A property name, not `prefers-color-scheme` in an @media prelude and
	 * not the tail of some longer identifier. */
	if ((ch != 'c' && ch != 'C') || i + 12 > len ||
	    strncasecmp(src + i, "color-scheme", 12) != 0 ||
	    (i != 0 && (gc_isident(src[i - 1]) || src[i - 1] == '-')) ||
	    (i + 12 != len && gc_isident(src[i + 12])))
		return 0;

	k = i + 12;
	while (k < len && gc_isspace(src[k]))
		k++;
	if (k >= len || src[k] != ':')
		return 0;

	vs = k + 1;
	for (ve = vs; ve < len && src[ve] != ';' && src[ve] != '}'; ve++)
		;
	scheme = cp_scheme_of(src + vs, ve - vs);

	if (cp_buf_add(rep, src + i, ve - i) != 0 ||
	    cp_buf_add(rep, ";--ns-color-scheme:", 19) != 0 ||
	    cp_buf_add(rep, scheme, strlen(scheme)) != 0)
		return 0;
	return ve;
}

/* ---- grid-template-*: subgrid -------------------------------------------- */

static size_t cp_try_subgrid(struct cp_fuse *f, size_t i, struct cp_buf *rep,
		size_t *back, size_t *skip)
{
	const char *src = f->src;
	size_t len = f->len;
	char ch = src[i];
	const char *axis = NULL;
	size_t nlen = 0, k, vs, ve, t, u;

	(void) back;
	(void) skip;

	/* `grid-template-columns` / `grid-template-rows` as a property name,
	 * not the tail of a longer identifier. */
	if ((ch != 'g' && ch != 'G') || i + 21 > len ||
	    strncasecmp(src + i, "grid-template-", 14) != 0 ||
	    (i != 0 && (gc_isident(src[i - 1]) || src[i - 1] == '-')))
		return 0;

	if (i + 21 <= len && strncasecmp(src + i + 14, "columns", 7) == 0 &&
			(i + 21 == len || !gc_isident(src[i + 21]))) {
		axis = "cols";
		nlen = 21;
	} else if (i + 18 <= len && strncasecmp(src + i + 14, "rows", 4) == 0 &&
			(i + 18 == len || !gc_isident(src[i + 18]))) {
		axis = "rows";
		nlen = 18;
	}
	if (axis == NULL)
		return 0;

	k = i + nlen;
	while (k < len && gc_isspace(src[k]))
		k++;
	if (k >= len || src[k] != ':')
		return 0;

	vs = k + 1;
	for (ve = vs; ve < len && src[ve] != ';' && src[ve] != '}'; ve++)
		;
	/* The whole value must be the single keyword: `subgrid [line-names]`
	 * is not handled, and neither is a track list that merely mentions
	 * it. */
	t = vs;
	while (t < len && gc_isspace(src[t]))
		t++;
	if (ve < t + 7 || strncasecmp(src + t, "subgrid", 7) != 0)
		return 0;
	u = t + 7;
	while (u < ve && gc_isspace(src[u]))
		u++;
	if (u != ve)
		return 0;

	if (cp_buf_add(rep, src + i, ve - i) != 0 ||
	    cp_buf_add(rep, ";--ns-subgrid-", 14) != 0 ||
	    cp_buf_add(rep, axis, 4) != 0 ||
	    cp_buf_add(rep, ":1", 2) != 0)
		return 0;
	return ve;
}

/* ---- stroke geometry -> a --ns-stroke-* carrier -------------------------- */

/*
 * The other half of the SVG stroke story. Through `element.style` and through
 * a presentation attribute these five reach libsvgtiny already (the style
 * attribute is serialised into the picture verbatim); through a STYLESHEET
 * they reached nothing at all, because libcss has no such properties and
 * drops the declarations while parsing.
 *
 * So they are carried the way `grid-template-rows: subgrid` is: the
 * declaration is kept (harmless, libcss ignores it) and a custom property
 * naming the same value is appended beside it. Custom properties inherit,
 * which is what all five do in SVG anyway, and svg_inline.c reads them off
 * the computed style when it serialises the subtree -- see svg_stroke_read().
 *
 * apple.com styles its inline-video progress ring entirely from the sheet
 * (`.play-progress-circle { stroke-width: 6px; stroke-linecap: round }`), so
 * without this the ring drew at the SVG initial width of 1px whatever else
 * was fixed (2026-09-10).
 *
 * Only values nscss_svg_presentation_supports() accepts are carried: a value
 * the renderer cannot act on would be emitted into the picture as a
 * presentation attribute and read there as 0, which is a stroke that has
 * disappeared rather than one that kept the value it had.
 */
static size_t cp_try_svg_stroke(struct cp_fuse *f, size_t i, struct cp_buf *rep,
		size_t *back, size_t *skip)
{
	const char *src = f->src;
	size_t len = f->len;
	char ch = src[i];
	uint32_t count = nscss_svg_presentation_count();
	uint32_t p, found = count;
	size_t nlen = 0, k, vs, ve, vlen;
	char value[CP_SVG_VALUE_MAX];
	const char *carrier;

	(void) back;
	(void) skip;

	/* An at-rule prelude is not a declaration list: `@supports
	 * (stroke-width: 6px)` asks a question, and a carrier spliced into it
	 * would invalidate the query and drop every rule inside. */
	if (f->in_prelude)
		return 0;
	if ((ch != 's' && ch != 'S') || i + 7 > len ||
	    strncasecmp(src + i, "stroke-", 7) != 0 ||
	    (i != 0 && (gc_isident(src[i - 1]) || src[i - 1] == '-')))
		return 0;

	for (p = 0; p != count; p++) {
		const char *name = nscss_svg_presentation_name(p);
		size_t n = strlen(name);

		if (i + n <= len && strncasecmp(src + i, name, n) == 0 &&
				(i + n == len || !gc_isident(src[i + n]))) {
			found = p;
			nlen = n;
			break;
		}
	}
	if (found == count)
		return 0;

	k = i + nlen;
	while (k < len && gc_isspace(src[k]))
		k++;
	if (k >= len || src[k] != ':')
		return 0;

	vs = k + 1;
	for (ve = vs; ve < len && src[ve] != ';' && src[ve] != '}'; ve++)
		;
	if (ve - vs >= sizeof(value))
		return 0;
	memcpy(value, src + vs, ve - vs);
	value[ve - vs] = '\0';
	if (nscss_svg_presentation_supports(nscss_svg_presentation_name(found),
			value) == false)
		return 0;

	/* `!important` belongs to the carrier as much as to the declaration
	 * it stands in for, but not inside its VALUE: what is read back is
	 * handed to the SVG renderer as a plain attribute. */
	vlen = cp_svg_unimportant(value, strlen(value));
	carrier = nscss_svg_carrier_name(found);

	if (cp_buf_add(rep, src + i, ve - i) != 0 ||
	    cp_buf_add(rep, ";", 1) != 0 ||
	    cp_buf_add(rep, carrier, strlen(carrier)) != 0 ||
	    cp_buf_add(rep, ":", 1) != 0 ||
	    cp_buf_add(rep, value, vlen) != 0)
		return 0;
	if (vlen != strlen(value) &&
	    cp_buf_add(rep, " !important", 11) != 0)
		return 0;

	cp_svg_carrier_minted = 1;
	return ve;
}

/* ---- :any-link / :focus-visible: RETIRED --------------------------------- */

/* The fused twin of nscss_rewrite_modern_selectors(); see the comment there
 * for why both now decline every sheet. Kept so the two walks stay in step
 * and fusetest keeps comparing them. */
static size_t cp_try_modern_sel(struct cp_fuse *f, size_t i,
		struct cp_buf *rep, size_t *back, size_t *skip)
{
	(void) f;
	(void) i;
	(void) rep;
	(void) back;
	(void) skip;

	return 0;
}

/* ---- Selectors 4 -> 3, as the opening-brace observer --------------------- */

/* Only a selector carrying one of the pseudo-classes the fixer acts on can
 * come back changed; for the rest, cp_sel_fix_list() is pure malloc churn --
 * split, expand, compare, free -- per rule over the whole sheet (discord.com:
 * 29ms for zero rewrites). Read off the source: the one rewrite that runs
 * before this can only remove :any-link/:focus-visible, never mint or destroy
 * one of these. */
static int cp_selcompat_wants(const char *src, size_t seg, size_t i)
{
	size_t p = seg, sl;

	while (p < i && isspace((unsigned char) src[p]))
		p++;
	sl = i - p;
	if (sl == 0)
		return 0;

	return cp_memstr(src + p, sl, ":not(", 5) != NULL ||
	       cp_memstr(src + p, sl, ":is(", 4) != NULL ||
	       cp_memstr(src + p, sl, ":where(", 7) != NULL ||
	       cp_memstr(src + p, sl, ":has(", 5) != NULL ||
	       cp_memstr(src + p, sl, ":matches(", 9) != NULL;
}

static int cp_open_selcompat(struct cp_fuse *f, size_t i, struct cp_buf *out,
		size_t sel_out, int *changed)
{
	const char *sel = out->data + sel_out;
	size_t total = out->len - sel_out;
	size_t poff = 0, nl = 0;
	char *fixed;

	while (poff < total && isspace((unsigned char) sel[poff]))
		poff++;
	if (poff == total)
		return 0;

	/* :has() guards may only be dropped when the block is column-layout
	 * plumbing; peek at it (cheap: only when the selector says :has). The
	 * body is still untouched source at this point -- nothing in this
	 * walk has reached past the brace yet. */
	g_selhas_block_safe = 0;
	if (cp_memstr(sel + poff, total - poff, ":has(", 5) != NULL) {
		size_t be = cp_find_matching_brace(f->src, f->len, i);

		if (be > f->len)
			be = f->len;
		g_selhas_block_safe = cp_block_column_safe(f->src + i + 1,
				be - (i + 1));
	}

	fixed = cp_sel_fix_list(sel + poff, total - poff, &nl);
	if (fixed == NULL)
		return 0;		/* already level 3 */

	/* `sel` dies here: the append may move the buffer. */
	out->len = sel_out + poff;
	if (cp_buf_add(out, fixed, nl) != 0) {
		free(fixed);
		return -1;
	}
	free(fixed);
	*changed = 1;
	return 0;
}

/* ---- aspect spacers, as the closing-brace observer ----------------------- */

static int cp_close_aspect(struct cp_fuse *f, size_t i, struct cp_buf *out,
		const struct cp_fuse_block *fr, int *changed)
{
	char *sel = out->data + fr->sel_out;
	size_t sn = fr->body_out - 1 - fr->sel_out;	/* without the '{' */
	char *body = out->data + fr->body_out;
	size_t blen = out->len - fr->body_out;
	size_t part = 0, k, plen, padlen;
	int all_have = (sn > 0), any = 0;
	char pad[64];
	char *p;

	(void) i;

	/* every comma-separated selector must carry the pseudo */
	for (k = 0; k <= sn; k++) {
		if (k == sn || sel[k] == ',') {
			if (k > part && cp_as_find_pseudo(sel + part, k - part,
					&plen) != NULL)
				any = 1;
			else
				all_have = 0;
			part = k + 1;
		}
	}
	if (!all_have || !any)
		return 0;

	if (!cp_as_block_is_spacer(body, blen, pad, sizeof(pad)))
		return 0;

	/* Not when another rule takes this pseudo out of flow: there the
	 * padding sizes nothing and the generated box gets it right. */
	if (cp_as_overridden(f->src, f->len, sel, sn))
		return 0;
	padlen = strlen(pad);
	if (padlen > blen)
		return 0;		/* cannot happen: a spacer is longer */

	/* blank all pseudo tokens in the selector group */
	while ((p = (char *) cp_as_find_pseudo(sel, sn, &plen)) != NULL) {
		/* include a preceding ':' of '::before' */
		if (p > sel && p[-1] == ':') {
			p--;
			plen++;
		}
		memset(p, ' ', plen);
	}
	/* replace block content with just the padding declaration */
	memset(body, ' ', blen);
	memcpy(body, pad, padlen);
	*changed = 1;
	return 0;
}

/* ---- ::-webkit-scrollbar { display:none } -> scrollbar-width:none --------
 *
 * The WebKit way to hide a scrollbar is a rule on the pseudo-element, which
 * libcss accepts and never matches. Google's tab scroller (translate.google
 * target-language tabs) sets `overflow-x:scroll` and hides the bar that way,
 * so a dead bar appeared under the tabs. Rewrite the whole rule onto the
 * originating element: `.x::-webkit-scrollbar{display:none}` becomes
 * `.x{scrollbar-width:none}`. Only when every selector in the group ends in
 * the bare pseudo and the block hides it: display:none, or a zero
 * width/height with no non-zero one. */

static const char cp_wks_pseudo[] = "::-webkit-scrollbar";
#define CP_WKS_LEN (sizeof(cp_wks_pseudo) - 1)

/* Offset of the pseudo ending the selector part [s, s+n), or (size_t)-1. */
static size_t cp_wks_tail(const char *s, size_t n)
{
	while (n > 0 && gc_isspace(s[n - 1]))
		n--;
	if (n < CP_WKS_LEN ||
	    strncasecmp(s + n - CP_WKS_LEN, cp_wks_pseudo, CP_WKS_LEN) != 0)
		return (size_t) -1;
	return n - CP_WKS_LEN;
}

static int cp_wks_zero(const char *v, size_t n)
{
	size_t k = 0;

	while (k < n && (v[k] == '0' || v[k] == '.'))
		k++;
	if (k == 0)
		return 0;
	while (k < n && isalpha((unsigned char) v[k]))
		k++;
	return k == n;
}

static int cp_wks_block_hides(const char *b, size_t n)
{
	size_t k = 0;
	int zero = 0, nonzero = 0, none = 0;

	while (k < n) {
		size_t ns, ne, vs, ve;

		while (k < n && (gc_isspace(b[k]) || b[k] == ';'))
			k++;
		ns = k;
		while (k < n && b[k] != ':' && b[k] != ';')
			k++;
		if (k >= n || b[k] != ':')
			continue;
		ne = k;
		while (ne > ns && gc_isspace(b[ne - 1]))
			ne--;
		vs = ++k;
		while (k < n && b[k] != ';')
			k++;
		ve = k;
		while (vs < ve && gc_isspace(b[vs]))
			vs++;
		while (ve > vs && gc_isspace(b[ve - 1]))
			ve--;
		if (ve - vs > 10 &&
		    strncasecmp(b + ve - 10, "!important", 10) == 0) {
			ve -= 10;
			while (ve > vs && gc_isspace(b[ve - 1]))
				ve--;
		}

		if (ne - ns == 7 && strncasecmp(b + ns, "display", 7) == 0) {
			if (ve - vs == 4 && strncasecmp(b + vs, "none", 4) == 0)
				none = 1;
		} else if ((ne - ns == 5 &&
			    strncasecmp(b + ns, "width", 5) == 0) ||
			   (ne - ns == 6 &&
			    strncasecmp(b + ns, "height", 6) == 0)) {
			if (cp_wks_zero(b + vs, ve - vs))
				zero = 1;
			else
				nonzero = 1;
		}
	}
	return none || (zero && !nonzero);
}

static int cp_close_wkscrollbar(struct cp_fuse *f, size_t i,
		struct cp_buf *out, const struct cp_fuse_block *fr,
		int *changed)
{
	static const char decl[] = "scrollbar-width:none";
	char *sel = out->data + fr->sel_out;
	size_t sn = fr->body_out - 1 - fr->sel_out;	/* without the '{' */
	size_t part = 0, k, at;

	(void) f;
	(void) i;

	if (fr->nested || sn == 0 ||
	    !cp_wks_block_hides(out->data + fr->body_out,
			out->len - fr->body_out))
		return 0;

	for (k = 0; k <= sn; k++) {
		if (k == sn || sel[k] == ',') {
			if (cp_wks_tail(sel + part, k - part) == (size_t) -1)
				return 0;
			part = k + 1;
		}
	}

	/* Blank each pseudo; one standing alone means `*`. */
	for (part = 0, k = 0; k <= sn; k++) {
		if (k == sn || sel[k] == ',') {
			at = part + cp_wks_tail(sel + part, k - part);
			memset(sel + at, ' ', CP_WKS_LEN);
			if (at == part || gc_isspace(sel[at - 1]) ||
			    sel[at - 1] == '>' || sel[at - 1] == '+' ||
			    sel[at - 1] == '~' || sel[at - 1] == '/')
				sel[at] = '*';
			part = k + 1;
		}
	}

	out->len = fr->body_out;
	if (cp_buf_add(out, decl, sizeof(decl) - 1) != 0)
		return -1;
	*changed = 1;
	return 0;
}

static int g_close_aspect, g_close_wks;

static int cp_close_prevar(struct cp_fuse *f, size_t i, struct cp_buf *out,
		const struct cp_fuse_block *fr, int *changed)
{
	if (g_close_wks && cp_close_wkscrollbar(f, i, out, fr, changed) != 0)
		return -1;
	if (g_close_aspect)
		return cp_close_aspect(f, i, out, fr, changed);
	return 0;
}

static const struct cp_rewriter cp_rw_prevar[CP_RWB_COUNT] = {
	{ NSCSS_SCAN_COLOR_SCHEME, "cC",  cp_try_color_scheme, 1 },
	{ NSCSS_SCAN_SUBGRID,      "gG",  cp_try_subgrid,      1 },
	{ NSCSS_SCAN_SVGSTROKE,    "sS",  cp_try_svg_stroke,   1 },
	{ NSCSS_SCAN_MODERN_SEL,   ":",   cp_try_modern_sel,   0 },
	{ NSCSS_SCAN_TEXTFILL,     "-tT", cp_try_text_fill,    1 },
	{ NSCSS_SCAN_TEXTSHADOW,   "tT",  cp_try_text_shadow,  1 },
	/* Armed by hand below: the flag is not enough, the registry has to
	 * have something in it. */
	{ 0,                       "vV",  cp_try_atprop,       0 }
};

/* exported interface documented in css/customprops.h */
char *nscss_rewrite_prevar(const char *src, size_t len, unsigned int scan,
		size_t *out_len)
{
	struct cp_fuse_spec spec;
	unsigned int r;

	if (src == NULL || len == 0 || len > CP_MAX_SRC)
		return NULL;

	spec.rw = cp_rw_prevar;
	spec.nrw = CP_RWB_COUNT;
	spec.armed = 0;
	spec.on_open = NULL;
	spec.open_wants = NULL;
	spec.on_close = NULL;

	for (r = 0; r != CP_RWB_COUNT; r++) {
		if ((scan & cp_rw_prevar[r].flag) != 0)
			spec.armed |= 1u << r;
	}

	/* @property is two halves that cannot share a walk: the registry must
	 * be complete before the first var() is given a fallback, because
	 * Tailwind emits its `@property` blocks after every use of them. The
	 * collection stays a search over the whole text (cheap, and it reads
	 * only at-rule bodies none of the rewrites here touch); only the
	 * substitution joins the walk.
	 *
	 * The registry is document-wide, so a sheet with no @property of its
	 * own still substitutes from what earlier sheets registered -- hence
	 * the arming is on the var(), not on the at-rule. */
	if ((scan & NSCSS_SCAN_ATPROPERTY) != 0)
		nscss_atprop_collect(src, len);
	if ((scan & (NSCSS_SCAN_ATPROPERTY | NSCSS_SCAN_VAR)) != 0 &&
			cp_atprop_any())
		spec.armed |= 1u << CP_RWB_ATPROP;

	if ((scan & NSCSS_SCAN_SEL_COMPAT) != 0) {
		spec.on_open = cp_open_selcompat;
		spec.open_wants = cp_selcompat_wants;
	}
	/* NSCSS_SCAN_ASPECT is already the conjunction the standalone pass
	 * tests for (a `content` and a `padding-top`/`-bottom`). */
	g_close_aspect = (scan & NSCSS_SCAN_ASPECT) != 0;
	g_close_wks = (scan & NSCSS_SCAN_WKSCROLLBAR) != 0;
	if (g_close_aspect)
		cp_as_forget();
	if (g_close_aspect || g_close_wks)
		spec.on_close = cp_close_prevar;

	if (spec.armed == 0 && spec.on_open == NULL && spec.on_close == NULL)
		return NULL;

	return cp_fuse_walk(src, len, &spec, out_len);
}


/* ---- ::before/::after aspect-ratio spacer hack ----------------------------
 *
 * The classic pre-aspect-ratio way to give a box a fixed aspect is an empty
 * generated-content spacer:
 *
 *     .thumb:before { display:block; content:""; width:100%; padding-top:75%; }
 *     .thumb        { position:relative; overflow:hidden; }
 *     .thumb > .img-layer { position:absolute; top:0;left:0;right:0;bottom:0; }
 *
 * (OLX listing-card photos, and countless other sites.) NetSurf implements no
 * generated content at all, so the spacer never exists, the container
 * collapses to 0px and the absolutely positioned image layer inside it becomes
 * invisible -- listing photos simply don't render.
 *
 * The spacer's percentage resolves against ITS containing block, which is the
 * container itself -- so moving the padding onto the container is only
 * equivalent when the container spans its own containing block. It usually
 * does not: seznam.cz's article thumbs are `width:32.9%` floats in a 505px
 * column, and `padding-top:56.25%` moved onto them resolved against the
 * column, making every thumb three times too tall. `aspect-ratio` resolves
 * against the element's own width by definition, so rewrite (length-
 * preserving, in place):
 *
 *     .thumb:before { ...padding-top:75%...; }   ->   .thumb { aspect-ratio:100/75; }
 *
 * Only the exact spacer pattern is converted -- every selector in the group
 * must carry the pseudo-element, and the block must contain an EMPTY content
 * (''/""), display:block, and a percentage padding-top/padding-bottom. Rules
 * using generated content for anything visible are left alone. */

/* Case-insensitive substring check for ":before"/":after" within [s,s+n). */
static const char *cp_as_find_pseudo(const char *s, size_t n, size_t *plen)
{
	size_t i;
	for (i = 0; i + 6 <= n; i++) {
		if (s[i] != ':')
			continue;
		if (i + 7 <= n && strncasecmp(s + i, ":before", 7) == 0) {
			*plen = 7; return s + i;
		}
		if (strncasecmp(s + i, ":after", 6) == 0) {
			*plen = 6; return s + i;
		}
	}
	return NULL;
}

/* Does the declaration block [b,b+n) match the empty-spacer pattern?
 * On success writes the equivalent declaration for the base element
 * ("aspect-ratio:100/75" for a 75% spacer) into pad_out (cap bytes)
 * and returns 1. */
static int cp_as_block_is_spacer(const char *b, size_t n,
				 char *pad_out, size_t cap)
{
	size_t i = 0;
	int have_content = 0, have_display = 0;
	size_t pct_s = 0, pct_e = 0;

	while (i < n) {
		/* find start of a declaration property */
		while (i < n && (b[i] == ' ' || b[i] == '\t' || b[i] == '\n' ||
				 b[i] == '\r' || b[i] == ';'))
			i++;
		if (i >= n)
			break;
		if (b[i] == '/' && i + 1 < n && b[i + 1] == '*') {
			i = cp_skip_comment(b, n, i);
			continue;
		}
		{
			size_t ps = i;      /* property start */
			size_t ve, vs;
			/* find ':' */
			while (i < n && b[i] != ':' && b[i] != ';')
				i++;
			if (i >= n || b[i] != ':') { continue; }
			vs = ++i;
			/* find end of value (';' or end), skipping strings */
			while (i < n && b[i] != ';') {
				if (b[i] == '"' || b[i] == '\'')
					i = cp_skip_string(b, n, i);
				else
					i++;
			}
			ve = i;
			/* trim */
			while (vs < ve && (b[vs]==' '||b[vs]=='\t')) vs++;
			while (ve > vs && (b[ve-1]==' '||b[ve-1]=='\t'||
					   b[ve-1]=='\n'||b[ve-1]=='\r')) ve--;

			if (strncasecmp(b + ps, "content", 7) == 0) {
				/* empty string value only */
				if ((ve - vs == 2) &&
				    ((b[vs]=='"' && b[vs+1]=='"') ||
				     (b[vs]=='\'' && b[vs+1]=='\'')))
					have_content = 1;
				else
					return 0;   /* visible content: bail */
			} else if (strncasecmp(b + ps, "display", 7) == 0) {
				if (strncasecmp(b + vs, "block", 5) == 0)
					have_display = 1;
			} else if (strncasecmp(b + ps, "padding-top", 11) == 0 ||
				   strncasecmp(b + ps, "padding-bottom", 14) == 0) {
				/* value must be a bare percentage */
				size_t k = vs;
				while (k < ve && (isdigit((unsigned char)b[k]) ||
						  b[k]=='.'))
					k++;
				if (k > vs && k < ve && b[k] == '%' && k + 1 == ve) {
					pct_s = vs; pct_e = k;
				}
			}
		}
	}

	if (!have_content || !have_display || pct_e == 0)
		return 0;
	/* A percentage spacer sets height = pct% of the element's OWN width
	 * (the ::before's containing block), which is aspect-ratio:100/pct on
	 * the element. A degenerate 100/0 parses as `auto`, so 0% is safe. */
	if (sizeof("aspect-ratio:100/") + (pct_e - pct_s) > cap)
		return 0;
	memcpy(pad_out, "aspect-ratio:100/", 17);
	memcpy(pad_out + 17, b + pct_s, pct_e - pct_s);
	pad_out[17 + (pct_e - pct_s)] = '\0';
	return 1;
}

/* ---- spacers a later rule takes OUT OF FLOW ------------------------------
 *
 * Hoisting the spacer's percentage onto the base element is only equivalent
 * while the pseudo element stays IN FLOW. A sheet may declare the ratio
 * generically and then re-declare the SAME pseudo as an absolutely positioned
 * overlay for one variant; there the padding sizes nothing and the element is
 * back to being sized by its own content. CNN's home page does both to one
 * class:
 *
 *   .container__item-media .image__container:after
 *       { content:""; padding-bottom:56.25%; display:block }
 *   .container_vertical-shelf-carousel__item .container__item-media
 *       .image__container:after
 *       { content:""; background:linear-gradient(...); width:100%;
 *         height:100%; position:absolute; top:0; left:0 }
 *
 * The first sizes an ordinary 16:9 card, whose <img> is `position:absolute`
 * over it. The second is the scrim behind a "CNN Shorts" caption, and there
 * the <img> is `position:relative` and gives the 9:16 card its height.
 * Hoisting 100/56.25 onto every .image__container pinned the Shorts images to
 * a third of their card: the caption and the duration badge fell off the
 * bottom of the scrim onto the page, and the caption is white.
 *
 * NetSurf generates ::before/::after boxes for real now -- the scrim above is
 * one -- so the cascade gets both variants right by itself. The hoist just
 * has to stand aside for a spacer whose pseudo some other rule in the sheet
 * positions absolutely. Two cheap walks collect that up front: one for the
 * base-element keys of the sheet's spacers, one for the keys among them that
 * something takes out of flow. Neither runs unless a spacer is there to
 * convert, so a sheet without one pays nothing.
 */

#define CP_AS_KEYS	8	/* distinct spacer keys tracked per sheet */
#define CP_AS_KEYLEN	64

static char g_as_key[CP_AS_KEYS][CP_AS_KEYLEN];
static size_t g_as_keylen[CP_AS_KEYS];
static unsigned char g_as_key_oof[CP_AS_KEYS];
static unsigned g_as_keys;
static const char *g_as_src;		/* sheet the table was built from */
static size_t g_as_srclen;

/* The rightmost compound of one comma part of a selector, with the pseudo
 * element -- and anything else from the first ':' on -- cut off: the element
 * the ratio would land on. `.a .b>.c:after` -> `.c`. */
static const char *cp_as_key_of(const char *s, size_t n, size_t *klen)
{
	size_t i, start = 0, depth = 0;

	while (n > 0 && gc_isspace(s[n - 1]))
		n--;

	for (i = 0; i < n; i++) {
		char c = s[i];

		if (c == '"' || c == '\'') {
			i = cp_skip_string(s, n, i) - 1;
			continue;
		}
		if (c == '(' || c == '[') {
			depth++;
		} else if (c == ')' || c == ']') {
			if (depth > 0)
				depth--;
		} else if (depth == 0 && (gc_isspace(c) || c == '>' ||
					  c == '+' || c == '~')) {
			start = i + 1;
		}
	}
	while (start < n && gc_isspace(s[start]))
		start++;

	for (i = start; i < n && s[i] != ':'; i++)
		;

	*klen = i - start;
	return s + start;
}

/* Index of [k, k+kn) in the key table, or -1. */
static int cp_as_key_find(const char *k, size_t kn)
{
	unsigned i;

	if (kn == 0 || kn >= CP_AS_KEYLEN)
		return -1;
	for (i = 0; i < g_as_keys; i++)
		if (g_as_keylen[i] == kn &&
		    strncasecmp(g_as_key[i], k, kn) == 0)
			return (int) i;
	return -1;
}

static void cp_as_key_add(const char *k, size_t kn)
{
	if (kn == 0 || kn >= CP_AS_KEYLEN || g_as_keys >= CP_AS_KEYS)
		return;
	if (cp_as_key_find(k, kn) >= 0)
		return;
	memcpy(g_as_key[g_as_keys], k, kn);
	g_as_keylen[g_as_keys] = kn;
	g_as_key_oof[g_as_keys] = 0;
	g_as_keys++;
}

/* Does a declaration block take the box out of flow? */
static int cp_as_block_is_oof(const char *b, size_t n)
{
	size_t i;

	for (i = 0; i + 8 <= n; i++) {
		size_t j;

		if (strncasecmp(b + i, "position", 8) != 0)
			continue;
		if (i > 0 && gc_isident(b[i - 1]))
			continue;
		j = i + 8;
		while (j < n && gc_isspace(b[j]))
			j++;
		if (j >= n || b[j] != ':')
			continue;
		j++;
		while (j < n && gc_isspace(b[j]))
			j++;
		if ((n - j >= 8 && strncasecmp(b + j, "absolute", 8) == 0) ||
		    (n - j >= 5 && strncasecmp(b + j, "fixed", 5) == 0))
			return 1;
	}
	return 0;
}

/* One rule of a sheet: its selector group is [sel_start, open), its
 * declaration block [open + 1, close). */
typedef void (*cp_as_rule_fn)(const char *src, size_t sel_start,
		size_t open, size_t close);

/* Walk every rule of a sheet, descending into at-rules. */
static void cp_as_walk(const char *src, size_t len, cp_as_rule_fn fn)
{
	size_t i = 0, sel_start = 0;

	while (i < len) {
		char ch = src[i];

		if (ch == '/' && i + 1 < len && src[i + 1] == '*') {
			i = cp_skip_comment(src, len, i);
			continue;
		}
		if (ch == '"' || ch == '\'') {
			i = cp_skip_string(src, len, i);
			continue;
		}
		if (ch == '}' || ch == ';') {
			sel_start = ++i;
			continue;
		}
		if (ch == '{') {
			size_t open = i, close, sl;
			int at_rule = 0;

			for (sl = sel_start; sl < open; sl++) {
				if (src[sl] == '@') {
					at_rule = 1;
					break;
				}
				if (!gc_isspace(src[sl]))
					break;
			}
			if (at_rule) {		/* @media: step inside it */
				sel_start = ++i;
				continue;
			}

			close = cp_find_matching_brace(src, len, open);
			if (close >= len)
				break;
			fn(src, sel_start, open, close);
			i = close + 1;
			sel_start = i;
			continue;
		}
		i++;
	}
}

/* True if every comma part of [sel, sel + sn) carries a pseudo element, which
 * is what the conversion itself demands of a spacer rule. */
static int cp_as_all_pseudo(const char *sel, size_t sn)
{
	size_t part = 0, k, plen;
	int all_have = (sn > 0), any = 0;

	for (k = 0; k <= sn; k++) {
		if (k != sn && sel[k] != ',')
			continue;
		if (k > part && cp_as_find_pseudo(sel + part, k - part,
				&plen) != NULL)
			any = 1;
		else
			all_have = 0;
		part = k + 1;
	}
	return all_have && any;
}

/* Pass 1: the base-element key of every spacer rule in the sheet. */
static void cp_as_note_spacer(const char *src, size_t sel_start,
		size_t open, size_t close)
{
	const char *sel = src + sel_start;
	size_t sn = open - sel_start, part = 0, k;
	char pad[64];

	if (!cp_as_all_pseudo(sel, sn))
		return;
	if (!cp_as_block_is_spacer(src + open + 1, close - open - 1,
			pad, sizeof(pad)))
		return;

	for (k = 0; k <= sn; k++) {
		if (k != sn && sel[k] != ',')
			continue;
		if (k > part) {
			size_t kn;
			const char *key = cp_as_key_of(sel + part, k - part,
					&kn);

			cp_as_key_add(key, kn);
		}
		part = k + 1;
	}
}

/* Pass 2: which of those keys does something position absolutely? */
static void cp_as_note_oof(const char *src, size_t sel_start,
		size_t open, size_t close)
{
	const char *sel = src + sel_start;
	size_t sn = open - sel_start, part = 0, k, plen;

	if (!cp_as_block_is_oof(src + open + 1, close - open - 1))
		return;

	for (k = 0; k <= sn; k++) {
		if (k != sn && sel[k] != ',')
			continue;
		if (k > part && cp_as_find_pseudo(sel + part, k - part,
				&plen) != NULL) {
			size_t kn;
			const char *key = cp_as_key_of(sel + part, k - part,
					&kn);
			int ki = cp_as_key_find(key, kn);

			if (ki >= 0)
				g_as_key_oof[ki] = 1;
		}
		part = k + 1;
	}
}

/* Build the table for a sheet, once. */
static void cp_as_prescan(const char *src, size_t len)
{
	if (src == g_as_src && len == g_as_srclen)
		return;

	g_as_src = src;
	g_as_srclen = len;
	g_as_keys = 0;

	if (cp_memstr(src, len, "position", 8) == NULL)
		return;

	cp_as_walk(src, len, cp_as_note_spacer);
	if (g_as_keys == 0)
		return;
	cp_as_walk(src, len, cp_as_note_oof);
}

/* Forget the previous sheet, so a new one at the same address is not taken
 * for it. Called at the head of each pass that converts spacers. */
static void cp_as_forget(void)
{
	g_as_src = NULL;
	g_as_srclen = 0;
	g_as_keys = 0;
}

/* Should the spacer rule with selector group [sel, sel + sn) be left alone
 * because its pseudo is positioned out of flow elsewhere in \a sheet? */
static int cp_as_overridden(const char *sheet, size_t sheet_len,
		const char *sel, size_t sn)
{
	size_t part = 0, k;

	cp_as_prescan(sheet, sheet_len);
	if (g_as_keys == 0)
		return 0;

	for (k = 0; k <= sn; k++) {
		if (k != sn && sel[k] != ',')
			continue;
		if (k > part) {
			size_t kn;
			const char *key = cp_as_key_of(sel + part, k - part,
					&kn);
			int ki = cp_as_key_find(key, kn);

			if (ki >= 0 && g_as_key_oof[ki])
				return 1;
		}
		part = k + 1;
	}
	return 0;
}

char *nscss_rewrite_aspect_spacers(const char *src, size_t len, size_t *out_len)
{
	char *buf;
	size_t i = 0, sel_start = 0;
	int changed = 0;

	if (src == NULL || len == 0 || len > CP_MAX_SRC)
		return NULL;
	if (cp_memstr(src, len, "content", 7) == NULL)
		return NULL;
	if (cp_memstr(src, len, "padding-top", 11) == NULL &&
	    cp_memstr(src, len, "padding-bottom", 14) == NULL)
		return NULL;

	cp_as_forget();

	buf = malloc(len + 1);
	if (buf == NULL)
		return NULL;
	memcpy(buf, src, len);
	buf[len] = '\0';

	while (i < len) {
		char ch = buf[i];

		if (ch == '/' && i + 1 < len && buf[i + 1] == '*') {
			i = cp_skip_comment(buf, len, i);
			continue;
		}
		if (ch == '"' || ch == '\'') {
			i = cp_skip_string(buf, len, i);
			continue;
		}
		if (ch == '}' || ch == ';') {
			sel_start = ++i;
			continue;
		}
		if (ch == '{') {
			size_t open = i, close, sl;
			int depth = 1, at_rule = 0;

			/* at-rule (@media...): descend into it */
			for (sl = sel_start; sl < open; sl++) {
				if (buf[sl] == '@') { at_rule = 1; break; }
				if (buf[sl] != ' ' && buf[sl] != '\t' &&
				    buf[sl] != '\n' && buf[sl] != '\r')
					break;
			}
			if (at_rule) {
				sel_start = ++i;
				continue;
			}

			/* find matching '}' of this declaration block */
			close = open + 1;
			while (close < len && depth > 0) {
				char c2 = buf[close];
				if (c2 == '/' && close + 1 < len &&
				    buf[close + 1] == '*') {
					close = cp_skip_comment(buf, len, close);
					continue;
				}
				if (c2 == '"' || c2 == '\'') {
					close = cp_skip_string(buf, len, close);
					continue;
				}
				if (c2 == '{') depth++;
				else if (c2 == '}') { depth--; if (depth == 0) break; }
				close++;
			}
			if (close >= len)
				break;

			/* every comma-separated selector must carry the pseudo */
			{
				const char *sel = buf + sel_start;
				size_t sn = open - sel_start;
				size_t part = 0, k;
				int all_have = (sn > 0), any = 0;
				for (k = 0; k <= sn; k++) {
					if (k == sn || sel[k] == ',') {
						size_t plen;
						if (k > part &&
						    cp_as_find_pseudo(sel + part,
							k - part, &plen) != NULL)
							any = 1;
						else
							all_have = 0;
						part = k + 1;
					}
				}

				if (all_have && any) {
					char pad[64];
					if (cp_as_block_is_spacer(buf + open + 1,
							close - open - 1,
							pad, sizeof(pad)) &&
					    !cp_as_overridden(src, len,
							buf + sel_start,
							open - sel_start)) {
						size_t plen, padlen = strlen(pad);
						char *p;
						/* blank all pseudo tokens in the
						 * selector group */
						while ((p = (char *)cp_as_find_pseudo(
								buf + sel_start,
								open - sel_start,
								&plen)) != NULL) {
							/* include a preceding ':'
							 * of '::before' */
							if (p > buf + sel_start &&
							    p[-1] == ':') {
								p--; plen++;
							}
							memset(p, ' ', plen);
						}
						/* replace block content with just
						 * the padding declaration */
						memset(buf + open + 1, ' ',
						       close - open - 1);
						memcpy(buf + open + 1, pad, padlen);
						changed = 1;
					}
				}
			}

			i = close + 1;
			sel_start = i;
			continue;
		}
		i++;
	}

	if (!changed) {
		free(buf);
		return NULL;
	}
	*out_len = len;
	return buf;
}


/* --- shadow tree scoping -------------------------------------------------- */

/* Find the ')' matching the '(' at [s + i]. Returns n if unbalanced. */
static size_t cp_match_paren(const char *s, size_t n, size_t i)
{
	int depth = 0;

	while (i < n) {
		if (s[i] == '"' || s[i] == '\'') {
			i = cp_skip_string(s, n, i);
			continue;
		}
		if (s[i] == '/' && i + 1 < n && s[i + 1] == '*') {
			i = cp_skip_comment(s, n, i);
			continue;
		}
		if (s[i] == '(') {
			depth++;
		} else if (s[i] == ')') {
			if (--depth == 0)
				return i;
		}
		i++;
	}

	return n;
}


/* Emit one selector, scoped. See nscss_scope_shadow_sheet(). */
static int cp_scope_one(struct cp_buf *out, const char *s, size_t n)
{
	size_t i = 0;

	/* Leading comments are copied out before the scope rather than left
	 * between it and the selector: harmless either way (a comment is
	 * whitespace to the tokeniser), but it keeps the rewritten sheet
	 * readable when one is dumped for diagnosis. */
	while (i < n) {
		if (isspace((unsigned char) s[i])) {
			i++;
			continue;
		}
		if (s[i] == '/' && i + 1 < n && s[i + 1] == '*') {
			size_t e = cp_skip_comment(s, n, i);

			if (cp_buf_add(out, s + i, e - i) != 0)
				return -1;
			i = e;
			continue;
		}
		break;
	}

	/* A part containing `::slotted()` names a LIGHT node rendered at the
	 * slot's position, so it goes through the same flat-tree rewrite the
	 * unscoped path uses: `slot > sel:-ns-slotted` (see cp_emit_slotted).
	 * The marker is what entitles the rule to a slotted subject once the
	 * scope gate has admitted the sheet (slot_scope; slotted_only in
	 * libcss). */
	{
		size_t k;

		for (k = i; k + 10 <= n; k++) {
			if (s[k] == '(') {
				k = cp_match_paren(s, n, k);
				continue;
			}
			if (s[k] == '[') {
				while (k < n && s[k] != ']')
					k++;
				continue;
			}
			if (s[k] == ':' && strncasecmp(s + k,
					"::slotted(", 10) == 0)
				return cp_emit_slotted(out, s + i, n - i,
						k - i);
		}
	}

	/* `:host`, `:host(sel)` and `:host-context(sel)` all address the host
	 * element itself, so they become the marker rather than a descendant
	 * of it. The argument of :host() is a compound selector that must also
	 * match the host, so it can simply follow: `:host([open])` ->
	 * `:-ns-host[open]`. :host-context() tests an ANCESTOR of the host,
	 * which has no equivalent here; the guard is dropped, which errs
	 * towards applying the rule. */
	if (n - i >= 5 && strncmp(s + i, ":host", 5) == 0) {
		size_t rest = i + 5;

		if (n - rest >= 8 && strncmp(s + rest, "-context", 8) == 0) {
			rest += 8;
			if (rest < n && s[rest] == '(')
				rest = cp_match_paren(s, n, rest) + 1;
			if (cp_buf_add(out, CP_HOST_MARKER,
					CP_HOST_MARKER_LEN) != 0)
				return -1;
		} else if (rest < n && s[rest] == '(') {
			size_t close = cp_match_paren(s, n, rest);
			size_t a = rest + 1;
			size_t alen = (close < n && close > a) ? close - a : 0;

			if (cp_emit_host_compound(out, s + a, alen) != 0)
				return -1;
			rest = (close < n) ? close + 1 : n;
		} else {
			if (cp_buf_add(out, CP_HOST_MARKER,
					CP_HOST_MARKER_LEN) != 0)
				return -1;
		}

		if (rest > n)
			rest = n;
		i = rest;
	}
	/* Anything that is not a :host form used to get `SCOPE ` glued on the
	 * front to fake encapsulation. It no longer does: libcss binds the
	 * sheet to a tree scope and skips it for nodes outside that tree (see
	 * css_select_ctx_append_sheet_scoped). The prefix was the expensive
	 * part -- an attribute selector cannot be rejected by the ancestor
	 * bloom filter, so every rule that got past its key selector walked
	 * the ancestor chain to the root looking for the attribute. */

	/* Copy the remainder verbatim (::slotted() was taken care of above). */
	if (i < n && cp_buf_add(out, s + i, n - i) != 0)
		return -1;

	return 0;
}


/* Scope a whole selector list [s, s+n). */
static char *cp_scope_list(const char *s, size_t n, size_t *out_len)
{
	struct cp_sellist parts = { NULL, 0, 0 };
	struct cp_buf out = { NULL, 0, 0 };
	size_t i;

	if (cp_sel_split_commas(s, n, &parts) != 0) {
		cp_sellist_free(&parts);
		return NULL;
	}

	for (i = 0; i < parts.n; i++) {
		if ((out.len != 0 && cp_buf_add(&out, ",", 1) != 0) ||
		    cp_scope_one(&out, parts.v[i],
				strlen(parts.v[i])) != 0) {
			cp_sellist_free(&parts);
			free(out.data);
			return NULL;
		}
	}

	cp_sellist_free(&parts);

	if (out.len == 0) {
		free(out.data);
		return NULL;
	}

	*out_len = out.len;
	return out.data;
}


/* Does this at-rule's body hold rules (so it should be descended into) rather
 * than declarations or keyframe stops (copy verbatim)? */
static int cp_atrule_holds_rules(const char *s, size_t n)
{
	static const char *nested[] = {
		"media", "supports", "container", "layer", "scope", NULL
	};
	size_t i = 1, start;
	int k;

	while (i < n && (s[i] == '-' || isalpha((unsigned char) s[i])))
		i++;
	start = 1;
	/* skip a vendor prefix: -webkit-media and friends */
	if (n > 1 && s[1] == '-') {
		size_t p = 2;
		while (p < i && s[p] != '-')
			p++;
		if (p < i)
			start = p + 1;
	}

	for (k = 0; nested[k] != NULL; k++) {
		size_t l = strlen(nested[k]);

		if (i - start == l &&
		    strncasecmp(s + start, nested[k], l) == 0)
			return 1;
	}

	return 0;
}


/* exported interface documented in css/customprops.h */
char *nscss_scope_shadow_sheet(const char *src, size_t len, size_t *out_len)
{
	struct cp_buf out = { NULL, 0, 0 };
	size_t i = 0, sel_start = 0;

	if (src == NULL || len == 0 || len > CP_MAX_SRC)
		return NULL;

	while (i < len) {
		char ch = src[i];

		if (ch == '/' && i + 1 < len && src[i + 1] == '*') {
			i = cp_skip_comment(src, len, i);
			continue;
		}
		if (ch == '"' || ch == '\'') {
			i = cp_skip_string(src, len, i);
			continue;
		}

		if (ch == '{') {
			size_t p = sel_start;
			size_t sl, e;

			while (p < i && isspace((unsigned char) src[p]))
				p++;
			sl = i - p;

			if (sl > 0 && src[p] == '@') {
				if (cp_atrule_holds_rules(src + p, sl)) {
					/* keep the prelude, scope the rules
					 * inside */
					if (cp_buf_add(&out, src + sel_start,
							i + 1 - sel_start) != 0)
						goto oom;
					i++;
					sel_start = i;
					continue;
				}
				/* @keyframes/@font-face/...: verbatim */
				e = cp_find_matching_brace(src, len, i);
				if (e > len)
					e = len;
				if (cp_buf_add(&out, src + sel_start,
						e - sel_start) != 0)
					goto oom;
				i = e;
				sel_start = i;
				continue;
			}

			if (sl > 0) {
				size_t nl = 0;
				char *scoped = cp_scope_list(src + p, sl,
						&nl);

				if (scoped != NULL) {
					if (cp_buf_add(&out, src + sel_start,
							p - sel_start) != 0 ||
					    cp_buf_add(&out, scoped, nl) != 0) {
						free(scoped);
						goto oom;
					}
					free(scoped);
					sel_start = i;
				}
			}

			/* declaration block: copy verbatim */
			e = cp_find_matching_brace(src, len, i);
			if (e > len)
				e = len;
			if (cp_buf_add(&out, src + sel_start, e - sel_start) != 0)
				goto oom;
			i = e;
			sel_start = i;
			continue;
		}
		if (ch == '}' || ch == ';') {
			if (cp_buf_add(&out, src + sel_start,
					i + 1 - sel_start) != 0)
				goto oom;
			i++;
			sel_start = i;
			continue;
		}
		i++;
	}

	if (cp_buf_add(&out, src + sel_start, len - sel_start) != 0)
		goto oom;

	*out_len = out.len;
	return out.data;	/* NUL-terminated */

oom:
	free(out.data);
	return NULL;
}

/* --- CSS Nesting flattening ---------------------------------------------- */

/* CSS Nesting (a ruleset inside a ruleset, with `&` standing for the parent
 * selector) is what current design systems author in -- Red Hat's rhds ships
 * whole layout blocks that way. libcss is a Selectors 3 / CSS 2.1 parser: it
 * reads the nested prelude as a declaration, chokes, and drops the REST of the
 * enclosing block, so one nested rule can cost every declaration after it.
 *
 * Rewrite each nested rule into a top-level one, substituting the parent
 * selector for `&` (and prepending it as a descendant when there is no `&`).
 * Parent declarations are emitted first, so cascade order is unchanged.
 *
 * `&` is really `:is(<parent>)`, which takes the parent's *maximum*
 * specificity; expanding the parent selector list as a cross product instead
 * gives the same matching with per-variant specificity. That differs from the
 * spec only where two parent variants of unequal specificity fight over one
 * declaration, which does not happen in practice.
 */

#define CP_NEST_MAX_DEPTH  8
#define CP_NEST_MAX_PARTS  64

static int cp_nest_emit(struct cp_buf *out, const char *sel, size_t sellen,
		const char *body, size_t blen, int depth);

/* Resolve one nested prelude against the parent selector list, appending the
 * comma-joined result to \a out. */
static int cp_nest_resolve(struct cp_buf *out, const char *prelude, size_t plen,
		const char *sel, size_t sellen)
{
	struct cp_sellist kids = { NULL, 0, 0 };
	struct cp_sellist ups = { NULL, 0, 0 };
	size_t k, u;
	int rc = -1;

	if (cp_sel_split_commas(prelude, plen, &kids) != 0 ||
			cp_sel_split_commas(sel, sellen, &ups) != 0)
		goto done;
	if (kids.n * ups.n > CP_NEST_MAX_PARTS)
		goto done;

	for (u = 0; u < ups.n; u++) {
		const char *up = ups.v[u];
		size_t uplen = strlen(up);

		while (uplen > 0 && gc_isspace(up[0])) {
			up++;
			uplen--;
		}
		while (uplen > 0 && gc_isspace(up[uplen - 1]))
			uplen--;
		if (uplen == 0)
			goto done;

		for (k = 0; k < kids.n; k++) {
			const char *kid = kids.v[k];
			size_t klen = strlen(kid), i, wrote;
			int seen_amp = 0;

			while (klen > 0 && gc_isspace(kid[0])) {
				kid++;
				klen--;
			}
			while (klen > 0 && gc_isspace(kid[klen - 1]))
				klen--;
			if (klen == 0)
				goto done;

			if (out->len != 0 && cp_buf_add(out, ",", 1) != 0)
				goto done;
			wrote = out->len;

			for (i = 0; i < klen; i++) {
				if (kid[i] == '"' || kid[i] == '\'') {
					size_t e = cp_skip_string(kid, klen, i);
					if (cp_buf_add(out, kid + i,
							e - i) != 0)
						goto done;
					i = e - 1;
					continue;
				}
				if (kid[i] == '&') {
					if (cp_buf_add(out, up, uplen) != 0)
						goto done;
					seen_amp = 1;
					continue;
				}
				if (cp_buf_add(out, kid + i, 1) != 0)
					goto done;
			}

			if (seen_amp == 0) {
				/* No `&`: the nested selector is a descendant
				 * of the parent. Splice the parent in front of
				 * what was just written. */
				size_t n = out->len - wrote;

				if (cp_buf_reserve(out, uplen + 1) != 0)
					goto done;
				memmove(out->data + wrote + uplen + 1,
						out->data + wrote, n);
				memcpy(out->data + wrote, up, uplen);
				out->data[wrote + uplen] = ' ';
				out->len += uplen + 1;
				out->data[out->len] = '\0';
			}
		}
	}

	rc = 0;
done:
	cp_sellist_free(&kids);
	cp_sellist_free(&ups);
	return rc;
}

/* Emit `sel { <declarations of body> }` followed by the flattened form of every
 * rule nested inside \a body. */
static int cp_nest_emit(struct cp_buf *out, const char *sel, size_t sellen,
		const char *body, size_t blen, int depth)
{
	struct cp_buf decls = { NULL, 0, 0 };
	struct cp_buf kids = { NULL, 0, 0 };
	size_t i = 0, seg = 0;
	int rc = -1;

	if (depth > CP_NEST_MAX_DEPTH)
		return -1;

	while (i < blen) {
		char c = body[i];

		if (c == '/' && i + 1 < blen && body[i + 1] == '*') {
			i = cp_skip_comment(body, blen, i);
			continue;
		}
		if (c == '"' || c == '\'') {
			i = cp_skip_string(body, blen, i);
			continue;
		}
		if (c == '(' || c == '[') {
			int d = 0;
			while (i < blen) {
				if (body[i] == '"' || body[i] == '\'') {
					i = cp_skip_string(body, blen, i);
					continue;
				}
				if (body[i] == '(' || body[i] == '[') {
					d++;
				} else if (body[i] == ')' || body[i] == ']') {
					d--;
					if (d == 0) {
						i++;
						break;
					}
				}
				i++;
			}
			continue;
		}
		if (c == ';') {
			if (cp_buf_add(&decls, body + seg, i + 1 - seg) != 0)
				goto done;
			i++;
			seg = i;
			continue;
		}
		if (c == '{') {
			size_t close = cp_find_matching_brace(body, blen, i);
			const char *pre = body + seg;
			size_t plen = i - seg;
			size_t inner = i + 1;
			size_t ilen = (close < blen) ? close - inner : 0;

			while (plen > 0 && gc_isspace(pre[0])) {
				pre++;
				plen--;
			}
			while (plen > 0 && gc_isspace(pre[plen - 1]))
				plen--;
			if (plen == 0)
				goto done;

			if (pre[0] == '@') {
				/* An at-rule nested in a style rule: keep the
				 * at-rule and put the parent selector inside
				 * it. A body that is not a rule list cannot
				 * carry a selector, so it is unrepresentable
				 * here -- bail and leave the sheet alone. */
				if (!cp_atrule_holds_rules(pre, plen))
					goto done;
				if (cp_buf_add(&kids, pre, plen) != 0 ||
				    cp_buf_add(&kids, "{", 1) != 0 ||
				    cp_nest_emit(&kids, sel, sellen,
						body + inner, ilen,
						depth + 1) != 0 ||
				    cp_buf_add(&kids, "}", 1) != 0)
					goto done;
			} else {
				struct cp_buf ns = { NULL, 0, 0 };

				if (cp_nest_resolve(&ns, pre, plen,
						sel, sellen) != 0) {
					free(ns.data);
					goto done;
				}
				if (cp_nest_emit(&kids, ns.data, ns.len,
						body + inner, ilen,
						depth + 1) != 0) {
					free(ns.data);
					goto done;
				}
				free(ns.data);
			}

			i = (close < blen) ? close + 1 : blen;
			seg = i;
			continue;
		}
		i++;
	}

	/* Trailing declaration with no closing semicolon. */
	if (seg < blen) {
		size_t t = seg;

		while (t < blen && gc_isspace(body[t]))
			t++;
		if (t < blen && cp_buf_add(&decls, body + seg,
				blen - seg) != 0)
			goto done;
	}

	if (decls.len > 0) {
		if (cp_buf_add(out, sel, sellen) != 0 ||
		    cp_buf_add(out, "{", 1) != 0 ||
		    cp_buf_add(out, decls.data, decls.len) != 0 ||
		    cp_buf_add(out, "}", 1) != 0)
			goto done;
	}
	if (kids.len > 0 && cp_buf_add(out, kids.data, kids.len) != 0)
		goto done;

	rc = 0;
done:
	free(decls.data);
	free(kids.data);
	return rc;
}

/* Does [s, s+len) -- the body of a style rule -- contain a nested rule? A
 * top-level `{` is the marker; strings and comments are skipped so
 * `content:"{"` does not count. */
static int cp_nest_body_has_rule(const char *s, size_t len)
{
	size_t i = 0;

	while (i < len) {
		char c = s[i];

		if (c == '/' && i + 1 < len && s[i + 1] == '*') {
			i = cp_skip_comment(s, len, i);
			continue;
		}
		if (c == '"' || c == '\'') {
			i = cp_skip_string(s, len, i);
			continue;
		}
		if (c == '{')
			return 1;
		i++;
	}
	return 0;
}

/* exported interface documented in css/customprops.h */
char *nscss_flatten_css_nesting(const char *src, size_t len, size_t *out_len)
{
	struct cp_buf out = { NULL, 0, 0 };
	size_t i = 0, seg = 0;
	int changed = 0;

	if (src == NULL || len == 0 || len > CP_MAX_SRC)
		return NULL;

	while (i < len) {
		char c = src[i];
		size_t close, inner, ilen;
		const char *pre;
		size_t plen;

		if (c == '/' && i + 1 < len && src[i + 1] == '*') {
			i = cp_skip_comment(src, len, i);
			continue;
		}
		if (c == '"' || c == '\'') {
			i = cp_skip_string(src, len, i);
			continue;
		}
		if (c == ';') {			/* @import and friends */
			if (cp_buf_add(&out, src + seg, i + 1 - seg) != 0)
				goto oom;
			i++;
			seg = i;
			continue;
		}
		if (c != '{') {
			i++;
			continue;
		}

		close = cp_find_matching_brace(src, len, i);
		inner = i + 1;
		ilen = (close < len) ? close - inner : len - inner;
		pre = src + seg;
		plen = i - seg;
		/* Leading COMMENTS as well as whitespace. styled-components
		 * separates every rule with a bang-sc comment marker, so on
		 * bbc.com the prelude arrived here as that marker, a newline,
		 * and only then `@media screen and (max-width: 399px)`.
		 * `pre[0]` was `/`, the `@` test below missed, and the block
		 * took the CSS-nesting path: emitted as a parent selector with
		 * a nested rule, i.e. `@media ... .csOpzq{...}` with the
		 * block's braces gone. libcss then read the whole thing as one
		 * unparsable media query and dropped it. ~300 of bbc's rules
		 * are single-rule @media blocks, and the sheet fell from 475
		 * selector rules to 80 -- the front page rendered unstyled.
		 * A prelude that is nothing but a comment leaves plen == 0 and
		 * falls through to the verbatim copy below, which is correct. */
		for (;;) {
			size_t k = 0;

			while (k < plen && gc_isspace(pre[k]))
				k++;
			if (k + 1 < plen && pre[k] == '/' && pre[k + 1] == '*') {
				size_t e = cp_skip_comment(pre, plen, k);

				pre += e;
				plen -= e;
				continue;
			}
			pre += k;
			plen -= k;
			break;
		}
		while (plen > 0 && gc_isspace(pre[plen - 1]))
			plen--;

		if (plen > 0 && pre[0] == '@') {
			if (cp_atrule_holds_rules(pre, plen)) {
				size_t sub = 0;
				char *flat = nscss_flatten_css_nesting(
						src + inner, ilen, &sub);

				if (flat != NULL) {
					/* The ORIGINAL prelude text, not the
					 * trimmed `pre`: that one has had any
					 * leading comment stripped so the `@`
					 * above could be seen, and a rewrite
					 * has no business deleting comments. */
					if (cp_buf_add(&out, src + seg,
							i - seg) != 0 ||
					    cp_buf_add(&out, "{", 1) != 0 ||
					    cp_buf_add(&out, flat, sub) != 0 ||
					    cp_buf_add(&out, "}", 1) != 0) {
						free(flat);
						goto oom;
					}
					free(flat);
					changed = 1;
					i = (close < len) ? close + 1 : len;
					seg = i;
					continue;
				}
			}
			/* @keyframes, @font-face, and bodies with nothing to
			 * flatten: copied verbatim below. */
		} else if (plen > 0 &&
				cp_nest_body_has_rule(src + inner, ilen)) {
			struct cp_buf one = { NULL, 0, 0 };

			if (cp_nest_emit(&one, pre, plen, src + inner, ilen,
					0) == 0 && one.len > 0) {
				if (cp_buf_add(&out, one.data, one.len) != 0) {
					free(one.data);
					goto oom;
				}
				free(one.data);
				changed = 1;
				i = (close < len) ? close + 1 : len;
				seg = i;
				continue;
			}
			free(one.data);
		}

		i = (close < len) ? close + 1 : len;
		if (cp_buf_add(&out, src + seg, i - seg) != 0)
			goto oom;
		seg = i;
	}

	if (seg < len && cp_buf_add(&out, src + seg, len - seg) != 0)
		goto oom;

	if (!changed) {
		free(out.data);
		return NULL;
	}

	*out_len = out.len;
	return out.data;	/* NUL-terminated */

oom:
	free(out.data);
	return NULL;
}

/* --- color-scheme -> a custom property ----------------------------------- */

/* `light-dark(A, B)` picks its argument from the element's used color scheme,
 * which is `color-scheme` -- an inherited property this engine does not
 * compute. Rather than add one, mirror every `color-scheme` declaration into
 * the custom property `--ns-color-scheme`: custom properties inherit the same
 * way, and libcss's var() substitution already runs per element with the
 * inherited environment in hand, which is exactly where light-dark() is
 * resolved (css__custom_expand_light_dark(), libcss/src/customprop.c).
 *
 * A page offering both (`light dark`) gets whichever scheme this UA presents
 * as -- nsoption prefer_dark_mode, see g_dark -- and a scheme naming one of
 * them alone selects that one whatever we prefer.
 * redhat.com's footer is `color-scheme: only dark`, which is why its palette
 * (`--rh-color-text-primary: light-dark(#151515, #ffffff)`) has to come out
 * white there and dark everywhere else on the page.
 */

/* Which scheme does the declaration value [s, s+len) select? */
static const char *cp_scheme_of(const char *s, size_t len)
{
	int light = 0, dark = 0;
	size_t i = 0;

	while (i < len) {
		size_t start;

		if (!gc_isident(s[i])) {
			i++;
			continue;
		}
		start = i;
		while (i < len && gc_isident(s[i]))
			i++;
		if (i - start == 4 &&
				strncasecmp(s + start, "dark", 4) == 0)
			dark = 1;
		else if (i - start == 5 &&
				strncasecmp(s + start, "light", 5) == 0)
			light = 1;
	}

	/* Both offered, or neither (`normal`): the UA's own scheme decides. */
	if (dark && !light)
		return "dark";
	if (light && !dark)
		return "light";
	return g_dark ? "dark" : "light";
}

/* exported interface documented in css/customprops.h */
char *nscss_rewrite_color_scheme(const char *src, size_t len, size_t *out_len)
{
	struct cp_buf out = { NULL, 0, 0 };
	size_t i = 0;
	int changed = 0;

	if (src == NULL || len == 0 || len > CP_MAX_SRC)
		return NULL;
	if (cp_memstr_ci(src, len, "color-scheme", 12) == NULL)
		return NULL;

	while (i < len) {
		char ch = src[i];
		size_t vs, ve;

		if (ch == '/' && i + 1 < len && src[i + 1] == '*') {
			size_t e = cp_skip_comment(src, len, i);

			if (cp_buf_add(&out, src + i, e - i) != 0)
				goto oom;
			i = e;
			continue;
		}
		if (ch == '"' || ch == '\'') {
			size_t e = cp_skip_string(src, len, i);

			if (cp_buf_add(&out, src + i, e - i) != 0)
				goto oom;
			i = e;
			continue;
		}

		/* A property name, not `prefers-color-scheme` in an @media
		 * prelude and not the tail of some longer identifier. */
		if ((ch == 'c' || ch == 'C') && i + 12 <= len &&
				strncasecmp(src + i, "color-scheme", 12) == 0 &&
				(i == 0 || (!gc_isident(src[i - 1]) &&
					src[i - 1] != '-')) &&
				(i + 12 == len || !gc_isident(src[i + 12]))) {
			size_t k = i + 12;

			while (k < len && gc_isspace(src[k]))
				k++;
			if (k < len && src[k] == ':') {
				const char *scheme;

				vs = k + 1;
				for (ve = vs; ve < len && src[ve] != ';' &&
						src[ve] != '}'; ve++)
					;
				scheme = cp_scheme_of(src + vs, ve - vs);

				if (cp_buf_add(&out, src + i, ve - i) != 0 ||
				    cp_buf_add(&out, ";--ns-color-scheme:",
						19) != 0 ||
				    cp_buf_add(&out, scheme,
						strlen(scheme)) != 0)
					goto oom;
				i = ve;
				changed = 1;
				continue;
			}
		}

		if (cp_buf_add(&out, src + i, 1) != 0)
			goto oom;
		i++;
	}

	if (!changed) {
		free(out.data);
		return NULL;
	}

	*out_len = out.len;
	return out.data;	/* NUL-terminated */

oom:
	free(out.data);
	return NULL;
}

/* exported interface documented in css/customprops.h */
char *nscss_rewrite_subgrid(const char *src, size_t len, size_t *out_len)
{
	struct cp_buf out = { NULL, 0, 0 };
	size_t i = 0;
	int changed = 0;

	if (src == NULL || len == 0 || len > CP_MAX_SRC)
		return NULL;
	if (cp_memstr_ci(src, len, "subgrid", 7) == NULL)
		return NULL;

	while (i < len) {
		char ch = src[i];

		if (ch == '/' && i + 1 < len && src[i + 1] == '*') {
			size_t e = cp_skip_comment(src, len, i);

			if (cp_buf_add(&out, src + i, e - i) != 0)
				goto oom;
			i = e;
			continue;
		}
		if (ch == '"' || ch == '\'') {
			size_t e = cp_skip_string(src, len, i);

			if (cp_buf_add(&out, src + i, e - i) != 0)
				goto oom;
			i = e;
			continue;
		}

		/* `grid-template-columns` / `grid-template-rows` as a property
		 * name, not the tail of a longer identifier. */
		if ((ch == 'g' || ch == 'G') && i + 21 <= len &&
				strncasecmp(src + i, "grid-template-", 14) == 0 &&
				(i == 0 || (!gc_isident(src[i - 1]) &&
					src[i - 1] != '-'))) {
			const char *axis = NULL;
			size_t nlen = 0;

			if (i + 21 <= len && strncasecmp(src + i + 14,
					"columns", 7) == 0 &&
					(i + 21 == len || !gc_isident(src[i + 21]))) {
				axis = "cols";
				nlen = 21;
			} else if (i + 18 <= len && strncasecmp(src + i + 14,
					"rows", 4) == 0 &&
					(i + 18 == len || !gc_isident(src[i + 18]))) {
				axis = "rows";
				nlen = 18;
			}

			if (axis != NULL) {
				size_t k = i + nlen;
				size_t vs, ve, t;

				while (k < len && gc_isspace(src[k]))
					k++;
				if (k < len && src[k] == ':') {
					vs = k + 1;
					for (ve = vs; ve < len &&
							src[ve] != ';' &&
							src[ve] != '}'; ve++)
						;
					/* The whole value must be the single
					 * keyword: `subgrid [line-names]` is
					 * not handled, and neither is a track
					 * list that merely mentions it. */
					t = vs;
					while (t < len && gc_isspace(src[t]))
						t++;
					if (ve >= t + 7 && strncasecmp(src + t,
							"subgrid", 7) == 0) {
						size_t u = t + 7;

						while (u < ve &&
							gc_isspace(src[u]))
							u++;
						if (u == ve) {
							if (cp_buf_add(&out,
								src + i,
								ve - i) != 0 ||
							    cp_buf_add(&out,
								";--ns-subgrid-",
								14) != 0 ||
							    cp_buf_add(&out,
								axis, 4) != 0 ||
							    cp_buf_add(&out,
								":1", 2) != 0)
								goto oom;
							i = ve;
							changed = 1;
							continue;
						}
					}
				}
			}
		}

		if (cp_buf_add(&out, src + i, 1) != 0)
			goto oom;
		i++;
	}

	if (!changed) {
		free(out.data);
		return NULL;
	}

	*out_len = out.len;
	return out.data;	/* NUL-terminated */

oom:
	free(out.data);
	return NULL;
}

/* --- SVG stroke geometry -------------------------------------------------- */

/* The standalone twin of the fused cp_try_svg_stroke(), for fusetest.
 *
 * The others here are written out a second time; this one runs the same walk
 * with only its own rewriter armed, which is equivalent by construction. A
 * hand-copy would be two versions of the value grammar to keep in step, and
 * the one thing this pass must not do is disagree with the CSSOM gate about
 * which declarations count.
 */
/* exported function documented in css/customprops.h */
char *nscss_rewrite_svg_stroke(const char *src, size_t len, size_t *out_len)
{
	static const struct cp_rewriter rw[1] = {
		{ NSCSS_SCAN_SVGSTROKE, "sS", cp_try_svg_stroke, 1 }
	};
	struct cp_fuse_spec spec;

	if (src == NULL || len == 0 || len > CP_MAX_SRC)
		return NULL;
	if (cp_memstr_ci(src, len, "stroke-", 7) == NULL)
		return NULL;

	spec.rw = rw;
	spec.nrw = 1;
	spec.armed = 1;
	spec.on_open = NULL;
	spec.open_wants = NULL;
	spec.on_close = NULL;

	return cp_fuse_walk(src, len, &spec, out_len);
}

/* --- -webkit-text-fill-color --------------------------------------------- */

/* exported function documented in css/customprops.h */
char *nscss_rewrite_text_fill_color(const char *src, size_t len, size_t *out_len)
{
	struct cp_buf out = { NULL, 0, 0 };
	size_t i = 0;
	int depth = 0;
	int changed = 0;
	/* The last significant byte emitted, so a property name can be told
	 * from the same text inside a value or an escaped selector. */
	char prev = '{';

	if (src == NULL || len == 0 || len > CP_MAX_SRC)
		return NULL;
	if (cp_memstr_ci(src, len, "text-fill-color", 15) == NULL)
		return NULL;

	while (i < len) {
		char ch = src[i];

		if (ch == '/' && i + 1 < len && src[i + 1] == '*') {
			size_t e = cp_skip_comment(src, len, i);

			if (cp_buf_add(&out, src + i, e - i) != 0)
				goto oom;
			i = e;
			continue;
		}
		if (ch == '"' || ch == '\'') {
			size_t e = cp_skip_string(src, len, i);

			if (cp_buf_add(&out, src + i, e - i) != 0)
				goto oom;
			i = e;
			continue;
		}

		if ((ch == '-' || ch == 't' || ch == 'T') && depth > 0 &&
				(prev == '{' || prev == ';')) {
			size_t nlen = 0;

			if (ch == '-' && i + 23 <= len && strncasecmp(src + i,
					"-webkit-text-fill-color", 23) == 0)
				nlen = 23;
			else if (ch != '-' && i + 15 <= len &&
					strncasecmp(src + i,
					"text-fill-color", 15) == 0)
				nlen = 15;

			if (nlen != 0) {
				size_t k = i + nlen;

				while (k < len && gc_isspace(src[k]))
					k++;
				/* A colon must follow, or this is not the
				 * property position after all. */
				if (k < len && src[k] == ':') {
					if (cp_buf_add(&out, "color", 5) != 0)
						goto oom;
					i += nlen;
					prev = 'r';
					changed = 1;
					continue;
				}
			}
		}

		if (ch == '{')
			depth++;
		else if (ch == '}' && depth > 0)
			depth--;

		if (!gc_isspace(ch))
			prev = ch;

		if (cp_buf_add(&out, src + i, 1) != 0)
			goto oom;
		i++;
	}

	if (!changed) {
		free(out.data);
		return NULL;
	}

	*out_len = out.len;
	return out.data;	/* NUL-terminated */

oom:
	free(out.data);
	return NULL;
}

/* The same rename as a rewriter in the pre-var walk. The standalone pass
 * tested `depth > 0 && (prev == '{' || prev == ';')` for the property
 * position; the walk keeps both of those for every rewrite (f->depth,
 * f->at_start), and f->in_prelude additionally keeps an at-rule's prelude out,
 * which the standalone got for free by never matching there.
 *
 * One known, harmless divergence: f->at_start is also set after a `}`, so a
 * declaration written bare in an at-rule body right after a nested rule
 * (`@media x{ .a{} -webkit-text-fill-color:red }`) is renamed here and was
 * not by the standalone. It is not a declaration there in either spelling --
 * a parser reads it as the prelude of the next rule and drops it. */
static size_t cp_try_text_fill(struct cp_fuse *f, size_t i, struct cp_buf *rep,
		size_t *back, size_t *skip)
{
	const char *src = f->src;
	size_t len = f->len;
	char ch = src[i];
	size_t nlen = 0, k;

	(void) back;
	(void) skip;

	if (!f->at_start || f->in_prelude || f->depth == 0)
		return 0;

	if (ch == '-') {
		if (i + 23 > len || strncasecmp(src + i,
				"-webkit-text-fill-color", 23) != 0)
			return 0;
		nlen = 23;
	} else {
		if (i + 15 > len || strncasecmp(src + i,
				"text-fill-color", 15) != 0)
			return 0;
		nlen = 15;
	}

	k = i + nlen;
	while (k < len && gc_isspace(src[k]))
		k++;
	if (k >= len || src[k] != ':')
		return 0;

	if (cp_buf_add(rep, "color", 5) != 0)
		return 0;

	return i + nlen;
}

/* --- text-shadow over transparent text ------------------------------------ */

/*
 * `color: #0000; text-shadow: 0 0 #222` is how 98.css -- and xp.css, and
 * 7.css, and every other sheet that dresses a page as Windows -- draws a
 * button label. The glyph itself is transparent and the shadow, offset by
 * nothing and blurred by nothing, IS the text: a shadow with no blur is not
 * antialiased, which is the whole point of the idiom next to a pixel font.
 *
 * text-shadow is not a property this engine has, so mspaintmeme.com's taskbar
 * laid out "Start" and "Winamp", hit-tested them, and painted nothing --
 * `color: #00000000` on both text boxes in the box dump, over a button whose
 * icon drew fine.
 *
 * Painting real shadows is a different and much larger change. This is the
 * narrow half that the idiom needs and that is exact for it: when a block
 * makes its own text invisible and then gives that text a shadow colour, the
 * shadow was the only thing that could ever have shown, so its colour becomes
 * the text colour. A block that gives its text a colour of its own is left
 * alone -- there the shadow is decoration, and `.desktop-icon span {
 * color:#fff; text-shadow:1px 1px #000 }` has to stay white rather than go
 * black.
 */

static int cp_ts_ishex(char c)
{
	return (c >= '0' && c <= '9') ||
	       (cp_lc(c) >= 'a' && cp_lc(c) <= 'f');
}

/* Does the colour value `v[0..n)` paint nothing at all? */
static int cp_ts_invisible(const char *v, size_t n)
{
	size_t k;

	while (n != 0 && gc_isspace(*v)) {
		v++;
		n--;
	}
	for (k = 0; k != n; k++) {
		if (v[k] == '!') {	/* !important */
			n = k;
			break;
		}
	}
	while (n != 0 && gc_isspace(v[n - 1]))
		n--;

	if (n == 11 && strncasecmp(v, "transparent", 11) == 0)
		return 1;

	/* #rgba / #rrggbbaa with a zero alpha */
	if ((n == 5 || n == 9) && v[0] == '#') {
		for (k = 1; k != n; k++) {
			if (!cp_ts_ishex(v[k]))
				return 0;
		}
		return n == 5 ? v[4] == '0' : (v[7] == '0' && v[8] == '0');
	}

	/* rgba()/hsla(), and the slash form of rgb()/hsl(): the alpha is the
	 * last component. Plain `rgb(0,0,0)` must not be read as one -- there
	 * the last component is a channel, and black is not invisible. */
	if (n > 5 && (strncasecmp(v, "rgba(", 5) == 0 ||
		      strncasecmp(v, "hsla(", 5) == 0 ||
		      ((strncasecmp(v, "rgb(", 4) == 0 ||
			strncasecmp(v, "hsl(", 4) == 0) &&
		       memchr(v, '/', n) != NULL))) {
		size_t a = n;

		while (a != 0 && v[a - 1] != ',' && v[a - 1] != '/')
			a--;
		if (a == 0)
			return 0;
		while (a < n && gc_isspace(v[a]))
			a++;
		if (a == n || (v[a] != '0' && v[a] != '.'))
			return 0;
		for (k = a; k != n && v[k] != ')'; k++) {
			if (v[k] >= '1' && v[k] <= '9')
				return 0;
		}
		return 1;
	}

	return 0;
}

/* The colour of the first shadow in the value `v[0..n)`, if it has one this
 * rewrite can use. Offsets and the blur radius are lengths, so the colour is
 * the one component that does not begin with a digit or a sign. */
static int cp_ts_shadow_color(const char *v, size_t n,
		const char **col, size_t *collen)
{
	size_t i = 0, ts, te;
	unsigned int depth = 0;

	while (i != n) {
		char c = v[i];

		if (depth == 0 && (c == ',' || c == '!'))
			break;			/* end of the first shadow */
		if (gc_isspace(c)) {
			i++;
			continue;
		}

		ts = i;
		while (i != n) {
			char d = v[i];

			if (d == '(') {
				depth++;
			} else if (d == ')') {
				if (depth != 0)
					depth--;
			} else if (depth == 0 && (gc_isspace(d) || d == ',' ||
					d == '!')) {
				break;
			}
			i++;
		}
		te = i;

		if (v[ts] == '+' || v[ts] == '-' || v[ts] == '.' ||
				(v[ts] >= '0' && v[ts] <= '9'))
			continue;		/* an offset or the blur */

		/* Nothing to take: `none` is no shadow, currentColor is the
		 * transparent colour we are trying to replace, and a var()
		 * has no value until the cascade resolves it. */
		if ((te - ts == 4 && strncasecmp(v + ts, "none", 4) == 0) ||
		    (te - ts == 7 && strncasecmp(v + ts, "inherit", 7) == 0) ||
		    (te - ts == 12 &&
		     strncasecmp(v + ts, "currentcolor", 12) == 0) ||
		    (te - ts > 4 && strncasecmp(v + ts, "var(", 4) == 0))
			return 0;

		*col = v + ts;
		*collen = te - ts;
		return 1;
	}

	return 0;
}

/* Does this declaration block set its own text colour to something invisible,
 * before `i` and with nothing after `i` setting it back? */
static int cp_ts_block_invisible(struct cp_fuse *f, size_t i)
{
	const char *src = f->src;
	size_t len = f->len;
	size_t j = f->blk;
	size_t cvs = 0, cve = 0;	/* value of the last `color` seen */
	int at_start = 1;
	int found = 0, before = 0;

	if (j == 0 || j > i)
		return 0;

	while (j != len) {
		char ch = src[j];

		if (ch == '/' && j + 1 != len && src[j + 1] == '*') {
			j = cp_skip_comment(src, len, j);
			continue;
		}
		if (ch == '"' || ch == '\'') {
			j = cp_skip_string(src, len, j);
			at_start = 0;
			continue;
		}
		if (ch == '{')		/* a nested rule, not a declaration */
			return 0;
		if (ch == '}') {
			/* f->blk is only ever set at a '{' and never restored
			 * at the matching '}', so a stale one points at a
			 * block that closed before us. */
			if (j < i)
				return 0;
			break;
		}
		if (ch == ';') {
			at_start = 1;
			j++;
			continue;
		}
		if (gc_isspace(ch)) {
			j++;
			continue;
		}

		if (at_start) {
			size_t nlen = 0;

			/* `color-scheme` and `background-color` cannot match:
			 * the first fails the colon test below, the second
			 * does not begin a declaration here. */
			if ((ch == 'c' || ch == 'C') && j + 5 <= len &&
					strncasecmp(src + j, "color", 5) == 0)
				nlen = 5;
			else if (ch == '-' && j + 23 <= len &&
					strncasecmp(src + j,
					"-webkit-text-fill-color", 23) == 0)
				nlen = 23;

			if (nlen != 0) {
				size_t k = j + nlen;

				while (k != len && gc_isspace(src[k]))
					k++;
				if (k != len && src[k] == ':') {
					size_t ve = k + 1;

					while (ve != len && src[ve] != ';' &&
							src[ve] != '}')
						ve++;
					cvs = k + 1;
					cve = ve;
					found = 1;
					before = (j < i);
					j = ve;
					at_start = 0;
					continue;
				}
			}
		}

		at_start = 0;
		j++;
	}

	if (!found || !before)
		return 0;

	return cp_ts_invisible(src + cvs, cve - cvs);
}

static size_t cp_try_text_shadow(struct cp_fuse *f, size_t i,
		struct cp_buf *rep, size_t *back, size_t *skip)
{
	const char *src = f->src;
	size_t len = f->len;
	const char *col = NULL;
	size_t collen = 0;
	size_t k, vs, ve;

	(void) back;

	if (!f->at_start || f->in_prelude || f->depth == 0)
		return 0;
	if (i + 11 > len || strncasecmp(src + i, "text-shadow", 11) != 0)
		return 0;
	if (i != 0 && gc_isident(src[i - 1]))
		return 0;

	k = i + 11;
	while (k != len && gc_isspace(src[k]))
		k++;
	if (k == len || src[k] != ':') {
		*skip = i + 11;
		return 0;
	}

	vs = k + 1;
	for (ve = vs; ve != len && src[ve] != ';' && src[ve] != '}'; ve++)
		;

	if (!cp_ts_shadow_color(src + vs, ve - vs, &col, &collen) ||
	    !cp_ts_block_invisible(f, i)) {
		*skip = ve;
		return 0;
	}

	/* The declaration is kept as it stands: libcss drops it, and keeping
	 * it means a real text-shadow later has something to act on. */
	if (cp_buf_add(rep, src + i, ve - i) != 0 ||
	    cp_buf_add(rep, ";color:", 7) != 0 ||
	    cp_buf_add(rep, col, collen) != 0)
		return 0;

	return ve;
}

/* --- @property initial values -------------------------------------------- */

/*
 * `@property --x { syntax: "*"; inherits: false; initial-value: V }` registers
 * a custom property, and the point of registering one is that `var(--x)` is
 * never undefined: an element with no declaration for it sees V.
 *
 * Nothing else in this engine knows that. An unresolved var() is invalid at
 * computed-value time, which takes the whole declaration with it, and Tailwind
 * v4 builds its entire utility layer on registered properties that no rule
 * ever declares:
 *
 *   content: var(--tw-content)             initial ""     every before:/after:
 *   border-style: var(--tw-border-style)   initial solid  every border utility
 *   translate: var(--tw-translate-x) ...   initial 0      every translate
 *
 * On paypal.com's global nav that meant the "Log In" pill had no ::before at
 * all -- no generated box, so no 1px outline -- because `content` never
 * survived. Three of that page's sheets are Tailwind v4.
 *
 * Rather than model registration in the cascade, give every var() naming a
 * registered property the registered initial as its FALLBACK. That is the same
 * answer in every case that matters: a real declaration is still found first
 * and still wins, and only a genuinely undefined reference reaches the
 * fallback -- which is exactly when the initial value applies. A var() that
 * already carries a fallback is left alone; the author's fallback is what the
 * spec uses there too.
 *
 * The registry is document-wide and accumulates, so a sheet may use a property
 * another sheet registered.
 */

struct cp_atprop {
	char *name;		/* including the leading "--" */
	size_t namelen;
	char *init;
	size_t initlen;
};

static struct cp_atprop *g_atprop;
static size_t g_atprop_n, g_atprop_cap;

/* A runaway sheet must not grow the registry without bound. Tailwind v4
 * registers about fifty. */
#define CP_ATPROP_MAX 512

void nscss_atprop_reset(void)
{
	size_t i;

	for (i = 0; i < g_atprop_n; i++) {
		free(g_atprop[i].name);
		free(g_atprop[i].init);
	}
	free(g_atprop);
	g_atprop = NULL;
	g_atprop_n = g_atprop_cap = 0;

	css_custom_property_non_inheriting_reset();
}

static struct cp_atprop *cp_atprop_find(const char *name, size_t namelen)
{
	size_t i;

	for (i = 0; i < g_atprop_n; i++) {
		if (g_atprop[i].namelen == namelen &&
		    memcmp(g_atprop[i].name, name, namelen) == 0)
			return &g_atprop[i];
	}

	return NULL;
}

static void cp_atprop_set(const char *name, size_t namelen,
		const char *init, size_t initlen)
{
	struct cp_atprop *e;
	char *nc, *vc;

	if (namelen == 0 || initlen == 0)
		return;

	e = cp_atprop_find(name, namelen);
	if (e == NULL && g_atprop_n >= CP_ATPROP_MAX)
		return;

	nc = malloc(namelen + 1);
	vc = malloc(initlen + 1);
	if (nc == NULL || vc == NULL) {
		free(nc);
		free(vc);
		return;
	}
	memcpy(nc, name, namelen);
	nc[namelen] = 0;
	memcpy(vc, init, initlen);
	vc[initlen] = 0;

	if (e != NULL) {
		free(e->name);
		free(e->init);
	} else {
		if (g_atprop_n == g_atprop_cap) {
			size_t want = g_atprop_cap ? g_atprop_cap * 2 : 32;
			struct cp_atprop *na = realloc(g_atprop,
					want * sizeof(*na));

			if (na == NULL) {
				free(nc);
				free(vc);
				return;
			}
			g_atprop = na;
			g_atprop_cap = want;
		}
		e = &g_atprop[g_atprop_n++];
	}

	e->name = nc;
	e->namelen = namelen;
	e->init = vc;
	e->initlen = initlen;
}

/* Read the descriptors of one @property block and register what they say.
 * \a s spans the block body, braces excluded.
 *
 * Two of them matter here. `initial-value` gives every fallback-less var() on
 * the property a fallback (above). `inherits: false` is the other half of
 * registration: the property then does NOT inherit, so a descendant that never
 * declares it sees the initial value rather than its parent's. libcss cascades
 * custom properties as inherited -- correct for every unregistered one -- and
 * is told the exceptions by name. Tailwind v4 registers all of its `--tw-*`
 * this way, and on shopify.com an `<li class="leading-[0]">` (which sets
 * `--tw-leading: 0`) was collapsing `line-height: var(--tw-leading, 1.5rem)`
 * to zero on the buttons inside it. */
static void cp_atprop_read_block(const char *name, size_t namelen,
		const char *s, size_t len)
{
	size_t i = 0;
	int at_start = 1;
	int got_init = 0;

	while (i < len) {
		char c = s[i];

		if (c == '/' && i + 1 < len && s[i + 1] == '*') {
			i = cp_skip_comment(s, len, i);
			continue;
		}
		if (c == '"' || c == 0x27) {
			i = cp_skip_string(s, len, i);
			at_start = 0;
			continue;
		}
		if (gc_isspace(c)) {
			i++;
			continue;
		}
		if (c == ';') {
			at_start = 1;
			i++;
			continue;
		}

		if (at_start && ((i + 13 < len &&
				strncasecmp(s + i, "initial-value", 13) == 0 &&
				!gc_isident(s[i + 13])) ||
			         (i + 8 < len &&
				strncasecmp(s + i, "inherits", 8) == 0 &&
				!gc_isident(s[i + 8])))) {
			int is_init = (s[i] == 'i' || s[i] == 'I') &&
					(i + 8 < len) &&
					strncasecmp(s + i, "initial-", 8) == 0;
			size_t dlen = is_init ? 13 : 8;
			size_t j = i + dlen, vs, ve;

			while (j < len && gc_isspace(s[j]))
				j++;
			if (j >= len || s[j] != ':') {
				at_start = 0;
				i += dlen;
				continue;
			}
			j++;
			while (j < len && gc_isspace(s[j]))
				j++;

			vs = j;
			while (j < len && s[j] != ';') {
				if (s[j] == '"' || s[j] == 0x27) {
					j = cp_skip_string(s, len, j);
					continue;
				}
				j++;
			}
			ve = j;
			while (ve > vs && gc_isspace(s[ve - 1]))
				ve--;

			if (is_init) {
				if (got_init == 0) {
					cp_atprop_set(name, namelen,
							s + vs, ve - vs);
					got_init = 1;
				}
			} else if (ve - vs == 5 &&
					strncasecmp(s + vs, "false", 5) == 0) {
				css_custom_property_set_non_inheriting(name,
						namelen);
			}

			i = j;
			at_start = 0;
			continue;
		}

		at_start = 0;
		i++;
	}
}

/* Pass one: register everything this sheet declares. Done first and over the
 * whole text, so a use that precedes its own @property block (Tailwind emits
 * them last) is rewritten too.
 *
 * Split out from the rewrite because the two halves now run in different
 * places: the registry has to be complete before a walk can start giving
 * var()s their fallbacks, and that walk is fused into nscss_rewrite_prevar().
 * It is a search, not a walk -- a sheet with no `@property` in it pays one
 * memstr and leaves. */
void nscss_atprop_collect(const char *src, size_t len)
{
	size_t i = 0;

	if (src == NULL || len == 0 || len > CP_MAX_SRC)
		return;

	if (cp_memstr_ci(src, len, "@property", 9) != NULL) {
		while (i < len) {
			const char *at = cp_memstr_ci(src + i, len - i,
					"@property", 9);
			size_t p, ns, nl, b, e;

			if (at == NULL)
				break;
			p = (size_t) (at - src) + 9;

			while (p < len && gc_isspace(src[p]))
				p++;
			if (p + 2 >= len || src[p] != '-' ||
					src[p + 1] != '-') {
				i = p;
				continue;
			}
			ns = p;
			p += 2;
			while (p < len && gc_isident(src[p]))
				p++;
			nl = p - ns;

			while (p < len && gc_isspace(src[p]))
				p++;
			if (p >= len || src[p] != '{') {
				i = p;
				continue;
			}
			b = p + 1;
			e = cp_find_matching_brace(src, len, p);
			if (e >= len)
				break;

			cp_atprop_read_block(src + ns, nl, src + b, e - b);
			i = e + 1;
		}
	}
}

static int cp_atprop_any(void)
{
	return g_atprop_n != 0;
}

/* The fallback substitution as a rewriter in the pre-var walk -- the second
 * half of the standalone pass below, with nscss_atprop_collect() having run
 * as the first. Byte for byte the same edit: `var(--x)` with no fallback and
 * a registered `--x` becomes `var(--x,<initial>)`. */
static size_t cp_try_atprop(struct cp_fuse *f, size_t i, struct cp_buf *rep,
		size_t *back, size_t *skip)
{
	const char *src = f->src;
	size_t len = f->len;
	size_t j, ns, nl;
	const struct cp_atprop *e;

	(void) back;
	(void) skip;

	if (i + 4 > len || strncasecmp(src + i, "var(", 4) != 0 ||
			gc_isident(f->prev))
		return 0;

	j = i + 4;
	while (j < len && gc_isspace(src[j]))
		j++;
	if (j + 2 >= len || src[j] != '-' || src[j + 1] != '-')
		return 0;
	ns = j;
	j += 2;
	while (j < len && gc_isident(src[j]))
		j++;
	nl = j - ns;

	/* Anything but the closing parenthesis means the author wrote a
	 * fallback (or something this does not understand); either way, leave
	 * it alone. */
	while (j < len && gc_isspace(src[j]))
		j++;
	if (j >= len || src[j] != ')')
		return 0;

	e = cp_atprop_find(src + ns, nl);
	if (e == NULL)
		return 0;

	if (cp_buf_add(rep, src + i, j - i) != 0 ||
	    cp_buf_add(rep, ",", 1) != 0 ||
	    cp_buf_add(rep, e->init, e->initlen) != 0 ||
	    cp_buf_add(rep, ")", 1) != 0)
		return 0;

	return j + 1;
}

char *nscss_rewrite_at_property(const char *src, size_t len, size_t *out_len)
{
	struct cp_buf out = { NULL, 0, 0 };
	size_t i = 0;
	int changed = 0;

	if (src == NULL || len == 0 || len > CP_MAX_SRC)
		return NULL;

	nscss_atprop_collect(src, len);

	if (g_atprop_n == 0)
		return NULL;
	if (cp_memstr_ci(src, len, "var(", 4) == NULL)
		return NULL;

	/* Pass two: give every fallback-less var() naming a registered
	 * property the registered initial. */
	i = 0;
	while (i < len) {
		char c = src[i];
		size_t j, ns, nl;
		const struct cp_atprop *e;

		if (c == '/' && i + 1 < len && src[i + 1] == '*') {
			size_t k = cp_skip_comment(src, len, i);

			if (cp_buf_add(&out, src + i, k - i) != 0)
				goto oom;
			i = k;
			continue;
		}
		if (c == '"' || c == 0x27) {
			size_t k = cp_skip_string(src, len, i);

			if (cp_buf_add(&out, src + i, k - i) != 0)
				goto oom;
			i = k;
			continue;
		}

		if ((c != 'v' && c != 'V') || i + 4 > len ||
		    strncasecmp(src + i, "var(", 4) != 0 ||
		    (i > 0 && gc_isident(src[i - 1]))) {
			if (cp_buf_add(&out, src + i, 1) != 0)
				goto oom;
			i++;
			continue;
		}

		j = i + 4;
		while (j < len && gc_isspace(src[j]))
			j++;
		if (j + 2 >= len || src[j] != '-' || src[j + 1] != '-') {
			if (cp_buf_add(&out, src + i, 4) != 0)
				goto oom;
			i += 4;
			continue;
		}
		ns = j;
		j += 2;
		while (j < len && gc_isident(src[j]))
			j++;
		nl = j - ns;

		/* Anything but the closing parenthesis here means the author
		 * wrote a fallback (or something this does not understand);
		 * either way, leave it alone. */
		while (j < len && gc_isspace(src[j]))
			j++;
		if (j >= len || src[j] != ')') {
			if (cp_buf_add(&out, src + i, 4) != 0)
				goto oom;
			i += 4;
			continue;
		}

		e = cp_atprop_find(src + ns, nl);
		if (e == NULL) {
			if (cp_buf_add(&out, src + i, 4) != 0)
				goto oom;
			i += 4;
			continue;
		}

		if (cp_buf_add(&out, src + i, j - i) != 0 ||
		    cp_buf_add(&out, ",", 1) != 0 ||
		    cp_buf_add(&out, e->init, e->initlen) != 0 ||
		    cp_buf_add(&out, ")", 1) != 0)
			goto oom;
		i = j + 1;
		changed = 1;
	}

	if (!changed) {
		free(out.data);
		return NULL;
	}

	*out_len = out.len;
	return out.data;	/* NUL-terminated */

oom:
	free(out.data);
	return NULL;
}

/* ---- which carried declarations count as supported ----------------------- */

bool nscss_carrier_supports(const char *name, const char *value)
{
	size_t i = 0;

	if (name == NULL || value == NULL)
		return false;

	if (strcasecmp(name, "grid-template-rows") != 0 &&
	    strcasecmp(name, "grid-template-columns") != 0)
		return false;

	while (value[i] == ' ' || value[i] == '\t')
		i++;
	if (strncasecmp(value + i, "subgrid", 7) != 0)
		return false;
	i += 7;
	while (value[i] == ' ' || value[i] == '\t')
		i++;

	/* The bare keyword only. `subgrid [line-names]` is not what
	 * cp_try_subgrid() carries either, so it is not supported. */
	return value[i] == '\0';
}

/* ---- declaration text, for the CSSOM supports() entry points ------------- */

/** Trim ASCII whitespace off both ends of [start, end). */
static void cp_trim_range(const char *s, size_t *start, size_t *end)
{
	while (*start < *end && (s[*start] == ' ' || s[*start] == '\t' ||
			s[*start] == '\r' || s[*start] == '\n' ||
			s[*start] == '\f'))
		(*start)++;
	while (*end > *start && (s[*end - 1] == ' ' || s[*end - 1] == '\t' ||
			s[*end - 1] == '\r' || s[*end - 1] == '\n' ||
			s[*end - 1] == '\f'))
		(*end)--;
}

/**
 * Offset of the first colon in [from, to) that is not nested or quoted,
 * or -1. An unterminated string swallows the rest and answers -1.
 */
static int cp_top_colon(const char *s, size_t from, size_t to)
{
	int depth = 0;
	size_t i;

	for (i = from; i < to; i++) {
		char c = s[i];

		if (c == '\\' && i + 1 < to) {
			i++;
		} else if (c == '"' || c == '\'') {
			char q = c;

			for (i++; i < to && s[i] != q; i++) {
				if (s[i] == '\\' && i + 1 < to)
					i++;
			}
			if (i >= to)
				return -1;
		} else if (c == '(' || c == '[' || c == '{') {
			depth++;
		} else if (c == ')' || c == ']' || c == '}') {
			depth--;
		} else if (c == ':' && depth == 0) {
			return (int) i;
		}
	}

	return -1;
}

/** Split [from, to) at its top-level colon; see nscss_decl_split(). */
static bool cp_split_range(const char *text, size_t from, size_t to,
		size_t *ns, size_t *ne, size_t *vs, size_t *ve)
{
	int colon = cp_top_colon(text, from, to);

	if (colon < 0)
		return false;

	*ns = from;
	*ne = (size_t) colon;
	*vs = (size_t) colon + 1;
	*ve = to;
	cp_trim_range(text, ns, ne);
	cp_trim_range(text, vs, ve);

	return *ne > *ns && *ve > *vs;
}

bool nscss_decl_split(const char *text, size_t *ns, size_t *ne,
		size_t *vs, size_t *ve)
{
	if (text == NULL)
		return false;

	return cp_split_range(text, 0, strlen(text), ns, ne, vs, ve);
}

bool nscss_paren_decl_split(const char *text, size_t *ns, size_t *ne,
		size_t *vs, size_t *ve)
{
	size_t start = 0, end, i;
	int depth = 0;

	if (text == NULL)
		return false;

	end = strlen(text);
	cp_trim_range(text, &start, &end);

	if (end - start < 3 || text[start] != '(' || text[end - 1] != ')')
		return false;

	/* The opening bracket must be the one the last byte closes, or this
	 * is two groups rather than one. */
	for (i = start; i < end; i++) {
		if (text[i] == '(')
			depth++;
		else if (text[i] == ')' && --depth == 0)
			break;
	}
	if (i != end - 1)
		return false;

	return cp_split_range(text, start + 1, end - 1, ns, ne, vs, ve);
}

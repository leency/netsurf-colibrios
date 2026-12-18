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


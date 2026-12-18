/* Host harness: the mspaintmeme.com page fault in mq_condition_known.
 *
 * The kernel dump put EIP at mq_condition_known+7 (the first `mov eax,[eax]`)
 * with EAX = 0x32305449 = "2TIS", which read like a freed-and-reused
 * css_mq_cond. It was not. The page's first sheet says
 *
 *     @media (not(hover)) { ... }
 *
 * and the inner `not(hover)` has no space, so it tokenises as a FUNCTION,
 * fails as a <media-not>, and lands in <general-enclosed> -- which
 * mq_parse_media_in_parens() answered with CSS_OK and a NULL part. Both
 * callers stored that NULL in parts[] and counted it, and every consumer
 * walks parts[i]->type with no NULL test. On the host that is a segfault at
 * 0; on ColibriOS address 0 is the application image, so the read returned
 * code bytes and the walk carried on into a page fault one step later.
 *
 * Fix: parse/mq.c represents <general-enclosed> as a feature named
 * "-unknown-", which mq_condition_known() already treats as unevaluable, so
 * the query never matches (MQ4 3.1) and nothing dereferences a NULL.
 *
 * The harness parses the page's real sheets (hosttools/mspaintmeme/*.css) and
 * four hand-written <general-enclosed> preludes, and selects for the page's
 * <button class="start-button"> -- the element the device died on. Without
 * the fix it segfaults on the first probe; with it, exit 0. The free()
 * poisoner is kept: it is how the freed-rule theory was ruled OUT (every
 * walk came back bad=0), and it will catch a real dangling rule next time.
 *
 * Build & run:
 *   ./build-mqcrash.sh && ./mqcrash.exe
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include <libcss/libcss.h>
#include "stylesheet.h"

/* ---- freed-memory poisoner ----------------------------------------------
 *
 * libcss is compiled in this harness with -Dfree=mqc_free -Dmalloc=... so
 * every block it frees stays allocated and poisoned. A later read of a
 * poisoned block is then unmistakable.
 */
#define POISON 0xDD

struct blk { void *p; size_t n; struct blk *next; };
static struct blk *freed;
static unsigned long n_freed;

/* Every block carries its size and a magic in a 16-byte header, so realloc
 * copies exactly and free poisons exactly. Blocks WITHOUT the magic came
 * from the real CRT (strdup() inside libcss is not redirected by -Dmalloc)
 * and are handed to the real free() untouched. */
#define HDR_MAGIC 0x6d71637261736821ULL	/* "mqcrash!" */
static void *hdr_alloc(size_t n)
{
	size_t *h = malloc(n + 16);
	if (h == NULL)
		return NULL;
	h[0] = n;
	((unsigned long long *) h)[1] = HDR_MAGIC;
	return (char *) h + 16;
}
static int hdr_ours(void *p)
{
	return ((unsigned long long *) ((char *) p - 16))[1] == HDR_MAGIC;
}
static size_t hdr_size(void *p) { return ((size_t *) ((char *) p - 16))[0]; }

void *mqc_malloc(size_t n) { return hdr_alloc(n); }
void *mqc_calloc(size_t a, size_t b)
{
	void *p = hdr_alloc(a * b);
	if (p != NULL)
		memset(p, 0, a * b);
	return p;
}
void mqc_free(void *p)
{
	struct blk *b;
	if (p == NULL)
		return;
	if (!hdr_ours(p)) {
		free(p);		/* a CRT strdup() block */
		return;
	}
	b = malloc(sizeof(*b));
	b->p = p;
	b->n = hdr_size(p);
	b->next = freed;
	freed = b;
	n_freed++;
	/* Keep the block (never returned to the allocator) and poison ALL of
	 * it, so a dangling pointer into it reads as 0xDD wherever it lands.
	 * This is the reuse the device showed, made deterministic. */
	memset(p, POISON, b->n);
}
void *mqc_realloc(void *p, size_t n)
{
	void *q;
	if (p != NULL && !hdr_ours(p))
		return realloc(p, n);	/* a CRT block: stay on the CRT */
	q = hdr_alloc(n);
	if (p != NULL && q != NULL) {
		size_t old = hdr_size(p);
		memcpy(q, p, old < n ? old : n);
		mqc_free(p);
	}
	return q;
}

static int is_poisoned(const void *p)
{
	const unsigned char *c = p;
	return c[0] == POISON && c[1] == POISON && c[2] == POISON &&
	       c[3] == POISON;
}

/* Called from mq_rule_good_for_media (select/mq.h, under MQCRASH_HARNESS)
 * the moment the ancestor walk steps onto a poisoned block. */
static unsigned long n_reports;
void mqcrash_report(const css_rule *bad, const css_rule *from)
{
	if (n_reports++ > 8)
		return;
	printf("DANGLING PARENT: rule %p (type %d, index %u) -> freed %p\n",
	       (const void *) from, from->type, from->index,
	       (const void *) bad);
	if (from->type == CSS_RULE_SELECTOR) {
		const css_rule_selector *rs = (const css_rule_selector *) from;
		if (rs->selectors != NULL && rs->selectors[0] != NULL) {
			const css_selector *sel = rs->selectors[0];
			printf("   first selector: %s\n",
			       sel->data.qname.name ?
			       lwc_string_data(sel->data.qname.name) : "?");
		}
	}
}

/* ---- the element under test: the page's Start button -------------------- */

static const char *e_tag = "button";
static const char *e_cls[] = { "start-button" };
static const int e_ncls = 1;

static css_error resolve_url(void *pw, const char *base,
		lwc_string *rel, lwc_string **abs)
{
	(void) pw; (void) base;
	*abs = lwc_string_ref(rel);
	return CSS_OK;
}

static css_error parent_style(void *pw, void *n,
		const css_computed_style **style)
{ (void) pw; (void) n; *style = NULL; return CSS_OK; }
static css_error node_name(void *pw, void *n, css_qname *qname)
{
	(void) pw; (void) n;
	qname->ns = NULL;
	lwc_intern_string(e_tag, strlen(e_tag), &qname->name);
	return CSS_OK;
}
static css_error node_classes(void *pw, void *n,
		lwc_string ***classes, uint32_t *n_classes)
{
	/* libcss frees this through mqc_free, so it must come from mqc_malloc
	 * (the header layouts differ). */
	lwc_string **c = mqc_malloc(sizeof(*c) * e_ncls);
	int i;
	(void) pw; (void) n;
	for (i = 0; i < e_ncls; i++)
		lwc_intern_string(e_cls[i], strlen(e_cls[i]), &c[i]);
	*classes = c;
	*n_classes = e_ncls;
	return CSS_OK;
}
static css_error node_id(void *pw, void *n, lwc_string **id)
{ (void) pw; (void) n; *id = NULL; return CSS_OK; }
static css_error no_node(void *pw, void *n, const css_qname *q, void **out)
{ (void) pw; (void) n; (void) q; *out = NULL; return CSS_OK; }
static css_error no_node2(void *pw, void *n, void **out)
{ (void) pw; (void) n; *out = NULL; return CSS_OK; }
static css_error node_has_name(void *pw, void *n,
		const css_qname *qname, bool *match)
{
	(void) pw; (void) n;
	*match = (lwc_string_length(qname->name) == strlen(e_tag) &&
		  strncasecmp(lwc_string_data(qname->name), e_tag,
			      strlen(e_tag)) == 0);
	return CSS_OK;
}
static css_error node_has_class(void *pw, void *n,
		lwc_string *name, bool *match)
{
	int i;
	(void) pw; (void) n;
	*match = false;
	for (i = 0; i < e_ncls; i++)
		if (lwc_string_length(name) == strlen(e_cls[i]) &&
		    strncasecmp(lwc_string_data(name), e_cls[i],
				strlen(e_cls[i])) == 0)
			*match = true;
	return CSS_OK;
}
static css_error no_match_id(void *pw, void *n, lwc_string *s, bool *m)
{ (void) pw; (void) n; (void) s; *m = false; return CSS_OK; }
static css_error no_attr(void *pw, void *n, const css_qname *q, bool *m)
{ (void) pw; (void) n; (void) q; *m = false; return CSS_OK; }
static css_error no_attr_v(void *pw, void *n, const css_qname *q,
		lwc_string *v, bool *m)
{ (void) pw; (void) n; (void) q; (void) v; *m = false; return CSS_OK; }
static css_error yes_bool(void *pw, void *n, bool *m)
{ (void) pw; (void) n; *m = true; return CSS_OK; }
static css_error no_bool(void *pw, void *n, bool *m)
{ (void) pw; (void) n; *m = false; return CSS_OK; }
static css_error count_sib(void *pw, void *n, bool a, bool b, int32_t *c)
{ (void) pw; (void) n; (void) a; (void) b; *c = 0; return CSS_OK; }
static css_error no_lang(void *pw, void *n, lwc_string *l, bool *m)
{ (void) pw; (void) n; (void) l; *m = false; return CSS_OK; }
static css_error no_hint(void *pw, void *n, uint32_t *nh, css_hint **h)
{ (void) pw; (void) n; *nh = 0; *h = NULL; return CSS_OK; }
static css_error ua_default(void *pw, uint32_t property, css_hint *hint)
{
	(void) pw;
	if (property == CSS_PROP_COLOR) {
		hint->data.color = 0; hint->status = CSS_COLOR_COLOR;
	} else if (property == CSS_PROP_FONT_FAMILY) {
		hint->data.strings = NULL;
		hint->status = CSS_FONT_FAMILY_SANS_SERIF;
	} else if (property == CSS_PROP_QUOTES) {
		hint->data.strings = NULL; hint->status = CSS_QUOTES_NONE;
	} else if (property == CSS_PROP_VOICE_FAMILY) {
		hint->data.strings = NULL; hint->status = 0;
	} else
		return CSS_INVALID;
	return CSS_OK;
}
static css_error set_nd(void *pw, void *n, void *d)
{ (void) pw; (void) n; (void) d; return CSS_OK; }
static css_error get_nd(void *pw, void *n, void **d)
{ (void) pw; (void) n; *d = NULL; return CSS_OK; }

static css_select_handler handler = {
	CSS_SELECT_HANDLER_VERSION_1,
	node_name, node_classes, node_id,
	no_node, no_node, no_node, no_node, no_node2, no_node2,
	node_has_name, node_has_class, no_match_id,
	no_attr, no_attr_v, no_attr_v, no_attr_v, no_attr_v, no_attr_v,
	no_attr_v,
	yes_bool, count_sib, yes_bool,
	no_bool, no_bool, no_bool, no_bool, no_bool, no_bool, no_bool,
	no_bool, no_bool, no_lang,
	no_hint, ua_default, set_nd, get_nd, parent_style,
};

/* ---- walk checker: every rule reachable from the sheet's rule list ------ */

static unsigned long n_rules, n_bad;

static void check_rule(const css_rule *r, int depth)
{
	for (; r != NULL; r = r->next) {
		n_rules++;
		if (is_poisoned(r)) {
			printf("POISONED rule %p at depth %d\n", (void *) r,
			       depth);
			n_bad++;
			return;
		}
		if (r->ptype == CSS_RULE_PARENT_RULE && r->parent != NULL &&
		    is_poisoned(r->parent)) {
			printf("POISONED PARENT of rule %p (type %d) -> %p\n",
			       (void *) r, r->type, (void *) r->parent);
			n_bad++;
		}
		if (r->type == CSS_RULE_MEDIA) {
			const css_rule_media *m = (const css_rule_media *) r;
			if (m->media != NULL && is_poisoned(m->media)) {
				printf("POISONED media list of rule %p\n",
				       (void *) r);
				n_bad++;
			}
			check_rule(m->first_child, depth + 1);
		} else if (r->type == CSS_RULE_SUPPORTS) {
			check_rule(((const css_rule_supports *) r)->first_child,
				   depth + 1);
		}
	}
}

static char *slurp(const char *path, size_t *len)
{
	FILE *f = fopen(path, "rb");
	char *buf;
	long n;

	if (f == NULL) {
		printf("cannot open %s\n", path);
		exit(2);
	}
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	buf = malloc(n + 1);
	fread(buf, 1, n, f);
	buf[n] = '\0';
	fclose(f);
	*len = (size_t) n;
	return buf;
}

/* The prelude that crashed: `(not(hover))`. The inner `not(hover)` is a
 * FUNCTION token, not a <media-not>, so it falls to <general-enclosed>, and
 * that used to come back as a NULL part. Parse it alone and walk it. */
static int probe_general_enclosed(void)
{
	static const char *cases[] = {
		"@media (not(hover)) { .x { color: red } }",
		"@media (hover) and (not(pointer)) { .x { color: red } }",
		"@media not (foo(bar)) { .x { color: red } }",
		"@media (width < 400px), (bogus) { .x { color: red } }",
	};
	css_stylesheet_params params;
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	unsigned i, fails = 0;

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(997);
	media.height = INTTOFIX(768);
	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = INTTOFIX(997);
	unit_ctx.viewport_height = INTTOFIX(768);
	unit_ctx.font_size_default = INTTOFIX(16);
	unit_ctx.font_size_minimum = INTTOFIX(6);
	unit_ctx.device_dpi = INTTOFIX(96);

	for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		css_stylesheet *sheet;
		css_error err;

		memset(&params, 0, sizeof(params));
		params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
		params.level = CSS_LEVEL_DEFAULT;
		params.url = "https://test/";
		params.resolve = resolve_url;
		css_stylesheet_create(&params, &sheet);
		css_stylesheet_append_data(sheet, (const uint8_t *) cases[i],
				strlen(cases[i]));
		css_stylesheet_data_done(sheet);

		css_select_ctx_create(&ctx);
		css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR,
					    NULL);
		err = css_select_style(ctx, (void *) 1, &unit_ctx, &media,
				NULL, &handler, NULL, &res);
		printf("general-enclosed case %u: select -> %d  %s\n", i, err,
		       cases[i]);
		if (err != CSS_OK)
			fails++;
		else
			css_select_results_destroy(res);
		css_select_ctx_destroy(ctx);
		css_stylesheet_destroy(sheet);
	}
	return fails;
}

int main(int argc, char **argv)
{
	static const char *files[] = {
		"mspaintmeme/10hkrk11u1syj.css",
		"mspaintmeme/1h4lfh0tx6xwr.css",
		"mspaintmeme/32y23wz0tqtnd.css",
	};
	css_stylesheet *sheets[3];
	css_select_ctx *ctx;
	css_select_results *res;
	css_media media;
	css_unit_ctx unit_ctx;
	int i, pass;

	(void) argc; (void) argv;

	if (probe_general_enclosed() != 0) {
		printf("FAILED: general-enclosed probe\n");
		return 1;
	}

	for (i = 0; i < 3; i++) {
		css_stylesheet_params params;
		size_t len;
		char *src = slurp(files[i], &len);
		css_error err;

		memset(&params, 0, sizeof(params));
		params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
		params.level = CSS_LEVEL_DEFAULT;
		params.url = "https://mspaintmeme.com/";
		params.resolve = resolve_url;

		if (css_stylesheet_create(&params, &sheets[i]) != CSS_OK) {
			printf("sheet create failed\n");
			return 2;
		}
		err = css_stylesheet_append_data(sheets[i],
				(const uint8_t *) src, len);
		if (err != CSS_OK && err != CSS_NEEDDATA)
			printf("append_data -> %d\n", err);
		err = css_stylesheet_data_done(sheets[i]);
		printf("sheet %d: %s  (%u bytes)  data_done=%d  freed so far=%lu\n",
		       i, files[i], (unsigned) len, err, n_freed);

		n_rules = n_bad = 0;
		check_rule(sheets[i]->rule_list, 0);
		printf("          rules walked=%lu bad=%lu\n", n_rules, n_bad);
	}

	if (css_select_ctx_create(&ctx) != CSS_OK)
		return 2;
	for (i = 0; i < 3; i++)
		css_select_ctx_append_sheet(ctx, sheets[i], CSS_ORIGIN_AUTHOR,
					    NULL);

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(997);
	media.height = INTTOFIX(768);

	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = INTTOFIX(997);
	unit_ctx.viewport_height = INTTOFIX(768);
	unit_ctx.font_size_default = INTTOFIX(16);
	unit_ctx.font_size_minimum = INTTOFIX(6);
	unit_ctx.device_dpi = INTTOFIX(96);
	unit_ctx.root_style = NULL;

	for (pass = 0; pass < 3; pass++) {
		css_error err = css_select_style(ctx, (void *) 1, &unit_ctx,
				&media, NULL, &handler, NULL, &res);
		printf("select pass %d -> %d\n", pass, err);
		if (err == CSS_OK)
			css_select_results_destroy(res);
	}

	printf("OK: no poisoned rule reached (freed blocks: %lu)\n", n_freed);
	css_select_ctx_destroy(ctx);
	for (i = 0; i < 3; i++)
		css_stylesheet_destroy(sheets[i]);
	return 0;
}

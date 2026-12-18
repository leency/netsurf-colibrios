/* cptrace with the FULL css.c rewrite chain, in css.c order, viewport 997.
 * Usage: cptrace2 <sheet.css> [marker]   (CPDUMP=<file> dumps chained result) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

char *nscss_resolve_custom_properties(const char *s, size_t l, size_t *o);
char *nscss_rewrite_inset(const char *s, size_t l, size_t *o);
char *nscss_rewrite_logical_props(const char *s, size_t l, size_t *o);
char *nscss_rewrite_intrinsic_max(const char *s, size_t l, size_t *o);
char *nscss_unwrap_supports(const char *s, size_t l, size_t *o);
char *nscss_rewrite_selector_compat(const char *s, size_t l, size_t *o);
char *nscss_rewrite_modern_selectors(const char *s, size_t l, size_t *o);
char *nscss_rewrite_hidden_idioms(const char *s, size_t l, size_t *o);
char *nscss_rewrite_aspect_spacers(const char *s, size_t l, size_t *o);
char *nscss_drop_shadow_selectors(const char *s, size_t l, size_t *o);
char *nscss_unwrap_container(const char *s, size_t l, int vp, size_t *o);
char *nscss_flatten_nested_media(const char *s, size_t l, int vp, size_t *o);
char *nscss_prune_media(const char *s, size_t l, int vp, size_t *o);
char *nscss_flatten_css_nesting(const char *s, size_t l, size_t *o);
char *nscss_rewrite_color_scheme(const char *s, size_t l, size_t *o);
char *nscss_rewrite_subgrid(const char *s, size_t l, size_t *o);
char *nscss_rewrite_filter_invert(const char *s, size_t l, size_t *o);
char *nscss_rewrite_translate(const char *s, size_t l, size_t *o);
char *nscss_rewrite_gradients(const char *s, size_t l, size_t *o);

#define VP 997
static char *w_container(const char *s, size_t l, size_t *o)
{ return nscss_unwrap_container(s, l, VP, o); }
static char *w_nmedia(const char *s, size_t l, size_t *o)
{ return nscss_flatten_nested_media(s, l, VP, o); }
static char *w_prune(const char *s, size_t l, size_t *o)
{ return nscss_prune_media(s, l, VP, o); }

typedef char *(*rw)(const char *, size_t, size_t *);
static struct { const char *name; rw fn; } passes[] = {
	{ "drop_shadow",       nscss_drop_shadow_selectors },
	{ "unwrap_supports",   nscss_unwrap_supports },
	{ "unwrap_container",  w_container },
	{ "flatten_nesting",   nscss_flatten_css_nesting },
	{ "nested_media",      w_nmedia },
	{ "prune_media",       w_prune },
	{ "color_scheme",      nscss_rewrite_color_scheme },
	{ "subgrid",           nscss_rewrite_subgrid },
	{ "modern_selectors",  nscss_rewrite_modern_selectors },
	{ "selector_compat",   nscss_rewrite_selector_compat },
	{ "aspect_spacers",    nscss_rewrite_aspect_spacers },
	{ "custom_props",      nscss_resolve_custom_properties },
	{ "filter_invert",     nscss_rewrite_filter_invert },
	{ "translate",         nscss_rewrite_translate },
	/* gradients pass lives in gradient.c with its own deps; irrelevant
	 * to paint properties, skipped here. */
	{ "logical_props",     nscss_rewrite_logical_props },
	{ "inset",             nscss_rewrite_inset },
	{ "intrinsic_max",     nscss_rewrite_intrinsic_max },
	{ "hidden_idioms",     nscss_rewrite_hidden_idioms },
	{ NULL, NULL }
};

static char *readall(const char *p, size_t *len)
{
	FILE *f = fopen(p, "rb");
	long sz; char *b;
	if (!f) return NULL;
	fseek(f, 0, SEEK_END); sz = ftell(f); fseek(f, 0, SEEK_SET);
	b = malloc(sz + 1); sz = fread(b, 1, sz, f); b[sz] = 0; fclose(f);
	*len = sz;
	return b;
}

int main(int argc, char **argv)
{
	size_t len;
	char *src;
	const char *marker = argc > 2 ? argv[2] : "fill:";
	int i;

	if (argc < 2) { printf("usage: cptrace2 <sheet.css> [marker]\n"); return 1; }
	src = readall(argv[1], &len);
	if (!src) { printf("cannot read %s\n", argv[1]); return 1; }
	printf("sheet %u bytes, marker \"%s\" present: %s\n\n",
		(unsigned) len, marker, strstr(src, marker) ? "yes" : "NO");

	{
		char *cur = src; size_t clen = len; int owned = 0;
		printf("-- chained (css.c order, vp=%d) --\n", VP);
		for (i = 0; passes[i].name; i++) {
			size_t olen = 0;
			char *out = passes[i].fn(cur, clen, &olen);
			if (out == NULL) continue;
			printf("%-18s %u -> %-8u marker: %s\n", passes[i].name,
				(unsigned) clen, (unsigned) olen,
				strstr(out, marker) ? "kept" : "*** LOST ***");
			if (owned) free(cur);
			cur = out; clen = olen; owned = 1;
		}
		if (getenv("CPDUMP")) {
			FILE *f = fopen(getenv("CPDUMP"), "wb");
			if (f) { fwrite(cur, 1, clen, f); fclose(f); }
		}
		{
			const char *b = strstr(cur, marker);
			printf("\n-- after --\n%.400s\n", b ? b - 200 : "(marker gone)");
		}
	}
	return 0;
}

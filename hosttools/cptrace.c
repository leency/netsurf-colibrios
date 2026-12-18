/* Which of NetSurf's CSS text rewrites drops a rule?
 *
 * Runs each nscss_rewrite_*() over a sheet, one at a time, and reports whether
 * a marker string survives. Used to find why hotline.ua's
 * `@media(max-width:1024.98px){.app-banner-content{...flex-direction:column;
 * ...min-height:550px}}` vanished while its siblings applied.
 */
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

typedef char *(*rw)(const char *, size_t, size_t *);

static struct { const char *name; rw fn; } passes[] = {
	{ "modern_selectors",  nscss_rewrite_modern_selectors },
	{ "selector_compat",   nscss_rewrite_selector_compat },
	{ "aspect_spacers",    nscss_rewrite_aspect_spacers },
	{ "logical_props",     nscss_rewrite_logical_props },
	{ "inset",             nscss_rewrite_inset },
	{ "intrinsic_max",     nscss_rewrite_intrinsic_max },
	{ "drop_shadow",       nscss_drop_shadow_selectors },
	{ "hidden_idioms",     nscss_rewrite_hidden_idioms },
	{ "unwrap_supports",   nscss_unwrap_supports },
	{ "custom_props",      nscss_resolve_custom_properties },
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
	const char *marker = argc > 2 ? argv[2] : "min-height:550px";
	int i;

	if (argc < 2) { printf("usage: cptrace <sheet.css> [marker]\n"); return 1; }
	src = readall(argv[1], &len);
	if (!src) { printf("cannot read %s\n", argv[1]); return 1; }
	printf("sheet %u bytes, marker \"%s\" present: %s\n\n",
		(unsigned) len, marker, strstr(src, marker) ? "yes" : "NO");

	/* each pass alone, over the original sheet */
	for (i = 0; passes[i].name; i++) {
		size_t olen = 0;
		char *out = passes[i].fn(src, len, &olen);
		if (out == NULL) {
			printf("%-18s (no change)\n", passes[i].name);
			continue;
		}
		printf("%-18s %u -> %-8u marker: %s\n", passes[i].name,
			(unsigned) len, (unsigned) olen,
			strstr(out, marker) ? "kept" : "*** LOST ***");
		free(out);
	}

	/* now chained, in the order css.c applies them */
	{
		char *cur = src; size_t clen = len; int owned = 0;
		printf("\n-- chained --\n");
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
		{	/* show the rule's own text, before and after */
			const char *a = strstr(src, marker);
			const char *b = strstr(cur, marker);
			printf("
-- before --
%.320s
", a ? a - 260 : "");
			printf("
-- after  --
%.320s
", b ? b - 260 : "");
		}
	}
	return 0;
}

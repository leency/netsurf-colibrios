/* Which rewrite pass eats an @media block's braces?
 * cptrace covers only the flat (src,len,out) passes; this runs the rest. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
char *nscss_drop_shadow_selectors(const char *s, size_t l, size_t *o);
char *nscss_unwrap_container(const char *s, size_t l, int vw, size_t *o);
char *nscss_flatten_nested_media(const char *s, size_t l, int vw, size_t *o);
char *nscss_flatten_css_nesting(const char *s, size_t l, size_t *o);
char *nscss_rewrite_color_scheme(const char *s, size_t l, size_t *o);
char *nscss_rewrite_filter_invert(const char *s, size_t l, size_t *o);
char *nscss_rewrite_translate(const char *s, size_t l, size_t *o);
static const char BAD[] = "399px) .csOpzq";
static void rep(const char *n, char *r, size_t rl, size_t in)
{
	if (r == NULL) { printf("%-22s (no change)\n", n); return; }
	{ size_t k; int hit = 0;
	  for (k = 0; k + sizeof(BAD) - 1 <= rl; k++)
		if (memcmp(r + k, BAD, sizeof(BAD) - 1) == 0) { hit = 1; break; }
	  printf("%-22s %u -> %u  %s\n", n, (unsigned) in, (unsigned) rl,
		hit ? "*** BRACES LOST ***" : ""); }
	free(r);
}
int main(int argc, char **argv)
{
	FILE *f = fopen(argv[1], "rb");
	long sz; char *s; size_t o = 0; char *r;
	fseek(f, 0, SEEK_END); sz = ftell(f); fseek(f, 0, SEEK_SET);
	s = malloc(sz + 1); fread(s, 1, sz, f); s[sz] = 0; fclose(f);
	r = nscss_drop_shadow_selectors(s, sz, &o); rep("drop_shadow_selectors", r, o, sz);
	r = nscss_unwrap_container(s, sz, 981, &o);  rep("unwrap_container", r, o, sz);
	r = nscss_flatten_nested_media(s, sz, 981, &o); rep("flatten_nested_media", r, o, sz);
	r = nscss_flatten_css_nesting(s, sz, &o);    rep("flatten_css_nesting", r, o, sz);
	r = nscss_rewrite_color_scheme(s, sz, &o);   rep("color_scheme", r, o, sz);
	r = nscss_rewrite_filter_invert(s, sz, &o);  rep("filter_invert", r, o, sz);
	r = nscss_rewrite_translate(s, sz, &o);      rep("translate", r, o, sz);
	return 0;
}

/* Host harness: the `color:transparent; text-shadow:<c>` rewrite.
 *
 * 98.css (and xp.css, and 7.css) paints a button label as a shadow under a
 * transparent glyph, so mspaintmeme.com's taskbar laid out "Start" and
 * "Winamp" and painted nothing. The pre-var walk turns that pair into a plain
 * `color`, and ONLY that pair -- a block whose text has a colour of its own
 * keeps it, because there the shadow is decoration.
 *
 * The cases below are the ones that decide the difference. Run with no
 * arguments for the table; pass a .css file to dump the rewritten sheet.
 *
 * Build & run (see build-tshadowtest.sh):
 *   ./build-tshadowtest.sh && ./tshadowtest.exe
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "content/handlers/css/customprops.h"

struct tcase {
	const char *name;
	const char *css;
	const char *want;	/* NULL: must not be rewritten */
};

static const struct tcase cases[] = {
	/* The idiom itself, as 98.css ships it. */
	{ "98css button",
	  "button,input[type=submit]{box-sizing:border-box;color:#0000;"
	  "text-shadow:0 0 #222;background:silver}",
	  "button,input[type=submit]{box-sizing:border-box;color:#0000;"
	  "text-shadow:0 0 #222;color:#222;background:silver}" },

	/* Spelt the long way, and with an offset shadow: still the only
	 * thing that could have been painted. */
	{ "transparent keyword",
	  "a{color:transparent;text-shadow:1px 1px #fff}",
	  "a{color:transparent;text-shadow:1px 1px #fff;color:#fff}" },
	{ "#rrggbbaa",
	  "a{color:#11223300;text-shadow:0 0 2px rgb(0,0,0)}",
	  "a{color:#11223300;text-shadow:0 0 2px rgb(0,0,0);color:rgb(0,0,0)}" },
	{ "rgba zero alpha",
	  "a{color:rgba(1,2,3,0);text-shadow:0 0 navy}",
	  "a{color:rgba(1,2,3,0);text-shadow:0 0 navy;color:navy}" },
	{ "-webkit-text-fill-color",
	  "a{-webkit-text-fill-color:#0000;text-shadow:0 0 #345}",
	  "a{color:#0000;text-shadow:0 0 #345;color:#345}" },
	{ "colour first in the shadow",
	  "a{color:#0000;text-shadow:#222 0 0}",
	  "a{color:#0000;text-shadow:#222 0 0;color:#222}" },
	{ "shadow list, first wins",
	  "a{color:#0000;text-shadow:0 0 #222,2px 2px #999}",
	  "a{color:#0000;text-shadow:0 0 #222,2px 2px #999;color:#222}" },

	/* Decoration over text that is already visible: hands off. */
	{ "opaque text keeps its colour",
	  "b span{color:#fff;text-shadow:1px 1px #000}", NULL },
	{ "no colour in the block at all",
	  "b span{text-shadow:1px 1px #000}", NULL },
	{ "black is not invisible",
	  "a{color:rgb(0,0,0);text-shadow:0 0 #f00}", NULL },
	{ "#000 is not invisible",
	  "a{color:#000;text-shadow:0 0 #f00}", NULL },
	{ "a colour set after the shadow wins on its own",
	  "a{color:#0000;text-shadow:0 0 #222;color:#f00}", NULL },

	/* Nothing to take from the shadow. */
	{ "text-shadow:none", "a{color:#0000;text-shadow:none}", NULL },
	{ "currentColor shadow", "a{color:#0000;text-shadow:0 0}", NULL },
	{ "var() shadow",
	  "a{color:#0000;text-shadow:2px 2px 0 var(--yellow)}", NULL },

	/* Not a declaration: a class named for the property, and the same
	 * text inside a value. */
	{ "class name", ".text-shadow-lg{color:#0000}", NULL },
	{ "inside a value", "a{color:#0000;font-family:text-shadow:x}", NULL }
};

static char *readall(const char *path, size_t *n)
{
	FILE *f = fopen(path, "rb");
	char *b;
	long sz;

	if (f == NULL)
		return NULL;
	fseek(f, 0, SEEK_END);
	sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	b = malloc(sz + 1);
	if (b == NULL) {
		fclose(f);
		return NULL;
	}
	*n = fread(b, 1, sz, f);
	b[*n] = 0;
	fclose(f);
	return b;
}

static char *run(const char *src, size_t len, size_t *out_len)
{
	unsigned int scan = nscss_prescan_sheet(src, len);

	return nscss_rewrite_prevar(src, len, scan, out_len);
}

int main(int argc, char **argv)
{
	unsigned int i;
	int bad = 0;

	if (argc > 1) {
		size_t len = 0, nl = 0;
		char *data = readall(argv[1], &len);
		char *r;

		if (data == NULL) {
			fprintf(stderr, "read fail\n");
			return 1;
		}
		r = run(data, len, &nl);
		fwrite(r != NULL ? r : data, 1, r != NULL ? nl : len, stdout);
		return 0;
	}

	for (i = 0; i != sizeof(cases) / sizeof(cases[0]); i++) {
		const struct tcase *c = &cases[i];
		size_t nl = 0;
		char *r = run(c->css, strlen(c->css), &nl);
		const char *got = r != NULL ? r : c->css;
		size_t gl = r != NULL ? nl : strlen(c->css);
		const char *want = c->want != NULL ? c->want : c->css;
		int ok = (gl == strlen(want) && memcmp(got, want, gl) == 0);

		printf("%-4s %-34s %.*s\n", ok ? "ok" : "FAIL", c->name,
				(int) gl, got);
		if (!ok) {
			printf("     want%*s%s\n", 31, "", want);
			bad++;
		}
		free(r);
	}

	printf("\n%s\n", bad == 0 ? "all ok" : "FAILURES");
	return bad != 0;
}

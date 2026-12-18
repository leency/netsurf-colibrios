/* Host harness for svg_sprite_extract(): does one <symbol> come out of a
 * sprite sheet as a standalone, correctly coloured SVG document?
 *
 * habr's icons are <svg><use xlink:href="/img/megazord-v28.svg#counter-rating">
 * over a 107 KB sheet of 138 symbols. Nothing about the cut depends on a
 * content, a fetch or a plotter, so it is checked here rather than by booting
 * ColibriOS and squinting at a screenshot.
 *
 * Build & run:
 *   ./build-spritetest.sh && ./spritetest.exe [sprite.svg symbol-id]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "image/svg_sprite.h"

static int fails;

static void ok(int cond, const char *what)
{
	printf("  %s %s\n", cond ? "ok  " : "FAIL", what);
	if (!cond)
		fails++;
}

/* Extract from a literal sheet and check the result against expectations. */
static char *cut(const char *sheet, const char *id, const char *fill,
		size_t *len)
{
	/* vbin/rootfill: the referring <svg>'s own viewBox and fill, which
	 * these cases do not exercise. */
	return svg_sprite_extract(sheet, strlen(sheet), id, fill, NULL, NULL,
			len);
}

static const char sheet[] =
	"<svg xmlns=\"http://www.w3.org/2000/svg\">\n"
	"  <defs>\n"
	"    <symbol id=\"close\" viewBox=\"0 0 24 24\">\n"
	"      <path d=\"M1 2\" stroke=\"currentColor\"/>\n"
	"    </symbol>\n"
	"    <symbol id=\"star\" viewBox=\"0 0 16 16\">\n"
	"      <path d=\"M3 4\"/>\n"
	"    </symbol>\n"
	"    <symbol id=\"empty\" viewBox=\"0 0 8 8\"/>\n"
	"    <g id=\"grouped\"><rect width=\"2\" height=\"2\"/></g>\n"
	"    <g id=\"tricky\"><glyph d=\"M5 6\"/></g>\n"
	"    <g id=\"nested\"><g fill=\"red\"><path d=\"M7 8\"/></g></g>\n"
	"    <symbol id=\"painted\"><path fill=\"url(#grad)\" d=\"M9 9\"/>"
			"</symbol>\n"
	"    <linearGradient id=\"grad\"><stop offset=\"0\"/>"
			"</linearGradient>\n"
	"  </defs>\n"
	"</svg>\n";

/* The other shape a fragment URL takes: one icon file that carries a light
 * and a dark variant, each a <g> pointing at the one <symbol> that draws it,
 * with a sheet saying which colour each variant is (webkit.org's search
 * glyph). Nothing here is a sprite; the fragment picks a VARIANT. */
static const char themed[] =
	"<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 23 22\">\n"
	"  <style>\n"
	"    g:not(:target) { display: none; }\n"
	"    #light { fill: hsl(255, 100%, 100%); }\n"
	"    #dark { fill: hsl(255, 0%, 0%); }\n"
	"  </style>\n"
	"  <defs><symbol id=\"glyph\"><path d=\"M2 3\"/></symbol></defs>\n"
	"  <g id=\"light\"><use href=\"#glyph\"></use></g>\n"
	"  <g id=\"dark\"><use href=\"#glyph\"></use></g>\n"
	"</svg>\n";

int main(int argc, char **argv)
{
	size_t len = 0;
	char *out;

	printf("svg sprite extraction:\n");

	out = cut(sheet, "close", "#a0b0c0", &len);
	ok(out != NULL, "known symbol is found");
	if (out != NULL) {
		ok(strncmp(out, "<svg ", 5) == 0, "wrapped in <svg>");
		ok(strstr(out, "viewBox=\"0 0 24 24\"") != NULL,
			"symbol's viewBox is carried over");
		ok(strstr(out, "fill=\"#a0b0c0\"") != NULL,
			"root fill is the referring colour");
		ok(strstr(out, "currentColor") == NULL,
			"currentColor is rewritten");
		ok(strstr(out, "stroke=\"#a0b0c0\"") != NULL,
			"...to the referring colour");
		ok(strstr(out, "M1 2") != NULL, "symbol's own path is kept");
		ok(strstr(out, "M3 4") == NULL, "the next symbol is not");
		ok(strstr(out, "</svg>") != NULL, "document is closed");
		ok(len == strlen(out), "reported length matches");
		free(out);
	}

	out = cut(sheet, "star", NULL, &len);
	ok(out != NULL && strstr(out, "fill=\"#000000\"") != NULL,
		"no colour given falls back to black");
	free(out);

	out = cut(sheet, "grouped", "#112233", &len);
	ok(out != NULL && strstr(out, "<rect") != NULL,
		"a <g> target works too");
	free(out);

	out = cut(sheet, "tricky", "#112233", &len);
	ok(out != NULL && strstr(out, "M5 6") != NULL,
		"</glyph> does not close a <g>");
	free(out);

	out = cut(sheet, "nested", "#112233", &len);
	ok(out != NULL && strstr(out, "M7 8") != NULL,
		"nested same-name child is kept whole");
	free(out);

	out = cut(sheet, "painted", "#112233", &len);
	ok(out != NULL && strstr(out, "<linearGradient id=\"grad\"") != NULL,
		"a referenced gradient travels with the symbol");
	ok(out != NULL && strstr(out, "M3 4") == NULL,
		"...and nothing else does");
	free(out);

	out = cut(themed, "dark", NULL, &len);
	ok(out != NULL, "a variant <g> is found");
	if (out != NULL) {
		ok(strstr(out, "viewBox=\"0 0 23 22\"") != NULL,
			"the document's viewBox stands in for the g's");
		ok(strstr(out, "<symbol id=\"glyph\"") != NULL,
			"the <use> target is carried over");
		ok(strstr(out, "M2 3") != NULL, "...with its path");
		ok(strstr(out, "#dark { fill") != NULL,
			"the sheet that colours the variant comes too");
		ok(strstr(out, "id=\"dark\"") != NULL,
			"the variant keeps the id the sheet selects on");
		free(out);
	}

	ok(cut(sheet, "nosuchicon", "#000000", &len) == NULL,
		"unknown id extracts nothing");
	ok(cut(sheet, "", "#000000", &len) == NULL,
		"empty id extracts nothing");
	ok(cut(sheet, "empty", "#000000", &len) == NULL,
		"self-closing symbol extracts nothing");
	/* "clos" must not match id="close": the pattern is the whole value. */
	ok(cut(sheet, "clos", "#000000", &len) == NULL,
		"id match is not a prefix match");

	/* Optional: run over the real sheet, e.g.
	 *   ./spritetest.exe megazord-v28.svg counter-rating */
	if (argc > 2) {
		FILE *f = fopen(argv[1], "rb");
		char *buf;
		long sz;

		if (f == NULL) {
			printf("cannot open %s\n", argv[1]);
			return 1;
		}
		fseek(f, 0, SEEK_END);
		sz = ftell(f);
		fseek(f, 0, SEEK_SET);
		buf = malloc(sz + 1);
		sz = (long) fread(buf, 1, sz, f);
		buf[sz] = '\0';
		fclose(f);

		printf("%s#%s:\n", argv[1], argv[2]);
		out = svg_sprite_extract(buf, (size_t) sz, argv[2],
				"#8c9aa5", NULL, NULL, &len);
		if (out == NULL) {
			printf("  FAIL not found\n");
			fails++;
		} else {
			printf("%s\n", out);
			free(out);
		}
		free(buf);
	}

	printf("\n%s (%d failure%s)\n", fails ? "FAILURES" : "PASS", fails,
			fails == 1 ? "" : "s");
	return fails != 0;
}

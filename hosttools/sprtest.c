/* svg_sprite_extract(): a sprite <symbol> with no viewBox of its own must
 * inherit the referring <svg>'s, or it is drawn at 1:1 in the icon box -- and
 * a `fill="none"` symbol must NOT be filled with the element's text colour,
 * or every stroked icon comes out a solid slab. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

char *svg_sprite_extract(const char *src, size_t srclen, const char *id,
		const char *fillin, const char *vbin, const char *rootfill,
		size_t *out_len);

static const char sheet[] =
	"<svg xmlns=\"http://www.w3.org/2000/svg\"><defs>"
	"<symbol id=\"plain\">"
	"<path d=\"M0 0h28v28H0z\" fill=\"currentColor\"/></symbol>"
	"<symbol id=\"own\" viewBox=\"0 0 10 10\">"
	"<path d=\"M0 0h10v10H0z\"/></symbol>"
	"<symbol id=\"stroked\" fill=\"none\">"
	"<path d=\"M0 0h28v28H0z\" stroke=\"currentColor\"/></symbol>"
	"</defs></svg>";

static int check(const char *name, const char *id, const char *vb,
		const char *rf, const char *want)
{
	size_t len = 0;
	char *out = svg_sprite_extract(sheet, sizeof(sheet) - 1, id,
			"#222222", vb, rf, &len);
	int ok;

	if (out == NULL) {
		printf("FAIL %s: no output\n", name);
		return 1;
	}
	ok = (strstr(out, want) != NULL);
	printf("%s %s: %.*s\n", ok ? "ok  " : "FAIL", name, (int) len, out);
	free(out);
	return ok ? 0 : 1;
}

int main(void)
{
	int bad = 0;

	/* The referrer's viewBox fills in for a symbol without one. */
	bad += check("inherit", "plain", "0 0 28 28", NULL,
			"viewBox=\"0 0 28 28\"");
	/* A negative-origin viewBox travels intact (investing's QR). */
	bad += check("negative", "plain", "-1 -1 31 31", NULL,
			"viewBox=\"-1 -1 31 31\"");
	/* The symbol's own viewBox wins. */
	bad += check("own-vb", "own", "0 0 28 28", NULL, "viewBox=\"0 0 10 10\"");
	/* No referrer viewBox: unchanged behaviour, none emitted. */
	{
		size_t len = 0;
		char *out = svg_sprite_extract(sheet, sizeof(sheet) - 1,
				"plain", "#222222", "", NULL, &len);
		if (out == NULL || strstr(out, "viewBox") != NULL) {
			printf("FAIL no-vb: viewBox appeared from nowhere\n");
			bad++;
		} else {
			printf("ok   no-vb: %.*s\n", (int) len, out);
		}
		free(out);
	}

	/* currentColor still resolves to the element's colour. */
	bad += check("colour", "plain", "0 0 28 28", NULL, "fill=\"#222222\"");
	/* A `fill="none"` symbol keeps its own fill, whatever the colour is:
	 * these are stroked outlines, not silhouettes. */
	bad += check("own-none", "stroked", "0 0 28 28", NULL, "fill=\"none\"");
	/* The referrer's fill applies when the symbol declares none. */
	bad += check("ref-none", "plain", "0 0 28 28", "none", "fill=\"none\"");
	/* ...but `currentColor` there means the element's colour, not the
	 * literal keyword. */
	bad += check("ref-cc", "plain", "0 0 28 28", "currentColor",
			"fill=\"#222222\"");

	printf(bad ? "FAILED %d\n" : "PASSED\n", bad);
	return bad != 0;
}

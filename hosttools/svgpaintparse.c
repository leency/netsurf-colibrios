/* Host harness: does an SVG `fill`/`stroke` presentation attribute parse into
 * the paint the cascade will carry?
 *
 * vimeo.com's navigation icons are lottie animations, and lottie-web spells
 * every shape's paint `fill="rgb(0,0,0)"`. Unparsed, the attribute never
 * became a presentational hint, so the site's `[&_path]:fill-current` could
 * not outrank it and every glyph stayed black -- invisible on the dark bar
 * at the bottom of the page. The `<rect fill="transparent">` lottie puts
 * behind each icon is the other half: unparsed, it took the group's colour
 * and painted the icon box solid.
 *
 * Only content/handlers/css/svg_paint.c is compiled in; nscss_parse_colour()
 * lives in hints.c, which wants a DOM, so it is stubbed here down to the two
 * spellings these cases use.
 *
 * Build & run:
 *   ./build-svgpaintparse.sh && ./svgpaintparse.exe
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <libcss/libcss.h>

#include "utils/errors.h"

#include "css/hints.h"

/* Stand-in for hints.c's named/hex parser: only what these cases need. */
bool nscss_parse_colour(const char *d, css_color *r)
{
	unsigned int a, b, c;

	if (strcmp(d, "red") == 0) {
		*r = 0xffff0000;
		return true;
	}
	if (d[0] == '#' && strlen(d) == 7 &&
			sscanf(d + 1, "%2x%2x%2x", &a, &b, &c) == 3) {
		*r = 0xff000000u | (a << 16) | (b << 8) | c;
		return true;
	}
	return false;
}

static int bad;

static void check(const char *in, int want_type, css_color want)
{
	css_color got = 0;
	uint8_t type = 0;
	bool ok = nscss_parse_svg_paint(in, &type, &got);

	if (want_type < 0) {
		printf("%-24s -> %s\n", in,
			ok ? "PARSED  FAIL" : "rejected");
		if (ok)
			bad = 1;
		return;
	}

	ok = ok && type == want_type && got == want;
	printf("%-24s -> type %d colour %08x %s\n", in, type,
		(unsigned) got, ok ? "ok" : "FAIL");
	if (!ok)
		bad = 1;
}

int main(void)
{
	check("none", CSS_FILL_NONE, 0);
	check("currentColor", CSS_FILL_CURRENT_COLOR, 0);
	check("transparent", CSS_FILL_COLOR, 0);
	check("  #ff0000  ", CSS_FILL_COLOR, 0xffff0000);
	check("red", CSS_FILL_COLOR, 0xffff0000);

	/* lottie's spelling, and the colour vimeo.com's bottom bar resolves
	 * currentColor to. */
	check("rgb(0,0,0)", CSS_FILL_COLOR, 0xff000000);
	check("rgb(250, 252, 253)", CSS_FILL_COLOR, 0xfffafcfd);

	check("rgb(100%, 0%, 0%)", CSS_FILL_COLOR, 0xffff0000);
	check("rgba(1, 2, 3, 0)", CSS_FILL_COLOR, 0x00010203);
	check("rgba(1,2,3,0.5)", CSS_FILL_COLOR, 0x80010203);
	check("rgb(1 2 3 / 50%)", CSS_FILL_COLOR, 0x80010203);
	check("rgb(300, -4, 3)", CSS_FILL_COLOR, 0xffff0003);

	/* Nothing the cascade can carry: svg_inline.c must leave these
	 * attributes exactly where they are. */
	check("url(#SVGID_1_)", -1, 0);
	check("var(--brand)", -1, 0);
	check("context-fill", -1, 0);
	check("rgb(1,2)", -1, 0);
	check("", -1, 0);

	printf("%s\n", bad ? "FAILURES" : "all ok");
	return bad;
}

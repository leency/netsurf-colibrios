/* Host harness: answer browserscore.dev's questions without booting anything.
 *
 * browserscore decides what an engine supports almost entirely through
 * CSS.supports() -- see supports/src/types/css/{property,value,selector}.js:
 *
 *   property   CSS.supports(prop, 'inherit')      -> "(prop: inherit)"
 *   value      CSS.supports(prop, value)          -> "(prop: value)"
 *   selector   CSS.supports('selector(' + s + ')')
 *
 * The binding (CSS.bnd) turns each of those into exactly one css_supports()
 * call, so the same call answered here is the same answer the device gives.
 * That makes the whole CSS half of the suite auditable offline, which matters:
 * one run in the VM costs a boot and yields a single number, and the number
 * does not say which property was missing.
 *
 * Build with build-bstest.sh. Input is a TSV on stdin or in a file, one probe
 * per line:
 *
 *   p<TAB>id<TAB>property                 property support
 *   v<TAB>id<TAB>property<TAB>value       value support
 *   s<TAB>id<TAB>selector                 selector support
 *   c<TAB>id<TAB>condition                raw condition, verbatim
 *
 * Output is the same line with a leading `1 ` or `0 `, so the caller can join
 * on `id` and bucket however it likes. Anything the parser rejects outright
 * (CSS_INVALID: not a condition at all) prints `0` too -- that is what the
 * binding does, and the point here is to mirror the binding.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <libcss/libcss.h>
#include <libcss/query.h>

/* The real one resolves `buttonface` and friends against the frontend's
 * palette. Whether a system colour parses changes the answer for a handful of
 * colour probes, so refusing them all would understate the engine slightly --
 * but the port's palette is not linked here. Accept the CSS2 system colour
 * names as a fixed mid-grey: what is being measured is whether the *name* is
 * recognised, not what it resolves to. */
/* The browser's resolver (desktop/system_colour.c) answers only the CSS 2
 * system colour names its options table carries; an unknown identifier is
 * not a colour. Answering every ident here made `border-top: solid red`
 * parse `solid` as a colour in @supports and fail the probe. */
static css_error sys_colour(void *pw, lwc_string *name, css_color *colour)
{
	static const char *const names[] = {
		"activeborder", "activecaption", "appworkspace", "background",
		"buttonface", "buttonhighlight", "buttonshadow", "buttontext",
		"captiontext", "graytext", "highlight", "highlighttext",
		"inactiveborder", "inactivecaption", "inactivecaptiontext",
		"infobackground", "infotext", "menu", "menutext", "scrollbar",
		"threeddarkshadow", "threedface", "threedhighlight",
		"threedlightshadow", "threedshadow", "window", "windowframe",
		"windowtext", NULL };
	const char *s = lwc_string_data(name);
	size_t len = lwc_string_length(name);
	int i;

	(void) pw;

	for (i = 0; names[i] != NULL; i++) {
		if (strlen(names[i]) == len && strncasecmp(names[i], s, len) == 0) {
			*colour = 0xff808080;
			return CSS_OK;
		}
	}

	return CSS_INVALID;
}

static int probe(const char *cond)
{
	bool result = false;

	if (css_supports(cond, strlen(cond), sys_colour, NULL, &result) != CSS_OK)
		return 0;

	return result ? 1 : 0;
}

/* strtok() on tabs, but keeping empty fields, which strtok folds away. */
static int split(char *line, char *field[], int max)
{
	int n = 0;

	field[n++] = line;

	while (*line != '\0' && n < max) {
		if (*line == '\t') {
			*line = '\0';
			field[n++] = line + 1;
		}
		line++;
	}

	while (*line != '\0')
		line++;

	return n;
}

int main(int argc, char **argv)
{
	static char line[8192];
	static char cond[8192];
	FILE *in = stdin;
	int total = 0, ok = 0;

	if (argc > 1) {
		in = fopen(argv[1], "rb");
		if (in == NULL) {
			fprintf(stderr, "cannot open %s\n", argv[1]);
			return 1;
		}
	}

	while (fgets(line, sizeof(line), in) != NULL) {
		char *field[8];
		int n, res;
		size_t len = strlen(line);

		while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
			line[--len] = '\0';

		if (len == 0)
			continue;

		n = split(line, field, 8);

		if (n < 3)
			continue;

		switch (field[0][0]) {
		case 'p':
			snprintf(cond, sizeof(cond), "(%s: inherit)", field[2]);
			break;
		case 'v':
			if (n < 4)
				continue;
			snprintf(cond, sizeof(cond), "(%s: %s)", field[2],
				 field[3]);
			break;
		case 's':
			snprintf(cond, sizeof(cond), "selector(%s)", field[2]);
			break;
		case 'c':
			snprintf(cond, sizeof(cond), "%s", field[2]);
			break;
		default:
			continue;
		}

		res = probe(cond);
		total++;
		ok += res;

		printf("%d\t%s\t%s\t%s\n", res, field[0], field[1], cond);
	}

	if (in != stdin)
		fclose(in);

	fprintf(stderr, "bstest: %d/%d supported\n", ok, total);

	return 0;
}

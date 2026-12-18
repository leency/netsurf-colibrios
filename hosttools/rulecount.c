/* Count what libcss actually keeps from a stylesheet.
 *
 * A sheet that parses "fine" but loses most of its rules looks identical from
 * the outside; this prints the retained rule/selector counts so an unstyled
 * page can be pinned on the parser (or cleared of it) without booting.
 *
 *   ./rulecount.exe <sheet.css>
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <libcss/libcss.h>
#include "stylesheet.h"

static css_error resolve_url(void *pw, const char *base,
		lwc_string *rel, lwc_string **abs)
{
	(void) pw; (void) base;
	*abs = lwc_string_ref(rel);
	return CSS_OK;
}

/* Rules nested in a grouping rule (@media, @supports, and now @layer) are not
 * on sheet->rule_list, so a flat walk reports zero for a Tailwind sheet whose
 * every rule sits inside one. */
static void count_rules(css_rule *list, unsigned *nsel, unsigned *nselectors,
		unsigned *nother)
{
	css_rule *r;

	for (r = list; r != NULL; r = r->next) {
		if (r->type == CSS_RULE_SELECTOR) {
			(*nsel)++;
			*nselectors += r->items;
		} else {
			(*nother)++;
		}

		if (r->type == CSS_RULE_MEDIA) {
			count_rules(((css_rule_media *) r)->first_child,
					nsel, nselectors, nother);
		} else if (r->type == CSS_RULE_SUPPORTS) {
			count_rules(((css_rule_supports *) r)->first_child,
					nsel, nselectors, nother);
		}
	}
}

int main(int argc, char **argv)
{
	css_stylesheet_params p;
	css_stylesheet *sheet;
	css_rule *r;
	FILE *f;
	long sz;
	char *src;
	size_t ssz = 0;
	unsigned nsel = 0, nother = 0, nselectors = 0;

	if (argc < 2) {
		printf("usage: rulecount <sheet.css>\n");
		return 1;
	}

	f = fopen(argv[1], "rb");
	if (f == NULL) {
		printf("cannot open %s\n", argv[1]);
		return 1;
	}
	fseek(f, 0, SEEK_END);
	sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	src = malloc(sz + 1);
	if (fread(src, 1, sz, f) != (size_t) sz)
		return 1;
	src[sz] = '\0';
	fclose(f);

	memset(&p, 0, sizeof(p));
	p.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	p.level = CSS_LEVEL_DEFAULT;
	p.url = "http://test/";
	p.resolve = resolve_url;

	css_stylesheet_create(&p, &sheet);
	css_stylesheet_append_data(sheet, (const uint8_t *) src, sz);
	css_stylesheet_data_done(sheet);
	css_stylesheet_size(sheet, &ssz);

	count_rules(sheet->rule_list, &nsel, &nselectors, &nother);

	printf("%s: src=%ld kept=%u selector-rules=%u selectors=%u "
		"other-rules=%u\n", argv[1], sz, (unsigned) ssz, nsel,
		nselectors, nother);
	return 0;
}

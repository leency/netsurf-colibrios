#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <libcss/libcss.h>
#include "stylesheet.h"
static css_error resolve_url(void *pw, const char *base,
		lwc_string *rel, lwc_string **abs)
{ (void)pw;(void)base; *abs = lwc_string_ref(rel); return CSS_OK; }
static void dump(const char *text)
{
	css_stylesheet_params p;
	css_stylesheet *sheet;
	css_rule *r;
	memset(&p, 0, sizeof(p));
	p.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	p.level = CSS_LEVEL_DEFAULT;
	p.url = "http://test/";
	p.resolve = resolve_url;
	css_stylesheet_create(&p, &sheet);
	css_stylesheet_append_data(sheet, (const uint8_t *)text, strlen(text));
	css_stylesheet_data_done(sheet);
	printf("sheet: %s\n", text);
	for (r = sheet->rule_list; r != NULL; r = r->next) {
		uint32_t i;
		if (r->type != CSS_RULE_SELECTOR) continue;
		for (i = 0; i < r->items; i++) {
			css_selector *s = ((css_rule_selector *)r)->selectors[i];
			css_selector_detail *d = &s->data;
			for (;;) {
				printf("  detail type=%u neg=%u name='%.*s'", d->type, (unsigned) d->negate,
					(int)lwc_string_length(d->qname.name),
					lwc_string_data(d->qname.name));
				if (d->value_type == CSS_SELECTOR_DETAIL_VALUE_STRING &&
						d->value.string != NULL)
					printf(" value='%.*s'",
						(int)lwc_string_length(d->value.string),
						lwc_string_data(d->value.string));
				printf("\n");
				if (!d->next) break;
				d++;
			}
		}
	}
	printf("\n");
}
int main(int argc, char **argv)
{
	if (argc > 1) { int i, r; for (r = 0; r < 8; r++) for (i = 1; i < argc; i++) dump(argv[i]); return 0; }
	dump(".a\x5c:b{width:9px}");
	dump(".ab{width:9px}");
	dump(".\x5c[a\x5c]{width:9px}");
	dump(".size-\x5c(--foo\x5c){width:9px}");
	return 0;
}

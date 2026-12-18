/* Parse a stylesheet and hex-dump each rule's style bytecode. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <libcss/libcss.h>
#include "stylesheet.h"
#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"

static css_error resolve_url(void *pw, const char *base,
		lwc_string *rel, lwc_string **abs)
{
	(void) pw; (void) base;
	*abs = lwc_string_ref(rel);
	return CSS_OK;
}

int main(int argc, char **argv)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	FILE *f;
	char buf[65536];
	size_t n;
	const css_rule *rule;

	if (argc < 2) { printf("usage: bcdump <css>\n"); return 1; }
	f = fopen(argv[1], "rb");
	if (f == NULL) { printf("no file\n"); return 1; }
	n = fread(buf, 1, sizeof(buf), f);
	fclose(f);

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.charset = "UTF-8";
	params.url = "test";
	params.title = "test";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK)
		return 2;
	if (css_stylesheet_append_data(sheet, (const uint8_t *) buf, n)
			!= CSS_OK && 1) { /* needs-data is fine */ }
	if (css_stylesheet_data_done(sheet) != CSS_OK)
		{ printf("data_done failed\n"); return 3; }

	for (rule = sheet->rule_list; rule != NULL; rule = rule->next) {
		if (rule->type != CSS_RULE_SELECTOR)
			continue;
		css_rule_selector *sr = (css_rule_selector *) rule;
		css_style *st = sr->style;
		printf("rule: style=%p\n", (void *) st);
		if (st == NULL)
			continue;
		printf("  used=%u bytecode:", st->used);
		for (uint32_t i = 0; i < st->used; i++)
			printf(" %08x", st->bytecode[i]);
		printf("\n");
		if (st->used > 0) {
			css_code_t op = st->bytecode[0];
			printf("  opcode=%u flags=%u value=%u\n",
			       (unsigned) getOpcode(op),
			       (unsigned) getFlags(op),
			       (unsigned) getValue(op));
		}
	}
	return 0;
}

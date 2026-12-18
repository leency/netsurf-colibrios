/* Host harness: did a rule survive into the COMPILED sheet, and under which
 * @media?
 *
 * rulecount.exe says how many rules libcss kept, not WHICH. hellomagazine's
 * `@media(min-width:48rem){.he-blTi .he-blTiHe{font-size:70px}}` has no effect
 * on the device while a `top:3.5rem` rule from another block with the same
 * condition does, so the question is whether the declaration is lost in the
 * parser or in the cascade.
 *
 *   ./medsel.exe <sheet.css> <class> [opcode]
 * Prints every selector rule whose chain mentions <class>, its nesting depth
 * in @media/@layer groups, its index, and (with <opcode>) whether its
 * bytecode carries that property opcode.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <libcss/libcss.h>
#include "stylesheet.h"
#include "bytecode/bytecode.h"

static css_error resolve_url(void *pw, const char *base,
		lwc_string *rel, lwc_string **abs)
{ (void) pw; (void) base; *abs = lwc_string_ref(rel); return CSS_OK; }

static const char *g_cls;
static int g_op = -1;
static int hits;

static bool chain_mentions(const css_selector *s, const char *cls)
{
	const css_selector *c;

	for (c = s; c != NULL; c = c->combinator) {
		const css_selector_detail *d = &c->data;

		for (;;) {
			if (d->qname.name != NULL &&
			    lwc_string_length(d->qname.name) == strlen(cls) &&
			    memcmp(lwc_string_data(d->qname.name), cls,
					strlen(cls)) == 0)
				return true;
			if (d->value_type == CSS_SELECTOR_DETAIL_VALUE_STRING &&
			    d->value.string != NULL &&
			    lwc_string_length(d->value.string) == strlen(cls) &&
			    memcmp(lwc_string_data(d->value.string), cls,
					strlen(cls)) == 0)
				return true;
			if (!d->next) break;
			d++;
		}
	}
	return false;
}

static int has_opcode(const css_rule_selector *rs, int op)
{
	const css_style *st = rs->style;

	if (st == NULL || st->used == 0) return -1;
	return (int) getOpcode(st->bytecode[0]) == op;
}

static void walk(css_rule *list, int depth, const char *why)
{
	css_rule *r;

	for (r = list; r != NULL; r = r->next) {
		if (r->type == CSS_RULE_MEDIA) {
			css_rule_media *m = (css_rule_media *) r;
			char lbl[64];

			snprintf(lbl, sizeof(lbl), "%s%s", why,
				m->is_layer ? " @layer" : " @media");
			walk(m->first_child, depth + 1, lbl);
			continue;
		}
		if (r->type != CSS_RULE_SELECTOR) continue;
		{
			css_rule_selector *rs = (css_rule_selector *) r;
			uint32_t i;

			for (i = 0; i < r->items; i++) {
				if (!chain_mentions(rs->selectors[i], g_cls))
					continue;
				hits++;
				{
					css_rule *up = r;
					char anc[128];
					int k = 0;

					anc[0] = 0;
					while (up->ptype == CSS_RULE_PARENT_RULE &&
					       up->parent != NULL && k++ < 6) {
						css_rule *pr = up->parent;
						if (pr->type == CSS_RULE_MEDIA) {
							css_rule_media *m =
							  (css_rule_media *) pr;
							strncat(anc, m->is_layer ?
								" <@layer" : " <@media",
								sizeof(anc) - strlen(anc) - 1);
						} else {
							strncat(anc, " <rule",
								sizeof(anc) - strlen(anc) - 1);
						}
						up = pr;
					}
					printf("idx=%-6u%s  items=%u",
						(unsigned) r->index,
						anc[0] ? anc : "  (top level)",
						(unsigned) r->items);
				}
				if (g_op >= 0)
					printf("  first-opcode-is-%d: %d",
						g_op, has_opcode(rs, g_op));
				printf("\n");
				break;
			}
		}
	}
}

int main(int argc, char **argv)
{
	css_stylesheet_params p;
	css_stylesheet *sheet;
	FILE *f;
	char *src;
	long sz;
	size_t n;

	if (argc < 3) {
		fprintf(stderr, "usage: medsel <sheet.css> <class> [opcode]\n");
		return 1;
	}
	g_cls = argv[2];
	if (argc > 3) g_op = atoi(argv[3]);

	f = fopen(argv[1], "rb");
	if (f == NULL) { perror(argv[1]); return 2; }
	fseek(f, 0, SEEK_END); sz = ftell(f); fseek(f, 0, SEEK_SET);
	src = malloc(sz + 1);
	n = fread(src, 1, sz, f);
	src[n] = 0;
	fclose(f);

	memset(&p, 0, sizeof(p));
	p.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	p.level = CSS_LEVEL_DEFAULT;
	p.url = "http://test/";
	p.resolve = resolve_url;
	css_stylesheet_create(&p, &sheet);
	css_stylesheet_append_data(sheet, (const uint8_t *) src, n);
	css_stylesheet_data_done(sheet);

	{
		css_rule *r;
		int nmedia = 0, nlayer = 0, nkids = 0, nsel = 0, nempty = 0;

		for (r = sheet->rule_list; r != NULL; r = r->next) {
			if (r->type == CSS_RULE_MEDIA) {
				css_rule_media *m = (css_rule_media *) r;
				css_rule *k;
				int c = 0;

				if (m->is_layer) nlayer++; else nmedia++;
				for (k = m->first_child; k != NULL; k = k->next)
					c++;
				if (c == 0) nempty++;
				nkids += c;
			} else if (r->type == CSS_RULE_SELECTOR) nsel++;
		}
		printf("top-level: %d selector rules, %d @media (%d empty), "
			"%d @layer, %d children total
",
			nsel, nmedia, nempty, nlayer, nkids);
	}
	walk(sheet->rule_list, 0, "");
	printf("%d rules mention .%s\n", hits, g_cls);
	return 0;
}

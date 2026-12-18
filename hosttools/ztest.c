/* Host harness: does `z-index` survive the parser with its value intact?
 *
 * pcworld.com's burger menu stacks `#MenuAside { z-index: 99999999 }` over
 * `.MenuOverlay { z-index: 99999998 }`. The bytecode used to carry the
 * integer as a css_fixed (22.10), which saturates at 2097151 -- so BOTH
 * arrived as the same level, the tie broke on tree order, and the dimming
 * overlay (later in the DOM) painted on top of the menu.
 *
 * This reads the compiled bytecode word straight out of each rule's
 * css_style, which is exactly what css__cascade_z_index() then reads.
 *
 * Build & run:
 *   ./build-ztest.sh && ./ztest.exe
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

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

static int failures;

/* Compile `selector { z-index: <text> }` and return the integer the cascade
 * would read, or `absent` when the declaration did not survive parsing. */
static int32_t parsed_z_index(const char *text, bool *present)
{
	char src[256];
	css_stylesheet_params params;
	css_stylesheet *sheet = NULL;
	css_rule *rule;
	css_style *style;
	uint32_t i;

	*present = false;

	snprintf(src, sizeof(src), "a { z-index: %s }", text);

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://example.com/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK)
		return 0;
	css_stylesheet_append_data(sheet, (const uint8_t *) src, strlen(src));
	css_stylesheet_data_done(sheet);

	rule = sheet->rule_list;
	if (rule == NULL || rule->type != CSS_RULE_SELECTOR) {
		css_stylesheet_destroy(sheet);
		return 0;
	}

	style = ((css_rule_selector *) rule)->style;
	if (style == NULL || style->bytecode == NULL) {
		css_stylesheet_destroy(sheet);
		return 0;
	}
	for (i = 0; i < style->used; i++) {
		uint32_t opv = style->bytecode[i];

		if (getOpcode(opv) == CSS_PROP_Z_INDEX &&
				hasFlagValue(opv) == false &&
				getValue(opv) == Z_INDEX_SET) {
			int32_t z = (int32_t) style->bytecode[i + 1];

			css_stylesheet_destroy(sheet);
			*present = true;
			return z;
		}
	}

	css_stylesheet_destroy(sheet);
	return 0;
}

static void expect(const char *text, bool want_present, int32_t want)
{
	bool present;
	int32_t got = parsed_z_index(text, &present);

	if (present != want_present || (present && got != want)) {
		printf("FAIL z-index: %-14s -> %s%d (want %s%d)\n", text,
				present ? "" : "absent:", (int) got,
				want_present ? "" : "absent:", (int) want);
		failures++;
	} else {
		printf("ok   z-index: %-14s -> %s\n", text,
				present ? "set" : "absent");
	}
}

int main(void)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	/* The pcworld pair: distinct values, and they must stay distinct. */
	expect("99999999", true, 99999999);
	expect("99999998", true, 99999998);

	/* Ordinary values are unscaled -- not multiplied by 1024. */
	expect("0", true, 0);
	expect("1", true, 1);
	expect("10", true, 10);
	expect("-1", true, -1);
	expect("+7", true, 7);
	expect("-99999999", true, -99999999);

	/* Past int32 both ways, clamped rather than wrapped or dropped.
	 * `.wp-lightbox-overlay` on pcworld writes 9999999999. */
	expect("9999999999", true, 2147483647);
	expect("-9999999999", true, -2147483647 - 1);

	/* auto / junk carry no SET word. */
	expect("auto", false, 0);
	expect("1.5", false, 0);
	expect("12px", false, 0);
	expect("banana", false, 0);

	/* calc() still resolves, rounded to nearest (tv.apple.com's scrims). */
	expect("calc(3 - 1)", true, 2);

	printf("%s (%d failure%s)\n", failures ? "FAILED" : "PASSED",
			failures, failures == 1 ? "" : "s");
	return failures != 0;
}

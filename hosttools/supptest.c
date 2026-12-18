/*
 * Host harness for css_supports() -- libcss's own @supports evaluator, which
 * is the thing every CSSOM feature test on this port ultimately asks.
 * `element.style` assignment, `CSS.supports()` and an `@supports` prelude in
 * a real sheet all route into it (src/query.c), so what it answers here is
 * what a page sees.
 *
 * Written for discuss.codemirror.net: Discourse's browser-detect-*.js gates
 * its ENTIRE boot on three CSS probes and serves the crawler HTML to anything
 * that fails one. Two of the three were already true down here -- the bug was
 * in the polyfill's one-argument CSS.supports() form, which never reached
 * this code at all (tests/csssupports.html covers that side). The third,
 * `subgrid`, is deliberately still false; see below.
 *
 * Build & run: ./build-supptest.sh && ./supptest.exe
 */
#include <stdio.h>
#include <string.h>

#include <libcss/libcss.h>
#include <libcss/query.h>

static int fails = 0;

enum want { WANT_FALSE = 0, WANT_TRUE = 1, WANT_ERROR = 2 };

static void expect(const char *cond, enum want want, const char *why)
{
	bool r = false;
	css_error e = css_supports(cond, strlen(cond), NULL, NULL, &r);
	enum want got = (e != CSS_OK) ? WANT_ERROR :
			(r ? WANT_TRUE : WANT_FALSE);
	static const char *const name[] = { "false", "true", "ERROR" };

	printf("  %-36s -> %-5s%s\n", cond, name[got],
			got == want ? "" : "   *** FAIL");
	if (got != want) {
		printf("      wanted %s: %s\n", name[want], why);
		fails++;
	}
}

int main(void)
{
	printf("Discourse's browser-detect probes:\n");
	/* CSS Sizing 4: <number> alone is a ratio with an implied /1. */
	expect("(aspect-ratio: 1)", WANT_TRUE,
		"libcss parses aspect-ratio and layout applies it");
	/* CSS Color 5 relative colour syntax. */
	expect("(color: hsl(from white h s l))", WANT_TRUE,
		"the colour parser understands the `from` form");
	/* The one that is still false, ON PURPOSE. libcss has no `subgrid`
	 * value, and it must not grow one here: an @supports block in a SHEET
	 * hangs its whole contents on this answer, and eBay's "Today's Deals"
	 * carousel is inside one whose six `minmax(0, auto)` rows all size to
	 * 0 when it is let through (css.c, "Step 0.5 RETIRED"). The engine
	 * does apply the DECLARATION -- through the --ns-subgrid-* carrier
	 * css.c mints and layout_grid.c reads -- so the CSSOM question is
	 * answered yes one level up, in kos_style_subgrid()
	 * (CSSStyleDeclaration.bnd). These two answers differ deliberately;
	 * this line is the guard on the sheet-level one. */
	expect("(grid-template-rows: subgrid)", WANT_FALSE,
		"a sheet's @supports block must stay dropped -- see ebay");
	expect("(grid-template-columns: subgrid)", WANT_FALSE,
		"same, on the other axis");

	printf("\nneighbours, so a change above is not a change everywhere:\n");
	expect("(aspect-ratio: 1/1)", WANT_TRUE, "the explicit ratio form");
	expect("(aspect-ratio: auto)", WANT_TRUE, "the initial value");
	expect("(aspect-ratio: 1 / )", WANT_FALSE, "a ratio with no denominator");
	expect("(aspect-ratio: -1)", WANT_FALSE, "negative ratios are invalid");
	expect("(color: rgb(from var(--x) r g b))", WANT_TRUE,
		"relative colour over a var() origin");
	expect("(color: nonsense(1 2 3))", WANT_FALSE,
		"an unknown colour function is not a colour");
	expect("(grid-template-rows: subgrid [a])", WANT_FALSE,
		"not even the line-name form is carried");
	expect("(display: grid)", WANT_TRUE, "the engine lays grids out");
	expect("(width: 1px)", WANT_TRUE, "a plain length");
	expect("(bogus-prop: 1)", WANT_FALSE, "an unknown property");
	expect("(width: bogus)", WANT_FALSE, "a known property, bad value");

	/* CSS Text 3 `text-justify`, parse-only (select/properties/
	 * text_justify.c is the no-op). Firefox -- whose property surface we
	 * answer with, see content/handlers/css/fxprops.c -- supports it, so
	 * true here is the answer the claimed UA gives. `distribute` is the
	 * pre-`inter-character` spelling the spec keeps as an alias. */
	printf("\ntext-justify (parse-only, matches the claimed UA):\n");
	expect("(text-justify: auto)", WANT_TRUE, "the initial value");
	expect("(text-justify: inter-word)", WANT_TRUE, "CSS Text 3 keyword");
	expect("(text-justify: inter-character)", WANT_TRUE, "CSS Text 3 keyword");
	expect("(text-justify: distribute)", WANT_TRUE, "legacy alias, still accepted");
	expect("(text-justify: none)", WANT_TRUE, "CSS Text 3 keyword");
	expect("(text-justify: inherit)", WANT_TRUE, "a CSS-wide keyword");
	expect("(text-justify: inter-space)", WANT_FALSE,
		"not a keyword the property has -- a widened parser would lie");
	expect("(text-justify: 1px)", WANT_FALSE, "not an IDENT at all");

	printf("\ncondition grammar:\n");
	expect("not (bogus-prop: 1)", WANT_TRUE, "not, over a false");
	expect("not (display: grid)", WANT_FALSE, "not, over a true");
	expect("(display: grid) and (width: 1px)", WANT_TRUE, "and");
	expect("(display: grid) and (bogus-prop: 1)", WANT_FALSE, "and, one false");
	expect("(bogus-prop: 1) or (display: grid)", WANT_TRUE, "or");
	/* Not a condition at all -- css_supports() reports that as an error
	 * rather than as false, and the CSSOM layer above turns it into the
	 * declaration form (which is the whole of the polyfill fix). */
	expect("aspect-ratio: 1", WANT_ERROR,
		"a bare declaration is not a <supports-condition>");
	expect("", WANT_ERROR, "an empty condition is not a condition");

	printf(fails ? "\n%d FAILED\n" : "\nall ok\n", fails);
	return fails ? 1 : 0;
}

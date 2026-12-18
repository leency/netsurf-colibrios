/*
 * Host harness for the text half of CSS.supports(): nscss_decl_split(),
 * nscss_paren_decl_split() and nscss_carrier_supports() (customprops.c).
 *
 * These decide, before libcss is asked anything, whether a string handed to
 * `CSS.supports(text)` is a <supports-condition> or a bare <declaration> --
 * and, for the one declaration libcss cannot parse but this engine applies
 * anyway, which spelling counts. Getting it wrong is invisible: a page just
 * feature-tests itself into its fallback and nothing is logged.
 *
 * They live in customprops.c rather than in CSS.bnd precisely so this file
 * can exist. The binding's own logic (which of the two to call, and in what
 * order) is asserted in the engine by tests/csssupports.html, and libcss's
 * side of the same question by supptest.c.
 *
 * Build & run: ./build-declsplit.sh && ./declsplit.exe
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <libcss/libcss.h>

#include "../netsurf-all-3.11/netsurf/content/handlers/css/customprops.h"

/* customprops.c registers `inherits: false` descriptors with libcss, which is
 * not linked here (see build-declsplit.sh). Nothing under test reaches an
 * @property rule, so accepting and forgetting is enough. */
css_error css_custom_property_set_non_inheriting(const char *name, size_t len)
{
	(void) name; (void) len;
	return CSS_OK;
}

void css_custom_property_non_inheriting_reset(void)
{
}

static int fails = 0;

/* Print a split as `name|value`, or `-` when there is none, so an expected
 * result is one readable literal. */
static void expect(const char *what, const char *text, bool paren,
		const char *want)
{
	size_t ns = 0, ne = 0, vs = 0, ve = 0;
	char got[256];
	bool ok = paren ? nscss_paren_decl_split(text, &ns, &ne, &vs, &ve)
			: nscss_decl_split(text, &ns, &ne, &vs, &ve);

	if (!ok) {
		strcpy(got, "-");
	} else {
		snprintf(got, sizeof got, "%.*s|%.*s",
				(int)(ne - ns), text + ns,
				(int)(ve - vs), text + vs);
	}

	printf("  %-46s -> %-34s%s\n", what, got,
			strcmp(got, want) == 0 ? "" : "   *** FAIL");
	if (strcmp(got, want) != 0) {
		printf("      wanted [%s]\n", want);
		fails++;
	}
}

static void expect_carrier(const char *name, const char *value, bool want)
{
	bool got = nscss_carrier_supports(name, value);
	char what[128];

	snprintf(what, sizeof what, "%s: %s", name, value);
	printf("  %-46s -> %-34s%s\n", what, got ? "true" : "false",
			got == want ? "" : "   *** FAIL");
	if (got != want)
		fails++;
}

static void expect_svg(const char *name, const char *value, bool want)
{
	bool got = nscss_svg_presentation_supports(name, value);
	char what[128];

	snprintf(what, sizeof what, "%s: %s", name, value);
	printf("  %-46s -> %-34s%s
", what, got ? "true" : "false",
			got == want ? "" : "   *** FAIL");
	if (got != want)
		fails++;
}

/* The stylesheet half: a declaration libcss drops, mirrored into a carrier
 * custom property that svg_inline.c reads back. `want` NULL means the sheet
 * must come back untouched. */
static void expect_rw(const char *sheet, const char *want)
{
	size_t n = 0;
	char *got = nscss_rewrite_svg_stroke(sheet, strlen(sheet), &n);
	const char *shown = (got != NULL) ? got : "(unchanged)";
	bool ok = (want == NULL) ? (got == NULL) :
			(got != NULL && strcmp(got, want) == 0);

	printf("  %-46s -> %-44s%s\n", sheet, shown, ok ? "" : "   *** FAIL");
	if (!ok) {
		if (want != NULL)
			printf("  %-46s    want %s\n", "", want);
		fails++;
	}
	free(got);
}

int main(void)
{
	printf("nscss_decl_split -- a bare declaration:\n");
	expect("aspect-ratio: 1", "aspect-ratio: 1", false, "aspect-ratio|1");
	expect("no space after the colon", "display:grid", false,
			"display|grid");
	expect("space everywhere", "  display  :  grid  ", false,
			"display|grid");
	expect("a tab and a newline are whitespace too",
			"\tdisplay\t:\ngrid\n", false, "display|grid");
	expect("the value keeps its own colons",
			"background: url(http://x/y)", false,
			"background|url(http://x/y)");
	expect("only the FIRST top-level colon splits",
			"a: b: c", false, "a|b: c");
	expect("a custom property is still a declaration",
			"--foo: bar", false, "--foo|bar");

	printf("\n...and what is NOT one:\n");
	/* The trap the whole function exists for: a condition's colon is
	 * inside brackets, so there is nothing at the top level to split on
	 * and it stays a condition. */
	expect("not (display: grid)", "not (display: grid)", false, "-");
	expect("(display: grid) and (width: 1px)",
			"(display: grid) and (width: 1px)", false, "-");
	expect("a colon inside a string", "content: \"a:b\"", false,
			"content|\"a:b\"");
	expect("a string that is only a colon", "\"a:b\"", false, "-");
	expect("no colon at all", "display", false, "-");
	expect("the empty string", "", false, "-");
	expect("a colon with no name", ": grid", false, "-");
	expect("a colon with no value", "display:", false, "-");
	expect("a colon with only space after it", "display:   ", false, "-");
	/* An unterminated string swallows the rest rather than letting a
	 * colon inside it look top-level -- so one BEFORE the colon hides it
	 * and there is no split, while one after is simply part of a value
	 * libcss will go on to reject. */
	expect("an unterminated string before the colon", "\"a: b", false, "-");
	expect("an unterminated string after it", "content: \"a", false,
			"content|\"a");

	printf("\nnscss_paren_decl_split -- ONE bracketed declaration:\n");
	expect("(aspect-ratio: 1)", "(aspect-ratio: 1)", true,
			"aspect-ratio|1");
	expect("(grid-template-rows: subgrid)",
			"(grid-template-rows: subgrid)", true,
			"grid-template-rows|subgrid");
	expect("space outside the brackets", "  ( display : grid )  ", true,
			"display|grid");
	expect("brackets in the value",
			"(color: hsl(from white h s l))", true,
			"color|hsl(from white h s l)");

	printf("\n...and what is NOT one:\n");
	/* These also start with '(' and end with ')', which is why the
	 * opening bracket has to be the one the LAST byte closes. */
	expect("two groups", "(display: grid) or (width: 1px)", true, "-");
	expect("two groups, and", "(display: grid) and (width: 1px)", true,
			"-");
	expect("negated", "not (display: grid)", true, "-");
	expect("a bare declaration is not the bracketed form",
			"display: grid", true, "-");
	expect("brackets with no colon", "(display)", true, "-");
	expect("empty brackets", "()", true, "-");
	expect("unbalanced", "(display: grid", true, "-");

	printf("\nnscss_carrier_supports -- what libcss cannot answer for:\n");
	/* The rewrite pass mints --ns-subgrid-rows/cols for these, and
	 * layout_grid.c reads both, so the declaration really is applied. */
	expect_carrier("grid-template-rows", "subgrid", true);
	expect_carrier("grid-template-columns", "subgrid", true);
	expect_carrier("GRID-TEMPLATE-ROWS", "SubGrid", true);
	expect_carrier("grid-template-rows", "  subgrid  ", true);
	/* Not carried, so not supported. */
	expect_carrier("grid-template-rows", "subgrid [a]", false);
	expect_carrier("grid-template-rows", "subgridly", false);
	expect_carrier("grid-template-rows", "1fr 1fr", false);
	expect_carrier("grid-template-areas", "subgrid", false);
	expect_carrier("display", "subgrid", false);
	expect_carrier("grid-template-rows", "", false);

	/* The SVG properties libcss has no idea about, which the inline-SVG
	 * renderer nonetheless reads out of the style attribute. apple.com
	 * writes the first of these on every video card; the gate said no and
	 * the progress ring painted solid (2026-09-10). */
	printf("\nnscss_svg_presentation_supports -- what libcss never sees:\n");
	expect_svg("stroke-dasharray", "214", true);
	expect_svg("stroke-dasharray", "5,3", true);
	expect_svg("stroke-dasharray", "5, 3", true);
	expect_svg("stroke-dasharray", "5 3 2", true);
	expect_svg("stroke-dasharray", "4px 2px", true);
	expect_svg("stroke-dasharray", "none", true);
	expect_svg("stroke-dasharray", "NONE", true);
	expect_svg("stroke-dasharray", "50%", true);
	expect_svg("stroke-dasharray", "", false);
	expect_svg("stroke-dasharray", "5,", false);
	expect_svg("stroke-dasharray", "5 dashes", false);
	expect_svg("stroke-dasharray", "inherit", false);
	expect_svg("stroke-dashoffset", "160.5", true);
	expect_svg("stroke-dashoffset", "-40", true);
	expect_svg("stroke-width", "6px", true);
	expect_svg("stroke-width", "6", true);
	expect_svg("stroke-width", ".5em", true);
	expect_svg("stroke-width", "1rem", true);
	expect_svg("stroke-width", "2px !important", true);
	expect_svg("STROKE-WIDTH", "2PX", true);
	/* No cascade behind the renderer, and its length parser answers 0 for
	 * a keyword or a function: yes here would erase the stroke. */
	expect_svg("stroke-width", "initial", false);
	expect_svg("stroke-width", "inherit", false);
	expect_svg("stroke-width", "var(--w)", false);
	expect_svg("stroke-width", "calc(1px + 1px)", false);
	expect_svg("stroke-width", "1e3", false);
	expect_svg("stroke-width", "6vw", false);
	expect_svg("stroke-width", "6 6", false);
	expect_svg("stroke-linecap", "round", true);
	expect_svg("stroke-linecap", "butt", true);
	expect_svg("stroke-linecap", "square", true);
	expect_svg("stroke-linecap", "rounded", false);
	expect_svg("stroke-linejoin", "bevel", true);
	expect_svg("stroke-linejoin", "miter-clip", false);
	/* The ones libcss does implement keep libcss's answer, and everything
	 * else is still no. */
	expect_svg("fill", "red", false);
	expect_svg("stroke", "red", false);
	expect_svg("width", "6px", false);
	expect_svg("stroke-miterlimit", "4", false);

	printf("\nnscss_rewrite_svg_stroke -- the stylesheet half:\n");
	expect_rw(".a{stroke-width:6px;color:red}",
			".a{stroke-width:6px;--ns-stroke-width:6px;color:red}");
	expect_rw(".b{stroke-linecap:round}",
			".b{stroke-linecap:round;--ns-stroke-linecap:round}");
	expect_rw(".c{stroke-dasharray:5 3}",
			".c{stroke-dasharray:5 3;--ns-stroke-dasharray:5 3}");
	expect_rw(".h{stroke-dashoffset:-40}",
			".h{stroke-dashoffset:-40;--ns-stroke-dashoffset:-40}");
	/* The flag belongs on the carrier, never inside its value: what is
	 * read back is handed to the renderer as a plain attribute. */
	expect_rw(".c{stroke-dasharray:5 3 !important}",
			".c{stroke-dasharray:5 3 !important;"
			"--ns-stroke-dasharray:5 3 !important}");
	/* Nothing the renderer could act on, nothing carried. */
	expect_rw(".d{stroke-width:banana}", NULL);
	expect_rw(".f{stroke-width:calc(2px)}", NULL);
	expect_rw(".g{-x-stroke-width:6px}", NULL);
	/* Already a real libcss property, and a different one. */
	expect_rw(".i{stroke:red}", NULL);
	expect_rw(".j{stroke-miterlimit:4}", NULL);
	/* An at-rule prelude is a question, not a declaration list: a carrier
	 * spliced in there would invalidate the query and drop every rule in
	 * it. Nor is an attribute selector a declaration. */
	expect_rw("@media (stroke-width:1px){.e{color:red}}", NULL);
	expect_rw("@supports (stroke-width:6px){.e{color:red}}", NULL);
	expect_rw("[stroke-width=\"2\"]{fill:none}", NULL);
	/* Whatever the gate says, the sheet must say too. */
	expect_rw(".k{stroke-width:inherit}", NULL);

	printf(fails ? "\n%d FAILED\n" : "\nall ok\n", fails);
	return fails ? 1 : 0;
}
